// Boundary between the emulated Windows and the host UI. Implementations: platform/mac (AppKit) and
// platform/headless (offscreen, scripted input, PNG screenshots). All Platform methods are called on
// the guest thread with the baton held; the mac implementation hops to the main thread itself through
// mainexec. All strings are UTF-8 here.
#pragma once
#include <mutex>

#include "common/types.h"
#include "core/task.h"

// A software framebuffer. Guest coordinates are "points" (w x h); pixels are w*scale x h*scale.
struct Surface {
    int w = 0, h = 0;
    int scale = 1;
    std::vector<u32> px;               // 0xFFRRGGBB
    bool seeThrough = false;           // pixels start as 0 and stay transparent until painted
    std::mutex mu;                     // held while drawing or while the platform copies it
    Surface(int w_, int h_, int s) : w(w_), h(h_), scale(s), px(size_t(w_) * s * h_ * s, 0xFFFFFFFFu) {}
    int pw() const { return w * scale; }
    int ph() const { return h * scale; }
};

struct HostImage {                     // premultiplied 0xAARRGGBB
    int w = 0, h = 0;
    std::vector<u32> px;
    explicit operator bool() const { return !px.empty(); }
};

using HostWin = u32;                   // platform window id, 0 = none

struct HostWindowDesc {
    HWND16 hwnd = 0;
    HostWin owner = 0;
    Rect frame;                        // guest screen coords, including the caption when hasCaption
    std::string title;
    bool hasCaption = false, resizable = false, minimizable = false, maximizable = false, closable = false;
    bool dialog = false;               // DS_MODALFRAME / dialog class look
    bool popup = false;                // borderless WS_POPUP (tooltips, menus, splash screens)
    bool shadow = true;
    bool topmost = false;
    bool toolWindow = false;
    bool seeThrough = false;           // popup that leaves parts of itself unpainted: its surface has alpha
};

// Menu snapshot given to the platform. Built by USER from an HMENU.
struct MenuModel;
struct MenuItemModel {
    u16 id = 0;
    std::string text;                  // without '&' and without the accelerator part
    std::string accel;                 // text after the tab, e.g. "Ctrl+S", "F3", "Alt+Bksp"
    bool separator = false, enabled = true, checked = false, isDefault = false, columnBreak = false;
    HostImage image;                   // MF_BITMAP items and rendered owner-draw items
    std::shared_ptr<MenuModel> sub;
};
struct MenuModel { HMENU16 hmenu = 0; std::vector<MenuItemModel> items; };

enum class CursorShape { None, Arrow, IBeam, Wait, Cross, UpArrow, SizeAll, SizeNS, SizeWE, SizeNWSE, SizeNESW, Icon, Hand };
struct HostCursor { CursorShape shape = CursorShape::Arrow; HostImage image; int hotX = 0, hotY = 0; };

struct FileDialogReq {
    HostWin owner = 0;
    bool save = false, multi = false, mustExist = false, promptOverwrite = false, pickReadOnly = false;
    std::string title, initialHostDir, initialName, defaultExt;
    struct Filter { std::string label; std::vector<std::string> patterns; };
    std::vector<Filter> filters;
    int filterIndex = 0;               // 0-based, in/out
    std::vector<std::string> results;  // host paths; empty = cancelled
};
struct ColorDialogReq { HostWin owner = 0; u32 rgb = 0; bool ok = false; };        // 0xRRGGBB
struct FontDialogReq {
    HostWin owner = 0; std::string face; double pointSize = 10; bool bold = false, italic = false, underline = false, strike = false;
    bool fixedOnly = false; u32 rgb = 0; bool ok = false;
};
struct PrintDialogReq {
    HostWin owner = 0; bool setupOnly = false; int fromPage = 1, toPage = 1, minPage = 1, maxPage = 9999, copies = 1;
    bool allPages = true, landscape = false, collate = false; double paperWpt = 612, paperHpt = 792; std::string printer; bool ok = false;
};
struct MessageBoxReq { HostWin owner = 0; std::string title, text; u16 type = 0; int result = 0; };  // MB_* / ID*

struct ClipboardData {
    std::optional<std::string> textUtf8;
    HostImage image;
    std::optional<std::string> rtf;
    bool empty() const { return !textUtf8 && !image && !rtf; }
};

class Platform {
public:
    virtual ~Platform() = default;
    virtual const char* name() const = 0;
    virtual void screenSize(int& w, int& h) = 0;        // points
    virtual Rect workArea() = 0;                        // without menu bar and Dock
    virtual int scale() = 0;                            // backing scale (1 or 2)
    virtual int captionHeight() = 0;                    // native title bar height in points

    // Windows. The surface covers the frame minus the native caption.
    virtual HostWin createWindow(const HostWindowDesc& d, std::shared_ptr<Surface> s) = 0;
    virtual void destroyWindow(HostWin w) = 0;
    virtual void updateWindow(HostWin w, const HostWindowDesc& d, std::shared_ptr<Surface> s) = 0;  // style/frame/title/surface changes
    virtual void showWindow(HostWin w, bool show, bool activate, bool minimized, bool maximized) = 0;
    virtual void raise(HostWin w, HostWin insertAfter) = 0;     // insertAfter 0 = top
    virtual void activate(HostWin w) = 0;
    virtual void enable(HostWin w, bool enabled) = 0;           // modal owner disabling
    virtual void present(HostWin w, Rect dirtyPoints) = 0;      // surface content changed; coalesced
    // The program has handled all its messages, paint messages included: what was presented is a complete picture.
    // Called often, also when nothing was presented.
    virtual void settled() {}
    virtual void setWindowIcon(HostWin w, const HostImage& img) = 0;
    virtual void setDocumentPath(HostWin w, const std::string& hostPath) = 0;  // title bar proxy icon

    // Menus. The active top-level window's menu is shown in the Mac menu bar.
    virtual void setMenu(HostWin w, std::shared_ptr<MenuModel> m) = 0;
    // Returns when the menu has closed: the chosen id or 0. Meanwhile the baton is free and the task calls serve again and
    // again (see sched::awaitHost); without it the task only answers messages that other programs send.
    virtual u16 trackPopup(HostWin owner, std::shared_ptr<MenuModel> m, int screenX, int screenY, bool rightButton,
                           const sched::Serve& serve) = 0;
    // Closes the pop-up menu shown from m, as if the user had pressed Esc. Null: the menu that is open in the menu bar.
    virtual void closeMenu(std::shared_ptr<MenuModel> m) = 0;

    // Input
    virtual void setCapture(HostWin w) = 0;                     // 0 releases
    virtual void setCursor(const HostCursor& c) = 0;
    virtual Point cursorPos() = 0;                              // guest screen coords
    virtual void warpCursor(Point p) = 0;
    virtual bool keyDown(u8 vk) = 0;                            // async state

    // Services
    virtual void beep(u16 mbType) = 0;
    virtual bool messageBox(MessageBoxReq& r) = 0;              // false = not supported, use the emulated one
    virtual bool fileDialog(FileDialogReq& r) = 0;
    virtual bool colorDialog(ColorDialogReq& r) = 0;
    virtual bool fontDialog(FontDialogReq& r) = 0;
    virtual bool printDialog(PrintDialogReq& r) = 0;
    virtual void submitPrintJob(const std::string& pdfPath, const std::string& title, int copies, bool interactive) = 0;
    virtual void setClipboard(const ClipboardData& d) = 0;
    virtual ClipboardData getClipboard() = 0;
    virtual u32 clipboardSerial() = 0;
    virtual bool openExternal(const std::string& hostPathOrUrl) = 0;
    virtual void setAppIdentity(const std::string& appName, const HostImage& icon) = 0;   // Dock icon, menu title
    virtual void appCrashed(const std::string& appName, const std::string& details) = 0;
};
Platform& platform();
void setPlatform(std::unique_ptr<Platform> p);

// Events from the host UI (any thread). Implemented in src/user/input.cpp.
struct InputEvent {
    enum Type { MouseMove, MouseDown, MouseUp, Wheel, KeyDown, KeyUp, Char, WindowMoved, WindowResized,
                WindowClose, WindowMinimize, WindowRestore, WindowZoom, Activate, Deactivate, MenuCommand,
                SysCommand, DropFiles, QuitRequest, AppActivate, AppDeactivate, LiveResizeEnd, Call } type;
    HostWin win = 0;
    int x = 0, y = 0;                  // guest screen coords
    int button = 0;                    // 0 left, 1 right, 2 middle
    int clicks = 1;
    int delta = 0;                     // wheel, in lines (+ = up)
    u8 vk = 0; u8 scan = 0; bool extended = false, repeat = false;
    bool shift = false, ctrl = false, alt = false;
    std::string chars;                 // cp1252 characters produced by the key, if any
    Rect frame;                        // WindowMoved/Resized: new frame
    u16 id = 0;                        // MenuCommand / SysCommand
    HMENU16 hmenu = 0;
    bool flag = false;                 // AppActivate etc.; WindowMoved/Resized: the user did it; KeyDown: Cmd stands for Ctrl
    std::vector<std::string> paths;    // DropFiles, host paths
    std::function<void()> call;        // Call: run on the guest task that owns win
};
namespace hostevents {
void post(InputEvent e);
// Called on the main thread right before a menu is shown: lets the app process WM_INITMENU /
// WM_INITMENUPOPUP and returns the refreshed model. Bounded wait, falls back to the last model.
std::shared_ptr<MenuModel> menuWillOpen(HostWin w, HMENU16 menu, int positionInBar, bool isBar);
void menuHighlight(HostWin w, HMENU16 menu, u16 id, u16 flags);
void menuClosed(HostWin w);            // the menu bar
void popupClosed();                    // the pop-up menu of a program; comes before any input that is not for the menu
}
