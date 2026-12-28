// DDEML.DLL: dynamic data exchange with callbacks instead of messages.
//
// Every conversation really runs over WM_DDE_ messages between two hidden windows, so a DDEML program can
// talk to programs that do the message protocol themselves and the other way round. Each instance owns
// one hidden top-level "frame" window, which answers WM_DDE_INITIATE broadcasts, and conversation windows
// as children of it (children do not receive broadcasts). All callbacks run on the task that owns the
// instance, because that is where its windows get their messages.
//
// String handles are global atoms: equal strings give equal handles in every program, which is what
// callbacks compare. Data handles wrap a DDEDATA block that can be posted as it is.
#include <algorithm>
#include <deque>
#include <map>
#include <unordered_map>

#include "ext/dde_util.h"
#include "ext/ext.h"

namespace ext {
namespace {
using namespace dde;
using sched::Clock;
using std::chrono::milliseconds;

constexpr u16 UM_EVENT = WM_USER + 1;      // frame: run queued registrations and monitor events
constexpr u16 UM_RUN = WM_USER + 2;        // conversation: deliver transactions held back so far
constexpr u16 kWaitTimer = 1;
constexpr u16 kConvInfoSize = 58, kContextSize = 16;
constexpr u32 kHszPair = 8;

struct Data {
    u32 h = 0;
    u32 inst = 0;
    u16 mem = 0;                 // flag word, format, data; an execute string has no header
    u32 size = 0;                // of the data alone
    ATOM16 item = 0;
    u16 fmt = 0;
    bool execute = false;
    bool appOwned = false;
    bool readOnly = false;       // was used in a transaction, or came from the partner
    bool borrowed = false;       // argument of a running callback: the library frees it afterwards
    bool freeMem = true;         // false: the block stays with the partner
    int locks = 0;
    u32 head() const { return execute ? 0 : 4; }
};

struct Link {                    // one side of an advise loop
    ATOM16 item = 0;
    u16 fmt = 0;
    bool noData = false, ackReq = false;
    bool waiting = false;        // server: data sent, acknowledgement outstanding
    bool dirty = false;          // server: changed again meanwhile
    u16 sentMem = 0;
};

struct Xact {                    // client transaction
    u32 id = 0;
    u16 type = 0, fmt = 0;
    ATOM16 item = 0;
    u16 mem = 0;                 // block travelling with the message
    bool sync = false, sent = false, done = false, ok = false;
    bool noData = false, ackReq = false;
    u16 status = 0, error = 0, state = XST_NULL;
    u32 result = 0;              // data handle, or 1
    u32 user = 0;
};
using XactRef = std::shared_ptr<Xact>;

struct Incoming { u16 msg = 0; HWND16 from = 0; u32 lp = 0; XactRef completed; };

struct Instance;
struct Conv {
    u32 h = 0;
    std::shared_ptr<Instance> inst;
    HWND16 hwnd = 0, partner = 0;
    bool client = false;
    bool alive = true;           // usable through the API
    bool zombie = false;         // we ended it; waiting for the partner's WM_DDE_TERMINATE
    bool terminated = false, sentTerminate = false, self = false;
    bool blocked = false, blockNext = false;
    ATOM16 svcPartner = 0, svcReq = 0, topic = 0;
    u8 context[kContextSize] = {};
    u32 user = 0, list = 0;
    u16 curType = 0, curFmt = 0;
    ATOM16 curItem = 0;
    std::vector<Link> links;
    std::deque<XactRef> queue;   // front is on its way when sent
    std::vector<XactRef> abandoned;
    std::deque<Incoming> pending;
    XactRef completing;          // the one XTYP_XACT_COMPLETE is about right now
};
using ConvRef = std::shared_ptr<Conv>;

struct Event {
    enum Kind { Register, Unregister, Monitor } kind = Register;
    ATOM16 base = 0, inst = 0;
    u32 mf = 0;
    Bytes data;
    std::vector<ATOM16> atoms;   // kept alive until the event was delivered
};

struct Service { ATOM16 base = 0, inst = 0; };

struct Instance {
    u32 id = 0;
    Task* task = nullptr;
    FarPtr proc;
    u32 flags = 0;
    HWND16 frame = 0;
    u16 lastError = 0;
    bool dead = false;
    bool monitor = false;
    bool filter = true;          // DNS_FILTERON
    bool holdInits = false;      // APPCMD_FILTERINITS until the first DdeNameService
    int inCallback = 0;
    bool syncActive = false;
    u32 nextXact = 1;
    std::vector<Service> services;
    std::map<ATOM16, int> strings;
    std::deque<Event> events;
    u32 hooks[2] = {};           // monitors: WH_CALLWNDPROC, WH_GETMESSAGE
};
using InstRef = std::shared_ptr<Instance>;

std::map<u32, InstRef> g_insts;
std::map<u32, ConvRef> g_convs;                // by handle, so in order of creation
std::unordered_map<u32, Data> g_data;
std::map<u32, u32> g_lists;                    // conversation list -> instance id
// Exact length of blocks travelling between two DDEML programs; GlobalSize only gives a rounded one.
std::unordered_map<u16, u32> g_wireSize;
u16 g_serial = 1;
// Clients that are sending WM_DDE_INITIATE, by their window. Several programs may be doing so at the same time, and
// they end in any order.
struct Connecting { ConvRef proto; std::vector<ConvRef> found; };
std::map<HWND16, Connecting*> g_connecting;
ConvRef connecting(HWND16 client) {
    auto it = g_connecting.find(client);
    return it != g_connecting.end() && g_convs.count(it->second->proto->h) ? it->second->proto : nullptr;
}

// Formats whose data is a handle to an object that travels with the block. A CF_DIB handle stays with the
// program, as in Windows 3.1.
bool ownsHandle(u16 fmt) { return isGdiFormat(fmt) || isMetaFormat(fmt); }
void freeWire(u16 mem) {
    Bytes b = blockBytes(mem);
    if (b.size() >= 4 && u16(b[2] | b[3] << 8) == CF_DIB) freeBlock(mem);
    else freeDataBlock(mem);
}

u32 newHandle(u16 low) {
    if (!++g_serial) g_serial = 1;
    return make32(low, g_serial);
}
ATOM16 atomOf(u32 hsz) { return lo16(hsz); }

InstRef instance(u32 id) {
    auto it = g_insts.find(id);
    return it == g_insts.end() || it->second->dead ? nullptr : it->second;
}
ConvRef conv(u32 h) {
    auto it = g_convs.find(h);
    return it == g_convs.end() || !it->second->alive ? nullptr : it->second;
}
void setError(Instance& i, u16 err);
// A bad conversation handle does not say whose it was, so the error goes to the program's instances.
void badConv(u16 err) {
    std::vector<InstRef> mine;                      // telling a monitor may change the list
    for (auto& [id, i] : g_insts) if (i->task == sched::cur() && !i->dead) mine.push_back(i);
    for (const InstRef& i : mine) setError(*i, err);
}
Data* dataPtr(u32 h) {
    auto it = g_data.find(h);
    return it == g_data.end() ? nullptr : &it->second;
}
std::vector<ConvRef> convsOf(const Instance& i) {
    std::vector<ConvRef> v;
    for (auto& [h, c] : g_convs) if (c->inst.get() == &i) v.push_back(c);
    return v;
}
// The other end, when that is a DDEML conversation too.
Conv* partnerConv(const Conv& c) {
    for (auto& [h, o] : g_convs)
        if (o->hwnd == c.partner && o->partner == c.hwnd && (o.get() != &c)) return o.get();
    return nullptr;
}

// ==== monitors ====================================================================================
bool monitorWants(u32 mf) {
    for (auto& [id, i] : g_insts) if (i->monitor && !i->dead && (i->flags & mf)) return true;
    return false;
}
struct Pack {                                  // little-endian structure builder
    Bytes b;
    Pack& w(u16 v) { b.push_back(u8(v)); b.push_back(u8(v >> 8)); return *this; }
    Pack& d(u32 v) { return w(lo16(v)).w(hi16(v)); }
};
void monitorPost(u32 mf, const Pack& pack, std::initializer_list<ATOM16> atoms = {}) {
    Pack p = pack;
    p.b[0] = u8(p.b.size()); p.b[1] = u8(p.b.size() >> 8);     // every structure starts with its size
    for (auto& [id, i] : g_insts) {
        if (!i->monitor || i->dead || !(i->flags & mf)) continue;
        Event e;
        e.kind = Event::Monitor;
        e.mf = mf;
        e.data = p.b;
        for (ATOM16 a : atoms) if (a) e.atoms.push_back(holdAtom(a));
        i->events.push_back(std::move(e));
        user::postMsg(i->frame, UM_EVENT, 0, 0);
    }
}
u16 taskOf(const Instance& i) { return i.task ? i.task->h : 0; }

void setError(Instance& i, u16 err) {
    i.lastError = err;
    if (err && monitorWants(MF_ERRORS)) monitorPost(MF_ERRORS, Pack().w(0).w(err).d(sched::ticks()).w(taskOf(i)));
}
void monitorString(const Instance& i, u16 action, ATOM16 a) {
    if (!monitorWants(MF_HSZ_INFO)) return;
    Pack p;
    p.w(0).w(action).d(sched::ticks()).d(a).w(taskOf(i)).w(0);
    std::string s = atomName(a);
    p.b.insert(p.b.end(), s.begin(), s.end());
    p.b.push_back(0);
    monitorPost(MF_HSZ_INFO, p, {a});
}
void monitorConv(const Conv& c, bool connect) {
    if (!monitorWants(MF_CONV)) return;
    const Conv* o = partnerConv(c);
    u32 other = o ? o->h : 0;
    monitorPost(MF_CONV, Pack().w(0).w(connect).d(sched::ticks()).w(taskOf(*c.inst)).d(c.svcPartner).d(c.topic)
                             .d(c.client ? c.h : other).d(c.client ? other : c.h), {c.svcPartner, c.topic});
}
void monitorLink(const Conv& c, const Link& l, bool on) {
    if (!monitorWants(MF_LINKS)) return;
    const Conv* o = partnerConv(c);
    u32 other = o ? o->h : 0;
    monitorPost(MF_LINKS, Pack().w(0).d(sched::ticks()).w(taskOf(*c.inst)).w(on).w(l.noData).d(c.svcPartner).d(c.topic).d(l.item)
                              .w(l.fmt).w(!c.client).d(c.client ? other : c.h).d(c.client ? c.h : other), {c.svcPartner, c.topic, l.item});
}
void monitorMessage(u32 mf, HWND16 to, u16 msg, u16 wp, u32 lp) {
    if (msg < WM_DDE_FIRST || msg > WM_DDE_LAST || !monitorWants(mf)) return;
    Task* t = sched::cur();
    monitorPost(mf, Pack().w(0).w(to).d(sched::ticks()).w(t ? t->h : 0).w(msg).w(wp).d(lp));
}

// ==== callback ====================================================================================
u32 callback(const InstRef& i, u16 type, u16 fmt, u32 hConv, u32 hsz1, u32 hsz2, u32 hData, u32 d1, u32 d2) {
    if (i->dead || !i->proc) return 0;
    LOG("ddeml", "callback %04x fmt %04x conv %08x '%s' '%s' data %08x %x %x", type, fmt, hConv, atomName(atomOf(hsz1)).c_str(),
        atomName(atomOf(hsz2)).c_str(), hData, d1, d2);
    struct Depth { Instance& i; explicit Depth(Instance& i_) : i(i_) { i.inCallback++; } ~Depth() { i.inCallback--; } } depth(*i);
    api::CallOpts o;
    o.ax = i->task->hInst;
    u32 r = api::callFar(i->proc, api::Args().w(type).w(fmt).d(hConv).d(hsz1).d(hsz2).d(hData).d(d1).d(d2), o);
    LOG("ddeml", "  -> %08x", r);
    if (type != XTYP_MONITOR && monitorWants(MF_CALLBACKS))
        monitorPost(MF_CALLBACKS, Pack().w(0).w(0).d(sched::ticks()).w(taskOf(*i)).d(r).w(type).w(fmt).d(hConv).d(hsz1).d(hsz2).d(hData).d(d1).d(d2),
                    {atomOf(hsz1), atomOf(hsz2)});
    return r;
}

// ==== data handles ================================================================================
Data& newData(const Instance& i, u16 mem, u32 size, ATOM16 item, u16 fmt, bool execute) {
    Data d;
    d.h = newHandle(mem);
    d.inst = i.id;
    d.mem = mem;
    d.size = size;
    d.item = item;
    d.fmt = fmt;
    d.execute = execute;
    if (item) holdAtom(item);
    return g_data[d.h] = d;
}
void forgetData(u32 h) {                        // the block has a new owner
    auto it = g_data.find(h);
    if (it == g_data.end()) return;
    dropAtom(it->second.item);
    g_data.erase(it);
}
void freeData(u32 h) {
    Data* d = dataPtr(h);
    if (!d) return;
    if (d->freeMem) { if (d->execute) freeBlock(d->mem); else freeWire(d->mem); }
    forgetData(h);
}
Bytes dataBytes(const Data& d) {
    Bytes b = blockBytes(d.mem, d.head());
    if (b.size() > d.size) b.resize(d.size);
    return b;
}
// Turns a data handle into a block that can be posted. The handle is used up, unless the program kept the
// ownership; then the partner gets a copy it may free.
u16 takeWire(u32 h, u16 flags) {
    Data* d = dataPtr(h);
    if (!d) return 0;
    const bool exec = d->execute;
    const u32 size = d->size;
    u16 mem = d->mem;
    if (d->appOwned || !d->freeMem || d->borrowed) {
        d->readOnly = true;
        if (exec) mem = newBlock(dataBytes(*d));
        else if (ownsHandle(d->fmt)) flags &= u16(~DDE_FRELEASE);   // the object inside cannot have two owners
        else {
            Bytes b = dataBytes(*d);
            mem = newDataBlock(0, d->fmt, b.data(), u32(b.size()));
        }
    } else forgetData(h);
    if (!mem) return 0;
    if (!exec) {
        FarPtr p = kernel::globalLock(mem);
        if (!p) return 0;
        mem::wr16(p, flags);
        kernel::globalUnlock(mem);
    }
    g_wireSize[mem] = size;
    return mem;
}

// ==== conversations ===============================================================================
void releaseWindow(HWND16 h) {
    for (auto& [id, c] : g_convs) if (c->hwnd == h) return;       // a list shares one window
    if (user::wnd(h)) user::destroyWindow(h);
}
void dropLink(Link& l) { dropAtom(l.item); l.item = 0; }
void dropXact(Xact& x) { dropAtom(x.item); x.item = 0; }

void discardIncoming(const Incoming& in) {
    if (in.completed) {
        if (in.completed->type == XTYP_REQUEST && in.completed->ok) freeData(in.completed->result);
        dropXact(*in.completed);
        return;
    }
    u16 lo = lo16(in.lp), hi = hi16(in.lp);
    switch (in.msg) {
    case WM_DDE_DATA: {
        Bytes b = blockBytes(lo);
        if (b.size() >= 2 && ((b[0] | b[1] << 8) & DDE_FRELEASE)) freeWire(lo);
        dropAtom(hi);
        break;
    }
    case WM_DDE_POKE: case WM_DDE_ADVISE: case WM_DDE_REQUEST: case WM_DDE_UNADVISE: dropAtom(hi); break;
    default: break;
    }
}

void eraseConv(const ConvRef& c) {
    c->alive = false;
    g_convs.erase(c->h);
    for (Link& l : c->links) dropLink(l);
    c->links.clear();
    for (XactRef& x : c->queue) { x->done = true; if (!x->sync) dropXact(*x); }
    c->queue.clear();
    for (XactRef& x : c->abandoned) dropXact(*x);
    c->abandoned.clear();
    while (!c->pending.empty()) { Incoming in = c->pending.front(); c->pending.pop_front(); discardIncoming(in); }
    dropAtom(c->svcPartner); dropAtom(c->svcReq); dropAtom(c->topic);
    c->svcPartner = c->svcReq = c->topic = 0;
    HWND16 h = c->hwnd;
    c->hwnd = 0;
    releaseWindow(h);
}

ConvRef newConv(const InstRef& i, HWND16 hwnd, bool client) {
    auto c = std::make_shared<Conv>();
    c->inst = i;
    c->hwnd = hwnd;
    c->client = client;
    c->h = newHandle(hwnd);
    c->context[0] = kContextSize;
    c->context[6] = u8(CP_WINANSI); c->context[7] = u8(CP_WINANSI >> 8);
    g_convs[c->h] = c;
    return c;
}
HWND16 newConvWindow(const Instance& i) {
    user::CreateParams p;
    p.className = "DDEML Conversation";
    p.style = WS_CHILD;
    p.parent = i.frame;
    p.hInst = i.task->hInst;
    return user::createWindow(p);
}

bool postTo(Conv& c, u16 msg, u16 lo, u16 hi) { return postDde(c.partner, c.hwnd, msg, lo, hi); }

void failXact(const ConvRef& c, const XactRef& x, u16 err);
void deliver(const ConvRef& c, Incoming in);

// The conversation is over because the partner says so, or because it vanished.
void partnerGone(const ConvRef& c) {
    if (c->terminated) return;
    c->terminated = true;
    if (!c->sentTerminate) { c->sentTerminate = true; postTo(*c, WM_DDE_TERMINATE, 0, 0); }
    if (c->zombie) { eraseConv(c); return; }
    InstRef i = c->inst;
    monitorConv(*c, false);
    for (const Link& l : c->links) monitorLink(*c, l, false);
    while (!c->queue.empty()) failXact(c, c->queue.front(), DMLERR_SERVER_DIED);
    // Completed asynchronous transactions still reach the program, the partner's other messages are moot.
    std::deque<Incoming> rest;
    rest.swap(c->pending);
    for (Incoming& in : rest) {
        if (!in.completed || i->dead || !c->alive) { discardIncoming(in); continue; }
        Xact& x = *in.completed;
        callback(i, XTYP_XACT_COMPLETE, x.fmt, c->h, c->topic, x.item, x.result, x.id, x.status);
        discardIncoming(in);
    }
    if (c->alive && !i->dead && !(i->flags & CBF_SKIP_DISCONNECTS))
        callback(i, XTYP_DISCONNECT, 0, c->h, 0, 0, 0, 0, c->self);
    if (g_convs.count(c->h)) eraseConv(c);
}

// DdeDisconnect: no callback on this side.
void hangUp(const ConvRef& c) {
    if (!c->alive) return;
    c->alive = false;
    monitorConv(*c, false);
    for (const Link& l : c->links) monitorLink(*c, l, false);
    for (XactRef& x : c->queue) {
        x->done = true;
        x->error = DMLERR_NO_CONV_ESTABLISHED;
        if (!x->sync) c->abandoned.push_back(x);
    }
    c->queue.clear();
    bool posted = false;
    if (!c->sentTerminate) { c->sentTerminate = true; posted = postTo(*c, WM_DDE_TERMINATE, 0, 0); }
    if (posted && !c->terminated) c->zombie = true;
    else eraseConv(c);
}

// ==== client transactions =========================================================================
void startNext(const ConvRef& c);

void finishXact(const ConvRef& c, const XactRef& x) {
    x->done = true;
    if (!c->queue.empty() && c->queue.front() == x) c->queue.pop_front();
    else std::erase(c->queue, x);
    if (!x->sync) {
        Incoming in;
        in.completed = x;
        deliver(c, in);
    }
    if (c->alive && !c->terminated) startNext(c);
}
void failXact(const ConvRef& c, const XactRef& x, u16 err) {
    x->ok = false;
    x->error = err;
    x->result = 0;
    if (!x->sync) setError(*c->inst, err);
    finishXact(c, x);
}

void startNext(const ConvRef& c) {
    while (!c->queue.empty() && !c->queue.front()->sent) {
        XactRef x = c->queue.front();
        x->sent = true;
        ATOM16 a = x->type == XTYP_EXECUTE ? ATOM16(0) : holdAtom(x->item);
        bool ok = false;
        switch (x->type) {
        case XTYP_REQUEST: x->state = XST_REQSENT; ok = postTo(*c, WM_DDE_REQUEST, x->fmt, a); break;
        case XTYP_POKE: x->state = XST_POKESENT; ok = postTo(*c, WM_DDE_POKE, x->mem, a); break;
        case XTYP_EXECUTE: x->state = XST_EXECSENT; ok = postTo(*c, WM_DDE_EXECUTE, 0, x->mem); break;
        case XTYP_ADVSTART: x->state = XST_ADVSENT; ok = postTo(*c, WM_DDE_ADVISE, x->mem, a); break;
        case XTYP_ADVSTOP: x->state = XST_UNADVSENT; ok = postTo(*c, WM_DDE_UNADVISE, x->fmt, a); break;
        default: break;
        }
        if (ok) return;
        dropAtom(a);
        if (x->mem) { if (x->type == XTYP_POKE) freeWire(x->mem); else freeBlock(x->mem); }
        x->mem = 0;
        bool gone = !user::wnd(c->partner);
        failXact(c, x, gone ? DMLERR_SERVER_DIED : DMLERR_POSTMSG_FAILED);
        if (gone) { partnerGone(c); return; }
    }
}

Link* findLink(Conv& c, ATOM16 item, u16 fmt) {
    for (Link& l : c.links) if (l.item == item && l.fmt == fmt) return &l;
    return nullptr;
}

// Takes the block of a WM_DDE_DATA or WM_DDE_POKE message; 0 when it carries none.
u32 wrapBlock(const Conv& c, u16 mem, ATOM16 item, u16& flags, u16& fmt) {
    flags = fmt = 0;
    u32 total = kernel::globalSize(mem);
    if (!mem || total < 4) return 0;
    FarPtr p = kernel::globalLock(mem);
    if (!p) return 0;
    flags = mem::rd16(p);
    fmt = mem::rd16(p + 2);
    kernel::globalUnlock(mem);
    u32 size = total - 4;
    if (auto it = g_wireSize.find(mem); it != g_wireSize.end()) {
        if (partnerConv(c) && it->second <= size) size = it->second;
        g_wireSize.erase(it);
    }
    Data& d = newData(*c.inst, mem, size, item, fmt, false);
    d.readOnly = true;
    if (!(flags & DDE_FRELEASE)) {
        // The sender may free its block as soon as it hears from us, so work with a copy.
        if (ownsHandle(fmt)) d.freeMem = false;
        else {
            Bytes b = dataBytes(d);
            if (u16 copy = newDataBlock(flags, fmt, b.data(), u32(b.size()))) d.mem = copy;
            else d.freeMem = false;
        }
    }
    return d.h;
}

bool matches(const Xact& x, u16 msg, u16 lo, u16 hi) {
    if (!x.sent) return false;
    if (msg == WM_DDE_ACK) return x.type == XTYP_EXECUTE ? hi == x.mem : hi == x.item;
    (void)lo;
    return x.type == XTYP_REQUEST && hi == x.item;
}

// Ends the active transaction x with the status word of a WM_DDE_ACK.
void applyAck(Conv& c, Xact& x, u16 status) {
    x.status = status;
    x.ok = (status & DDE_FACK) && x.type != XTYP_REQUEST;
    x.result = x.ok;
    x.error = x.ok ? 0 : (status & DDE_FBUSY) ? DMLERR_BUSY : DMLERR_NOTPROCESSED;
    // The receiver frees what it accepted; the command string always stays ours.
    if (x.mem && x.type == XTYP_EXECUTE) freeBlock(x.mem);
    else if (x.mem && !x.ok) { if (x.type == XTYP_POKE) freeWire(x.mem); else freeBlock(x.mem); }
    x.mem = 0;
    switch (x.type) {
    case XTYP_POKE: x.state = XST_POKEACKRCVD; break;
    case XTYP_EXECUTE: x.state = XST_EXECACKRCVD; break;
    case XTYP_ADVSTART:
        x.state = XST_ADVACKRCVD;
        if (x.ok) {
            Link* l = findLink(c, x.item, x.fmt);
            if (!l) { c.links.push_back({}); l = &c.links.back(); l->item = holdAtom(x.item); l->fmt = x.fmt; }
            l->noData = x.noData; l->ackReq = x.ackReq;
            monitorLink(c, *l, true);
        }
        break;
    case XTYP_ADVSTOP:
        x.state = XST_UNADVACKRCVD;
        if (x.ok) {
            for (Link& l : c.links)
                if ((!x.item || l.item == x.item) && (!x.fmt || l.fmt == x.fmt)) { monitorLink(c, l, false); dropLink(l); }
            std::erase_if(c.links, [](const Link& l) { return !l.item; });
        }
        break;
    default: break;
    }
}

// Returns false when the program's callback asked to be called again later (CBR_BLOCK).
bool clientMessage(const ConvRef& c, const Incoming& in) {
    const InstRef i = c->inst;
    const u16 lo = lo16(in.lp), hi = hi16(in.lp);
    XactRef x = c->queue.empty() ? nullptr : c->queue.front();
    auto old = std::find_if(c->abandoned.begin(), c->abandoned.end(), [&](const XactRef& a) { return matches(*a, in.msg, lo, hi); });

    if (in.msg == WM_DDE_ACK) {
        const bool exec = x && x->type == XTYP_EXECUTE && hi == x->mem;
        if (x && matches(*x, in.msg, lo, hi)) {
            applyAck(*c, *x, lo);
            if (!exec) dropAtom(hi);
            finishXact(c, x);
        } else if (old != c->abandoned.end()) {
            XactRef a = *old;
            c->abandoned.erase(old);
            bool wasExec = a->type == XTYP_EXECUTE;
            applyAck(*c, *a, lo);
            if (!wasExec) dropAtom(hi);
            dropXact(*a);
        }
        return true;
    }
    if (in.msg != WM_DDE_DATA) { discardIncoming(in); return true; }

    u16 flags, fmt;
    if (lo) {
        Bytes head = blockBytes(lo);
        if (head.size() < 4) { dropAtom(hi); return true; }
        flags = u16(head[0] | head[1] << 8);
        fmt = u16(head[2] | head[3] << 8);
    } else flags = fmt = 0;
    // Some servers forget the "requested" bit; without an advise loop on the item it cannot be anything else.
    bool answer = lo && ((flags & DDE_FREQUESTED) || !findLink(*c, hi, fmt));
    if (answer && x && matches(*x, in.msg, lo, hi)) {
        u32 h = wrapBlock(*c, lo, hi, flags, fmt);
        x->result = h;
        x->ok = h != 0;
        x->status = 0;
        x->state = XST_DATARCVD;
        x->error = h ? 0 : DMLERR_MEMORY_ERROR;
        if (flags & DDE_FACKREQ) postTo(*c, WM_DDE_ACK, DDE_FACK, hi);
        else dropAtom(hi);
        finishXact(c, x);
        return true;
    }
    if ((flags & DDE_FREQUESTED) || (answer && old != c->abandoned.end())) {   // nobody waits for it any more
        if (old != c->abandoned.end()) { dropXact(**old); c->abandoned.erase(old); }
        if (flags & DDE_FACKREQ) postTo(*c, WM_DDE_ACK, 0, holdAtom(hi));
        discardIncoming(in);
        return true;
    }
    // Advise loop.
    u32 h = lo ? wrapBlock(*c, lo, hi, flags, fmt) : 0;
    if (!lo) for (Link& l : c->links) if (l.item == hi) { fmt = l.fmt; if (l.ackReq) flags |= DDE_FACKREQ; break; }
    if (Data* d = dataPtr(h)) d->borrowed = true;
    u32 r = callback(i, XTYP_ADVDATA, fmt, c->h, c->topic, hi, h, 0, 0);
    if (r == CBR_BLOCK && c->alive) {
        if (Data* d = dataPtr(h)) {              // give the block back; the message comes again
            if (d->mem == lo) forgetData(h); else freeData(h);
            if (lo && (flags & DDE_FRELEASE)) if (u32 total = kernel::globalSize(lo); total > 4) g_wireSize.erase(lo);
        }
        return false;
    }
    u16 status = u16(r) & (DDE_FACK | DDE_FBUSY | DDE_FAPPSTATUS);
    bool keep = (flags & DDE_FACKREQ) && lo && !(status & DDE_FACK) && (flags & DDE_FRELEASE);   // the server frees refused data
    if (Data* d = dataPtr(h)) { if (keep && d->mem == lo) forgetData(h); else freeData(h); }
    if (!c->alive || c->terminated) { dropAtom(hi); return true; }
    if (flags & DDE_FACKREQ) postTo(*c, WM_DDE_ACK, status, hi);
    else dropAtom(hi);
    return true;
}

// ==== server side =================================================================================
// Asks the program for the current value and sends it to the client of one advise loop. shared: data
// handle that the program keeps and that answers all loops on the item.
void sendAdvise(const ConvRef& c, ATOM16 item, u16 fmt, u16 remaining, u32* shared) {
    InstRef i = c->inst;
    Link* l = findLink(*c, item, fmt);
    if (!l) return;
    if (l->noData) {
        postTo(*c, WM_DDE_DATA, 0, holdAtom(item));
        if (l->ackReq) l->waiting = true;
        return;
    }
    u32 h = shared ? *shared : 0;
    if (!h) h = callback(i, XTYP_ADVREQ, fmt, c->h, c->topic, item, 0, remaining, 0);
    Data* d = dataPtr(h);
    if (!d || d->inst != i->id) return;
    if (d->appOwned && shared) *shared = h;
    if (!c->alive || c->terminated || !(l = findLink(*c, item, fmt))) { if (!d->appOwned) freeData(h); return; }
    bool ack = l->ackReq;
    u16 mem = takeWire(h, u16(DDE_FRELEASE | (ack ? DDE_FACKREQ : 0)));
    if (!mem) return;
    ATOM16 a = holdAtom(item);
    if (!postTo(*c, WM_DDE_DATA, mem, a)) { dropAtom(a); freeWire(mem); return; }
    if (ack) { l->waiting = true; l->sentMem = mem; }
}

void stopLinks(const ConvRef& c, ATOM16 item, u16 fmt) {
    InstRef i = c->inst;
    std::vector<Link> gone;
    for (Link& l : c->links) if ((!item || l.item == item) && (!fmt || l.fmt == fmt)) gone.push_back(l);
    std::erase_if(c->links, [&](const Link& l) { return (!item || l.item == item) && (!fmt || l.fmt == fmt); });
    for (Link& l : gone) {
        monitorLink(*c, l, false);
        if (c->alive && !i->dead) callback(i, XTYP_ADVSTOP, l.fmt, c->h, c->topic, l.item, 0, 0, 0);
        dropLink(l);
    }
}

struct CurrentXact {                            // what DdeQueryConvInfo reports during a callback
    ConvRef c;
    u16 t, f; ATOM16 it;
    CurrentXact(ConvRef c_, u16 type, u16 fmt, ATOM16 item) : c(std::move(c_)), t(c->curType), f(c->curFmt), it(c->curItem) {
        c->curType = type; c->curFmt = fmt; c->curItem = item;
    }
    ~CurrentXact() { c->curType = t; c->curFmt = f; c->curItem = it; }
};

bool serverMessage(const ConvRef& c, const Incoming& in) {
    const InstRef i = c->inst;
    const u16 lo = lo16(in.lp), hi = hi16(in.lp);
    auto ack = [&](u16 status, u16 what) { if (c->alive && !c->terminated) { if (!postTo(*c, WM_DDE_ACK, status, what)) return false; return true; } return false; };
    auto ackItem = [&](u16 status) { if (!ack(status, hi)) dropAtom(hi); };

    switch (in.msg) {
    case WM_DDE_REQUEST: {
        if (i->flags & CBF_FAIL_REQUESTS) { ackItem(0); return true; }
        CurrentXact cur(c, XTYP_REQUEST, lo, hi);
        u32 h = callback(i, XTYP_REQUEST, lo, c->h, c->topic, hi, 0, 0, 0);
        if (h == CBR_BLOCK && c->alive) return false;
        Data* d = dataPtr(h);
        if (!d || d->inst != i->id || !c->alive || c->terminated) {
            if (d && !d->appOwned) freeData(h);
            ackItem(0);
            return true;
        }
        u16 mem = takeWire(h, DDE_FREQUESTED | DDE_FRELEASE);
        if (!mem || !postTo(*c, WM_DDE_DATA, mem, hi)) { if (mem) freeWire(mem); dropAtom(hi); }
        return true;
    }
    case WM_DDE_POKE: {
        u16 flags, fmt;
        Bytes head = blockBytes(lo);
        if (head.size() < 4 || (i->flags & CBF_FAIL_POKES)) { ackItem(0); return true; }
        u32 h = wrapBlock(*c, lo, hi, flags, fmt);
        if (Data* d = dataPtr(h)) d->borrowed = true;
        CurrentXact cur(c, XTYP_POKE, fmt, hi);
        u32 r = callback(i, XTYP_POKE, fmt, c->h, c->topic, hi, h, 0, 0);
        if (r == CBR_BLOCK && c->alive) {
            if (Data* d = dataPtr(h)) { if (d->mem == lo) forgetData(h); else freeData(h); }
            return false;
        }
        u16 status = u16(r) & (DDE_FACK | DDE_FBUSY | DDE_FAPPSTATUS);
        // Refused data goes back to the client together with the negative answer.
        if (Data* d = dataPtr(h)) { if (!(status & DDE_FACK) && d->mem == lo && c->alive) forgetData(h); else freeData(h); }
        ackItem(status);
        return true;
    }
    case WM_DDE_EXECUTE: {
        if (!isBlock(hi) || (i->flags & CBF_FAIL_EXECUTES)) { ack(0, hi); return true; }
        u32 size = kernel::globalSize(hi);
        if (auto it = g_wireSize.find(hi); it != g_wireSize.end()) {
            if (partnerConv(*c) && it->second <= size) size = it->second;
        }
        u32 h = newData(*i, hi, size, 0, 0, true).h;
        if (Data* d = dataPtr(h)) { d->borrowed = d->readOnly = true; d->freeMem = false; }
        CurrentXact cur(c, XTYP_EXECUTE, 0, 0);
        u32 r = callback(i, XTYP_EXECUTE, 0, c->h, c->topic, 0, h, 0, 0);
        freeData(h);
        if (r == CBR_BLOCK && c->alive) return false;
        g_wireSize.erase(hi);
        ack(u16(r) & (DDE_FACK | DDE_FBUSY | DDE_FAPPSTATUS), hi);
        return true;
    }
    case WM_DDE_ADVISE: {
        Bytes b = blockBytes(lo);
        if (b.size() < 4 || (i->flags & CBF_FAIL_ADVISES)) { ackItem(0); return true; }
        u16 flags = u16(b[0] | b[1] << 8), fmt = u16(b[2] | b[3] << 8);
        CurrentXact cur(c, XTYP_ADVSTART, fmt, hi);
        u32 r = callback(i, XTYP_ADVSTART, fmt, c->h, c->topic, hi, 0, 0, 0);
        if (r == CBR_BLOCK && c->alive) return false;
        if (!u16(r) || !c->alive || c->terminated) { ackItem(0); return true; }
        Link* l = findLink(*c, hi, fmt);
        if (!l) { c->links.push_back({}); l = &c->links.back(); l->item = holdAtom(hi); l->fmt = fmt; }
        l->noData = flags & DDE_FDEFERUPD;
        l->ackReq = flags & DDE_FACKREQ;
        l->waiting = l->dirty = false;
        monitorLink(*c, *l, true);
        freeBlock(lo);
        ackItem(DDE_FACK);
        return true;
    }
    case WM_DDE_UNADVISE: {
        CurrentXact cur(c, XTYP_ADVSTOP, lo, hi);
        bool known = std::any_of(c->links.begin(), c->links.end(), [&](const Link& l) { return (!hi || l.item == hi) && (!lo || l.fmt == lo); });
        stopLinks(c, hi, lo);
        if (!ack(known || !hi ? DDE_FACK : 0, hi)) dropAtom(hi);
        return true;
    }
    case WM_DDE_ACK: {                          // answer to advise data
        for (Link& l : c->links) {
            if (l.item != hi || !l.waiting) continue;
            l.waiting = false;
            if (!(lo & DDE_FACK) && l.sentMem) { g_wireSize.erase(l.sentMem); freeWire(l.sentMem); }
            l.sentMem = 0;
            if (l.dirty) { l.dirty = false; sendAdvise(c, l.item, l.fmt, CADV_LATEACK, nullptr); }
            break;
        }
        dropAtom(hi);
        return true;
    }
    default: discardIncoming(in); return true;
    }
}

bool process(const ConvRef& c, const Incoming& in) {
    if (in.completed) {
        Xact& x = *in.completed;
        XactRef outer = std::exchange(c->completing, in.completed);
        if (Data* d = dataPtr(x.type == XTYP_REQUEST ? x.result : 0)) d->borrowed = true;
        u32 r = callback(c->inst, XTYP_XACT_COMPLETE, x.fmt, c->h, c->topic, x.type == XTYP_EXECUTE ? 0 : x.item, x.result, x.id, x.status);
        c->completing = outer;
        if (r == CBR_BLOCK && c->alive) return false;
        discardIncoming(in);
        return true;
    }
    return c->client ? clientMessage(c, in) : serverMessage(c, in);
}

// Would handling this message call the program with a transaction that may be held back?
bool blockable(const Conv& c, const Incoming& in) {
    if (in.completed || !c.client) return in.msg != WM_DDE_ACK;
    if (c.queue.empty() || !matches(*c.queue.front(), in.msg, lo16(in.lp), hi16(in.lp))) return in.msg == WM_DDE_DATA;
    return false;                               // its completion is held back instead
}

void afterCallback(Conv& c) { if (c.blockNext) { c.blockNext = false; c.blocked = true; } }

void deliver(const ConvRef& c, Incoming in) {
    if ((c->blocked || !c->pending.empty()) && blockable(*c, in)) { c->pending.push_back(std::move(in)); return; }
    bool counts = blockable(*c, in);
    if (!process(c, in)) { c->blocked = true; c->pending.push_front(std::move(in)); return; }
    if (counts) afterCallback(*c);
}
void runPending(const ConvRef& c) {
    while (c->alive && !c->terminated && !c->blocked && !c->pending.empty()) {
        Incoming in = c->pending.front();
        c->pending.pop_front();
        if (!process(c, in)) { c->blocked = true; c->pending.push_front(std::move(in)); return; }
        afterCallback(*c);
    }
}

// ==== establishing conversations ==================================================================
u32 packPair(ATOM16 lo, ATOM16 hi) { return make32(lo, hi); }

void serverConnect(const InstRef& i, HWND16 client, ATOM16 reqSvc, ATOM16 svc, ATOM16 topic, bool self) {
    HWND16 hwnd = newConvWindow(*i);
    if (!hwnd) { setError(*i, DMLERR_LOW_MEMORY); return; }
    ConvRef c = newConv(i, hwnd, false);
    c->partner = client;
    c->svcPartner = holdAtom(svc);
    c->svcReq = holdAtom(reqSvc ? reqSvc : svc);
    c->topic = holdAtom(topic);
    c->self = self;
    for (auto& [h, o] : g_convs) if (o->client && o->hwnd == client && o->alive) std::memcpy(c->context, o->context, kContextSize);
    user::sendMsg(client, WM_DDE_ACK, hwnd, packPair(holdAtom(c->svcReq), holdAtom(topic)));
    if (!g_convs.count(c->h) || i->dead) return;
    monitorConv(*c, true);
    if (!(i->flags & CBF_SKIP_CONNECT_CONFIRMS))
        callback(i, XTYP_CONNECT_CONFIRM, 0, c->h, c->topic, svc, 0, 0, self);
}

void onInitiate(const InstRef& i, HWND16 client, u32 lp) {
    if (i->monitor || (i->flags & (CBF_FAIL_CONNECTIONS | APPCMD_CLIENTONLY)) || i->holdInits || !user::wnd(client)) return;
    ATOM16 req = lo16(lp), topic = hi16(lp), svc = req;
    if (req) {
        auto s = std::find_if(i->services.begin(), i->services.end(), [&](const Service& x) { return x.base == req || x.inst == req; });
        if (s != i->services.end()) svc = s->base;
        else if (i->filter) return;
    } else if (i->filter && i->services.empty()) return;

    ConvRef peer;
    for (auto& [h, o] : g_convs) if (o->client && o->hwnd == client && o->alive) peer = o;
    if (ConvRef c = connecting(client)) peer = c;
    bool self = peer && peer->inst == i;
    if (self && (i->flags & CBF_FAIL_SELFCONNECTIONS)) return;
    api::Scratch cc(kContextSize);
    if (peer) std::memcpy(mem::ptr(cc, kContextSize), peer->context, kContextSize);
    u32 ctx = peer ? cc.ptr().v : 0;

    // The two atoms belong to the sender and go away when the broadcast is over.
    struct Hold { ATOM16 a, b; Hold(ATOM16 x, ATOM16 y) : a(holdAtom(x)), b(holdAtom(y)) {} ~Hold() { dropAtom(a); dropAtom(b); } } hold(svc, topic);
    if (svc && topic) {
        if (u16(callback(i, XTYP_CONNECT, 0, 0, topic, svc, 0, ctx, self)) && !i->dead) serverConnect(i, client, req, svc, topic, self);
        return;
    }
    u32 h = callback(i, XTYP_WILDCONNECT, 0, 0, topic, svc, 0, ctx, self);
    Data* d = dataPtr(h);
    if (!d || d->inst != i->id) return;
    Bytes b = dataBytes(*d);
    if (!d->appOwned) freeData(h);
    std::vector<std::pair<ATOM16, ATOM16>> pairs;
    for (size_t o = 0; o + kHszPair <= b.size(); o += kHszPair) {
        ATOM16 s = ATOM16(b[o] | b[o + 1] << 8), t = ATOM16(b[o + 4] | b[o + 5] << 8);
        if (!s || !t) break;
        if ((svc && s != svc) || (topic && t != topic)) continue;
        pairs.push_back({holdAtom(s), holdAtom(t)});
    }
    for (auto& [s, t] : pairs) {
        if (!i->dead && user::wnd(client)) serverConnect(i, client, req, s, t, self);
        dropAtom(s); dropAtom(t);
    }
}

// WM_DDE_ACK while WM_DDE_INITIATE is being sent. It arrives by SendMessage.
void onInitAck(HWND16 hwnd, HWND16 server, u32 lp) {
    ATOM16 svc = lo16(lp), topic = hi16(lp);
    struct Drop { ATOM16 a, b; ~Drop() { dropAtom(a); dropAtom(b); } } drop{svc, topic};
    ConvRef proto = connecting(hwnd);
    if (!proto || !user::wnd(server)) return;
    std::vector<ConvRef>& found = g_connecting[hwnd]->found;
    bool list = proto->list != 0;
    bool dup = std::any_of(found.begin(), found.end(), [&](const ConvRef& o) { return o->partner == server; });
    if (dup) return;
    if (!list && !found.empty()) { user::postMsg(server, WM_DDE_TERMINATE, hwnd, 0); return; }
    if (list) {
        // A refreshed list keeps the conversations it has.
        const user::Wnd* sw = user::wnd(server);
        for (auto& [h, o] : g_convs) {
            if (o->list != proto->list || !o->alive || o->hwnd == hwnd || o->svcPartner != svc || o->topic != topic) continue;
            const user::Wnd* ow = user::wnd(o->partner);
            if (ow && ow->task == sw->task && (o->partner == server || ow->parent == sw->parent)) { user::postMsg(server, WM_DDE_TERMINATE, hwnd, 0); return; }
        }
    }
    ConvRef c = newConv(proto->inst, hwnd, true);
    c->partner = server;
    c->svcPartner = holdAtom(svc);
    c->svcReq = holdAtom(proto->svcReq);
    c->topic = holdAtom(topic);
    c->list = proto->list;
    std::memcpy(c->context, proto->context, kContextSize);
    if (Conv* p = partnerConv(*c)) c->self = p->inst == c->inst;
    found.push_back(c);
}

std::vector<ConvRef> connect(const InstRef& i, ATOM16 svc, ATOM16 topic, FarPtr ctx, u32 list) {
    HWND16 hwnd = newConvWindow(*i);
    if (!hwnd) { setError(*i, DMLERR_LOW_MEMORY); return {}; }
    ConvRef proto = newConv(i, hwnd, true);
    proto->svcReq = holdAtom(svc);
    proto->topic = holdAtom(topic);
    proto->list = list;
    if (ctx && mem::valid(ctx, kContextSize)) std::memcpy(proto->context, mem::ptr(ctx, kContextSize), kContextSize);
    Connecting mine{proto, {}};
    {
        struct Scope {
            HWND16 h; ATOM16 a, t;
            ~Scope() { g_connecting.erase(h); dropAtom(a); dropAtom(t); }
        } scope{hwnd, holdAtom(svc), holdAtom(topic)};
        g_connecting[hwnd] = &mine;
        user::sendMsg(HWND_BROADCAST, WM_DDE_INITIATE, hwnd, packPair(scope.a, scope.t));
    }
    std::vector<ConvRef>& result = mine.found;
    std::erase_if(result, [](const ConvRef& c) { return !c->alive || c->terminated; });
    if (g_convs.count(proto->h)) eraseConv(proto);       // the window lives on when somebody answered
    for (const ConvRef& c : result) monitorConv(*c, true);
    return std::move(result);
}

// ==== window procedures ===========================================================================
void runEvents(const InstRef& i) {
    while (!i->events.empty() && !i->dead) {
        Event e = std::move(i->events.front());
        i->events.pop_front();
        if (e.kind == Event::Monitor) {
            if (u16 mem = newDataBlock(0, 0, e.data.data(), u32(e.data.size()))) {
                u32 h = newData(*i, mem, u32(e.data.size()), 0, 0, false).h;
                if (Data* d = dataPtr(h)) d->borrowed = d->readOnly = true;
                callback(i, XTYP_MONITOR, 0, 0, 0, 0, h, 0, e.mf);
                freeData(h);
            }
        } else {
            bool reg = e.kind == Event::Register;
            if (!(i->flags & (reg ? CBF_SKIP_REGISTRATIONS : CBF_SKIP_UNREGISTRATIONS)))
                callback(i, reg ? XTYP_REGISTER : XTYP_UNREGISTER, 0, 0, e.base, e.inst, 0, 0, 0);
        }
        for (ATOM16 a : e.atoms) dropAtom(a);
    }
}

u32 frameProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (msg == WM_DDE_INITIATE || msg == UM_EVENT) {
        InstRef i;
        for (auto& [id, x] : g_insts) if (x->frame == h && !x->dead) i = x;
        if (!i) return 0;
        if (msg == WM_DDE_INITIATE) onInitiate(i, wp, lp);
        else runEvents(i);
        return 0;
    }
    if (msg == WM_TIMER) return 0;
    return user::defWindowProc(h, msg, wp, lp);
}

u32 convProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (msg == UM_RUN) {
        std::vector<ConvRef> v;
        for (auto& [id, c] : g_convs) if (c->hwnd == h) v.push_back(c);
        for (ConvRef& c : v) runPending(c);
        return 0;
    }
    if (msg < WM_DDE_FIRST || msg > WM_DDE_LAST) return user::defWindowProc(h, msg, wp, lp);
    if (msg == WM_DDE_INITIATE) return 0;
    ConvRef c;
    for (auto& [id, x] : g_convs) if (x->hwnd == h && x->partner == wp && x->partner) c = x;
    if (!c) {
        if (msg == WM_DDE_ACK && g_connecting.count(h)) onInitAck(h, wp, lp);
        else { Incoming in; in.msg = msg; in.from = wp; in.lp = lp; discardIncoming(in); }
        return 0;
    }
    if (msg == WM_DDE_TERMINATE) {
        if (!c->zombie && !c->pending.empty() && !c->blocked) runPending(c);
        partnerGone(c);
        return 0;
    }
    Incoming in;
    in.msg = msg; in.from = wp; in.lp = lp;
    if (!c->alive || c->terminated) { discardIncoming(in); return 0; }
    deliver(c, in);
    return 0;
}

// ==== waiting for synchronous transactions ========================================================
bool filterMessage(user::Msg& m) {
    if (!user::hasHook(s16(WH_MSGFILTER)) && !user::hasHook(WH_SYSMSGFILTER)) return false;
    api::Scratch s(18);
    user::writeMsg(s, m);
    return u16(call("USER", 123, api::Args().p(s).w(MSGF_DDEMGR))) != 0;
}

enum class Wait { Done, Timeout, Quit };
Wait waitFor(const InstRef& i, u32 ms, const std::function<bool()>& done) {
    struct Active { Instance& i; explicit Active(Instance& i_) : i(i_) { i.syncActive = true; } ~Active() { i.syncActive = false; } } active(*i);
    const auto end = Clock::now() + milliseconds(ms);
    Wait result = Wait::Done;
    u16 armed = 0;
    while (!done()) {
        auto left = std::chrono::duration_cast<milliseconds>(end - Clock::now()).count();
        if (left <= 0) { result = Wait::Timeout; break; }
        if (u16 want = u16(std::clamp<s64>(left, 10, 60000)); !armed || left <= 60000) {
            user::setTimer(i->frame, kWaitTimer, want, FarPtr());
            armed = want;
        }
        user::Msg m;
        if (!user::getMsg(m, 0, 0, 0)) {
            // The program is quitting; its own message loop must see that too.
            call("USER", 6, api::Args().w(m.wParam));
            result = Wait::Quit;
            break;
        }
        if (m.hwnd == i->frame && m.message == WM_TIMER) continue;
        if (filterMessage(m)) continue;
        user::translateMsg(m);
        user::dispatchMsg(m);
    }
    if (!i->dead) user::killTimer(i->frame, kWaitTimer);
    return result;
}

// ==== instances ===================================================================================
void broadcastService(const Service& s, bool reg) {
    for (auto& [id, i] : g_insts) {
        if (i->dead || i->monitor) continue;
        Event e;
        e.kind = reg ? Event::Register : Event::Unregister;
        e.base = s.base; e.inst = s.inst;
        e.atoms = {holdAtom(s.base), holdAtom(s.inst)};
        i->events.push_back(std::move(e));
        user::postMsg(i->frame, UM_EVENT, 0, 0);
    }
}
void unregisterServices(Instance& i, ATOM16 which) {
    for (Service& s : i.services) {
        if (which && s.base != which && s.inst != which) continue;
        broadcastService(s, false);
        dropAtom(s.base); dropAtom(s.inst);
        s.base = 0;
    }
    std::erase_if(i.services, [](const Service& s) { return !s.base; });
}

void freeInstance(const InstRef& i) {
    i->dead = true;
    unregisterServices(*i, 0);
    for (ConvRef& c : convsOf(*i)) if (g_convs.count(c->h)) eraseConv(c);
    std::erase_if(g_lists, [&](const auto& l) { return l.second == i->id; });
    std::vector<u32> data;
    for (auto& [h, d] : g_data) if (d.inst == i->id) data.push_back(h);
    for (u32 h : data) freeData(h);
    for (auto& [a, n] : i->strings) { monitorString(*i, MH_CLEANUP, a); while (n-- > 0) dropAtom(a); }
    i->strings.clear();
    for (Event& e : i->events) for (ATOM16 a : e.atoms) dropAtom(a);
    i->events.clear();
    for (u32& h : i->hooks) if (h) { call("USER", 292, api::Args().d(h)); h = 0; }
    HWND16 f = i->frame;
    i->frame = 0;
    g_insts.erase(i->id);
    if (user::wnd(f)) user::destroyWindow(f);
}

void taskExit(Task& t) {
    std::vector<InstRef> mine;
    for (auto& [id, i] : g_insts) if (i->task == &t) mine.push_back(i);
    for (InstRef& i : mine) {
        i->dead = true;                          // no callbacks into a program that is gone
        for (ConvRef& c : convsOf(*i))
            if (!c->sentTerminate) { c->sentTerminate = true; postTo(*c, WM_DDE_TERMINATE, 0, 0); }
        freeInstance(i);
    }
    // Partners that ended without a WM_DDE_TERMINATE.
    for (auto& [h, c] : g_convs) {
        user::Wnd* p = user::wnd(c->partner);
        if (c->partner && (!p || p->task == &t)) user::postMsg(c->hwnd, WM_DDE_TERMINATE, c->partner, 0);
    }
}

// ==== API =========================================================================================
u16 aInitialize(FarPtr pid, FarPtr proc, u32 afCmd, u32) {
    if (!mem::valid(pid, 4, true)) return DMLERR_INVALIDPARAMETER;
    const u32 old = mem::rd32(pid);
    if (old) {                                   // change the flags of an existing instance
        InstRef i = instance(old);
        if (!i) return DMLERR_INVALIDPARAMETER;
        if (i->monitor != ((afCmd & APPCLASS_MASK) == APPCLASS_MONITOR)) return DMLERR_DLL_USAGE;
        i->flags = i->monitor ? afCmd : (afCmd & ~APPCMD_CLIENTONLY) | (i->flags & APPCMD_CLIENTONLY & afCmd);
        return DMLERR_NO_ERROR;
    }
    if (!proc || (!api::isHostEntry(proc) && !mem::valid(proc))) return DMLERR_INVALIDPARAMETER;
    const bool monitor = (afCmd & APPCLASS_MASK) == APPCLASS_MONITOR;
    if (monitor && std::count_if(g_insts.begin(), g_insts.end(), [](const auto& x) { return x.second->monitor; }) >= MAX_MONITORS)
        return DMLERR_DLL_USAGE;

    user::registerBuiltinClass("DDEML Instance", 0, &frameProc, 0, 0);
    user::registerBuiltinClass("DDEML Conversation", 0, &convProc, 0, 0);
    user::CreateParams p;
    p.className = "DDEML Instance";
    p.style = WS_POPUP;
    p.hInst = sched::cur()->hInst;
    HWND16 frame = user::createWindow(p);
    if (!frame) return DMLERR_SYS_ERROR;
    auto i = std::make_shared<Instance>();
    i->id = newHandle(frame);
    i->task = sched::cur();
    i->proc = proc;
    i->flags = afCmd;
    i->frame = frame;
    i->monitor = monitor;
    i->holdInits = afCmd & APPCMD_FILTERINITS;
    g_insts[i->id] = i;
    if (afCmd & MF_SENDMSGS && monitor) i->hooks[0] = call("USER", 291, api::Args().w(WH_CALLWNDPROC).p(api::lookup("DDEML", u16(34))).w(0).w(0));
    if (afCmd & MF_POSTMSGS && monitor) i->hooks[1] = call("USER", 291, api::Args().w(WH_GETMESSAGE).p(api::lookup("DDEML", u16(35))).w(0).w(0));
    mem::wr32(pid, i->id);
    return DMLERR_NO_ERROR;
}

u16 aUninitialize(u32 id) {
    InstRef i = instance(id);
    if (!i) return 0;
    for (ConvRef& c : convsOf(*i)) hangUp(c);
    // Give the partners a moment to say goodbye, so that nothing they sent is lost half way.
    const auto end = Clock::now() + milliseconds(200);
    for (;;) {
        std::vector<ConvRef> left = convsOf(*i);
        std::erase_if(left, [](const ConvRef& c) { return !user::wnd(c->partner); });
        if (left.empty() || Clock::now() >= end || i->inCallback) break;
        user::Msg m;
        if (user::peekMsg(m, left.front()->hwnd, WM_DDE_FIRST, WM_DDE_LAST, true)) user::dispatchMsg(m);
    }
    freeInstance(i);
    return 1;
}

u16 aGetLastError(u32 id) {
    InstRef i = instance(id);
    if (!i) return DMLERR_INVALIDPARAMETER;
    return std::exchange(i->lastError, u16(0));
}

// ---- strings -------------------------------------------------------------------------------------
u32 aCreateStringHandle(u32 id, FarPtr psz, s16) {
    InstRef i = instance(id);
    if (!i) return 0;
    if (!mem::valid(psz)) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    std::string s = mem::str(psz, 256);
    if (s.empty()) return 0;
    if (s.size() > 255) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    ATOM16 a = kernel::globalAddAtom(s);
    if (!a) { setError(*i, DMLERR_SYS_ERROR); return 0; }
    i->strings[a]++;
    monitorString(*i, MH_CREATE, a);
    return a;
}
u16 aFreeStringHandle(u32 id, u32 hsz) {
    InstRef i = instance(id);
    ATOM16 a = atomOf(hsz);
    if (!i || !a || atomName(a).empty()) return 0;
    monitorString(*i, MH_DELETE, a);
    auto it = i->strings.find(a);
    if (it == i->strings.end()) return 1;        // handed out by a callback: not the program's to free
    if (--it->second == 0) i->strings.erase(it);
    dropAtom(a);
    return 1;
}
u16 aKeepStringHandle(u32 id, u32 hsz) {
    InstRef i = instance(id);
    ATOM16 a = atomOf(hsz);
    if (!i || !a || atomName(a).empty()) return 0;
    holdAtom(a);
    i->strings[a]++;
    monitorString(*i, MH_KEEP, a);
    return 1;
}
u32 aQueryString(u32 id, u32 hsz, FarPtr buf, u32 cap, s16) {
    InstRef i = instance(id);
    if (!i) return 0;
    std::string s = atomName(atomOf(hsz));
    if (!buf) return u32(s.size());
    if (!cap) return 0;
    if (!mem::valid(buf, u32(std::min<size_t>(cap, s.size() + 1)), true)) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    return u32(mem::putStr(buf, s, cap));
}
s16 aCmpStringHandles(u32 a, u32 b) { return a == b ? 0 : a < b ? -1 : 1; }

// ---- data handles --------------------------------------------------------------------------------
u32 aCreateDataHandle(u32 id, FarPtr src, u32 cb, u32 off, u32 item, u16 fmt, u16 afCmd) {
    InstRef i = instance(id);
    if (!i) return 0;
    if (cb > 0x00FFFFF0 || off > 0x00FFFFF0 || (src && cb && !mem::valid(src))) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    const u32 total = cb + off;
    const bool exec = !fmt;                      // command strings have neither format nor item
    u16 mem = exec ? newBlock(nullptr, total) : newDataBlock(0, fmt, nullptr, total);
    if (!mem) { setError(*i, DMLERR_MEMORY_ERROR); return 0; }
    if (src && cb) {
        const u8* from = mem::hugePtr(src, cb);
        FarPtr p = kernel::globalLock(mem);
        std::memcpy(mem::hugePtr(p, total + (exec ? 0 : 4)) + off + (exec ? 0 : 4), from, cb);
        kernel::globalUnlock(mem);
    }
    Data& d = newData(*i, mem, total, exec ? 0 : atomOf(item), fmt, exec);
    d.appOwned = afCmd & HDATA_APPOWNED;
    return d.h;
}

Data* checkData(u32 h) {
    Data* d = dataPtr(h);
    return d && isBlock(d->mem) ? d : nullptr;
}
u32 aAddData(u32 h, FarPtr src, u32 cb, u32 off) {
    Data* d = checkData(h);
    if (!d) return 0;
    InstRef i = instance(d->inst);
    if (d->readOnly || cb > 0x00FFFFF0 || off > 0x00FFFFF0 || (cb && src && !mem::valid(src))) { if (i) setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    const u32 total = std::max(d->size, cb + off);
    if (total > d->size) {
        u16 n = kernel::globalReAlloc(d->mem, total + d->head(), GMEM_MOVEABLE | GMEM_ZEROINIT);
        if (!n) { if (i) setError(*i, DMLERR_MEMORY_ERROR); return 0; }
        d->mem = n;
        d->size = total;
    }
    if (src && cb) {
        const u8* from = mem::hugePtr(src, cb);
        FarPtr p = kernel::globalLock(d->mem);
        std::memmove(mem::hugePtr(p, total + d->head()) + d->head() + off, from, cb);
        kernel::globalUnlock(d->mem);
    }
    return h;
}
u32 aGetData(u32 h, FarPtr dst, u32 cap, u32 off) {
    Data* d = checkData(h);
    if (!d) return 0;
    if (!dst) return d->size;
    if (off >= d->size) return 0;
    const u32 n = std::min(cap, d->size - off);
    if (!n) return 0;
    if (!mem::valid(dst)) { if (InstRef i = instance(d->inst)) setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    FarPtr p = kernel::globalLock(d->mem);
    const u8* from = mem::hugePtr(p, d->size + d->head()) + d->head() + off;
    std::memcpy(mem::hugePtr(dst, n), from, n);
    kernel::globalUnlock(d->mem);
    return n;
}
FarPtr aAccessData(u32 h, FarPtr pcb) {
    Data* d = checkData(h);
    if (!d) return {};
    FarPtr p = kernel::globalLock(d->mem);
    if (!p) return {};
    d->locks++;
    if (pcb && mem::valid(pcb, 4, true)) mem::wr32(pcb, d->size);
    return p + int(d->head());
}
u16 aUnaccessData(u32 h) {
    Data* d = checkData(h);
    if (!d) return 0;
    if (d->locks) { d->locks--; kernel::globalUnlock(d->mem); }
    return 1;
}
u16 aFreeDataHandle(u32 h) {
    Data* d = dataPtr(h);
    if (!d) return 0;
    if (!d->borrowed) freeData(h);
    return 1;
}

// ---- conversations -------------------------------------------------------------------------------
u32 aConnect(u32 id, u32 svc, u32 topic, FarPtr ctx) {
    InstRef i = instance(id);
    if (!i) return 0;
    if (i->monitor) { setError(*i, DMLERR_DLL_USAGE); return 0; }
    std::vector<ConvRef> v = connect(i, atomOf(svc), atomOf(topic), ctx, 0);
    if (i->dead) return 0;
    if (v.empty()) { setError(*i, DMLERR_NO_CONV_ESTABLISHED); return 0; }
    return v.front()->h;
}
std::vector<ConvRef> members(u32 list) {
    std::vector<ConvRef> v;
    for (auto& [h, c] : g_convs) if (c->list == list && c->alive && c->partner) v.push_back(c);
    std::sort(v.begin(), v.end(), [](const ConvRef& a, const ConvRef& b) { return hi16(a->h) < hi16(b->h); });
    return v;
}
u32 aConnectList(u32 id, u32 svc, u32 topic, u32 old, FarPtr ctx) {
    InstRef i = instance(id);
    if (!i) return 0;
    if (i->monitor) { setError(*i, DMLERR_DLL_USAGE); return 0; }
    u32 list = old;
    if (old) {
        auto it = g_lists.find(old);
        if (it == g_lists.end() || it->second != id) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    } else {
        list = newHandle(i->frame);
        g_lists[list] = id;
    }
    connect(i, atomOf(svc), atomOf(topic), ctx, list);
    if (i->dead) return 0;
    if (members(list).empty()) {
        g_lists.erase(list);
        setError(*i, DMLERR_NO_CONV_ESTABLISHED);
        return 0;
    }
    return list;
}
u32 aQueryNextServer(u32 list, u32 prev) {
    auto it = g_lists.find(list);
    if (it == g_lists.end()) return 0;
    InstRef i = instance(it->second);
    std::vector<ConvRef> v = members(list);
    if (!prev) return v.empty() ? 0 : v.front()->h;
    for (size_t n = 0; n < v.size(); n++) if (v[n]->h == prev) return n + 1 < v.size() ? v[n + 1]->h : 0;
    if (i) setError(*i, DMLERR_INVALIDPARAMETER);
    return 0;
}
u16 aDisconnectList(u32 list) {
    if (!g_lists.count(list)) return 0;
    for (ConvRef& c : members(list)) hangUp(c);
    g_lists.erase(list);
    return 1;
}
u16 aDisconnect(u32 h) {
    ConvRef c = conv(h);
    if (!c) { badConv(DMLERR_NO_CONV_ESTABLISHED); return 0; }
    hangUp(c);
    return 1;
}
u32 aReconnect(u32 h) {
    ConvRef c = conv(h);
    if (!c || !c->client) { badConv(DMLERR_NO_CONV_ESTABLISHED); return 0; }
    InstRef i = c->inst;
    struct Want { ATOM16 item; u16 fmt; bool noData, ackReq; };
    std::vector<Want> links;
    for (Link& l : c->links) links.push_back({holdAtom(l.item), l.fmt, l.noData, l.ackReq});
    ATOM16 svc = holdAtom(c->svcPartner), topic = holdAtom(c->topic);
    api::Scratch ctx(kContextSize);
    std::memcpy(mem::ptr(ctx, kContextSize), c->context, kContextSize);
    std::vector<ConvRef> v = connect(i, svc, topic, ctx, 0);
    dropAtom(svc); dropAtom(topic);
    if (v.empty() || i->dead) {
        for (Want& w : links) dropAtom(w.item);
        if (!i->dead) setError(*i, DMLERR_NO_CONV_ESTABLISHED);
        return 0;
    }
    ConvRef n = v.front();
    n->user = c->user;
    for (Want& w : links) {                      // renew the advise loops, without telling the program
        Pack p;
        p.w(u16((w.ackReq ? DDE_FACKREQ : 0) | (w.noData ? DDE_FDEFERUPD : 0))).w(w.fmt);
        auto x = std::make_shared<Xact>();
        x->type = XTYP_ADVSTART; x->fmt = w.fmt; x->item = w.item; x->noData = w.noData; x->ackReq = w.ackReq;
        x->mem = newBlock(p.b);
        x->sync = true;
        n->queue.push_back(x);
    }
    startNext(n);
    return n->h;
}

XactRef findXact(const Conv& c, u32 id) {
    for (const XactRef& x : c.queue) if (id == QID_SYNC ? x->sync : x->id == id && !x->sync) return x;
    if (id != QID_SYNC && c.completing && c.completing->id == id) return c.completing;
    for (const Incoming& in : c.pending) if (in.completed && in.completed->id == id) return in.completed;
    return nullptr;
}

u16 aQueryConvInfo(u32 h, u32 id, FarPtr out) {
    ConvRef c = conv(h);
    if (!c) { badConv(DMLERR_NO_CONV_ESTABLISHED); return 0; }
    if (!mem::valid(out, 4, true)) { setError(*c->inst, DMLERR_INVALIDPARAMETER); return 0; }
    XactRef x = findXact(*c, id);
    if (id != QID_SYNC && id && !x) { setError(*c->inst, DMLERR_UNFOUND_QUEUE_ID); return 0; }
    const Conv* o = partnerConv(*c);
    u16 st = 0;
    if (!c->terminated) st |= ST_CONNECTED; else st |= ST_TERMINATED;
    if (!c->links.empty()) st |= ST_ADVISE;
    if (o) st |= ST_ISLOCAL;
    if (c->blocked) st |= ST_BLOCKED;
    if (c->blockNext) st |= ST_BLOCKNEXT;
    if (c->client) st |= ST_CLIENT;
    if (c->list) st |= ST_INLIST;
    if (c->self) st |= ST_ISSELF;
    Pack p;
    p.d(kConvInfoSize).d(x && id != QID_SYNC ? x->user : c->user).d(o ? o->h : 0).d(c->svcPartner).d(c->svcReq).d(c->topic);
    if (x) p.d(x->item).w(x->fmt).w(x->type);
    else p.d(c->curItem).w(c->curFmt).w(c->curType);
    p.w(st).w(!x ? XST_CONNECTED : !x->done ? x->state : x->ok ? XST_CONNECTED : XST_INCOMPLETE).w(x ? x->error : c->inst->lastError).d(c->list);
    p.b.insert(p.b.end(), c->context, c->context + kContextSize);
    u32 want = mem::rd32(out), n = kConvInfoSize;
    if (want >= 8 && want < n) n = want;
    if (!mem::valid(out, n, true)) { setError(*c->inst, DMLERR_INVALIDPARAMETER); return 0; }
    std::memcpy(mem::ptr(out, n), p.b.data(), n);
    return u16(n);
}
u16 aSetUserHandle(u32 h, u32 id, u32 user) {
    ConvRef c = conv(h);
    if (!c) { badConv(DMLERR_NO_CONV_ESTABLISHED); return 0; }
    if (id == QID_SYNC) { c->user = user; return 1; }
    XactRef x = findXact(*c, id);
    if (!x) { setError(*c->inst, DMLERR_UNFOUND_QUEUE_ID); return 0; }
    x->user = user;
    return 1;
}

u32 aClientTransaction(FarPtr pData, u32 cb, u32 h, u32 item, u16 fmt, u16 type, u32 timeout, FarPtr pResult) {
    if (pResult && !mem::valid(pResult, 4, true)) pResult = {};
    if (pResult) mem::wr32(pResult, 0);
    ConvRef c = conv(h);
    if (!c) { badConv(DMLERR_INVALIDPARAMETER); return 0; }
    InstRef i = c->inst;
    auto fail = [&](u16 err) { setError(*i, err); return u32(0); };
    if (c->terminated) return fail(DMLERR_NO_CONV_ESTABLISHED);
    if (!c->client) return fail(DMLERR_INVALIDPARAMETER);
    const bool sync = timeout != TIMEOUT_ASYNC;
    if (sync && i->syncActive) return fail(DMLERR_REENTRANCY);

    auto x = std::make_shared<Xact>();
    x->sync = sync;
    x->noData = type & XTYPF_NODATA;
    x->ackReq = type & XTYPF_ACKREQ;
    x->type = type & u16(~(XTYPF_NODATA | XTYPF_ACKREQ));
    x->fmt = fmt;
    x->item = atomOf(item);
    if (x->item && atomName(x->item).empty()) return fail(DMLERR_INVALIDPARAMETER);
    switch (x->type) {
    case XTYP_REQUEST:
        if (!x->item || !fmt) return fail(DMLERR_INVALIDPARAMETER);
        break;
    case XTYP_ADVSTART: {
        if (!x->item || !fmt) return fail(DMLERR_INVALIDPARAMETER);
        Pack p;
        p.w(u16((x->ackReq ? DDE_FACKREQ : 0) | (x->noData ? DDE_FDEFERUPD : 0))).w(fmt);
        if (!(x->mem = newBlock(p.b))) return fail(DMLERR_MEMORY_ERROR);
        break;
    }
    case XTYP_ADVSTOP: break;
    case XTYP_POKE:
    case XTYP_EXECUTE: {
        const bool exec = x->type == XTYP_EXECUTE;
        if (exec) { x->item = 0; x->fmt = 0; }
        else if (!x->item || !fmt) return fail(DMLERR_INVALIDPARAMETER);
        if (cb == 0xFFFFFFFF) {                  // pData is a data handle
            Data* d = checkData(pData.v);
            if (!d || d->inst != i->id) return fail(DMLERR_INVALIDPARAMETER);
            if (exec == d->execute) x->mem = takeWire(pData.v, DDE_FRELEASE);
            else {                               // made for the other kind: rebuild the block
                Bytes b = dataBytes(*d);
                x->mem = exec ? newBlock(b) : newDataBlock(DDE_FRELEASE, fmt, b.data(), u32(b.size()));
                g_wireSize[x->mem] = u32(b.size());
                if (!d->appOwned) freeData(pData.v);
            }
        } else {
            if (!pData || !mem::valid(pData) || cb > 0x00FFFFF0) return fail(DMLERR_INVALIDPARAMETER);
            const u8* from = cb ? mem::hugePtr(pData, cb) : nullptr;
            x->mem = exec ? newBlock(from, cb) : newDataBlock(DDE_FRELEASE, fmt, from, cb);
            if (x->mem) g_wireSize[x->mem] = cb;
        }
        if (!x->mem) return fail(DMLERR_MEMORY_ERROR);
        break;
    }
    default: return fail(DMLERR_INVALIDPARAMETER);
    }
    if (x->item) holdAtom(x->item);
    if (!i->nextXact || i->nextXact == QID_SYNC) i->nextXact = 1;
    x->id = i->nextXact++;
    c->queue.push_back(x);
    if (!sync && pResult) mem::wr32(pResult, x->id);
    if (c->queue.front() == x) startNext(c);
    if (!sync) return 1;

    Wait w = waitFor(i, timeout, [&] { return x->done || i->dead || !c->alive || !user::wnd(c->partner); });
    if (i->dead) return 0;
    if (!x->done) {
        u16 err = 0;
        if (w == Wait::Done) err = DMLERR_SERVER_DIED;
        else switch (x->type) {
        case XTYP_REQUEST: err = DMLERR_DATAACKTIMEOUT; break;
        case XTYP_POKE: err = DMLERR_POKEACKTIMEOUT; break;
        case XTYP_EXECUTE: err = DMLERR_EXECACKTIMEOUT; break;
        case XTYP_ADVSTART: err = DMLERR_ADVACKTIMEOUT; break;
        default: err = DMLERR_UNADVACKTIMEOUT; break;
        }
        std::erase(c->queue, x);
        if (x->sent) c->abandoned.push_back(x); else dropXact(*x);
        if (w == Wait::Done && c->alive) partnerGone(c); else if (c->alive) startNext(c);
        return i->dead ? 0 : fail(err);
    }
    if (pResult && mem::valid(pResult, 4, true)) mem::wr32(pResult, x->status);
    dropXact(*x);
    if (x->ok) return x->result;
    return fail(x->error ? x->error : u16(DMLERR_NOTPROCESSED));
}

u16 aAbandonTransaction(u32 id, u32 h, u32 xid) {
    InstRef i = instance(id);
    if (!i) return 0;
    std::vector<ConvRef> v;
    if (h) {
        ConvRef c = conv(h);
        if (!c || c->inst != i || !c->client) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
        v.push_back(c);
    } else v = convsOf(*i);
    bool found = false;
    for (ConvRef& c : v) {
        std::vector<XactRef> drop;
        for (XactRef& x : c->queue) if (!x->sync && (!xid || !h || x->id == xid)) drop.push_back(x);
        for (XactRef& x : drop) {
            found = true;
            std::erase(c->queue, x);
            if (x->sent) c->abandoned.push_back(x);
            else {
                if (x->mem) { if (x->type == XTYP_POKE) freeWire(x->mem); else freeBlock(x->mem); }
                dropXact(*x);
            }
        }
        for (auto it = c->pending.begin(); it != c->pending.end();) {
            if (it->completed && (!xid || !h || it->completed->id == xid)) { found = true; discardIncoming(*it); it = c->pending.erase(it); }
            else ++it;
        }
        startNext(c);
    }
    if (!found && xid) { setError(*i, DMLERR_UNFOUND_QUEUE_ID); return 0; }
    return 1;
}

u16 aPostAdvise(u32 id, u32 topic, u32 item) {
    InstRef i = instance(id);
    if (!i) return 0;
    struct Todo { ConvRef c; ATOM16 topic, item; u16 fmt; bool noData; };
    std::vector<Todo> todo;
    for (ConvRef& c : convsOf(*i)) {
        if (c->client || !c->alive || c->terminated || (atomOf(topic) && c->topic != atomOf(topic))) continue;
        for (Link& l : c->links) {
            if (atomOf(item) && l.item != atomOf(item)) continue;
            if (l.waiting) { l.dirty = true; continue; }   // goes out when the client has caught up
            todo.push_back({c, c->topic, l.item, l.fmt, l.noData});
        }
    }
    std::map<std::tuple<ATOM16, ATOM16, u16>, std::pair<u16, u32>> groups;      // loops left, shared data handle
    for (const Todo& t : todo) if (!t.noData) groups[{t.topic, t.item, t.fmt}].first++;
    for (const Todo& t : todo) {
        if (i->dead) return 1;
        if (t.noData) { if (t.c->alive) sendAdvise(t.c, t.item, t.fmt, 0, nullptr); continue; }
        auto& g = groups[{t.topic, t.item, t.fmt}];
        g.first--;
        if (t.c->alive && !t.c->terminated) sendAdvise(t.c, t.item, t.fmt, g.first, &g.second);
    }
    return 1;
}

u16 aEnableCallback(u32 id, u32 h, u16 cmd) {
    InstRef i = instance(id);
    if (!i) return 0;
    std::vector<ConvRef> v;
    if (h) {
        ConvRef c = conv(h);
        if (!c || c->inst != i) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
        v.push_back(c);
    } else v = convsOf(*i);
    if (cmd == EC_QUERYWAITING) return std::any_of(v.begin(), v.end(), [](const ConvRef& c) { return !c->pending.empty(); });
    for (ConvRef& c : v) {
        switch (cmd) {
        case EC_ENABLEALL: c->blocked = c->blockNext = false; break;
        case EC_ENABLEONE: c->blocked = false; c->blockNext = true; break;
        case EC_DISABLE: c->blocked = true; c->blockNext = false; break;
        default: setError(*i, DMLERR_INVALIDPARAMETER); return 0;
        }
        if (c->blocked || c->pending.empty()) continue;
        if (i->inCallback) user::postMsg(c->hwnd, UM_RUN, 0, 0);   // no transactions inside of others
        else runPending(c);
        if (i->dead) return 1;
    }
    return 1;
}

u32 aNameService(u32 id, u32 hsz1, u32, u16 cmd) {
    InstRef i = instance(id);
    if (!i) return 0;
    ATOM16 a = atomOf(hsz1);
    if (a && atomName(a).empty()) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
    if (i->monitor) { setError(*i, DMLERR_DLL_USAGE); return 0; }
    if (cmd & DNS_FILTERON) i->filter = true;
    if (cmd & DNS_FILTEROFF) { i->filter = false; i->holdInits = false; }
    if (cmd & (DNS_REGISTER | DNS_UNREGISTER)) {
        if (i->flags & APPCMD_CLIENTONLY) { setError(*i, DMLERR_DLL_USAGE); return 0; }
        if (cmd & DNS_REGISTER) {
            if (!a) { setError(*i, DMLERR_INVALIDPARAMETER); return 0; }
            i->holdInits = false;
            if (std::none_of(i->services.begin(), i->services.end(), [&](const Service& s) { return s.base == a; })) {
                char num[16];
                snprintf(num, sizeof num, ":(%04x)", i->frame);
                Service s;
                s.base = holdAtom(a);
                s.inst = kernel::globalAddAtom((atomName(a) + num).substr(0, 255));
                i->services.push_back(s);
                broadcastService(s, true);
            }
        } else unregisterServices(*i, a);
        runEvents(i);                            // the registering program hears of it before the call returns
    }
    return 1;
}

// ---- internal exports ----------------------------------------------------------------------------
u16 aWep(s16) { return 1; }
u32 aFrameWnd(u16 h, u16 msg, u16 wp, u32 lp) { return frameProc(h, msg, wp, lp); }
u32 aConvWnd(u16 h, u16 msg, u16 wp, u32 lp) { return convProc(h, msg, wp, lp); }
u32 nextHook(s16 code, u16 wp, FarPtr lp) { return call("USER", 293, api::Args().d(0).w(u16(code)).w(wp).p(lp)); }
u32 aSendHook(s16 code, u16 wp, FarPtr lp) {
    if (code >= 0 && mem::valid(lp, 10)) monitorMessage(MF_SENDMSGS, mem::rd16(lp + 8), mem::rd16(lp + 6), mem::rd16(lp + 4), mem::rd32(lp));
    return nextHook(code, wp, lp);
}
u32 aPostHook(s16 code, u16 wp, FarPtr lp) {
    if (code >= 0 && mem::valid(lp, 18)) {
        user::Msg m = user::readMsg(lp);
        monitorMessage(MF_POSTMSGS, m.hwnd, m.message, m.wParam, m.lParam);
    }
    return nextHook(code, wp, lp);
}
u16 aInitEnum(u16, FarPtr) { return 1; }
u32 aTermDlg(u16, u16, u16, u32) { return 0; }
}  // namespace

void registerDdeml() {
    api::ModuleDef& m = api::module("DDEML");
    m.fn(1, "WEP", &aWep);
    m.fn(2, "DDEINITIALIZE", &aInitialize);
    m.fn(3, "DDEUNINITIALIZE", &aUninitialize);
    m.fn(4, "DDECONNECTLIST", &aConnectList);
    m.fn(5, "DDEQUERYNEXTSERVER", &aQueryNextServer);
    m.fn(6, "DDEDISCONNECTLIST", &aDisconnectList);
    m.fn(7, "DDECONNECT", &aConnect);
    m.fn(8, "DDEDISCONNECT", &aDisconnect);
    m.fn(9, "DDEQUERYCONVINFO", &aQueryConvInfo);
    m.fn(10, "DDESETUSERHANDLE", &aSetUserHandle);
    m.fn(11, "DDECLIENTTRANSACTION", &aClientTransaction);
    m.fn(12, "DDEABANDONTRANSACTION", &aAbandonTransaction);
    m.fn(13, "DDEPOSTADVISE", &aPostAdvise);
    m.fn(14, "DDECREATEDATAHANDLE", &aCreateDataHandle);
    m.fn(15, "DDEADDDATA", &aAddData);
    m.fn(16, "DDEGETDATA", &aGetData);
    m.fn(17, "DDEACCESSDATA", &aAccessData);
    m.fn(18, "DDEUNACCESSDATA", &aUnaccessData);
    m.fn(19, "DDEFREEDATAHANDLE", &aFreeDataHandle);
    m.fn(20, "DDEGETLASTERROR", &aGetLastError);
    m.fn(21, "DDECREATESTRINGHANDLE", &aCreateStringHandle);
    m.fn(22, "DDEFREESTRINGHANDLE", &aFreeStringHandle);
    m.fn(23, "DDEQUERYSTRING", &aQueryString);
    m.fn(24, "DDEKEEPSTRINGHANDLE", &aKeepStringHandle);
    m.fn(26, "DDEENABLECALLBACK", &aEnableCallback);
    m.fn(27, "DDENAMESERVICE", &aNameService);
    m.fn(28, "CLIENTWNDPROC", &aConvWnd);
    m.fn(29, "SERVERWNDPROC", &aConvWnd);
    m.fn(30, "SUBFRAMEWNDPROC", &aFrameWnd);
    m.fn(31, "DMGWNDPROC", &aFrameWnd);
    m.fn(32, "CONVLISTWNDPROC", &aConvWnd);
    m.fn(33, "MONITORWNDPROC", &aFrameWnd);
    m.fn(34, "DDESENDHOOKPROC", &aSendHook);
    m.fn(35, "DDEPOSTHOOKPROC", &aPostHook);
    m.fn(36, "DDECMPSTRINGHANDLES", &aCmpStringHandles);
    m.fn(37, "DDERECONNECT", &aReconnect);
    m.fn(38, "INITENUM", &aInitEnum);
    m.fn(39, "TERMDLGPROC", &aTermDlg);
    sched::onTaskExit(taskExit);
}
}  // namespace ext
