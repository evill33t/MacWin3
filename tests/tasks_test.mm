// Several programs at once, and programs that end at the wrong moment: tests of the scheduler and of everything
// that keeps state across a call into program code. Tasks with native window procedures on the headless platform.
//
//   tasks_test [CASE...]            all cases, or only some
//   tasks_test stress ROUNDS SEED   the scheduler alone, for longer; worth it in a build with -fsanitize=thread
//   tasks_test chaos ROUNDS SEED    pop-up menus of programs that do random things; also with -fsanitize=address
#include "platform/mac/cocoa.h"

#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <random>
#include <thread>

#include "ext/ext.h"
#include "ext/mm_guest.h"
#include "kernel/kernel_internal.h"
#include "platform/headless/headless_internal.h"
#include "platform/mac/theme.h"
#include "platform/mainwait.h"
#include "user/controls.h"
#include "user/res_private.h"
#include "user/wnd_private.h"

using namespace win16;
using namespace std::chrono_literals;
using api::Args;
using Clk = sched::Clock;

static std::atomic<int> g_checks{0}, g_failed{0};
#define CHECK(c) check((c), #c, __LINE__)
#define EQ(a, b) checkEq((long long)(a), (long long)(b), #a " == " #b, __LINE__)
static void check(bool ok, const char* what, int line) {
    g_checks++;
    if (!ok) { g_failed++; printf("  FAILED line %d: %s\n", line, what); }
}
static void checkEq(long long a, long long b, const char* what, int line) {
    g_checks++;
    if (a != b) { g_failed++; printf("  FAILED line %d: %s (%lld, expected %lld)\n", line, what, a, b); }
}

// ==== helpers =====================================================================================
static u32 callIn(const char* module, const char* name, const Args& a) {
    FarPtr p = api::lookup(module, name);
    if (!p) { printf("  no export %s\n", name); g_failed++; return 0; }
    return api::callFar(p, a, {.setDS = false});
}
static u32 call(const char* name, const Args& a = {}) { return callIn("USER", name, a); }
static u16 call16(const char* name, const Args& a = {}) { return lo16(call(name, a)); }

struct Seen { HWND16 h; u16 msg, wp; u32 lp; };
static std::function<std::optional<u32>(const Seen&)> g_hook;   // of the current case, for all its windows
static u32 testProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (auto hook = g_hook) if (auto r = hook({h, msg, wp, lp})) return *r;
    return user::defWindowProc(h, msg, wp, lp);
}
static HWND16 window(const char* title, u32 style = WS_OVERLAPPEDWINDOW | WS_VISIBLE, HWND16 parent = 0, Rect r = {100, 100, 500, 400}) {
    user::CreateParams p;
    p.className = "TaskTest";
    p.title = title;
    p.style = style;
    p.x = r.left; p.y = r.top; p.w = r.w(); p.h = r.h();
    p.parent = parent;
    p.hInst = sched::cur()->hInst;
    return user::createWindow(p);
}
static bool alive(Task* t) { return std::find(sched::all().begin(), sched::all().end(), t) != sched::all().end(); }
// Handles messages for a while, or until something has come true.
static void drain(int ms, const std::function<bool()>& until = {}) {
    const auto end = Clk::now() + std::chrono::milliseconds(ms);
    while (Clk::now() < end && !(until && until())) {
        user::Msg m;
        if (user::peekMsg(m, 0, 0, 0, true)) { if (m.message == WM_QUIT) return; user::dispatchMsg(m); }
        else sched::wait(Clk::now() + 1ms);
    }
}
// Waits without looking at messages.
static void await(const std::function<bool()>& until) {
    for (const auto end = Clk::now() + 5s; Clk::now() < end && !until();) sched::wait(Clk::now() + 1ms);
}
static GuestFault fault(const char* what) { GuestFault f; f.what = what; return f; }
static void task(std::function<void(Task&)> f) {
    sched::create([f](Task& t) {
        // What a loaded program would have: a data segment with a stack, and a module.
        const u16 sel = kernel::globalLock(kernel::globalAlloc(GMEM_ZEROINIT, 0x8000, 1)).sel();
        t.cpu.loadSeg(S_SS, sel);
        t.cpu.loadSeg(S_DS, sel);
        t.cpu.sp(0x7000);
        t.hInst = t.h = sel;
        t.module = kernel::findModule("USER");
        f(t);
    });
}
// A task that has to get to the end of f; the frame checks that.
static std::atomic<int> g_playing{0};
static void play(std::function<void(Task&)> f) { g_playing++; task([f](Task& t) { f(t); g_playing--; }); }
static void onlyTask() { drain(5000, [] { return sched::all().size() == 1; }); }
static void quitRequest() {
    InputEvent e{};
    e.type = InputEvent::QuitRequest;
    hostevents::post(std::move(e));
}
// A native panel, as MacPlatform shows it: the task waits until another thread says that the user is done.
static void panel(std::function<void()> untilClosed, const sched::Serve& serve = {}) {
    sched::awaitHost([&](std::function<void()> finish) { std::thread([=] { untilClosed(); finish(); }).detach(); }, serve);
}

// ==== scheduler ===================================================================================
static void taskList() {
    play([](Task& me) {
        // The multimedia service creates tasks while a program runs, which may be walking through the list.
        static bool ran, reached;
        static Task *a, *b;
        ran = reached = false;
        std::thread([] {
            a = sched::create([](Task&) { ran = true; });
            b = sched::create([](Task&) { sched::wait(Clk::now() + 1ms); reached = true; });
        }).join();
        EQ(sched::all().size(), 1);
        CHECK(!ran);
        sched::terminate(b);                             // reaches it all the same
        for (int i = 0; i < 100 && !(ran && !alive(b)); i++) sched::wait(Clk::now() + 5ms);
        CHECK(ran);
        CHECK(!alive(a) && !alive(b));
        CHECK(!reached);
        Task* own = sched::create([](Task&) {});         // one that the running program starts is there at once
        CHECK(alive(own));
        CHECK(alive(&me));
    });
}

static void blockingThrows() {
    static bool busy;
    static int overlaps;
    static std::atomic<bool> done;
    busy = false; overlaps = 0; done = false;
    play([](Task&) {
        bool caught = false;
        try { sched::blocking([] { throw std::runtime_error("the host call failed"); }); } catch (std::exception&) { caught = true; }
        CHECK(caught);
        busy = true;
        usleep(50000);                                   // no wait: nobody else may run
        busy = false;
        done = true;
    });
    play([](Task&) {
        while (!done) { if (busy) overlaps++; sched::wait(Clk::now() + 1ms); }
        EQ(overlaps, 0);
    });
}

static void awaitedPanel() {
    // A program shows a panel. Others can go on sending to its windows.
    static HWND16 busy;
    static std::atomic<bool> open, close;
    static bool closed;
    busy = 0; open = close = closed = false;
    play([](Task&) {
        busy = window("Busy");
        drain(20);
        panel([] { open = true; for (int i = 0; i < 3000 && !close; i++) usleep(1000); });
        closed = true;
        drain(20);
    });
    play([](Task&) {
        await([] { return open.load(); });
        EQ(user::sendMsg(busy, WM_GETTEXTLENGTH, 0, 0), 4);
        CHECK(!closed);
        const HWND16 mine = window("Second");            // takes the activation, which the first one is told about
        CHECK(!closed);
        user::destroyWindow(mine);
        close = true;
    });
}
static void leavingPanel() {
    // Ended, or leaving with Throw, while the panel is open: what is on the stack may go only after the panel.
    static std::atomic<bool> open, shut;
    static HWND16 h;
    play([](Task&) {
        for (int how = 0; how < 2; how++) {
            open = shut = false;
            static Task* t;
            t = nullptr;
            task([how](Task& me) {
                h = window("Panel");
                t = &me;
                g_hook = [](const Seen& s) -> std::optional<u32> { if (s.h == h && s.msg == WM_USER) throw api::GuestThrow{0}; return {}; };
                struct Data { ~Data() { CHECK(shut); } } onStack;
                bool caught = false;
                try { panel([] { open = true; usleep(60000); shut = true; }); } catch (api::GuestThrow&) { caught = true; }
                CHECK(caught && how);                    // the other way is TaskExit, which ends the task
            });
            await([] { return open.load(); });
            CHECK(!shut);
            if (how) user::sendMsg(h, WM_USER, 0, 0); else sched::terminate(t);
            await([] { return !alive(t); });
            CHECK(shut);
            CHECK(!user::wnd(h));
        }
    });
}

// ---- pop-up menus --------------------------------------------------------------------------------
namespace {
struct Scripted {                                        // the headless platform keeps menus open only for scripts
    headless::HeadlessPlatform& p = static_cast<headless::HeadlessPlatform&>(platform());
    Scripted() { p.scripted = true; }
    std::shared_ptr<headless::Popup> open() { std::lock_guard<std::mutex> lk(p.mu); return p.popup; }
    void choose(u16 id) { p.answerPopup(id); }
};
Scripted& screen() { static Scripted s; return s; }
}  // namespace
static HMENU16 popupMenu() {
    const HMENU16 sub = call16("CREATEPOPUPMENU"), m = call16("CREATEPOPUPMENU");
    api::Scratch t(8);
    std::memcpy(mem::ptr(t, 4), "One", 4);
    call("APPENDMENU", Args().w(sub).w(MF_STRING).w(21).d(t.ptr().v));
    call("APPENDMENU", Args().w(m).w(MF_STRING).w(11).d(t.ptr().v));
    call("APPENDMENU", Args().w(m).w(MF_STRING | MF_GRAYED).w(12).d(t.ptr().v));
    call("APPENDMENU", Args().w(m).w(MF_POPUP).w(sub).d(t.ptr().v));
    return m;
}
static u16 track(HMENU16 m, HWND16 h) { screen(); return call16("TRACKPOPUPMENU", Args().w(m).w(0).w(200).w(200).w(0).w(h).d(0)); }

static void popupOpen() {
    // The program works while its menu is open: timers, paints and posted messages arrive, and it hears of every item.
    static std::vector<std::string> log;
    static std::atomic<int> ticks;
    static std::atomic<bool> painted, posted, idle;
    static HWND16 h;
    log.clear();
    ticks = 0; painted = posted = idle = false; h = 0;
    play([](Task&) {
        g_hook = [](const Seen& m) -> std::optional<u32> {
            if (m.h != h || !h) return {};
            if (m.msg == WM_TIMER) { ticks++; return 0; }
            if (m.msg == WM_PAINT) painted = true;
            if (m.msg == WM_USER) { posted = true; user::invalidate(h, nullptr, false); return 0; }
            if (m.msg == WM_ENTERIDLE) { idle = true; EQ(m.wp, MSGF_MENU); }
            if (m.msg == WM_RBUTTONUP || m.msg == WM_KEYDOWN) log.push_back("input");
            if (m.msg == WM_COMMAND) log.push_back("command " + std::to_string(m.wp));
            if (m.msg == WM_MENUSELECT) {
                char b[40];
                snprintf(b, sizeof b, lo16(m.lp) == 0xFFFF ? "end" : lo16(m.lp) & MF_POPUP ? "sub %x" : "%d %x", lo16(m.lp) & MF_POPUP ? lo16(m.lp) : m.wp, lo16(m.lp));
                log.push_back(b);
            }
            return {};
        };
        h = window("Menu");
        drain(20);
        const HMENU16 m = popupMenu();
        user::setTimer(h, 1, 55, {});
        painted = false;
        user::postMsg(h, WM_USER, 0, 0);
        user::postMsg(h, WM_RBUTTONUP, 0, 0);            // belongs to the menu
        EQ(track(m, h), 1);
        user::killTimer(h, 1);
        CHECK(log.empty() || log.back() == "end");
        drain(20);
        const std::vector<std::string> want{"11 8080", "12 8081", "sub 8090", "21 8080", "end", "command 21"};
        CHECK(log == want);
        if (log != want) for (const std::string& l : log) printf("    %s\n", l.c_str());
        user::destroyWindow(h);
    });
    play([](Task&) {
        await([] { return screen().open() != nullptr; });
        const auto p = screen().open();
        await([] { return ticks >= 3 && painted && posted && idle; });
        auto over = [&](HMENU16 menu, u16 id, u16 flags) { hostevents::menuHighlight(p->owner, menu, id, flags); };
        const HMENU16 top = p->model->hmenu, sub = p->model->items[2].sub->hmenu;
        idle = false;
        over(top, 11, 0x8080);
        over(top, 11, 0x8080);                           // the pointer moved within the item
        await([] { return idle.load(); });
        over(top, 12, 0x8081);
        over(top, sub, 0x8090);
        over(sub, 21, 0x8080);
        screen().choose(21);
    });
}
static void popupEnds() {
    // EndMenu, the end of the window, WM_QUIT, Throw and the end of the program all take the menu away.
    static HWND16 h;
    static int how;
    static std::atomic<int> round;
    round = 0;
    play([](Task&) {
        g_hook = [](const Seen& m) -> std::optional<u32> {
            if (m.h != h || !h || m.msg != WM_TIMER) return {};
            switch (how) {
            case 0: call("ENDMENU"); break;
            case 1: user::destroyWindow(h); break;
            case 2: call("POSTQUITMESSAGE", Args().w(7)); break;
            case 3: throw api::GuestThrow{0};
            case 4: sched::terminate(sched::cur()); break;
            }
            return 0;
        };
        for (how = 0; how < 5; how++) {
            static Task* t;
            static bool returned, thrown;
            t = nullptr;
            returned = thrown = false;
            task([](Task& me) {
                t = &me;
                h = window("Menu");
                const HMENU16 m = popupMenu();
                user::setTimer(h, 1, 55, {});
                try { track(m, h); returned = true; } catch (api::GuestThrow&) { thrown = true; }
                if (how == 2) { user::Msg q; CHECK(!user::getMsg(q, 0, 0, 0)); EQ(q.wParam, 7); }
                if (user::wnd(h)) user::killTimer(h, 1);
            });
            await([] { return t && !alive(t); });
            CHECK(!screen().open());
            EQ(returned, how < 3);
            EQ(thrown, how == 3);
        }
        // Another menu can be opened afterwards, but not a second one at the same time. EndMenu before a menu is
        // on the screen counts as well.
        static int inner;
        inner = -1;
        h = 0;
        static HWND16 w;
        w = window("Again");
        static HMENU16 m;
        m = popupMenu();
        g_hook = [](const Seen& x) -> std::optional<u32> {
            if (x.h == w && x.msg == WM_ENTERIDLE) { inner = track(m, w); call("ENDMENU"); }
            return {};
        };
        track(m, w);
        EQ(inner, 0);
        static bool shown;
        shown = false;
        g_hook = [](const Seen& x) -> std::optional<u32> {
            if (x.h == w && x.msg == WM_INITMENUPOPUP) call("ENDMENU");
            if (x.h == w && x.msg == WM_ENTERIDLE) shown = true;
            return {};
        };
        track(m, w);
        CHECK(!shown);
    });
}

static bool menuOpen() { return screen().open() != nullptr; }
static void popupAndDialogs() {
    // A menu closes before a dialog appears or another window becomes active, whatever program that belongs to. Dialogs
    // can have menus of their own, also while the program is still inside its first TrackPopupMenu.
    static HWND16 h, other;
    static std::atomic<int> how;
    static std::atomic<bool> done;
    static int inner, told;
    static bool still;
    play([](Task&) {
        g_hook = [](const Seen& m) -> std::optional<u32> {
            if (m.h == h && h && m.msg == WM_CANCELMODE) { told++; if (how == 2) return 0; }    // does not matter then
            if (m.h != h || !h || m.msg != WM_TIMER || done.exchange(true)) return {};
            switch (how) {
            case 0: user::sendMsg(h, WM_CANCELMODE, 0, 0); break;
            case 1: user::messageBox(h, "text", "title", MB_OK); break;
            case 2: user::messageBox(0, "text", "title", MB_OK); break;
            case 3: user::enableWindow(h, false); user::enableWindow(h, true); break;
            case 4: other = window("Other"); break;
            }
            still = menuOpen();
            if (how != 4) return 0;
            user::setTimer(other, 1, 55, {});
            inner = track(popupMenu(), other);
            user::destroyWindow(other);
            return 0;
        };
        std::thread user([] {                            // chooses from the second menu, or gives up
            for (int i = 0; i < 5000 && how < 5; i++) { usleep(1000); if (how == 4 && done && menuOpen()) { usleep(20000); screen().choose(11); } }
            for (int i = 0; i < 100; i++) { screen().choose(0); usleep(1000); }
        });
        for (how = 0; how < 5; how++) {
            h = window("Menu");
            const HMENU16 m = popupMenu();
            user::setTimer(h, 1, 55, {});
            done = false; still = true; inner = -1; told = 0;
            EQ(track(m, h), 1);
            CHECK(done && !still);
            EQ(told, how < 4);
            if (how == 4) EQ(inner, 1);
            user::destroyWindow(h);
        }
        user.join();
    });
}
static void popupBusy() {
    // The user has closed the menu, but the program or another one is busy and does not notice at once.
    static HWND16 a, b;
    static std::atomic<bool> held, asked, over;
    static int keys;
    a = b = 0; held = asked = over = false; keys = 0;
    play([](Task&) {
        g_hook = [](const Seen& m) -> std::optional<u32> {
            if (m.h == a && a && m.msg == WM_KEYDOWN) keys++;
            if (m.h == a && a && m.msg == WM_TIMER && m.wp == 2) { held = true; user::killTimer(a, 2); await([] { return over.load(); }); return 0; }
            if (m.h == b && b && m.msg == WM_INITMENUPOPUP) asked = true;
            return {};
        };
        a = window("A");
        drain(20);
        user::setFocus(a);
        const HMENU16 m = popupMenu();
        user::setTimer(a, 1, 55, {});
        for (int i = 0; i < 5; i++) { EQ(track(m, a), 1); drain(30); }
        over = true;
        drain(50);
        EQ(keys, 5);                                     // what the user types after the menu is not for the menu
        over = false;
        user::setTimer(a, 2, 55, {});
        track(m, a);
        user::destroyWindow(a);
    });
    play([](Task&) {
        while (!over) {
            sched::yield();
            usleep(20000);                               // computes, and has the menu closed meanwhile
            if (auto p = screen().open()) {
                screen().choose(11);
                InputEvent e{};
                e.type = InputEvent::KeyDown; e.win = p->owner; e.vk = 'A'; e.chars = "a";
                hostevents::post(e);
            }
            usleep(20000);
        }
        b = window("B");
        drain(3000, [] { return held.load(); });
        screen().choose(0);
        // The first program is still inside TrackPopupMenu. Menus work as always: the menu bar asks its program ...
        const HMENU16 file = popupMenu(), bar = call16("CREATEMENU");
        call("APPENDMENU", Args().w(bar).w(MF_POPUP).w(file).p(api::Scratch(std::string_view("Bar"))));
        call("SETMENU", Args().w(b).w(bar));
        std::atomic<bool> answered{false};
        std::thread mainThread([&, host = user::wnd(b)->host] {
            hostevents::menuWillOpen(host, file, 0, true);
            hostevents::menuClosed(host);
            answered = true;
        });
        drain(2000, [&] { return answered.load(); });
        mainThread.join();
        CHECK(asked);
        std::thread user([] { for (int i = 0; i < 2000 && !menuOpen(); i++) usleep(1000); screen().choose(11); });
        EQ(track(file, b), 1);                           // ... and there can be another pop-up menu
        user.join();
        over = true;
        user::destroyWindow(b);
    });
}
static void popupHungry() {
    // The program with the menu always has something to do: it posts messages to itself, or leaves its paint undone.
    // The user and other programs still get their turn.
    static HWND16 h;
    static int how;
    play([](Task&) {
        g_hook = [](const Seen& m) -> std::optional<u32> {
            if (m.h != h || !h) return {};
            if (how == 0 && m.msg == WM_USER) { user::postMsg(h, WM_USER, 0, 0); return 0; }
            if (how == 1 && m.msg == WM_PAINT) return 0;
            return {};
        };
        for (how = 0; how < 2; how++) {
            static Task* t;
            static u16 result;
            t = nullptr; result = 9;
            task([](Task& me) {
                t = &me;
                h = window("Hungry");
                if (how == 0) user::postMsg(h, WM_USER, 0, 0); else user::invalidate(h, nullptr, false);
                result = track(popupMenu(), h);
            });
            await([] { return menuOpen(); });
            auto worst = Clk::duration::zero();
            for (int i = 0; i < 40; i++) {
                const auto from = Clk::now();
                EQ(user::sendMsg(h, WM_GETTEXTLENGTH, 0, 0), 6);
                sched::wait(Clk::now() + 1ms);
                worst = std::max(worst, Clk::now() - from);
            }
            CHECK(worst < 200ms);
            screen().choose(11);
            await([] { return !alive(t); });
            CHECK(!alive(t));
            EQ(result, 1);
        }
    });
}
static void popupOfStranger() {
    // The menu was opened for a window of another program, which destroys it.
    static HWND16 h;
    static bool back;
    h = 0; back = false;
    play([](Task&) { await([] { return h != 0; }); track(popupMenu(), h); back = true; });
    play([](Task&) {
        h = window("Stranger");
        drain(2000, menuOpen);
        drain(30);
        user::destroyWindow(h);
        await([] { return back; });
        CHECK(back);
        screen().choose(0);
        // WM_QUIT came while the menu was open, and then the program fails with its stack used up.
        static Task* t;
        t = nullptr;
        g_hook = [](const Seen& m) -> std::optional<u32> {
            if (m.h != h || !h) return {};
            if (m.msg == WM_TIMER) { call("POSTQUITMESSAGE", Args().w(7)); return 0; }
            if (m.msg == WM_MENUSELECT) { sched::cur()->cpu.sp(2); throw fault("no stack"); }
            return {};
        };
        task([](Task& me) { t = &me; h = window("Full"); user::setTimer(h, 1, 55, {}); track(popupMenu(), h); });
        await([] { return t && !alive(t); });
        CHECK(!menuOpen());
    });
}

// Programs that do anything at any moment while menus are open, and a user who is in a hurry. Whatever happens, everything
// comes to its end, no menu stays open, and the next one can be opened.
static void popupChaos(int rounds, unsigned seed) {
    static std::mt19937 dice;                            // this and what follows is guarded by the baton
    static std::map<HWND16, HMENU16> menus;
    static int depth;
    static std::vector<Task*> workers;
    static std::atomic<bool> stop;
    dice.seed(seed); menus.clear(); workers.clear(); stop = false; depth = 0;
    static auto roll = [](unsigned n) { return dice() % n; };
    g_hook = [](const Seen& s) -> std::optional<u32> {
        auto it = menus.find(s.h);
        if (it == menus.end() || depth >= 6 || sched::cur()->ending) return {};
        const HMENU16 m = it->second;
        const HWND16 h = s.h;
        if (s.msg == WM_USER + 5) { if (roll(3)) user::postMsg(h, WM_USER + 5, 0, 0); return 0; }
        if (roll(s.msg == WM_TIMER || s.msg == WM_ENTERIDLE || s.msg == WM_MENUSELECT || s.msg == WM_INITMENU || s.msg == WM_INITMENUPOPUP ? 5 : 40)) return {};
        struct Deep { Deep() { depth++; } ~Deep() { depth--; } } deep;
        switch (roll(22)) {
        case 0: user::destroyWindow(h); return 0;
        case 1: throw api::GuestThrow{0};
        case 2: throw fault("chaos");
        case 3: throw TaskExit{3};
        case 4: sched::terminate(workers.empty() ? sched::cur() : workers[roll(unsigned(workers.size()))]); break;
        case 5: call("ENDMENU"); break;
        case 6: call("POSTQUITMESSAGE", Args().w(5)); break;
        case 7: call("DESTROYMENU", Args().w(m)); break;
        case 8: track(m, h); break;
        case 9: user::messageBox(roll(2) ? h : HWND16(0), "chaos", "box", MB_OKCANCEL); break;
        case 10: drain(int(roll(8))); break;
        case 11: user::setFocus(0); user::setFocus(h); break;
        case 12: user::enableWindow(h, false); if (user::wnd(h)) user::enableWindow(h, true); break;
        case 13: for (auto& [o, x] : std::map(menus)) if (o != h && roll(2)) { user::sendMsg(o, roll(2) ? WM_CANCELMODE : WM_USER, 0, 0); break; } break;
        case 14: user::postMsg(h, WM_USER + 5, 0, 0); break;
        case 15: user::invalidate(h, nullptr, true); break;
        case 16: call("DELETEMENU", Args().w(m).w(0).w(MF_BYPOSITION)); break;
        case 17: user::sendMsg(h, WM_CANCELMODE, 0, 0); break;
        case 18: { const HWND16 o = window("Other"); if (user::wnd(o)) user::destroyWindow(o); break; }
        case 19: for (auto& [o, x] : std::map(menus)) if (o != h) { user::destroyWindow(o); break; } break;
        case 20: user::setCapture(h); break;
        default: sched::wait(Clk::now() + std::chrono::microseconds(roll(3000))); break;
        }
        return {};
    };
    static auto worker = [](Task& me) {
        workers.push_back(&me);
        struct Out { Task* t; ~Out() { std::erase(workers, t); } } out{&me};
        for (int i = 0; i < 3; i++) {
            const HWND16 h = window("Chaos");
            if (!h) return;
            try {
                const HMENU16 m = popupMenu();
                menus[h] = m;
                user::setTimer(h, 1, 55, {});
                user::invalidate(h, nullptr, true);
                track(m, h);
                drain(int(roll(20)));
            } catch (api::GuestThrow&) {}
            menus.erase(h);
            if (user::wnd(h)) user::destroyWindow(h);
        }
    };
    std::thread hurry([seed] {
        std::mt19937 r(seed + 1);
        while (!stop) {
            usleep(r() % 4000);
            auto p = screen().open();
            if (!p) continue;
            const auto& items = p->model->items;
            const auto& it = items[r() % items.size()];
            switch (r() % 8) {
            case 0: screen().choose(it.id); break;
            case 1: screen().choose(0); break;
            case 2: { InputEvent e{}; e.type = r() & 1 ? InputEvent::KeyDown : InputEvent::MouseDown; e.win = p->owner; e.vk = 'A'; hostevents::post(e); break; }
            case 3: if (r() % 6 == 0) quitRequest(); break;
            case 4: { InputEvent e{}; e.type = InputEvent::WindowClose; e.win = p->owner; if (r() % 6 == 0) hostevents::post(e); break; }
            default: hostevents::menuHighlight(p->owner, p->model->hmenu, it.sub ? it.sub->hmenu : it.id, it.sub ? 0x8090 : 0x8080); break;
            }
        }
    });
    play([rounds](Task&) {
        for (int i = 0; i < rounds; i++) {
            for (int k = 0; k < 40000 && workers.size() >= 3; k++) sched::wait(Clk::now() + 1ms);
            CHECK(workers.size() < 3);
            if (workers.size() >= 3) break;
            const size_t n = workers.size();
            task([](Task& t) { worker(t); });
            for (int k = 0; k < 200 && workers.size() <= n; k++) sched::wait(Clk::now() + 1ms);
        }
        for (int k = 0; k < 20000 && sched::all().size() > 1; k++) sched::wait(Clk::now() + 1ms);     // Quit ends message loops
        CHECK(sched::all().size() == 1);
        CHECK(!menuOpen());
        g_hook = nullptr;
        stop = true;
    });
    for (const auto end = Clk::now() + std::chrono::seconds(60 + rounds / 4); g_playing && Clk::now() < end;) mainexecDrainUntil(Clk::now() + 20ms, [] { return !g_playing; });
    stop = true;
    hurry.join();
    play([](Task&) {
        // As if nothing had happened.
        const HWND16 h = window("After");
        user::setTimer(h, 1, 55, {});
        static bool seen; seen = false;
        g_hook = [h](const Seen& s) -> std::optional<u32> { if (s.h == h && s.msg == WM_TIMER) { seen = menuOpen(); call("ENDMENU"); return 0; } return {}; };
        EQ(track(popupMenu(), h), 1);
        CHECK(seen);
        user::destroyWindow(h);
    });
}

static void endedTwice() {
    // Somebody ends the program once more while it cleans up.
    static Task* victim;
    static HWND16 w1, w2, owned;
    victim = nullptr;
    task([](Task& t) { w1 = window("One"); w2 = window("Two"); victim = &t; drain(5000); });
    play([](Task&) {
        await([] { return victim != nullptr; });
        owned = window("Owned", WS_POPUP | WS_VISIBLE, w1, {10, 10, 60, 60});
        static int again;
        again = 0;
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h == owned && s.msg == WM_DESTROY) { again++; sched::terminate(victim); }
            return {};
        };
        sched::terminate(victim);
        drain(3000, [] { return !alive(victim); });
        EQ(again, 1);
        CHECK(!alive(victim));
        CHECK(!user::wnd(w1) && !user::wnd(w2));
    });
}

// Random operations, with checks that need no luck: exactly one task runs, no wake-up without a deadline is lost.
static int stress(int rounds, unsigned seed, bool host) {
    static std::atomic<int> inside, wrong, lost;
    static std::vector<Task*> live;                      // guarded by the baton: ThreadSanitizer checks that, too
    static std::atomic<bool> stop;
    static std::atomic<int> kills;
    inside = wrong = lost = 0; stop = false; kills = rounds / 100; live.clear();
    static auto enter = [] { if (inside.fetch_add(1)) wrong++; };
    static auto leave = [] { inside--; };
    static auto away = [](auto f) { leave(); struct Back { ~Back() { enter(); } } back; f(); };
    static std::function<void(int, unsigned)> worker;
    worker = [](int left, unsigned from) {
        std::mt19937 r(from);
        Task* me = sched::cur();
        enter();
        live.push_back(me);
        struct Out { Task* t; ~Out() { std::erase(live, t); leave(); } } out{me};
        for (; left > 0; left--) {
            Task* o = live[r() % live.size()];
            if (r() % 300 == 0 && kills > 0) {
                kills--;
                sched::terminate(o);
                sched::create([n = left, s = unsigned(r())](Task&) { worker(n, s); });
            }
            switch (r() % 9) {
            case 0: away([] { sched::yield(); }); break;
            case 1: away([&] { sched::yieldTo(o); }); break;
            case 2: away([&] { sched::wait(Clk::now() + std::chrono::microseconds(r() % 200)); }); break;
            case 3: sched::wake(o); break;
            case 4: away([&] { sched::blocking([&] { usleep(r() % 100); }); }); break;
            case 5: away([&] { sched::wake(me); sched::wait(); }); break;
            case 6: sched::raiseInterrupt(o); break;
            case 7: if (r() % 8 == 0) away([&] { panel([us = r() % 100] { if (us > 20) usleep(us); }); }); break;
            case 8:
                if (r() % 8) break;
                away([&] {                               // the task works meanwhile, which uses up wake-ups
                    panel([us = r() % 200] { if (us > 20) usleep(us); }, [&](std::optional<Clk::time_point>& until) {
                        switch (r() % 5) {
                        case 0: sched::yield(); return true;
                        case 1: sched::wait(Clk::now() + std::chrono::microseconds(r() % 50)); return bool(r() & 1);
                        case 2: sched::wake(me); sched::wait(); return false;
                        case 3: until = Clk::now() + std::chrono::microseconds(r() % 50); return false;
                        default: return false;
                        }
                    });
                });
                break;
            default: break;
            }
        }
    };
    struct Pair { Task* t[2] = {}; int turn = 0, n = 0; };
    static Pair pairs[4];
    for (Pair& p : pairs) {
        p = {};
        for (int k = 0; k < 2; k++) sched::create([&p, k, rounds](Task& me) {        // like SendMessage and its answer
            p.t[k] = &me;
            while (!p.t[!k]) sched::wait(Clk::now() + 1ms);
            while (p.n < rounds) {
                if (p.turn == k) { p.turn = !k; p.n++; if (p.n % 3) sched::yieldTo(p.t[!k]); else sched::wake(p.t[!k]); }
                while (p.turn != k && p.n < rounds) if (!sched::wait(Clk::now() + 5s)) lost++;
            }
            sched::wake(p.t[!k]);
        });
    }
    for (unsigned i = 0; i < 10; i++) sched::create([rounds, s = seed * 100 + i](Task&) { worker(rounds, s); });
    std::thread other;
    if (host) other = std::thread([seed] {
        std::mt19937 r(seed);
        for (int i = 0; !stop; i++) {
            if (i % 40 == 0 && sched::anyAlive()) sched::create([](Task& t) { enter(); CHECK(alive(&t)); leave(); });
            if (r() & 1) sched::wakeAll(); else sched::raiseInterrupt(nullptr);
            usleep(r() % 300);
        }
    });
    const auto end = Clk::now() + std::chrono::seconds(20 + rounds / 500);
    while (sched::anyAlive() && Clk::now() < end) usleep(2000);
    CHECK(!sched::anyAlive());
    stop = true;
    if (other.joinable()) other.join();
    while (sched::anyAlive() && Clk::now() < end) usleep(2000);
    EQ(wrong, 0);
    EQ(lost, 0);
    return wrong + lost;
}

// ==== windows =====================================================================================
static void deadInDestroy() {
    // The program ends, or faults over and over, while its window is being destroyed. The window has to go, and Quit
    // must not wait for its answer.
    static HWND16 dying, hidden;
    static int how, closes;
    play([](Task&) {
        hidden = window("Hidden", WS_OVERLAPPEDWINDOW);
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h == hidden && s.msg == WM_CLOSE) { closes++; return 0; }
            user::Wnd* w = user::wnd(s.h);
            if (s.h != dying || !w || !w->destroying) return {};
            if (how == 0 && s.msg == WM_DESTROY) throw TaskExit{1};
            if (how == 1 && s.msg == WM_WINDOWPOSCHANGING) throw fault("bad pointer in the program");
            if (how == 2 && s.msg == WM_NCDESTROY) throw fault("bad pointer in the program");
            return {};
        };
        for (how = 0; how < 3; how++) {
            closes = 0;
            dying = 0;
            task([](Task&) { dying = window("Dying"); drain(10); user::destroyWindow(dying); });
            sched::wait(Clk::now() + 10ms);
            onlyTask();
            CHECK(dying && !user::wnd(dying));
            quitRequest();
            drain(1000, [] { return closes > 0; });
            EQ(closes, 1);
            drain(50);
        }
        user::destroyWindow(hidden);
        // Leaving with Throw instead: the program may try again.
        static HWND16 w;
        static bool thrown;
        thrown = false;
        g_hook = [](const Seen& s) -> std::optional<u32> { if (s.h == w && s.msg == WM_DESTROY && !std::exchange(thrown, true)) throw api::GuestThrow{0}; return {}; };
        w = window("Again");
        try { user::destroyWindow(w); } catch (api::GuestThrow&) {}
        CHECK(thrown && user::wnd(w));
        user::destroyWindow(w);
        CHECK(!user::wnd(w));
    });
}

static void cleanupCode() {
    // Dialog procedures still run while the windows of a program that has ended are destroyed. The first one leaves
    // nothing of the stack, the others open new windows and wait for messages. None may leave a window behind.
    static std::vector<HWND16> mine;
    static int proper, wrecked, waited;
    static FarPtr proc = api::addHostEntry([](Cpu& c) {
        api::invokePascal(c, +[](HWND16 h, u16 msg, u16, u32) -> u16 {
            if (msg != WM_DESTROY) return 0;
            if (h == mine[0]) {
                wrecked++;
                cpu().loadSeg(S_SS, sched::cur()->hInst);
                cpu().sp(2);
                throw fault("stack overflow in the program");
            }
            proper++;
            if (HWND16 w = window("Late")) mine.push_back(w);
            if (HWND16 w = window("Late child", WS_CHILD | WS_VISIBLE, h)) mine.push_back(w);
            user::sendMsg(h, WM_SYSCOMMAND, SC_MOVE | 2, 0);
            call("WAITMESSAGE");
            for (user::Msg m; user::getMsg(m, 0, 0, 0);) user::dispatchMsg(m);
            waited++;
            return 0;
        }, std::make_index_sequence<4>{});
    }, "dialog procedure");
    mine.clear();
    proper = wrecked = waited = 0;
    task([](Task& t) {
        const auto box = user::DlgBuilder("Box", 0, 0, 100, 60, WS_POPUP | WS_CAPTION | WS_VISIBLE).build();
        for (int i = 0; i < 3; i++) mine.push_back(user::createDialog(t.hInst, box.data(), u32(box.size()), 0, proc, 0));
        mine.push_back(window("Plain"));
        drain(10);
    });
    play([](Task&) {
        onlyTask();
        CHECK(wrecked > 0);
        EQ(proper, 2);
        EQ(waited, 2);
        for (HWND16 h : mine) CHECK(!user::wnd(h));
        // A hook that faults whenever it is called.
        mine.clear();
        task([](Task&) {
            mine.push_back(window("Hooked"));
            for (int i = 0; i < 4; i++) mine.push_back(window("", WS_CHILD | WS_VISIBLE, mine[0], {i * 20, 0, i * 20 + 10, 10}));
            user::setFocus(mine[3]);
            drain(10);
            call("SETWINDOWSHOOK", Args().w(WH_CALLWNDPROC).p(api::addHostEntry([](Cpu&) { throw fault("bad pointer in the hook"); }, "hook")));
        });
        sched::wait(Clk::now() + 5ms);
        onlyTask();
        EQ(mine.size(), 5);
        for (HWND16 h : mine) CHECK(!user::wnd(h));
    });
}

static void hookedMove() {
    // A hook that is told about a drag destroys the window, and so many others that the memory is used again.
    play([](Task&) {
        static HWND16 w;
        w = window("Dragged");
        const FarPtr hook = api::addHostEntry([](Cpu& c) {
            api::invokePascal(c, +[](s16 code, u16, u32) -> u32 {
                if (code != HCBT_MOVESIZE) return 0;
                user::destroyWindow(w);
                for (int i = 0; i < 300; i++) user::destroyWindow(window("", WS_POPUP, 0, {0, 0, 5, 5}));
                return 0;
            }, std::make_index_sequence<3>{});
        }, "hook");
        call("SETWINDOWSHOOK", Args().w(WH_CBT).p(hook));
        user::sendMsg(w, WM_SYSCOMMAND, SC_MOVE | 2, 0);
        call("UNHOOKWINDOWSHOOK", Args().w(WH_CBT).p(hook));
        CHECK(!user::wnd(w));
        EQ(user::capture(), 0);
    });
}

static void measuredMenu() {
    // A window with an owner-drawn menu is destroyed when it is shown and asked for the size of an item.
    play([](Task&) {
        static HWND16 w;
        w = window("Menu", WS_OVERLAPPEDWINDOW);
        const u16 bar = call16("CREATEMENU");
        call("APPENDMENU", Args().w(bar).w(MF_OWNERDRAW).w(7).d(0));
        call("SETMENU", Args().w(w).w(bar));
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h != w || s.msg != WM_MEASUREITEM) return {};
            user::destroyWindow(w);
            for (int i = 0; i < 300; i++) user::destroyWindow(window("", WS_POPUP, 0, {0, 0, 5, 5}));
            return 1;
        };
        user::showWindow(w, SW_SHOW);
        g_hook = nullptr;
        CHECK(!user::wnd(w));
    });
}

static void nestedDestroy() {
    // A window that gets the focus of a dying one destroys more of the same tree.
    play([](Task&) {
        static HWND16 top, child, grand;
        static int ncDestroys;
        ncDestroys = 0;
        top = window("Top");
        child = window("", WS_CHILD, top, {0, 0, 100, 100});
        grand = window("", WS_CHILD | WS_VISIBLE, child, {0, 0, 50, 50});
        user::activate(top, false);
        call("SETFOCUS", Args().w(0));
        const int before = user::wnd(top)->cls->refs;
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h == grand && s.msg == WM_NCDESTROY) ncDestroys++;
            if (s.h == top && s.msg == WM_SETFOCUS && user::wnd(grand)) user::destroyWindow(grand);
            return {};
        };
        user::destroyWindow(child);
        g_hook = nullptr;
        CHECK(!user::wnd(child) && !user::wnd(grand));
        EQ(user::wnd(top)->cls->refs, before - 2);
        EQ(ncDestroys, 1);
        for (int i = 0; i < 300; i++) user::destroyWindow(window("", WS_CHILD, top, {0, 0, 5, 5}));   // uses the memory again
        user::destroyWindow(top);
    });
}

static int clickArrow(HWND16 h) {                        // WM_VSCROLL messages for a click on the lower arrow
    static int n;
    n = 0;
    auto before = g_hook;
    g_hook = [=](const Seen& s) -> std::optional<u32> {
        if (s.h != h || s.msg != WM_VSCROLL) return before ? before(s) : std::optional<u32>();
        n++;
        if (s.wp == SB_LINEDOWN) user::postMsg(h, WM_LBUTTONUP, 0, 0);
        return 0;
    };
    user::Wnd* w = user::wnd(h);
    const Rect r = user::scrollBarRect(h, SB_VERT).offset(w->window.left, w->window.top);
    user::trackScrollBar(h, SB_VERT, {(r.left + r.right) / 2, r.bottom - 4});
    g_hook = before;
    return n;
}
static void scrollTracking() {
    // A program ends, or Throws, in the WM_VSCROLL it gets while the mouse button is down.
    static HWND16 mine, his;
    static int how;
    auto make = [](const char* title) {
        HWND16 h = window(title, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_VSCROLL);
        user::setScrollRange(h, SB_VERT, 0, 100, false);
        return h;
    };
    play([make](Task&) {
        mine = make("Mine");
        drain(10);
        EQ(clickArrow(mine), 2);
        for (how = 0; how < 2; how++) {
            his = 0;
            task([make](Task&) {
                his = make("His");
                drain(10);
                auto off = [](const Seen& s) -> std::optional<u32> {
                    if (s.h != his || s.msg != WM_VSCROLL) return {};
                    if (how) throw api::GuestThrow{0};
                    throw TaskExit{1};
                };
                g_hook = off;
                user::Wnd* w = user::wnd(his);
                const Rect r = user::scrollBarRect(his, SB_VERT).offset(w->window.left, w->window.top);
                try { user::trackScrollBar(his, SB_VERT, {(r.left + r.right) / 2, r.bottom - 4}); } catch (api::GuestThrow&) {}
                g_hook = nullptr;
                EQ(user::capture(), 0);
                EQ(clickArrow(his), 2);
            });
            sched::wait(Clk::now() + 10ms);
            onlyTask();
            g_hook = nullptr;
            EQ(clickArrow(mine), 2);
        }
    });
}

static int presents() { return static_cast<headless::HeadlessPlatform&>(platform()).activity.load(); }
static void heldPaint() {
    // A program ends, or Throws, between BeginPaint and EndPaint. Drawing outside WM_PAINT still has to show at once.
    static HWND16 mine, his;
    static int how;
    static bool thrown;
    static auto measure = [] {
        HDC16 dc = user::getDC(mine);
        const int before = presents();
        for (int i = 0; i < 10; i++) { gdi::fillRect(dc, {i, i, i + 20, i + 20}, gdi::stock(4 /* BLACK_BRUSH */)); usleep(5000); }
        user::releaseDC(mine, dc);
        return presents() - before;
    };
    play([](Task&) {
        mine = window("Animation");
        drain(50);
        CHECK(measure() >= 5);
        for (how = 0; how < 3; how++) {
            thrown = false;
            task([](Task&) {
                his = window("Painter");
                drain(30);
                g_hook = [](const Seen& s) -> std::optional<u32> {
                    if (s.h != his || thrown) return {};
                    if (how == 0 && s.msg == WM_NCPAINT) { thrown = true; throw TaskExit{1}; }
                    if (how == 1 && s.msg == WM_ERASEBKGND) { thrown = true; throw api::GuestThrow{0}; }
                    if (how == 2 && s.msg == WM_PAINT) {
                        thrown = true;
                        api::Scratch ps(32u);
                        call("BEGINPAINT", Args().w(his).p(ps));
                        throw api::GuestThrow{0};
                    }
                    return {};
                };
                user::invalidate(his, nullptr, true);
                user::wnd(his)->ncPending = true;
                try { if (how == 2) user::sendMsg(his, WM_PAINT, 0, 0); else user::PaintScope p(his); } catch (api::GuestThrow&) {}
                CHECK(thrown);
                drain(400);                              // goes on, with nothing left over from the paint
            });
            drain(1000, [] { return thrown; });
            drain(50);
            CHECK(measure() >= 5);
            onlyTask();
        }
        g_hook = nullptr;
    });
}

static void modalOwner() {
    // A dialog box over the window of another program: when its program is ended, the window must be usable again.
    static HWND16 owner, dlg;
    static Task* victim;
    dlg = 0;
    play([](Task&) {
        owner = window("Owner");
        task([](Task& t) {
            victim = &t;
            auto box = user::DlgBuilder("Stop?", 0, 0, 100, 60, WS_POPUP | WS_CAPTION | WS_VISIBLE).item("BUTTON", "OK", 1, 5, 5, 30, 12, WS_TABSTOP).build();
            user::dialogBoxNative(box, owner, [](HWND16 h, u16 m, u16, u32, u32&) { dlg = h; return m == WM_INITDIALOG; });
        });
        drain(3000, [] { return dlg && !user::wnd(owner)->enabled(); });
        CHECK(!user::wnd(owner)->enabled());
        sched::terminate(victim);
        drain(3000, [] { return !alive(victim); });
        CHECK(!user::wnd(dlg));
        CHECK(user::wnd(owner)->enabled());
    });
}

static void emptiedList() {
    // The parent empties a list box when it is asked something about an item.
    play([](Task&) {
        static HWND16 top, list;
        static int compares;
        top = window("Top");
        auto make = [](u32 style) {
            user::CreateParams p;
            p.className = "LISTBOX";
            p.style = WS_CHILD | WS_VISIBLE | LBS_NOTIFY | style;
            p.w = p.h = 200;
            p.parent = top;
            p.hInst = sched::cur()->hInst;
            return user::createWindow(p);
        };
        list = make(LBS_MULTIPLESEL | LBS_HASSTRINGS);
        for (int i = 0; i < 5; i++) { api::Scratch t{std::string_view("Entry")}; user::sendMsg(list, LB_ADDSTRING, 0, t.ptr().v); }
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h != top || s.msg != 0x0131 /* WM_LBTRACKPOINT */) return {};
            CHECK(s.wp > 0);
            user::sendMsg(list, LB_RESETCONTENT, 0, 0);
            return 0;
        };
        user::sendMsg(list, WM_LBUTTONDOWN, MK_LBUTTON, make32(20, 50));
        user::sendMsg(list, WM_LBUTTONUP, 0, make32(20, 50));
        EQ(user::sendMsg(list, LB_GETCOUNT, 0, 0), 0);
        EQ(user::sendMsg(list, LB_GETCARETINDEX, 0, 0), 0);
        user::destroyWindow(list);

        g_hook = nullptr;
        list = make(LBS_OWNERDRAWFIXED | LBS_SORT);
        for (u32 i = 1; i < 5; i++) user::sendMsg(list, LB_ADDSTRING, 0, i);
        EQ(user::sendMsg(list, LB_GETCOUNT, 0, 0), 4);
        compares = 0;
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h != top || s.msg != WM_COMPAREITEM) return {};
            compares++;
            user::sendMsg(list, LB_RESETCONTENT, 0, 0);
            return 1;
        };
        EQ(user::sendMsg(list, LB_FINDSTRING, 0xFFFF, 3), 0xFFFFFFFFu);
        EQ(compares, 1);
        g_hook = nullptr;
        user::destroyWindow(top);
    });
}

// ==== messages and input ==========================================================================
static std::set<Task*> g_frees;                          // tasks whose memory goes with them, as that of real programs
static void lostSender() {
    // The sender of a message is ended before the receiver has looked at it: the pointer in it is dead.
    static HWND16 busy;
    static Task* sender;
    static bool sent;
    static int received;
    busy = 0; sender = nullptr; sent = false; received = 0;
    play([](Task&) {
        busy = window("Busy");
        g_hook = [](const Seen& s) -> std::optional<u32> { if (s.h != busy || s.msg != WM_USER) return {}; received++; return 1; };
        drain(3000, [] { return sent; });
        await([] { return !alive(sender); });            // does not look at its messages
        drain(50);
        EQ(received, 0);
    });
    task([](Task& t) {
        await([] { return busy != 0; });
        sender = &t;
        g_frees.insert(&t);
        FarPtr p = kernel::globalLock(kernel::globalAlloc(GMEM_FIXED | GMEM_ZEROINIT, 64, t.h));
        sent = true;
        user::sendMsg(busy, WM_USER, 0, p.v);
        CHECK(false);
    });
    play([](Task&) {
        await([] { return sent; });
        sched::wait(Clk::now() + 20ms);
        sched::terminate(sender);
    });
}

static void inputState() {
    // What a program did to the pointer and the keyboard is undone when it ends, and not when another one does.
    struct State { Rect clip; int count; bool hardware; };
    static auto state = [] {
        api::Scratch o(8u);
        call("GETCLIPCURSOR", Args().p(o));
        const int count = s16(call16("SHOWCURSOR", Args().w(1))) - 1;
        call("SHOWCURSOR", Args().w(0));
        const bool on = call16("ENABLEHARDWAREINPUT", Args().w(0));
        call("ENABLEHARDWAREINPUT", Args().w(on));
        return State{mem::rdRect(o), count, on};
    };
    static auto set = [](Rect clip) {
        api::Scratch r(8u);
        mem::wrRect(r, clip);
        call("CLIPCURSOR", Args().p(r));
        call("SHOWCURSOR", Args().w(0));
        call("ENABLEHARDWAREINPUT", Args().w(0));
    };
    play([](Task&) {
        const State start = state();
        static State game;
        task([](Task&) {
            window("Game");
            set({10, 20, 110, 120});
            task([](Task&) {});                          // has nothing to do with it
            sched::wait(Clk::now() + 5ms);
            drain(1000, [] { return sched::all().size() == 2; });
            game = state();
        });
        sched::wait(Clk::now() + 5ms);
        onlyTask();
        EQ(game.clip.left, 10);
        EQ(game.clip.right, 110);
        EQ(game.count, start.count - 1);
        CHECK(!game.hardware);
        const State end = state();
        CHECK(end.clip == start.clip);
        EQ(end.count, start.count);
        CHECK(end.hardware);
    });
}

// ==== libraries ===================================================================================
static void ddeTwoClients() {
    // Two programs call DdeConnect at the same time, and the first one to begin is not the last one to end.
    static HWND16 server;
    static int inits, finished;
    static bool second;
    static u32 conv[3];
    static FarPtr callback = api::addHostEntry([](Cpu& c) {
        api::invokePascal(c, +[](u16, u16, u32, u32, u32, u32, u32, u32) -> u32 { return 0; }, std::make_index_sequence<8>{});
    }, "ddecb");
    server = 0; inits = finished = 0; second = false;
    std::fill(std::begin(conv), std::end(conv), 0);
    play([](Task&) {
        g_hook = [](const Seen& s) -> std::optional<u32> {
            if (s.h != server || !server) return {};
            if (s.msg == WM_DDE_INITIATE) {
                // The first one is kept waiting until the second one asks, too, and that one a little longer.
                if (inits++ == 0) await([] { return second; });
                if (inits < 3) sched::wait(Clk::now() + 20ms);
                user::sendMsg(s.wp, WM_DDE_ACK, server, s.lp);
                return 0;
            }
            if (s.msg == WM_DDE_TERMINATE) { user::postMsg(s.wp, WM_DDE_TERMINATE, server, 0); return 0; }
            return {};
        };
        server = window("Server");
        drain(8000, [] { return finished == 2; });
        drain(50);
    });
    for (int k = 0; k < 2; k++) play([k](Task&) {
        await([k] { return server && (!k || inits > 0); });
        api::Scratch id(4u), s{std::string_view("Server")}, t{std::string_view("Topic")};
        callIn("DDEML", "DDEINITIALIZE", Args().p(id).p(callback).d(0x10 /* APPCMD_CLIENTONLY */).d(0));
        const u32 inst = mem::rd32(id);
        const u32 hs = callIn("DDEML", "DDECREATESTRINGHANDLE", Args().d(inst).p(s).w(1004));
        const u32 ht = callIn("DDEML", "DDECREATESTRINGHANDLE", Args().d(inst).p(t).w(1004));
        if (k) second = true;
        conv[k] = callIn("DDEML", "DDECONNECT", Args().d(inst).d(hs).d(ht).d(0));
        CHECK(conv[k]);
        drain(20);
        if (!k) { conv[2] = callIn("DDEML", "DDECONNECT", Args().d(inst).d(hs).d(ht).d(0)); CHECK(conv[2]); }
        callIn("DDEML", "DDEUNINITIALIZE", Args().d(inst));
        finished++;
    });
}

static void strangersCallback() {
    // A timer callback of one program runs on another one, because its own is busy on the host. It ends its program,
    // Throws or faults: that must not touch the program it interrupts.
    static Task *owner, *other;
    static int how;
    static bool onOther;
    play([](Task& me) {
        other = &me;
        for (how = 0; how < 4; how++) {
            owner = nullptr;
            onOther = false;
            task([](Task& t) { owner = &t; sched::blocking([] { usleep(150000); }); sched::wait(Clk::now() + 1ms); });
            await([] { return owner != nullptr; });
            me.cpu.si(0x1234);
            mm::post(owner, [] {
                onOther = sched::cur() == other;
                sched::cur()->cpu.si(0x4321);
                if (how == 0) throw TaskExit{3};
                if (how == 1) throw api::GuestThrow{0};
                if (how == 2) throw fault("bad pointer in the callback");
                throw std::runtime_error("no memory");
            });
            await([] { return !alive(owner); });
            CHECK(onOther);
            CHECK(!alive(owner));
            EQ(me.cpu.si(), 0x1234);
            if (how == 0) EQ(owner->exitCode, 3);
        }
        // And with nobody else there: a helper task takes the callbacks. It must be there for the next ones as well.
        static std::atomic<int> n;
        n = 0;
        for (int i = 0; i < 2; i++) mm::post(nullptr, [] { n++; throw std::runtime_error("no memory"); });
        sched::blocking([] { for (int i = 0; i < 2000 && n < 2; i++) usleep(1000); });
        EQ(n, 2);
        mm::post(nullptr, [] { n++; });
        sched::blocking([] { for (int i = 0; i < 2000 && n < 3; i++) usleep(1000); });
        EQ(n, 3);
        onlyTask();
    });
}

static void faultyDriver() {
    // An MCI driver in guest code faults when it is closed, by the program or by the end of the program.
    static int closes;
    auto replace = [](u16 ordinal, FarPtr p) { for (auto& e : api::module("USER").exports) if (e.ordinal == ordinal) std::swap(e.addr, p); return p; };
    static FarPtr old[4];
    old[0] = replace(252, api::addHostEntry([](Cpu& c) { api::invokePascal(c, +[](FarPtr, FarPtr, u32) -> u16 { return 0x3004; }, std::make_index_sequence<3>{}); }, "OpenDriver"));
    old[1] = replace(251, api::addHostEntry([](Cpu& c) { api::invokePascal(c, +[](u16, u16, u32, u32) -> u32 { return 0; }, std::make_index_sequence<4>{}); }, "SendDriverMessage"));
    old[2] = replace(254, api::addHostEntry([](Cpu& c) { api::invokePascal(c, +[](u16) -> u16 { return 0; }, std::make_index_sequence<1>{}); }, "GetDriverModuleHandle"));
    old[3] = replace(253, api::addHostEntry([](Cpu& c) {
        api::invokePascal(c, +[](u16, u32, u32) -> u32 { closes++; throw fault("bad pointer in the driver"); }, std::make_index_sequence<3>{});
    }, "CloseDriver"));
    closes = 0;
    play([replace](Task&) {
        static auto mci = [](const char* s) { api::Scratch t{std::string_view(s)}; return lo16(callIn("MMSYSTEM", "MCISENDSTRING", Args().p(t).d(0).w(0).w(0))); };
        static bool after;
        after = false;
        kernel::writeProfileString("mci", "movie", "MOVIE.DRV", "SYSTEM.INI");
        task([](Task&) { EQ(mci("open movie alias m"), 0); mci("close m"); after = true; });
        sched::wait(Clk::now() + 5ms);
        onlyTask();
        CHECK(!after);                                   // the fault ends the program
        EQ(closes, 1);
        task([](Task&) { EQ(mci("open movie alias m"), 0); EQ(mci("open movie alias n"), 0); });
        sched::wait(Clk::now() + 5ms);
        onlyTask();
        EQ(closes, 3);                                   // both, although the first one faulted
        const u16 ordinals[] = {252, 251, 254, 253};
        for (int i = 0; i < 4; i++) replace(ordinals[i], old[i]);
    });
}

// ==== frame =======================================================================================
struct Case { const char* name; void (*run)(); };
static const Case kCases[] = {
    {"taskList", taskList}, {"blockingThrows", blockingThrows}, {"awaitedPanel", awaitedPanel}, {"leavingPanel", leavingPanel},
    {"popupOpen", popupOpen}, {"popupEnds", popupEnds}, {"popupAndDialogs", popupAndDialogs}, {"popupBusy", popupBusy}, {"popupHungry", popupHungry},
    {"popupOfStranger", popupOfStranger}, {"popupChaos", [] { popupChaos(40, 1); }},
    {"endedTwice", endedTwice}, {"deadInDestroy", deadInDestroy}, {"cleanupCode", cleanupCode},
    {"hookedMove", hookedMove}, {"measuredMenu", measuredMenu}, {"nestedDestroy", nestedDestroy}, {"scrollTracking", scrollTracking},
    {"heldPaint", heldPaint}, {"modalOwner", modalOwner}, {"emptiedList", emptiedList}, {"lostSender", lostSender},
    {"inputState", inputState}, {"ddeTwoClients", ddeTwoClients}, {"strangersCallback", strangersCallback}, {"faultyDriver", faultyDriver},
};

int main(int argc, char** argv) {
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        const std::string first = argc > 1 ? argv[1] : "";
        if (first == "stress") {
            mem::init();
            for (bool host : {true, false}) stress(argc > 2 ? atoi(argv[2]) : 5000, argc > 3 ? unsigned(atoi(argv[3])) : 1, host);
            printf("%d checks, %d failed\n", g_checks.load(), g_failed.load());
            fflush(stdout);
            _exit(g_failed != 0);
        }
        const std::string dir = std::filesystem::temp_directory_path() / ("tasks_test." + std::to_string(getpid()));
        std::filesystem::create_directories(dir);
        mem::init();
        kernel::dosInit();
        vfs::init(dir);
        headless::Options o;
        o.scale = 1;
        setPlatform(headless::create(o));
        theme::prewarm(1);
        gdi::init();
        kernel::registerApi();
        gdi::registerApi();
        user::registerApi();
        ext::registerAll();
        api::finalize(false);
        sched::onTaskExit([](Task& t) { if (g_frees.erase(&t)) kernel::globalFreeOwner(t.h); });
        auto finish = [](const char* name) {
            const auto end = Clk::now() + 30s;
            while (sched::anyAlive() && Clk::now() < end) mainexecDrainUntil(Clk::now() + 20ms, [] { return !sched::anyAlive(); });
            if (!sched::anyAlive()) { EQ(g_playing.exchange(0), 0); return; }
            printf("  FAILED: %s does not come to its end\n%d checks, %d failed\n", name, g_checks.load(), g_failed + 1);
            fflush(stdout);
            _exit(1);
        };
        task([](Task&) { user::registerBuiltinClass("TaskTest", CS_DBLCLKS, testProc, 0, IDC_ARROW); });
        finish("the start");
        if (first == "chaos") { popupChaos(argc > 2 ? atoi(argv[2]) : 500, argc > 3 ? unsigned(atoi(argv[3])) : 1); finish("chaos"); }
        else for (const Case& c : kCases) {
            if (argc > 1 && std::none_of(argv + 1, argv + argc, [&](const char* a) { return std::string_view(a) == c.name; })) continue;
            const int before = g_failed;
            c.run();
            finish(c.name);
            g_hook = nullptr;
            printf("%-20s %s\n", c.name, g_failed == before ? "ok" : "FAILED");
        }
        if (argc < 2) { stress(1500, 1, true); stress(1500, 2, false); }
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        printf("%d checks, %d failed\n", g_checks.load(), g_failed.load());
        fflush(stdout);
        _exit(g_failed != 0);
    }
}
