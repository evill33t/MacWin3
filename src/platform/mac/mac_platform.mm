// Platform methods called by the guest and the window bookkeeping behind them.
#include "platform/mac/mac_internal.h"
#include "platform/mainwait.h"

#include <algorithm>
#include <deque>
#include <cmath>

#include "kernel/module.h"
#include "platform/mac/imaging.h"
#include "platform/mac/mac_app.h"
#include "platform/mainqueue.h"

MacPlatform* g_mac = nullptr;

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::microseconds;

static std::atomic<int> g_primaryHeight{800};

// How long the guest must have stopped drawing before a window is refreshed, and the longest a steady
// stream of drawing may hold a refresh back. Together they hide the erase/redraw steps of WM_PAINT.
static constexpr auto kQuiet = milliseconds(7);           // for programs that never rest
static constexpr auto kMaxDelay = milliseconds(14);

TestTap* g_tap = nullptr;
bool g_unseen = false;
TestDesk g_desk;

void postEvent(InputEvent e) {
    if (g_mac && e.type != InputEvent::MouseMove) g_mac->mUserActed();
    if (g_tap) g_tap->event(e);
    else hostevents::post(std::move(e));
}
std::shared_ptr<MenuModel> askMenu(HostWin w, HMENU16 menu, int position, bool inBar) {
    g_mac->mUserActed();
    return g_tap ? g_tap->menu(menu) : hostevents::menuWillOpen(w, menu, position, inBar);
}

NSImage* imageFrom(const HostImage& img, bool pixelated) {
    if (!img) return nil;
    NSSize pt = NSMakeSize(img.w, img.h);
    CGImageRef cg = imaging::createCGImage(pixelated ? imaging::scaleNearest(img, 2) : img);
    if (!cg) return nil;
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
    CGImageRelease(cg);
    rep.size = pt;
    NSImage* out = [[NSImage alloc] initWithSize:pt];
    [out addRepresentation:rep];
    return out;
}

NSArray<NSWindow*>* windowsInFront() {
    NSMutableArray* v = [NSMutableArray array];
    for (NSNumber* n in [NSWindow windowNumbersWithOptions:0])
        if (NSWindow* w = [NSApp windowWithWindowNumber:n.integerValue]) [v addObject:w];
    return v;
}

void runModalService(const std::function<void()>& body, const sched::Serve& serve, const std::function<void()>& cancel) {
    auto show = [&] {
        @autoreleasepool {
            ++g_mac->modalServices;
            g_mac->mReleaseKeys();
            body();
            --g_mac->modalServices;
            g_mac->mRefreshCursor();
            // The focus came back while the panel was closing; tell the guest if it does not know yet.
            if (MacWin* k = g_mac->mKeyWin()) g_mac->mKeyWindowChanged(k);
        }
    };
    if (!sched::cur()) { mainexec::run(show); return; }
    sched::awaitHost([&](std::function<void()> finish) {
        const std::function<void()> panel = [&show, finish = std::move(finish)] {
            struct Done { const std::function<void()>& f; ~Done() { f(); } } done{finish};   // also after an exception
            show();
        };
        if (cancel) mainexec::post(panel);                                                   // a pop-up menu itself
        else mainexec::post([panel] { MenuBar::get().withoutPopup(panel); });
    }, serve, cancel);
}

// ---- coordinates ---------------------------------------------------------------------------------
Rect MacPlatform::toGuest(NSRect r) {
    int left = int(std::lround(r.origin.x)), bottom = g_primaryHeight - int(std::lround(r.origin.y));
    return {left, bottom - int(std::lround(r.size.height)), left + int(std::lround(r.size.width)), bottom};
}
NSRect MacPlatform::toCocoa(const Rect& r) {
    return NSMakeRect(r.left, g_primaryHeight - r.bottom, r.w(), r.h());
}
Point MacPlatform::toGuestPoint(NSPoint p) { return {int(std::floor(p.x)), int(std::floor(g_primaryHeight - p.y))}; }
NSPoint MacPlatform::toCocoaPoint(Point p) { return NSMakePoint(p.x, g_primaryHeight - p.y); }

Rect MacPlatform::mGuestFrame(MacWin& w) {
    // Derived from the content so that it also holds in full screen, where the title bar is hidden.
    NSRect content = [w.win convertRectToScreen:[w.win.contentView convertRect:w.win.contentView.bounds toView:nil]];
    Rect r = toGuest(content);
    if (w.desc.hasCaption) r.top -= caption_;
    return r;
}

// ---- construction --------------------------------------------------------------------------------
static CFRunLoopSourceRef g_source;

MacPlatform::MacPlatform(int forcedScale) {
    g_mac = this;
    [MWApplication sharedApplication];

    CFRunLoopSourceContext ctx = {};
    ctx.perform = [](void*) { @autoreleasepool { mainqueue::pump(); } };
    g_source = CFRunLoopSourceCreate(nullptr, 0, &ctx);
    for (NSRunLoopMode mode in @[ (__bridge NSString*)kCFRunLoopCommonModes, NSModalPanelRunLoopMode, NSEventTrackingRunLoopMode ])
        CFRunLoopAddSource(CFRunLoopGetMain(), g_source, (__bridge CFStringRef)mode);
    mainqueue::install([] {
        CFRunLoopSourceSignal(g_source);
        CFRunLoopWakeUp(CFRunLoopGetMain());
    });

    CFRunLoopTimerContext tc = {};
    mFlushTimer_ = CFRunLoopTimerCreate(nullptr, CFAbsoluteTimeGetCurrent() + 1e9, 1e9, 0, 0,
                                        [](CFRunLoopTimerRef, void*) { @autoreleasepool { g_mac->mFlushDue(); } }, &tc);
    for (NSRunLoopMode mode in @[ (__bridge NSString*)kCFRunLoopCommonModes, NSModalPanelRunLoopMode, NSEventTrackingRunLoopMode ])
        CFRunLoopAddTimer(CFRunLoopGetMain(), mFlushTimer_, (__bridge CFStringRef)mode);

    NSRect f = [NSWindow frameRectForContentRect:NSMakeRect(0, 0, 200, 200) styleMask:NSWindowStyleMaskTitled];
    caption_ = int(std::lround(f.size.height - 200));
    scale_ = 1;
    for (NSScreen* s in NSScreen.screens) scale_ = std::max(scale_, int(std::ceil(s.backingScaleFactor)));
    if (NSScreen.screens.count == 0) scale_ = 2;
    if (forcedScale) scale_ = forcedScale;
    scale_ = std::clamp(scale_, 1, 2);
    mScreensChanged();
    mCursor_ = NSCursor.arrowCursor;
    clipSerial_ = u32(clipboardBoard().changeCount);
}

void MacPlatform::mScreensChanged() {
    NSArray<NSScreen*>* screens = NSScreen.screens;
    if (!screens.count) return;
    NSScreen* main = screens[0];
    g_primaryHeight = int(std::lround(main.frame.size.height));
    screenW_ = int(std::lround(main.frame.size.width));
    screenH_ = g_primaryHeight.load();
    {
        std::lock_guard<std::mutex> lk(areaMu_);
        workArea_ = toGuest(main.visibleFrame);
    }
    mMakeRoom();
}

void MacPlatform::screenSize(int& w, int& h) { w = screenW_; h = screenH_; }
Rect MacPlatform::workArea() { std::lock_guard<std::mutex> lk(areaMu_); return workArea_; }

MacWinRef MacPlatform::find(HostWin w) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = wins_.find(w);
    return it == wins_.end() ? nullptr : it->second;
}
std::vector<MacWinRef> MacPlatform::allWindows() {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<MacWinRef> v;
    for (auto& [id, w] : wins_) v.push_back(w);
    return v;
}

std::string MacPlatform::appName() { std::lock_guard<std::mutex> lk(mu_); return appName_.empty() ? "MacWin3" : appName_; }
HostImage MacPlatform::appIcon() { std::lock_guard<std::mutex> lk(mu_); return appIcon_; }

// ---- windows, guest side -------------------------------------------------------------------------
HostWin MacPlatform::createWindow(const HostWindowDesc& d, std::shared_ptr<Surface> s) {
    auto w = std::make_shared<MacWin>();
    w->desc = d;
    w->surface = std::move(s);
    w->acked = d.frame;
    {
        std::lock_guard<std::mutex> lk(mu_);
        w->id = nextId_++;
        wins_[w->id] = w;
    }
    mainexec::post([this, w] { mRealize(w); });
    return w->id;
}

void MacPlatform::destroyWindow(HostWin id) {
    MacWinRef w = find(id);
    if (!w) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        wins_.erase(id);
    }
    if (capture_ == id) setCapture(0);
    mainexec::post([this, w] { mDestroy(w); });
}

void MacPlatform::updateWindow(HostWin id, const HostWindowDesc& d, std::shared_ptr<Surface> s) {
    MacWinRef w = find(id);
    if (!w) return;
    if (s) drawing_ = true;
    {
        // The guest pushes its idea of the frame with every title or style change. While the user drags
        // the window that idea is older than reality, so only frames the guest really changed count.
        std::lock_guard<std::mutex> lk(w->mu);
        bool changed = !(d.frame == w->acked);
        if (changed) {
            auto it = std::find(w->reported.begin(), w->reported.end(), d.frame);
            if (it != w->reported.end()) {
                w->reported.erase(w->reported.begin(), it + 1);
                changed = false;
            } else {
                w->reported.clear();
            }
            w->acked = d.frame;
        }
        w->nextDesc = d;
        w->nextSurface = std::move(s);
        w->nextAppliesFrame |= changed;
        if (w->updateQueued) return;
        w->updateQueued = true;
    }
    mainexec::post([this, w] {
        HostWindowDesc nd;
        std::shared_ptr<Surface> ns;
        bool frame;
        {
            std::lock_guard<std::mutex> lk(w->mu);
            nd = w->nextDesc;
            ns = std::move(w->nextSurface);
            frame = w->nextAppliesFrame;
            w->updateQueued = w->nextAppliesFrame = false;
        }
        if (!w->destroyed) mApplyDesc(*w, nd, ns, frame);
    });
}

void MacPlatform::showWindow(HostWin id, bool show, bool activate, bool minimized, bool maximized) {
    if (MacWinRef w = find(id)) mainexec::post([=, this] { if (!w->destroyed) mShow(*w, show, activate, minimized, maximized); });
}

void MacPlatform::raise(HostWin id, HostWin after) {
    MacWinRef w = find(id), a = after ? find(after) : nullptr;
    if (!w) return;
    mainexec::post([=, this] {
        if (w->destroyed || !w->win.isVisible) return;
        bool guard = mActivatingForGuest_;
        mActivatingForGuest_ = true;
        // An attached child is ordered by its parent; detaching first makes the new order stick.
        NSWindow* parent = w->win.parentWindow;
        if (parent) [parent removeChildWindow:w->win];
        if (a && !a->destroyed && a->win.isVisible) [w->win orderWindow:NSWindowBelow relativeTo:a->win.windowNumber];
        else if (NSApp.isActive) [w->win orderFront:nil];
        else if (NSWindow* key = windowsInFront().firstObject; key && key != w->win) [w->win orderWindow:NSWindowAbove relativeTo:key.windowNumber];
        w->attachedTo = 0;
        mAttachToOwner(*w);
        mActivatingForGuest_ = guard;
    });
}

void MacPlatform::activate(HostWin id) {
    MacWinRef w = find(id);
    if (!w) return;
    mainexec::post([=, this] {
        if (w->destroyed) return;
        w->win.allowKey = YES;
        [w->view applyShape];
        mActive_ = id;
        if (!w->win.isVisible || w->win.isMiniaturized) return;   // showWindow(activate) follows
        bool guard = mActivatingForGuest_;
        mActivatingForGuest_ = true;
        if (!w->win.isKeyWindow) [w->win makeKeyAndOrderFront:nil];
        mActivatingForGuest_ = guard;
        MenuBar::get().update();
    });
}

void MacPlatform::enable(HostWin id, bool on) {
    MacWinRef w = find(id);
    if (!w) return;
    mainexec::post([w, on] {
        if (w->destroyed || w->enabled == on) return;
        w->enabled = on;
        [w->win standardWindowButton:NSWindowCloseButton].enabled = on && w->desc.closable;
        MenuBar::get().update();
    });
}

void MacPlatform::settled() {
    if (drawing_.exchange(false)) mainexecWake();       // a live resize may be waiting for this
}

void MacPlatform::present(HostWin id, Rect dirty) {
    drawing_ = true;
    MacWinRef w = find(id);
    if (!w || dirty.empty()) return;
    {
        std::lock_guard<std::mutex> lk(w->mu);
        w->dirty = w->dirty.unite(dirty);
        auto now = Clock::now();
        w->lastDirty = now;
        if (w->flushQueued) {
            w->firstDirty = std::min(w->firstDirty, now);
            return;
        }
        w->flushQueued = true;
        w->firstDirty = now;
    }
    mainexec::post([this, w] { if (!w->destroyed) mQueueFlush(); });
}

void MacPlatform::setWindowIcon(HostWin id, const HostImage& img) {
    // Mac title bars show no program icon. The first main window's icon stands in for the Dock tile when
    // the program was started without an identity.
    MacWinRef w = find(id);
    if (!w || !img || w->desc.owner || w->desc.dialog || appIcon()) return;
    setAppIdentity(appName(), img);
}

void MacPlatform::setDocumentPath(HostWin id, const std::string& path) {
    MacWinRef w = find(id);
    if (!w) return;
    std::string dos = path.empty() ? "" : text::toUtf8(vfs::toDos(path));
    mainexec::post([w, path, dos] {
        if (w->destroyed) return;
        BOOL there = !path.empty() && [NSFileManager.defaultManager fileExistsAtPath:ns(path)];
        w->docDos = there && !dos.empty() ? ns(dos) : nil;
        w->docName = w->docDos ? ns(path).lastPathComponent : nil;
        w->docGuessed = false;
        w->win.representedURL = there ? [NSURL fileURLWithPath:ns(path)] : nil;
        recognizeDocument(*w);
        w->win.title = withFileName(*w, ns(w->desc.title));   // setting a URL replaces the title
        fitTitle(*w);
    });
}

// Whole names only: A.TXT must not match inside of DATA.TXT.
static NSRegularExpression* nameInText(NSString* dos) {
    NSString* p = [NSString stringWithFormat:@"(?<![\\w~.\\\\:-])%@(?![\\w~\\\\-]|\\.\\w)", [NSRegularExpression escapedPatternForString:dos]];
    return [NSRegularExpression regularExpressionWithPattern:p options:NSRegularExpressionCaseInsensitive error:nil];
}
static NSString* leafOf(NSString* dos) { return [dos componentsSeparatedByString:@"\\"].lastObject; }

struct RecentDocument { std::string path; NSString* dos; };
static std::deque<RecentDocument> g_recent;           // main thread, latest first

void macapp::noteDocument(const std::string& path) {
    std::string dos = text::toUtf8(vfs::toDos(path));
    if (dos.empty()) return;
    mainexec::post([path, dos] {
        std::erase_if(g_recent, [&](const RecentDocument& r) { return r.path == path; });
        g_recent.push_front({path, ns(dos)});
        if (g_recent.size() > 64) g_recent.pop_back();
    });
}

void recognizeDocument(MacWin& w) {
    if (!w.win || !w.desc.hasCaption || w.desc.dialog || (w.docDos && !w.docGuessed)) return;
    NSString* title = ns(w.desc.title);
    const RecentDocument* found = nullptr;
    for (const RecentDocument& r : g_recent)
        for (NSString* name in @[ r.dos, leafOf(r.dos) ])
            if (!found && [nameInText(name) numberOfMatchesInString:title options:0 range:NSMakeRange(0, title.length)] &&
                [NSFileManager.defaultManager fileExistsAtPath:ns(r.path)]) found = &r;
    if (!found && !w.docGuessed) return;
    w.docGuessed = found != nullptr;
    w.docDos = found ? found->dos : nil;
    w.docName = found ? ns(found->path).lastPathComponent : nil;
    w.win.representedURL = found ? [NSURL fileURLWithPath:ns(found->path)] : nil;
}

static NSString* replaceName(NSString* text, NSString* dos, NSString* name) {
    return [nameInText(dos) stringByReplacingMatchesInString:text options:0 range:NSMakeRange(0, text.length)
                                                withTemplate:[NSRegularExpression escapedTemplateForString:name]];
}
NSString* withFileName(const MacWin& w, NSString* text) {
    if (!w.docDos || !w.docName) return text;
    return replaceName(replaceName(text, w.docDos, w.docName), leafOf(w.docDos), w.docName);
}
NSString* withRecentNames(NSString* text) {
    for (const RecentDocument& r : g_recent) {
        NSString* leaf = leafOf(r.dos);
        text = replaceName(text, r.dos, ns(r.path).lastPathComponent);
        if ([leaf containsString:@"~"]) text = replaceName(text, leaf, ns(r.path).lastPathComponent);   // plain names may mean another file
    }
    return text;
}

void MacPlatform::setMenu(HostWin id, std::shared_ptr<MenuModel> m) {
    MacWinRef w = find(id);
    if (!w) return;
    mainexec::post([w, m] {
        if (w->destroyed) return;
        w->menu = m;
        MenuBar::get().modelChanged(w->id);
    });
}

u16 MacPlatform::trackPopup(HostWin owner, std::shared_ptr<MenuModel> m, int x, int y, bool, const sched::Serve& serve) {
    if (!m || m->items.empty()) return 0;
    u16 id = 0;
    runModalService([&] { id = MenuBar::get().trackPopup(owner, m, toCocoaPoint({x, y})); }, serve, [&] { closeMenu(m); });
    return id;
}
// Posted, not waited for: the menu that is being tracked runs what is posted, and has been posted itself before.
void MacPlatform::closeMenu(std::shared_ptr<MenuModel> m) { mainexec::post([m] { MenuBar::get().close(m); }); }

// ---- windows, main thread ------------------------------------------------------------------------
static NSWindowStyleMask maskFor(const HostWindowDesc& d, bool panel) {
    NSWindowStyleMask m = NSWindowStyleMaskBorderless;
    if (d.hasCaption) {
        m = NSWindowStyleMaskTitled;
        if (d.closable) m |= NSWindowStyleMaskClosable;
        if (d.minimizable) m |= NSWindowStyleMaskMiniaturizable;
    } else if (panel) {
        m |= NSWindowStyleMaskNonactivatingPanel;
    }
    if (d.resizable) m |= NSWindowStyleMaskResizable;
    return m;
}

void MacPlatform::mRealize(const MacWinRef& ref) {
    if (ref->destroyed) return;
    MacWin& w = *ref;
    const HostWindowDesc& d = w.desc;
    bool panel = (d.popup && !d.hasCaption) || d.toolWindow;
    NSRect frame = NSMakeRect(0, 0, std::max(1, d.frame.w()), std::max(1, d.frame.h()));
    NSWindowStyleMask mask = maskFor(d, panel);
    NSRect content = [NSWindow contentRectForFrameRect:frame styleMask:mask];
    if (panel) {
        MWPanel* p = [[MWPanel alloc] initWithContentRect:content styleMask:mask backing:NSBackingStoreBuffered defer:YES];
        p.floatingPanel = NO;
        p.hidesOnDeactivate = NO;
        p.becomesKeyOnlyIfNeeded = NO;
        p.worksWhenModal = NO;
        p.delegate = p;
        w.win = p;
    } else {
        MWWindow* p = [[MWWindow alloc] initWithContentRect:content styleMask:mask backing:NSBackingStoreBuffered defer:YES];
        p.delegate = p;
        w.win = p;
    }
    NSWindow<MWHostWindow>* win = w.win;
    win.mw = &w;
    win.allowKey = !(d.popup && d.owner);
    win.releasedWhenClosed = NO;
    win.restorable = NO;
    win.acceptsMouseMovedEvents = YES;
    win.tabbingMode = NSWindowTabbingModeDisallowed;
    win.animationBehavior = d.hasCaption && !g_unseen ? NSWindowAnimationBehaviorDefault : NSWindowAnimationBehaviorNone;
    // From the start, not when it is shown: a program may have painted its window before that.
    if (g_unseen) {
        win.alphaValue = 0;
        win.ignoresMouseEvents = YES;
    }
    win.contentMinSize = NSMakeSize(96, 0);
    win.colorSpace = nil;
    w.view = [[MWContentView alloc] initWithFrame:NSMakeRect(0, 0, content.size.width, content.size.height)];
    w.view.mw = &w;
    win.contentView = w.view;
    win.initialFirstResponder = w.view;
    [win makeFirstResponder:w.view];
    std::shared_ptr<Surface> s = w.surface;
    HostWindowDesc copy = d;
    w.desc.hasCaption = !d.hasCaption;   // force the first mApplyDesc to set everything
    w.surface = nullptr;
    mApplyDesc(w, copy, s, true);
}

void fitTitle(MacWin& w) {
    NSWindow* win = w.win;
    if (!win || !w.desc.hasCaption) return;
    NSString* title = win.title;
    CGFloat left = 8;
    for (NSWindowButton b : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton})
        if (NSButton* n = [win standardWindowButton:b]; n && !n.hidden) left = std::max(left, NSMaxX([n convertRect:n.bounds toView:nil]));
    const CGFloat gap = 15, edge = 10, room = win.frame.size.width - left - gap - edge;
    const bool fits = [title sizeWithAttributes:@{NSFontAttributeName : [NSFont titleBarFontOfSize:0]}].width <= room;
    if (fits) {
        if (!w.smallTitle) return;
        [w.smallTitle removeFromParentViewController];
        w.smallTitle = nil;
        win.titleVisibility = NSWindowTitleVisible;
        return;
    }
    NSTextField* label;
    if (!w.smallTitle) {
        label = [NSTextField labelWithString:@""];
        label.lineBreakMode = NSLineBreakByTruncatingTail;
        label.allowsDefaultTighteningForTruncation = YES;
        label.translatesAutoresizingMaskIntoConstraints = NO;
        [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSView* v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, room, 16)];
        [v addSubview:label];
        [NSLayoutConstraint activateConstraints:@[
            [label.centerYAnchor constraintEqualToAnchor:v.centerYAnchor], [label.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:gap - 10],
            [label.trailingAnchor constraintLessThanOrEqualToAnchor:v.trailingAnchor],
        ]];
        w.smallTitle = [NSTitlebarAccessoryViewController new];
        w.smallTitle.layoutAttribute = NSLayoutAttributeLeft;
        w.smallTitle.view = v;
        win.titleVisibility = NSWindowTitleHidden;
        [win addTitlebarAccessoryViewController:w.smallTitle];
    }
    label = (NSTextField*)w.smallTitle.view.subviews.firstObject;
    [w.smallTitle.view setFrameSize:NSMakeSize(std::max(1.0, win.frame.size.width - left - edge), w.smallTitle.view.frame.size.height)];
    label.stringValue = title;
    label.toolTip = title;
    label.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize weight:NSFontWeightSemibold];
    label.textColor = win.isKeyWindow || win.isMainWindow ? NSColor.labelColor : NSColor.tertiaryLabelColor;
}

void MacPlatform::mApplyDesc(MacWin& w, const HostWindowDesc& d, std::shared_ptr<Surface> s, bool applyFrame) {
    NSWindow<MWHostWindow>* win = w.win;
    const HostWindowDesc old = w.desc;
    w.desc = d;
    if (!w.fullScreen) {
        NSWindowStyleMask mask = maskFor(d, [win isKindOfClass:NSPanel.class]);
        if (win.styleMask != mask) {
            // Changing the mask keeps the frame but AppKit drops the first responder.
            w.applyingFrame = true;
            NSRect keep = win.frame;
            win.styleMask = mask;
            [win setFrame:keep display:NO];
            w.applyingFrame = false;
            [win makeFirstResponder:w.view];
        }
    }
    if (d.hasCaption != old.hasCaption || d.dialog != old.dialog || d.maximizable != old.maximizable || d.closable != old.closable ||
        d.minimizable != old.minimizable || d.resizable != old.resizable || d.topmost != old.topmost || d.shadow != old.shadow) {
        if (d.hasCaption) {
            bool any = d.closable || d.minimizable || d.maximizable;
            bool compact = d.dialog || d.toolWindow || !(d.minimizable || d.maximizable);
            NSButton* close = [win standardWindowButton:NSWindowCloseButton];
            NSButton* mini = [win standardWindowButton:NSWindowMiniaturizeButton];
            NSButton* zoom = [win standardWindowButton:NSWindowZoomButton];
            close.hidden = !any;
            mini.hidden = !any || (compact && !d.minimizable);
            // A small window has no room for a zoom button that never works.
            zoom.hidden = !any || (!d.maximizable && (compact || d.frame.w() < 260));
            close.enabled = d.closable && w.enabled;
            zoom.enabled = d.maximizable;
            win.titlebarSeparatorStyle = d.dialog ? NSTitlebarSeparatorStyleNone : NSTitlebarSeparatorStyleLine;
        }
        NSWindowCollectionBehavior cb = NSWindowCollectionBehaviorManaged;
        if (d.hasCaption && d.resizable && d.maximizable && !d.owner) cb |= NSWindowCollectionBehaviorFullScreenPrimary;
        else cb |= NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorFullScreenNone;
        if ((cb & NSWindowCollectionBehaviorFullScreenNone) && (cb & NSWindowCollectionBehaviorFullScreenAuxiliary))
            cb &= ~NSWindowCollectionBehaviorFullScreenNone;
        win.collectionBehavior = cb;
        win.hasShadow = d.shadow;
        win.level = d.topmost ? (d.popup ? NSPopUpMenuWindowLevel : NSFloatingWindowLevel) : NSNormalWindowLevel;
        win.excludedFromWindowsMenu = !d.hasCaption || d.owner != 0;
        [w.view applyShape];
    }
    recognizeDocument(w);
    NSString* title = withFileName(w, ns(d.title));
    if (![win.title isEqualToString:title]) win.title = title;
    if (s && s != w.surface) {
        w.surface = std::move(s);
        [w.view surfaceChanged];
    }
    if (applyFrame) mSetFrame(w, d.frame);
    fitTitle(w);
}

Rect reachable(Rect want, int caption, bool resizable, const std::vector<ScreenArea>& screens) {
    if (screens.empty()) return want;
    const Rect title{want.left, want.top, want.right, want.top + caption};
    const ScreenArea* on = nullptr;
    for (const ScreenArea& s : screens)
        if (title.intersect(s.full).w() >= std::min(40, want.w())) { on = &s; if (title.intersect(s.visible).w() > 0) break; }
    if (on) return want.top < on->visible.top ? want.offset(0, on->visible.top - want.top) : want;
    const Rect& v = screens[0].visible;
    if (resizable) {
        want.right = want.left + std::min(want.w(), v.w());
        want.bottom = want.top + std::min(want.h(), v.h());
    }
    const int x = std::clamp(want.left, v.left, std::max(v.left, v.right - want.w())), y = std::clamp(want.top, v.top, std::max(v.top, v.bottom - want.h()));
    return want.offset(x - want.left, y - want.top);
}

void MacPlatform::mSetFrame(MacWin& w, Rect g) {
    if (w.fullScreen) return;
    if (w.liveResizing) { w.frameAfterResize = g; return; }
    if (g.w() < 1) g.right = g.left + 1;
    if (g.h() < 1) g.bottom = g.top + 1;
    Rect want = g;
    // The self test keeps its windows far away from every screen.
    if (w.desc.hasCaption && !w.win.isMiniaturized && w.wantVisible && !(g_unseen && g_tap)) {
        std::vector<ScreenArea> screens;
        for (NSScreen* s in NSScreen.screens) screens.push_back({toGuest(s.frame), toGuest(s.visibleFrame)});
        want = reachable(want, caption_, w.desc.resizable, screens);
    }
    w.applyingFrame = true;
    [w.win setFrame:toCocoa(want) display:NO];
    w.applyingFrame = false;
    mMakeRoom();
    Rect now = mGuestFrame(w);
    if (!(now == g)) mReportFrame(w, now.w() != g.w() || now.h() != g.h());
}

// Games and screen savers cover the whole screen with a window without a title bar. The menu bar and the Dock make
// room for it; they come back at the edge of the screen, so the program can always be left the Mac way.
void MacPlatform::mMakeRoom() {
    bool covered = false;
    int sw = 0, sh = 0;
    screenSize(sw, sh);
    for (const MacWinRef& w : allWindows()) {
        if (w->fullScreen) return;                       // macOS is in charge of the menu bar then
        if (w->destroyed || !w->win || !w->wantVisible || w->minimized || w->desc.hasCaption) continue;
        const Rect g = mGuestFrame(*w);
        covered |= g.left <= 0 && g.top <= 0 && g.right >= sw && g.bottom >= sh;
        for (NSScreen* s in NSScreen.screens) covered |= bool(NSContainsRect(w->win.frame, s.frame));
    }
    if (covered == madeRoom_) return;
    madeRoom_ = covered;
    if (!g_unseen)
        NSApp.presentationOptions = covered ? NSApplicationPresentationAutoHideMenuBar | NSApplicationPresentationAutoHideDock : NSApplicationPresentationDefault;
}

void MacPlatform::mReportFrame(MacWin& w, bool resized, bool byUser) {
    if (w.destroyed || w.win.isMiniaturized) return;
    Rect f = mGuestFrame(w);
    {
        std::lock_guard<std::mutex> lk(w.mu);
        if (w.reported.empty() ? f == w.acked : f == w.reported.back()) return;
        w.reported.push_back(f);
        if (w.reported.size() > 256) w.reported.erase(w.reported.begin());
    }
    // Just before the guest sees the event, note that from now on it knows this frame.
    InputEvent ack{};
    ack.type = InputEvent::Call;
    ack.win = w.id;
    std::weak_ptr<MacWin> weak = find(w.id);
    ack.call = [weak, f] {
        if (MacWinRef r = weak.lock()) {
            std::lock_guard<std::mutex> lk(r->mu);
            auto it = std::find(r->reported.begin(), r->reported.end(), f);
            if (it == r->reported.end()) return;
            r->reported.erase(r->reported.begin(), it + 1);
            r->acked = f;
        }
    };
    postEvent(std::move(ack));
    InputEvent e{};
    e.type = resized ? InputEvent::WindowResized : InputEvent::WindowMoved;
    e.win = w.id;
    e.flag = byUser && !w.fullScreen;
    e.frame = f;
    e.x = f.left;
    e.y = f.top;
    postEvent(std::move(e));
}

void MacPlatform::mAttachToOwner(MacWin& w) {
    if (!w.desc.owner || !w.wantVisible || w.minimized || w.attachedTo) return;
    MacWinRef o = find(w.desc.owner);
    if (!o || o->destroyed || !o->win.isVisible || o->win.isMiniaturized || o->win == w.win) return;
    for (NSWindow* p = o->win; p; p = p.parentWindow) if (p == w.win) return;   // no cycles
    [o->win addChildWindow:w.win ordered:NSWindowAbove];
    w.attachedTo = o->id;
}

void MacPlatform::mDetach(MacWin& w) {
    if (NSWindow* p = w.win.parentWindow) [p removeChildWindow:w.win];
    w.attachedTo = 0;
}

void MacPlatform::mShow(MacWin& w, bool show, bool activate, bool minimized, bool) {
    NSWindow<MWHostWindow>* win = w.win;
    bool guard = mActivatingForGuest_;
    mActivatingForGuest_ = true;
    if (!show) {
        w.wantVisible = w.minimized = false;
        for (NSWindow* c in [win.childWindows copy]) {
            [win removeChildWindow:c];
            if ([c conformsToProtocol:@protocol(MWHostWindow)] && ((NSWindow<MWHostWindow>*)c).mw) ((NSWindow<MWHostWindow>*)c).mw->attachedTo = 0;
        }
        mDetach(w);
        [win orderOut:nil];
        mActivatingForGuest_ = guard;
        mMakeRoom();
        mWindowGone(win);
        return;
    }
    bool first = !w.wantVisible;
    w.wantVisible = true;
    if (first && !w.fullScreen) mSetFrame(w, mGuestFrame(w));
    if (minimized) {
        if (!w.minimized) {
            w.minimized = true;
            if (!win.isMiniaturized) {
                mDetach(w);
                if (!win.isVisible) { win.alphaValue = shownAlpha(); [win orderBack:nil]; }
                if (!g_unseen) [win hostMiniaturize];     // a test must not put tiles into the Dock
            }
        }
        mActivatingForGuest_ = guard;
        mMakeRoom();
        return;
    }
    w.minimized = false;
    if (win.isMiniaturized) {
        [win deminiaturize:nil];
    }
    if (first && !win.isVisible && w.view.needsFirstPaint) {
        // Order the window in invisibly until the guest has painted it once (see -flush).
        win.alphaValue = 0;
        MacWinRef ref = find(w.id);
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (ref && !ref->destroyed && ref->win.alphaValue == 0) ref->win.alphaValue = shownAlpha();
        });
    }
    if (activate) {
        win.allowKey = YES;
        mActive_ = w.id;
        [win makeKeyAndOrderFront:nil];
        static bool activatedApp = false;
        if (!activatedApp && !NSApp.isActive && !g_unseen) [NSApp activateIgnoringOtherApps:YES];
        activatedApp = true;
    } else if (w.desc.popup || w.desc.owner) {
        [win orderFrontRegardless];
    } else if (first || !win.isVisible) {
        // Shown without activation: right behind the active window when there is one.
        NSWindow* key = NSApp.keyWindow;
        if (key && key != win) [win orderWindow:NSWindowBelow relativeTo:key.windowNumber];
        else [win orderFront:nil];
    }
    [w.view applyShape];
    mAttachToOwner(w);
    for (const MacWinRef& c : allWindows())
        if (c->desc.owner == w.id && c->wantVisible && !c->destroyed && c->win) mAttachToOwner(*c);
    mActivatingForGuest_ = guard;
    mMakeRoom();
    MenuBar::get().update();
}

void MacPlatform::mDestroy(const MacWinRef& ref) {
    MacWin& w = *ref;
    w.destroyed = true;
    NSWindow<MWHostWindow>* win = w.win;
    if (!win) return;
    bool guard = mActivatingForGuest_;
    mActivatingForGuest_ = true;
    if (win.attachedSheet) [win endSheet:win.attachedSheet returnCode:NSModalResponseAbort];
    for (NSWindow* c in [win.childWindows copy]) {
        [win removeChildWindow:c];
        if ([c conformsToProtocol:@protocol(MWHostWindow)] && ((NSWindow<MWHostWindow>*)c).mw) ((NSWindow<MWHostWindow>*)c).mw->attachedTo = 0;
    }
    mDetach(w);
    win.delegate = nil;
    [win orderOut:nil];
    win.mw = nullptr;
    w.view.mw = nullptr;
    [win close];
    w.win = nil;
    w.view = nil;
    if (mActive_ == w.id) mActive_ = 0;
    mActivatingForGuest_ = guard;
    MenuBar::get().windowGone(w.id);
    mMakeRoom();
    mWindowGone(win);
}

// A window left the screen because the guest wanted it. AppKit moved the focus on its own; give the
// guest a moment to choose a window itself before telling it about AppKit's choice.
void MacPlatform::mWindowGone(NSWindow*) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        if (MacWin* k = this->mKeyWin()) this->mKeyWindowChanged(k);
    });
    MenuBar::get().update();
}

MacWin* MacPlatform::mKeyWin() {
    NSWindow* k = NSApp.keyWindow;
    return [k conformsToProtocol:@protocol(MWHostWindow)] ? ((NSWindow<MWHostWindow>*)k).mw : nullptr;
}
MacWin* MacPlatform::mMainWin() {
    if (MacWin* k = mKeyWin()) return k;
    if (MacWinRef a = find(mActive_); a && !a->destroyed && a->win.isVisible) return a.get();
    for (NSWindow* n in windowsInFront())
        if ([n conformsToProtocol:@protocol(MWHostWindow)] && n.isVisible && ((NSWindow<MWHostWindow>*)n).mw) return ((NSWindow<MWHostWindow>*)n).mw;
    return nullptr;
}

MacWin* MacPlatform::mModalChildOf(MacWin& w) {
    MacWin* best = nullptr;
    for (const MacWinRef& c : allWindows()) {
        if (c.get() == &w || c->destroyed || !c->enabled || !c->wantVisible) continue;
        HostWin o = c->desc.owner;
        for (int hop = 0; o && hop < 16; ++hop) {
            if (o == w.id) { best = c.get(); break; }
            MacWinRef p = find(o);
            o = p ? p->desc.owner : 0;
        }
    }
    return best;
}

NSWindow* MacPlatform::mSheetParent(HostWin owner) {
    MacWinRef o = find(owner);
    // A popup or child-like owner hands the sheet to the framed window it belongs to.
    for (int hop = 0; o && !o->desc.hasCaption && o->desc.owner && hop < 16; ++hop) o = find(o->desc.owner);
    if (!o || o->destroyed || !o->desc.hasCaption || !o->win.isVisible || o->win.isMiniaturized || o->win.attachedSheet) return nil;
    if (o->win.frame.size.width < 260) return nil;   // a sheet would dwarf it
    return o->win;
}

void MacPlatform::mKeyWindowChanged(MacWin* now) {
    if (now) {
        if (mActivatingForGuest_) { MenuBar::get().update(); return; }
        if (mActive_ != now->id && !modalServices) {
            mActive_ = now->id;
            InputEvent e{};
            e.type = InputEvent::Activate;
            e.win = now->id;
            e.flag = true;
            postEvent(std::move(e));
        }
    } else if (mActive_ && !modalServices && !mKeyWin() && NSApp.isActive) {
        // Focus went to one of our own panels (Settings, About ...).
        InputEvent e{};
        e.type = InputEvent::Deactivate;
        e.win = mActive_;
        mActive_ = 0;
        postEvent(std::move(e));
    }
    MenuBar::get().update();
}

void MacPlatform::mAppActive(bool active) {
    static bool reported = false;
    if (active == reported) return;
    reported = active;
    if (active) {
        u32 serial = u32(clipboardBoard().changeCount);
        clipSerial_ = serial;
    } else {
        mReleaseKeys();
    }
    InputEvent e{};
    e.type = active ? InputEvent::AppActivate : InputEvent::AppDeactivate;
    e.flag = active;
    if (MacWin* m = mMainWin()) e.win = m->id;
    if (!active) mActive_ = 0;   // so that coming back reports the focused window again
    postEvent(std::move(e));
}

void MacPlatform::mQuitRequested() {
    if (!sched::anyAlive()) { macapp::stop(); return; }
    InputEvent e{};
    e.type = InputEvent::QuitRequest;
    if (MacWin* m = mMainWin()) e.win = m->id;
    postEvent(std::move(e));
    // A program that no longer takes input can only be ended by force. Offer that instead of hanging.
    auto alive = std::make_shared<std::atomic<bool>>(false);
    InputEvent ping{};
    ping.type = InputEvent::Call;
    ping.win = mMainWin() ? mMainWin()->id : 0;
    ping.call = [alive] { *alive = true; };
    postEvent(std::move(ping));
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if (*alive || !sched::anyAlive() || this->modalServices || g_unseen) return;
        // Not from inside this block: the main dispatch queue would stay blocked while the alert is up.
        mainexec::post([this] {
            NSAlert* a = [NSAlert new];
            a.alertStyle = NSAlertStyleWarning;
            a.messageText = [NSString stringWithFormat:@"“%@” is not responding.", ns(appName())];
            a.informativeText = @"You can wait for the program or force it to quit. Unsaved changes will be lost.";
            [a addButtonWithTitle:@"Wait"];
            [a addButtonWithTitle:@"Force Quit"].hasDestructiveAction = YES;
            if ([a runModal] == NSAlertSecondButtonReturn) _exit(3);
        });
    });
}

// ---- display refresh -----------------------------------------------------------------------------
void MacPlatform::mQueueFlush() { CFRunLoopTimerSetNextFireDate(mFlushTimer_, CFAbsoluteTimeGetCurrent() + 0.002); }

void MacPlatform::mFlushDue() {
    auto now = Clock::now();
    const bool complete = !drawing_;
    bool more = false;
    for (const MacWinRef& w : allWindows()) {
        bool due;
        {
            std::lock_guard<std::mutex> lk(w->mu);
            if (!w->flushQueued) continue;
            due = complete || now - w->lastDirty >= kQuiet || now - w->firstDirty >= kMaxDelay;
        }
        if (due && w->view) [w->view flush];
        else more = true;
    }
    if (more) CFRunLoopTimerSetNextFireDate(mFlushTimer_, CFAbsoluteTimeGetCurrent() + 0.001);
}

// ---- pointer and keyboard state ------------------------------------------------------------------
void MacPlatform::setCapture(HostWin w) {
    if (capture_.exchange(w) == w) return;
    mainexec::post([this] {
        bool want = capture_ != 0;
        if (want == !mCaptureMonitors_.empty()) return;
        if (!want) {
            for (id m : mCaptureMonitors_) [NSEvent removeMonitor:m];
            mCaptureMonitors_.clear();
            mRefreshCursor();
            return;
        }
        // A test must not see what the user does with the real mouse meanwhile.
        if (g_unseen) return;
        // Moves and clicks outside our windows reach the capturing guest window as on Windows.
        id g = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskMouseMoved | NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown
                                                     handler:^(NSEvent* ev) {
            HostWin cap = g_mac->captureWin();
            if (!cap) return;
            Point p = toGuestPoint(NSEvent.mouseLocation);
            InputEvent e{};
            e.type = ev.type == NSEventTypeMouseMoved ? InputEvent::MouseMove : InputEvent::MouseDown;
            e.win = cap;
            e.x = p.x;
            e.y = p.y;
            e.button = ev.type == NSEventTypeRightMouseDown ? 1 : 0;
            postEvent(e);
            if (e.type == InputEvent::MouseDown) { e.type = InputEvent::MouseUp; postEvent(e); }
        }];
        if (g) mCaptureMonitors_.push_back(g);
    });
}

static bool sameCursor(const HostCursor& a, const HostCursor& b) {
    return a.shape == b.shape && a.hotX == b.hotX && a.hotY == b.hotY && a.image.w == b.image.w && a.image.h == b.image.h && a.image.px == b.image.px;
}

void MacPlatform::setCursor(const HostCursor& c) {
    static HostCursor last;
    static bool any = false;
    if (any && sameCursor(c, last)) return;
    any = true;
    last = c;
    mainexec::post([this, c] { mSetMouse(cursorFor(c)); });
}

void MacPlatform::mRefreshCursor() {
    if (!mCursor_) return;
    if (mPointerInside || (capture_ && NSEvent.pressedMouseButtons)) [mCursor_ set];
}

Point MacPlatform::cursorPos() {
    if (g_unseen) return {g_desk.x, g_desk.y};
    CGEventRef e = CGEventCreate(nullptr);
    if (!e) return {};
    CGPoint p = CGEventGetLocation(e);
    CFRelease(e);
    return {int(std::floor(p.x)), int(std::floor(p.y))};
}

void MacPlatform::warpCursor(Point p) {
    if (g_unseen) { g_desk.x = p.x; g_desk.y = p.y; return; }
    CGWarpMouseCursorPosition(CGPointMake(p.x, p.y));
    CGAssociateMouseAndMouseCursorPosition(true);   // otherwise the pointer freezes for a moment
}

void MacPlatform::noteKey(u8 vk, bool down) { keys_[vk] = down; }
void MacPlatform::noteButton(int b, bool down) { if (down) buttons_ |= 1u << b; else buttons_ &= ~(1u << b); }

bool MacPlatform::keyDown(u8 vk) {
    if (g_unseen && (vk == 1 || vk == 2 || vk == 4)) return buttons_ >> (vk == 1 ? 0 : vk == 2 ? 1 : 2) & 1;
    if (vk == 1 || vk == 2 || vk == 4) {
        // An up event can get lost in a native tracking loop; the hardware state is the safety net.
        bool any = false;
        for (int b = 0; b < 3; ++b) any |= CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, CGMouseButton(b));
        if (!any) { buttons_ = 0; return false; }
        return buttons_ >> (vk == 1 ? 0 : vk == 2 ? 1 : 2) & 1;
    }
    return keys_[vk] != 0;
}

void MacPlatform::mReleaseKeys() {
    MacWin* target = mMainWin();
    for (int vk = 1; vk < 256; ++vk) {
        if (!keys_[vk].exchange(0)) continue;
        InputEvent e{};
        e.type = InputEvent::KeyUp;
        e.win = target ? target->id : 0;
        e.vk = u8(vk);
        postEvent(std::move(e));
    }
    macReleaseModifiers();
}
