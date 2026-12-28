// The AppKit side of a guest window: NSWindow subclasses, the content view that shows the software
// surface, and the translation of mouse, keyboard and drag events.
#include "platform/mac/mac_internal.h"

#include <algorithm>
#include <cmath>

#include "core/memory.h"
#include "platform/mac/imaging.h"
#include "platform/mac/theme.h"
#include "platform/mainwait.h"

using Clock = std::chrono::steady_clock;

PresentStats g_present;
static bool g_ctrlFromCmd = false;      // VK_CONTROL is held down on behalf of the Command key
static bool g_shiftDown = false, g_ctrlDown = false, g_altDown = false;
// Mac key code -> what was sent for the key going down. Shared by all windows: Return opens a dialog, and the
// key comes up over that.
static std::map<u16, keymap::Key> g_downKeys;

static InputEvent baseEvent(InputEvent::Type t, MacWin* w) {
    InputEvent e{};
    e.type = t;
    e.win = w ? w->id : 0;
    return e;
}

// ---- windows -------------------------------------------------------------------------------------
// NSWindow and NSPanel share this behaviour; ObjC has no mixins, hence the macro.
#define MW_WINDOW_COMMON                                                                                       \
    -(BOOL)canBecomeKeyWindow { return self.mw && self.mw->enabled && self.allowKey; }                         \
    -(BOOL)canBecomeMainWindow { return self.mw && self.mw->enabled && self.allowKey && !self.mw->desc.toolWindow; } \
    -(NSRect)constrainFrameRect:(NSRect)r toScreen:(NSScreen*)s { return r; }                                  \
    -(BOOL)isKeyWindow { return g_unseen ? g_desk.key == self : super.isKeyWindow; }                           \
    -(void)makeKeyWindow { if (g_unseen) testMakeKey(self); else [super makeKeyWindow]; }                      \
    -(void)makeKeyAndOrderFront:(id)s {                                                                        \
        if (!g_unseen) { [super makeKeyAndOrderFront:s]; return; }                                             \
        [self orderFront:s];                                                                                   \
        testMakeKey(self);                                                                                     \
    }                                                                                                          \
    -(void)orderOut:(id)s { [super orderOut:s]; if (g_unseen) testWindowLeft(self); }                          \
    -(void)hostMiniaturize { [super miniaturize:nil]; }                                                        \
    -(void)sendEvent:(NSEvent*)e { if (!windowWillHandle(self, e)) [super sendEvent:e]; }                      \
    -(BOOL)windowShouldClose:(NSWindow*)w {                                                                    \
        if (self.mw && self.mw->enabled) postEvent(baseEvent(InputEvent::WindowClose, self.mw));        \
        else NSBeep();                                                                                         \
        return NO;                                                                                             \
    }                                                                                                          \
    -(BOOL)windowShouldZoom:(NSWindow*)w toFrame:(NSRect)f {                                                   \
        if (self.mw) postEvent(baseEvent(InputEvent::WindowZoom, self.mw));                             \
        return NO;                                                                                             \
    }                                                                                                          \
    -(void)windowDidBecomeKey:(NSNotification*)n { if (self.mw) { fitTitle(*self.mw); g_mac->mKeyWindowChanged(self.mw); } } \
    -(void)windowDidResignKey:(NSNotification*)n {                                                             \
        if (self.mw) fitTitle(*self.mw);                                                                       \
        mainexec::post([] { if (!g_mac->mKeyWin()) g_mac->mKeyWindowChanged(nullptr); });                      \
    }                                                                                                          \
    -(void)windowDidMove:(NSNotification*)n {                                                                  \
        if (self.mw && !self.mw->applyingFrame) g_mac->mReportFrame(*self.mw, false, true);                    \
    }                                                                                                          \
    -(void)windowDidResize:(NSNotification*)n { if (self.mw) didResize(*self.mw); }                            \
    -(void)windowWillStartLiveResize:(NSNotification*)n {                                                      \
        if (self.mw) { self.mw->liveResizing = true; self.mw->slowResizes = 0; }                               \
    }                                                                                                          \
    -(void)windowDidEndLiveResize:(NSNotification*)n { if (self.mw) endLiveResize(*self.mw); }                 \
    -(void)windowWillMiniaturize:(NSNotification*)n {                                                          \
        if (self.mw && !self.mw->minimized) {                                                                  \
            self.mw->minimized = true;                                                                         \
            postEvent(baseEvent(InputEvent::WindowMinimize, self.mw));                                  \
        }                                                                                                      \
    }                                                                                                          \
    -(void)windowDidDeminiaturize:(NSNotification*)n {                                                         \
        if (!self.mw) return;                                                                                  \
        if (self.mw->minimized) {                                                                              \
            self.mw->minimized = false;                                                                        \
            postEvent(baseEvent(InputEvent::WindowRestore, self.mw));                                   \
        }                                                                                                      \
        reattachFamily(*self.mw);                                                                              \
    }                                                                                                          \
    -(void)windowDidEnterFullScreen:(NSNotification*)n { fullScreenChanged(self.mw, true); }                   \
    -(void)windowDidExitFullScreen:(NSNotification*)n { fullScreenChanged(self.mw, false); }                   \
    -(void)windowDidChangeBackingProperties:(NSNotification*)n { if (self.mw) [self.mw->view surfaceChanged]; } \
    -(BOOL)window:(NSWindow*)w shouldPopUpDocumentPathMenu:(NSMenu*)m { return YES; }

// ---- focus without an active app (tests) ---------------------------------------------------------
void testMakeKey(NSWindow* w) {
    if (!w || !w.canBecomeKeyWindow || g_desk.key == w) return;
    NSWindow* old = g_desk.key;
    g_desk.key = w;
    NSNotificationCenter* nc = NSNotificationCenter.defaultCenter;
    if (old) [nc postNotificationName:NSWindowDidResignKeyNotification object:old];
    [nc postNotificationName:NSWindowDidBecomeKeyNotification object:w];
}
void testWindowLeft(NSWindow* w) {
    if (g_desk.key != w) return;
    g_desk.key = nil;
    [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidResignKeyNotification object:w];
    for (NSWindow* n in windowsInFront())
        if (n != w && n.isVisible && [n conformsToProtocol:@protocol(MWHostWindow)] && n.canBecomeKeyWindow) { testMakeKey(n); return; }
}

static void didResize(MacWin& w) {
    fitTitle(w);
    if (w.applyingFrame) return;
    g_mac->expectDrawing();
    g_mac->mReportFrame(w, true, true);
    if (!w.liveResizing) return;
    // Hold this resize step until the program has drawn at the new size, so that frame and contents
    // move together. Programs that are too slow for that are resized without waiting.
    bool patient = w.slowResizes < 3;
    NSSize size = w.view.bounds.size;
    int cw = int(std::lround(size.width)), ch = int(std::lround(size.height));
    auto quiet = [&] {
        if (w.destroyed || !w.surface || w.surface->w != cw || w.surface->h != ch) return false;
        return !g_mac->drawing();
    };
    bool ok = mainexecDrainUntil(Clock::now() + std::chrono::milliseconds(patient ? 40 : 6), quiet);
    if (w.destroyed) return;
    if (ok) w.slowResizes = 0;
    else ++w.slowResizes;
    [w.view flush];
}

static void endLiveResize(MacWin& w) {
    w.liveResizing = false;
    if (w.frameAfterResize) {
        Rect f = *w.frameAfterResize;
        w.frameAfterResize.reset();
        g_mac->mSetFrame(w, f);
    }
    g_mac->mReportFrame(w, true);
    InputEvent e = baseEvent(InputEvent::LiveResizeEnd, &w);
    e.frame = g_mac->mGuestFrame(w);
    postEvent(std::move(e));
}

static void reattachFamily(MacWin& w) {
    g_mac->mAttachToOwner(w);
    for (const MacWinRef& c : g_mac->allWindows())
        if (c->desc.owner == w.id && !c->destroyed && c->wantVisible) {
            if (c->win && !c->win.isVisible && !c->minimized) [c->win orderFront:nil];
            g_mac->mAttachToOwner(*c);
        }
}

static void fullScreenChanged(MacWin* w, bool on) {
    if (!w) return;
    w->fullScreen = on;
    g_mac->mReportFrame(*w, true);
}

static bool isMouseDown(NSEventType t) { return t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown || t == NSEventTypeOtherMouseDown; }

static bool windowWillHandle(NSWindow<MWHostWindow>* win, NSEvent* e) {
    MacWin* w = win.mw;
    if (!w || !isMouseDown(e.type)) return false;
    NSPoint p = e.locationInWindow;
    bool inContent = NSPointInRect(p, w->view.frame);
    if (!w->enabled && inContent) {
        // The window waits for a dialog: point the user to it.
        if (MacWin* m = g_mac->mModalChildOf(*w)) [m->win makeKeyAndOrderFront:nil];
        NSBeep();
        return true;
    }
    if (!inContent && g_mac->captureWin()) {
        // A click on a native title bar still has to close drop-down lists that hold the capture.
        Point g = MacPlatform::toGuestPoint([win convertPointToScreen:p]);
        InputEvent ev = baseEvent(InputEvent::MouseDown, w);
        ev.win = g_mac->captureWin();
        ev.x = g.x;
        ev.y = g.y;
        ev.button = e.type == NSEventTypeRightMouseDown ? 1 : 0;
        postEvent(ev);
        ev.type = InputEvent::MouseUp;
        postEvent(ev);
    }
    return false;
}

@implementation MWWindow
@synthesize mw = _mw, allowKey = _allowKey;
MW_WINDOW_COMMON
@end
@implementation MWPanel
@synthesize mw = _mw, allowKey = _allowKey;
MW_WINDOW_COMMON
- (void)cancelOperation:(id)sender {}
@end

// ---- content view --------------------------------------------------------------------------------
namespace {
struct ScreenBuffer {
    IOSurfaceRef s = nullptr;
    int w = 0, h = 0;               // pixels
    Rect stale;                     // points that are newer in the guest surface
};
}

@implementation MWContentView {
    CALayer* _image;
    ScreenBuffer _buf[3];
    int _front;
    bool _painted;                  // something was shown since the last surface change
    double _wheel, _wheelX;
    bool _ctrlClick;                // the left button currently plays the right one
    std::string _inserted;
    bool _inKeyDown;
    NSAttributedString* _marked;
}

- (instancetype)initWithFrame:(NSRect)f {
    if (!(self = [super initWithFrame:f])) return nil;
    self.wantsLayer = YES;
    self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
    self.layer.backgroundColor = NSColor.whiteColor.CGColor;
    _image = [CALayer layer];
    _image.anchorPoint = CGPointZero;
    _image.opaque = YES;
    _image.magnificationFilter = kCAFilterNearest;
    _image.minificationFilter = kCAFilterLinear;     // 2x surface on a 1x display: averages 2x2 pixels
    _image.actions = @{@"contents" : NSNull.null, @"bounds" : NSNull.null, @"position" : NSNull.null};
    [self.layer addSublayer:_image];
    _front = -1;
    [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                       options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingCursorUpdate |
                                                               NSTrackingActiveInActiveApp | NSTrackingInVisibleRect | NSTrackingEnabledDuringMouseDrag
                                                         owner:self
                                                      userInfo:nil]];
    return self;
}
- (void)dealloc {
    for (ScreenBuffer& b : _buf) if (b.s) CFRelease(b.s);
}

- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return self.layer.cornerRadius == 0 && _image.opaque; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return NSApp.isActive; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (BOOL)needsFirstPaint { return !_painted; }

- (void)applyShape {
    MacWin* w = self.mw;
    if (!w) return;
    // Drop-down lists, tooltips and pop-up menus drawn by the guest get the shape of their Mac counterparts.
    // Dialogs without a title bar look like the Mac's own panels.
    const bool dialog = w->desc.popup && w->desc.dialog && !w->desc.hasCaption;
    bool round = dialog || (w->desc.popup && w->desc.owner && !w->desc.hasCaption && !w->desc.dialog && w->desc.shadow && !w->win.allowKey);
    const bool clear = w->desc.seeThrough;
    if (clear) round = false;
    CGFloat radius = round ? std::min(dialog ? 10.0 : 6.0, std::floor(self.bounds.size.height / 4)) : 0;
    if (self.layer.cornerRadius != radius || w->win.opaque == (round || clear)) {
        self.layer.cornerRadius = radius;
        self.layer.cornerCurve = kCACornerCurveContinuous;
        self.layer.masksToBounds = radius > 0;
        w->win.opaque = !round && !clear;
        w->win.backgroundColor = round || clear ? NSColor.clearColor : NSColor.windowBackgroundColor;
        _image.opaque = !clear;
        if (clear) self.layer.backgroundColor = NSColor.clearColor.CGColor;
        [w->win invalidateShadow];
    }
}

- (void)surfaceChanged {
    MacWin* w = self.mw;
    if (!w || !w->surface) return;
    std::lock_guard<std::mutex> lk(w->mu);
    w->dirty = {0, 0, w->surface->w, w->surface->h};
    for (ScreenBuffer& b : _buf) b.stale = w->dirty;
    if (!w->flushQueued) {
        // The new surface is normally painted right away; until then the old contents stay on screen.
        w->flushQueued = true;
        w->firstDirty = w->lastDirty = Clock::now() + std::chrono::milliseconds(_painted ? 40 : 120);
    }
    g_mac->mQueueFlush();
}

static IOSurfaceRef makeIOSurface(int w, int h) {
    NSDictionary* p = @{(__bridge id)kIOSurfaceWidth : @(w), (__bridge id)kIOSurfaceHeight : @(h),
                        (__bridge id)kIOSurfaceBytesPerElement : @4, (__bridge id)kIOSurfacePixelFormat : @(u32('BGRA'))};
    IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)p);
    if (s) {
        CFPropertyListRef cs = CGColorSpaceCopyPropertyList(imaging::srgb());
        IOSurfaceSetValue(s, kIOSurfaceColorSpace, cs);
        CFRelease(cs);
    }
    return s;
}

- (void)flush {
    MacWin* w = self.mw;
    if (!w || !w->surface) return;
    std::shared_ptr<Surface> s = w->surface;
    Rect d, all{0, 0, s->w, s->h};
    {
        std::lock_guard<std::mutex> lk(w->mu);
        d = w->dirty.intersect(all);
        w->dirty = {};
        w->flushQueued = false;
    }
    for (ScreenBuffer& b : _buf) b.stale = b.stale.unite(d);
    if (d.empty() || s->w <= 0 || s->h <= 0) return;

    int pick = -1;
    for (int i = 0; i < 3 && pick < 0; ++i)
        if (i != _front && (!_buf[i].s || _buf[i].w != s->pw() || _buf[i].h != s->ph() || !IOSurfaceIsInUse(_buf[i].s))) pick = i;
    if (pick < 0) {
        // The window server still reads all buffers; try again with the next refresh.
        std::lock_guard<std::mutex> lk(w->mu);
        w->dirty = w->dirty.unite(d);
        w->flushQueued = true;
        w->firstDirty = w->lastDirty = Clock::now() + std::chrono::milliseconds(4);
        g_mac->mQueueFlush();
        return;
    }
    ScreenBuffer& b = _buf[pick];
    if (!b.s || b.w != s->pw() || b.h != s->ph()) {
        if (b.s) CFRelease(b.s);
        b.s = makeIOSurface(s->pw(), s->ph());
        b.w = s->pw();
        b.h = s->ph();
        b.stale = all;
        if (!b.s) { WARN("platform", "no IOSurface of %d x %d", b.w, b.h); return; }
    }
    Rect c = b.stale.intersect(all);
    b.stale = {};
    const auto began = Clock::now();
    u32 corner = 0xFFFFFFFF;
    if (IOSurfaceLock(b.s, 0, nullptr) == kIOReturnSuccess) {
        u8* base = static_cast<u8*>(IOSurfaceGetBaseAddress(b.s));
        size_t stride = IOSurfaceGetBytesPerRow(b.s);
        std::lock_guard<std::mutex> lk(s->mu);
        size_t bytes = size_t(c.w()) * size_t(s->scale) * 4;
        for (int y = c.top * s->scale; y < c.bottom * s->scale; ++y)
            std::memcpy(base + size_t(y) * stride + size_t(c.left * s->scale) * 4,
                        &s->px[size_t(y) * size_t(s->pw()) + size_t(c.left * s->scale)], bytes);
        corner = s->px.back();
        IOSurfaceUnlock(b.s, 0, nullptr);
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    CGRect frame = CGRectMake(0, 0, s->w, s->h);
    if (!CGRectEqualToRect(_image.frame, frame)) {
        _image.frame = frame;
        // What a live resize uncovers continues the window's bottom right colour instead of flashing white.
        CGColorRef bg = CGColorCreateSRGB((corner >> 16 & 255) / 255.0, (corner >> 8 & 255) / 255.0, (corner & 255) / 255.0, s->seeThrough ? 0 : 1);
        self.layer.backgroundColor = bg;
        CGColorRelease(bg);
    }
    _image.contentsScale = s->scale;
    _image.contents = (__bridge id)b.s;
    [CATransaction commit];
    _front = pick;
    if (!g_present.flushes) {
        g_present.first = CFAbsoluteTimeGetCurrent() + kCFAbsoluteTimeIntervalSince1970;
        // Pictures of all controls, so that the first dialog opens without a delay.
        [NSTimer scheduledTimerWithTimeInterval:0.02 repeats:YES block:^(NSTimer* t) {
            if (!g_mac->drawing() && !theme::prewarmStep(g_mac->scale())) [t invalidate];
        }];
    }
    ++g_present.flushes;
    g_present.pixels += u64(c.w()) * u64(c.h()) * u64(s->scale * s->scale);
    g_present.micros += u64(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - began).count());
    if (!_painted) {
        _painted = true;
        if (w->win.alphaValue == 0 && w->wantVisible) w->win.alphaValue = shownAlpha();
        if (!w->win.opaque) [w->win invalidateShadow];
    } else if (s->seeThrough) {
        [w->win invalidateShadow];       // it follows what was painted
    }
}

- (NSBitmapImageRep*)snapshotSurface {
    MacWin* w = self.mw;
    if (!w || !w->surface) return nil;
    std::lock_guard<std::mutex> lk(w->surface->mu);
    Surface& s = *w->surface;
    CGImageRef cg = imaging::createCGImage(s.px.data(), s.pw(), s.ph(), s.pw() * 4, true);
    NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
    CGImageRelease(cg);
    rep.size = NSMakeSize(s.w, s.h);
    return rep;
}

// The picture is in a layer of its own (_image). With a drawRect: AppKit would give the view a second one, fill it at
// every step of a resize and keep the copies: 2 GB after dragging the corner of a window for a few seconds.
- (BOOL)wantsUpdateLayer { return YES; }
- (void)updateLayer {}

// ---- mouse ---------------------------------------------------------------------------------------
- (void)postMouse:(InputEvent::Type)t button:(int)button event:(NSEvent*)e {
    MacWin* w = self.mw;
    if (!w || !w->enabled) return;
    Point p = MacPlatform::toGuestPoint([self.window convertPointToScreen:e.locationInWindow]);
    InputEvent ev = baseEvent(t, w);
    ev.x = p.x;
    ev.y = p.y;
    ev.button = button;
    if (t == InputEvent::MouseDown || t == InputEvent::MouseUp) ev.clicks = std::max(1, int(e.clickCount));
    NSEventModifierFlags m = e.modifierFlags;
    ev.shift = m & NSEventModifierFlagShift;
    ev.ctrl = (m & NSEventModifierFlagCommand) || ((m & NSEventModifierFlagControl) && !_ctrlClick);   // Cmd-click extends selections
    ev.alt = m & NSEventModifierFlagOption;
    // A modifier released while a menu or a panel had the keyboard was never reported here. Without this the click
    // would extend a selection. Only releases: a click that brings a modifier along carries it in the event.
    if (t == InputEvent::MouseDown)
        [self syncModifiers:m & (NSEventModifierFlagCommand | (g_shiftDown ? NSEventModifierFlagShift : 0) |
                                 (g_ctrlDown ? NSEventModifierFlagControl : 0) | (g_altDown ? NSEventModifierFlagOption : 0))];
    if (t == InputEvent::MouseDown) g_mac->noteButton(button, true);
    if (t == InputEvent::MouseUp) g_mac->noteButton(button, false);
    postEvent(std::move(ev));
}
static int otherButton(NSEvent* e) { return 2; }

- (void)mouseDown:(NSEvent*)e {
    _ctrlClick = (e.modifierFlags & NSEventModifierFlagControl) && !(e.modifierFlags & NSEventModifierFlagCommand);
    [self postMouse:InputEvent::MouseDown button:_ctrlClick ? 1 : 0 event:e];
}
- (void)mouseUp:(NSEvent*)e {
    [self postMouse:InputEvent::MouseUp button:_ctrlClick ? 1 : 0 event:e];
    _ctrlClick = false;
    g_mac->mRefreshCursor();
}
- (void)mouseDragged:(NSEvent*)e { [self postMouse:InputEvent::MouseMove button:0 event:e]; }
- (void)rightMouseDown:(NSEvent*)e { [self postMouse:InputEvent::MouseDown button:1 event:e]; }
- (void)rightMouseUp:(NSEvent*)e { [self postMouse:InputEvent::MouseUp button:1 event:e]; }
- (void)rightMouseDragged:(NSEvent*)e { [self postMouse:InputEvent::MouseMove button:1 event:e]; }
- (void)otherMouseDown:(NSEvent*)e { [self postMouse:InputEvent::MouseDown button:otherButton(e) event:e]; }
- (void)otherMouseUp:(NSEvent*)e { [self postMouse:InputEvent::MouseUp button:otherButton(e) event:e]; }
- (void)otherMouseDragged:(NSEvent*)e { [self postMouse:InputEvent::MouseMove button:otherButton(e) event:e]; }
- (void)mouseMoved:(NSEvent*)e {
    if (NSPointInRect([self convertPoint:e.locationInWindow fromView:nil], self.bounds)) [self postMouse:InputEvent::MouseMove button:0 event:e];
}
- (void)mouseEntered:(NSEvent*)e {
    g_mac->mPointerInside = true;
    [self postMouse:InputEvent::MouseMove button:0 event:e];
}
- (void)mouseExited:(NSEvent*)e {
    g_mac->mPointerInside = false;
    if (g_mac->captureWin()) [self postMouse:InputEvent::MouseMove button:0 event:e];
}
- (void)cursorUpdate:(NSEvent*)e {
    g_mac->mPointerInside = true;
    g_mac->mRefreshCursor();
}
- (void)scrollWheel:(NSEvent*)e {
    MacWin* w = self.mw;
    if (!w || !w->enabled) return;
    if (e.phase == NSEventPhaseBegan) _wheel = _wheelX = 0;
    // Trackpads report points, wheels report notches of about one line; three lines per notch is the Windows habit.
    double unit = e.hasPreciseScrollingDeltas ? 1.0 / 16 : 1.0;
    // AppKit itself turns Shift plus a wheel into sideways scrolling. Fingers never move exactly up or sideways:
    // the longer way counts.
    const bool across = std::abs(e.scrollingDeltaX) > std::abs(e.scrollingDeltaY);
    double& sum = across ? _wheelX : _wheel;
    sum += (across ? e.scrollingDeltaX : e.scrollingDeltaY) * unit;
    int lines = int(sum);
    if (!lines) return;
    sum -= lines;
    InputEvent ev = baseEvent(InputEvent::Wheel, w);
    // An event that belongs to no window carries screen coordinates.
    Point p = MacPlatform::toGuestPoint(e.window ? [self.window convertPointToScreen:e.locationInWindow] : e.locationInWindow);
    ev.x = p.x;
    ev.y = p.y;
    ev.delta = lines;
    ev.shift = across || (e.modifierFlags & NSEventModifierFlagShift);
    ev.ctrl = e.modifierFlags & NSEventModifierFlagControl;
    postEvent(std::move(ev));
}

// ---- keyboard ------------------------------------------------------------------------------------
static void postKey(MacWin* w, u8 vk, u8 scan, bool ext, bool down, bool repeat = false, bool alt = false, std::string chars = {}) {
    InputEvent e = baseEvent(down ? InputEvent::KeyDown : InputEvent::KeyUp, w);
    e.vk = vk;
    e.scan = scan;
    e.extended = ext;
    e.repeat = repeat;
    e.shift = g_shiftDown;
    e.ctrl = g_ctrlDown || g_ctrlFromCmd;
    e.flag = g_ctrlFromCmd;
    e.alt = alt;
    e.chars = std::move(chars);
    g_mac->noteKey(vk, down);
    postEvent(std::move(e));
}

void macReleaseModifiers() {
    g_ctrlFromCmd = g_shiftDown = g_ctrlDown = g_altDown = false;
    g_downKeys.clear();
}

static char32_t baseChar(NSEvent* e) {
    NSString* s = [e charactersByApplyingModifiers:0];
    return s.length ? [s characterAtIndex:0] : 0;
}

// Keys whose Mac meaning differs from what Ctrl or Alt plus the same key does on Windows: moving by words, to the
// ends of a line or of the text, Command-Delete and Command-Period.
static keymap::Key macEditingKey(MacWin* w, u16 code, NSEventModifierFlags m, bool& withCtrl) {
    const bool cmd = m & NSEventModifierFlagCommand, opt = m & NSEventModifierFlagOption;
    if ((m & NSEventModifierFlagControl) || cmd == opt) return {};
    withCtrl = false;
    switch (code) {
    case 0x7B: if (cmd) return keymap::fromName("HOME"); withCtrl = true; return keymap::fromName("LEFT");
    case 0x7C: if (cmd) return keymap::fromName("END"); withCtrl = true; return keymap::fromName("RIGHT");
    case 0x7E: if (!cmd) return {}; withCtrl = true; return keymap::fromName("HOME");
    case 0x7D: if (!cmd) return {}; withCtrl = true; return keymap::fromName("END");      // Option-Down stays Alt+Down: opens drop-down lists
    case 0x33: return keymap::fromName(cmd ? "DEL" : "BKSP");                              // Alt+Backspace would undo
    case 0x2F: return cmd && w->desc.dialog ? keymap::fromName("ESC") : keymap::Key{};
    default: return {};
    }
}

- (void)keyDown:(NSEvent*)e { [self handleKey:e down:YES asControl:NO]; }
- (void)keyUp:(NSEvent*)e { [self handleKey:e down:NO asControl:NO]; }

- (void)handleKey:(NSEvent*)e down:(BOOL)down asControl:(BOOL)cmdAsCtrl {
    MacWin* w = self.mw;
    if (!w || !w->enabled) return;
    NSEventModifierFlags m = e.modifierFlags;
    u16 code = e.keyCode;
    if (!down) {
        auto it = g_downKeys.find(code);
        if (it == g_downKeys.end()) return;
        postKey(w, it->second.vk, it->second.scan, it->second.extended, false, false, m & NSEventModifierFlagOption);
        g_downKeys.erase(it);
        return;
    }
    [self syncModifiers:m];
    bool withCtrl = false;
    if (keymap::Key k = macEditingKey(w, code, m, withCtrl)) {
        g_downKeys[code] = k;
        // Programs like Write do not ask whether Ctrl is down, they watch the key itself.
        if (!withCtrl && g_ctrlFromCmd) { g_ctrlFromCmd = false; postKey(w, 0x11, 0x1D, false, false); }
        const bool press = withCtrl && !g_ctrlFromCmd;
        if (press) postKey(w, 0x11, 0x1D, false, true);
        InputEvent ev = baseEvent(InputEvent::KeyDown, w);
        ev.vk = k.vk;
        ev.scan = k.scan;
        ev.extended = k.extended;
        ev.repeat = e.isARepeat;
        ev.shift = g_shiftDown;
        ev.ctrl = withCtrl;
        if (k.vk == 0x08) ev.chars = "\b";
        if (k.vk == 0x1B) ev.chars = "\x1B";
        g_mac->noteKey(k.vk, true);
        postEvent(std::move(ev));
        if (press) postKey(w, 0x11, 0x1D, false, false);
        return;
    }
    keymap::Key k = keymap::fromMac(code, baseChar(e));
    // Command-Period interrupts on the Mac as Ctrl+Break does in Windows, and few keyboards here have a Pause key.
    if (cmdAsCtrl && code == 0x2F && !(m & (NSEventModifierFlagShift | NSEventModifierFlagOption))) k = keymap::fromName("PAUSE");
    bool ctrl = (m & NSEventModifierFlagControl) || cmdAsCtrl, alt = m & NSEventModifierFlagOption;
    if (cmdAsCtrl && !g_ctrlDown && !g_ctrlFromCmd) {
        g_ctrlFromCmd = true;
        postKey(w, 0x11, 0x1D, false, true);
    }
    std::string chars;
    bool navigation = (k.vk >= 0x21 && k.vk <= 0x2F) || (k.vk >= 0x70 && k.vk <= 0x87) || k.vk == 0x90 || k.vk == 0x91 || k.vk == 0x13 || k.vk == 0x0C;
    if (ctrl && !alt) {
        if (u8 c = keymap::controlChar(k.vk)) chars = char(c);
    } else if (!navigation) {
        bool composing = _marked.length > 0;
        _inserted.clear();
        _inKeyDown = true;
        [self interpretKeyEvents:@[ e ]];
        _inKeyDown = false;
        chars = _inserted;
        if (chars.empty() && !composing && !_marked.length) {
            switch (k.vk) {
            case 0x0D: chars = "\r"; break;
            case 0x09: chars = "\t"; break;
            case 0x08: chars = "\b"; break;
            case 0x1B: chars = "\x1B"; break;
            case 0x20: chars = " "; break;
            default: break;
            }
        } else if (!chars.empty() && u8(chars[0]) >= 0x20) {
            alt = false;   // Option selected a character, like AltGr; it is no menu mnemonic
        }
        if (_marked.length) alt = false;
    }
    if (!k && chars.empty()) return;
    g_downKeys[code] = k;
    postKey(w, k.vk, k.scan, k.extended, true, e.isARepeat, alt, std::move(chars));
}

// Command-W in a program with its own Window menu: Ctrl+F4, which closes the current document window.
- (void)closeDocument {
    MacWin* w = self.mw;
    if (!w || !w->enabled) return;
    bool held = g_ctrlDown;
    if (!held) { g_ctrlDown = true; postKey(w, 0x11, 0x1D, false, true); }
    postKey(w, 0x73, 0x3E, false, true);
    postKey(w, 0x73, 0x3E, false, false);
    if (!held) { g_ctrlDown = false; postKey(w, 0x11, 0x1D, false, false); }
}

- (void)syncModifiers:(NSEventModifierFlags)m {
    MacWin* w = self.mw;
    if (!w || !w->enabled) return;
    if (g_ctrlFromCmd && !(m & NSEventModifierFlagCommand)) {
        g_ctrlFromCmd = false;
        if (!g_ctrlDown) postKey(w, 0x11, 0x1D, false, false);
    }
    bool shift = m & NSEventModifierFlagShift, ctrl = m & NSEventModifierFlagControl, alt = m & NSEventModifierFlagOption;
    if (shift != g_shiftDown) {
        g_shiftDown = shift;
        postKey(w, 0x10, 0x2A, false, shift);
    }
    if (ctrl != g_ctrlDown) {
        g_ctrlDown = ctrl;
        if (!g_ctrlFromCmd) postKey(w, 0x11, 0x1D, false, ctrl);
    }
    if (alt != g_altDown) {
        g_altDown = alt;
        postKey(w, 0x12, 0x38, false, alt, false, alt);
    }
}

- (void)flagsChanged:(NSEvent*)e {
    [self syncModifiers:e.modifierFlags];
    if (e.keyCode == 0x39 && self.mw && self.mw->enabled) {   // Caps Lock: AppKit reports only the state change
        postKey(self.mw, 0x14, 0x3A, false, true);
        postKey(self.mw, 0x14, 0x3A, false, false);
    }
}

// ---- NSTextInputClient: dead keys, the character palette, dictation --------------------------------
- (void)insertText:(id)s replacementRange:(NSRange)r {
    NSString* str = [s isKindOfClass:NSAttributedString.class] ? [(NSAttributedString*)s string] : s;
    _marked = nil;
    std::string bytes = text::fromUtf8(utf8(str));
    for (char& c : bytes) if (c == '\n') c = '\r';
    if (_inKeyDown) { _inserted += bytes; return; }
    if (!self.mw || !self.mw->enabled || bytes.empty()) return;
    InputEvent e = baseEvent(InputEvent::Char, self.mw);
    e.chars = bytes;
    postEvent(std::move(e));
}
- (void)doCommandBySelector:(SEL)s {}
- (void)setMarkedText:(id)s selectedRange:(NSRange)sel replacementRange:(NSRange)r {
    _marked = [s isKindOfClass:NSAttributedString.class] ? s : [[NSAttributedString alloc] initWithString:s];
    if (!_marked.length) _marked = nil;
}
- (void)unmarkText { _marked = nil; }
- (NSRange)selectedRange { return NSMakeRange(0, 0); }
- (NSRange)markedRange { return _marked ? NSMakeRange(0, _marked.length) : NSMakeRange(NSNotFound, 0); }
- (BOOL)hasMarkedText { return _marked != nil; }
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)r actualRange:(NSRangePointer)a { return nil; }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSRect)firstRectForCharacterRange:(NSRange)r actualRange:(NSRangePointer)a {
    NSPoint p = NSEvent.mouseLocation;
    if (!NSPointInRect(p, self.window.frame)) p = NSMakePoint(NSMidX(self.window.frame), NSMidY(self.window.frame));
    return NSMakeRect(p.x, p.y, 1, 16);
}
- (NSUInteger)characterIndexForPoint:(NSPoint)p { return NSNotFound; }

// ---- files dragged from the Finder ----------------------------------------------------------------
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)i { return self.mw && self.mw->enabled ? NSDragOperationCopy : NSDragOperationNone; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)i { return [self draggingEntered:i]; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)i {
    if (!self.mw || !self.mw->enabled) return NO;
    NSArray<NSURL*>* urls = [i.draggingPasteboard readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    if (!urls.count) return NO;
    Point p = MacPlatform::toGuestPoint([self.window convertPointToScreen:i.draggingLocation]);
    InputEvent e = baseEvent(InputEvent::DropFiles, self.mw);
    e.x = p.x;
    e.y = p.y;
    for (NSURL* u in urls) if (u.path) {
        e.paths.push_back(utf8(u.path));
        macapp::noteDocument(e.paths.back());               // for the title, if the program opens it
    }
    postEvent(std::move(e));
    return YES;
}
@end

// ---- application ---------------------------------------------------------------------------------
@implementation MWApplication
- (NSWindow*)keyWindow { return g_unseen ? g_desk.key : super.keyWindow; }
- (BOOL)isActive { return g_unseen || super.isActive; }
- (void)sendEvent:(NSEvent*)e {
    NSEventType t = e.type;
    if (t != NSEventTypeKeyDown && t != NSEventTypeKeyUp) { [super sendEvent:e]; return; }
    NSWindow* key = self.keyWindow;
    if (self.modalWindow || ![key conformsToProtocol:@protocol(MWHostWindow)] || !((NSWindow<MWHostWindow>*)key).mw || key.attachedSheet) {
        // A native panel has the keyboard. The Edit menu belongs to the guest, so the clipboard keys are sent
        // straight to the panel's text fields.
        if (t == NSEventTypeKeyDown && (e.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask & ~NSEventModifierFlagCapsLock) == NSEventModifierFlagCommand) {
            NSString* k = e.charactersIgnoringModifiers.lowercaseString;
            SEL a = [k isEqualToString:@"x"] ? @selector(cut:) : [k isEqualToString:@"c"] ? @selector(copy:) : [k isEqualToString:@"v"] ? @selector(paste:)
                  : [k isEqualToString:@"a"] ? @selector(selectAll:) : [k isEqualToString:@"z"] ? NSSelectorFromString(@"undo:") : nil;
            if (a && [self sendAction:a to:nil from:self]) return;
        }
        [super sendEvent:e];
        return;
    }
    MWContentView* view = ((NSWindow<MWHostWindow>*)key).mw->view;
    bool cmd = e.modifierFlags & NSEventModifierFlagCommand;
    if (t == NSEventTypeKeyUp) {
        // AppKit swallows key-up events while Command is held; the guest needs them.
        [view handleKey:e down:NO asControl:cmd];
        return;
    }
    if (!cmd) {
        // Function keys and Ctrl combinations go to the program, whose own accelerator tables handle
        // them; matching them against the menu bar here would bypass its dialogs and edit fields.
        [view keyDown:e];
        return;
    }
    if ([self.mainMenu performKeyEquivalent:e]) return;
    NSString* c = e.charactersIgnoringModifiers;
    if ([c isEqualToString:@"w"] && (e.modifierFlags & (NSEventModifierFlagOption | NSEventModifierFlagShift)) == 0) {
        [view closeDocument];
        return;
    }
    if ([c isEqualToString:@"`"] || [c isEqualToString:@"~"] || e.keyCode == 0x0A) { [super sendEvent:e]; return; }
    [view handleKey:e down:YES asControl:YES];
}
@end
