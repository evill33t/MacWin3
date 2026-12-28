// OLESVR.DLL: the OLE 1.0 server library.
//
// A program registers itself (OLESERVER) and its open documents (OLESERVERDOC). The library gives each of
// them a hidden window and answers the DDE protocol "StdFileEditing" there: the server window takes
// commands such as [StdNewDocument(...)], a document window hands out data, links and verbs. Everything is
// passed on to the program through the method tables it supplied. The program reports changes through the
// CallBack method of an OLECLIENT structure which the library creates for every object it asks for.
//
// Document windows are children of the server window. They do not receive WM_DDE_INITIATE broadcasts, so the
// server window answers for them.
#include <algorithm>
#include <deque>
#include <map>
#include <memory>

#include "ext/dde_util.h"

namespace ext {
namespace {
using namespace dde;

constexpr u16 kAckPos = 0x8000, kAckBusy = 0x4000;        // DDEACK
constexpr u16 kFlagDeferUpd = 0x4000;                     // DDEADVISE
constexpr u16 kDataRelease = 0x2000, kDataRequested = 0x1000;   // DDEDATA, always sent without fAckReq
constexpr u16 kPruneTimer = 1, kPruneMs = 2000;
constexpr const char *kServerClass = "OLESVR Server", *kDocClass = "OLESVR Document";
constexpr const char* kRenameItem = "StdDocumentName";

// Method offsets in the tables supplied by the program.
enum ObjMethod : u16 { ObjRelease = 4, ObjShow = 8, ObjDoVerb = 12, ObjGetData = 16, ObjSetData = 20, ObjSetTargetDevice = 24,
                       ObjEnumFormats = 32 };
enum DocMethod : u16 { DocClose = 4, DocSetHostNames = 8, DocSetDimensions = 12, DocGetObject = 16, DocRelease = 20,
                       DocSetColorScheme = 24, DocExecute = 28 };
enum SrvMethod : u16 { SrvOpen = 0, SrvCreate = 4, SrvCreateFromTemplate = 8, SrvEdit = 12, SrvExit = 16, SrvRelease = 20,
                       SrvExecute = 24 };

// When a client wants new data: at once, when the document is saved, when it is closed.
enum class When : u8 { Changed, Saved, Closed };
constexpr const char* kSuffix[] = {"", "/Save", "/Close"};

struct Advise { HWND16 client; u16 fmt; When when; bool noData; };

struct Item {                    // an object of a document, obtained with GetObject
    std::string name;
    FarPtr obj;                  // 0 once released
    u16 clientMem = 0;           // guest OLECLIENT handed to the program
    FarPtr client;
    std::vector<Advise> links;
};
using ItemRef = std::shared_ptr<Item>;

struct Conv { HWND16 client; bool closing = false; };     // closing: we sent TERMINATE and wait for the answer

struct Server;
struct Doc {
    u32 h = 0;
    Server* srv = nullptr;       // null once the server is gone
    HWND16 wnd = 0;
    FarPtr doc;
    std::string name;
    std::vector<Conv> convs;
    std::vector<ItemRef> items;
    std::vector<std::pair<HWND16, u16>> renames;    // clients that want to know the name, and their format
    Bytes targetDevice;          // what the client draws on, for objects that it has not mentioned yet
    bool revoked = false, dead = false;
};
using DocRef = std::shared_ptr<Doc>;

struct Pending { HWND16 wnd; u16 msg, wp; u32 lp; };
struct Server {
    u32 h = 0;
    Task* task = nullptr;
    HWND16 wnd = 0;
    FarPtr srv;
    std::string cls;
    bool single = false;         // one program for all clients
    bool blocked = false, revoked = false, dead = false;
    int busy = 0;                // inside a method call that may add or remove documents
    std::deque<Pending> queue;   // messages held back by OleBlockServer
    std::vector<Conv> convs;
    std::vector<DocRef> docs;
};
using ServerRef = std::shared_ptr<Server>;
struct Busy {
    ServerRef s;
    explicit Busy(ServerRef x) : s(std::move(x)) { s->busy++; }
    ~Busy() { s->busy--; }
};

std::vector<ServerRef> g_servers;
u32 g_nextHandle = 0x00010001;
FarPtr g_clientVtbl;

// ---- look-ups ------------------------------------------------------------------------------------
ServerRef serverOf(u32 h) {
    for (auto& s : g_servers) if (s->h == h && !s->dead) return s;
    return nullptr;
}
ServerRef serverOfWnd(HWND16 w) {
    for (auto& s : g_servers) if (s->wnd == w && !s->dead) return s;
    return nullptr;
}
DocRef docOf(u32 h) {
    for (auto& s : g_servers) for (auto& d : s->docs) if (d->h == h && !d->dead) return d;
    return nullptr;
}
DocRef docOfWnd(HWND16 w) {
    for (auto& s : g_servers) for (auto& d : s->docs) if (d->wnd == w && !d->dead) return d;
    return nullptr;
}
ServerRef refOf(const DocRef& d) {
    for (auto& s : g_servers) if (s.get() == d->srv && !s->dead) return s;
    return nullptr;
}
bool itemOfClient(FarPtr client, DocRef& doc, ItemRef& item) {
    if (!client) return false;
    for (auto& s : g_servers) for (auto& d : s->docs) for (auto& i : d->items) if (i->client == client) { doc = d; item = i; return true; }
    return false;
}
bool sameName(std::string_view a, std::string_view b) { return text::icmp(a, b) == 0; }

// ---- calls into the program ----------------------------------------------------------------------
// self points to a structure that starts with a far pointer to its method table. Missing methods fail.
std::optional<u32> method(FarPtr self, u16 offset, const api::Args& rest = {}) {
    if (!self || !mem::valid(self, 4)) return std::nullopt;
    FarPtr table = mem::rdFar(self);
    if (!table || !mem::valid(table + offset, 4)) return std::nullopt;
    FarPtr proc = mem::rdFar(table + offset);
    if (!proc || !mem::valid(proc)) return std::nullopt;
    api::Args a;
    a.p(self);
    a.words.insert(a.words.end(), rest.words.begin(), rest.words.end());
    api::CallOpts o;
    if (Task* t = sched::cur()) o.ax = t->hInst;
    return api::callFar(proc, a, o);
}
u16 status(std::optional<u32> r) { return r ? u16(*r) : OLE_ERROR_GENERIC; }

// ---- end of conversations ------------------------------------------------------------------------
void freeItem(const ItemRef& i) {
    if (i->clientMem) kernel::globalFree(std::exchange(i->clientMem, u16(0)));
    i->client = {};
}
void releaseItem(const ItemRef& i) {
    FarPtr obj = std::exchange(i->obj, FarPtr());
    i->links.clear();
    if (obj) method(obj, ObjRelease);
}
size_t clientsOf(const Server& s) {
    size_t n = s.convs.size();
    for (auto& d : s.docs) n += d->convs.size();
    return n;
}
void eraseDoc(const DocRef& d) {
    d->dead = true;
    for (auto& i : d->items) freeItem(i);
    d->items.clear();
    if (Server* s = std::exchange(d->srv, nullptr)) std::erase(s->docs, d);
    if (HWND16 w = std::exchange(d->wnd, HWND16(0)); user::wnd(w)) user::destroyWindow(w);
}
void eraseServer(const ServerRef& s) {
    s->dead = true;
    while (!s->docs.empty()) { DocRef d = s->docs.back(); eraseDoc(d); }
    std::erase(g_servers, s);
    if (HWND16 w = std::exchange(s->wnd, HWND16(0)); user::wnd(w)) user::destroyWindow(w);
}
// After a conversation or a document ended: completes what was waiting for it. A server without clients is
// told so with Release, whether or not it was revoked; a program that was started for a client only then
// knows that it can go.
void settle(const ServerRef& s) {
    if (!s || s->dead) return;
    for (size_t i = 0; i < s->docs.size();) {
        DocRef d = s->docs[i];
        if (!d->revoked || !d->convs.empty()) { i++; continue; }
        FarPtr doc = d->doc;
        eraseDoc(d);
        method(doc, DocRelease);
        if (s->dead) return;
        i = 0;
    }
    if (clientsOf(*s) || s->busy) return;
    if (s->revoked) {
        if (!s->docs.empty()) return;
        FarPtr srv = s->srv;
        eraseServer(s);
        method(srv, SrvRelease);
    } else method(s->srv, SrvRelease);
}
void forgetClient(Doc& d, HWND16 client) {
    std::erase_if(d.convs, [&](const Conv& c) { return c.client == client; });
    std::erase_if(d.renames, [&](auto& r) { return r.first == client; });
    for (auto& i : d.items) std::erase_if(i->links, [&](const Advise& a) { return a.client == client; });
}
// Ends all conversations of a window from our side. Clients that are gone will not answer.
void hangUp(HWND16 wnd, std::vector<Conv>& convs) {
    for (Conv& c : convs) if (!c.closing) c.closing = postDde(c.client, wnd, WM_DDE_TERMINATE, 0, 0);
    std::erase_if(convs, [](const Conv& c) { return !c.closing; });
}
// Drops clients whose program ended without a word.
void prune(const ServerRef& s) {
    const size_t before = clientsOf(*s);
    std::erase_if(s->convs, [](const Conv& c) { return !user::wnd(c.client); });
    for (auto& d : s->docs) {
        std::vector<HWND16> gone;
        for (const Conv& c : d->convs) if (!user::wnd(c.client)) gone.push_back(c.client);
        for (HWND16 w : gone) forgetClient(*d, w);
    }
    if (clientsOf(*s) != before) settle(s);
}
u16 revokeDoc(const DocRef& d) {
    if (!d->revoked) {
        d->revoked = true;
        for (size_t i = 0; i < d->items.size() && !d->dead; i++) { ItemRef it = d->items[i]; releaseItem(it); }
        if (d->dead) return OLE_OK;
        hangUp(d->wnd, d->convs);
    }
    const bool wait = !d->convs.empty();
    if (!wait) settle(refOf(d));
    return wait ? OLE_WAIT_FOR_RELEASE : OLE_OK;
}

// ---- objects -------------------------------------------------------------------------------------
ItemRef findItem(const DocRef& d, const std::string& name) {
    for (auto& i : d->items) if (i->obj && sameName(i->name, name)) return i;
    return nullptr;
}
// Every object of the document may draw for the client's device. Each one frees its copy of the description.
u16 tellTargetDevice(const DocRef& d, const ItemRef& it) {
    const u16 h = newTaskBlock(d->targetDevice.data(), u32(d->targetDevice.size()));
    return h ? status(method(it->obj, ObjSetTargetDevice, api::Args().w(h))) : u16(OLE_ERROR_MEMORY);
}
// Asks the program for an object the first time a client mentions it.
ItemRef needItem(const DocRef& d, const std::string& name, u16& err) {
    if (ItemRef i = findItem(d, name)) return i;
    err = OLE_ERROR_NAME;
    if (d->revoked) return nullptr;
    if (!g_clientVtbl) {
        g_clientVtbl = kernel::globalLock(newBlock(nullptr, 4));
        if (!g_clientVtbl) { err = OLE_ERROR_MEMORY; return nullptr; }
        mem::wrFar(g_clientVtbl, api::lookup("OLESVR", u16(26)));        // ITEMCALLBACK
    }
    auto it = std::make_shared<Item>();
    it->name = name;
    it->clientMem = newBlock(nullptr, 8);
    if (!it->clientMem) { err = OLE_ERROR_MEMORY; return nullptr; }
    it->client = kernel::globalLock(it->clientMem);
    mem::wrFar(it->client, g_clientVtbl);
    d->items.push_back(it);                          // the program may already use the client structure
    GuestText s(name);
    api::Scratch out(4u);
    u16 r = status(method(d->doc, DocGetObject, api::Args().p(s).p(out).p(it->client)));
    FarPtr obj = mem::rdFar(out);
    if (r != OLE_OK || !obj || !mem::valid(obj, 4) || d->dead) {
        if (r != OLE_OK) err = r;
        freeItem(it);
        std::erase(d->items, it);
        return nullptr;
    }
    it->obj = obj;
    if (!d->targetDevice.empty()) tellTargetDevice(d, it);
    return it->obj && !d->dead ? it : nullptr;
}
bool offers(const ItemRef& it, u16 fmt) {
    u16 f = 0;
    for (int n = 0; n < 200 && it->obj; n++) {
        auto r = method(it->obj, ObjEnumFormats, api::Args().w(f));
        if (!r || !u16(*r)) return !r;               // a program without EnumFormats gets asked for the data
        f = u16(*r);
        if (f == fmt) return true;
    }
    return false;
}
// DDEDATA block with the object's data, 0 on failure.
u16 fetch(const ItemRef& it, u16 fmt, u16 flags, u16& err) {
    api::Scratch out(4u);
    err = status(method(it->obj, ObjGetData, api::Args().w(fmt).p(out)));
    const u16 h = mem::rd16(out);
    if (err != OLE_OK) return 0;
    u16 block = h ? wrapClipData(flags, fmt, h) : 0;
    if (!block) err = OLE_ERROR_MEMORY;
    return block;
}
void sendData(const DocRef& d, HWND16 client, const std::string& item, u16 block) {
    ATOM16 a = sendAtom(item);
    if (postDde(client, d->wnd, WM_DDE_DATA, block, a)) return;
    dropAtom(a);
    if (block) freeDataBlock(block);
}
void broadcast(const DocRef& d, const ItemRef& it, When when) {
    const std::vector<Advise> links = it->links;     // the calls below may change the list
    for (const Advise& a : links) {
        if (a.when != when) continue;
        if (d->dead || !it->obj) return;
        if (std::none_of(it->links.begin(), it->links.end(), [&](const Advise& x) { return x.client == a.client && x.fmt == a.fmt && x.when == when; })) continue;
        if (!user::wnd(a.client)) continue;
        u16 block = 0, err = 0;
        if (!a.noData && !(block = fetch(it, a.fmt, kDataRelease, err))) continue;
        sendData(d, a.client, it->name + kSuffix[int(when)], block);
    }
}

// ---- commands ------------------------------------------------------------------------------------
struct Command { std::string name; std::vector<std::string> args; };
// [name("text",value)][...]; quotes inside a text are doubled.
bool parseCommands(const std::string& s, std::vector<Command>& out) {
    size_t i = 0;
    auto skip = [&] { while (i < s.size() && u8(s[i]) <= ' ') i++; };
    for (skip(); i < s.size(); skip()) {
        if (s[i++] != '[') return false;
        Command c;
        skip();
        while (i < s.size() && !std::strchr("([]),\"", s[i]) && u8(s[i]) > ' ') c.name += s[i++];
        skip();
        if (c.name.empty()) return false;
        if (i < s.size() && s[i] == '(') {
            i++;
            for (;;) {
                skip();
                std::string a;
                if (i < s.size() && s[i] == '"') {
                    for (i++;; i++) {
                        if (i >= s.size()) return false;
                        if (s[i] == '"') { if (i + 1 < s.size() && s[i + 1] == '"') i++; else break; }
                        a += s[i];
                    }
                    i++;
                    skip();
                } else {
                    while (i < s.size() && s[i] != ',' && s[i] != ')') a += s[i++];
                    while (!a.empty() && u8(a.back()) <= ' ') a.pop_back();
                }
                if (i >= s.size()) return false;
                c.args.push_back(std::move(a));
                if (s[i] == ')') { i++; break; }
                if (s[i++] != ',') return false;
            }
            skip();
        }
        if (i >= s.size() || s[i++] != ']') return false;
        out.push_back(std::move(c));
    }
    return !out.empty();
}
bool flagArg(const Command& c, size_t i, bool def) { return i < c.args.size() ? sameName(c.args[i], "TRUE") || c.args[i] == "1" : def; }
bool isStd(const std::string& name) { return name.size() > 3 && sameName(name.substr(0, 3), "Std"); }
bool takesExecute(const std::string& cls) { return regExists(cls + "\\protocol\\StdExecute\\server"); }

DocRef addDoc(const ServerRef& s, std::string name, FarPtr doc) {
    auto d = std::make_shared<Doc>();
    user::CreateParams p;
    p.className = kDocClass;
    p.style = WS_CHILD;
    p.parent = s->wnd;
    d->wnd = user::createWindow(p);
    if (!d->wnd) return nullptr;
    d->h = g_nextHandle++;
    d->srv = s.get();
    d->name = std::move(name);
    d->doc = doc;
    s->docs.push_back(d);
    return d;
}
// Has the program make or open a document for a client.
u16 openDoc(const ServerRef& s, u16 how, const std::string& cls, const std::string& name, const std::string& tmpl) {
    if (s->revoked) return OLE_ERROR_GENERIC;
    DocRef d = addDoc(s, name, {});
    if (!d) return OLE_ERROR_MEMORY;
    GuestText c(cls), n(name), t(tmpl);
    api::Scratch out(4u);
    api::Args a;
    a.d(d->h);
    if (how != SrvOpen) a.p(c);
    a.p(n);
    if (how == SrvCreateFromTemplate) a.p(t);
    a.p(out);
    u16 r;
    {
        Busy busy(s);
        r = status(method(s->srv, how, a));
    }
    FarPtr doc = mem::rdFar(out);
    if (d->dead) return OLE_ERROR_GENERIC;
    if (r != OLE_OK || !doc || !mem::valid(doc, 4)) { eraseDoc(d); return r != OLE_OK ? r : u16(OLE_ERROR_GENERIC); }
    d->doc = doc;
    return OLE_OK;
}
void sendAck(HWND16 to, HWND16 from, u16 flags, ATOM16 item) {
    if (!postDde(to, from, WM_DDE_ACK, flags, item)) dropAtom(item);
}
u16 ackFlags(u16 err) { return err == OLE_OK ? kAckPos : err == OLE_BUSY ? kAckBusy : 0; }

u16 runServerCommand(const ServerRef& s, const Command& c, const std::function<void()>& ackNow) {
    const size_t n = c.args.size();
    if (sameName(c.name, "StdOpenDocument") && n == 1) return openDoc(s, SrvOpen, s->cls, c.args[0], {});
    if (sameName(c.name, "StdNewDocument") && n == 2) return openDoc(s, SrvCreate, c.args[0], c.args[1], {});
    if (sameName(c.name, "StdNewFromTemplate") && n == 3) return openDoc(s, SrvCreateFromTemplate, c.args[0], c.args[1], c.args[2]);
    if (sameName(c.name, "StdEditDocument") && n == 1) return openDoc(s, SrvEdit, s->cls, c.args[0], {});
    if (sameName(c.name, "StdExit") && n == 0) { ackNow(); return status(method(s->srv, SrvExit)); }
    return OLE_ERROR_COMMAND;
}
u16 runDocCommand(const DocRef& d, const Command& c, const std::function<void()>& ackNow) {
    const size_t n = c.args.size();
    if (sameName(c.name, "StdCloseDocument") && n == 0) { ackNow(); return status(method(d->doc, DocClose)); }
    const bool show = sameName(c.name, "StdShowItem") && (n == 1 || n == 2), verb = sameName(c.name, "StdDoVerbItem") && n >= 2 && n <= 4;
    if (!show && !verb) return OLE_ERROR_COMMAND;
    u16 err = OLE_OK;
    ItemRef it = needItem(d, c.args[0], err);
    if (!it) return err;
    // The last argument says "leave the focus alone", the methods have it the other way round.
    if (show) return status(method(it->obj, ObjShow, api::Args().w(!flagArg(c, 1, false))));
    return status(method(it->obj, ObjDoVerb, api::Args().w(u16(std::atoi(c.args[1].c_str()))).w(flagArg(c, 2, true)).w(!flagArg(c, 3, false))));
}
void execute(HWND16 self, HWND16 client, u16 hCmd, const ServerRef& s, const DocRef& d) {
    bool acked = false;
    auto ack = [&](u16 flags) { if (!std::exchange(acked, true)) postDde(client, self, WM_DDE_ACK, flags, hCmd); };
    std::vector<Command> cmds;
    u16 err = OLE_ERROR_SYNTAX;
    if (const std::string str = blockString(hCmd); parseCommands(str, cmds)) {
        if (std::none_of(cmds.begin(), cmds.end(), [](const Command& c) { return isStd(c.name); })) {
            // Commands of the program's own, sent with OleExecute.
            const std::string cls = s ? s->cls : d->srv ? d->srv->cls : std::string();
            err = takesExecute(cls) ? status(d ? method(d->doc, DocExecute, api::Args().w(hCmd)) : method(s->srv, SrvExecute, api::Args().w(hCmd))) : u16(OLE_ERROR_PROTOCOL);
        } else {
            err = OLE_OK;
            for (size_t i = 0; i < cmds.size() && err == OLE_OK; i++) {
                if (d ? d->dead : s->dead) { err = OLE_ERROR_GENERIC; break; }
                // A program told to close or exit ends the conversation inside the call.
                auto now = [&] { ack(kAckPos); };
                err = d ? runDocCommand(d, cmds[i], now) : runServerCommand(s, cmds[i], now);
            }
        }
    }
    ack(ackFlags(err));
}

// ---- document window -----------------------------------------------------------------------------
bool splitItem(const std::string& text, std::string& name, When& when) {
    const size_t slash = text.rfind('/');
    name = text;
    when = When::Changed;
    if (slash == std::string::npos) return true;
    const std::string tail = text.substr(slash + 1);
    if (sameName(tail, "Change")) when = When::Changed;
    else if (sameName(tail, "Save")) when = When::Saved;
    else if (sameName(tail, "Close")) when = When::Closed;
    else return false;
    name = text.substr(0, slash);
    return true;
}
void docAdvise(const DocRef& d, HWND16 client, u16 hOpts, ATOM16 aItem) {
    u16 err = OLE_ERROR_GENERIC;
    const Bytes o = blockBytes(hOpts);
    if (o.size() >= 4) {
        const u16 flags = u16(o[0] | o[1] << 8), fmt = u16(o[2] | o[3] << 8);
        const std::string text = atomName(aItem);
        std::string name;
        When when;
        if (sameName(text, kRenameItem)) {
            if (std::find(d->renames.begin(), d->renames.end(), std::pair(client, fmt)) == d->renames.end()) d->renames.emplace_back(client, fmt);
            err = OLE_OK;
        } else if (splitItem(text, name, when)) {
            if (ItemRef it = needItem(d, name, err)) {
                if (!offers(it, fmt)) err = OLE_ERROR_FORMAT;
                else if (!it->obj) err = OLE_ERROR_OBJECT;
                else {
                    std::erase_if(it->links, [&](const Advise& a) { return a.client == client && a.fmt == fmt && a.when == when; });
                    it->links.push_back({client, fmt, when, bool(flags & kFlagDeferUpd)});
                    err = OLE_OK;
                }
            }
        }
    }
    if (err == OLE_OK) freeBlock(hOpts);
    sendAck(client, d->wnd, ackFlags(err), aItem);
}
void docUnadvise(const DocRef& d, HWND16 client, u16 fmt, ATOM16 aItem) {
    const std::string text = atomName(aItem);
    std::string name;
    When when;
    if (sameName(text, kRenameItem)) std::erase_if(d->renames, [&](auto& r) { return r.first == client && (!fmt || r.second == fmt); });
    else if (splitItem(text, name, when)) {
        if (ItemRef it = findItem(d, name)) std::erase_if(it->links, [&](const Advise& a) { return a.client == client && a.when == when && (!fmt || a.fmt == fmt); });
    }
    sendAck(client, d->wnd, kAckPos, aItem);
}
u16 textBlock(const std::string& s, u16 fmt) { return newDataBlock(kDataRelease | kDataRequested, fmt, s.c_str(), u32(s.size() + 1)); }
void docRequest(const DocRef& d, HWND16 client, u16 fmt, ATOM16 aItem) {
    u16 err = OLE_ERROR_FORMAT, block = 0;
    const std::string text = atomName(aItem);
    if (sameName(text, kRenameItem)) block = textBlock(d->name, fmt);
    else if (ItemRef it = needItem(d, text, err)) {
        if (offers(it, fmt) && it->obj) block = fetch(it, fmt, kDataRelease | kDataRequested, err);
        else err = OLE_ERROR_FORMAT;
    }
    if (!block) { sendAck(client, d->wnd, err == OLE_BUSY ? kAckBusy : 0, aItem); return; }
    if (!postDde(client, d->wnd, WM_DDE_DATA, block, aItem)) { dropAtom(aItem); freeDataBlock(block); }
}
std::string stringAt(const Bytes& b, size_t off) {
    return off < b.size() ? std::string(b.begin() + s32(off), std::find(b.begin() + s32(off), b.end(), 0)) : std::string();
}
u16 pokeSpecial(const DocRef& d, const std::string& item, const Bytes& v) {      // v = data after the DDEPOKE header
    auto word = [&](size_t i) { return i * 2 + 1 < v.size() ? u16(v[i * 2] | v[i * 2 + 1] << 8) : u16(0); };
    if (sameName(item, "StdHostNames")) {
        if (v.size() < 4) return OLE_ERROR_GENERIC;
        const std::string client = stringAt(v, 4u + word(0)), object = stringAt(v, 4u + word(1));
        GuestText a(client), b(object);
        return status(method(d->doc, DocSetHostNames, api::Args().p(a).p(b)));
    }
    if (sameName(item, "StdDocDimensions")) {
        if (v.size() < 4) return OLE_ERROR_GENERIC;
        api::Scratch r(8u);                                              // MM_HIMETRIC: y grows upwards
        mem::wr16(r.ptr(2), word(1));
        mem::wr16(r.ptr(4), word(0));
        return status(method(d->doc, DocSetDimensions, api::Args().p(r)));
    }
    if (sameName(item, "StdColorScheme")) {
        if (v.size() < 4 || v.size() < 4u + 4u * word(1)) return OLE_ERROR_PALETTE;
        api::Scratch p(u32(v.size()));
        std::memcpy(mem::ptr(p, u32(v.size())), v.data(), v.size());
        return status(method(d->doc, DocSetColorScheme, api::Args().p(p)));
    }
    // StdTargetDevice. Many programs do not care about it, which is no failure of the client's operation.
    d->targetDevice = v;
    const std::vector<ItemRef> items = d->items;
    for (const ItemRef& it : items) if (it->obj && !d->dead) tellTargetDevice(d, it);
    return OLE_OK;
}
// Paintbrush takes it for granted that a bitmap has a colour table. In one with 24 bits per pixel, which it
// makes itself on a true colour display, it starts to read 4 bytes too late: the colours of a picture change
// each time it is edited. A table with a single entry is allowed there and puts the pixels where it looks.
Bytes forPaintbrush(Bytes v) {
    constexpr size_t kFile = 14, kInfo = 40;
    auto dword = [&](size_t at) { return u32(v[at]) | u32(v[at + 1]) << 8 | u32(v[at + 2]) << 16 | u32(v[at + 3]) << 24; };
    auto put = [&](size_t at, u32 x) { for (int i = 0; i < 4; i++) v[at + size_t(i)] = u8(x >> (8 * i)); };
    if (v.size() < kFile + kInfo || v[0] != 'B' || v[1] != 'M' || dword(kFile) != kInfo) return v;
    if (v[kFile + 14] != 24 || dword(kFile + 32) || dword(10) != kFile + kInfo) return v;
    v.insert(v.begin() + kFile + kInfo, 4, 0);
    put(2, dword(2) + 4);                            // size of the file
    put(10, kFile + kInfo + 4);                      // where the pixels start
    put(kFile + 32, 1);                              // colours in the table
    return v;
}
void docPoke(const DocRef& d, HWND16 client, u16 hData, ATOM16 aItem) {
    u16 err = OLE_ERROR_GENERIC;
    const Bytes b = blockBytes(hData);
    if (b.size() >= 4) {
        const u16 flags = u16(b[0] | b[1] << 8), fmt = u16(b[2] | b[3] << 8);
        const std::string text = atomName(aItem);
        Bytes v(b.begin() + 4, b.end());
        if (sameName(text, "StdHostNames") || sameName(text, "StdDocDimensions") || sameName(text, "StdColorScheme") || sameName(text, "StdTargetDevice"))
            err = pokeSpecial(d, text, v);
        else if (ItemRef it = needItem(d, text, err)) {
            if (ServerRef s = refOf(d); s && sameName(s->cls, "PBrush") && fmt == clipFormat("Native")) v = forPaintbrush(std::move(v));
            // SetData gets a handle that the program frees.
            u16 h = isHandleFormat(fmt) && v.size() >= 2 ? u16(v[0] | v[1] << 8) : newTaskBlock(v.data(), u32(v.size()));
            err = h ? status(method(it->obj, ObjSetData, api::Args().w(fmt).w(h))) : u16(OLE_ERROR_MEMORY);
        }
        if (err == OLE_OK && flags & kDataRelease) freeBlock(hData);
    }
    sendAck(client, d->wnd, ackFlags(err), aItem);
}
// Gives back what a message carries when nobody will handle it.
void discard(u16 msg, u32 lp) {
    if (msg == WM_DDE_ADVISE || msg == WM_DDE_POKE || msg == WM_DDE_DATA || msg == WM_DDE_REQUEST || msg == WM_DDE_UNADVISE) dropAtom(hi16(lp));
}
bool knownClient(const std::vector<Conv>& convs, HWND16 client) {
    return std::any_of(convs.begin(), convs.end(), [&](const Conv& c) { return c.client == client; });
}
u32 docMessage(const DocRef& d, u16 msg, u16 wp, u32 lp) {
    if (!knownClient(d->convs, wp)) { discard(msg, lp); return 0; }
    if (msg == WM_DDE_TERMINATE) {
        auto c = std::find_if(d->convs.begin(), d->convs.end(), [&](const Conv& x) { return x.client == wp; });
        if (!c->closing) postDde(wp, d->wnd, WM_DDE_TERMINATE, 0, 0);
        ServerRef s = refOf(d);
        forgetClient(*d, wp);
        settle(s);
        return 0;
    }
    if (d->revoked) { discard(msg, lp); return 0; }
    switch (msg) {
    case WM_DDE_ADVISE: docAdvise(d, wp, lo16(lp), hi16(lp)); break;
    case WM_DDE_UNADVISE: docUnadvise(d, wp, lo16(lp), hi16(lp)); break;
    case WM_DDE_REQUEST: docRequest(d, wp, lo16(lp), hi16(lp)); break;
    case WM_DDE_POKE: docPoke(d, wp, lo16(lp), hi16(lp)); break;
    case WM_DDE_EXECUTE: execute(d->wnd, wp, hi16(lp), nullptr, d); break;
    case WM_DDE_ACK: dropAtom(hi16(lp)); break;
    }
    return 0;
}

// ---- server window -------------------------------------------------------------------------------
// Items of the topic "System".
void systemRequest(const ServerRef& s, HWND16 client, u16 fmt, ATOM16 aItem) {
    const std::string item = atomName(aItem);
    std::optional<std::string> text;
    if (sameName(item, "SysItems")) text = "EditEnvItems\tFormats\tProtocols\tStatus\tSysItems\tTopics";
    else if (sameName(item, "Topics")) {
        text = "System";
        for (auto& d : s->docs) *text += "\t" + d->name;
    } else if (sameName(item, "Formats")) text = "Native\tPicture\tBitmap\tObjectLink\tOwnerLink";
    else if (sameName(item, "Status")) text = s->blocked ? "Busy" : "Ready";
    else if (sameName(item, "Protocols")) text = takesExecute(s->cls) ? "StdFileEditing\tStdExecute" : "StdFileEditing";
    else if (sameName(item, "EditEnvItems")) text = "StdHostNames\tStdDocDimensions\tStdTargetDevice\tStdColorScheme";
    u16 block = text && fmt == CF_TEXT ? textBlock(*text, fmt) : 0;
    if (!block) sendAck(client, s->wnd, 0, aItem);
    else if (!postDde(client, s->wnd, WM_DDE_DATA, block, aItem)) { dropAtom(aItem); freeDataBlock(block); }
}
void accept(const ServerRef& s, std::vector<Conv>& convs, HWND16 from, HWND16 client, ATOM16 topic) {
    if (knownClient(convs, client)) return;
    if (clientsOf(*s) == 0) user::setTimer(s->wnd, kPruneTimer, kPruneMs, {});
    convs.push_back({client});
    const ATOM16 app = sendAtom(s->cls), t = holdAtom(topic);
    LOG("ole", "%s: client %04x connects to '%s'", s->cls.c_str(), client, atomName(topic).c_str());
    user::sendMsg(client, WM_DDE_ACK, from, make32(app, t));
}
void initiate(const ServerRef& s, HWND16 client, ATOM16 app, ATOM16 topic) {
    if (s->revoked || !user::wnd(client) || !topic || (app && !sameName(atomName(app), s->cls))) return;
    const std::string t = atomName(topic);
    if (sameName(t, "System") || sameName(t, "OLEsystem")) {
        // A program registered for "multiple instances" serves one document only: when it has something to do
        // already, the client is to start another copy.
        if (!s->single && (!s->docs.empty() || !s->convs.empty())) return;
        accept(s, s->convs, s->wnd, client, topic);
        return;
    }
    for (auto& d : s->docs)
        if (!d->revoked && d->doc && sameName(d->name, t)) { DocRef keep = d; accept(s, keep->convs, keep->wnd, client, topic); return; }
}
u32 serverMessage(const ServerRef& s, u16 msg, u16 wp, u32 lp) {
    if (msg == WM_DDE_INITIATE) { initiate(s, wp, lo16(lp), hi16(lp)); return 0; }
    if (!knownClient(s->convs, wp)) { discard(msg, lp); return 0; }
    if (msg == WM_DDE_TERMINATE) {
        auto c = std::find_if(s->convs.begin(), s->convs.end(), [&](const Conv& x) { return x.client == wp; });
        if (!c->closing) postDde(wp, s->wnd, WM_DDE_TERMINATE, 0, 0);
        s->convs.erase(c);
        settle(s);
        return 0;
    }
    if (s->revoked) { discard(msg, lp); return 0; }
    switch (msg) {
    case WM_DDE_EXECUTE: execute(s->wnd, wp, hi16(lp), s, nullptr); break;
    case WM_DDE_REQUEST: systemRequest(s, wp, lo16(lp), hi16(lp)); break;
    case WM_DDE_ADVISE: case WM_DDE_POKE: sendAck(wp, s->wnd, 0, hi16(lp)); break;
    case WM_DDE_UNADVISE: sendAck(wp, s->wnd, 0, hi16(lp)); break;
    case WM_DDE_ACK: dropAtom(hi16(lp)); break;
    }
    return 0;
}
bool holdBack(const ServerRef& s, HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (!s || !s->blocked || msg == WM_DDE_INITIATE) return false;
    s->queue.push_back({h, msg, wp, lp});
    return true;
}
// Our window disappears without having been revoked: the program ended. Tell the clients.
void windowGone(HWND16 h) {
    if (DocRef d = docOfWnd(h)) { hangUp(h, d->convs); d->convs.clear(); d->wnd = 0; }
    if (ServerRef s = serverOfWnd(h)) { hangUp(h, s->convs); s->convs.clear(); s->wnd = 0; }
}
u32 serverProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (msg >= WM_DDE_FIRST && msg <= WM_DDE_LAST) {
        ServerRef s = serverOfWnd(h);
        return s && !holdBack(s, h, msg, wp, lp) ? serverMessage(s, msg, wp, lp) : 0;
    }
    if (msg == WM_DESTROY) windowGone(h);
    if (msg == WM_TIMER && wp == kPruneTimer) {
        ServerRef s = serverOfWnd(h);
        if (s) prune(s);
        if (!s || s->dead || !clientsOf(*s)) user::killTimer(h, kPruneTimer);
        return 0;
    }
    return user::defWindowProc(h, msg, wp, lp);
}
u32 docProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (msg >= WM_DDE_FIRST && msg <= WM_DDE_LAST) {
        DocRef d = docOfWnd(h);
        return d && msg != WM_DDE_INITIATE && !holdBack(refOf(d), h, msg, wp, lp) ? docMessage(d, msg, wp, lp) : 0;
    }
    if (msg == WM_DESTROY) windowGone(h);
    return user::defWindowProc(h, msg, wp, lp);
}

void taskExit(Task& t) {
    for (size_t i = 0; i < g_servers.size();) {
        ServerRef s = g_servers[i];
        if (s->task != &t) { i++; continue; }
        hangUp(s->wnd, s->convs);
        for (auto& d : s->docs) { hangUp(d->wnd, d->convs); d->convs.clear(); }
        s->convs.clear();
        eraseServer(s);
        i = 0;
    }
}

// ---- API -----------------------------------------------------------------------------------------
u16 OleRegisterServer(FarPtr cls, FarPtr srv, FarPtr out, u16 hInst, u16 use) {
    auto name = argString(cls);
    if (!name || !srv || !mem::valid(srv, 4) || !mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    if (name->empty() || !regExists(*name + "\\protocol\\StdFileEditing\\server")) return OLE_ERROR_CLASS;
    if (use > 1) return OLE_ERROR_OPTION;
    auto s = std::make_shared<Server>();
    user::CreateParams p;
    p.className = kServerClass;
    p.style = WS_POPUP;
    s->wnd = user::createWindow(p);
    if (!s->wnd) return OLE_ERROR_MEMORY;
    s->h = g_nextHandle++;
    s->task = sched::cur();
    s->srv = srv;
    s->cls = *name;
    s->single = use == 1;                                                // OLE_SERVER_SINGLE
    g_servers.push_back(s);
    mem::wr32(out, s->h);
    LOG("ole", "server '%s' registered, window %04x", s->cls.c_str(), s->wnd);
    return OLE_OK;
}
u16 OleRevokeServer(u32 h) {
    ServerRef s = serverOf(h);
    if (!s) return OLE_ERROR_HANDLE;
    // Paintbrush blocks its server around every message box and revokes it before the next unblock when the user
    // quits without saving. Only messages that are really held back can stand in the way.
    if (s->blocked && !s->queue.empty()) return OLE_ERROR_SERVER_BLOCKED;
    if (!s->revoked) {
        s->revoked = true;
        {
            Busy busy(s);
            const std::vector<DocRef> docs = s->docs;
            for (const DocRef& d : docs) if (!d->dead) revokeDoc(d);
        }
        if (s->dead) return OLE_OK;
        hangUp(s->wnd, s->convs);
    }
    if (clientsOf(*s)) return OLE_WAIT_FOR_RELEASE;
    settle(s);
    return OLE_OK;
}
u16 OleBlockServer(u32 h) {
    ServerRef s = serverOf(h);
    if (!s) return OLE_ERROR_HANDLE;
    if (s->blocked) return OLE_ERROR_SERVER_BLOCKED;
    s->blocked = true;
    return OLE_OK;
}
// Passes on one message that was held back. The server is open again when none is left.
u16 OleUnblockServer(u32 h, FarPtr more) {
    ServerRef s = serverOf(h);
    if (!mem::valid(more, 2, true)) return s ? OLE_ERROR_ADDRESS : OLE_ERROR_HANDLE;
    mem::wr16(more, 0);                                                  // programs loop until it is zero
    if (!s) return OLE_ERROR_HANDLE;
    std::optional<Pending> p;
    if (!s->queue.empty()) { p = s->queue.front(); s->queue.pop_front(); }
    const bool rest = !s->queue.empty();
    mem::wr16(more, rest);
    s->blocked = false;                                                  // for the message itself
    if (p) {
        if (DocRef d = docOfWnd(p->wnd)) docMessage(d, p->msg, p->wp, p->lp);
        else if (serverOfWnd(p->wnd) == s) serverMessage(s, p->msg, p->wp, p->lp);
        else discard(p->msg, p->lp);
    }
    if (!s->dead && !s->queue.empty()) s->blocked = true;
    return OLE_OK;
}
u16 OleRegisterServerDoc(u32 h, FarPtr name, FarPtr doc, FarPtr out) {
    ServerRef s = serverOf(h);
    if (!s || s->revoked) return OLE_ERROR_HANDLE;
    auto n = argString(name);
    if (!n || !doc || !mem::valid(doc, 4) || !mem::valid(out, 4, true)) return OLE_ERROR_ADDRESS;
    DocRef d = addDoc(s, *n, doc);
    if (!d) return OLE_ERROR_MEMORY;
    mem::wr32(out, d->h);
    return OLE_OK;
}
u16 OleRevokeServerDoc(u32 h) {
    DocRef d = docOf(h);
    return d ? revokeDoc(d) : u16(OLE_ERROR_HANDLE);
}
u16 OleRenameServerDoc(u32 h, FarPtr name) {
    DocRef d = docOf(h);
    if (!d || d->revoked) return OLE_ERROR_HANDLE;
    auto n = argString(name);
    if (!n) return OLE_ERROR_ADDRESS;
    d->name = *n;
    // Links follow the document. A client that did not ask for the name holds an embedded object, which the
    // renamed document no longer is, so that conversation ends.
    for (auto [client, fmt] : std::vector(d->renames))
        sendData(d, client, kRenameItem, newDataBlock(kDataRelease, fmt, n->c_str(), u32(n->size() + 1)));
    for (Conv& c : d->convs) {
        if (c.closing || std::any_of(d->renames.begin(), d->renames.end(), [&](auto& r) { return r.first == c.client; })) continue;
        c.closing = postDde(c.client, d->wnd, WM_DDE_TERMINATE, 0, 0);
        for (auto& i : d->items) std::erase_if(i->links, [&](const Advise& a) { return a.client == c.client; });
    }
    return OLE_OK;
}
u16 OleRevertServerDoc(u32 h) { return docOf(h) ? OLE_OK : OLE_ERROR_HANDLE; }
u16 OleSavedServerDoc(u32 h) {
    DocRef d = docOf(h);
    if (!d || d->revoked) return OLE_ERROR_HANDLE;
    const std::vector<ItemRef> items = d->items;
    for (const ItemRef& i : items) if (!d->dead && i->obj) broadcast(d, i, When::Saved);
    return OLE_OK;
}
u16 OleRevokeObject(FarPtr client) {
    if (!client || !mem::valid(client, 4)) return OLE_ERROR_ADDRESS;
    DocRef d;
    ItemRef it;
    if (!itemOfClient(client, d, it)) return OLE_ERROR_OBJECT;
    releaseItem(it);
    if (!d->dead) { std::erase(d->items, it); freeItem(it); }
    return OLE_OK;
}
u32 OleQueryServerVersion() { return 0x1001; }

// CallBack method of the OLECLIENT structures given to the program: its object changed.
s16 ItemCallBack(FarPtr client, u16 code, FarPtr obj) {
    DocRef d;
    ItemRef it;
    if (!itemOfClient(client, d, it) || d->revoked) return 0;
    if (code == OLE_CHANGED) broadcast(d, it, When::Changed);
    else if (code == OLE_SAVED) broadcast(d, it, When::Saved);
    else if (code == OLE_CLOSED) broadcast(d, it, When::Closed);
    return 0;
}

// Exports that only the original library itself uses, as window procedures and property enumerators.
u32 SrvrWndProc(u16 h, u16 msg, u16 wp, u32 lp) { return serverProc(h, msg, wp, lp); }
u32 DocWndProc(u16 h, u16 msg, u16 wp, u32 lp) { return docProc(h, msg, wp, lp); }
u32 ItemWndProc(u16 h, u16 msg, u16 wp, u32 lp) { return user::defWindowProc(h, msg, wp, lp); }
u16 enumeratorStub(u16, FarPtr, u16) { return 0; }
u16 FindItemWnd(u16, u32) { return 0; }
s16 Wep(s16) { return 1; }
}  // namespace

void registerOlesvr() {
    user::registerBuiltinClass(kServerClass, 0, &serverProc, 0, 0);
    user::registerBuiltinClass(kDocClass, 0, &docProc, 0, 0);
    api::ModuleDef& m = api::module("OLESVR");
    m.fn(1, "WEP", &Wep);
    m.fn(2, "OLEREGISTERSERVER", &OleRegisterServer);
    m.fn(3, "OLEREVOKESERVER", &OleRevokeServer);
    m.fn(4, "OLEBLOCKSERVER", &OleBlockServer);
    m.fn(5, "OLEUNBLOCKSERVER", &OleUnblockServer);
    m.fn(6, "OLEREGISTERSERVERDOC", &OleRegisterServerDoc);
    m.fn(7, "OLEREVOKESERVERDOC", &OleRevokeServerDoc);
    m.fn(8, "OLERENAMESERVERDOC", &OleRenameServerDoc);
    m.fn(9, "OLEREVERTSERVERDOC", &OleRevertServerDoc);
    m.fn(10, "OLESAVEDSERVERDOC", &OleSavedServerDoc);
    m.fn(11, "OLEREVOKEOBJECT", &OleRevokeObject);
    m.fn(12, "OLEQUERYSERVERVERSION", &OleQueryServerVersion);
    m.fn(21, "SRVRWNDPROC", &SrvrWndProc);
    m.fn(22, "DOCWNDPROC", &DocWndProc);
    m.fn(23, "ITEMWNDPROC", &ItemWndProc);
    m.fn(24, "SENDDATAMSG", &enumeratorStub);
    m.fn(25, "FINDITEMWND", &FindItemWnd);
    m.fn(26, "ITEMCALLBACK", &ItemCallBack);
    m.fn(27, "TERMINATECLIENTS", &enumeratorStub);
    m.fn(28, "TERMINATEDOCCLIENTS", &enumeratorStub);
    m.fn(29, "DELETECLIENTINFO", &enumeratorStub);
    m.fn(30, "SENDRENAMEMSG", &enumeratorStub);
    m.fn(31, "ENUMFORTERMINATE", &enumeratorStub);
    sched::onTaskExit(taskExit);
}
}  // namespace ext
