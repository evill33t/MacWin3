// Message queues, SendMessage, timers and hooks.
//
// Every task owns a Queue. GetMessage looks for work in the order Windows 3.1 uses: messages sent by
// other tasks, posted messages, WM_QUIT, hardware input, WM_PAINT, WM_TIMER. Input, paint and timer
// messages are made up when they are asked for, so they never pile up.
#include <algorithm>
#include <map>
#include <thread>

#include "user/msgq.h"
#include "user/wnd_private.h"

namespace user {
namespace {

using sched::Clock;
using std::chrono::milliseconds;

struct Timer {
    u16 id = 0;
    HWND16 hwnd = 0;
    Task* task = nullptr;
    FarPtr proc;
    bool sys = false;
    milliseconds period{};
    Clock::time_point due;
};
std::vector<Timer> g_timers;
u16 g_nextTimerId = 0x100;

constexpr int kHookIds = 16;                          // ids -1..14
std::vector<std::shared_ptr<Hook>> g_hooks[kHookIds]; // newest first
u16 g_nextHook = 1;
constexpr u16 kHookMagic = 0x4B48;
FarPtr g_eventHook;

std::vector<std::string> g_strings;                   // index 0 = id 0xC000
std::map<std::string, u16> g_stringIds;               // key: upper case

// WH_MSGFILTER is -1, which arrives as 0xFFFF from the 16-bit constants.
int hookSlot(int id) { id = s16(id); return id >= -1 && id < kHookIds - 1 ? id + 1 : -1; }

// ---- sending -------------------------------------------------------------------------------------
void finishSent(const std::shared_ptr<SentMsg>& s, u32 result) {
    if (s->done) return;
    s->result = result;
    s->done = true;
    sched::wake(s->from);
}

// Runs the messages other tasks are waiting on.
void serviceSent(Queue& q) {
    while (!q.incoming.empty()) {
        std::shared_ptr<SentMsg> s = q.incoming.front();
        q.incoming.pop_front();
        struct Scope {
            Queue& q;
            std::shared_ptr<SentMsg> s, prev;
            Scope(Queue& q_, std::shared_ptr<SentMsg> s_) : q(q_), s(std::move(s_)), prev(q_.receiving) { q.receiving = s; }
            ~Scope() { q.receiving = prev; finishSent(s, 0); }  // also when the window procedure dies
        } scope(q, s);
        if (s->done) continue;
        u32 r = 0;
        if (Wnd* w = wnd(s->hwnd)) r = callProc(w->proc, s->hwnd, s->msg, s->wp, s->lp);
        finishSent(s, r);
        sched::yieldTo(s->from);
    }
}

u32 sendToTask(Task* target, HWND16 h, u16 msg, u16 wp, u32 lp) {
    Queue& mine = myQueue();
    Queue& theirs = queueOf(target);
    if (theirs.dead) return 0;
    auto s = std::make_shared<SentMsg>();
    s->from = mine.task;
    s->hwnd = h; s->msg = msg; s->wp = wp; s->lp = lp;
    theirs.incoming.push_back(s);
    theirs.fresh |= QS_SENDMESSAGE;
    // The sender may not live to see the answer: its program is ended, or a message it handles meanwhile faults or
    // Throws. What lp points to goes away with it, so a message nobody has looked at yet is taken back.
    struct TakeBack {
        Queue& q;
        const std::shared_ptr<SentMsg>& s;
        ~TakeBack() { if (!s->done) { s->done = true; std::erase(q.incoming, s); } }
    } takeBack{theirs, s};
    sched::yieldTo(target);
    while (!s->done) {
        // The receiver may send something back before it answers.
        if (!mine.incoming.empty()) serviceSent(mine);
        else sched::wait();
    }
    return s->result;
}

// ---- finding messages ----------------------------------------------------------------------------
bool takePosted(Queue& q, Msg& m, const MsgFilter& f, bool remove) {
    for (auto it = q.posted.begin(); it != q.posted.end(); ++it) {
        bool wndMatch = f.h == 0xFFFF ? it->hwnd == 0 : f.wndOk(it->hwnd);
        if (!wndMatch || !(f.msgOk(it->message) || it->message == WM_QUIT)) continue;
        m = *it;
        if (remove) { q.posted.erase(it); noteFetched(m); }
        return true;
    }
    return false;
}

bool needsPaint(const Wnd* w) { return !w->update.empty() || w->internalPaint; }

Wnd* paintWindowUnder(Wnd* w) {
    if (!w->visible()) return nullptr;
    if (needsPaint(w)) return w;
    for (Wnd* c = w->firstChild; c; c = c->next)
        if (Wnd* r = paintWindowUnder(c)) return r;
    return nullptr;
}

bool takePaint(Queue& q, Msg& m, const MsgFilter& f) {
    if (!f.msgOk(WM_PAINT)) return false;
    Wnd* w = nullptr;
    if (!f.h) w = nextPaintWindow(q.task);
    else if (Wnd* root = wnd(f.h); root && isVisibleDeep(root)) w = paintWindowUnder(root);
    if (!w) return false;
    m = Msg{};
    m.hwnd = w->h;
    m.message = WM_PAINT;
    m.time = sched::ticks();
    m.pt = cursorPos();
    return true;
}

Timer* dueTimer(Task* t, const MsgFilter& f, Clock::time_point now) {
    Timer* best = nullptr;
    for (Timer& tm : g_timers) {
        if (tm.task != t || tm.due > now) continue;
        if (!f.wndOk(tm.hwnd) || !f.msgOk(tm.sys ? WM_SYSTIMER : WM_TIMER)) continue;
        if (!best || tm.due < best->due) best = &tm;
    }
    return best;
}

bool takeTimer(Queue& q, Msg& m, const MsgFilter& f, bool remove) {
    auto now = Clock::now();
    Timer* tm = dueTimer(q.task, f, now);
    if (!tm) return false;
    m = Msg{};
    m.hwnd = tm->hwnd;
    m.message = tm->sys ? WM_SYSTIMER : WM_TIMER;
    m.wParam = tm->id;
    m.lParam = tm->proc.v;
    m.time = sched::ticks();
    m.pt = cursorPos();
    if (remove) {
        // Keep the rhythm, but never deliver a burst to catch up.
        tm->due += tm->period;
        if (tm->due <= now) tm->due = now + tm->period;
    }
    return true;
}

std::optional<Clock::time_point> nextDeadline(Queue& q, const MsgFilter& f) {
    std::optional<Clock::time_point> d = inputDeadline(q.task);
    for (const Timer& tm : g_timers) {
        if (tm.task != q.task || !f.wndOk(tm.hwnd) || !f.msgOk(tm.sys ? WM_SYSTIMER : WM_TIMER)) continue;
        if (!d || tm.due < *d) d = tm.due;
    }
    if (auto c = clipboardDeadline(q.task); c && (!d || *c < *d)) d = c;
    return d;
}

// A PeekMessage loop found nothing. Programs that merely spin get slowed down to about a thousand rounds
// a second, and to a hundred when nothing comes of it for a while (input ends the wait at once); programs that compute between two peeks are left alone. A loop that draws a little between the
// peeks is an animation without a clock of its own, made for the speed of the video cards of the time:
// Solitaire's falling cards would be over before anybody saw them.
constexpr milliseconds kAnimationStep{8};
constexpr u64 kStint = 20000;                                // instructions that count as computing
void idlePeek(Queue& q, u16 pmFlags) {
    u64 ic = q.task->cpu.icount;
    const u64 done = ic - q.peekIcount;
    const bool drew = drawSerial() != q.peekDrawn;
    // A program that prints peeks after every line, so that its Cancel button works.
    const bool working = done > kStint || gdi::printSerial() != q.peekPrinted;
    // Small pieces of work, like Write breaking one line after the other, add up before there is a pause.
    const bool busy = !working && !drew && done > kStint / 10;
    q.stint = busy ? q.stint + done : 0;
    const bool pause = q.stint > kStint;
    if (pause) q.stint = 0;
    q.peekIcount = ic;
    q.peekPrinted = gdi::printSerial();
    q.peekDrawn = drawSerial();
    q.emptyPeeks = working || busy ? 0 : q.emptyPeeks + 1;
    const bool spinning = q.emptyPeeks > 3 || pause;
    q.idlePeeks = working || busy || drew ? 0 : q.idlePeeks + 1;
    auto until = std::max(Clock::now() + milliseconds(q.idlePeeks > 40 ? 10 : 1), drew ? q.pace + kAnimationStep : Clock::time_point{});
    if (spinning) q.pace = until;
    if (pmFlags & PM_NOYIELD) {
        if (spinning) std::this_thread::sleep_until(until);  // other tasks must not run
    } else if (spinning) {
        sched::wait(until);
    } else {
        sched::yield();
    }
}

// ---- hooks ---------------------------------------------------------------------------------------
bool applies(const Hook& h, Task* t) { return h.task == 0 || (t && h.task == t->h); }

u32 callHook(const std::shared_ptr<Hook>& h, int code, u16 wp, u32 lp) {
    Queue& q = myQueue();
    struct Scope {
        Queue& q;
        Scope(Queue& q_, const std::shared_ptr<Hook>& h) : q(q_) { q.hookStack.push_back(h); }
        ~Scope() { q.hookStack.pop_back(); }
    } scope(q, h);
    api::CallOpts o;
    o.ax = h->dgroup ? h->dgroup : q.task->hInst;
    u32 r = api::callFar(h->proc, api::Args().w(u16(s16(code))).w(wp).d(lp), o);
    // Most hook procedures are declared to return a 16-bit value and leave garbage in DX. Only the journal
    // playback hook returns a real DWORD (the delay).
    return h->id == win16::WH_JOURNALPLAYBACK ? r : u32(lo16(r));
}

// The hook after h in its chain that applies to the running task.
std::shared_ptr<Hook> nextHook(const Hook* h) {
    int slot = hookSlot(h->id);
    if (slot < 0) return nullptr;
    const auto& chain = g_hooks[slot];
    bool past = false;
    bool present = std::any_of(chain.begin(), chain.end(), [&](const auto& x) { return x.get() == h; });
    for (const auto& x : chain) {
        if (x.get() == h) { past = true; continue; }
        // A hook that was removed while it ran continues with everything older than itself.
        bool older = present ? past : x->handle >> 16 < h->handle >> 16;
        if (older && applies(*x, sched::cur())) return x;
    }
    return nullptr;
}

u32 addHook(int id, FarPtr proc, u16 inst, HTASK16 task) {
    int slot = hookSlot(id);
    if (slot < 0 || !proc) return 0;
    if (!api::isHostEntry(proc) && !mem::valid(proc)) return 0;
    auto h = std::make_shared<Hook>();
    h->handle = make32(kHookMagic, g_nextHook++);
    if (!g_nextHook) g_nextHook = 1;
    h->id = id;
    h->proc = proc;
    h->task = task;
    h->owner = sched::cur();
    Module* m = inst ? kernel::moduleFrom(inst) : kernel::moduleFrom(proc.sel());
    // For a program use the instance that asked; a DLL has just one data segment.
    if (m && m->isDll) h->dgroup = m->dgroup;
    else if (Task* t = sched::cur()) h->dgroup = t->hInst;
    auto& chain = g_hooks[slot];
    if (task) {
        chain.insert(chain.begin(), h);                // task hooks run before system hooks
    } else {
        auto at = std::find_if(chain.begin(), chain.end(), [](const auto& x) { return x->task == 0; });
        chain.insert(at, h);
    }
    if (id == WH_JOURNALPLAYBACK || id == WH_JOURNALRECORD) sched::wakeAll();
    return h->handle;
}

bool removeHook(const std::function<bool(const Hook&)>& pred, int slot) {
    auto& chain = g_hooks[slot];
    auto it = std::find_if(chain.begin(), chain.end(), [&](const auto& h) { return pred(*h); });
    if (it == chain.end()) return false;
    chain.erase(it);
    return true;
}

// The structure WH_CALLWNDPROC procedures see is SendMessage's argument block.
bool runCallWndHook(HWND16& h, u16& msg, u16& wp, u32& lp) {
    api::Scratch s(10);
    mem::wr32(s.ptr(0), lp);
    mem::wr16(s.ptr(4), wp);
    mem::wr16(s.ptr(6), msg);
    mem::wr16(s.ptr(8), h);
    Wnd* w = wnd(h);
    callHooks(WH_CALLWNDPROC, HC_ACTION, w && w->task && w->task != sched::cur(), s.ptr().v);
    lp = mem::rd32(s.ptr(0));
    wp = mem::rd16(s.ptr(4));
    msg = mem::rd16(s.ptr(6));
    h = mem::rd16(s.ptr(8));
    return wnd(h) != nullptr;
}

void taskExit(Task& t) {
    Queue& q = queueOf(&t);
    for (auto step : {menuTaskExit, clipboardTaskExit, inputTaskExit, resTaskExit})
        sched::cleanupStep("the clean-up of USER", [&] { step(t); });
    q.dead = true;                                // others may be waiting for an answer, so this has to be reached
    q.posted.clear();
    q.host.clear();
    while (!q.incoming.empty()) { auto s = q.incoming.front(); q.incoming.pop_front(); finishSent(s, 0); }
    std::erase_if(g_timers, [&](const Timer& x) { return x.task == &t; });
    for (auto& chain : g_hooks)
        std::erase_if(chain, [&](const auto& h) { return h->owner == &t || (h->task && h->task == t.h); });
}
}  // namespace

// ---- queues --------------------------------------------------------------------------------------
Queue& queueOf(Task* t) {
    if (!t->user) {
        auto q = std::make_shared<Queue>();
        q->task = t;
        t->user = q;
    }
    return *static_cast<Queue*>(t->user.get());
}

bool MsgFilter::wndOk(HWND16 x) const {
    if (!h || x == h) return true;
    if (h == 0xFFFF) return x == 0;
    for (Wnd* w = wnd(x); w && w->isChild(); w = w->parent)
        if (w->parent && w->parent->h == h) return true;
    return false;
}

void postToTask(Task* t, const Msg& m) {
    if (!t) return;
    Queue& q = queueOf(t);
    if (q.dead) return;
    q.posted.push_back(m);
    q.fresh |= QS_POSTMESSAGE;
    if (t != sched::cur()) sched::wake(t);
}

u32 callApi(const char* module, u16 ordinal, const api::Args& args) {
    FarPtr p = api::lookup(module, ordinal);
    return p ? api::callFar(p, args, {.ax = 0, .setDS = false}) : 0;
}

// ---- window procedures ---------------------------------------------------------------------------
u32 callProc(FarPtr proc, HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (!proc) return 0;
    api::CallOpts o;
    if (Wnd* w = wnd(h)) o.ax = w->hInst;
    if (!o.ax) if (Task* t = sched::cur()) o.ax = t->hInst;
    api::Args a;
    a.words.reserve(5);
    a.w(h).w(msg).w(wp).d(lp);
    if (msg == WM_DESTROY) clipboardOwnerClosing(h);
    if (msg != WM_PAINT) return api::callFar(proc, a, o);
    // The caret is drawn by inverting pixels, so it must be gone while the window repaints them.
    struct Painting {
        HWND16 h;
        int thrown = std::uncaught_exceptions();
        explicit Painting(HWND16 h_) : h(h_) { caretSuspend(h); }
        ~Painting() {
            if (std::uncaught_exceptions() > thrown) paintAbandoned(h);
            caretResume(h);
        }
    } painting(h);
    return api::callFar(proc, a, o);
}

u32 sendMsg(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (h == HWND_BROADCAST) {
        forEachTopLevel([&](Wnd* w) { sendMsg(w->h, msg, wp, lp); });
        return 1;
    }
    Wnd* w = wnd(h);
    if (!w) return 0;
    if (!g_hooks[WH_CALLWNDPROC + 1].empty()) {
        if (!runCallWndHook(h, msg, wp, lp)) return 0;
        w = wnd(h);
    }
    if (w->task && w->task != sched::cur()) return sendToTask(w->task, h, msg, wp, lp);
    return callProc(w->proc, h, msg, wp, lp);
}

u32 sendMsgStr(HWND16 h, u16 msg, u16 wp, std::string_view s) {
    api::Scratch buf(s);
    return sendMsg(h, msg, wp, buf.ptr().v);
}

bool postMsg(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Msg m;
    m.hwnd = h; m.message = msg; m.wParam = wp; m.lParam = lp;
    m.time = sched::ticks();
    m.pt = cursorPos();
    if (h == HWND_BROADCAST) {
        forEachTopLevel([&](Wnd* w) { m.hwnd = w->h; postToTask(w->task, m); });
        return true;
    }
    if (!h) { postToTask(sched::cur(), m); return true; }
    Wnd* w = wnd(h);
    if (!w) return false;
    postToTask(w->task ? w->task : sched::cur(), m);
    return true;
}

// ---- retrieving ----------------------------------------------------------------------------------
// A dialog procedure, a hook or a message from another program may start a loop, a drag for example, while the windows
// of this program are being destroyed. No input comes any more, so the loop would keep the program from ending.
bool lastWait(Queue& q) {
    if (!q.task->ending) return false;
    q.quit = true;
    return true;
}

namespace {
// With until the caller waits: it is told when.
bool retrieve(Msg& m, const MsgFilter& f, u16 pmFlags, bool block, std::optional<Clock::time_point>* until) {
    Queue& q = myQueue();
    bool remove = pmFlags & PM_REMOVE;
    gdi::endFlash();
    justHidden(0);
    if ((block || until) && sched::ticks() - q.lastYield > 10) {
        // A program that always finds messages still lets the others run now and then.
        q.lastYield = sched::ticks();
        sched::yield();
    }
    for (;;) {
        serviceSent(q);
        processInput(q.task);
        inputIdle(q.task);
        bool got = takePosted(q, m, f, remove);
        if (!got && q.quit) {
            m = Msg{};
            m.message = WM_QUIT;
            m.wParam = q.quitCode;
            m.time = sched::ticks();
            m.pt = cursorPos();
            if (remove) q.quit = false;
            got = true;
        }
        const size_t posted = q.posted.size();
        // While its menu is open a program takes the input only to drop it. What the user does once it has closed is not.
        if (!got && !(until && !popupOpen())) got = takeInput(q, m, f, remove);
        if (!got) {
            // Input may have turned into posted messages: the mouse wheel does.
            if (!q.incoming.empty() || !q.host.empty() || q.posted.size() > posted) continue;
            flushMenus();
            got = takePaint(q, m, f) || takeTimer(q, m, f, remove);
        }
        if (got) {
            q.last = m;
            if (!g_hooks[WH_GETMESSAGE + 1].empty()) {
                api::Scratch s(18);
                writeMsg(s, m);
                callHooks(WH_GETMESSAGE, HC_ACTION, 0, s.ptr().v);
                u32 extra = m.extra;
                m = readMsg(s);
                m.extra = extra;
            }
            return true;
        }
        flushPresents();
        platform().settled();
        clipboardIdle(q.task);
        if (clipboardPoll(q.task)) continue;
        if (until) { *until = nextDeadline(q, f); q.lastYield = sched::ticks(); return false; }
        if (!block) { idlePeek(q, pmFlags); return false; }
        if (lastWait(q)) continue;
        q.lastYield = sched::ticks();
        sched::wait(nextDeadline(q, f));
    }
}
}  // namespace

bool readMessage(Msg& m, const MsgFilter& f, u16 pmFlags, bool block) { return retrieve(m, f, pmFlags, block, nullptr); }
void answerSent() { serviceSent(myQueue()); }
bool pollMessage(Msg& m, std::optional<Clock::time_point>& until) { return retrieve(m, {}, PM_REMOVE, false, &until); }
bool getMsg(Msg& m, HWND16 filter, u16 first, u16 last) {
    readMessage(m, {filter, first, last}, PM_REMOVE, true);
    return m.message != WM_QUIT;
}
bool peekMsg(Msg& m, HWND16 filter, u16 first, u16 last, bool remove) {
    return readMessage(m, {filter, first, last}, remove ? PM_REMOVE : PM_NOREMOVE, false);
}

bool translateMsg(const Msg& m) {
    if (m.message == WM_KEYUP || m.message == WM_SYSKEYUP) return true;
    if (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN) return false;
    Queue& q = myQueue();
    for (char c : charsForKey(q, m)) {
        Msg cm = m;
        cm.message = m.message == WM_SYSKEYDOWN ? WM_SYSCHAR : WM_CHAR;
        cm.wParam = u8(c);
        postToTask(q.task, cm);
    }
    return true;
}

u32 dispatchMsg(const Msg& m) {
    if ((m.message == WM_TIMER || m.message == WM_SYSTIMER) && m.lParam) {
        FarPtr proc(m.lParam);
        api::CallOpts o;
        if (Wnd* w = wnd(m.hwnd)) o.ax = w->hInst;
        else if (m.hwnd) return 0;                    // the window died after the message was fetched
        if (!o.ax) o.ax = sched::cur()->hInst;
        return api::callFar(proc, api::Args().w(m.hwnd).w(m.message).w(m.wParam).d(sched::ticks()), o);
    }
    Wnd* w = wnd(m.hwnd);
    if (!w) return 0;
    u32 r = callProc(w->proc, m.hwnd, m.message, m.wParam, m.lParam);
    if (m.message == WM_PAINT) paintDispatched(m.hwnd);
    return r;
}

Msg readMsg(FarPtr p) {
    Msg m;
    m.hwnd = mem::rd16(p);
    m.message = mem::rd16(p + 2);
    m.wParam = mem::rd16(p + 4);
    m.lParam = mem::rd32(p + 6);
    m.time = mem::rd32(p + 10);
    m.pt = mem::rdPoint(p + 14);
    return m;
}
void writeMsg(FarPtr p, const Msg& m) {
    mem::wr16(p, m.hwnd);
    mem::wr16(p + 2, m.message);
    mem::wr16(p + 4, m.wParam);
    mem::wr32(p + 6, m.lParam);
    mem::wr32(p + 10, m.time);
    mem::wrPoint(p + 14, m.pt);
}

void pumpOne(bool block) {
    Msg m;
    if (!readMessage(m, {}, PM_REMOVE, block)) return;
    if (m.message == WM_QUIT) {
        // Belongs to the program's main loop. Pace callers that keep pumping until a condition changes.
        Queue& q = myQueue();
        q.quit = true;
        q.quitCode = m.wParam;
        sched::wait(Clock::now() + milliseconds(5));
        return;
    }
    translateMsg(m);
    dispatchMsg(m);
}

u32 lastMessagePos() { return packPoint(myQueue().last.pt); }
u32 lastMessageTime() { return myQueue().last.time; }

// ---- timers --------------------------------------------------------------------------------------
constexpr int kTimerTick = 55;                              // ms
static u16 addTimer(HWND16 h, u16 id, u16 ms, FarPtr proc, bool sys) {
    Wnd* w = h ? wnd(h) : nullptr;
    if (h && !w) return 0;
    Task* t = w && w->task ? w->task : sched::cur();
    // Timers run on the clock tick of the PC: about 18 messages a second are the limit, however short the interval.
    // Animations ask for 10 or 20 ms and count on that. The timers of MMSYSTEM are the precise ones.
    milliseconds period(std::max<int>(ms, kTimerTick));
    auto it = std::find_if(g_timers.begin(), g_timers.end(), [&](const Timer& x) {
        return x.task == t && x.hwnd == h && x.sys == sys && x.id == id;
    });
    if (it == g_timers.end()) {
        if (!h) {
            auto used = [&](u16 v) { return std::any_of(g_timers.begin(), g_timers.end(), [&](const Timer& x) { return !x.hwnd && x.id == v; }); };
            do { id = g_nextTimerId++; if (g_nextTimerId < 0x100) g_nextTimerId = 0x100; } while (!id || used(id));
        }
        g_timers.push_back({});
        it = g_timers.end() - 1;
    }
    *it = {id, h, t, proc, sys, period, Clock::now() + period};
    if (t != sched::cur()) sched::wake(t);
    return id ? id : 1;
}
static bool dropTimer(HWND16 h, u16 id, bool sys) {
    Wnd* w = h ? wnd(h) : nullptr;
    Task* t = w && w->task ? w->task : sched::cur();
    return std::erase_if(g_timers, [&](const Timer& x) { return x.task == t && x.hwnd == h && x.id == id && x.sys == sys; }) > 0;
}
u16 setTimer(HWND16 h, u16 id, u16 ms, FarPtr proc) { return addTimer(h, id, ms, proc, false); }
bool killTimer(HWND16 h, u16 id) { return dropTimer(h, id, false); }

void queueRemoveWindow(HWND16 h) {
    if (!h) return;
    std::erase_if(g_timers, [&](const Timer& x) { return x.hwnd == h; });
    for (Task* t : sched::all()) {
        if (!t->user) continue;
        Queue& q = queueOf(t);
        std::erase_if(q.posted, [&](const Msg& m) { return m.hwnd == h; });
        for (auto it = q.incoming.begin(); it != q.incoming.end();) {
            if ((*it)->hwnd != h) { ++it; continue; }
            finishSent(*it, 0);
            it = q.incoming.erase(it);
        }
    }
    clipboardWindowDied(h);
    endPopup(h);
}

// ---- hooks ---------------------------------------------------------------------------------------
bool hasHook(int hookId) {
    int slot = hookSlot(hookId);
    if (slot < 0) return false;
    Task* t = sched::cur();
    return std::any_of(g_hooks[slot].begin(), g_hooks[slot].end(), [&](const auto& h) { return applies(*h, t); });
}
u32 callHooks(int hookId, int code, u16 wp, u32 lp, bool* any) {
    if (any) *any = false;
    int slot = hookSlot(hookId);
    if (slot < 0 || g_hooks[slot].empty()) return 0;
    Task* t = sched::cur();
    for (const auto& h : g_hooks[slot]) {
        if (!applies(*h, t)) continue;
        if (any) *any = true;
        std::shared_ptr<Hook> keep = h;
        return callHook(keep, code, wp, lp);   // the rest of the chain runs through CallNextHookEx
    }
    return 0;
}

// ---- registered strings --------------------------------------------------------------------------
u16 registerString(std::string_view name) {
    if (name.empty()) return 0;
    std::string key = text::upperStr(name);
    if (auto it = g_stringIds.find(key); it != g_stringIds.end()) return it->second;
    if (g_strings.size() >= 0x3F00) return 0;
    u16 id = u16(0xC000 + g_strings.size() + 1);
    g_strings.push_back(std::string(name));
    g_stringIds[key] = id;
    return id;
}
std::string registeredString(u16 id) {
    return id > 0xC000 && size_t(id - 0xC001) < g_strings.size() ? g_strings[id - 0xC001] : std::string();
}

// ---- session end ---------------------------------------------------------------------------------
bool queryEndSession() {
    std::vector<HWND16> tops, asked;
    forEachTopLevel([&](Wnd* w) { tops.push_back(w->h); });
    bool ok = true;
    for (HWND16 h : tops) {
        if (!wnd(h)) continue;
        asked.push_back(h);
        if (!sendMsg(h, WM_QUERYENDSESSION, 0, 0)) { ok = false; break; }
    }
    for (HWND16 h : asked) if (wnd(h)) sendMsg(h, WM_ENDSESSION, ok, 0);
    return ok;
}
void endSession() {
    Task* me = sched::cur();
    for (Task* t : std::vector<Task*>(sched::all())) if (t != me) sched::terminate(t);
    throw TaskExit{0};
}

// ==== API =========================================================================================
namespace {

u16 aGetMessage(FarPtr lpmsg, u16 h, u16 first, u16 last) {
    if (!mem::valid(lpmsg, 18, true)) return 0;
    Msg m;
    bool r = getMsg(m, h, first, last);
    writeMsg(lpmsg, m);
    return r;
}
u16 aPeekMessage(FarPtr lpmsg, u16 h, u16 first, u16 last, u16 flags) {
    if (!mem::valid(lpmsg, 18, true)) return 0;
    Msg m;
    if (!readMessage(m, {h, first, last}, flags, false)) return 0;
    writeMsg(lpmsg, m);
    return 1;
}
u16 aGetMessage2(FarPtr lpmsg, u16 h, u16 first, u16 last, u16 flags, u16 wait) {
    if (!mem::valid(lpmsg, 18, true)) return 0;
    Msg m;
    if (!readMessage(m, {h, first, last}, flags, wait)) return 0;
    writeMsg(lpmsg, m);
    return wait ? m.message != WM_QUIT : 1;
}
u16 aPostMessage(u16 h, u16 msg, u16 wp, u32 lp) { return postMsg(h, msg, wp, lp); }
u32 aSendMessage(u16 h, u16 msg, u16 wp, u32 lp) { return sendMsg(h, msg, wp, lp); }
void aWaitMessage() {
    Queue& q = myQueue();
    for (;;) {
        // Sent messages are handled on the way, as in GetMessage; they do not end the wait.
        serviceSent(q);
        processInput(q.task);
        inputIdle(q.task);
        flushMenus();
        flushPresents();
        clipboardIdle(q.task);
        clipboardPoll(q.task);
        MsgFilter all;
        Msg m;
        if (!q.posted.empty() || q.quit || inputStatus(q) || takePaint(q, m, all) || takeTimer(q, m, all, false)) return;
        platform().settled();
        if (lastWait(q)) return;
        sched::wait(nextDeadline(q, all));
    }
}
u16 aTranslateMessage(FarPtr lpmsg) { return translateMsg(readMsg(lpmsg)); }
u32 aDispatchMessage(FarPtr lpmsg) { return dispatchMsg(readMsg(lpmsg)); }
void aReplyMessage(u32 r) {
    Queue& q = myQueue();
    if (q.receiving && !q.receiving->done) { finishSent(q.receiving, r); sched::yieldTo(q.receiving->from); }
}
u16 aPostAppMessage(u16 task, u16 msg, u16 wp, u32 lp) {
    Task* t = sched::find(task);
    if (!t) return 0;
    Msg m;
    m.message = msg; m.wParam = wp; m.lParam = lp;
    m.time = sched::ticks();
    m.pt = cursorPos();
    postToTask(t, m);
    return 1;
}
void aPostQuitMessage(s16 code) { Queue& q = myQueue(); q.quit = true; q.quitCode = u16(code); }
u16 aInitApp(u16) { myQueue(); return 1; }
u16 aRegisterWindowMessage(FarPtr name) { return registerString(mem::str(name, 255)); }
u32 aGetMessagePos() { return lastMessagePos(); }
u32 aGetMessageTime() { return lastMessageTime(); }
u32 aGetMessageExtraInfo() { return myQueue().last.extra; }
u16 aInSendMessage() { return myQueue().receiving != nullptr; }
u16 aQuerySendMessage(u16, u16, u16, FarPtr) { return 0; }
u16 aSetMessageQueue(s16) { return 1; }                  // queues grow as needed
u32 aCallWindowProc(FarPtr proc, u16 h, u16 msg, u16 wp, u32 lp) { return callProc(proc, h, msg, wp, lp); }

u16 aSetTimer(u16 h, u16 id, u16 ms, FarPtr proc) { return setTimer(h, id, ms, proc); }
u16 aKillTimer(u16 h, u16 id) { return killTimer(h, id); }
u16 aSetSystemTimer(u16 h, u16 id, u16 ms, FarPtr proc) { return addTimer(h, id, ms, proc, true); }
u16 aKillSystemTimer(u16 h, u16 id) { return dropTimer(h, id, true); }
u32 aGetTickCount() { return sched::ticks(); }
u32 aGetTimerResolution() { return 54925; }              // microseconds per system timer tick

u32 aSetWindowsHook(s16 id, FarPtr proc) {
    // Without a module and task: message filters watch the caller, everything else the whole system.
    Task* t = sched::cur();
    return addHook(id, proc, 0, id == s16(WH_MSGFILTER) ? t->h : 0);
}
u32 aSetWindowsHookEx(s16 id, FarPtr proc, u16 inst, u16 task) {
    if (task && !sched::find(task)) return 0;
    bool systemOnly = id == s16(WH_JOURNALRECORD) || id == s16(WH_JOURNALPLAYBACK) || id == s16(WH_SYSMSGFILTER);
    return addHook(id, proc, inst, systemOnly ? 0 : task);
}
u16 aUnhookWindowsHook(s16 id, FarPtr proc) {
    int slot = hookSlot(id);
    return slot >= 0 && removeHook([&](const Hook& h) { return h.proc == proc; }, slot);
}
u16 aUnhookWindowsHookEx(u32 handle) {
    for (int s = 0; s < kHookIds; s++) if (removeHook([&](const Hook& h) { return h.handle == handle; }, s)) return 1;
    return 0;
}
u32 callNext(u32 handle, s16 code, u16 wp, u32 lp) {
    Queue& q = myQueue();
    std::shared_ptr<Hook> cur;
    for (auto& chain : g_hooks) for (auto& h : chain) if (h->handle == handle) cur = h;
    if (!cur && !q.hookStack.empty()) cur = q.hookStack.back();
    if (!cur) return 0;
    std::shared_ptr<Hook> n = nextHook(cur.get());
    return n ? callHook(n, code, wp, lp) : 0;
}
u32 aCallNextHookEx(u32 handle, s16 code, u16 wp, u32 lp) { return callNext(handle, code, wp, lp); }
u32 aDefHookProc(s16 code, u16 wp, u32 lp, FarPtr phook) {
    // The stored value is what SetWindowsHook returned. The running hook decides when it is unusable.
    Queue& q = myQueue();
    u32 handle = q.hookStack.empty() && mem::valid(phook, 4) ? mem::rd32(phook) : 0;
    return callNext(handle, code, wp, lp);
}
u16 aCallMsgFilter(FarPtr lpmsg, s16 code) {
    if (callHooks(WH_SYSMSGFILTER, code, 0, lpmsg.v)) return 1;
    return callHooks(s16(WH_MSGFILTER), code, 0, lpmsg.v) != 0;
}
u32 aSetEventHook(FarPtr proc) { u32 old = g_eventHook.v; g_eventHook = proc; return old; }

u32 aGetQueueStatus(u16 flags) {
    Queue& q = myQueue();
    processInput(q.task);
    u16 now = inputStatus(q);
    if (!q.incoming.empty()) now |= QS_SENDMESSAGE;
    if (!q.posted.empty() || q.quit) now |= QS_POSTMESSAGE;
    Msg m;
    if (takePaint(q, m, {})) now |= QS_PAINT;
    if (dueTimer(q.task, {}, Clock::now())) now |= QS_TIMER;
    u16 fresh = q.fresh & now;
    q.fresh &= u16(~flags);
    return make32(fresh & flags, now & flags);
}
u16 aGetInputState() {
    Queue& q = myQueue();
    processInput(q.task);
    return (inputStatus(q) & (QS_KEY | QS_MOUSEBUTTON)) != 0;
}
void aUserYield() { serviceSent(myQueue()); sched::yield(); }
u16 aIsUserIdle() { return 1; }
u16 aSignalProc(u16, u16, u16, u32) { return 0; }
void aLockMyTask(u16) {}
u16 aGetNextQueueWindow(u16, s16) { return 0; }

void aOldExitWindows() { throw TaskExit{0}; }
u16 aExitWindows(u32, u16) {
    if (!queryEndSession()) return 0;
    endSession();
}
u16 aExitWindowsExec(FarPtr, FarPtr) { return 0; }       // there is no DOS to go back to
void aNop() {}
}  // namespace

void registerMsgApi(api::ModuleDef& m) {
    m.fn(2, "OLDEXITWINDOWS", &aOldExitWindows);
    m.fn(3, "ENABLEOEMLAYER", &aNop);
    m.fn(4, "DISABLEOEMLAYER", &aNop);
    m.fn(5, "INITAPP", &aInitApp);
    m.fn(6, "POSTQUITMESSAGE", &aPostQuitMessage);
    m.fn(7, "EXITWINDOWS", &aExitWindows);
    m.fn(10, "SETTIMER", &aSetTimer);
    m.fn(11, "BEAR11", &aSetSystemTimer);
    m.fn(12, "KILLTIMER", &aKillTimer);
    m.fn(13, "GETTICKCOUNT", &aGetTickCount);
    m.fn(14, "GETTIMERRESOLUTION", &aGetTimerResolution);
    m.fn(15, "GETCURRENTTIME", &aGetTickCount);
    m.fn(108, "GETMESSAGE", &aGetMessage);
    m.fn(109, "PEEKMESSAGE", &aPeekMessage);
    m.fn(110, "POSTMESSAGE", &aPostMessage);
    m.fn(111, "SENDMESSAGE", &aSendMessage);
    m.fn(112, "WAITMESSAGE", &aWaitMessage);
    m.fn(113, "TRANSLATEMESSAGE", &aTranslateMessage);
    m.fn(114, "DISPATCHMESSAGE", &aDispatchMessage);
    m.fn(115, "REPLYMESSAGE", &aReplyMessage);
    m.fn(116, "POSTAPPMESSAGE", &aPostAppMessage);
    m.fn(118, "REGISTERWINDOWMESSAGE", &aRegisterWindowMessage);
    m.fn(119, "GETMESSAGEPOS", &aGetMessagePos);
    m.fn(120, "GETMESSAGETIME", &aGetMessageTime);
    m.fn(121, "SETWINDOWSHOOK", &aSetWindowsHook);
    m.fn(122, "CALLWINDOWPROC", &aCallWindowProc);
    m.fn(123, "CALLMSGFILTER", &aCallMsgFilter);
    m.fn(182, "BEAR182", &aKillSystemTimer);
    m.fn(184, "QUERYSENDMESSAGE", &aQuerySendMessage);
    m.fn(192, "INSENDMESSAGE", &aInSendMessage);
    m.fn(234, "UNHOOKWINDOWSHOOK", &aUnhookWindowsHook);
    m.fn(235, "DEFHOOKPROC", &aDefHookProc);
    m.fn(246, "EXITWINDOWSEXEC", &aExitWindowsExec);
    m.fn(266, "SETMESSAGEQUEUE", &aSetMessageQueue);
    m.fn(274, "GETNEXTQUEUEWINDOW", &aGetNextQueueWindow);
    m.fn(276, "LOCKMYTASK", &aLockMyTask);
    m.fn(288, "GETMESSAGEEXTRAINFO", &aGetMessageExtraInfo);
    m.fn(291, "SETWINDOWSHOOKEX", &aSetWindowsHookEx);
    m.fn(292, "UNHOOKWINDOWSHOOKEX", &aUnhookWindowsHookEx);
    m.fn(293, "CALLNEXTHOOKEX", &aCallNextHookEx);
    m.fn(314, "SIGNALPROC", &aSignalProc);
    m.fn(321, "SETEVENTHOOK", &aSetEventHook);
    m.fn(323, "GETMESSAGE2", &aGetMessage2);
    m.fn(332, "USERYIELD", &aUserYield);
    m.fn(333, "ISUSERIDLE", &aIsUserIdle);
    m.fn(334, "GETQUEUESTATUS", &aGetQueueStatus);
    m.fn(335, "GETINPUTSTATE", &aGetInputState);
    sched::onTaskExit(taskExit);
    sched::onAwait(answerSent);
}
}  // namespace user
