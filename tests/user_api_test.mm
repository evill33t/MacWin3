// USER tests that need no Windows program: messages, input, menus, clipboard, icons, strings. Windows
// with native procedures live on the headless platform; exported functions are called through their
// 16-bit entry points, so argument order and sizes are covered too.
//
//   user_api_test [-v]
#include "platform/mac/cocoa.h"

#include <unistd.h>

#include <cstdio>
#include <filesystem>

#include "common/log.h"
#include "ext/ext.h"
#include "platform/headless/headless_internal.h"
#include "platform/mac/theme.h"
#include "platform/mainwait.h"
#include "user/res_private.h"
#include "user/wnd_private.h"

using namespace win16;
using api::Args;

static int g_checks = 0, g_failed = 0;
#define CHECK(c) check((c), #c, __LINE__)
#define EQ(a, b) checkEq((long long)(a), (long long)(b), #a " == " #b, __LINE__)
#define EQS(a, b) checkStr((a), (b), #a, __LINE__)
static void check(bool ok, const char* what, int line) {
    g_checks++;
    if (!ok) { g_failed++; printf("  FAILED line %d: %s\n", line, what); }
}
static void checkEq(long long a, long long b, const char* what, int line) {
    g_checks++;
    if (a != b) { g_failed++; printf("  FAILED line %d: %s (%lld / %llx, expected %lld / %llx)\n", line, what, a, a, b, b); }
}
static void checkStr(const std::string& a, const std::string& b, const char* what, int line) {
    g_checks++;
    if (a != b) { g_failed++; printf("  FAILED line %d: %s = \"%s\", expected \"%s\"\n", line, what, a.c_str(), b.c_str()); }
}

static u32 call(const char* name, const Args& a = {}) {
    FarPtr p = api::lookup("USER", name);
    if (!p) { printf("  no export %s\n", name); g_failed++; return 0; }
    return api::callFar(p, a, {.setDS = false});
}
static u16 call16(const char* name, const Args& a = {}) { return lo16(call(name, a)); }

// ---- strings -------------------------------------------------------------------------------------
// cdecl: the first argument is nearest the return address, so words are pushed in reverse.
static std::string sprintf16(const char* fmt, std::vector<u16> words) {
    api::Scratch out(1100), f{std::string_view(fmt)};
    Args a;
    for (size_t i = words.size(); i-- > 0;) a.w(words[i]);
    a.p(f).p(out);
    u16 n = lo16(api::callFar(api::lookup("USER", 420), a, {.setDS = false, .cdecl_ = true}));
    std::string s = mem::str(out);
    EQ(n, s.size());
    return s;
}
static void testStrings() {
    printf("strings\n");
    EQS(sprintf16("%d|%i|%u|%x|%X", {u16(-5), 7, 0xFFFF, 0xBEEF, 0xBEEF}), "-5|7|65535|beef|BEEF");
    EQS(sprintf16("%ld|%lu|%lX", {0x86A0, 1, 0xFFFF, 0xFFFF, 0xCDEF, 0x89AB}), "100000|4294967295|89ABCDEF");
    EQS(sprintf16("[%5d][%-5d][%05d][%05d]", {42, 42, 42, u16(-42)}), "[   42][42   ][00042][-0042]");
    EQS(sprintf16("%#x %#X %.4d %c%c%%", {0x1F, 0x1F, 12, 'a', 'b'}), "0x1f 0X1F 0012 ab%");
    api::Scratch s{std::string_view("Hello")};
    EQS(sprintf16("<%s><%8s><%-8s><%.2s>", {s.ptr().off(), s.ptr().sel(), s.ptr().off(), s.ptr().sel(), s.ptr().off(), s.ptr().sel(), s.ptr().off(), s.ptr().sel()}),
        "<Hello><   Hello><Hello   ><He>");
    EQS(sprintf16("%q", {}), "q");
    {
        api::Scratch out(64), f{std::string_view("%s-%d")}, args(6);
        mem::wrFar(args, s); mem::wr16(args.ptr(4), 9);
        EQ(call16("WVSPRINTF", Args().p(out).p(f).p(args)), 7);
        EQS(mem::str(out), "Hello-9");
    }
    auto cmp = [](const char* n, const char* a, const char* b) { api::Scratch x{std::string_view(a)}, y{std::string_view(b)}; return s16(call16(n, Args().p(x).p(y))); };
    EQ(cmp("LSTRCMP", "abc", "abc"), 0);
    EQ(cmp("LSTRCMP", "abc", "ABD"), -1);
    EQ(cmp("LSTRCMP", "abc", "ABC"), -1);
    EQ(cmp("LSTRCMPI", "abc", "ABC"), 0);
    EQ(cmp("LSTRCMPI", "\xE4rger", "\xC4RGER"), 0);
    EQ(cmp("LSTRCMPI", "\xC4rger", "Berg"), -1);
    EQ(cmp("LSTRCMPI", "a", "ab"), -1);
    EQ(cmp("LSTRCMPI", "9", "a"), -1);
    EQ(call("ANSIUPPER", Args().d('a')), 'A');
    api::Scratch t{std::string_view("Gr\xFC\xDF" "e")};
    EQ(call("ANSIUPPER", Args().p(t)), t.ptr().v);
    EQS(mem::str(t), "GR\xDC\xDF" "E");
    EQ(call("ANSINEXT", Args().p(t)), t.ptr(1).v);
    EQ(call("ANSINEXT", Args().p(t.ptr(5))), t.ptr(5).v);
    EQ(call("ANSIPREV", Args().p(t).p(t.ptr(3))), t.ptr(2).v);
    EQ(call("ANSIPREV", Args().p(t).p(t)), t.ptr().v);
    {   // STRINGFUNC takes the function number in CX and pops what that function pops
        FarPtr f = api::lookup("USER", 470);
        u16 sp = cpu().sp();
        EQ(api::callFar(f, Args().p(t), {.setDS = false, .cx = u16(1)}), t.ptr(1).v);
        EQ(api::callFar(f, Args().p(t).p(t.ptr(2)), {.setDS = false, .cx = u16(2)}), t.ptr(1).v);
        EQ(api::callFar(f, Args().p(t), {.setDS = false, .cx = u16(4)}), t.ptr().v);
        EQS(mem::str(t), "gr\xFC\xDF" "e");
        EQ(cpu().sp(), sp);
    }
    CHECK(call16("ISCHARALPHA", Args().w(0xE9)) && !call16("ISCHARALPHA", Args().w('5')) && call16("ISCHARALPHANUMERIC", Args().w('5')));
    CHECK(call16("ISCHARUPPER", Args().w('A')) && call16("ISCHARLOWER", Args().w(0xDF)));
}

static void testRects() {
    printf("rectangles\n");
    api::Scratch a(8), b(8), d(8);
    call("SETRECT", Args().p(a).w(10).w(20).w(110).w(120));
    call("SETRECT", Args().p(b).w(60).w(u16(-5)).w(200).w(50));
    CHECK(mem::rdRect(a) == (Rect{10, 20, 110, 120}));
    EQ(call16("INTERSECTRECT", Args().p(d).p(a).p(b)), 1);
    CHECK(mem::rdRect(d) == (Rect{60, 20, 110, 50}));
    EQ(call16("UNIONRECT", Args().p(d).p(a).p(b)), 1);
    CHECK(mem::rdRect(d) == (Rect{10, -5, 200, 120}));
    call("SETRECT", Args().p(b).w(0).w(0).w(200).w(50));
    EQ(call16("SUBTRACTRECT", Args().p(d).p(a).p(b)), 1);
    CHECK(mem::rdRect(d) == (Rect{10, 50, 110, 120}));
    EQ(call16("PTINRECT", Args().p(a).d(make32(10, 20))), 1);
    EQ(call16("PTINRECT", Args().p(a).d(make32(110, 20))), 0);
    call("INFLATERECT", Args().p(a).w(u16(-60)).w(0));
    EQ(call16("ISRECTEMPTY", Args().p(a)), 1);
    call("OFFSETRECT", Args().p(b).w(3).w(4));
    CHECK(mem::rdRect(b) == (Rect{3, 4, 203, 54}));
    EQ(call16("EQUALRECT", Args().p(b).p(b)), 1);
}

// ---- icons ---------------------------------------------------------------------------------------
static void testIcons() {
    printf("icons, cursors, bitmaps\n");
    api::Scratch andBits(128), xorBits(128);
    std::memset(mem::ptr(andBits, 128), 0xFF, 128);
    std::memset(mem::ptr(andBits, 64), 0x00, 64);          // upper half opaque
    std::memset(mem::ptr(xorBits, 128), 0xF0, 128);
    u16 h = call16("CREATEICON", Args().w(0).w(32).w(32).w(1).w(1).p(andBits).p(xorBits));
    CHECK(h != 0);
    FarPtr p = kernel::globalLock(h);
    EQ(mem::rd16(p + 4), 32);
    EQ(mem::rd16(p + 6), 32);
    api::Scratch len(2), px(4), pa(4);
    u32 sizes = call("DUMPICON", Args().p(p).p(len).p(px).p(pa));
    EQ(lo16(sizes), 128);
    EQ(mem::rd16(len), 12 + lo16(sizes) + hi16(sizes));
    EQ(std::memcmp(mem::ptr(mem::rdFar(pa), 128), mem::ptr(andBits, 128), 128), 0);
    user::IconObj* o = user::iconObj(h);
    CHECK(o && o->img.hasInvert && o->img.img.px[0] == 0xFFFFFFFFu && o->img.img.px[4] == 0xFF000000u && o->img.img.px[31 * 32 + 4] == 0);
    // A block copied by hand is an icon as well.
    std::vector<u8> bytes = user::blockBytes(h);
    u16 own = user::newBlock(bytes.data(), u32(bytes.size()));
    CHECK(user::iconObj(own) && user::iconObj(own)->img.img.px == o->img.img.px);
    u16 copy = call16("COPYICON", Args().w(0).w(h));
    CHECK(copy && copy != h);
    EQ(call16("DESTROYICON", Args().w(h)), 1);
    CHECK(!user::iconObj(h) && user::iconObj(copy));
    EQ(call16("DESTROYICON", Args().w(copy)), 1);
    EQ(call16("DESTROYICON", Args().w(0x1234)), 0);
    {   // planes times bits of a damaged group resource does not fit into an int; still the "most colourful" one
        const u8 group[] = {0, 0, 1, 0, 2, 0, 32, 32, 16, 0, 1, 0, 4, 0, 0, 0, 0, 0, 7, 0, 32, 32, 16, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 9, 0};
        const u16 g = user::newBlock(group, sizeof group);
        EQ(call16("GETICONID", Args().w(g).d(::RT_ICON)), 9);
        kernel::globalFree(g);
    }

    for (u16 id = 0x7F00; id <= 0x7F04; id++) {
        u16 i = call16("LOADICON", Args().w(0).d(id));
        CHECK(i && i == call16("LOADICON", Args().w(0).d(id)));
        user::IconObj* s = user::iconObj(i);
        CHECK(s && s->img.w == 32 && s->img.img.w == 64);
        size_t solid = 0;
        if (s) for (u32 v : s->img.img.px) solid += (v >> 24) > 128;
        CHECK(solid > 1000 && solid < 4096);
    }
    EQ(call16("LOADICON", Args().w(0).d(0x7F05)), 0);
    for (u16 id : {0x7F00, 0x7F01, 0x7F02, 0x7F03, 0x7F04, 0x7F80, 0x7F82, 0x7F83, 0x7F84, 0x7F85}) CHECK(call16("LOADCURSOR", Args().w(0).d(id)) != 0);
    CHECK(user::hostCursorFor(call16("LOADCURSOR", Args().w(0).d(0x7F01))).shape == CursorShape::IBeam);
    u16 cur = call16("CREATECURSOR", Args().w(0).w(3).w(4).w(32).w(32).p(andBits).p(xorBits));
    HostCursor hc = user::hostCursorFor(cur);
    CHECK(hc.shape == CursorShape::Icon && hc.hotX == 3 && hc.hotY == 4 && hc.image.w == 32);
    std::memset(mem::ptr(andBits, 128), 0xFF, 128);
    std::memset(mem::ptr(xorBits, 128), 0, 128);
    u16 none = call16("CREATECURSOR", Args().w(0).w(0).w(0).w(32).w(32).p(andBits).p(xorBits));
    CHECK(user::hostCursorFor(none).shape == CursorShape::None);

    // DrawIcon inverts where AND and XOR are both set
    u16 inv;
    std::memset(mem::ptr(xorBits, 128), 0xFF, 128);
    inv = call16("CREATEICON", Args().w(0).w(32).w(32).w(1).w(1).p(andBits).p(xorBits));
    auto s = std::make_shared<Surface>(40, 40, 1);
    std::fill(s->px.begin(), s->px.end(), 0xFF102030u);
    HDC16 dc = gdi::createWindowDC(0);
    gdi::bindWindowDC(dc, s, 0, 0, 40, 40, Region(Rect{0, 0, 40, 40}), [](Rect) {});
    EQ(call16("DRAWICON", Args().w(dc).w(2).w(2).w(inv)), 1);
    EQ(s->px[2 * 40 + 2], 0xFFEFDFCFu);
    EQ(s->px[0], 0xFF102030u);
    gdi::unbindWindowDC(dc);
    gdi::deleteDC(dc);

    for (auto [id, w, h2] : {std::array<int, 3>{0x7FF1, 16, 16}, {0x7FF7, 56, 39}, {0x7FF8, 14, 14}, {0x7FF2, 36, 18}, {0x7FE3, 8, 9}}) {
        u16 b = call16("LOADBITMAP", Args().w(0).d(u32(id)));
        int bw = 0, bh = 0;
        CHECK(b != 0);
        if (b) gdi::bitmapSize(b, bw, bh);
        EQ(bw, w); EQ(bh, h2);
        gdi::deleteObject(b);
    }
    EQ(call16("GETSYSTEMMETRICS", Args().w(SM_CXSCREEN)), 1280);
    EQ(call16("GETSYSTEMMETRICS", Args().w(SM_CXVSCROLL)), 16);
    EQ(call16("GETSYSTEMMETRICS", Args().w(SM_CXFRAME)), 0);
    EQ(call("GETDIALOGBASEUNITS"), 0x100008);
    api::Scratch v(50);
    EQ(call16("SYSTEMPARAMETERSINFO", Args().w(SPI_GETKEYBOARDSPEED).w(0).p(v).w(0)), 1);
    EQ(mem::rd16(v), 31);
    EQ(call16("SYSTEMPARAMETERSINFO", Args().w(SPI_GETICONTITLELOGFONT).w(50).p(v).w(0)), 1);
    EQS(mem::str(v.ptr(18)), "MS Sans Serif");
    EQ(call16("SYSTEMPARAMETERSINFO", Args().w(999).w(0).p(v).w(0)), 0);
}

// ---- windows with a native procedure -------------------------------------------------------------
struct Seen { HWND16 h; u16 msg, wp; u32 lp; };
static std::vector<Seen> g_seen;
static std::function<std::optional<u32>(const Seen&)> g_hook;
static u32 testProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    Seen s{h, msg, wp, lp};
    g_seen.push_back(s);
    if (g_hook) if (auto r = g_hook(s)) return *r;
    return user::defWindowProc(h, msg, wp, lp);
}
static int count(u16 msg) { int n = 0; for (auto& s : g_seen) n += s.msg == msg; return n; }
static const Seen* last(u16 msg) { for (size_t i = g_seen.size(); i-- > 0;) if (g_seen[i].msg == msg) return &g_seen[i]; return nullptr; }

static HWND16 makeWindow(const char* title, u32 style, HWND16 parent = 0, Rect r = {100, 100, 500, 400}, u16 id = 0) {
    user::CreateParams p;
    p.className = "TestWnd"; p.title = title; p.style = style;
    p.x = r.left; p.y = r.top; p.w = r.w(); p.h = r.h();
    p.parent = parent; p.idOrMenu = id; p.hInst = sched::cur()->hInst;
    return user::createWindow(p);
}
// Runs the message loop until it has been empty for a moment.
static void drain(int ms = 30) {
    auto end = sched::Clock::now() + std::chrono::milliseconds(ms);
    while (sched::Clock::now() < end) {
        user::Msg m;
        if (user::peekMsg(m, 0, 0, 0, true)) {
            if (m.message == WM_QUIT) return;
            user::translateMsg(m);
            user::dispatchMsg(m);
            end = std::max(end, sched::Clock::now() + std::chrono::milliseconds(10));
        } else {
            sched::wait(sched::Clock::now() + std::chrono::milliseconds(2));
        }
    }
}
static InputEvent event(InputEvent::Type t, HWND16 h) {
    InputEvent e{};
    e.type = t;
    if (user::Wnd* w = user::wnd(h)) e.win = w->host;
    return e;
}
static void mouse(InputEvent::Type t, HWND16 top, Point screen, int clicks = 1, int button = 0) {
    InputEvent e = event(t, top);
    e.x = screen.x; e.y = screen.y; e.clicks = clicks; e.button = button;
    hostevents::post(e);
}
static void key(HWND16 top, u8 vk, const char* chars = "", bool ctrl = false, bool alt = false, bool shift = false) {
    InputEvent e = event(InputEvent::KeyDown, top);
    e.vk = vk; e.scan = 1; e.chars = chars; e.ctrl = ctrl; e.alt = alt; e.shift = shift;
    hostevents::post(e);
    e.type = InputEvent::KeyUp;
    hostevents::post(e);
}

// Sizes come from files, too: a dialog template can ask for 32767 by 32767 units.
static void testHugeWindow() {
    printf("huge windows\n");
    user::CreateParams p;
    p.className = "TestWnd"; p.style = WS_POPUP; p.w = p.h = 60000; p.hInst = sched::cur()->hInst;
    const HWND16 h = user::createWindow(p);
    auto sane = [&] { const user::Wnd* w = user::wnd(h); return w && w->window.w() > 1000 && s64(w->window.w()) * w->window.h() <= s64(1) << 25; };
    CHECK(sane());
    if (sane()) {
        user::showWindow(h, SW_SHOWNOACTIVATE);
        CHECK(sane() && user::wnd(h)->surface && user::wnd(h)->surface->w == user::wnd(h)->window.w());
        call16("MOVEWINDOW", Args().w(h).w(0).w(0).w(100).w(32767).w(0));
        CHECK(sane() || user::wnd(h)->window.h() == 8192);
        EQ(user::wnd(h)->window.w(), 100);
        call16("MOVEWINDOW", Args().w(h).w(0).w(0).w(32767).w(32767).w(0));
        CHECK(sane());
    }
    call16("DESTROYWINDOW", Args().w(h));
}

// Windows that own each other, menus that contain each other.
static size_t modelItems(const MenuModel* m) {
    size_t n = 0;
    if (m) for (const MenuItemModel& i : m->items) n += 1 + modelItems(i.sub.get());
    return n;
}
static void testCycles() {
    printf("cycles\n");
    auto popup = [](HWND16 owner) {
        user::CreateParams p;
        p.className = "TestWnd"; p.style = WS_POPUP; p.w = p.h = 50; p.parent = owner; p.hInst = sched::cur()->hInst;
        return user::createWindow(p);
    };
    const HWND16 a = popup(0), b = popup(0), c = popup(a), x = popup(0);
    auto owner = [](HWND16 h) { user::Wnd* o = user::wnd(h)->owner; return o ? o->h : HWND16(0); };
    EQ(owner(c), a);
    call16("SETWINDOWWORD", Args().w(a).w(u16(-8)).w(b));
    EQ(owner(a), b);
    call16("SETWINDOWWORD", Args().w(b).w(u16(-8)).w(c));                   // c belongs to a, a to b
    EQ(owner(b), 0);
    EQ(call16("SETPARENT", Args().w(b).w(c)), 0);
    if (!owner(b)) CHECK(user::setWindowPos(b, 0, 10, 10, 60, 60, SWP_NOACTIVATE));
    call16("SETPARENT", Args().w(c).w(x));                                 // keeps its owner
    EQ(owner(c), a);
    user::destroyWindow(a);
    CHECK(user::wnd(c) && !user::wnd(c)->owner);
    for (HWND16 h : {b, c, x}) user::destroyWindow(h);

    // Each of eight menus holds the next one 14 times: a hundred million ways to the last.
    std::vector<u16> m;
    api::Scratch text("more");
    for (int i = 0; i < 8; i++) m.push_back(call16("CREATEPOPUPMENU", Args()));
    for (size_t i = 0; i + 1 < m.size(); i++) for (int k = 0; k < 14; k++) call16("APPENDMENU", Args().w(m[i]).w(MF_POPUP).w(m[i + 1]).p(text));
    call16("APPENDMENU", Args().w(m.back()).w(0).w(77).p(text));
    const auto t0 = std::chrono::steady_clock::now();
    EQ(call16("GETMENUSTATE", Args().w(m[0]).w(4711).w(MF_BYCOMMAND)), 0xFFFF);
    EQ(call16("GETMENUSTATE", Args().w(m[0]).w(77).w(MF_BYCOMMAND)), 0);
    const bool quick = std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500);
    CHECK(quick);
    if (quick) CHECK(modelItems(user::menuModel(m[0], 0).get()) < 50000);
    call16("APPENDMENU", Args().w(m.back()).w(MF_POPUP).w(m[0]).p(text));
    EQ(user::menuAccelLookup(m[0], VK_F4, false, false, false).value_or(0), 0);
    call16("DESTROYMENU", Args().w(m[0]));
    CHECK(!call16("ISMENU", Args().w(m.back())));
}

static void testMessages(HWND16 h) {
    printf("messages\n");
    g_seen.clear();
    EQ(call16("POSTMESSAGE", Args().w(h).w(WM_USER + 1).w(7).d(0x12345678)), 1);
    EQ(call16("POSTMESSAGE", Args().w(0x7770).w(WM_USER + 1).w(7).d(0)), 0);
    api::Scratch m(18);
    EQ(call16("PEEKMESSAGE", Args().p(m).w(h).w(WM_USER + 2).w(WM_USER + 9).w(1)), 0);
    EQ(call16("PEEKMESSAGE", Args().p(m).w(h).w(0).w(0).w(0)), 1);
    EQ(call16("GETMESSAGE", Args().p(m).w(0).w(WM_USER).w(WM_USER + 5)), 1);
    EQ(mem::rd16(m), h);
    EQ(mem::rd16(m.ptr(2)), WM_USER + 1);
    EQ(mem::rd16(m.ptr(4)), 7);
    EQ(mem::rd32(m.ptr(6)), 0x12345678);
    g_hook = [](const Seen& s) -> std::optional<u32> { if (s.msg == WM_USER + 1) return s.lp + s.wp; return {}; };
    EQ(call("DISPATCHMESSAGE", Args().p(m)), 0x1234567F);
    EQ(call("SENDMESSAGE", Args().w(h).w(WM_USER + 1).w(1).d(5)), 6);
    g_hook = nullptr;
    // timers
    CHECK(call16("SETTIMER", Args().w(h).w(9).w(20).d(0)) != 0);
    g_seen.clear();
    drain(150);
    CHECK(count(WM_TIMER) >= 1 && last(WM_TIMER) && last(WM_TIMER)->wp == 9);
    EQ(call16("KILLTIMER", Args().w(h).w(9)), 1);
    EQ(call16("KILLTIMER", Args().w(h).w(9)), 0);
    g_seen.clear();
    drain(80);
    EQ(count(WM_TIMER), 0);
    // They run on the tick of the PC, 18.2 times a second, however short the interval is
    for (u16 ms : {1, 10, 30}) {
        const auto from = sched::Clock::now();
        call16("SETTIMER", Args().w(h).w(9).w(ms).d(0));
        g_seen.clear();
        drain(440);
        const double ticks = std::chrono::duration<double, std::milli>(sched::Clock::now() - from).count() / 54.9;
        CHECK(count(WM_TIMER) >= 1 && count(WM_TIMER) <= ticks + 1);
        call16("KILLTIMER", Args().w(h).w(9));
    }
    api::Scratch n1{std::string_view("MyMessage")}, n2{std::string_view("MYMESSAGE")};
    u16 r = call16("REGISTERWINDOWMESSAGE", Args().p(n1));
    CHECK(r >= 0xC000 && r == call16("REGISTERWINDOWMESSAGE", Args().p(n2)));
    // quit comes after everything that was posted
    call("POSTQUITMESSAGE", Args().w(33));
    call16("POSTMESSAGE", Args().w(h).w(WM_USER + 3).w(0).d(0));
    EQ(call16("GETMESSAGE", Args().p(m).w(0).w(0).w(0)), 1);
    EQ(mem::rd16(m.ptr(2)), WM_USER + 3);
    EQ(call16("GETMESSAGE", Args().p(m).w(0).w(0).w(0)), 0);
    EQ(mem::rd16(m.ptr(4)), 33);
}

static void testInput(HWND16 h) {
    printf("input\n");
    HWND16 child = makeWindow("", WS_CHILD | WS_VISIBLE, h, {10, 20, 110, 120}, 5);
    user::Wnd* w = user::wnd(h);
    Point at{w->client.left + 15, w->client.top + 28};
    drain();
    g_seen.clear();
    mouse(InputEvent::MouseMove, h, at);
    mouse(InputEvent::MouseDown, h, at);
    mouse(InputEvent::MouseUp, h, at);
    drain();
    const Seen* d = last(WM_LBUTTONDOWN);
    CHECK(d && d->h == child && d->lp == make32(5, 8) && d->wp == MK_LBUTTON);
    CHECK(last(WM_MOUSEMOVE) && last(WM_SETCURSOR));
    CHECK(last(WM_LBUTTONUP) && last(WM_LBUTTONUP)->wp == 0);
    CHECK(count(WM_PARENTNOTIFY) == 1 && last(WM_PARENTNOTIFY)->h == h && last(WM_PARENTNOTIFY)->wp == WM_LBUTTONDOWN);
    CHECK(last(WM_MOUSEACTIVATE));
    // capture sends everything to one window, in its coordinates
    EQ(call16("SETCAPTURE", Args().w(child)), 0);
    g_seen.clear();
    mouse(InputEvent::MouseMove, h, {at.x - 100, at.y + 200});
    drain();
    CHECK(last(WM_MOUSEMOVE) && last(WM_MOUSEMOVE)->h == child && last(WM_MOUSEMOVE)->lp == make32(u16(-95), 208));
    call("RELEASECAPTURE");
    EQ(call16("GETCAPTURE"), 0);
    // keyboard goes to the focus window
    call16("SETFOCUS", Args().w(child));
    EQ(call16("GETFOCUS"), child);
    g_seen.clear();
    key(h, 'A', "a");
    drain();
    CHECK(last(WM_KEYDOWN) && last(WM_KEYDOWN)->h == child && last(WM_KEYDOWN)->wp == 'A' && lo16(last(WM_KEYDOWN)->lp) == 1);
    CHECK(last(WM_CHAR) && last(WM_CHAR)->wp == 'a');
    CHECK(last(WM_KEYUP) && (last(WM_KEYUP)->lp >> 30) == 3);
    g_seen.clear();
    key(h, 'X', "", false, true);
    drain();
    CHECK(last(WM_SYSKEYDOWN) && (last(WM_SYSKEYDOWN)->lp & 0x20000000));
    // accelerators
    const u8 table[] = {0x01 | 0x08, 'O', 0, 0x65, 0, 0x80, 'z', 0, 0x66, 0};   // Ctrl+O = 101, the character z = 102
    u16 acc = user::newBlock(table, sizeof table);
    api::Scratch m(18);
    g_seen.clear();
    key(h, VK_CONTROL, "", true);
    key(h, 'O', "\x0F", true);
    key(h, 'Z', "z");
    for (int i = 0, idle = 0; idle < 5 && i < 100; i++) {
        if (!call16("PEEKMESSAGE", Args().p(m).w(0).w(0).w(0).w(PM_REMOVE))) { idle++; sched::wait(sched::Clock::now() + std::chrono::milliseconds(3)); continue; }
        if (call16("TRANSLATEACCELERATOR", Args().w(h).w(acc).p(m))) continue;
        call("TRANSLATEMESSAGE", Args().p(m));
        call("DISPATCHMESSAGE", Args().p(m));
    }
    EQ(count(WM_COMMAND), 2);
    CHECK(last(WM_COMMAND) && last(WM_COMMAND)->wp == 102 && last(WM_COMMAND)->lp == 0x10000);
    // disabled windows get no mouse input
    call16("ENABLEWINDOW", Args().w(child).w(0));
    g_seen.clear();
    mouse(InputEvent::MouseDown, h, at);
    mouse(InputEvent::MouseUp, h, at);
    drain();
    CHECK(last(WM_LBUTTONDOWN) && last(WM_LBUTTONDOWN)->h == h);
    // activation
    HWND16 other = makeWindow("Other", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, {600, 100, 900, 300});
    drain();
    EQ(call16("GETACTIVEWINDOW"), other);
    g_seen.clear();
    call16("SETACTIVEWINDOW", Args().w(h));
    EQ(call16("GETACTIVEWINDOW"), h);
    bool off = false, on = false;
    for (const Seen& s : g_seen) if (s.msg == WM_ACTIVATE) { if (s.h == other && !s.wp) off = true; if (s.h == h && s.wp == WA_ACTIVE) on = off; }
    CHECK(off && on);
    call16("DESTROYWINDOW", Args().w(other));
    call16("DESTROYWINDOW", Args().w(child));
    drain();
    EQ(call16("ISWINDOW", Args().w(child)), 0);
    // closing with the red button
    g_seen.clear();
    g_hook = [](const Seen& s) -> std::optional<u32> { if (s.msg == WM_CLOSE) return 0; return {}; };
    hostevents::post(event(InputEvent::WindowClose, h));
    drain();
    CHECK(last(WM_SYSCOMMAND) && (last(WM_SYSCOMMAND)->wp & 0xFFF0) == SC_CLOSE && count(WM_CLOSE) == 1);
    // Cmd+Q: the program refuses, everything goes on; asking again asks the program again
    for (int i = 0; i < 2; i++) {
        g_seen.clear();
        InputEvent q{};
        q.type = InputEvent::QuitRequest;
        hostevents::post(q);
        drain(60);
        CHECK(count(WM_CLOSE) == 1);
        CHECK(user::wnd(h) != nullptr);
    }
    g_hook = nullptr;
}

// ---- callbacks in the program --------------------------------------------------------------------
// Exported by a module of the test, so they have 16-bit addresses.
static struct { int key = 0, get = 0, call = 0, mouse = 0, timer = 0; u16 lastKey = 0, lastSent = 0, timerId = 0; bool swallow = false; u32 next = 0; } g_cb;
static u32 cbKeyboard(s16 code, u16 wp, u32 lp) {
    if (code < 0) return call("CALLNEXTHOOKEX", Args().d(g_cb.next).w(u16(code)).w(wp).d(lp));
    if (!(lp >> 31)) { g_cb.key++; g_cb.lastKey = wp; }
    return g_cb.swallow;
}
static u32 cbGetMessage(s16 code, u16 wp, u32 lp) {
    FarPtr m(lp);
    if (code >= 0 && mem::rd16(m + 2) == WM_USER + 7) { g_cb.get++; mem::wr16(m + 4, 99); }
    return call("CALLNEXTHOOKEX", Args().d(g_cb.next).w(u16(code)).w(wp).d(lp));
}
static u32 cbCallWnd(s16 code, u16 wp, u32 lp) {
    if (code >= 0 && mem::rd16(FarPtr(lp) + 6) == WM_USER + 8) { g_cb.call++; g_cb.lastSent = mem::rd16(FarPtr(lp) + 8); }
    return 0;
}
static u32 cbMouse(s16 code, u16 wp, u32 lp) {
    if (code >= 0 && wp == WM_LBUTTONDOWN) { g_cb.mouse++; return 1; }
    return 0;
}
static u32 cbTimer(u16 h, u16 msg, u16 id, u32 time) { g_cb.timer++; g_cb.timerId = msg == WM_TIMER ? id : 0; return 0; }
static void registerCallbacks() {
    api::ModuleDef& m = api::module("CBTEST");
    m.fn(1, "KEYBOARD", &cbKeyboard);
    m.fn(2, "GETMSG", &cbGetMessage);
    m.fn(3, "CALLWND", &cbCallWnd);
    m.fn(4, "MOUSE", &cbMouse);
    m.fn(5, "TIMER", &cbTimer);
}
static void testCallbacks(HWND16 h) {
    printf("hooks, timer procedures, double clicks\n");
    g_cb.next = call("SETWINDOWSHOOKEX", Args().w(WH_KEYBOARD).p(api::lookup("CBTEST", 1)).w(0).w(0));
    CHECK(g_cb.next != 0);
    call16("SETFOCUS", Args().w(h));
    g_seen.clear();
    key(h, 'B', "b");
    drain();
    CHECK(g_cb.key == 1 && g_cb.lastKey == 'B' && count(WM_CHAR) == 1);
    g_cb.swallow = true;
    g_seen.clear();
    key(h, 'C', "c");
    drain();
    CHECK(g_cb.key == 2 && count(WM_KEYDOWN) == 0 && count(WM_CHAR) == 0);
    EQ(call16("UNHOOKWINDOWSHOOKEX", Args().d(g_cb.next)), 1);
    EQ(call16("UNHOOKWINDOWSHOOKEX", Args().d(g_cb.next)), 0);
    key(h, 'D', "d");
    drain();
    CHECK(g_cb.key == 2 && count(WM_CHAR) == 1);

    g_cb.next = call("SETWINDOWSHOOKEX", Args().w(WH_GETMESSAGE).p(api::lookup("CBTEST", 2)).w(0).w(sched::cur()->h));
    g_seen.clear();
    user::postMsg(h, WM_USER + 7, 1, 0);
    drain();
    CHECK(g_cb.get == 1 && last(WM_USER + 7) && last(WM_USER + 7)->wp == 99);
    call("UNHOOKWINDOWSHOOKEX", Args().d(g_cb.next));

    FarPtr sent = api::lookup("CBTEST", 3);
    call("SETWINDOWSHOOK", Args().w(WH_CALLWNDPROC).p(sent));
    call("SENDMESSAGE", Args().w(h).w(WM_USER + 8).w(0).d(0));
    CHECK(g_cb.call == 1 && g_cb.lastSent == h);
    EQ(call16("UNHOOKWINDOWSHOOK", Args().w(WH_CALLWNDPROC).p(sent)), 1);
    call("SENDMESSAGE", Args().w(h).w(WM_USER + 8).w(0).d(0));
    EQ(g_cb.call, 1);

    user::Wnd* w = user::wnd(h);
    Point at{w->client.left + 40, w->client.top + 40};
    u32 mh = call("SETWINDOWSHOOKEX", Args().w(WH_MOUSE).p(api::lookup("CBTEST", 4)).w(0).w(0));
    g_seen.clear();
    mouse(InputEvent::MouseDown, h, at);
    mouse(InputEvent::MouseUp, h, at);
    drain();
    CHECK(g_cb.mouse == 1 && count(WM_LBUTTONDOWN) == 0);
    call("UNHOOKWINDOWSHOOKEX", Args().d(mh));

    u16 id = call16("SETTIMER", Args().w(0).w(0).w(15).p(api::lookup("CBTEST", 5)));
    CHECK(id != 0);
    drain(80);
    CHECK(g_cb.timer >= 1 && g_cb.timerId == id);
    EQ(call16("KILLTIMER", Args().w(0).w(id)), 1);

    at.x += 60;
    g_seen.clear();
    for (int i = 1; i <= 2; i++) { mouse(InputEvent::MouseDown, h, at, i); mouse(InputEvent::MouseUp, h, at, i); }
    drain();
    CHECK(count(WM_LBUTTONDOWN) == 1 && count(WM_LBUTTONDBLCLK) == 1 && count(WM_LBUTTONUP) == 2);
}

// ---- menus ---------------------------------------------------------------------------------------
struct MenuBytes {
    std::vector<u8> b{0, 0, 0, 0};
    MenuBytes& w(int v) { b.push_back(u8(v)); b.push_back(u8(v >> 8)); return *this; }
    MenuBytes& s(const char* t) { b.insert(b.end(), t, t + strlen(t) + 1); return *this; }
};
static void testMenus(HWND16 h) {
    printf("menus\n");
    MenuBytes t;
    t.w(MF_POPUP).s("&File").w(0).w(101).s("&Open...\tCtrl+O").w(MF_GRAYED).w(102).s("&Save\tF2").w(0).w(0).s("").w(MF_END).w(103).s("E&xit\tAlt+F4");
    t.w(MF_POPUP | MF_END).s("&Edit && more").w(MF_CHECKED).w(201).s("&Undo").w(MF_POPUP | MF_END).s("&Sub").w(MF_END).w(301).s("Deep\tShift+Ins");
    api::Scratch g(u32(t.b.size()));
    std::memcpy(mem::ptr(g, u32(t.b.size())), t.b.data(), t.b.size());
    u16 bar = call16("LOADMENUINDIRECT", Args().p(g));
    CHECK(bar != 0);
    EQ(call16("GETMENUITEMCOUNT", Args().w(bar)), 2);
    u16 file = call16("GETSUBMENU", Args().w(bar).w(0)), edit = call16("GETSUBMENU", Args().w(bar).w(1));
    EQ(call16("GETMENUITEMCOUNT", Args().w(file)), 4);
    EQ(call16("GETMENUITEMID", Args().w(file).w(3)), 103);
    EQ(call16("GETMENUITEMID", Args().w(bar).w(0)), 0xFFFF);
    EQ(call16("GETMENUSTATE", Args().w(bar).w(102).w(MF_BYCOMMAND)), MF_GRAYED);
    EQ(call16("GETMENUSTATE", Args().w(file).w(2).w(MF_BYPOSITION)) & MF_SEPARATOR, MF_SEPARATOR);
    EQ(call16("GETMENUSTATE", Args().w(bar).w(0).w(MF_BYPOSITION)), 0x0400 | MF_POPUP);
    EQ(call16("GETMENUSTATE", Args().w(bar).w(999).w(0)), 0xFFFF);
    EQ(call16("CHECKMENUITEM", Args().w(bar).w(201).w(MF_UNCHECKED)), MF_CHECKED);
    EQ(call16("ENABLEMENUITEM", Args().w(bar).w(102).w(MF_ENABLED)), MF_GRAYED);
    api::Scratch buf(64);
    EQ(call16("GETMENUSTRING", Args().w(bar).w(101).p(buf).w(64).w(0)), 15);
    EQS(mem::str(buf), "&Open...\tCtrl+O");
    api::Scratch s1{std::string_view("&New")}, s2{std::string_view("Last")}, s3{std::string_view("Changed")};
    EQ(call16("INSERTMENU", Args().w(bar).w(101).w(0).w(100).p(s1)), 1);
    EQ(call16("GETMENUITEMID", Args().w(file).w(0)), 100);
    EQ(call16("APPENDMENU", Args().w(edit).w(0).w(299).p(s2)), 1);
    EQ(call16("MODIFYMENU", Args().w(bar).w(299).w(0).w(298).p(s3)), 1);
    EQ(call16("GETMENUITEMID", Args().w(edit).w(2)), 298);
    EQ(call16("DELETEMENU", Args().w(edit).w(2).w(MF_BYPOSITION)), 1);
    EQ(call16("CHANGEMENU", Args().w(file).w(0).p(s3).w(77).w(MF_APPEND)), 1);
    EQ(call16("CHANGEMENU", Args().w(file).w(77).p({}).w(77).w(MF_DELETE)), 1);
    EQ(call16("GETMENUITEMCOUNT", Args().w(file)), 5);
    EQ(user::menuAccelLookup(bar, VK_INSERT, false, true, false).value_or(0), 301);
    EQ(user::menuAccelLookup(bar, 'O', true, false, false).value_or(0), 101);
    EQ(user::menuAccelLookup(bar, VK_F1 + 1, false, false, false).value_or(0), 102);
    CHECK(!user::menuAccelLookup(bar, 'O', true, true, false));
    EQ(user::menuMnemonicBar(bar, 'E'), 1);
    EQ(user::menuMnemonicBar(bar, 'z'), 0xFFFF);
    auto model = user::menuModel(bar, h);
    CHECK(model && model->items.size() == 2 && model->items[1].text == "Edit & more");
    CHECK(model && model->items[0].sub && model->items[0].sub->items[1].text == "Open..." && model->items[0].sub->items[1].accel == "Ctrl+O");

    EQ(call16("SETMENU", Args().w(h).w(bar)), 1);
    EQ(call16("GETMENU", Args().w(h)), bar);
    // the user picks File > Open: INITMENU, INITMENUPOPUP, MENUSELECT, then the command
    g_seen.clear();
    HostWin hw = user::wnd(h)->host;
    std::atomic<bool> done{false};
    std::shared_ptr<MenuModel> fresh;
    g_hook = [&](const Seen& s) -> std::optional<u32> {
        if (s.msg == WM_INITMENUPOPUP && s.wp == file) call16("ENABLEMENUITEM", Args().w(file).w(102).w(MF_GRAYED));
        return {};
    };
    mainexec::post([&] {
        fresh = hostevents::menuWillOpen(hw, file, 0, true);
        hostevents::menuHighlight(hw, file, 101, 0x8080);
        hostevents::menuClosed(hw);
        InputEvent e{};
        e.type = InputEvent::MenuCommand;
        e.win = hw; e.id = 101; e.hmenu = file;
        hostevents::post(e);
        done = true;
    });
    for (int i = 0; i < 100 && !done; i++) drain(10);
    drain();
    CHECK(fresh && fresh->hmenu == bar && !fresh->items[0].sub->items[2].enabled);
    CHECK(count(WM_INITMENU) >= 1 && last(WM_INITMENU)->wp == bar);
    CHECK(last(WM_INITMENUPOPUP) && last(WM_INITMENUPOPUP)->wp == file && last(WM_INITMENUPOPUP)->lp == 0);
    bool sel = false;
    for (const Seen& s : g_seen) if (s.msg == WM_MENUSELECT && s.wp == 101 && hi16(s.lp) == file) sel = true;
    CHECK(sel && last(WM_MENUSELECT)->lp == 0xFFFF);
    CHECK(count(WM_COMMAND) == 1 && last(WM_COMMAND)->wp == 101 && last(WM_COMMAND)->lp == 0);
    // a disabled item does nothing
    g_seen.clear();
    InputEvent e = event(InputEvent::MenuCommand, h);
    e.id = 102; e.hmenu = file;
    hostevents::post(e);
    drain();
    EQ(count(WM_COMMAND), 0);
    g_hook = nullptr;

    CHECK(user::menuCommandFromAccel(user::wnd(h), bar, 101, false));
    CHECK(last(WM_COMMAND) && last(WM_COMMAND)->lp == 0x10000);

    // system menu
    u16 sys = call16("GETSYSTEMMENU", Args().w(h).w(0));
    CHECK(sys && call16("GETMENUITEMCOUNT", Args().w(sys)) == 9);
    EQ(call16("GETMENUSTATE", Args().w(sys).w(SC_CLOSE).w(0)), 0);
    EQ(call16("APPENDMENU", Args().w(sys).w(0).w(0x10).p(s2)), 1);
    g_seen.clear();
    e = event(InputEvent::MenuCommand, h);
    e.id = 0x10; e.hmenu = sys;
    hostevents::post(e);
    drain();
    CHECK(last(WM_SYSCOMMAND) && last(WM_SYSCOMMAND)->wp == 0x10);
    call16("GETSYSTEMMENU", Args().w(h).w(1));
    EQ(call16("GETMENUITEMCOUNT", Args().w(sys)), 9);

    // owner-draw items are asked for size and picture
    u16 od = call16("CREATEPOPUPMENU");
    EQ(call16("APPENDMENU", Args().w(od).w(MF_OWNERDRAW).w(500).d(0xCAFE1234)), 1);
    bool dataOk = false;
    g_hook = [&](const Seen& s) -> std::optional<u32> {
        FarPtr p(s.lp);
        if (s.msg == WM_MEASUREITEM) {
            dataOk = mem::rd16(p) == ODT_MENU && mem::rd16(p + 4) == 500 && mem::rd32(p + 10) == 0xCAFE1234;
            mem::wr16(p + 6, 40); mem::wr16(p + 8, 18);
            return 1;
        }
        if (s.msg == WM_DRAWITEM) {
            dataOk = dataOk && mem::rd32(p + 22) == 0xCAFE1234 && mem::rd16(p + 10) == od;
            gdi::fillRectColor(mem::rd16(p + 12), {5, 5, 10, 10}, 0x0000FF);
            return 1;
        }
        return {};
    };
    auto om = user::menuModel(od, h);
    g_hook = nullptr;
    CHECK(dataOk && om && om->items.size() == 1 && om->items[0].image.w == 40 && om->items[0].image.h == 18);
    if (om && om->items[0].image) { EQ(om->items[0].image.px[7 * 40 + 7], 0xFFFF0000u); EQ(om->items[0].image.px[0], 0); }

    // TrackPopupMenu with a prepared choice
    auto pick = [](const char* a) {
        auto* p = static_cast<headless::HeadlessPlatform*>(&platform());
        std::lock_guard<std::mutex> lk(p->mu);
        p->answers.push_back(a);
    };
    pick("Deep");
    g_seen.clear();
    u16 sub = call16("GETSUBMENU", Args().w(edit).w(1));
    EQ(call16("TRACKPOPUPMENU", Args().w(sub).w(0).w(200).w(200).w(0).w(h).p({})), 1);
    drain();
    CHECK(count(WM_INITMENUPOPUP) == 1 && count(WM_COMMAND) == 1 && last(WM_COMMAND)->wp == 301);
    pick("0");
    g_seen.clear();
    EQ(call16("TRACKPOPUPMENU", Args().w(sub).w(0).w(200).w(200).w(0).w(h).p({})), 1);
    drain();
    EQ(count(WM_COMMAND), 0);
    EQ(call16("TRACKPOPUPMENU", Args().w(0x1234).w(0).w(200).w(200).w(0).w(h).p({})), 0);

    EQ(call16("DESTROYMENU", Args().w(od)), 1);
    EQ(call16("ISMENU", Args().w(od)), 0);
    call16("SETMENU", Args().w(h).w(0));
    EQ(call16("DESTROYMENU", Args().w(bar)), 1);
    EQ(call16("ISMENU", Args().w(file)), 0);
}

// ---- clipboard -----------------------------------------------------------------------------------
static u16 textHandle(const char* s) {
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, u32(strlen(s) + 1));
    mem::putStr(kernel::globalLock(h), s, strlen(s) + 1);
    kernel::globalUnlock(h);
    return h;
}
static std::string handleText(u16 h) {
    if (!h) return "(none)";
    std::string s = mem::str(kernel::globalLock(h));
    kernel::globalUnlock(h);
    return s;
}
static void testClipboard(HWND16 h) {
    printf("clipboard\n");
    EQ(call16("OPENCLIPBOARD", Args().w(h)), 1);
    EQ(call16("OPENCLIPBOARD", Args().w(h)), 0);
    EQ(call16("EMPTYCLIPBOARD"), 1);
    EQ(call16("GETCLIPBOARDOWNER"), h);
    u16 th = textHandle("Gr\xFC\xDF" "e\r\nZwei");
    EQ(call16("SETCLIPBOARDDATA", Args().w(CF_TEXT).w(th)), th);
    api::Scratch n{std::string_view("Rich Text Format")}, name(32);
    u16 rtf = call16("REGISTERCLIPBOARDFORMAT", Args().p(n));
    CHECK(rtf >= 0xC000);
    EQ(call16("GETCLIPBOARDFORMATNAME", Args().w(rtf).p(name).w(32)), 16);
    EQ(call16("CLOSECLIPBOARD"), 1);
    drain();
    EQS(platform().getClipboard().textUtf8.value_or(""), "Gr\xC3\xBC\xC3\x9F" "e\nZwei");
    EQ(call16("ISCLIPBOARDFORMATAVAILABLE", Args().w(CF_OEMTEXT)), 1);
    EQ(call16("ISCLIPBOARDFORMATAVAILABLE", Args().w(CF_BITMAP)), 0);
    call16("OPENCLIPBOARD", Args().w(h));
    EQS(handleText(call16("GETCLIPBOARDDATA", Args().w(CF_TEXT))), "Gr\xFC\xDF" "e\r\nZwei");
    EQS(handleText(call16("GETCLIPBOARDDATA", Args().w(CF_OEMTEXT))), "Gr\x81\xE1" "e\r\nZwei");
    u16 f = 0;
    std::vector<u16> all;
    while ((f = call16("ENUMCLIPBOARDFORMATS", Args().w(f)))) all.push_back(f);
    EQ(all.size(), 2);
    call16("CLOSECLIPBOARD");

    // delayed rendering
    g_hook = [&](const Seen& s) -> std::optional<u32> {
        if (s.msg == WM_RENDERFORMAT && s.wp == CF_TEXT) { call16("SETCLIPBOARDDATA", Args().w(CF_TEXT).w(textHandle("late"))); return 0; }
        return {};
    };
    g_seen.clear();
    call16("OPENCLIPBOARD", Args().w(h));
    call16("EMPTYCLIPBOARD");
    EQ(count(WM_DESTROYCLIPBOARD), 1);
    call16("SETCLIPBOARDDATA", Args().w(CF_TEXT).w(0));
    EQ(count(WM_RENDERFORMAT), 0);
    EQS(handleText(call16("GETCLIPBOARDDATA", Args().w(CF_TEXT))), "late");
    EQ(count(WM_RENDERFORMAT), 1);
    call16("CLOSECLIPBOARD");
    drain();
    EQS(platform().getClipboard().textUtf8.value_or(""), "late");
    g_hook = nullptr;

    // viewer, and something copied by another Mac program
    g_seen.clear();
    EQ(call16("SETCLIPBOARDVIEWER", Args().w(h)), 0);
    EQ(count(WM_DRAWCLIPBOARD), 1);
    ClipboardData d;
    d.textUtf8 = "von\naussen \xE2\x82\xAC";
    d.image.w = 3; d.image.h = 2;
    d.image.px = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF, 0xFF000000, 0};
    platform().setClipboard(d);
    EQ(call16("ISCLIPBOARDFORMATAVAILABLE", Args().w(CF_DIB)), 1);
    EQ(count(WM_DRAWCLIPBOARD), 2);
    EQ(call16("GETCLIPBOARDOWNER"), 0);
    call16("OPENCLIPBOARD", Args().w(h));
    EQS(handleText(call16("GETCLIPBOARDDATA", Args().w(CF_TEXT))), "von\r\naussen \x80");
    u16 dib = call16("GETCLIPBOARDDATA", Args().w(CF_DIB)), bmp = call16("GETCLIPBOARDDATA", Args().w(CF_BITMAP));
    std::vector<u8> bytes = user::blockBytes(dib);
    CHECK(bytes.size() >= 64 && bytes[4] == 3 && bytes[8] == 2 && bytes[14] == 24);
    HostImage img = gdi::bitmapToImage(bmp);
    CHECK(img.w == 3 && img.h == 2 && (img.px[0] & 0xFFFFFF) == 0xFF0000 && (img.px[2] & 0xFFFFFF) == 0x0000FF && (img.px[5] & 0xFFFFFF) == 0xFFFFFF);
    call16("CLOSECLIPBOARD");
    // the viewer also hears about it while it waits
    g_seen.clear();
    d.image = {};
    d.textUtf8 = "neu";
    platform().setClipboard(d);
    drain();
    EQ(count(WM_DRAWCLIPBOARD), 1);
    // The other program empties the clipboard, and we look before it has filled it. Its serial number stays the same.
    for (bool viewer : {true, false}) {
        if (!viewer) call16("CHANGECLIPBOARDCHAIN", Args().w(h).w(0));
        platform().setClipboard({});
        EQ(call16("ISCLIPBOARDFORMATAVAILABLE", Args().w(CF_TEXT)), 0);
        g_seen.clear();
        drain();
        EQ(count(WM_DRAWCLIPBOARD), 0);
        {
            auto& p = static_cast<headless::HeadlessPlatform&>(platform());
            std::lock_guard<std::mutex> lk(p.mu);
            p.clip = d;
        }
        usleep(60000);
        EQ(call16("ISCLIPBOARDFORMATAVAILABLE", Args().w(CF_TEXT)), 1);
        EQ(count(WM_DRAWCLIPBOARD), viewer);
    }
    call16("SETCLIPBOARDVIEWER", Args().w(h));
    // a picture going the other way
    call16("OPENCLIPBOARD", Args().w(h));
    call16("EMPTYCLIPBOARD");
    std::vector<u8> pic = user::imageToDib(img);
    call16("SETCLIPBOARDDATA", Args().w(CF_BITMAP).w(gdi::dibToBitmap(pic.data(), u32(pic.size()))));
    call16("CLOSECLIPBOARD");
    drain();
    HostImage out = platform().getClipboard().image;
    CHECK(out.w == 3 && out.h == 2 && out.px[1] == 0xFF00FF00);
    call16("CHANGECLIPBOARDCHAIN", Args().w(h).w(0));
    EQ(call16("GETCLIPBOARDVIEWER"), 0);
}

// ---- numbers in dialogs --------------------------------------------------------------------------
static void testDialogNumbers(HWND16 h) {
    printf("numbers in dialogs\n");
    user::CreateParams p;
    p.className = "STATIC"; p.style = WS_CHILD; p.w = 50; p.h = 20; p.parent = h; p.idOrMenu = 77; p.hInst = sched::cur()->hInst;
    const HWND16 c = user::createWindow(p);
    api::Scratch ok(2);
    // Blanks before the number are skipped and the translation stops at the first character that is no digit. What
    // follows makes the flag FALSE, but the number up to there is returned.
    struct { const char* text; int isSigned; u16 value; bool translated; } cases[] = {
        {"42", 0, 42, true}, {"  42", 0, 42, true}, {"-7", 1, u16(-7), true}, {"-7", 0, 0, false}, {"65535", 0, 65535, true},
        {"32767", 1, 32767, true}, {"-32768", 1, 0x8000, true}, {"12 pt", 0, 12, false}, {"100%", 1, 100, false}, {"-3 cm", 1, u16(-3), false},
        {"abc", 0, 0, false}, {"-", 1, 0, false}, {"", 0, 0, false}, {"  ", 0, 0, false}, {"70000", 0, 0, false}, {"32768", 1, 0, false}, {"-32769", 1, 0, false}};
    for (auto& t : cases) {
        user::setWindowText(c, t.text);
        mem::wr16(ok, 0x5555);
        EQ(call16("GETDLGITEMINT", Args().w(h).w(77).p(ok).w(u16(t.isSigned))), t.value);
        EQ(mem::rd16(ok), t.translated);
        EQ(call16("GETDLGITEMINT", Args().w(h).w(77).p({}).w(u16(t.isSigned))), t.value);
    }
    user::destroyWindow(c);
}

// ---- misc ----------------------------------------------------------------------------------------
static void testMisc() {
    printf("miscellaneous\n");
    api::Scratch a{std::string_view("SomeAtom")}, b(32);
    u16 at = call16("GLOBALADDATOM", Args().p(a));
    CHECK(at >= 0xC000);
    EQ(call16("GLOBALFINDATOM", Args().p(a)), at);
    EQ(call16("GLOBALGETATOMNAME", Args().w(at).p(b).w(32)), 8);
    EQS(mem::str(b), "SomeAtom");
    EQ(call16("GLOBALDELETEATOM", Args().w(at)), 0);
    EQ(call16("GLOBALFINDATOM", Args().p(a)), 0);
    EQ(call16("GLOBALADDATOM", Args().d(123)), 123);
    EQ(call16("WNETGETCAPS", Args().w(1)), 0);
    EQ(call16("WNETGETCONNECTION", Args().p(a).p(b).p(b)), WN_NOT_CONNECTED);
    EQ(call16("OPENDRIVER", Args().p(a).d(0).d(0)), 0);
    EQ(call16("GETNEXTDRIVER", Args().w(0).d(0)), 0);
    EQ(call16("GETFREESYSTEMRESOURCES", Args().w(0)), 80);
    EQ(call16("WINHELP", Args().w(0).p(a).w(HELP_QUIT).d(0)), 1);
    EQ(call16("WINHELP", Args().w(0).p(a).w(HELP_INDEX).d(0)), 1);   // no WINHELP.EXE in this container: a message says so
}

// Two tasks: SendMessage crosses over, the partner runs its own loop.
static HWND16 g_partner = 0;
static HTASK16 g_partnerTask = 0, g_ranIn = 0;
static u32 partnerProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (msg == WM_USER + 50) {
        g_ranIn = sched::cur()->h;
        if (wp) return user::sendMsg(HWND16(lo16(lp)), WM_USER + 51, wp, 0) + 1;   // calls back into the waiting sender
        return 1;
    }
    if (msg == WM_DESTROY) call("POSTQUITMESSAGE", Args().w(0));
    return user::defWindowProc(h, msg, wp, lp);
}

static void setup(Task& t) {
    u16 h = kernel::globalAlloc(GMEM_ZEROINIT, 0x8000, 1);
    u16 sel = kernel::globalLock(h).sel();
    t.cpu.loadSeg(S_SS, sel);
    t.cpu.loadSeg(S_DS, sel);
    t.cpu.sp(0x7000);
    t.hInst = sel;
    t.module = kernel::findModule("USER");
    t.h = sel;
}
static void testTasks(HWND16 h) {
    printf("two tasks\n");
    for (int i = 0; i < 200 && !g_partner; i++) sched::wait(sched::Clock::now() + std::chrono::milliseconds(5));
    CHECK(g_partner != 0);
    if (!g_partner) return;
    g_hook = [](const Seen& s) -> std::optional<u32> { if (s.msg == WM_USER + 51) return s.wp * 2; return {}; };
    EQ(user::sendMsg(g_partner, WM_USER + 50, 0, 0), 1);
    EQ(g_ranIn, g_partnerTask);
    EQ(user::sendMsg(g_partner, WM_USER + 50, 21, h), 43);
    g_hook = nullptr;
    EQ(user::sendMsg(0x7FF0, WM_USER, 0, 0), 0);
    user::postMsg(g_partner, WM_CLOSE, 0, 0);
    for (int i = 0; i < 200 && user::wnd(g_partner); i++) drain(5);
    CHECK(!user::wnd(g_partner));
}

int main(int argc, char** argv) {
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        std::string dir = (std::filesystem::temp_directory_path() / ("mw-user-test-" + std::to_string(getpid()))).string();
        mem::init();
        kernel::dosInit();
        vfs::init(dir);
        headless::Options o;
        o.scale = 1;
        o.verbose = argc > 1;
        setPlatform(headless::create(o));
        theme::prewarm(1);
        gdi::init();
        kernel::registerApi();
        gdi::registerApi();
        user::registerApi();
        ext::registerAll();
        registerCallbacks();
        api::finalize(false);

        static bool done = false;                          // an exception of the host ends the task, not the program
        sched::create([](Task& t) {
            setup(t);
            try {
                user::registerBuiltinClass("TestWnd", CS_DBLCLKS, testProc, 0, IDC_ARROW);
                testStrings();
                testRects();
                testIcons();
                testMisc();
                testHugeWindow();
                testCycles();
                HWND16 h = makeWindow("Test", WS_OVERLAPPEDWINDOW | WS_VISIBLE);
                CHECK(h != 0);
                drain();
                testMessages(h);
                testInput(h);
                testDialogNumbers(h);
                testCallbacks(h);
                testMenus(h);
                testClipboard(h);
                testTasks(h);
                call16("DESTROYWINDOW", Args().w(h));
            } catch (const GuestFault& f) {
                printf("  FAULT %04x:%04x %s\n", f.sel, f.off, f.what.c_str());
                g_failed++;
            }
            done = true;
        });
        sched::create([](Task& t) {
            setup(t);
            g_partnerTask = t.h;
            user::registerBuiltinClass("PartnerWnd", 0, partnerProc, 0, IDC_ARROW);
            user::CreateParams p;
            p.className = "PartnerWnd"; p.title = "Partner"; p.style = WS_OVERLAPPEDWINDOW; p.w = 100; p.h = 100; p.hInst = t.hInst;
            HWND16 h = user::createWindow(p);
            g_partner = h;
            user::Msg m;
            while (user::getMsg(m, 0, 0, 0)) user::dispatchMsg(m);
        });
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (sched::anyAlive() && std::chrono::steady_clock::now() < end)
            mainexecDrainUntil(std::chrono::steady_clock::now() + std::chrono::milliseconds(20), [] { return !sched::anyAlive(); });
        if (sched::anyAlive()) { printf("  FAILED: tasks still running\n"); g_failed++; }
        if (!done) { printf("  FAILED: the tests ended early\n"); g_failed++; }
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        printf("%d checks, %d failed\n", g_checks, g_failed);
        fflush(stdout);
        _exit(g_failed ? 1 : 0);
    }
}
