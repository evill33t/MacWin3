// MacWin3 - native theme renderer. See theme.h for the contract.
//
// How it works
//  * "Base" images: a handful of small captures of real AppKit controls (push button
//    24x18, text field 28x24, ...), taken on the main thread and kept for good.
//  * Every requested size is composed from a base on the calling thread by repeating
//    its flat middle rows/columns (the current bezels have flat fills, so this is
//    pixel-identical to letting AppKit draw the control at that size).
//  * Parts AppKit has no control for (scroll arrows, MDI caption, grip, ...) and sizes
//    below what a native bezel supports are drawn with CoreGraphics in colours sampled
//    from the captures and from the system palette.
//
// Active look without a key window: AppKit asks the window -hasKeyAppearance when it
// draws control bezels. MW3ThemeWindow answers that itself; -isKeyWindow and friends
// are left alone so the offscreen window never looks like the app's key window.

#import <Cocoa/Cocoa.h>
#import <objc/message.h>
#include <pthread.h>

#include "theme.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <list>
#include <mutex>
#include <unordered_map>

#if !__has_feature(objc_arc)
#error "theme.mm must be compiled with -fobjc-arc"
#endif

// ---------------------------------------------------------------------------
// Offscreen AppKit host

@interface MW3ThemeWindow : NSWindow {
@public
    BOOL _mw3Active;
}
@end

@implementation MW3ThemeWindow
- (BOOL)hasKeyAppearance {
    return _mw3Active;
}
- (BOOL)hasMainAppearance {
    return _mw3Active;
}
- (BOOL)_hasActiveAppearanceForStandardWindowButton:(NSUInteger)__unused button {
    return _mw3Active;
}
- (BOOL)canBecomeKeyWindow {
    return NO;
}
- (BOOL)canBecomeMainWindow {
    return NO;
}
- (BOOL)isExcludedFromWindowsMenu {
    return YES;
}
@end

@interface MW3ThemeHostView : NSView {
@public
    BOOL _mw3Hover;
}
@end

@implementation MW3ThemeHostView
- (BOOL)isFlipped {
    return YES;
}
// The traffic lights ask their superview whether the mouse is over the group; that is
// what makes them show their glyphs.
- (BOOL)_mouseInGroup:(NSButton*)__unused button {
    return _mw3Hover;
}
@end

namespace theme {
namespace {

// ---------------------------------------------------------------------------
// Small helpers

struct RGBA {
    double r = 0, g = 0, b = 0, a = 0;  // not premultiplied
};

RGBA fromPremul(uint32_t p) {
    double a = (p >> 24) / 255.0;
    if (a <= 0) return {};
    return {((p >> 16) & 255) / 255.0 / a, ((p >> 8) & 255) / 255.0 / a, (p & 255) / 255.0 / a, a};
}

RGBA over(RGBA top, RGBA bottomOpaque) {
    return {top.r * top.a + bottomOpaque.r * (1 - top.a), top.g * top.a + bottomOpaque.g * (1 - top.a),
            top.b * top.a + bottomOpaque.b * (1 - top.a), 1};
}

uint32_t pack(RGBA c) {
    auto u = [](double v) { return (uint32_t)std::lround(std::clamp(v, 0.0, 1.0) * 255); };
    return u(c.a) << 24 | u(c.r * c.a) << 16 | u(c.g * c.a) << 8 | u(c.b * c.a);
}

RGBA withAlpha(RGBA c, double a) { return {c.r, c.g, c.b, c.a * a}; }

inline uint32_t blend(uint32_t s, uint32_t d) {
    uint32_t ia = 255 - (s >> 24);
    if (ia == 0) return s;
    if (ia == 255) return d;
    uint32_t rb = (d & 0x00FF00FF) * ia + 0x00800080;
    uint32_t ag = ((d >> 8) & 0x00FF00FF) * ia + 0x00800080;
    rb = ((rb + ((rb >> 8) & 0x00FF00FF)) >> 8) & 0x00FF00FF;
    ag = (ag + ((ag >> 8) & 0x00FF00FF)) & 0xFF00FF00;
    return s + (rb | ag);
}

CGColorSpaceRef srgb() {
    static CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    return cs;
}

using ImagePtr = std::shared_ptr<const Image>;

Image makeImage(int pw, int ph) {
    Image im;
    im.w = std::max(pw, 0);
    im.h = std::max(ph, 0);
    im.px.assign((size_t)im.w * (size_t)im.h, 0);
    return im;
}

// CoreGraphics canvas over an Image: top-left origin, units are points.
class Canvas {
public:
    Canvas(Image& im, double scale) {
        c = CGBitmapContextCreate(im.px.data(), (size_t)im.w, (size_t)im.h, 8, (size_t)im.w * 4, srgb(),
                                  (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
        if (!c) return;
        CGContextTranslateCTM(c, 0, im.h);
        CGContextScaleCTM(c, scale, -scale);
    }
    ~Canvas() {
        if (c) CGContextRelease(c);
    }
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    void fill(RGBA k) const { CGContextSetRGBFillColor(c, k.r, k.g, k.b, k.a); }
    void stroke(RGBA k) const { CGContextSetRGBStrokeColor(c, k.r, k.g, k.b, k.a); }
    void addRound(CGRect r, double rad) const {
        rad = std::max(0.0, std::min({rad, r.size.width / 2, r.size.height / 2}));
        CGPathRef p = CGPathCreateWithRoundedRect(r, rad, rad, nullptr);
        CGContextAddPath(c, p);
        CGPathRelease(p);
    }
    void fillRound(CGRect r, double rad, RGBA k) const {
        fill(k);
        addRound(r, rad);
        CGContextFillPath(c);
    }
    // Ring between r and r inset by t.
    void ring(CGRect r, double rad, double t, RGBA k) const {
        fill(k);
        addRound(r, rad);
        CGRect in = CGRectInset(r, t, t);
        if (!CGRectIsNull(in) && in.size.width > 0 && in.size.height > 0) addRound(in, std::max(rad - t, 0.0));
        CGContextEOFillPath(c);
    }
    CGContextRef c = nullptr;
};

// Maps destination pixels to source pixels: the ends are copied 1:1, the source's
// middle column/row is repeated (or, when shrinking, columns are dropped there).
std::vector<int> stretchMap(int src, int dst) {
    std::vector<int> m((size_t)std::max(dst, 0));
    int mid = src / 2;
    for (int i = 0; i < dst; ++i) {
        int v;
        if (dst >= src)
            v = i < mid ? i : i >= dst - (src - mid) ? src - (dst - i) : mid;
        else
            v = i < dst / 2 ? i : src - (dst - i);
        m[(size_t)i] = std::clamp(v, 0, src - 1);
    }
    return m;
}

Image stretch(const Image& src, int pw, int ph) {
    Image out = makeImage(pw, ph);
    if (src.px.empty() || out.px.empty()) return out;
    auto mx = stretchMap(src.w, out.w), my = stretchMap(src.h, out.h);
    int prev = -1;
    for (int y = 0; y < out.h; ++y) {
        uint32_t* d = &out.px[(size_t)y * (size_t)out.w];
        if (my[(size_t)y] == prev) {
            memcpy(d, d - out.w, (size_t)out.w * 4);
            continue;
        }
        prev = my[(size_t)y];
        const uint32_t* s = &src.px[(size_t)prev * (size_t)src.w];
        for (int x = 0; x < out.w; ++x) d[x] = s[mx[(size_t)x]];
    }
    return out;
}

uint32_t centrePixel(const Image& im) {
    return im.px.empty() ? 0 : im.px[(size_t)(im.h / 2) * (size_t)im.w + (size_t)(im.w / 2)];
}

bool nearlyEqual(uint32_t a, uint32_t b, int tol) {
    for (int s = 0; s < 32; s += 8)
        if (std::abs((int)((a >> s) & 255) - (int)((b >> s) & 255)) > tol) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Base captures

enum class Base : uint8_t { Button, Default, Text, Popup, Check, Radio, Box, TrackV, TrackH, Knob, Close, Mini, Zoom };

enum : uint8_t { fPressed = 1, fDisabled = 2, fChecked = 4, fMixed = 8, fActive = 16, fHot = 32 };

struct BaseKey {
    Base kind;
    uint8_t size;   // 0 regular, 1 small, 2 mini (NSControlSize values)
    uint8_t flags;
    uint8_t target; // point size to render glyph-like controls at
    uint8_t scale;
    bool dark;
    uint64_t packed() const {
        return (uint64_t)kind | (uint64_t)size << 8 | (uint64_t)flags << 16 | (uint64_t)target << 24 |
               (uint64_t)scale << 32 | (uint64_t)dark << 40;
    }
};

struct SizeSpec {
    int w, h;
};
// Smallest size whose corners are complete and whose middle is flat, per control size.
constexpr SizeSpec kButtonBase[3] = {{24, 18}, {24, 16}, {24, 12}};
constexpr SizeSpec kTextBase[3] = {{28, 24}, {24, 20}, {20, 16}};
constexpr SizeSpec kPopupBase[3] = {{60, 24}, {60, 20}, {60, 16}};
constexpr int kFieldBorder = 1;
constexpr int kBoxBase = 48;
constexpr int kScrollerWidth = 17;
constexpr int kLight = 14;        // traffic light diameter
constexpr int kLightMargin = 4;   // room for its shadow

template <class R, class... A>
R sendIf(id obj, const char* sel, A... args) {
    SEL s = sel_getUid(sel);
    if (![obj respondsToSelector:s]) return R();
    return ((R(*)(id, SEL, A...))objc_msgSend)(obj, s, args...);
}

NSBitmapImageRep* newRep(NSSize pt, int pw, int ph) {
    NSBitmapImageRep* r = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                  pixelsWide:pw
                                                                  pixelsHigh:ph
                                                               bitsPerSample:8
                                                             samplesPerPixel:4
                                                                    hasAlpha:YES
                                                                    isPlanar:NO
                                                              colorSpaceName:NSCalibratedRGBColorSpace
                                                                 bytesPerRow:0
                                                                bitsPerPixel:32];
    // Without this the pixels depend on the profile of the display.
    r = [r bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace];
    r.size = pt;
    memset(r.bitmapData, 0, (size_t)r.bytesPerRow * (size_t)ph);
    return r;
}

Image fromRep(NSBitmapImageRep* r) {
    Image im = makeImage((int)r.pixelsWide, (int)r.pixelsHigh);
    const unsigned char* data = r.bitmapData;
    for (int y = 0; y < im.h; ++y) {
        const unsigned char* s = data + y * r.bytesPerRow;
        uint32_t* d = &im.px[(size_t)y * (size_t)im.w];
        for (int x = 0; x < im.w; ++x, s += 4)
            d[x] = (uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
    }
    return im;
}

// Everything in this struct is touched on the main thread only.
struct AppKitHost {
    MW3ThemeWindow* windows[2][2] = {};  // [dark][active]

    static AppKitHost& get() {
        static AppKitHost h;
        return h;
    }

    MW3ThemeHostView* view(bool dark, bool active) {
        MW3ThemeWindow* __strong& w = windows[dark][active];
        if (!w) {
            [NSApplication sharedApplication];
            w = [[MW3ThemeWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 200)
                                                  styleMask:NSWindowStyleMaskTitled
                                                    backing:NSBackingStoreBuffered
                                                      defer:YES];
            w->_mw3Active = active;
            w.releasedWhenClosed = NO;
            w.restorable = NO;
            w.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
            w.contentView = [[MW3ThemeHostView alloc] initWithFrame:NSMakeRect(0, 0, 200, 200)];
        }
        return (MW3ThemeHostView*)w.contentView;
    }

    Image snap(MW3ThemeHostView* host, NSView* v, NSRect frame, int pw, int ph) {
        v.frame = frame;
        [host addSubview:v];
        [host layoutSubtreeIfNeeded];
        NSBitmapImageRep* rep = newRep(v.bounds.size, pw, ph);
        [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
        [v removeFromSuperview];
        return fromRep(rep);
    }

    static void apply(NSButton* b, uint8_t f) {
        b.enabled = !(f & fDisabled);
        [b highlight:(f & fPressed) != 0];
    }

    Image capture(const BaseKey& k) {
        const uint8_t f = k.flags;
        const int s = k.scale;
        MW3ThemeHostView* host = view(k.dark, (f & fActive) != 0);
        switch (k.kind) {
            case Base::Button:
            case Base::Default: {
                NSButton* b = [[NSButton alloc] initWithFrame:NSZeroRect];
                b.title = @"";
                b.bezelStyle = NSBezelStyleFlexiblePush;  // the only push bezel that takes any height
                b.controlSize = (NSControlSize)k.size;
                if (k.kind == Base::Default) b.keyEquivalent = @"\r";
                apply(b, f);
                SizeSpec z = kButtonBase[k.size];
                return snap(host, b, NSMakeRect(0, 0, z.w, z.h), z.w * s, z.h * s);
            }
            case Base::Text: {
                NSTextField* t = [NSTextField textFieldWithString:@""];
                t.controlSize = (NSControlSize)k.size;
                t.enabled = !(f & fDisabled);
                // The border is drawn just outside the control's bounds, so capture it
                // through a container; our w x h always includes the border.
                SizeSpec z = kTextBase[k.size];
                t.frame = NSMakeRect(kFieldBorder, kFieldBorder, z.w - 2 * kFieldBorder, z.h - 2 * kFieldBorder);
                MW3ThemeHostView* box = [[MW3ThemeHostView alloc] initWithFrame:NSZeroRect];
                [box addSubview:t];
                return snap(host, box, NSMakeRect(0, 0, z.w, z.h), z.w * s, z.h * s);
            }
            case Base::Popup: {
                NSPopUpButton* p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
                p.bezelStyle = NSBezelStyleFlexiblePush;
                p.controlSize = (NSControlSize)k.size;
                apply(p, f);
                SizeSpec z = kPopupBase[k.size];
                return snap(host, p, NSMakeRect(0, 0, z.w, z.h), z.w * s, z.h * s);
            }
            case Base::Check:
            case Base::Radio: {
                NSButton* b = k.kind == Base::Check ? [NSButton checkboxWithTitle:@"" target:nil action:nil]
                                                    : [NSButton radioButtonWithTitle:@"" target:nil action:nil];
                b.controlSize = (NSControlSize)k.size;
                if (k.kind == Base::Check) b.allowsMixedState = YES;
                b.state = (f & fMixed) && k.kind == Base::Check ? NSControlStateValueMixed
                          : (f & fChecked)                      ? NSControlStateValueOn
                                                                : NSControlStateValueOff;
                apply(b, f);
                const int native = 16 - 2 * k.size;
                return snap(host, b, NSMakeRect(0, 0, native, native), k.target * s, k.target * s);
            }
            case Base::Box: {
                NSBox* b = [[NSBox alloc] initWithFrame:NSZeroRect];
                b.titlePosition = NSNoTitle;
                return snap(host, b, NSMakeRect(0, 0, kBoxBase, kBoxBase), kBoxBase * s, kBoxBase * s);
            }
            case Base::TrackV:
            case Base::TrackH:
            case Base::Knob: return captureScroller(host, k);
            case Base::Close:
            case Base::Mini:
            case Base::Zoom: {
                NSWindowButton which = k.kind == Base::Close  ? NSWindowCloseButton
                                       : k.kind == Base::Mini ? NSWindowMiniaturizeButton
                                                              : NSWindowZoomButton;
                NSButton* b = [NSWindow standardWindowButton:which
                                                forStyleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable];
                const int cell = kLight + 2 * kLightMargin;
                MW3ThemeHostView* group = [[MW3ThemeHostView alloc] initWithFrame:NSZeroRect];
                group->_mw3Hover = (f & fHot) != 0;
                b.frame = NSMakeRect(kLightMargin, kLightMargin, kLight, kLight);
                [group addSubview:b];
                apply(b, f);
                const int px = (int)std::lround((double)cell * k.target / kLight * s);
                return snap(host, group, NSMakeRect(0, 0, cell, cell), px, px);
            }
        }
        return {};
    }

    // NSScroller is layer based and invisible to cacheDisplayInRect:, but its classic
    // drawing entry points still paint into the current context.
    Image captureScroller(MW3ThemeHostView* host, const BaseKey& k) {
        const bool horizontal = k.kind == Base::TrackH;
        const int length = 100, s = k.scale;
        NSSize z = horizontal ? NSMakeSize(length, kScrollerWidth) : NSMakeSize(kScrollerWidth, length);
        NSScroller* sc = [[NSScroller alloc] initWithFrame:NSMakeRect(0, 0, z.width, z.height)];
        sc.scrollerStyle = NSScrollerStyleLegacy;
        sc.controlSize = NSControlSizeRegular;
        sc.knobProportion = 0.4;
        sc.doubleValue = 0.5;
        sc.enabled = YES;
        [host addSubview:sc];
        id imp = nil;
        @try {
            imp = [sc valueForKey:@"scrollerImp"];
        } @catch (NSException*) {
        }
        if (imp) sendIf<void, double>(imp, "setUiStateTransitionProgress:", k.flags & fHot ? 1.0 : 0.0);
        NSBitmapImageRep* rep = newRep(z, (int)z.width * s, (int)z.height * s);
        CGContextRef cg = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep].CGContext;
        CGContextTranslateCTM(cg, 0, z.height);
        CGContextScaleCTM(cg, 1, -1);
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:cg flipped:YES];
        [sc.effectiveAppearance performAsCurrentDrawingAppearance:^{
          if (k.kind == Base::Knob)
              [sc drawKnob];
          else
              [sc drawKnobSlotInRect:sc.bounds highlight:NO];
        }];
        [NSGraphicsContext restoreGraphicsState];
        [sc removeFromSuperview];
        return fromRep(rep);
    }
};

// ---------------------------------------------------------------------------
// Shared state

struct Palette {
    Metrics m;
    RGBA label, secondary, tertiary, separator, focus, accent, windowBg;
    bool dark;
};

struct Entry {
    uint64_t key;
    ImagePtr img;
};

struct Shared {
    std::mutex mu;
    std::function<void(std::function<void()>)> executor;
    std::function<void()> onChange;
    std::unordered_map<uint64_t, ImagePtr> bases;
    std::list<Entry> lru;  // front = most recent
    std::unordered_map<uint64_t, std::list<Entry>::iterator> index;
    size_t bytes = 0;
    uint64_t generation = 0;
    std::atomic<bool> dark{false};
    std::atomic<const Palette*> palette[2] = {nullptr, nullptr};
    std::atomic<uint64_t> hits{0}, misses{0}, captures{0};
    bool observing = false;  // main thread only
};
constexpr size_t kMaxBytes = 48u << 20;
constexpr size_t kMaxEntries = 4096;

Shared& shared() {
    static Shared* s = new Shared;  // never destroyed: other threads may outlive main()
    return *s;
}

void installObservers() {
    Shared& g = shared();
    if (g.observing) return;
    g.observing = true;
    void (^changed)(NSNotification*) = ^(NSNotification*) {
      invalidate();
      std::function<void()> cb;
      {
          std::lock_guard<std::mutex> l(shared().mu);
          cb = shared().onChange;
      }
      if (cb) cb();
    };
    [NSNotificationCenter.defaultCenter addObserverForName:NSSystemColorsDidChangeNotification
                                                    object:nil
                                                     queue:nil
                                                usingBlock:changed];
    [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                    object:nil
                     queue:nil
                usingBlock:changed];
}

// Runs fn on the main thread and returns when it is done. Never call with g.mu held.
void onMain(const std::function<void()>& fn) {
    shared().captures++;
    std::function<void()> body = [&fn, &body] {
        if (!pthread_main_np()) {
            // The executor ran us in place on a worker thread. AppKit would throw.
            static std::once_flag once;
            std::call_once(once, [] {
                fprintf(stderr, "theme: artwork requested off the main thread; call theme::prewarm() on the main "
                                "thread first. Waiting for the main queue.\n");
            });
            dispatch_sync(dispatch_get_main_queue(), ^{
              body();
            });
            return;
        }
        @autoreleasepool {
            installObservers();
            fn();
        }
    };
    if (pthread_main_np()) {
        body();
        return;
    }
    std::function<void(std::function<void()>)> ex;
    {
        std::lock_guard<std::mutex> l(shared().mu);
        ex = shared().executor;
    }
    if (!ex) {
        dispatch_sync(dispatch_get_main_queue(), ^{
          body();
        });
        return;
    }
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    ex([&body, done] {
        body();
        dispatch_semaphore_signal(done);
    });
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);  // executor may be asynchronous
}

ImagePtr base(const BaseKey& k) {
    Shared& g = shared();
    const uint64_t key = k.packed();
    uint64_t gen;
    {
        std::lock_guard<std::mutex> l(g.mu);
        auto it = g.bases.find(key);
        if (it != g.bases.end()) return it->second;
        gen = g.generation;
    }
    ImagePtr img;
    onMain([&] { img = std::make_shared<const Image>(AppKitHost::get().capture(k)); });
    std::lock_guard<std::mutex> l(g.mu);
    if (gen == g.generation) {
        if (g.bases.size() > 2048) g.bases.clear();
        g.bases[key] = img;
    }
    return img;
}

RGBA resolve(NSColor* c) {
    NSColor* q = [c colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (!q) return {};
    return {q.redComponent, q.greenComponent, q.blueComponent, q.alphaComponent};
}

const Palette* buildPalette(bool dark) {  // main thread
    Palette* p = new Palette();           // leaked on purpose, metrics() hands out references
    p->dark = dark;
    NSAppearance* ap = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    [ap performAsCurrentDrawingAppearance:^{
      RGBA win = resolve(NSColor.windowBackgroundColor);
      win.a = 1;
      auto flat = [&](NSColor* c) { return pack(over(resolve(c), win)); };
      p->windowBg = win;
      p->label = resolve(NSColor.labelColor);
      p->secondary = resolve(NSColor.secondaryLabelColor);
      p->tertiary = resolve(NSColor.tertiaryLabelColor);
      p->separator = resolve(NSColor.separatorColor);
      p->focus = resolve(NSColor.keyboardFocusIndicatorColor);
      p->accent = resolve(NSColor.controlAccentColor);
      Metrics& m = p->m;
      m.accent = flat(NSColor.controlAccentColor);
      m.selection = flat(NSColor.selectedContentBackgroundColor);
      m.selectionInactive = flat(NSColor.unemphasizedSelectedContentBackgroundColor);
      m.selText = pack(over(resolve(NSColor.alternateSelectedControlTextColor), fromPremul(m.selection)));
      m.controlText = flat(NSColor.controlTextColor);
      m.disabledText = flat(NSColor.disabledControlTextColor);
      m.secondaryText = flat(NSColor.secondaryLabelColor);
      m.windowBg = pack(win);
      m.controlBg = flat(NSColor.controlBackgroundColor);
      m.separator = flat(NSColor.separatorColor);
      m.gridline = flat(NSColor.gridColor);
      m.textSelection = flat(NSColor.selectedTextBackgroundColor);
      m.focusRing = flat(NSColor.keyboardFocusIndicatorColor);
      m.appWorkspace = pack(over({0, 0, 0, dark ? 0.35 : 0.10}, win));
    }];
    Metrics& m = p->m;
    // What a field really looks like on this OS wins over the palette colour.
    AppKitHost& host = AppKitHost::get();
    uint32_t field = centrePixel(host.capture({Base::Text, 0, fActive, 0, 2, dark}));
    if (field >> 24) m.controlBg = pack(over(fromPremul(field), p->windowBg));
    uint32_t track = centrePixel(host.capture({Base::TrackV, 0, 0, 0, 2, dark}));
    m.scrollTrack = track >> 24 ? pack(over(fromPremul(track), p->windowBg)) : m.windowBg;

    m.scrollbarWidth = (int)std::lround([NSScroller scrollerWidthForControlSize:NSControlSizeRegular
                                                                  scrollerStyle:NSScrollerStyleLegacy]);
    NSRect fr = [NSWindow frameRectForContentRect:NSMakeRect(0, 0, 100, 100) styleMask:NSWindowStyleMaskTitled];
    m.titlebarHeight = (int)std::lround(fr.size.height - 100);
    m.checkboxSize = m.radioSize = 14;
    NSButton* push = [NSButton buttonWithTitle:@"OK" target:nil action:nil];
    m.pushButtonHeight = (int)std::lround(push.fittingSize.height);
    m.textFieldHeight = (int)std::lround([NSTextField textFieldWithString:@"X"].fittingSize.height);
    m.comboHeight = (int)std::lround([[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO].fittingSize.height);
    m.systemFontSize = (float)NSFont.systemFontSize;
    m.smallSystemFontSize = (float)NSFont.smallSystemFontSize;
    m.mdiTitlebarHeight = 24;
    m.trafficLightSize = kLight;
    m.trafficLightSpacing = 23;
    return p;
}

const Palette& palette() {
    Shared& g = shared();
    const bool dark = g.dark;
    if (const Palette* p = g.palette[dark].load(std::memory_order_acquire)) return *p;
    const Palette* built = nullptr;
    onMain([&] { built = buildPalette(dark); });
    g.palette[dark].store(built, std::memory_order_release);
    return *built;
}

// ---------------------------------------------------------------------------
// Composition (any thread)

uint8_t sizeClass(int h) { return h <= 16 ? 2 : h <= 21 ? 1 : 0; }

double cornerRadius(int h) {
    double r = 6 - sizeClass(h);
    return std::min(r, h * 0.3);
}

struct Ctx {
    State st;
    int w, h, s;  // points, scale
    bool dark;
    const Palette& pal;
    uint8_t flags(uint8_t extra = 0) const {
        return (uint8_t)((st.pressed ? fPressed : 0) | (st.disabled ? fDisabled : 0) | extra);
    }
    ImagePtr get(Base b, uint8_t size, uint8_t f, uint8_t target = 0) const {
        return base({b, size, f, target, (uint8_t)s, dark});
    }
};

Image drawButton(const Ctx& c, bool isDefault) {
    const uint8_t sz = sizeClass(c.h);
    ImagePtr b = c.get(isDefault ? Base::Default : Base::Button, sz,
                       c.flags(isDefault && c.st.windowActive ? fActive : 0));
    if (c.w >= 16 && c.h >= kButtonBase[sz].h) return stretch(*b, c.w * c.s, c.h * c.s);
    // Below what the native bezel can do: same fill, proportionally tighter corners.
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (cv.c) cv.fillRound(CGRectMake(0, 0, c.w, c.h), std::min(4.0, std::min(c.w, c.h) * 0.3), fromPremul(centrePixel(*b)));
    return out;
}

// Reduces a field image to its border line. The line comes out opaque, so blitting the
// overlay on top of the frame it belongs to does not darken it.
void isolateBorder(Image& im, uint32_t edge, const Palette& pal) {
    const uint32_t line = pack(over(fromPremul(edge), pal.windowBg));
    auto diff = [](uint32_t a, uint32_t b) {
        int d = 0;
        for (int s = 0; s < 24; s += 8) d += std::abs((int)((a >> s) & 255) - (int)((b >> s) & 255));
        return d;
    };
    const uint32_t fill = pal.m.controlBg;
    const double edgeAlpha = std::max(edge >> 24, 1u), contrast = std::max(diff(line, fill), 1);
    for (uint32_t& p : im.px) {
        // Outside the line the capture fades to nothing, inside it fades to the fill.
        double cov = (p >> 24) <= (edge >> 24) ? (p >> 24) / edgeAlpha
                                               : diff(pack(over(fromPremul(p), pal.windowBg)), fill) / contrast;
        RGBA k = fromPremul(line);
        k.a = cov < 0.06 ? 0 : std::min(cov, 1.0);
        p = pack(k);
    }
}

Image drawField(const Ctx& c, uint8_t sz, bool overlayOnly) {
    ImagePtr b = c.get(Base::Text, sz, c.flags());
    const uint32_t inside = centrePixel(*b), fillPx = c.pal.m.controlBg;
    Image out;
    if (c.w >= 18 && c.h >= 14) {
        out = stretch(*b, c.w * c.s, c.h * c.s);
        if (overlayOnly) {
            isolateBorder(out, out.px[(size_t)(out.w / 2)], c.pal);
        } else {
            for (uint32_t& p : out.px)
                if (nearlyEqual(p, inside, 2)) p = fillPx;
        }
    } else {
        out = makeImage(c.w * c.s, c.h * c.s);
        Canvas cv(out, c.s);
        if (!cv.c) return out;
        CGRect r = CGRectMake(0, 0, c.w, c.h);
        double rad = std::min(4.0, std::min(c.w, c.h) * 0.3);
        if (!overlayOnly) cv.fillRound(r, rad, fromPremul(fillPx));
        cv.ring(r, rad, 1, withAlpha(c.pal.separator, 1.6));
    }
    return out;
}

void chevron(const Canvas& cv, double cx, double cy, double half, double weight, int dir, RGBA k) {
    // dir: 0 up, 1 down, 2 left, 3 right
    const double d = half * 0.52;
    CGContextSaveGState(cv.c);
    CGContextTranslateCTM(cv.c, cx, cy);
    static const double angle[4] = {0, M_PI, -M_PI_2, M_PI_2};
    CGContextRotateCTM(cv.c, angle[dir]);
    CGContextSetLineCap(cv.c, kCGLineCapRound);
    CGContextSetLineJoin(cv.c, kCGLineJoinRound);
    CGContextSetLineWidth(cv.c, weight);
    cv.stroke(k);
    CGContextMoveToPoint(cv.c, -half, d);
    CGContextAddLineToPoint(cv.c, 0, -d);
    CGContextAddLineToPoint(cv.c, half, d);
    CGContextStrokePath(cv.c);
    CGContextRestoreGState(cv.c);
}

RGBA glyphColor(const Ctx& c) { return c.st.disabled ? c.pal.tertiary : c.pal.label; }

Image drawCombo(const Ctx& c) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    // Native: the button sits inside the field with a little air around it.
    const int inset = c.h >= 22 ? 4 : c.h >= 17 ? 3 : c.h >= 12 ? 2 : 0;
    const int bw = std::max(c.w - 2 * std::min(inset, c.w / 6), 1), bh = std::max(c.h - 2 * inset, 1);
    ImagePtr b = c.get(Base::Button, 1, c.flags());
    Image bezel;
    if (bw >= 16 && bh >= kButtonBase[1].h) {
        bezel = stretch(*b, bw * c.s, bh * c.s);
    } else {
        bezel = makeImage(bw * c.s, bh * c.s);
        Canvas bc(bezel, c.s);
        if (bc.c)
            bc.fillRound(CGRectMake(0, 0, bw, bh), std::min(5.0, std::min(bw, bh) * 0.3), fromPremul(centrePixel(*b)));
    }
    composite(out.px.data(), out.w, out.h, out.w, bezel, (out.w - bezel.w) / 2, (out.h - bezel.h) / 2);
    Canvas cv(out, c.s);
    const double half = std::min(2.9, std::min(bw, bh) * 0.24);
    if (cv.c && half > 1) chevron(cv, c.w / 2.0, c.h / 2.0, half, std::min(1.7, half * 0.58), 1, glyphColor(c));
    return out;
}

Image drawPopup(const Ctx& c) {
    Image out = drawButton(c, false);
    const uint8_t sz = sizeClass(c.h);
    if (c.w < 28 || c.h < 10) {
        Canvas cv(out, c.s);
        const double half = std::min({2.9, c.w * 0.24, c.h * 0.24});
        if (cv.c && half > 1) chevron(cv, c.w / 2.0, c.h / 2.0, half, std::min(1.7, half * 0.58), 1, glyphColor(c));
        return out;
    }
    // Lift the chevrons (with the bezel fill under them) out of a native capture: the
    // area where it differs from an empty button of the same size.
    ImagePtr p = c.get(Base::Popup, sz, c.flags());
    Image plain = stretch(*c.get(Base::Button, sz, c.flags()), p->w, p->h);
    int x0 = p->w, y0 = p->h, x1 = -1, y1 = -1;
    for (int y = 0; y < p->h; ++y)
        for (int x = p->w / 2; x < p->w; ++x) {
            size_t i = (size_t)y * (size_t)p->w + (size_t)x;
            if (!nearlyEqual(p->px[i], plain.px[i], 3)) {
                x0 = std::min(x0, x), x1 = std::max(x1, x);
                y0 = std::min(y0, y), y1 = std::max(y1, y);
            }
        }
    if (x1 < x0) return out;
    const int dx = out.w - p->w, dy = (out.h - p->h) / 2;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            int ox = x + dx, oy = y + dy;
            if (ox >= 0 && oy >= 0 && ox < out.w && oy < out.h)
                out.px[(size_t)oy * (size_t)out.w + (size_t)ox] = p->px[(size_t)y * (size_t)p->w + (size_t)x];
        }
    return out;
}

Image centred(const Image& glyph, int pw, int ph) {
    Image out = makeImage(pw, ph);
    composite(out.px.data(), pw, ph, pw, glyph, (int)std::floor((pw - glyph.w) / 2.0),
              (int)std::floor((ph - glyph.h) / 2.0));
    return out;
}

Image shrink(const Image& src, int side) {
    Image out = makeImage(side, side);
    if (src.px.empty()) return out;
    Image copy = src;  // CGBitmapContextCreateImage wants a writable backing store
    Canvas from(copy, 1), to(out, 1);
    if (!from.c || !to.c) return out;
    CGImageRef im = CGBitmapContextCreateImage(from.c);
    CGContextConcatCTM(to.c, CGAffineTransformInvert(CGContextGetCTM(to.c)));
    CGContextSetInterpolationQuality(to.c, kCGInterpolationHigh);
    CGContextDrawImage(to.c, CGRectMake(0, 0, side, side), im);
    CGImageRelease(im);
    return out;
}

Image drawCheck(const Ctx& c, Base kind) {
    const int d = std::min({c.w, c.h, 16});
    // Only sizes that prewarm() captures; smaller cells are scaled down from those.
    const int target = d >= 16 ? 16 : d == 13 ? 13 : 14;
    const uint8_t sz = target == 16 ? 0 : 1;
    const bool on = c.st.checked || c.st.mixed;
    uint8_t f = c.flags();
    if (c.st.mixed)
        f |= fMixed;
    else if (c.st.checked)
        f |= fChecked;
    if (on && c.st.windowActive) f |= fActive;
    ImagePtr b = c.get(kind, sz, f, (uint8_t)target);
    return centred(d < 13 ? shrink(*b, d * c.s) : *b, c.w * c.s, c.h * c.s);
}

Image drawLight(const Ctx& c, Base kind) {
    const int d = std::min(c.w, c.h);
    uint8_t f = c.flags();
    if (c.st.windowActive) f |= fActive;
    if (c.st.hot) f |= fHot;
    ImagePtr b = c.get(kind, 0, f, kLight);
    if (d >= kLight) return centred(*b, c.w * c.s, c.h * c.s);
    int side = b->w * d / kLight;
    side -= (d * c.s - side) & 1;  // same parity as the cell, else it sits half a pixel off
    return centred(shrink(*b, side), c.w * c.s, c.h * c.s);
}

Image drawBox(const Ctx& c) {
    ImagePtr b = c.get(Base::Box, 0, 0);
    if (c.w >= kBoxBase && c.h >= kBoxBase) return stretch(*b, c.w * c.s, c.h * c.s);
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (cv.c) cv.fillRound(CGRectMake(0, 0, c.w, c.h), std::min(11.0, std::min(c.w, c.h) * 0.3), fromPremul(centrePixel(*b)));
    return out;
}

Image drawTrack(const Ctx& c, bool horizontal) {
    ImagePtr b = c.get(horizontal ? Base::TrackH : Base::TrackV, 0, 0);
    Image out = stretch(*b, c.w * c.s, c.h * c.s);
    // Translucent in dark mode; opaque here so arrows can be blitted over a full track.
    const uint32_t bg = c.pal.m.windowBg;
    for (uint32_t& p : out.px) p = blend(p, bg);
    return out;
}

Image drawKnob(const Ctx& c, bool horizontal) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    if (c.st.disabled) return out;
    ImagePtr b = c.get(Base::Knob, 0, c.st.hot || c.st.pressed ? fHot : 0);
    // Knob column centre in the native 17 pt scroller is x = 9.
    uint32_t px = b->px[(size_t)(b->h / 2) * (size_t)b->w + (size_t)(9 * c.s)];
    RGBA k = px >> 24 ? fromPremul(px) : withAlpha(c.pal.label, 0.3);
    if (c.st.pressed) k = c.dark ? withAlpha(k, 1.15) : RGBA{k.r * 0.88, k.g * 0.88, k.b * 0.88, k.a};
    const int across = horizontal ? c.h : c.w, along = horizontal ? c.w : c.h;
    const int thick = std::clamp((int)std::lround(across * 8.0 / kScrollerWidth), 2, 10);
    const int side = std::max((across - thick + 1) / 2, 0);  // 17 -> 5, as native
    const int end = along >= 2 * thick + 4 ? 2 : along > thick + 2 ? 1 : 0;
    CGRect r = CGRectMake(side, end, thick, along - 2 * end);
    if (horizontal) r = CGRectMake(end, side, along - 2 * end, thick);
    Canvas cv(out, c.s);
    if (cv.c) cv.fillRound(r, thick / 2.0, k);
    return out;
}

Image drawArrow(const Ctx& c, int dir) {
    Image out = drawTrack(c, dir >= 2);
    Canvas cv(out, c.s);
    if (!cv.c) return out;
    const double m = std::min(c.w, c.h);
    if ((c.st.pressed || c.st.hot) && !c.st.disabled && m >= 9) {
        const double d = m - 4;
        cv.fillRound(CGRectMake((c.w - d) / 2 + (dir < 2 ? 0.5 : 0), (c.h - d) / 2 + (dir < 2 ? 0 : 0.5), d, d),
                     std::min(4.0, d * 0.3), withAlpha(c.pal.label, c.st.pressed ? 0.16 : 0.07));
    }
    RGBA k = c.st.disabled ? withAlpha(c.pal.tertiary, 0.7) : c.st.pressed ? c.pal.label : c.pal.secondary;
    // Half a point towards the far side of the hairline keeps it on the knob's axis.
    chevron(cv, c.w / 2.0 + (dir < 2 ? 0.5 : 0), c.h / 2.0 + (dir < 2 ? 0 : 0.5), std::clamp(m * 0.2, 1.5, 4.0),
            std::clamp(m * 0.095, 1.0, 1.8), dir, k);
    return out;
}

constexpr double kCaptionRadius = 9;
RGBA captionLine(const Ctx& c) { return withAlpha(c.pal.label, c.dark ? 0.26 : 0.2); }

Image drawCaption(const Ctx& c) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (!cv.c) return out;
    const double hair = 1.0 / c.s, rad = std::min(kCaptionRadius, c.h * 0.45);
    RGBA bg = c.st.windowActive ? c.pal.windowBg
                                : over({c.dark ? 1.0 : 0, c.dark ? 1.0 : 0, c.dark ? 1.0 : 0, 0.035}, c.pal.windowBg);
    CGRect shape = CGRectMake(0, 0, c.w, c.h + rad);  // only the top corners are round
    cv.fillRound(shape, rad, bg);
    cv.ring(shape, rad, hair, captionLine(c));
    // Separator line, one device pixel like the native title bar.
    cv.fill(withAlpha(c.pal.separator, 1.0));
    CGContextFillRect(cv.c, CGRectMake(hair, c.h - hair, c.w - 2 * hair, hair));
    return out;
}

Image drawRow(const Ctx& c, bool menu) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    const Metrics& m = c.pal.m;
    uint32_t k = c.st.disabled ? m.selectionInactive : menu ? m.accent : c.st.windowActive ? m.selection : m.selectionInactive;
    if (cv.c) cv.fillRound(CGRectMake(0, 0, c.w, c.h), std::min(5.0, std::min(c.w, c.h) * 0.3), fromPremul(k));
    return out;
}

Image drawFocus(const Ctx& c) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (!cv.c) return out;
    const double t = 3.5;  // native ring thickness
    // Around a field the ring replaces the border instead of sitting outside it.
    const double in = kFocusRingOutset - t + (c.st.checked ? kFieldBorder : 0);
    CGRect r = CGRectInset(CGRectMake(0, 0, c.w, c.h), in, in);
    if (CGRectIsNull(r)) return out;
    const int inner = c.h - 2 * kFocusRingOutset;
    const double rad = c.st.mixed ? c.h : cornerRadius(std::max(inner, 1)) + t - (c.st.checked ? 0.5 : 0);
    cv.ring(r, std::min({rad, r.size.width / 2, r.size.height / 2}), t, c.pal.focus);
    return out;
}

Image drawGrip(const Ctx& c) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (!cv.c) return out;
    cv.fill(fromPremul(c.pal.m.scrollTrack));
    CGContextFillRect(cv.c, CGRectMake(0, 0, c.w, c.h));
    if (c.st.disabled) return out;
    const double m = std::min(c.w, c.h);
    CGContextSetLineCap(cv.c, kCGLineCapRound);
    CGContextSetLineWidth(cv.c, 1);
    cv.stroke(withAlpha(c.pal.secondary, 0.6));
    for (int i = 0; i < 3; ++i) {
        const double d = m * (0.24 + 0.2 * i);
        CGContextMoveToPoint(cv.c, c.w - 3 - d, c.h - 3);
        CGContextAddLineToPoint(cv.c, c.w - 3, c.h - 3 - d);
    }
    CGContextStrokePath(cv.c);
    return out;
}

Image drawOutlineBox(const Ctx& c) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (cv.c) cv.ring(CGRectMake(0, 0, c.w, c.h), std::min(8.0, std::min(c.w, c.h) * 0.3), 1, withAlpha(c.pal.separator, 1.2));
    return out;
}

void innerFocus(const Ctx& c, Image& out, double rad, bool onAccent) {
    Canvas cv(out, c.s);
    if (!cv.c) return;
    const double t = std::min(2.0, std::min(c.w, c.h) / 4.0), in = onAccent ? t : 0;
    CGRect r = CGRectInset(CGRectMake(0, 0, c.w, c.h), in, in);
    if (CGRectIsNull(r)) return;
    cv.ring(r, std::max(rad - in, 0.0), onAccent ? t / 2 : t,
            onAccent ? withAlpha(fromPremul(c.pal.m.selText), 0.75) : withAlpha(c.pal.accent, 0.75));
}

Image drawMdiFrame(const Ctx& c) {
    Image out = makeImage(c.w * c.s, c.h * c.s);
    Canvas cv(out, c.s);
    if (!cv.c) return out;
    // Same corners and line as MdiTitlebar; the bottom corners are square because
    // Win16 apps paint right into them.
    const double hair = 1.0 / c.s, rad = std::min(kCaptionRadius, c.h * 0.45);
    RGBA k = captionLine(c);
    CGContextClipToRect(cv.c, CGRectMake(0, 0, c.w, c.h - hair));
    cv.ring(CGRectMake(0, 0, c.w, c.h + 2 * rad), rad, hair, k);
    CGContextResetClip(cv.c);
    cv.fill(k);
    CGContextFillRect(cv.c, CGRectMake(0, c.h - hair, c.w, hair));
    return out;
}

Image compose(Part part, State st, int w, int h, int s, const Palette& pal) {
    Ctx c{st, w, h, s, pal.dark, pal};
    Image out;
    switch (part) {
        case Part::PushButton: out = drawButton(c, false); break;
        case Part::DefaultButton: out = drawButton(c, true); break;
        case Part::Checkbox: out = drawCheck(c, Base::Check); break;
        case Part::Radio: out = drawCheck(c, Base::Radio); break;
        case Part::TextField: out = drawField(c, sizeClass(h), false); break;
        case Part::ListFrame: out = drawField(c, 2, false); break;
        case Part::FrameOverlay: out = drawField(c, st.mixed ? sizeClass(h) : 2, true); break;
        case Part::PopUpButton: out = drawPopup(c); break;
        case Part::ComboButton: out = drawCombo(c); break;
        case Part::GroupBox: out = drawBox(c); break;
        case Part::GroupBoxOutline: out = drawOutlineBox(c); break;
        case Part::ScrollTrackV: out = drawTrack(c, false); break;
        case Part::ScrollTrackH: out = drawTrack(c, true); break;
        case Part::ScrollKnobV: out = drawKnob(c, false); break;
        case Part::ScrollKnobH: out = drawKnob(c, true); break;
        case Part::ScrollArrowUp: out = drawArrow(c, 0); break;
        case Part::ScrollArrowDown: out = drawArrow(c, 1); break;
        case Part::ScrollArrowLeft: out = drawArrow(c, 2); break;
        case Part::ScrollArrowRight: out = drawArrow(c, 3); break;
        case Part::TitleClose: out = drawLight(c, Base::Close); break;
        case Part::TitleMinimize: out = drawLight(c, Base::Mini); break;
        case Part::TitleZoom: out = drawLight(c, Base::Zoom); break;
        case Part::MdiTitlebar: out = drawCaption(c); break;
        case Part::MdiFrame: out = drawMdiFrame(c); break;
        case Part::SelectionRow: out = drawRow(c, false); break;
        case Part::MenuSelection: out = drawRow(c, true); break;
        case Part::FocusRing: out = drawFocus(c); break;
        case Part::SizeGrip: out = drawGrip(c); break;
        case Part::Count: break;
    }
    if (st.focused)
        innerFocus(c, out, part == Part::ListFrame ? 5 : cornerRadius(h) + (part == Part::TextField ? 1 : 0),
                   part == Part::DefaultButton && st.windowActive);
    return out;
}

// Drops the flags a part does not react to, so they do not split the cache.
State normalise(Part part, State s) {
    enum { P = 1, D = 2, F = 4, C = 8, M = 16, A = 32, H = 64 };
    int keep = 0;
    switch (part) {
        case Part::PushButton:
        case Part::PopUpButton: keep = P | D | F; break;
        case Part::DefaultButton: keep = P | D | F | A; break;
        case Part::Checkbox: keep = P | D | C | M | A; break;
        case Part::Radio: keep = P | D | C | A; break;
        case Part::TextField:
        case Part::ListFrame: keep = D | F; break;
        case Part::FrameOverlay: keep = D | M; break;
        case Part::ComboButton: keep = P | D; break;
        case Part::ScrollKnobV:
        case Part::ScrollKnobH:
        case Part::ScrollArrowUp:
        case Part::ScrollArrowDown:
        case Part::ScrollArrowLeft:
        case Part::ScrollArrowRight: keep = P | D | H; break;
        case Part::TitleClose:
        case Part::TitleMinimize:
        case Part::TitleZoom: keep = P | D | A | H; break;
        case Part::MdiTitlebar: keep = A; break;
        case Part::SelectionRow: keep = A | D; break;
        case Part::MenuSelection:
        case Part::SizeGrip: keep = D; break;
        case Part::FocusRing: keep = M | C; break;
        case Part::GroupBox:
        case Part::GroupBoxOutline:
        case Part::MdiFrame:
        case Part::ScrollTrackV:
        case Part::ScrollTrackH:
        case Part::Count: break;
    }
    State r;
    r.pressed = (keep & P) && s.pressed && !s.disabled;
    r.disabled = (keep & D) && s.disabled;
    r.focused = (keep & F) && s.focused && !s.disabled;
    r.mixed = (keep & M) && s.mixed;
    r.checked = (keep & C) && s.checked && !r.mixed;
    r.windowActive = (keep & A) ? s.windowActive : true;
    r.hot = (keep & H) && s.hot && !s.disabled;
    if ((part == Part::Checkbox || part == Part::Radio) && !r.checked && !r.mixed) r.windowActive = true;
    return r;
}

std::vector<BaseKey> allBases(int scale, bool dark) {
    std::vector<BaseKey> v;
    auto add = [&](Base b, int size, int flags, int target = 0) {
        v.push_back({b, (uint8_t)size, (uint8_t)flags, (uint8_t)target, (uint8_t)scale, dark});
    };
    for (int size = 0; size < 3; ++size) {
        for (int f : {0, (int)fPressed, (int)fDisabled}) {
            add(Base::Button, size, f);
            add(Base::Popup, size, f);
            add(Base::Default, size, f);
            add(Base::Default, size, f | fActive);
        }
        add(Base::Text, size, 0);
        add(Base::Text, size, fDisabled);
    }
    for (auto [target, size] : {std::pair{13, 1}, std::pair{14, 1}, std::pair{16, 0}})
        for (int f : {0, (int)fPressed, (int)fDisabled}) {
            for (Base b : {Base::Check, Base::Radio}) {
                add(b, size, f, target);
                add(b, size, f | fChecked, target);
                add(b, size, f | fChecked | fActive, target);
            }
            add(Base::Check, size, f | fMixed, target);
            add(Base::Check, size, f | fMixed | fActive, target);
        }
    for (Base b : {Base::Close, Base::Mini, Base::Zoom})
        for (int a : {0, (int)fActive})
            for (int f : {0, (int)fDisabled, (int)fHot, (int)fPressed, (int)(fPressed | fHot)}) add(b, 0, a | f, kLight);
    add(Base::Box, 0, 0);
    add(Base::TrackV, 0, 0);
    add(Base::TrackH, 0, 0);
    add(Base::Knob, 0, 0);
    add(Base::Knob, 0, fHot);
    return v;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API

std::shared_ptr<const Image> render(Part part, State state, int w, int h, int scale) {
    static const ImagePtr empty = std::make_shared<const Image>();
    scale = std::clamp(scale, 1, 4);
    if (w <= 0 || h <= 0 || w > 32767 || h > 32767 || part >= Part::Count) return empty;
    if ((int64_t)w * h * scale * scale > (int64_t)100 << 20) return empty;
    state = normalise(part, state);

    Shared& g = shared();
    const Palette& pal = palette();
    const uint64_t bits = (uint64_t)state.pressed | (uint64_t)state.disabled << 1 | (uint64_t)state.focused << 2 |
                          (uint64_t)state.checked << 3 | (uint64_t)state.mixed << 4 | (uint64_t)state.windowActive << 5 |
                          (uint64_t)state.hot << 6;
    const uint64_t key = (uint64_t)w | (uint64_t)h << 16 | (uint64_t)scale << 32 | (uint64_t)part << 36 | bits << 44 |
                         (uint64_t)pal.dark << 52;
    uint64_t gen;
    {
        std::lock_guard<std::mutex> l(g.mu);
        auto it = g.index.find(key);
        if (it != g.index.end()) {
            g.lru.splice(g.lru.begin(), g.lru, it->second);
            g.hits++;
            return it->second->img;
        }
        gen = g.generation;
    }
    g.misses++;
    auto img = std::make_shared<const Image>(compose(part, state, w, h, scale, pal));
    const size_t size = img->px.size() * 4;

    std::lock_guard<std::mutex> l(g.mu);
    if (gen != g.generation || size > kMaxBytes / 2 || g.index.count(key)) return img;
    g.lru.push_front({key, img});
    g.index[key] = g.lru.begin();
    g.bytes += size;
    while (g.bytes > kMaxBytes || g.lru.size() > kMaxEntries) {
        const Entry& e = g.lru.back();
        g.bytes -= e.img->px.size() * 4;
        g.index.erase(e.key);
        g.lru.pop_back();
    }
    return img;
}

const Metrics& metrics() { return palette().m; }

void setDarkMode(bool dark) { shared().dark = dark; }
bool darkMode() { return shared().dark; }

void setMainExecutor(std::function<void(std::function<void()>)> executor) {
    std::lock_guard<std::mutex> l(shared().mu);
    shared().executor = std::move(executor);
}

void setOnChange(std::function<void()> callback) {
    std::lock_guard<std::mutex> l(shared().mu);
    shared().onChange = std::move(callback);
}

void invalidate() {
    Shared& g = shared();
    std::lock_guard<std::mutex> l(g.mu);
    g.generation++;
    g.bases.clear();
    g.index.clear();
    g.lru.clear();
    g.bytes = 0;
    g.palette[0] = nullptr;  // old ones stay allocated, callers may hold references
    g.palette[1] = nullptr;
}

static bool prewarmUpTo(int scale, size_t limit) {
    Shared& g = shared();
    scale = std::clamp(scale, 1, 4);
    const bool dark = palette().dark;
    std::vector<BaseKey> todo;
    uint64_t gen;
    {
        std::lock_guard<std::mutex> l(g.mu);
        gen = g.generation;
        for (const BaseKey& k : allBases(scale, dark))
            if (!g.bases.count(k.packed())) todo.push_back(k);
    }
    if (todo.empty()) return false;
    const bool more = todo.size() > limit;
    if (more) todo.resize(limit);
    std::vector<ImagePtr> imgs(todo.size());
    onMain([&] {
        for (size_t i = 0; i < todo.size(); ++i)
            @autoreleasepool {
                imgs[i] = std::make_shared<const Image>(AppKitHost::get().capture(todo[i]));
            }
    });
    std::lock_guard<std::mutex> l(g.mu);
    if (gen != g.generation) return more;
    for (size_t i = 0; i < todo.size(); ++i) g.bases[todo[i].packed()] = imgs[i];
    return more;
}
void prewarm(int scale) { prewarmUpTo(scale, SIZE_MAX); }
bool prewarmStep(int scale) { return prewarmUpTo(scale, 2); }

void composite(uint32_t* dst, int dstW, int dstH, int dstStride, const Image& src, int x, int y, const int* clip) {
    int l = std::max(x, 0), t = std::max(y, 0), r = std::min(x + src.w, dstW), b = std::min(y + src.h, dstH);
    if (clip) l = std::max(l, clip[0]), t = std::max(t, clip[1]), r = std::min(r, clip[2]), b = std::min(b, clip[3]);
    for (int j = t; j < b; ++j) {
        const uint32_t* s = &src.px[(size_t)(j - y) * (size_t)src.w];
        uint32_t* d = dst + (ptrdiff_t)j * dstStride;
        for (int i = l; i < r; ++i) d[i] = blend(s[i - x], d[i]);
    }
}

Stats stats() {
    Shared& g = shared();
    std::lock_guard<std::mutex> l(g.mu);
    return {g.hits, g.misses, g.captures, g.bytes, g.lru.size()};
}

}  // namespace theme
