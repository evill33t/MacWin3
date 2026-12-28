// AppKit implementation of Platform: declarations shared by the files in src/platform/mac.
//
// Threads: Platform methods run on guest threads (baton held) and hand AppKit work to the main thread
// through mainexec; everything with an "m" prefix below, all ObjC objects and MacWin's main section belong
// to the main thread. MacWin::mu guards the small part both sides touch.
#pragma once
#include "platform/mac/cocoa.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <set>

#include "common/log.h"
#include "core/task.h"
#include "platform/keymap.h"
#include "platform/mac/mac_app.h"
#include "platform/platform.h"

struct MacWin;
class MacPlatform;
extern MacPlatform* g_mac;

@interface MWContentView : NSView <NSTextInputClient, NSDraggingDestination>
@property(nonatomic) MacWin* mw;
@property(nonatomic, readonly) BOOL needsFirstPaint;
- (void)handleKey:(NSEvent*)e down:(BOOL)down asControl:(BOOL)cmdAsCtrl;
- (void)closeDocument;                    // Command-W inside MDI programs
- (void)applyShape;                       // rounded corners for popups
- (void)flush;                            // copies dirty surface parts to the screen
- (void)surfaceChanged;
- (NSBitmapImageRep*)snapshotSurface;     // what the guest drew, for the self test
@end

@protocol MWHostWindow
@property(nonatomic) MacWin* mw;
@property(nonatomic) BOOL allowKey;       // popups only take the keyboard when the guest activates them
- (void)hostMiniaturize;                  // really minimises; miniaturize: is routed through the guest
@end
@interface MWWindow : NSWindow <MWHostWindow, NSWindowDelegate>
@end
@interface MWPanel : NSPanel <MWHostWindow, NSWindowDelegate>
@end

@interface MWApplication : NSApplication
@end
@interface MWAppDelegate : NSObject <NSApplicationDelegate>
@end

struct MacWin {
    HostWin id = 0;
    // --- main thread
    __strong NSWindow<MWHostWindow>* win = nil;
    __strong NSString* docDos = nil;                  // the open document as the program knows it: D:\MYLETT~1.TXT
    __strong NSString* docName = nil;                 // and as the Finder does: My letter.txt
    bool docGuessed = false;                          // found by recognizing the title, not told by USER
    __strong MWContentView* view = nil;
    __strong NSTitlebarAccessoryViewController* smallTitle = nil;   // stands in for a title that has no room
    HostWindowDesc desc;
    std::shared_ptr<Surface> surface;
    std::shared_ptr<MenuModel> menu;
    HostWin attachedTo = 0;              // owner this window is currently a child window of
    bool wantVisible = false, minimized = false, enabled = true, destroyed = false;
    bool applyingFrame = false, liveResizing = false, fullScreen = false;
    std::optional<Rect> frameAfterResize;   // guest frame change that arrived during a live resize
    int slowResizes = 0;
    // --- shared, under mu
    std::mutex mu;
    Rect dirty;                          // points
    bool flushQueued = false;
    std::chrono::steady_clock::time_point firstDirty, lastDirty;
    Rect acked;                          // frame the guest is known to believe in
    std::vector<Rect> reported;          // frames sent to the guest that it has not confirmed yet
    HostWindowDesc nextDesc;             // coalesced updateWindow
    std::shared_ptr<Surface> nextSurface;
    bool updateQueued = false, nextAppliesFrame = false;
};
using MacWinRef = std::shared_ptr<MacWin>;

class MacPlatform final : public Platform {
public:
    explicit MacPlatform(int forcedScale);
    const char* name() const override { return "mac"; }
    void screenSize(int& w, int& h) override;
    Rect workArea() override;
    int scale() override { return scale_; }
    int captionHeight() override { return caption_; }

    HostWin createWindow(const HostWindowDesc& d, std::shared_ptr<Surface> s) override;
    void destroyWindow(HostWin w) override;
    void updateWindow(HostWin w, const HostWindowDesc& d, std::shared_ptr<Surface> s) override;
    void showWindow(HostWin w, bool show, bool activate, bool minimized, bool maximized) override;
    void raise(HostWin w, HostWin insertAfter) override;
    void activate(HostWin w) override;
    void enable(HostWin w, bool enabled) override;
    void present(HostWin w, Rect dirtyPoints) override;
    void settled() override;
    bool drawing() const { return drawing_; }                          // the picture may be half finished
    void expectDrawing() { drawing_ = true; }
    void setWindowIcon(HostWin w, const HostImage& img) override;
    void setDocumentPath(HostWin w, const std::string& hostPath) override;
    void setMenu(HostWin w, std::shared_ptr<MenuModel> m) override;
    u16 trackPopup(HostWin owner, std::shared_ptr<MenuModel> m, int x, int y, bool rightButton, const sched::Serve& serve) override;
    void closeMenu(std::shared_ptr<MenuModel> m) override;

    void setCapture(HostWin w) override;
    void setCursor(const HostCursor& c) override;
    Point cursorPos() override;
    void warpCursor(Point p) override;
    bool keyDown(u8 vk) override;

    void beep(u16 mbType) override;
    bool messageBox(MessageBoxReq& r) override;
    bool fileDialog(FileDialogReq& r) override;
    bool colorDialog(ColorDialogReq& r) override;
    bool fontDialog(FontDialogReq& r) override;
    bool printDialog(PrintDialogReq& r) override;
    void submitPrintJob(const std::string& pdfPath, const std::string& title, int copies, bool interactive) override;
    void setClipboard(const ClipboardData& d) override;
    ClipboardData getClipboard() override;
    u32 clipboardSerial() override;
    void mUserActed() { clipChecked_ = 0; }           // what follows may be a paste of something copied just now
    bool openExternal(const std::string& hostPathOrUrl) override;
    void setAppIdentity(const std::string& appName, const HostImage& icon) override;
    void appCrashed(const std::string& appName, const std::string& details) override;

    // --- lookups (any thread)
    MacWinRef find(HostWin w);
    std::vector<MacWinRef> allWindows();

    // --- main thread
    void mScreensChanged();
    void mRealize(const MacWinRef& w);
    void mApplyDesc(MacWin& w, const HostWindowDesc& d, std::shared_ptr<Surface> s, bool applyFrame);
    void mSetFrame(MacWin& w, Rect guest);
    void mMakeRoom();                                 // hides the menu bar while a window covers the screen
    bool madeRoom_ = false;
    void mShow(MacWin& w, bool show, bool activate, bool minimized, bool maximized);
    void mAttachToOwner(MacWin& w);
    void mDetach(MacWin& w);
    void mDestroy(const MacWinRef& w);
    void mReportFrame(MacWin& w, bool resized, bool byUser = false);   // host moved/resized the window
    void mKeyWindowChanged(MacWin* now);              // nullptr: none of our windows is key any more
    void mWindowGone(NSWindow* w);
    MacWin* mKeyWin();                                // guest window with the keyboard focus, or nullptr
    MacWin* mMainWin();                               // key window or the frontmost visible one
    MacWin* mModalChildOf(MacWin& w);                 // enabled window owned by a disabled one
    NSWindow* mSheetParent(HostWin owner);            // window that can take a sheet, or nil
    void mQueueFlush();                               // some window waits for a refresh
    void mFlushDue();                                 // display timer
    void mRefreshCursor();
    void mAppActive(bool active);
    void mQuitRequested();
    void mSetMouse(NSCursor* c) { mCursor_ = c; mRefreshCursor(); }
    NSCursor* mCursor() const { return mCursor_; }
    bool mPointerInside = false;                      // pointer over a guest content view
    HostWin captureWin() const { return capture_; }
    std::atomic<int> modalServices{0};                // native modal panels on screen

    // Guest screen (points, origin top-left of the main screen) <-> Cocoa.
    static Rect toGuest(NSRect r);
    static NSRect toCocoa(const Rect& r);
    static Point toGuestPoint(NSPoint p);
    static NSPoint toCocoaPoint(Point p);
    Rect mGuestFrame(MacWin& w);                      // from the live window

    void noteKey(u8 vk, bool down);                   // async key state
    void noteButton(int button, bool down);
    void mReleaseKeys();                              // focus lost: no key can stay down
    std::string appName();
    HostImage appIcon();
    macapp::Hooks hooks;                              // set by macapp::run
    bool launched = false;
    std::vector<std::string> pendingFiles;            // Finder documents that arrived before the guest

private:
    friend class MenuBar;
    std::mutex mu_;                                   // wins_, nextId_, app identity, clipboard cache
    std::map<HostWin, MacWinRef> wins_;
    HostWin nextId_ = 1;
    int scale_ = 2, caption_ = 28;
    std::atomic<int> screenW_{1280}, screenH_{800};
    std::mutex areaMu_;
    Rect workArea_;
    std::atomic<HostWin> capture_{0};
    std::atomic<bool> drawing_{false};
    std::atomic<u8> keys_[256] = {};
    std::atomic<unsigned> buttons_{0};
    HostWin mActive_ = 0;                             // activation state last told to / by the guest
    bool mActivatingForGuest_ = false;
    NSCursor* mCursor_ = nil;
    CFRunLoopTimerRef mFlushTimer_ = nullptr;
    std::vector<id> mCaptureMonitors_;
    std::string appName_;
    HostImage appIcon_;
    std::atomic<u32> clipSerial_{0};
    std::atomic<s64> clipChecked_{0};                 // 0 = look at the pasteboard at the next question
    ClipboardData clipCache_;
    u32 clipCacheSerial_ = ~0u;
    std::chrono::steady_clock::time_point mQuitAt_{};
    NSPrintInfo* mPrintInfo_ = nil;                   // choices from the last print dialog
};

// ---- menubar.mm
class MenuBar {
public:
    static MenuBar& get();
    void install();                                   // App, Window menus
    void update();                                    // the key window or one of its menus changed
    void modelChanged(HostWin w);
    void windowGone(HostWin w);
    void appNameChanged();
    u16 trackPopup(HostWin owner, const std::shared_ptr<MenuModel>& m, NSPoint at);
    void close(const std::shared_ptr<MenuModel>& m);  // null: what is open in the menu bar
    // Shows a panel when no pop-up menu is open. This runs inside the event loop of the menu, which only comes back
    // when its menu is gone: a panel started from here would stand under a menu that cannot close.
    void withoutPopup(const std::function<void()>& panel);
    std::string describe();                           // text dump for the self test
private:
    void rebuild();
    void cancel(NSMenu* popup);
    HostWin shown_ = 0;
    bool shownEnabled_ = true;
    std::shared_ptr<MenuModel> shownModel_;
    std::vector<std::pair<std::shared_ptr<MenuModel>, NSMenu*>> popups_;     // open now
    std::vector<std::function<void()>> waiting_;      // panels, until popups_ is empty
    friend struct MenuBarAccess;
};

// Visible windows of this app, front to back. NSApp.orderedWindows leaves out panels.
NSArray<NSWindow*>* windowsInFront();
struct PresentStats { std::atomic<u64> flushes{0}, pixels{0}, micros{0}; std::atomic<double> first{0}; };   // first: seconds since 1970
extern PresentStats g_present;                        // cost of bringing surfaces to the screen, for the self test
NSPasteboard* clipboardBoard();                       // the general pasteboard; a private one in tests

// ---- cursors.mm
NSCursor* cursorFor(const HostCursor& c);

// ---- appdelegate.mm
void showSettingsWindow();
void showAboutPanel();
void macReleaseModifiers();

// ---- helpers
inline NSString* ns(const std::string& s) { NSString* r = [NSString stringWithUTF8String:s.c_str()]; return r ? r : @""; }
inline std::string utf8(NSString* s) { const char* c = s.UTF8String; return c ? c : ""; }
NSImage* imageFrom(const HostImage& img, bool pixelated = true);   // 1 image pixel = 1 point

// Where a window goes so that its title bar can be reached: below the menu bar of the screen it is on, or on the
// first screen when its own one is gone. There it also gets smaller if it may be resized.
struct ScreenArea { Rect full, visible; };
Rect reachable(Rect want, int caption, bool resizable, const std::vector<ScreenArea>& screens);
// Shows the title of a small window in smaller type when it does not fit beside the buttons.
void fitTitle(MacWin& w);

// Many titles name a document without its folder. This matches them with the files the user opened lately.
void recognizeDocument(MacWin& w);
// Replaces the DOS name of the window's document by its real file name, for titles and messages.
NSString* withFileName(const MacWin& w, NSString* text);
// The same for every document the user opened lately: messages also mention files that failed to open.
NSString* withRecentNames(NSString* text);

// All events to the guest go through here; the self test listens in instead of running a guest.
void postEvent(InputEvent e);
std::shared_ptr<MenuModel> askMenu(HostWin w, HMENU16 menu, int position, bool inBar);
struct TestTap {
    std::function<void(InputEvent&)> event;
    std::function<std::shared_ptr<MenuModel>(HMENU16)> menu;
};
extern TestTap* g_tap;                                // null outside the self test
// Tests run with g_unseen: windows are transparent and let clicks through, the app is never activated, and
// the taps answer panels instead of showing them. The user's pointer, clipboard and speakers stay untouched.
extern bool g_unseen;
struct TestDesk {
    __weak NSWindow* key = nil;                       // stands in for the key window, which an inactive app has not
    std::atomic<int> x{-1}, y{-1};                    // the pointer, guest screen coordinates
    std::function<NSModalResponse(NSAlert*)> alert;
    std::function<NSModalResponse(NSSavePanel*)> filePanel;   // may change the panel's answer through testFiles
    std::vector<std::string> testFiles;               // what the "user" picked in the file panel
    std::function<u16(NSMenu*)> popup;                // the command chosen from a pop-up menu
    std::atomic<bool> popupClosed{false};             // by the program, while popup runs
};
extern TestDesk g_desk;
void testMakeKey(NSWindow* w);                        // focus change with the notifications AppKit would send
void testWindowLeft(NSWindow* w);                     // w was closed or ordered out: the focus moves on
inline CGFloat shownAlpha() { return g_unseen ? 0 : 1; }

// Runs body on the main thread while the guest baton is released (modal panels).
void runModalService(const std::function<void()>& body, const sched::Serve& serve = {}, const std::function<void()>& cancel = {});

