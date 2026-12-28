// USER internals shared by the files in src/user (and used by ext: commdlg, shell, ole, mmsystem).
// Everything runs on a guest thread holding the baton. Messages use the 16-bit parameter packing.
#pragma once
#include <map>
#include <set>

#include "common/log.h"
#include "gdi/gdi.h"
#include "kernel/module.h"
#include "platform/platform.h"

namespace user {

struct WndClass {
    std::string name;            // original case; compared case-insensitively
    ATOM16 atom = 0;
    u16 style = 0;
    FarPtr proc;
    u16 clsExtraBytes = 0, wndExtraBytes = 0;
    HINST16 hInst = 0;
    Module* module = nullptr;
    u16 hIcon = 0, hCursor = 0, hbrBackground = 0;
    ResId menuName; bool hasMenu = false; FarPtr menuNamePtr;
    std::vector<u8> extra;
    bool global = false;         // CS_GLOBALCLASS or built-in
    bool builtin = false;
    HDC16 classDC = 0;
    int refs = 0;
};

struct ScrollState { int min = 0, max = 0, pos = 0; int page = 0; bool disabledUp = false, disabledDown = false; };

struct PropLess { bool operator()(const std::string& a, const std::string& b) const; };   // ignores case, like atoms

struct Wnd {
    HWND16 h = 0;
    Wnd* parent = nullptr;       // the desktop window for top-level windows; nullptr only for the desktop
    Wnd* owner = nullptr;
    Wnd* firstChild = nullptr;   // top of Z order
    Wnd* next = nullptr;         // next lower sibling
    Task* task = nullptr;
    WndClass* cls = nullptr;
    FarPtr proc;
    u32 style = 0, exStyle = 0;
    HINST16 hInst = 0;
    u16 id = 0;                  // child window id
    HMENU16 menu = 0, sysMenu = 0;
    Rect window, client;         // guest screen coordinates
    Rect restored;               // normal position while minimized/maximized
    std::string text;
    std::vector<u8> extra;
    // painting
    Region update;               // client-relative invalid region
    bool erasePending = false, ncPending = false, inPaint = false, internalPaint = false;
    HDC16 ownDC = 0;
    ScrollState sb[2];           // [0] = SB_HORZ, [1] = SB_VERT (window scroll bars)
    std::map<std::string, u16, PropLess> props;   // names as first written: EnumProps shows them
    HWND16 lastPopup = 0;        // GetLastActivePopup
    HWND16 savedFocus = 0;
    u16 hotKey = 0;              // WM_SETHOTKEY: key, and 1 Shift, 2 Ctrl, 4 Alt in the high byte
    bool destroying = false, mouseActive = false;
    // host window (top-level windows only)
    HostWin host = 0;
    std::shared_ptr<Surface> surface;
    Rect surfaceRect;            // guest screen rect covered by the surface
    // built-in controls / dialog manager private state
    std::shared_ptr<void> ctl;
    std::shared_ptr<void> dlg;

    bool visible() const { return style & 0x10000000u; }
    bool enabled() const { return !(style & 0x08000000u); }
    bool isChild() const { return (style & 0xC0000000u) == 0x40000000u; }
};

// ---- startup (each lives in the named file) ------------------------------------------------------
void registerApi();              // user.cpp: calls the per-file functions below
void registerWndApi(api::ModuleDef&);      // wnd.cpp   windows, classes, props, position, enumeration
void registerPaintApi(api::ModuleDef&);    // paint.cpp DCs, BeginPaint, invalidation, scrolling, non-client
void registerMsgApi(api::ModuleDef&);      // msg.cpp   queues, SendMessage, timers, hooks, DDE helpers
void registerInputApi(api::ModuleDef&);    // input.cpp focus, capture, activation, keyboard, cursor, caret, accelerators
void registerMenuApi(api::ModuleDef&);     // menu.cpp
void registerDialogApi(api::ModuleDef&);   // dialog.cpp dialogs, MessageBox
void registerControls(api::ModuleDef&);    // controls.cpp built-in window classes and their API helpers
void registerMdiApi(api::ModuleDef&);      // mdi.cpp MDICLIENT, DefFrameProc, DefMDIChildProc
void registerClipboardApi(api::ModuleDef&);// clipboard.cpp
void registerResApi(api::ModuleDef&);      // res.cpp icons, cursors, bitmaps, strings, wsprintf, rect functions,
                                           //         DrawText, GetSystemMetrics, SysColors, misc

// ---- windows: wnd.cpp ----------------------------------------------------------------------------
Wnd* wnd(HWND16 h);              // nullptr when invalid
Wnd* desktop();
Wnd* topLevel(Wnd* w);           // the ancestor (or self) that is a direct child of the desktop
WndClass* findClass(std::string_view name, HINST16 hInst);
void forEachClass(const std::function<void(WndClass&)>& f);
using NativeProc = u32 (*)(HWND16, u16 msg, u16 wp, u32 lp);
FarPtr nativeProc(NativeProc p);           // guest-callable address (for subclassing)
WndClass* registerBuiltinClass(const char* name, u16 style, NativeProc proc, u16 wndExtra, u16 cursorId /* IDC_* */);
struct CreateParams {
    std::string className, title; u32 style = 0, exStyle = 0; int x = 0, y = 0, w = 0, h = 0;
    HWND16 parent = 0; u16 idOrMenu = 0; HINST16 hInst = 0; FarPtr lpParam; FarPtr classNamePtr, titlePtr;
};
HWND16 createWindow(const CreateParams& p);
bool destroyWindow(HWND16 h);
bool showWindow(HWND16 h, u16 swCmd);
bool setWindowPos(HWND16 h, HWND16 after, int x, int y, int cx, int cy, u16 swpFlags);  // parent-client coords
bool moveWindow(HWND16 h, int x, int y, int w, int hgt, bool repaint);
bool isVisibleDeep(Wnd* w);      // itself and all ancestors visible
void setWindowText(HWND16 h, std::string_view s);       // sends WM_SETTEXT
std::string windowText(HWND16 h);                       // sends WM_GETTEXT
Wnd* childFromId(Wnd* parent, u16 id);
Point screenToClient(Wnd* w, Point p);
Point clientToScreen(Wnd* w, Point p);
void syncHostWindow(Wnd* w);     // push style/frame/title/surface to the platform
Wnd* wndFromHost(HostWin hw);
void forEachTopLevel(const std::function<void(Wnd*)>& f);  // snapshot in Z order, safe against changes
// Sizes: outer rect <-> client rect for a style. Native frames have no side borders.
void adjustRect(Rect& r, u32 style, bool menu, u32 exStyle);
int captionHeight();
constexpr int kScrollSize = 16;  // SM_CXVSCROLL
void broadcastSysChange(u16 msg, u16 wp, u32 lp);

// ---- painting: paint.cpp -------------------------------------------------------------------------
constexpr u32 DCX_WINDOW_ = 1, DCX_CLIPCHILDREN_ = 2, DCX_CLIPSIBLINGS_ = 4, DCX_PARENTCLIP_ = 8;
HDC16 getDC(HWND16 h);                                   // honours CS_OWNDC/CS_CLASSDC/CS_PARENTDC
HDC16 getWindowDC(HWND16 h);
int releaseDC(HWND16 h, HDC16 dc);
struct PaintScope {                                      // BeginPaint/EndPaint for native window procs
    explicit PaintScope(HWND16 h);
    ~PaintScope();
    HDC16 dc = 0; Rect rcPaint; bool erase = false;
    HWND16 h_ = 0;
};
void invalidate(HWND16 h, const Rect* clientRect, bool erase);
void invalidateRegion(Wnd* w, const Region& r, bool erase, bool children = true);
void validate(HWND16 h, const Rect* clientRect);
void updateWindow(HWND16 h);                             // WM_PAINT now if needed
Wnd* nextPaintWindow(Task* t);                           // used by GetMessage to synthesise WM_PAINT
void paintNonClient(Wnd* w);
Rect calcClient(const Wnd* w, const Rect& window);       // default WM_NCCALCSIZE
u32 defWindowProc(HWND16 h, u16 msg, u16 wp, u32 lp);    // defproc.cpp
u16 hitTest(Wnd* w, Point screenPt);                     // default WM_NCHITTEST
void scrollWindow(HWND16 h, int dx, int dy, const Rect* scroll, const Rect* clip, Region* outUpdate, bool invalidateUncovered, bool moveChildren);

// ---- messages: msg.cpp ---------------------------------------------------------------------------
struct Msg { HWND16 hwnd = 0; u16 message = 0, wParam = 0; u32 lParam = 0, time = 0; Point pt; u32 extra = 0; };
u32 sendMsg(HWND16 h, u16 msg, u16 wp, u32 lp);          // cross-task safe, runs WH_CALLWNDPROC
u32 sendMsgStr(HWND16 h, u16 msg, u16 wp, std::string_view s);  // lParam -> temporary guest copy
bool postMsg(HWND16 h, u16 msg, u16 wp, u32 lp);
u32 callProc(FarPtr proc, HWND16 h, u16 msg, u16 wp, u32 lp);   // direct call, native fast path
bool getMsg(Msg& m, HWND16 filter, u16 first, u16 last); // blocking; false on WM_QUIT
bool peekMsg(Msg& m, HWND16 filter, u16 first, u16 last, bool remove);
bool translateMsg(const Msg& m);
u32 dispatchMsg(const Msg& m);
Msg readMsg(FarPtr p); void writeMsg(FarPtr p, const Msg& m);   // 18-byte guest MSG
void pumpOne(bool block);                                // get+translate+dispatch one message (modal loops)
u16 setTimer(HWND16 h, u16 id, u16 ms, FarPtr proc);
bool killTimer(HWND16 h, u16 id);
u32 callHooks(int hookId, int code, u16 wp, u32 lp, bool* any = nullptr);
bool hasHook(int hookId);
void queueRemoveWindow(HWND16 h);                        // window died: drop its messages and timers
u32 lastMessagePos(); u32 lastMessageTime();

// ---- input: input.cpp ----------------------------------------------------------------------------
HWND16 focus();
HWND16 setFocus(HWND16 h);
HWND16 activeWindow();
bool activate(HWND16 h, bool byMouse);                   // WM_(NC)ACTIVATE protocol + host activation
HWND16 capture();
void cancelModes();                                     // before a dialog or panel appears: drags and menus end
HWND16 setCapture(HWND16 h);
void releaseCapture();
bool processInput(Task* t);                              // drains host events into queues; true if anything
bool keyState(u8 vk);                                    // synchronous state (GetKeyState high bit)
bool keyToggled(u8 vk);
Point cursorPos();
void setCursorHandle(u16 hCursor);
void caretWindowDied(HWND16 h);
bool dragDetect(HWND16 h, Point clientPt);
void windowDied(HWND16 h);                               // clears focus/capture/active/caret references

// ---- menus: menu.cpp -----------------------------------------------------------------------------
HMENU16 loadMenu(HINST16 inst, const ResId& name);
HMENU16 loadMenuIndirect(const u8* tmpl, u32 size);
bool destroyMenu(HMENU16 m);
std::shared_ptr<MenuModel> menuModel(HMENU16 m, HWND16 owner);  // renders owner-draw/bitmap items
void menuChanged(HMENU16 m);                                    // refresh host menus showing it
void attachMenu(Wnd* w);                                        // push w->menu to the host
HMENU16 systemMenu(Wnd* w);
bool menuCommandFromAccel(Wnd* top, HMENU16 m, u16 id, bool sys);  // TranslateAccelerator back end: enabled check + WM_COMMAND
std::optional<u16> menuAccelLookup(HMENU16 m, u8 vk, bool ctrl, bool shift, bool alt);  // matches the "\tCtrl+X" labels
u16 menuMnemonicBar(HMENU16 m, char ch);                         // index of bar item for Alt+letter or 0xFFFF
// Pops up a menu and posts the command chosen. `popup` is item `index` of `root`, or `root` itself.
bool trackMenu(HWND16 h, HMENU16 root, HMENU16 popup, int index, Point at, u16 flags);

// ---- dialogs: dialog.cpp -------------------------------------------------------------------------
using NativeDlgProc = std::function<bool(HWND16 dlg, u16 msg, u16 wp, u32 lp, u32& result)>;
bool isDialogMessage(HWND16 dlg, const Msg& m);
// Modal dialog implemented natively from a binary template (built with DlgBuilder). Returns EndDialog's value.
s16 dialogBoxNative(const std::vector<u8>& tmpl, HWND16 owner, NativeDlgProc proc);
HWND16 createDialog(HINST16 inst, const u8* tmpl, u32 size, HWND16 owner, FarPtr dlgProc, u32 initParam);
s16 dialogBox(HINST16 inst, const u8* tmpl, u32 size, HWND16 owner, FarPtr dlgProc, u32 initParam);
void endDialog(HWND16 dlg, s16 result);
s16 messageBox(HWND16 owner, std::string_view text, std::string_view title, u16 type);
class DlgBuilder {   // assembles a DLGTEMPLATE
public:
    DlgBuilder(std::string title, int x, int y, int w, int h, u32 style);
    DlgBuilder& font(int pt, std::string face);
    DlgBuilder& item(std::string cls, std::string text, u16 id, int x, int y, int w, int h, u32 style);
    std::vector<u8> build() const;
private:
    struct It { std::string cls, text; u16 id; int x, y, w, h; u32 style; };
    std::string title_, face_; int x_, y_, w_, h_, pt_ = 0; u32 style_; std::vector<It> items_;
};

// ---- controls ------------------------------------------------------------------------------------
// WM_CTLCOLOR to the parent; type = CTLCOLOR_*. Returns the background brush.
HGDIOBJ16 ctlColor(HWND16 ctl, HDC16 dc, u16 type);
void notifyParent(HWND16 ctl, u16 code);                         // WM_COMMAND(id, MAKELONG(ctl, code))
// scroll.cpp: shared by the SCROLLBAR class and window scroll bars
struct ScrollLayout { Rect upArrow, downArrow, track, knob; bool hasKnob = false; };
ScrollLayout scrollLayout(const Rect& bar, bool vertical, const ScrollState& s);
void drawScrollBar(HDC16 dc, const Rect& bar, bool vertical, const ScrollState& s, u16 pressedPart, bool active);
void trackScrollBar(HWND16 h, int bar /* SB_HORZ/SB_VERT/SB_CTL */, Point screenPt);
int setScrollPos(HWND16 h, int bar, int pos, bool redraw);
void setScrollRange(HWND16 h, int bar, int lo, int hi, bool redraw);
ScrollState* scrollState(HWND16 h, int bar);
void showScrollBar(HWND16 h, int bar, bool show);

// ---- resources: res.cpp --------------------------------------------------------------------------
u16 loadIcon(HINST16 inst, const ResId& name);
u16 loadCursor(HINST16 inst, const ResId& name);
struct IconObj { gdi::IconImage img; bool cursor = false; CursorShape shape = CursorShape::None; HTASK16 owner = 0; bool system = false; };
IconObj* iconObj(u16 h);
u16 createIconObj(IconObj obj);
void drawIcon(HDC16 dc, int x, int y, u16 hIcon);
int systemMetric(int index);
HostImage bestIconImage(Module* m, const ResId* name);           // largest/most colourful group member, for the Dock

// Clipboard helpers for ext/controls: clipboard.cpp
void clipboardSetText(HWND16 owner, std::string_view cp1252);
std::optional<std::string> clipboardGetText();
}  // namespace user
