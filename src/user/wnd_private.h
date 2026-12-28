// Shared by wnd.cpp, paint.cpp, defproc.cpp and mdi.cpp; msg.cpp, input.cpp, scroll.cpp and dialog.cpp
// may use it too. Everything not needed outside src/user lives here instead of user.h.
#pragma once
#include "common/win16_consts.h"
#include "user/user.h"

namespace user {

// ---- native window events ------------------------------------------------------------------------
// Set while input.cpp applies a move, resize, minimise or zoom that the host window has already done.
// setWindowPos/showWindow then update the guest side (rects, surface, WM_MOVE/WM_SIZE) and only talk
// back to the platform when the program changed the proposed position.
//     { HostMoveScope hm; setWindowPos(h, 0, f.left, f.top, f.w(), f.h(), SWP_NOZORDER | SWP_NOACTIVATE); }
// Of one task: while its program answers, others run, and their scopes begin and end in between.
extern thread_local bool g_hostMove;
struct HostMoveScope {
    bool old = g_hostMove;
    HostMoveScope() { g_hostMove = true; }
    ~HostMoveScope() { g_hostMove = old; }
};
// Suspends the "already done by the host" state while guest code runs inside such an operation.
struct GuestMoveScope {
    bool old = g_hostMove;
    GuestMoveScope() { g_hostMove = false; }
    ~GuestMoveScope() { g_hostMove = old; }
};

// ---- per-window data that is nobody else's business ----------------------------------------------
struct WndPriv {
    bool hostShown = false;          // platform window is ordered in (or in the Dock)
    bool hostMin = false, hostMax = false;  // state last pushed to the platform
    bool ncActive = false;           // last WM_NCACTIVATE state, for drawn title bars
    bool sizePending = false;        // first show still owes WM_SIZE / WM_MOVE
    bool maxOnRestore = false;       // WPF_RESTORETOMAXIMIZED
    bool hiddenByOwner = false;      // hidden by ShowOwnedPopups(FALSE) or a minimised owner
    bool havePlacement = false;      // Wnd::restored holds a valid normal position
    std::optional<Point> minPos, maxPos;    // set through SetWindowPlacement / WM_GETMINMAXINFO
    bool paintBegun = true;          // the program called BeginPaint for the last WM_PAINT it got
    Rect dirty;                      // surface points waiting for present()
    sched::Clock::time_point dirtySince{};
    u16 hostIcon = 0;                // icon handle last pushed
    std::string docPath;             // proxy icon last pushed
    std::string placeKey;            // the program left the position to Windows: remembered under this name
    bool movedByUser = false;        // the host window was dragged or resized
    bool ncDestroyed = false;        // WM_NCDESTROY, the last message, has been sent
};
WndPriv& priv(const Wnd* w);

// ---- pop-up menus (menu.cpp) ----------------------------------------------------------------------
HWND16 popupWindow();                    // the window TrackPopupMenu has opened the menu on the screen for, or 0
void endPopup(HWND16 h);                 // closes that menu if it is the one of h

// ---- windows -------------------------------------------------------------------------------------
NativeProc nativeProcOf(FarPtr p);       // reverse of nativeProc(); nullptr for guest procedures
void registerDefProcApi(api::ModuleDef& m);   // defproc.cpp, called by registerWndApi
FarPtr defWindowProcPtr();               // USER.107

// The window that gets mouse input at a screen point: skips hidden and (forInput) disabled children,
// honours HTTRANSPARENT and the invisible resize border of WS_THICKFRAME child windows.
HWND16 windowFromPoint(Point screenPt, bool forInput = true);
HWND16 windowFromPointIn(Wnd* top, Point screenPt, bool forInput = true);

bool hasNativeCaption(const Wnd* w);     // top-level window with WS_CAPTION
bool isTop(const Wnd* w);                // direct child of the desktop: has (or will get) a host window
bool isDialogClass(const Wnd* w);
bool enableWindow(HWND16 h, bool on);    // WM_ENABLE, focus loss, host enabling; true if it was disabled before
HWND16 nextActivatable(const Wnd* w);    // who becomes active when w goes away (owner, then Z order); 0 = nobody
void dialogGoing(HWND16 h);              // dialog.cpp: h is about to be destroyed; gives its owner back if it was modal
void showOwnedPopups(HWND16 owner, bool show);
bool isDescendant(const Wnd* w, const Wnd* ancestor);     // or the same window
bool anyIconicAncestor(const Wnd* w);    // strictly above w
void ensureHost(Wnd* w);                 // creates the platform window and its surface if missing
void updateHostIcon(Wnd* w);
void offsetTree(Wnd* w, int dx, int dy); // moves the rects of w and all descendants
struct MinMax { Point reserved, maxSize, maxPos, minTrack, maxTrack; };
MinMax defaultMinMax(Wnd* w);
MinMax queryMinMax(Wnd* w);              // default values filtered through WM_GETMINMAXINFO (window rect parent-relative)
Point toParent(const Wnd* w, Point screenPt);    // screen -> coordinates of w's parent client area
Point fromParent(const Wnd* w, Point p);
std::vector<HWND16> childList(const Wnd* w);     // snapshot, top first
void storeText(Wnd* w, std::string s);   // sets Wnd::text and refreshes the host title, no messages
void arrangeIcons(Wnd* parent);
constexpr int kIconBarW = 180;           // minimised child window: a short title bar
int iconBarHeight();

// ---- non-client layout ---------------------------------------------------------------------------
struct NcLayout {                        // same coordinate space as the window rect passed in
    int border = 0;                      // drawn line on all sides
    Rect caption, client, hbar, vbar, grip;
    Rect closeBox, minBox, zoomBox;      // drawn title bars only
};
NcLayout ncLayout(const Wnd* w, const Rect& window);
void placeTitleButtons(const Wnd* w, NcLayout& l);    // ncLayout() does it for all windows but those with a native title bar
Rect windowScrollRect(const Wnd* w, bool vertical);   // window-relative, empty when there is no such bar
constexpr int kResizeZone = 4;           // invisible resize border of WS_THICKFRAME child windows

// ---- painting ------------------------------------------------------------------------------------
// Visible part of w in screen coordinates (window rect or client rect).
struct VisOpts { bool window = false, clipChildren = false, clipSiblings = true, parentClip = false; };
Region visibleRegion(Wnd* w, const VisOpts& o);
void refreshDCs(Wnd* top);               // geometry, visibility or surface of a top-level window changed
void dropDCs(HWND16 h);                  // window died
void invalidateAll(Wnd* w);              // window became visible: frame, background and client of the subtree
void invalidateFrame(Wnd* w);
void syncErase(Wnd* w);                  // sends pending WM_NCPAINT / WM_ERASEBKGND of the subtree now
void paintPending(Wnd* top);             // sends all pending WM_PAINTs of the subtree now (move/size loops)
void hostDirty(HWND16 top, Rect surfacePoints);
void justHidden(HWND16 h);               // a top-level window left the screen; 0 = the program has looked for messages since
void flushPresents();                    // hands accumulated dirty rects to the platform
u32 drawSerial();                        // changes whenever something was drawn into a window
// Call after a WM_PAINT was dispatched: validates windows whose program never called BeginPaint, so
// they cannot spin the message loop.
void paintDispatched(HWND16 h);
void paintAbandoned(HWND16 h);           // the program left WM_PAINT with a fault or Throw: does what EndPaint would have
void eraseBackground(Wnd* w, HDC16 dc);  // default WM_ERASEBKGND
HGDIOBJ16 classBrush(const Wnd* w);      // resolves COLOR_x + 1; 0 when the class has none
u32 ctlColorDefault(HDC16 dc, u16 type, bool nativeDialog);   // WM_CTLCOLOR of DefWindowProc, or of DefDlgProc
void paintCaption(Wnd* w, u16 pressedHit = 0, bool inside = false);  // drawn title bar only; pressedHit = HT* of a held button
bool copySurface(Surface& s, const Region& dst, int dx, int dy);  // dst in surface points; source = dst - (dx,dy)
// Accumulates what the running task draws, to show it in one go. Counted per task: what one program is in the middle
// of must not keep the drawing of others off the screen, least of all when it never comes to its end.
struct HoldPresent { HoldPresent(); ~HoldPresent(); };

// Enables and greys the standard commands of a window's system menu to match its state.
void syncSystemMenu(HWND16 h);           // defproc.cpp
void switchWindow();                     // defproc.cpp: Alt+Tab

// ---- MDI -----------------------------------------------------------------------------------------
void calcChildScroll(HWND16 h, u16 bars);
void scrollChildren(HWND16 h, u16 msg, u16 wp, u32 lp);

// ---- calling other parts of USER through their public entry points -------------------------------
u32 callUserApi(const char* name, const api::Args& a);
u32 callGdiApi(const char* name, const api::Args& a);

// 16-bit structures.
constexpr u16 kSizeofPaintStruct = 32, kSizeofCreateStruct = 34, kSizeofWindowPos = 14, kSizeofMinMaxInfo = 20,
              kSizeofNcCalc = 28, kSizeofWndClass = 26, kSizeofPlacement = 22;
struct WindowPos { HWND16 h = 0, after = 0; int x = 0, y = 0, cx = 0, cy = 0; u16 flags = 0; };
WindowPos readWindowPos(FarPtr p);
void writeWindowPos(FarPtr p, const WindowPos& v);
}  // namespace user
