#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

#include "common/log.h"
#include "platform/headless/headless.h"
#include "platform/keymap.h"

namespace headless {

struct HWin {
    HostWin id = 0;
    HostWindowDesc desc;
    std::shared_ptr<Surface> surface;
    std::shared_ptr<MenuModel> menu;
    std::string documentPath;
    bool visible = false, minimized = false, maximized = false, enabled = true;
};
using HWinRef = std::shared_ptr<HWin>;

struct Popup {                         // a pop-up menu waiting for the script
    HostWin owner = 0;
    std::shared_ptr<MenuModel> model;
    Point at;
    u16 result = 0;
    std::function<void()> finish;
    std::shared_ptr<Popup> below;      // one that was open already
};

class HeadlessPlatform final : public Platform {
public:
    explicit HeadlessPlatform(const Options& o);
    const char* name() const override { return "headless"; }
    void screenSize(int& w, int& h) override { w = opt.width; h = opt.height; }
    Rect workArea() override { return {0, kMenuBar, opt.width, opt.height}; }
    int scale() override { return opt.scale; }
    int captionHeight() override { return kCaption; }

    HostWin createWindow(const HostWindowDesc& d, std::shared_ptr<Surface> s) override;
    void destroyWindow(HostWin w) override;
    void updateWindow(HostWin w, const HostWindowDesc& d, std::shared_ptr<Surface> s) override;
    void showWindow(HostWin w, bool show, bool activate, bool minimized, bool maximized) override;
    void raise(HostWin w, HostWin insertAfter) override;
    void activate(HostWin w) override;
    void enable(HostWin w, bool enabled) override;
    void present(HostWin w, Rect dirtyPoints) override;
    void setWindowIcon(HostWin, const HostImage&) override {}
    void setDocumentPath(HostWin w, const std::string& hostPath) override;
    void setMenu(HostWin w, std::shared_ptr<MenuModel> m) override;
    u16 trackPopup(HostWin owner, std::shared_ptr<MenuModel> m, int x, int y, bool rightButton, const sched::Serve& serve) override;
    void closeMenu(std::shared_ptr<MenuModel> m) override;
    bool answerPopup(u16 id);                      // the user chooses from the pop-up menu, or presses Esc: 0

    void setCapture(HostWin w) override;
    void setCursor(const HostCursor& c) override;
    Point cursorPos() override;
    void warpCursor(Point p) override;
    bool keyDown(u8 vk) override { return keys[vk] != 0; }

    void beep(u16 mbType) override;
    bool messageBox(MessageBoxReq& r) override;
    bool fileDialog(FileDialogReq& r) override;
    bool colorDialog(ColorDialogReq& r) override;
    bool fontDialog(FontDialogReq& r) override;
    bool printDialog(PrintDialogReq& r) override;
    void submitPrintJob(const std::string& pdfPath, const std::string& title, int copies, bool interactive) override;
    void setClipboard(const ClipboardData& d) override;
    ClipboardData getClipboard() override;
    u32 clipboardSerial() override { return clipSerial; }
    bool openExternal(const std::string& hostPathOrUrl) override;
    void setAppIdentity(const std::string& appName, const HostImage& icon) override;
    void appCrashed(const std::string& appName, const std::string& details) override;

    static constexpr int kMenuBar = 24, kCaption = 32;

    // Everything below is shared between the guest and the script thread; hold mu.
    HWinRef find(HostWin w) const;
    HWinRef topWindow() const;                     // active window, else the topmost visible one
    HWinRef windowAt(Point p) const;
    HWinRef menuOwner(bool* enabled = nullptr) const;   // whose menu the menu bar shows
    void raiseLocked(HostWin w, HostWin after);
    void out(const char* tag, const std::string& line);  // stdout log, also kept for expect-log
    std::optional<std::string> takeAnswer();

    Options opt;
    mutable std::mutex mu;
    std::vector<HWinRef> z;                        // topmost first
    HostWin nextId = 1, active = 0, capture = 0;
    std::chrono::steady_clock::time_point activeLost{};
    bool activePending = false;                    // the active window vanished; choose another soon
    Point cursor{640, 400};
    HostCursor cursorShape;
    std::deque<std::string> answers;
    std::vector<std::string> log;
    size_t logSeen = 0;
    std::shared_ptr<Popup> popup;
    ClipboardData clip;
    std::string appName = "MacWin3";
    HostImage appIcon;
    bool emulateDialogs = false, scripted = false, crashed = false;
    int printed = 0;

    std::atomic<u8> keys[256] = {};
    std::atomic<u32> clipSerial{1};
    std::atomic<u64> activity{0};
};
extern HeadlessPlatform* g_headless;

// compose.mm: the virtual screen (or one window with its title bar) as a PNG.
bool writeScreenshot(const std::string& path, HostWin only);
u32 pixelAt(Point p);

// "File name\nline" -> one line for the log
std::string oneLine(const std::string& s);
std::string itemKey(const std::string& s);         // normalised menu item text for comparisons

}  // namespace headless
