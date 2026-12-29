// Tests of the built-in controls and the dialog manager without any Windows program: a native task creates
// windows, sends messages like a program would and checks results and the order of notifications.
//   controls_test [--script FILE] [--shots DIR]     with a script the visual gallery stays open for it
#include <unistd.h>

#include <cstdio>
#include <filesystem>

#include "common/win16_consts.h"
#include "core/api.h"
#include "core/task.h"
#include "ext/ext.h"
#include "gdi/gdi.h"
#include "kernel/module.h"
#include "platform/headless/headless_internal.h"
#include "platform/mac/theme.h"
#include "user/dialog.h"
#include "user/edit_layout.h"
#include "user/listbox.h"

using namespace user;

static int g_checks = 0, g_fails = 0;
static void check(bool ok, const char* expr, int line, const std::string& detail = {}) {
    g_checks++;
    if (ok) return;
    g_fails++;
    printf("FAIL line %d: %s %s\n", line, expr, detail.c_str());
}
#define CHECK(x) check((x), #x, __LINE__)
#define EQ(a, b) do { auto va_ = (a); decltype(va_) vb_ = decltype(va_)(b); check(va_ == vb_, #a " == " #b, __LINE__, str_(va_) + " vs " + str_(vb_)); } while (0)
static std::string str_(const std::string& s) { return "\"" + s + "\""; }
template <class T> static std::string str_(T v) { return std::to_string(v); }

// Parent window that records what its controls tell it.
static std::string g_log;
static std::map<u16, std::string> g_names;
static bool g_record = true;
static HWND16 g_killOn = 0; static u16 g_killCode = 0;
static std::string g_drawn;             // "item:action:state" of every WM_DRAWITEM
static HGDIOBJ16 g_ctlBrush = 0;        // the answer to WM_CTLCOLOR; 0: the default one
static u32 parentProc(HWND16 h, u16 msg, u16 wp, u32 lp) {
    if (msg == WM_COMMAND && g_record) g_log += (g_log.empty() ? "" : " ") + std::to_string(wp) + ":" + std::to_string(s16(hi16(lp)));
    if (msg == WM_COMMAND && g_killOn && lo16(lp) == g_killOn && hi16(lp) == g_killCode) { HWND16 k = g_killOn; g_killOn = 0; destroyWindow(k); }
    if ((msg == WM_HSCROLL || msg == WM_VSCROLL) && g_record) g_log += (g_log.empty() ? "" : " ") + std::string("sb") + std::to_string(wp);
    if (msg == WM_CTLCOLOR && g_ctlBrush) return g_ctlBrush;
    if (msg == WM_MEASUREITEM) { FarPtr p(lp); mem::wr16(p + 8, 30); return 1; }
    if (msg == WM_DRAWITEM) {
        FarPtr p(lp);
        const Rect r = mem::rdRect(p + 14);
        const u16 state = mem::rd16(p + 8);
        g_drawn += (g_drawn.empty() ? "" : " ") + std::to_string(s16(mem::rd16(p + 4))) + ":" + std::to_string(mem::rd16(p + 6)) + ":" + std::to_string(state);
        gdi::fillRectColor(mem::rd16(p + 12), r, (state & ODS_SELECTED) ? 0x00A05000 : 0x00FFFFFF);
        gdi::setBkMode(mem::rd16(p + 12), 1);
        gdi::textOut(mem::rd16(p + 12), r.left + 6, r.top + 6, "item " + std::to_string(s16(mem::rd16(p + 4))));
        return 1;
    }
    return defWindowProc(h, msg, wp, lp);
}
static std::string takeLog() { std::string s; s.swap(g_log); return s; }
static HWND16 g_main;
static HWND16 make(const char* cls, const char* text, u32 style, int x, int y, int w, int h, u16 id) {
    CreateParams p;
    p.className = cls; p.title = text; p.style = style | WS_CHILD | WS_VISIBLE;
    p.x = x; p.y = y; p.w = w; p.h = h; p.parent = g_main; p.idOrMenu = id; p.hInst = sched::cur()->hInst;
    return createWindow(p);
}
static u32 key(HWND16 h, u16 vk) { u32 r = sendMsg(h, WM_KEYDOWN, vk, 1); sendMsg(h, WM_KEYUP, vk, 1); return r; }
static void type(HWND16 h, const char* s) { while (*s) sendMsg(h, WM_CHAR, u8(*s++), 1); }
static std::string sel(HWND16 e) { u32 v = sendMsg(e, EM_GETSEL, 0, 0); return std::to_string(lo16(v)) + "-" + std::to_string(hi16(v)); }

// The pixels of a control with its frame, as they are in the window.
struct Picture {
    int w = 0, h = 0, scale = 1;
    std::vector<u32> px;
    u32 at(int x, int y) const { return px[size_t(y) * size_t(w) + size_t(x)]; }
};
static Picture picture(HWND16 h) {
    updateWindow(h);
    Wnd *w = wnd(h), *top = topLevel(w);
    Picture p;
    std::lock_guard<std::mutex> lk(top->surface->mu);
    const Surface& s = *top->surface;
    const Rect r = w->window.offset(-top->surfaceRect.left, -top->surfaceRect.top);
    p.scale = s.scale; p.w = r.w() * s.scale; p.h = r.h() * s.scale;
    for (int y = 0; y < p.h; y++) for (int x = 0; x < p.w; x++) p.px.push_back(s.px[size_t(r.top * s.scale + y) * size_t(s.pw()) + size_t(r.left * s.scale + x)]);
    return p;
}
// How many pixels of the focus ring look different in `p`. The ring, in whatever accent colour the user has chosen, is
// what distinguishes a clean field with the focus from one without. The last faint shade of its smooth edge does not
// count: that is less than a quarter of the contrast in the middle of the left side. The limit follows the colour,
// because the same shade stands out more in blue than in red.
static int ringDamage(const Picture& focused, const Picture& plain, const Picture& p) {
    int bad = 0, contrast = 0;
    if (p.w != focused.w || p.h != focused.h || p.w != plain.w || p.h != plain.h) return -1;
    auto difference = [](u32 a, u32 b) {
        int d = 0;
        for (int s = 0; s < 24; s += 8) d = std::max(d, std::abs(int(a >> s & 0xFF) - int(b >> s & 0xFF)));
        return d;
    };
    for (int x = 0; x < 2 * p.scale; x++) contrast = std::max(contrast, difference(focused.at(x, p.h / 2), plain.at(x, p.h / 2)));
    auto differ = [&](u32 a, u32 b) { return difference(a, b) > contrast / 4; };
    for (size_t i = 0; i < p.px.size(); i++) bad += differ(focused.px[i], plain.px[i]) && differ(p.px[i], focused.px[i]);
    return bad;
}

static void testPure() {
    for (int v : {-7, 0, 1, 50, 187}) CHECK(dlgScale(v, 8, 4) == v * 2);
    EQ(dlgScale(5, 7, 4), 9); EQ(dlgScale(-5, 7, 4), -9); EQ(dlgScale(14, 13, 8), 23);
    DlgBuilder b("Title", 10, 20, 100, 80, WS_POPUP | WS_CAPTION);
    b.font(8, "Helv").item("button", "&OK", 1, 1, 2, 3, 4, BS_DEFPUSHBUTTON).item("MyClass", "x", 77, 5, 6, 7, 8, 0);
    std::vector<u8> t = b.build();
    DlgTemplate d;
    CHECK(parseDialogTemplate(t.data(), u32(t.size()), d));
    EQ(d.items.size(), 2); EQ(d.title.s, "Title"); EQ(d.face, "Helv"); EQ(d.pt, 8); EQ(d.cx, 100);
    if (d.items.size() == 2) { EQ(int(d.items[0].clsOrd), 0x80); EQ(d.items[1].cls, "MyClass"); EQ(d.items[1].id, 77); EQ(d.items[0].text.s, "&OK"); }
    for (size_t n = 0; n < t.size(); n++) CHECK(!parseDialogTemplate(t.data(), u32(n), d));     // truncated ones are refused
    CHECK(listCompare("apple", "Banana") < 0); CHECK(listCompare("Zed", "apple") > 0); EQ(listCompare("ABC", "abc"), 0);
}

static void testButton() {
    HWND16 b = make("BUTTON", "&Push", BS_PUSHBUTTON | WS_TABSTOP, 10, 10, 90, 28, 1);
    CHECK(b != 0); takeLog();
    sendMsg(b, WM_LBUTTONDOWN, MK_LBUTTON, make32(5, 5));
    EQ(sendMsg(b, BM_GETSTATE, 0, 0), 0x000C); // pressed and focused
    sendMsg(b, WM_MOUSEMOVE, MK_LBUTTON, make32(500, 5));
    EQ(sendMsg(b, BM_GETSTATE, 0, 0) & 4, 0u);
    sendMsg(b, WM_LBUTTONUP, 0, make32(500, 5));
    EQ(takeLog(), "");
    sendMsg(b, WM_LBUTTONDOWN, MK_LBUTTON, make32(5, 5)); sendMsg(b, WM_LBUTTONUP, 0, make32(5, 5));
    EQ(takeLog(), "1:0");
    key(b, VK_SPACE);
    EQ(takeLog(), "1:0");
    EQ(sendMsg(b, WM_GETDLGCODE, 0, 0), u32(DLGC_BUTTON | DLGC_UNDEFPUSHBUTTON));
    sendMsg(b, BM_SETSTYLE, BS_DEFPUSHBUTTON, 1);
    EQ(sendMsg(b, WM_GETDLGCODE, 0, 0), u32(DLGC_BUTTON | DLGC_DEFPUSHBUTTON));
    HWND16 c = make("BUTTON", "3", BS_AUTO3STATE, 10, 50, 90, 20, 2);
    for (u32 want : {1u, 2u, 0u}) { sendMsg(c, WM_LBUTTONDOWN, 1, make32(5, 5)); sendMsg(c, WM_LBUTTONUP, 0, make32(5, 5)); EQ(sendMsg(c, BM_GETCHECK, 0, 0), want); }
    HWND16 r[3];
    for (int i = 0; i < 3; i++) r[i] = make("BUTTON", "r", BS_AUTORADIOBUTTON | (i ? 0u : WS_GROUP), 10, 80 + 20 * i, 90, 20, u16(10 + i));
    HWND16 other = make("BUTTON", "r", BS_AUTORADIOBUTTON | WS_GROUP, 10, 150, 90, 20, 20);
    sendMsg(other, BM_SETCHECK, 1, 0);
    sendMsg(r[0], WM_LBUTTONDOWN, 1, make32(5, 5)); sendMsg(r[0], WM_LBUTTONUP, 0, make32(5, 5));
    sendMsg(r[2], WM_LBUTTONDOWN, 1, make32(5, 5)); sendMsg(r[2], WM_LBUTTONUP, 0, make32(5, 5));
    EQ(sendMsg(r[0], BM_GETCHECK, 0, 0), 0u); EQ(sendMsg(r[2], BM_GETCHECK, 0, 0), 1u); EQ(sendMsg(other, BM_GETCHECK, 0, 0), 1u);
    takeLog();
    // A double click on these types is reported when it happens and is no second press. For the others it is one.
    for (u32 type : {u32(BS_RADIOBUTTON), u32(BS_OWNERDRAW), u32(BS_USERBUTTON), u32(BS_PUSHBUTTON)}) {
        HWND16 d = make("BUTTON", "d", type, 10, 180, 90, 20, 21);
        setFocus(d);
        sendMsg(d, WM_LBUTTONDOWN, 1, make32(5, 5)); sendMsg(d, WM_LBUTTONUP, 0, make32(5, 5)); takeLog();
        sendMsg(d, WM_LBUTTONDBLCLK, 1, make32(5, 5));
        EQ(takeLog(), type == BS_PUSHBUTTON ? "" : "21:5");
        sendMsg(d, WM_LBUTTONUP, 0, make32(5, 5));
        EQ(takeLog(), type == BS_PUSHBUTTON ? "21:0" : "");
        CHECK(!capture());
        destroyWindow(d);
    }
    takeLog();
    // The parent destroys the button inside BN_CLICKED.
    g_killOn = b; g_killCode = BN_CLICKED;
    sendMsg(b, WM_LBUTTONDOWN, 1, make32(5, 5)); sendMsg(b, WM_LBUTTONUP, 0, make32(5, 5));
    CHECK(!wnd(b));
    for (HWND16 h : {c, r[0], r[1], r[2], other}) destroyWindow(h);
    takeLog();
}

static void testEdit() {
    HWND16 e = make("EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 10, 10, 160, 24, 5);
    takeLog();
    setFocus(e);
    EQ(takeLog(), "5:256");                                   // EN_SETFOCUS
    type(e, "Hello");
    EQ(takeLog(), "5:1024 5:768 5:1024 5:768 5:1024 5:768 5:1024 5:768 5:1024 5:768");  // EN_UPDATE EN_CHANGE
    EQ(windowText(e), "Hello"); EQ(sel(e), "5-5"); EQ(sendMsg(e, EM_GETMODIFY, 0, 0), 1u);
    EQ(sendMsg(e, EM_UNDO, 0, 0), 1u); EQ(windowText(e), ""); sendMsg(e, EM_UNDO, 0, 0); EQ(windowText(e), "Hello");
    sendMsg(e, EM_SETSEL, 0, make32(1, 3)); EQ(sel(e), "1-3");
    sendMsgStr(e, EM_REPLACESEL, 0, "XYZ"); EQ(windowText(e), "HXYZlo"); EQ(sel(e), "4-4");
    sendMsg(e, WM_CHAR, 8, 1); EQ(windowText(e), "HXYlo");
    sendMsg(e, EM_SETSEL, 0, make32(0, 0xFFFF)); EQ(sel(e), "0-5");
    key(e, VK_LEFT); EQ(sel(e), "0-0"); key(e, VK_END); EQ(sel(e), "5-5"); key(e, VK_HOME); key(e, VK_DELETE); EQ(windowText(e), "XYlo");
    takeLog(); setWindowText(e, "set"); EQ(takeLog(), "5:1024 5:768"); EQ(sendMsg(e, EM_GETMODIFY, 0, 0), 0u); EQ(sendMsg(e, EM_CANUNDO, 0, 0), 0u);
    sendMsg(e, EM_LIMITTEXT, 5, 0); sendMsg(e, EM_SETSEL, 0, make32(3, 3)); takeLog(); type(e, "abc");
    EQ(windowText(e), "setab"); EQ(takeLog(), "5:1024 5:768 5:1024 5:768 5:1281");
    setWindowText(e, "longer than the limit"); EQ(windowText(e), "longer than the limit");
    clipboardSetText(g_main, "one\r\ntwo"); sendMsg(e, EM_LIMITTEXT, 0, 0); sendMsg(e, EM_SETSEL, 0, make32(0, 0xFFFF)); sendMsg(e, WM_PASTE, 0, 0); EQ(windowText(e), "one");
    sendMsg(e, EM_SETSEL, 0, make32(0, 2)); sendMsg(e, WM_CUT, 0, 0); EQ(windowText(e), "e"); EQ(clipboardGetText().value_or("?"), "on");
    destroyWindow(e);
    HWND16 u = make("EDIT", "MiXed", WS_BORDER | ES_UPPERCASE, 10, 10, 160, 24, 5); EQ(windowText(u), "MIXED"); type(u, "a"); destroyWindow(u);
    HWND16 ro = make("EDIT", "fixed", WS_BORDER | ES_READONLY, 10, 10, 160, 24, 5); setFocus(ro); type(ro, "x"); key(ro, VK_DELETE); EQ(windowText(ro), "fixed"); destroyWindow(ro);
    HWND16 n = make("EDIT", "", WS_BORDER, 10, 10, 40, 24, 5); setFocus(n); type(n, "abcdefghijklmnopqrstuvwxyz"); CHECK(windowText(n).size() < 15 && windowText(n).size() > 3); destroyWindow(n);

    // Multi line
    HWND16 m = make("EDIT", "first\r\nsecond line\r\n\r\nlast", WS_BORDER | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL, 10, 10, 200, 80, 6);
    EQ(sendMsg(m, EM_GETLINECOUNT, 0, 0), 4u); EQ(sendMsg(m, EM_LINEINDEX, 1, 0), 7u); EQ(sendMsg(m, EM_LINEINDEX, 9, 0), 0xFFFFFFFFu);
    EQ(sendMsg(m, EM_LINELENGTH, 8, 0), 11u); EQ(sendMsg(m, EM_LINEFROMCHAR, 20, 0), 2u); EQ(sendMsg(m, EM_LINEFROMCHAR, 0xFFFF, 0), 0u);
    { api::Scratch s(40u); mem::wr16(s.ptr(0), 30); u32 k = sendMsg(m, EM_GETLINE, 1, s.ptr().v); EQ(k, 11u); EQ(std::string((char*)mem::ptr(s.ptr(0), 11), 11), "second line"); }
    setFocus(m); sendMsg(m, EM_SETSEL, 0, make32(7, 7)); key(m, VK_DOWN); EQ(sel(m), "20-20"); key(m, VK_DOWN); EQ(sel(m), "22-22"); key(m, VK_UP); key(m, VK_UP); EQ(sel(m), "7-7");
    sendMsg(m, WM_CHAR, 13, 1); EQ(sendMsg(m, EM_GETLINECOUNT, 0, 0), 5u); sendMsg(m, WM_CHAR, 8, 1); EQ(sendMsg(m, EM_GETLINECOUNT, 0, 0), 4u);
    // The text block in the program's local heap, as Notepad uses it.
    const u16 ds = wnd(m)->hInst, ht = u16(sendMsg(m, EM_GETHANDLE, 0, 0));
    CHECK(ht != 0);
    u16 near = kernel::localLock(ds, ht); EQ(mem::str(FarPtr(ds, near)), windowText(m)); kernel::localUnlock(ds, ht);
    u16 nh = kernel::localAlloc(ds, LMEM_MOVEABLE | LMEM_ZEROINIT, 100); near = kernel::localLock(ds, nh); mem::putStr(FarPtr(ds, near), "from\r\nhandle", 100); kernel::localUnlock(ds, nh);
    sendMsg(m, EM_SETHANDLE, nh, 0); kernel::localFree(ds, ht);
    EQ(windowText(m), "from\r\nhandle"); EQ(sendMsg(m, EM_GETLINECOUNT, 0, 0), 2u);
    sendMsg(m, EM_SETSEL, 0, make32(4, 4)); setFocus(m); type(m, "!");
    near = kernel::localLock(ds, nh); EQ(mem::str(FarPtr(ds, near)), "from!\r\nhandle"); mem::putStr(FarPtr(ds, near), "poked", 100); kernel::localUnlock(ds, nh);
    EQ(windowText(m), "poked");
    destroyWindow(m); EQ(kernel::localSize(ds, nh), 0);
    // Word wrap, soft line breaks, long text
    HWND16 w = make("EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, 10, 10, 200, 80, 6);
    std::string big; while (big.size() < 44000) big += "The quick brown fox jumps over the lazy dog. ";
    setWindowText(w, big); sendMsg(w, EM_LIMITTEXT, 0, 0); const size_t base = big.size(); CHECK(sendMsg(w, EM_GETLINECOUNT, 0, 0) > 800); EQ(windowText(w).size(), big.size());
    u32 t0 = sched::ticks(); sendMsg(w, EM_SETSEL, 0, make32(20000, 20000)); setFocus(w); for (int i = 0; i < 50; i++) type(w, "z"); u32 dt = sched::ticks() - t0;
    printf("edit: %.2f ms per key in a 44K paragraph\n", dt / 50.0); CHECK(dt < 50 * 30);
    big.assign(63000, 'x'); setWindowText(w, big); EQ(windowText(w).size(), base + 50);   // more than the local heap holds: refused, text kept
    setWindowText(w, "word wrap splits this line somewhere"); sendMsg(w, EM_FMTLINES, 1, 0); CHECK(windowText(w).find("\r\r\n") != std::string::npos);
    sendMsg(w, EM_FMTLINES, 0, 0); EQ(windowText(w), "word wrap splits this line somewhere");
    { api::Scratch s(8u); mem::wrRect(s, {10, 5, 100, 60}); sendMsg(w, EM_SETRECT, 0, s.ptr().v); sendMsg(w, EM_GETRECT, 0, s.ptr().v); CHECK(mem::rdRect(s) == (Rect{10, 5, 100, 60})); }
    g_killOn = w; g_killCode = EN_UPDATE; type(w, "q"); CHECK(!wnd(w));
    takeLog();
}

// Messages with unusual arguments, and what an EDIT tells its parent when it scrolls or runs full.
static void testEditOdd() {
    auto line = [](HWND16 e, u16 n, u16 room) {
        api::Scratch s(80u); mem::wr16(s.ptr(0), room); const u32 k = sendMsg(e, EM_GETLINE, n, s.ptr().v);
        return std::string((const char*)mem::ptr(s.ptr(0), 80), std::min<u32>(k, 80));
    };
    HWND16 e = make("EDIT", "0123456789", WS_BORDER | ES_AUTOHSCROLL, 10, 10, 160, 24, 5); setFocus(e);
    EQ(line(e, 0, 40), "0123456789"); EQ(line(e, 7, 40), "0123456789"); EQ(line(e, 0, 4), "0123"); EQ(line(e, 0, 0), "");
    EQ(sendMsg(e, EM_LINELENGTH, 0xFFFF, 0), 10u); EQ(sendMsg(e, EM_GETLINECOUNT, 0, 0), 1u);
    sendMsg(e, EM_SETSEL, 0, make32(6, 2)); EQ(sel(e), "2-6"); sendMsg(e, WM_CHAR, 'x', 1); EQ(windowText(e), "01x6789");
    sendMsg(e, EM_SETSEL, 0, make32(500, 600)); EQ(sel(e), "7-7");
    sendMsg(e, EM_SETSEL, 0, make32(1, 3)); sendMsg(e, EM_SETSEL, 0, make32(0xFFFF, 0)); { u32 v = sendMsg(e, EM_GETSEL, 0, 0); EQ(lo16(v), hi16(v)); }
    sendMsg(e, EM_SETSEL, 0, make32(0, 0)); type(e, "\b"); EQ(windowText(e), "01x6789");
    { api::Scratch s(8u); mem::wr8(s.ptr(0), 'Q'); EQ(sendMsg(e, WM_GETTEXT, 1, s.ptr().v), 0u); EQ(int(mem::rd8(s.ptr(0))), 0); EQ(sendMsg(e, WM_GETTEXT, 4, s.ptr().v), 3u); EQ(mem::str(s.ptr(0)), "01x"); }
    sendMsg(e, EM_SETMODIFY, 0, 0); sendMsgStr(e, EM_REPLACESEL, 0, ""); EQ(sendMsg(e, EM_GETMODIFY, 0, 0), 0u);
    sendMsg(e, EM_SETREADONLY, 1, 0); type(e, "z"); key(e, VK_DELETE); EQ(windowText(e), "01x6789"); sendMsgStr(e, EM_REPLACESEL, 0, "ok"); EQ(windowText(e), "ok01x6789");
    destroyWindow(e);
    HWND16 p = make("EDIT", "secret", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 10, 10, 160, 24, 5); setFocus(p);
    EQ(sendMsg(p, EM_GETPASSWORDCHAR, 0, 0), u32('*')); clipboardSetText(g_main, "before");
    sendMsg(p, EM_SETSEL, 0, make32(0, 0xFFFF)); sendMsg(p, WM_COPY, 0, 0); sendMsg(p, WM_CUT, 0, 0); EQ(clipboardGetText().value_or("?"), "before"); EQ(windowText(p), "secret");
    destroyWindow(p);

    HWND16 m = make("EDIT", "", WS_BORDER | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL, 10, 10, 200, 80, 6); setFocus(m);
    EQ(sendMsg(m, EM_GETLINECOUNT, 0, 0), 1u); EQ(sendMsg(m, EM_LINELENGTH, 0, 0), 0u); EQ(line(m, 0, 40), "");
    std::string lines; for (int i = 0; i < 60; i++) lines += "line " + std::to_string(i) + "\r\n";
    setWindowText(m, lines); EQ(sendMsg(m, EM_GETLINECOUNT, 0, 0), 61u); EQ(line(m, 60, 40), ""); EQ(line(m, 61, 40), "");
    sendMsg(m, EM_SETSEL, 0, make32(2, 10)); EQ(sendMsg(m, EM_LINELENGTH, 0xFFFF, 0), 2u + 4u);        // unselected rest of both lines
    // The parent learns of scrolling by the user, not of EM_LINESCROLL; the thumb is already right by then.
    takeLog(); sendMsg(m, EM_LINESCROLL, 0, make32(5, 0)); EQ(sendMsg(m, EM_GETFIRSTVISIBLELINE, 0, 0), 5u); EQ(takeLog(), "");
    sendMsg(m, WM_VSCROLL, SB_LINEDOWN, 0); EQ(sendMsg(m, EM_GETFIRSTVISIBLELINE, 0, 0), 6u); EQ(takeLog(), "6:1538");
    sendMsg(m, EM_LINESCROLL, 0, make32(u16(-100), 0)); EQ(sendMsg(m, EM_GETFIRSTVISIBLELINE, 0, 0), 0u);
    // A full control refuses a paste once, with one EN_ERRSPACE and without touching the text.
    HWND16 f = make("EDIT", "", WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL, 10, 100, 200, 80, 7); setFocus(f); sendMsg(f, EM_LIMITTEXT, 0, 0);
    const std::string half(20000, 'h'); setWindowText(f, half); clipboardSetText(g_main, std::string(50000, 'p')); takeLog();
    sendMsg(f, WM_PASTE, 0, 0); EQ(takeLog(), "7:1280"); CHECK(windowText(f) == half);
    destroyWindow(f); destroyWindow(m); takeLog();
}

// Programs can send every message at any time.
static HWND16 g_breakEdit; static int g_breaks;
static void testEditHostile() {
    HWND16 e = make("EDIT", "some text", WS_BORDER | ES_AUTOHSCROLL, 10, 10, 160, 24, 5);
    sendMsg(e, WM_NCDESTROY, 0, 0);                     // the control starts again with nothing, not even a layout
    sendMsg(e, WM_SETFOCUS, 0, 0); sendMsg(e, WM_CHAR, 'a', 1); sendMsg(e, EM_LINELENGTH, 0, 0); sendMsg(e, WM_KEYDOWN, VK_END, 1);
    CHECK(wnd(e) != nullptr);
    destroyWindow(e);
    // A word break procedure that replaces the text it is asked about.
    const FarPtr proc = api::addHostEntry([](Cpu& c) {
        if (g_breaks++ < 100) { sendMsgStr(g_breakEdit, WM_SETTEXT, 0, "x"); sendMsg(g_breakEdit, EM_SETWORDBREAKPROC, 0, 0); sendMsg(g_breakEdit, WM_PAINT, 0, 0); }
        c.dxax(0);
        api::farReturn(c, 10);
    }, "word break procedure");
    g_breakEdit = make("EDIT", "", WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL, 10, 10, 120, 80, 6);
    std::string text; for (int i = 0; i < 300; i++) text += "word" + std::to_string(i) + " ";
    sendMsg(g_breakEdit, EM_SETWORDBREAKPROC, 0, proc.v);
    setWindowText(g_breakEdit, text);
    CHECK(g_breaks > 0); CHECK(windowText(g_breakEdit) == text);
    const u32 lines = sendMsg(g_breakEdit, EM_GETLINECOUNT, 0, 0), last = sendMsg(g_breakEdit, EM_LINEINDEX, u16(lines - 1), 0);
    CHECK(lines > 50); CHECK(last > 1000 && last <= text.size());
    // One that never comes back.
    const FarPtr bad = api::addHostEntry([](Cpu&) { mem::fault(0, 0, "word break procedure"); }, "bad word break procedure");
    Cpu& c = cpu(); u32 gpr[8]; u16 segs[6];
    std::memcpy(gpr, c.gpr, sizeof gpr); std::memcpy(segs, c.sel, sizeof segs);
    bool fault = false;
    try { sendMsg(g_breakEdit, EM_SETWORDBREAKPROC, 0, bad.v); } catch (GuestFault&) {
        fault = true;
        std::memcpy(c.gpr, gpr, sizeof gpr); std::memcpy(c.sel, segs, sizeof segs); c.refreshSegs();
    }
    CHECK(fault); CHECK(windowText(g_breakEdit) == text);
    EQ(sendMsg(g_breakEdit, EM_LINELENGTH, u16(text.size()), 0) > 0, true);
    destroyWindow(g_breakEdit); takeLog();
    // The function that shows a box is left by a fault (or Throw) while the box is open: its procedure uses variables that are gone.
    static int calls; static HWND16 box;
    std::memcpy(gpr, c.gpr, sizeof gpr); std::memcpy(segs, c.sel, sizeof segs);
    fault = false;
    DlgBuilder b("Box", 0, 0, 100, 60, WS_POPUP | WS_CAPTION | WS_VISIBLE);
    b.item("BUTTON", "OK", IDOK, 10, 10, 40, 14, BS_DEFPUSHBUTTON | WS_TABSTOP);
    try {
        dialogBoxNative(b.build(), g_main, [](HWND16 dlg, u16 msg, u16, u32, u32&) {
            calls++; box = dlg;
            if (msg == WM_INITDIALOG) postMsg(dlg, WM_USER, 0, 0);
            if (msg == WM_USER) mem::fault(0, 0, "message filter");
            return false;
        });
    } catch (GuestFault&) {
        fault = true;
        std::memcpy(c.gpr, gpr, sizeof gpr); std::memcpy(c.sel, segs, sizeof segs); c.refreshSegs();
    }
    CHECK(fault); CHECK(calls > 0); CHECK(wnd(box) != nullptr);
    const int before = calls;
    sendMsg(HWND_BROADCAST, WM_INITDIALOG, 0, 0x1234); sendMsg(box, WM_PAINT, 0, 0); sendMsg(box, WM_COMMAND, IDOK, 0);
    EQ(calls, before);
    enableWindow(g_main, true); destroyWindow(box); takeLog();
}

static std::string item(HWND16 l, u16 i, bool combo = false) { api::Scratch s(300u); s32 n = s32(sendMsg(l, combo ? CB_GETLBTEXT : LB_GETTEXT, i, s.ptr().v)); return n < 0 ? "ERR" : mem::str(s); }
static void testList() {
    HWND16 l = make("LISTBOX", "", LBS_NOTIFY | LBS_SORT | WS_BORDER | WS_VSCROLL, 10, 10, 120, 70, 7);
    for (const char* s : {"pear", "Apple", "fig", "banana", "cherry", "date", "grape", "kiwi", "lemon"}) sendMsgStr(l, LB_ADDSTRING, 0, s);
    EQ(sendMsg(l, LB_GETCOUNT, 0, 0), 9u); EQ(item(l, 0), "Apple"); EQ(item(l, 8), "pear"); EQ(item(l, 9), "ERR");
    EQ(sendMsgStr(l, LB_FINDSTRING, 0xFFFF, "CH"), 2u); EQ(sendMsgStr(l, LB_FINDSTRINGEXACT, 0xFFFF, "ch"), 0xFFFFFFFFu); EQ(sendMsgStr(l, LB_SELECTSTRING, 0xFFFF, "gr"), 5u);
    EQ(sendMsg(l, LB_GETCURSEL, 0, 0), 5u); EQ(takeLog(), "");
    setFocus(l); EQ(takeLog(), "7:4"); key(l, VK_DOWN); EQ(sendMsg(l, LB_GETCURSEL, 0, 0), 6u); EQ(takeLog(), "7:1"); key(l, VK_HOME); EQ(sendMsg(l, LB_GETCURSEL, 0, 0), 0u); EQ(sendMsg(l, LB_GETTOPINDEX, 0, 0), 0u);
    key(l, VK_END); CHECK(sendMsg(l, LB_GETTOPINDEX, 0, 0) > 0); type(l, "d"); EQ(item(l, u16(sendMsg(l, LB_GETCURSEL, 0, 0))), "date"); takeLog();
    { api::Scratch s(8u); sendMsg(l, LB_SETTOPINDEX, 0, 0); sendMsg(l, LB_GETITEMRECT, 1, s.ptr().v); Rect r = mem::rdRect(s); u32 at = make32(u16(r.left + 5), u16(r.top + 3));
      sendMsg(l, WM_LBUTTONDOWN, 1, at); sendMsg(l, WM_LBUTTONUP, 0, at); EQ(sendMsg(l, LB_GETCURSEL, 0, 0), 1u); EQ(takeLog(), "7:1"); sendMsg(l, WM_LBUTTONDBLCLK, 1, at); sendMsg(l, WM_LBUTTONUP, 0, at); EQ(takeLog(), "7:2"); }
    EQ(sendMsg(l, LB_DELETESTRING, 0, 0), 8u); EQ(item(l, 0), "banana"); sendMsg(l, LB_SETITEMDATA, 0, 0x12345678); EQ(sendMsg(l, LB_GETITEMDATA, 0, 0), 0x12345678u);
    sendMsg(l, LB_RESETCONTENT, 0, 0); EQ(sendMsg(l, LB_GETCOUNT, 0, 0), 0u); EQ(sendMsg(l, LB_GETCURSEL, 0, 0), 0xFFFFFFFFu); destroyWindow(l);
    HWND16 m = make("LISTBOX", "", LBS_NOTIFY | LBS_MULTIPLESEL | WS_BORDER, 10, 10, 120, 100, 7);
    for (int i = 0; i < 5; i++) sendMsgStr(m, LB_ADDSTRING, 0, std::to_string(i)); sendMsg(m, LB_SETSEL, 1, 1); sendMsg(m, LB_SETSEL, 1, 3); EQ(sendMsg(m, LB_GETSELCOUNT, 0, 0), 2u);
    { api::Scratch s(10u); EQ(sendMsg(m, LB_GETSELITEMS, 5, s.ptr().v), 2u); EQ(mem::rd16(s.ptr(2)), 3); } sendMsg(m, LB_SETSEL, 0, 0xFFFF); EQ(sendMsg(m, LB_GETSELCOUNT, 0, 0), 0u); destroyWindow(m); takeLog();
}

static void testCombo() {
    HWND16 c = make("COMBOBOX", "", CBS_DROPDOWNLIST | CBS_SORT | WS_VSCROLL, 10, 10, 140, 120, 8);
    CHECK(wnd(c)->window.h() < 40);
    for (const char* s : {"two", "one", "three"}) sendMsgStr(c, CB_ADDSTRING, 0, s);
    EQ(sendMsg(c, CB_GETCOUNT, 0, 0), 3u); EQ(item(c, 1, true), "three"); EQ(sendMsg(c, CB_SETCURSEL, 2, 0), 2u); EQ(windowText(c), "two"); EQ(takeLog(), "");
    setFocus(c); EQ(takeLog(), "8:3"); key(c, VK_UP); EQ(takeLog(), "8:9 8:1"); EQ(windowText(c), "three");
    key(c, VK_F4); EQ(sendMsg(c, CB_GETDROPPEDSTATE, 0, 0), 1u); EQ(takeLog(), "8:7"); key(c, VK_UP); EQ(takeLog(), "8:1"); key(c, VK_RETURN); EQ(takeLog(), "8:9 8:8"); EQ(windowText(c), "one"); EQ(sendMsg(c, CB_GETDROPPEDSTATE, 0, 0), 0u);
    sendMsg(c, CB_SHOWDROPDOWN, 1, 0); takeLog(); key(c, VK_ESCAPE); EQ(takeLog(), "8:10 8:8");
    // Mouse: press the control, move into the list, release.
    sendMsg(c, WM_LBUTTONDOWN, 1, make32(20, 10)); EQ(takeLog(), "8:7");
    HWND16 list = capture(); CHECK(list && list != c);
    if (list) { u32 at = make32(20, u16(wnd(list)->client.h() - 6)); sendMsg(list, WM_MOUSEMOVE, 1, at); sendMsg(list, WM_LBUTTONUP, 0, at); EQ(takeLog(), "8:9 8:8 8:1"); EQ(windowText(c), "two"); CHECK(!capture()); }
    sendMsg(c, WM_LBUTTONDOWN, 1, make32(20, 10)); if ((list = capture())) { sendMsg(list, WM_LBUTTONUP, 0, make32(20, u16(-10))); sendMsg(list, WM_LBUTTONDOWN, 1, make32(u16(-50), u16(-90))); CHECK(!sendMsg(c, CB_GETDROPPEDSTATE, 0, 0)); }
    destroyWindow(c); takeLog();
    HWND16 d = make("COMBOBOX", "", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL, 10, 10, 140, 120, 9);
    for (const char* s : {"alpha", "beta"}) sendMsgStr(d, CB_ADDSTRING, 0, s);
    setWindowText(d, "gamma"); EQ(windowText(d), "gamma"); takeLog(); setFocus(d); EQ(takeLog(), "9:3"); HWND16 ed = focus(); CHECK(ed != d && wnd(ed));
    sendMsg(ed, EM_SETSEL, 0, make32(0, 0xFFFF)); type(ed, "b"); EQ(takeLog(), "9:6 9:5"); EQ(sendMsg(d, CB_GETCURSEL, 0, 0), 0xFFFFFFFFu);
    key(ed, VK_F4); EQ(sendMsg(d, CB_GETCURSEL, 0, 0), 1u); key(ed, VK_RETURN); EQ(windowText(d), "beta"); EQ(sendMsg(d, CB_GETEDITSEL, 0, 0), make32(0, 4));
    destroyWindow(d); takeLog(); CHECK(!wnd(ed));
}

// The owner of an empty owner-drawn list or combo box is asked to show the focus: itemID is -1.
static void testEmptyOwnerDraw() {
    HWND16 e = make("EDIT", "", WS_BORDER, 200, 10, 90, 24, 6);
    auto drawn = [](HWND16 h) { updateWindow(h); std::string s; s.swap(g_drawn); return s; };
    for (u32 border : {0u, u32(WS_BORDER)}) {
        HWND16 l = make("LISTBOX", "", LBS_NOTIFY | LBS_OWNERDRAWFIXED | border, 10, 10, 120, 70, 7);
        drawn(l);
        setFocus(l); EQ(drawn(l), "-1:4:16");                                   // ODA_FOCUS, ODS_FOCUS
        setFocus(e); EQ(drawn(l), border ? "" : "-1:4:0");                      // a list with a frame is painted anew
        invalidate(l, nullptr, true); EQ(drawn(l), "");                         // nothing to show without the focus
        setFocus(l); drawn(l); invalidate(l, nullptr, true); EQ(drawn(l), "-1:4:16");
        sendMsg(l, LB_ADDSTRING, 0, 1); drawn(l);
        setFocus(e); EQ(drawn(l), border ? "0:1:0" : "0:4:0");                  // with an item it is about that one
        destroyWindow(l);
    }
    const bool cues = keyboardCues();
    setKeyboardCues(true);
    HWND16 c = make("COMBOBOX", "", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | WS_VSCROLL, 10, 10, 140, 120, 8);
    drawn(c);
    setFocus(c); EQ(drawn(c), "-1:1:16");                                       // ODA_DRAWENTIRE
    setFocus(e); EQ(drawn(c), "-1:1:0");
    setKeyboardCues(cues);
    destroyWindow(c); destroyWindow(e); takeLog();
}

// Rows, scroll bars and the parts of a combo box leave the round focus ring around a field alone.
static void testFocusRing() {
    HWND16 l = make("LISTBOX", "", WS_BORDER | LBS_NOINTEGRALHEIGHT, 10, 10, 120, 70, 7);
    setFocus(0);
    const Picture plain = picture(l);
    setFocus(l);
    const Picture clean = picture(l);
    CHECK(ringDamage(clean, plain, plain) > 1000);
    destroyWindow(l);
    l = make("LISTBOX", "", WS_BORDER | LBS_NOINTEGRALHEIGHT | WS_VSCROLL, 10, 10, 120, 70, 7);
    for (int i = 0; i < 20; i++) sendMsgStr(l, LB_ADDSTRING, 0, "Item " + std::to_string(i));
    setFocus(l); sendMsg(l, LB_SETCURSEL, 0, 0);
    EQ(ringDamage(clean, plain, picture(l)), 0);                                       // first row selected
    sendMsg(l, LB_SETCURSEL, 19, 0); EQ(ringDamage(clean, plain, picture(l)), 0);      // scrolled to the last one
    for (int i = 0; i < 6; i++) { key(l, VK_UP); EQ(ringDamage(clean, plain, picture(l)), 0); }
    destroyWindow(l);
    l = make("EDIT", "", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, 10, 10, 120, 70, 7);
    for (int i = 0; i < 20; i++) sendMsgStr(l, EM_REPLACESEL, 0, "Typed gypsy line\r\n");
    setFocus(l); sendMsg(l, EM_SETSEL, 0, make32(0, 0xFFFF)); EQ(ringDamage(clean, plain, picture(l)), 0);
    destroyWindow(l);
    l = make("LISTBOX", "", WS_BORDER | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED, 10, 10, 120, 70, 7);
    for (int i = 0; i < 5; i++) sendMsg(l, LB_ADDSTRING, 0, u32(i));
    setFocus(l); sendMsg(l, LB_SETCURSEL, 0, 0); EQ(ringDamage(clean, plain, picture(l)), 0);      // the owner fills its rectangle
    destroyWindow(l);
    // The field of a simple combo box looks like a field of its own.
    HWND16 c = make("COMBOBOX", "", CBS_SIMPLE | WS_VSCROLL, 10, 10, 140, 120, 8);
    setFocus(c);
    HWND16 ed = focus(); CHECK(ed != c && wnd(ed)); if (ed == c || !wnd(ed)) return;
    const Rect r = wnd(ed)->window;
    invalidate(ed, nullptr, true);
    const Picture inCombo = picture(ed);
    HWND16 e = make("EDIT", "", WS_BORDER | ES_AUTOHSCROLL, 200, 10, r.w(), r.h(), 6);
    setFocus(0);
    const Picture without = picture(e);
    setFocus(e);
    const Picture alone = picture(e);
    CHECK(ringDamage(alone, without, without) > 1000);
    EQ(ringDamage(alone, without, inCombo), 0);
    destroyWindow(e); destroyWindow(c); takeLog();
}

// A list without a selection shows the focus with a dotted rectangle: the whole of it, and none of it on the ring.
static void testFocusRect() {
    HWND16 l = make("LISTBOX", "", WS_BORDER | LBS_NOINTEGRALHEIGHT, 10, 10, 120, 70, 7);
    setFocus(0);
    const Picture plain = picture(l);
    setFocus(l);
    const Picture clean = picture(l);
    const bool cues = keyboardCues();
    setKeyboardCues(true);
    for (int i = 0; i < 3; i++) sendMsgStr(l, LB_ADDSTRING, 0, " ");
    const Picture p = picture(l);
    EQ(ringDamage(clean, plain, p), 0);
    const int k = p.scale, top = 2 * k;                // the ring is 2 points wide
    int dots = 0, side = 0;
    for (int x = 8 * k; x < p.w - 8 * k; x++) dots += p.at(x, top) != p.at(p.w / 2, p.h - 6 * k);
    for (int y = 6 * k; y < 14 * k; y++) side += p.at(top, y) != p.at(p.w / 2, p.h - 6 * k);
    CHECK(dots > p.w / 3 && dots < p.w * 2 / 3);
    CHECK(side >= 3 * k);
    setKeyboardCues(cues);
    destroyWindow(l);
}

// The box of a check box and the circle of a radio button can be seen on whatever the program puts behind them, and
// so can the text of a disabled one.
static void testColouredBackgrounds() {
    struct Reset { ~Reset() { theme::setDarkMode(false); g_ctlBrush = 0; } } reset;
    for (bool dark : {false, true}) {
        theme::setDarkMode(dark);
        for (int brush : {int(WHITE_BRUSH), int(LTGRAY_BRUSH), -1}) {
            g_ctlBrush = brush < 0 ? HGDIOBJ16(0) : gdi::stock(brush);
            for (u32 style : {u32(BS_AUTOCHECKBOX), u32(BS_AUTORADIOBUTTON), BS_AUTOCHECKBOX | u32(WS_DISABLED)}) {
                HWND16 b = make("BUTTON", "HELD", style, 10, 10, 120, 24, 7);
                const Picture p = picture(b);
                const u32 back = p.at(p.w - 1, 0);
                auto most = [&](int x0, int x1) {
                    int d = 0;
                    for (int y = 0; y < p.h; y++) for (int x = x0 * p.scale; x < x1 * p.scale; x++) d = std::max(d, std::abs(int(p.at(x, y) >> 8 & 0xFF) - int(back >> 8 & 0xFF)));
                    return d;
                };
                CHECK(most(0, 18) >= (style & WS_DISABLED ? 6 : 18));          // the glyph
                CHECK(most(20, 118) >= 38);                                    // the text
                destroyWindow(b);
            }
        }
    }
}

// Controls on a window that the program paints match COLOR_WINDOW, only DefDlgProc's own background is another one.
static void testControlColours() {
    HWND16 s = make("STATIC", "s", SS_LEFT, 10, 10, 50, 20, 5);
    DlgBuilder b("Colours", 0, 0, 100, 50, WS_POPUP | WS_CAPTION);
    b.item("BUTTON", "OK", IDOK, 5, 5, 40, 14, BS_DEFPUSHBUTTON);
    dialogBoxNative(b.build(), g_main, [&](HWND16 d, u16 msg, u16, u32, u32&) {
        if (msg != WM_INITDIALOG) return false;
        HDC16 dc = getDC(d);
        for (u16 type : {CTLCOLOR_MSGBOX, CTLCOLOR_BTN, CTLCOLOR_STATIC, CTLCOLOR_EDIT, CTLCOLOR_LISTBOX}) {
            const bool field = type == CTLCOLOR_EDIT || type == CTLCOLOR_LISTBOX;
            for (HWND16 h : {g_main, d}) EQ(defWindowProc(h, WM_CTLCOLOR, dc, make32(s, type)), gdi::sysColorBrush(COLOR_WINDOW));     // also a dialog
            EQ(gdi::setBkColor(dc, 0), gdi::sysColor(COLOR_WINDOW));
            EQ(sendMsg(d, WM_CTLCOLOR, dc, make32(s, type)), gdi::sysColorBrush(field ? COLOR_WINDOW : COLOR_BTNFACE));
            EQ(gdi::setBkColor(dc, 0), gdi::sysColor(field ? COLOR_WINDOW : COLOR_BTNFACE));
        }
        EQ(defWindowProc(d, WM_CTLCOLOR, dc, make32(s, CTLCOLOR_SCROLLBAR)), gdi::sysColorBrush(COLOR_SCROLLBAR));
        releaseDC(d, dc);
        endDialog(d, 1);
        return true;
    });
    destroyWindow(s);
}

// An SS_ICON static is as large as its icon, however large the template made it.
static void testStaticIcon() {
    const u16 ic = loadIcon(0, ResId(u16(32512)));  // IDI_APPLICATION
    CHECK(ic != 0); const IconObj* o = iconObj(ic); CHECK(o != nullptr); if (!o) return;
    const int iw = o->img.w, ih = o->img.h;
    for (u32 border : {0u, u32(WS_BORDER)}) {
        HWND16 s = make("STATIC", "#32512", SS_ICON | border, 10, 10, 56, 52, 12);
        EQ(wnd(s)->client.w(), iw); EQ(wnd(s)->client.h(), ih); EQ(wnd(s)->window.w(), iw + (border ? 2 : 0));
        EQ(sendMsg(s, STM_GETICON, 0, 0), u32(ic)); destroyWindow(s);
        s = make("STATIC", "", SS_ICON | border, 10, 10, 90, 7, 12); EQ(sendMsg(s, STM_SETICON, ic, 0), 0u);
        EQ(wnd(s)->client.w(), iw); EQ(wnd(s)->client.h(), ih); destroyWindow(s);
    }
}

static void testScroll() {
    HWND16 s = make("SCROLLBAR", "", SBS_HORZ, 10, 10, 200, 16, 11);
    setScrollRange(s, SB_CTL, 0, 50, false); EQ(setScrollPos(s, SB_CTL, 20, false), 0); EQ(setScrollPos(s, SB_CTL, 99, false), 20); EQ(scrollState(s, SB_CTL)->pos, 50);
    setScrollPos(s, SB_CTL, 25, false); takeLog(); setFocus(s); key(s, VK_RIGHT); EQ(takeLog(), "sb1 sb8"); destroyWindow(s);
}

// In pictures of the headless platform a window has the title bar of a Mac window, as an MDI child has.
static void testTitleBar() {
    const Rect f = wnd(g_main)->window;
    const int s = headless::g_headless->opt.scale;
    const theme::State st;
    const u32 bar = theme::render(theme::Part::MdiTitlebar, st, 200, 32, 1)->px[16 * 200 + 100];
    EQ(headless::pixelAt({f.left + 100, f.top + 16}), bar & 0xFFFFFF);
    int x = f.left + 9;
    for (auto p : {theme::Part::TitleClose, theme::Part::TitleMinimize, theme::Part::TitleZoom}) {
        const u32 button = theme::render(p, st, 14, 14, s)->px[size_t(7 * s) * size_t(14 * s) + size_t(7 * s)], seen = headless::pixelAt({x + 7, f.top + 16});
        for (int c = 0; c < 24; c += 8) {       // the buttons are translucent
            const int want = int(button >> c & 0xFF) + int(bar >> c & 0xFF) * int(255 - (button >> 24)) / 255;
            CHECK(std::abs(int(seen >> c & 0xFF) - want) <= 2);
        }
        x += 23;
    }
}

static void testDialogApi() {
    std::vector<std::string> seen;
    DlgBuilder b("Test", 0, 0, 120, 80, WS_POPUP | WS_CAPTION | DS_MODALFRAME);
    b.font(8, "Helv").item("STATIC", "&Name:", 0xFFFF, 4, 4, 30, 10, 0).item("EDIT", "", 100, 40, 4, 60, 12, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL)
        .item("BUTTON", "&One", 101, 4, 20, 50, 10, BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP).item("BUTTON", "&Two", 102, 4, 32, 50, 10, BS_AUTORADIOBUTTON)
        .item("BUTTON", "OK", IDOK, 4, 60, 40, 14, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP).item("BUTTON", "Cancel", IDCANCEL, 50, 60, 40, 14, WS_TABSTOP);
    auto run = [&](std::function<void(HWND16)> script) {
        seen.clear();
        return dialogBoxNative(b.build(), g_main, [&](HWND16 d, u16 msg, u16 wp, u32 lp, u32&) {
            if (msg == WM_INITDIALOG) { EQ(wp, childFromId(wnd(d), 100)->h); CHECK(wnd(g_main)->enabled()); postMsg(d, WM_USER + 50, 0, 0); return true; }
            if (msg == WM_USER + 50) { CHECK(!wnd(g_main)->enabled()); script(d); return true; }
            if (msg == WM_COMMAND) { seen.push_back(std::to_string(wp) + ":" + std::to_string(hi16(lp))); if ((wp == IDOK || wp == IDCANCEL) && hi16(lp) == 0) { endDialog(d, s16(wp * 10)); return true; } }
            return false;
        });
    };
    auto vk = [](u16 k, u16 msg = WM_KEYDOWN) { postMsg(focus(), msg, k, 1); };
    EQ(run([&](HWND16) { vk(VK_RETURN); }), 10); CHECK(wnd(g_main)->enabled()); EQ(activeWindow(), g_main);
    EQ(run([&](HWND16) { vk(VK_ESCAPE); }), 20);
    EQ(run([&](HWND16 d) { EQ(wnd(focus())->id, 100); sendMsg(d, WM_NEXTDLGCTL, 0, 0); EQ(wnd(focus())->id, 101); sendMsg(d, WM_NEXTDLGCTL, 0, 0); EQ(wnd(focus())->id, IDOK); sendMsg(d, WM_NEXTDLGCTL, 0, 0); EQ(wnd(focus())->id, IDCANCEL); vk(VK_RETURN); }), 20);
    EQ(run([&](HWND16 d) { sendMsg(childFromId(wnd(d), 101)->h, BM_SETCHECK, 1, 0); setFocus(childFromId(wnd(d), 101)->h); Msg m; m.hwnd = focus(); m.message = WM_KEYDOWN; m.wParam = VK_DOWN; m.lParam = 1; CHECK(isDialogMessage(d, m)); EQ(wnd(focus())->id, 102); EQ(sendMsg(focus(), BM_GETCHECK, 0, 0), 1u); vk('n', WM_SYSCHAR);
        postMsg(d, WM_CLOSE, 0, 0); }), 20);
    { FarPtr p = api::lookup("USER", 243); EQ(api::callFar(p, {}), make32(8, 16)); }
    // Control class that does not exist: the dialog fails.
    DlgBuilder bad("Bad", 0, 0, 50, 50, WS_POPUP); bad.item("NOSUCHCLASS", "", 1, 0, 0, 5, 5, 0);
    EQ(dialogBoxNative(bad.build(), g_main, [](HWND16, u16, u16, u32, u32&) { return false; }), -1); CHECK(wnd(g_main)->enabled());
    // Dialog that ends itself before it is shown.
    EQ(dialogBoxNative(b.build(), g_main, [](HWND16 d, u16 msg, u16, u32, u32&) { if (msg == WM_INITDIALOG) endDialog(d, 77); return false; }), 77); CHECK(wnd(g_main)->enabled());
}

// A 16-bit message filter that answers FALSE in AX but leaves garbage in DX must not swallow messages.
static void testFilterHook() {
    const u16 hm = u16(api::callFar(api::lookup("KERNEL", 15), api::Args().w(0x0042).d(16)));  // GlobalAlloc(GHND)
    const u16 ds = u16(api::callFar(api::lookup("KERNEL", 18), api::Args().w(hm)) >> 16);      // GlobalLock
    CHECK(ds != 0); if (!ds) return;
    const u8 code[] = {0x33, 0xC0, 0xBA, 0x01, 0x00, 0xCA, 0x08, 0x00};                        // xor ax,ax / mov dx,1 / retf 8
    for (size_t i = 0; i < sizeof code; i++) mem::wr8(FarPtr(ds, u16(i)), code[i]);
    const u16 cs = u16(api::callFar(api::lookup("KERNEL", 171), api::Args().w(ds)));           // AllocDStoCSAlias
    CHECK(cs != 0); if (!cs) return;
    const FarPtr hook(cs, 0);
    EQ(api::callFar(hook, api::Args().w(0).w(0).d(0)), 0x00010000u);
    api::callFar(api::lookup("USER", 121), api::Args().w(0xFFFF).d(hook.v));                   // SetWindowsHook(WH_MSGFILTER)
    Msg m; m.hwnd = g_main; m.message = WM_PAINT; CHECK(!filterMessage(m, MSGF_DIALOGBOX));
    mem::wr8(FarPtr(ds, 0), 0xB8); mem::wr8(FarPtr(ds, 1), 0x01); mem::wr8(FarPtr(ds, 2), 0x00); mem::wr8(FarPtr(ds, 3), 0xCA); mem::wr8(FarPtr(ds, 4), 0x08); mem::wr8(FarPtr(ds, 5), 0x00);
    CHECK(filterMessage(m, MSGF_DIALOGBOX));                                                   // now it answers TRUE
    api::callFar(api::lookup("USER", 234), api::Args().w(0xFFFF).d(hook.v));                   // UnhookWindowsHook
    CHECK(!filterMessage(m, MSGF_DIALOGBOX));
}

// ---- pictures ------------------------------------------------------------------------------------
static void gallery() {
    const u32 T = WS_TABSTOP, G = WS_GROUP;
    DlgBuilder b("Print Setup", 0, 0, 262, 176, WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | WS_VISIBLE);
    b.font(8, "Helv")
        .item("STATIC", "&Printer:", 0xFFFF, 8, 10, 34, 8, SS_LEFT).item("COMBOBOX", "", 20, 46, 8, 140, 80, CBS_DROPDOWNLIST | T | WS_VSCROLL)
        .item("STATIC", "&Document:", 0xFFFF, 8, 28, 38, 8, SS_LEFT).item("EDIT", "Quarterly Report.WRI", 21, 46, 26, 140, 12, WS_BORDER | T | ES_AUTOHSCROLL)
        .item("BUTTON", "Orientation", 0xFFFF, 8, 44, 84, 40, BS_GROUPBOX | G).item("BUTTON", "P&ortrait", 30, 14, 56, 60, 10, BS_AUTORADIOBUTTON | T | G).item("BUTTON", "&Landscape", 31, 14, 69, 60, 10, BS_AUTORADIOBUTTON)
        .item("BUTTON", "Options", 0xFFFF, 98, 44, 88, 40, BS_GROUPBOX | G).item("BUTTON", "&Collate copies", 32, 104, 56, 76, 10, BS_AUTOCHECKBOX | T | G).item("BUTTON", "Print to &file", 33, 104, 69, 76, 10, BS_AUTOCHECKBOX | T)
        .item("LISTBOX", "", 40, 8, 100, 84, 50, LBS_NOTIFY | LBS_SORT | WS_BORDER | WS_VSCROLL | T | G).item("STATIC", "&Fonts:", 0xFFFF, 8, 90, 40, 8, SS_LEFT)
        .item("STATIC", "&Notes:", 0xFFFF, 98, 90, 40, 8, SS_LEFT).item("EDIT", "", 41, 98, 100, 88, 50, WS_BORDER | WS_VSCROLL | T | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN)
        .item("COMBOBOX", "", 42, 46, 156, 70, 60, CBS_DROPDOWN | CBS_AUTOHSCROLL | T | WS_VSCROLL).item("STATIC", "Pages:", 0xFFFF, 8, 158, 34, 8, SS_LEFT).item("SCROLLBAR", "", 43, 124, 158, 62, 9, SBS_HORZ | T)
        .item("BUTTON", "OK", IDOK, 202, 8, 52, 14, BS_DEFPUSHBUTTON | T | G).item("BUTTON", "Cancel", IDCANCEL, 202, 26, 52, 14, T).item("BUTTON", "&Setup...", 50, 202, 44, 52, 14, T).item("BUTTON", "&Help", 51, 202, 62, 52, 14, T | WS_DISABLED);
    dialogBoxNative(b.build(), g_main, [&](HWND16 d, u16 msg, u16 wp, u32 lp, u32&) {
        auto ctl = [&](u16 id) { Wnd* c = childFromId(wnd(d), id); return c ? c->h : HWND16(0); };
        if (msg == WM_INITDIALOG) {
            for (const char* s : {"PostScript Printer on LPT1:", "HP LaserJet III on LPT2:", "Generic / Text Only on FILE:"}) sendMsgStr(ctl(20), CB_ADDSTRING, 0, s);
            sendMsg(ctl(20), CB_SETCURSEL, 0, 0);
            for (const char* s : {"Arial", "Courier New", "Times New Roman", "Symbol", "Wingdings", "Roman", "Script", "Modern", "Terminal"}) sendMsgStr(ctl(40), LB_ADDSTRING, 0, s);
            sendMsg(ctl(40), LB_SETCURSEL, 3, 0); sendMsg(ctl(30), BM_SETCHECK, 1, 0); sendMsg(ctl(32), BM_SETCHECK, 1, 0);
            for (const char* s : {"All", "Current Page", "1-4"}) sendMsgStr(ctl(42), CB_ADDSTRING, 0, s); setWindowText(ctl(42), "All");
            setWindowText(ctl(41), "Several lines of text that wrap inside the field.\r\n\r\nSecond paragraph."); setScrollRange(ctl(43), SB_CTL, 0, 100, false); setScrollPos(ctl(43), SB_CTL, 40, false);
            return true;
        }
        if (msg == WM_COMMAND && (wp == IDOK || wp == IDCANCEL) && !hi16(lp)) { endDialog(d, 1); return true; }
        return false;
    });
}
static void gallery2() {
    // Dialog in the System font with everything drawn by statics, a list with columns and owner draw.
    DlgBuilder b("System Font", 0, 0, 200, 150, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE);
    b.item("STATIC", "Left aligned text that is long enough to wrap in its box", 0xFFFF, 8, 6, 80, 26, SS_LEFT).item("STATIC", "centred", 0xFFFF, 94, 6, 40, 10, SS_CENTER).item("STATIC", "right", 0xFFFF, 140, 6, 40, 10, SS_RIGHT)
        .item("STATIC", "", 0xFFFF, 8, 36, 30, 14, SS_BLACKFRAME).item("STATIC", "", 0xFFFF, 42, 36, 30, 14, SS_GRAYFRAME).item("STATIC", "", 0xFFFF, 76, 36, 30, 14, SS_BLACKRECT).item("STATIC", "", 0xFFFF, 110, 36, 30, 14, SS_GRAYRECT)
        .item("LISTBOX", "", 60, 8, 56, 80, 44, LBS_MULTICOLUMN | LBS_EXTENDEDSEL | LBS_NOTIFY | WS_BORDER | WS_HSCROLL | WS_TABSTOP).item("LISTBOX", "", 61, 96, 56, 90, 44, LBS_OWNERDRAWFIXED | LBS_NOTIFY | WS_BORDER | WS_VSCROLL | WS_TABSTOP)
        .item("EDIT", "secret", 62, 8, 106, 60, 12, ES_PASSWORD | WS_BORDER | WS_TABSTOP).item("EDIT", "disabled", 63, 74, 106, 50, 12, WS_BORDER | WS_DISABLED).item("EDIT", "right", 64, 130, 106, 50, 12, WS_BORDER | ES_MULTILINE | ES_RIGHT)
        .item("BUTTON", "&Continue", IDOK, 8, 130, 60, 14, BS_DEFPUSHBUTTON | WS_TABSTOP).item("BUTTON", "3-State", 65, 80, 132, 50, 10, BS_AUTO3STATE | WS_TABSTOP).item("BUTTON", "Owner", 66, 140, 130, 40, 14, BS_OWNERDRAW | WS_TABSTOP);
    dialogBoxNative(b.build(), g_main, [&](HWND16 d, u16 msg, u16 wp, u32 lp, u32& res) {
        auto ctl = [&](u16 id) { Wnd* c = childFromId(wnd(d), id); return c ? c->h : HWND16(0); };
        if (msg == WM_MEASUREITEM || msg == WM_DRAWITEM) { res = parentProc(d, msg, wp, lp); return true; }
        if (msg == WM_INITDIALOG) {
            for (int i = 1; i <= 24; i++) sendMsgStr(ctl(60), LB_ADDSTRING, 0, "File" + std::to_string(i));
            sendMsg(ctl(60), LB_SETCOLUMNWIDTH, 60, 0); sendMsg(ctl(60), LB_SELITEMRANGE, 1, make32(1, 3)); for (int i = 0; i < 6; i++) sendMsg(ctl(61), LB_ADDSTRING, 0, u32(i)); sendMsg(ctl(61), LB_SETCURSEL, 1, 0); sendMsg(ctl(65), BM_SETCHECK, 2, 0);
            return true;
        }
        if (msg == WM_COMMAND && (wp == IDOK || wp == IDCANCEL)) { endDialog(d, 1); return true; }
        return false;
    });
}

static bool g_done;                                     // an exception of the host ends the task, not the program
static void body(bool pictures) {
    WndClass* c = registerBuiltinClass("CTLTEST", CS_HREDRAW | CS_VREDRAW, parentProc, 0, IDC_ARROW);
    c->hbrBackground = COLOR_WINDOW + 1;
    CreateParams p;
    p.className = "CTLTEST"; p.title = "Controls"; p.style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN; p.x = 60; p.y = 60; p.w = 900; p.h = 640; p.hInst = sched::cur()->hInst;
    g_main = createWindow(p);
    showWindow(g_main, SW_SHOW);
    updateWindow(g_main);
    testPure(); testButton(); testEdit(); testEditOdd(); testEditHostile(); testList(); testCombo(); testEmptyOwnerDraw(); testFocusRing(); testFocusRect(); testControlColours(); testColouredBackgrounds(); testStaticIcon(); testScroll(); testTitleBar(); testDialogApi(); testFilterHook();
    printf("%d checks, %d failures\n", g_checks, g_fails);
    fflush(stdout);
    g_done = true;
    if (pictures) { gallery(); gallery2(); printf("MB=%d\n", messageBox(g_main, "Save changes to REPORT.TXT?\r\nThis cannot be undone.", "Notepad", MB_YESNOCANCEL | MB_ICONEXCLAMATION)); }
    destroyWindow(g_main);
}

int main(int argc, char** argv) {
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IOLBF, 0);
        headless::Options h;
        std::string dir = (std::filesystem::temp_directory_path() / ("macwin3-controls-test-" + std::to_string(getpid()))).string();
        bool dark = false;
        for (int i = 1; i + 1 < argc; i += 2) {
            if (!strcmp(argv[i], "--script")) h.script = argv[i + 1];
            if (!strcmp(argv[i], "--shots")) h.screenshotDir = argv[i + 1];
            if (!strcmp(argv[i], "--container")) dir = argv[i + 1];
            if (!strcmp(argv[i], "--dark")) dark = atoi(argv[i + 1]);
        }
        mem::init(); kernel::dosInit(); vfs::init(dir);
        theme::setDarkMode(dark);
        setPlatform(headless::create(h));
        theme::prewarm(h.scale);
        gdi::init(); kernel::registerApi(); gdi::registerApi(); user::registerApi();
        api::finalize(false);
        const bool pictures = !h.script.empty();
        sched::create([pictures](Task& t) {
            // A data segment with a local heap and a stack, like the DGROUP of a small program.
            const u16 g = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 0xFFF0);
            const u16 seg = kernel::globalLock(g).sel();
            kernel::localInit(seg, 0x4000, 0xFFEE);
            t.hInst = seg; t.expWinVer = 0x030A;
            t.cpu.loadSeg(S_SS, seg); t.cpu.loadSeg(S_DS, seg); t.cpu.sp(0x3FF0);
            body(pictures);
        });
        int r = headless::run();
        printf("script result %d\n", r);
        if (!g_done) printf("FAIL the tests ended early\n");
        return g_fails || r || !g_done ? 1 : 0;
    }
}
