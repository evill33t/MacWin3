// Contact sheet, self checks and timings for src/platform/mac/theme.{h,mm}.
//
// Build and run (from the project root):
//   clang++ -std=c++20 -fobjc-arc -Wall -O2 -framework Cocoa
//       src/platform/mac/theme.mm tests/theme_sheet.mm -o /tmp/theme_sheet   (one line)
//   /tmp/theme_sheet [output-directory]        default: macwin3-theme-sheet in the temporary folder
//
// Writes theme_sheet_light.png, theme_sheet_dark.png (all parts, states and sizes),
// theme_mock_light.png, theme_mock_dark.png (dialog, MDI child and list as a Win16
// app would lay them out) and theme_sheet_1x.png. No window is ever shown.
// Exit status is the number of failed checks.

#import <Cocoa/Cocoa.h>

#include "../src/platform/mac/theme.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

using theme::Part;
using theme::State;

static int gFailures = 0;
static void check(bool ok, const char* what) {
    printf("  %-66s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) gFailures++;
}

static CGColorSpaceRef sRGB() {
    static CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    return cs;
}

// ---------------------------------------------------------------------------
// A software surface like the one the Win16 windows use

struct Surface {
    int w, h, s;  // points, scale
    std::vector<uint32_t> px;
    CGContextRef cg;
    Surface(int w_, int h_, int s_, uint32_t bg) : w(w_), h(h_), s(s_), px((size_t)(w_ * s_) * (size_t)(h_ * s_), bg) {
        cg = CGBitmapContextCreate(px.data(), (size_t)(w * s), (size_t)(h * s), 8, (size_t)(w * s) * 4, sRGB(),
                                   (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
        CGContextTranslateCTM(cg, 0, h * s);
        CGContextScaleCTM(cg, s, -s);
    }
    ~Surface() { CGContextRelease(cg); }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    void part(Part p, State st, int x, int y, int pw, int ph) {
        auto im = theme::render(p, st, pw, ph, s);
        theme::composite(px.data(), w * s, h * s, w * s, *im, x * s, y * s);
    }
    void rect(int x, int y, int rw, int rh, uint32_t c) {
        for (int j = y * s; j < (y + rh) * s; ++j)
            for (int i = x * s; i < (x + rw) * s; ++i) px[(size_t)j * (size_t)(w * s) + (size_t)i] = c;
    }
    NSDictionary* attrs(uint32_t c, double size, bool bold) {
        NSColor* k = [NSColor colorWithSRGBRed:((c >> 16) & 255) / 255.0
                                         green:((c >> 8) & 255) / 255.0
                                          blue:(c & 255) / 255.0
                                         alpha:1];
        return @{NSFontAttributeName : [NSFont systemFontOfSize:size weight:bold ? NSFontWeightSemibold : NSFontWeightRegular],
                 NSForegroundColorAttributeName : k};
    }
    // align: -1 left, 0 centred in cell, vertical always centred
    void text(const char* t, int x, int y, int cw, int ch, uint32_t c, int align = -1, double size = 12, bool bold = false) {
        NSAttributedString* a = [[NSAttributedString alloc] initWithString:@(t) attributes:attrs(c, size, bold)];
        NSSize z = a.size;
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:cg flipped:YES];
        double tx = align < 0 ? x : x + (cw - z.width) / 2;
        [a drawAtPoint:NSMakePoint(tx, y + std::floor((ch - z.height) / 2 * s) / s)];
        [NSGraphicsContext restoreGraphicsState];
    }
    void save(const std::string& path) {
        CGImageRef im = CGBitmapContextCreateImage(cg);
        NSBitmapImageRep* r = [[NSBitmapImageRep alloc] initWithCGImage:im];
        CGImageRelease(im);
        NSData* d = [r representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        bool ok = [d writeToFile:@(path.c_str()) atomically:YES];
        printf("  wrote %s%s\n", path.c_str(), ok ? "" : "  FAILED");
        if (!ok) gFailures++;
    }
};

static State S(const char* f) {
    State s;
    for (; *f; ++f) switch (*f) {
            case 'p': s.pressed = true; break;
            case 'd': s.disabled = true; break;
            case 'f': s.focused = true; break;
            case 'c': s.checked = true; break;
            case 'm': s.mixed = true; break;
            case 'i': s.windowActive = false; break;
            case 'h': s.hot = true; break;
        }
    return s;
}

// ---------------------------------------------------------------------------
// Sheet

static void sheet(const std::string& path, int scale) {
    const theme::Metrics& m = theme::metrics();
    Surface f(980, 625, scale, m.windowBg);
    const uint32_t lab = m.secondaryText;
    int y = 10;
    auto head = [&](const char* t) { f.text(t, 10, y, 100, 14, lab, -1, 10, true); };

    const char* states[] = {"", "p", "d", "i", "f"};
    const char* names[] = {"normal", "pressed", "disabled", "inactive", "focused"};
    for (Part p : {Part::PushButton, Part::DefaultButton}) {
        head(p == Part::PushButton ? "PushButton" : "DefaultButton");
        for (int i = 0; i < 5; ++i) f.text(names[i], 112 + i * 172, y, 60, 14, lab, -1, 10);
        y += 18;
        for (int i = 0; i < 5; ++i) {
            int x = 112 + i * 172;
            int ys = y;
            f.part(p, S(states[i]), x, ys, 32, 14);
            f.part(p, S(states[i]), x + 38, ys, 24, 9);
            f.part(p, S(states[i]), x + 68, ys, 50, 18);
            f.part(p, S(states[i]), x, ys + 22, 75, 24);
            bool def = p == Part::DefaultButton && *states[i] != 'i' && *states[i] != 'd';
            f.text("OK", x, ys + 22, 75, 24, *states[i] == 'd' ? m.disabledText : def ? m.selText : m.controlText, 0, 13);
            f.part(p, S(states[i]), x + 81, ys + 22, 75, 28);
        }
        y += 56;
    }
    f.part(Part::PushButton, S(""), 112, y, 200, 60);
    f.part(Part::DefaultButton, S(""), 320, y, 200, 60);
    f.part(Part::PushButton, S(""), 528, y, 100, 40);
    f.part(Part::PushButton, S(""), 636, y, 12, 40);
    f.part(Part::PushButton, S(""), 654, y, 6, 6);
    f.part(Part::PushButton, S(""), 666, y, 20, 20);
    f.part(Part::PushButton, S("p"), 692, y, 23, 22);
    y += 70;

    for (int kind = 0; kind < 2; ++kind) {
        Part p = kind ? Part::Radio : Part::Checkbox;
        head(kind ? "Radio" : "Checkbox");
        int x = 112;
        for (int cell : {13, 14, 16, 20, 9})
            for (const char* st : {"", "c", "m", "p", "cp", "d", "cd", "ci"}) {
                f.part(p, S(st), x, y, cell, cell);
                x += cell + 5;
            }
        y += 24;
    }

    head("TextField");
    f.part(Part::TextField, S(""), 112, y, 120, 24);
    f.text("Edit text", 118, y, 100, 24, m.controlText, -1, 13);
    f.part(Part::TextField, S(""), 240, y, 120, 20);
    f.part(Part::TextField, S(""), 368, y, 80, 14);
    f.part(Part::TextField, S(""), 456, y, 40, 9);
    f.part(Part::TextField, S("d"), 504, y, 100, 22);
    f.part(Part::TextField, S("f"), 612, y, 100, 22);
    f.part(Part::TextField, S(""), 726, y, 100, 22);
    f.part(Part::FocusRing, S("c"), 726 - 4, y - 4, 108, 30);
    f.part(Part::PushButton, S(""), 846, y, 60, 22);
    f.part(Part::FocusRing, S(""), 846 - 4, y - 4, 68, 30);
    f.part(Part::Radio, S("c"), 924, y + 4, 14, 14);
    f.part(Part::FocusRing, S("m"), 920, y, 22, 22);
    f.part(Part::Checkbox, S("c"), 950, y + 4, 14, 14);
    f.part(Part::FocusRing, S(""), 946, y, 22, 22);
    y += 34;

    head("PopUpButton");
    {
        int x = 112;
        for (const char* st : {"", "p", "d", "f"}) f.part(Part::PopUpButton, S(st), x, y, 110, 24), x += 118;
        f.part(Part::PopUpButton, S(""), x, y, 90, 20), x += 98;
        f.part(Part::PopUpButton, S(""), x, y, 90, 15), x += 98;
        f.part(Part::PopUpButton, S(""), x, y, 90, 34), x += 98;
        f.part(Part::PopUpButton, S(""), x, y, 22, 22);
    }
    y += 40;
    head("ComboButton");
    {
        int x = 112;
        for (const char* st : {"", "p", "d"}) {
            f.part(Part::TextField, S(st), x, y, 120, 24);
            f.part(Part::ComboButton, S(st), x + 94, y, 26, 24);
            x += 130;
        }
        f.part(Part::TextField, S(""), x, y, 90, 20), f.part(Part::ComboButton, S(""), x + 69, y, 21, 20), x += 100;
        f.part(Part::TextField, S(""), x, y, 90, 16), f.part(Part::ComboButton, S(""), x + 74, y, 16, 16), x += 100;
        f.part(Part::TextField, S(""), x, y, 90, 30), f.part(Part::ComboButton, S(""), x + 62, y, 28, 30);
    }
    y += 38;

    head("Frames");
    f.part(Part::ListFrame, S(""), 112, y, 120, 80);
    f.part(Part::ListFrame, S("f"), 240, y, 120, 80);
    f.part(Part::GroupBox, S(""), 368, y, 120, 80);
    f.part(Part::GroupBoxOutline, S(""), 496, y, 120, 80);
    f.part(Part::GroupBox, S(""), 624, y, 60, 30);
    f.part(Part::GroupBoxOutline, S(""), 624, y + 38, 60, 30);
    f.rect(692, y, 120, 80, m.selection);
    f.part(Part::FrameOverlay, S(""), 692, y, 120, 80);
    f.part(Part::SelectionRow, S(""), 824, y, 140, 18);
    f.part(Part::SelectionRow, S("i"), 824, y + 22, 140, 18);
    f.part(Part::MenuSelection, S(""), 824, y + 44, 140, 22);
    y += 92;

    head("Scroll bars");
    {
        int x = 112;
        const int W = m.scrollbarWidth, H = 130;
        for (const char* st : {"", "h", "p", "d"}) {
            f.part(Part::ScrollArrowUp, S(st), x, y, W, W);
            f.part(Part::ScrollTrackV, S(st), x, y + W, W, H - 2 * W);
            f.part(Part::ScrollKnobV, S(st), x, y + W + 20, W, 34);
            f.part(Part::ScrollArrowDown, S(st), x, y + H - W, W, W);
            x += W + 12;
        }
        for (int w : {10, 12, 16, 24}) {
            f.part(Part::ScrollArrowUp, S(""), x, y, w, w);
            f.part(Part::ScrollTrackV, S(""), x, y + w, w, H - 2 * w);
            f.part(Part::ScrollKnobV, S(""), x, y + w + 20, w, w);
            f.part(Part::ScrollArrowDown, S(""), x, y + H - w, w, w);
            x += w + 12;
        }
        int hy = y;
        for (const char* st : {"", "h", "p", "d"}) {
            f.part(Part::ScrollArrowLeft, S(st), x, hy, W, W);
            f.part(Part::ScrollTrackH, S(st), x + W, hy, 220 - 2 * W, W);
            f.part(Part::ScrollKnobH, S(st), x + W + 30, hy, 60, W);
            f.part(Part::ScrollArrowRight, S(st), x + 220 - W, hy, W, W);
            hy += W + 10;
        }
        x += 232;
        f.part(Part::SizeGrip, S(""), x, y, W, W);
        f.part(Part::SizeGrip, S("d"), x, y + 27, W, W);
        x += 40;
        int ty = y;
        for (const char* st : {"", "h", "p", "i", "d"}) {
            f.part(Part::TitleClose, S(st), x, ty, 20, 22);
            f.part(Part::TitleMinimize, S(st), x + 23, ty, 20, 22);
            f.part(Part::TitleZoom, S(st), x + 46, ty, 20, 22);
            f.part(Part::TitleClose, S(st), x + 76, ty + 4, 12, 12);
            f.part(Part::TitleMinimize, S(st), x + 94, ty + 4, 12, 12);
            f.part(Part::TitleZoom, S(st), x + 112, ty + 4, 12, 12);
            ty += 24;
        }
        x += 140;
        f.rect(x - 6, y - 4, 200, 74, m.appWorkspace);
        f.part(Part::MdiTitlebar, S(""), x, y, 180, 24);
        f.part(Part::MdiTitlebar, S("i"), x, y + 34, 180, 24);
    }
    f.save(path);
}

// ---------------------------------------------------------------------------
// Mock-up: what a Win16 dialog, MDI child and list look like with these parts

static void mock(const std::string& path) {
    const theme::Metrics& m = theme::metrics();
    Surface f(860, 470, 2, m.appWorkspace);
    const int light = m.trafficLightSize;
    auto window = [&](int x, int y, int w, int h, const char* title, bool active, const std::function<void(int, int)>& body) {
        const int tb = m.mdiTitlebarHeight;
        f.rect(x, y + tb, w, h - tb, m.windowBg);
        f.part(Part::MdiTitlebar, S(active ? "" : "i"), x, y, w, tb);
        int lx = x + 7;
        for (Part p : {Part::TitleClose, Part::TitleMinimize, Part::TitleZoom})
            f.part(p, S(active ? "" : "i"), lx - 3, y + (tb - light) / 2 - 3, light + 6, light + 6), lx += 20;
        f.text(title, x, y, w, tb, active ? m.controlText : m.disabledText, 0, 13, true);
        body(x, y + tb);
        f.part(Part::MdiFrame, S(""), x, y, w, h);
    };
    window(14, 14, 390, 180, "Find", true, [&](int x, int y) {
        f.text("Find What:", x + 12, y + 14, 80, 22, m.controlText);
        f.part(Part::TextField, S(""), x + 82, y + 14, 200, 22);
        f.part(Part::FocusRing, S("c"), x + 78, y + 10, 208, 30);
        f.text("windows", x + 88, y + 14, 100, 22, m.controlText);
        f.part(Part::DefaultButton, S(""), x + 298, y + 13, 80, 24);
        f.text("Find Next", x + 298, y + 13, 80, 24, m.selText, 0);
        f.part(Part::PushButton, S(""), x + 298, y + 43, 80, 24);
        f.text("Cancel", x + 298, y + 43, 80, 24, m.controlText, 0);
        f.part(Part::PushButton, S("d"), x + 298, y + 73, 80, 24);
        f.text("Help", x + 298, y + 73, 80, 24, m.disabledText, 0);
        f.part(Part::Checkbox, S("c"), x + 12, y + 56, 14, 14);
        f.text("Match Upper/Lowercase", x + 31, y + 54, 150, 18, m.controlText);
        f.part(Part::Checkbox, S(""), x + 12, y + 76, 14, 14);
        f.text("Whole Word", x + 31, y + 74, 150, 18, m.controlText);
        f.text("Direction", x + 186, y + 48, 80, 14, m.secondaryText, -1, 11);
        f.part(Part::GroupBox, S(""), x + 182, y + 64, 104, 34);
        f.part(Part::Radio, S(""), x + 192, y + 74, 14, 14);
        f.text("Up", x + 210, y + 72, 30, 18, m.controlText);
        f.part(Part::Radio, S("c"), x + 236, y + 74, 14, 14);
        f.text("Down", x + 254, y + 72, 30, 18, m.controlText);
        f.text("Drives:", x + 12, y + 112, 80, 24, m.controlText);
        f.part(Part::PopUpButton, S(""), x + 82, y + 112, 96, 24);
        f.text("c: ms-dos", x + 90, y + 112, 80, 24, m.controlText);
        f.part(Part::TextField, S(""), x + 188, y + 112, 98, 24);
        f.part(Part::ComboButton, S(""), x + 262, y + 112, 24, 24);
        f.text("Times", x + 194, y + 112, 60, 24, m.controlText);
    });
    window(430, 14, 410, 440, "README.TXT", false, [&](int x, int y) {
        const int W = m.scrollbarWidth, h = 440 - m.mdiTitlebarHeight, w = 410;
        for (int i = 0; i < 18; ++i) f.text("The quick brown fox jumps over the lazy dog.", x + 8, y + 6 + i * 17, 300, 17, m.controlText, -1, 13);
        f.part(Part::ScrollTrackV, S(""), x + w - W, y, W, h - W);
        f.part(Part::ScrollArrowUp, S(""), x + w - W, y, W, W);
        f.part(Part::ScrollArrowDown, S(""), x + w - W, y + h - 2 * W, W, W);
        f.part(Part::ScrollKnobV, S(""), x + w - W, y + 40, W, 90);
        f.part(Part::ScrollTrackH, S(""), x, y + h - W, w - W, W);
        f.part(Part::ScrollArrowLeft, S(""), x, y + h - W, W, W);
        f.part(Part::ScrollArrowRight, S(""), x + w - 2 * W, y + h - W, W, W);
        f.part(Part::ScrollKnobH, S(""), x + 60, y + h - W, 80, W);
        f.part(Part::SizeGrip, S(""), x + w - W, y + h - W, W, W);
    });
    window(14, 210, 390, 244, "Open", true, [&](int x, int y) {
        f.text("File Name:", x + 12, y + 8, 100, 18, m.controlText);
        f.part(Part::TextField, S(""), x + 12, y + 28, 150, 22);
        f.text("*.txt", x + 18, y + 28, 100, 22, m.controlText);
        const int lx = x + 12, ly = y + 56, lw = 150, lh = 134, W = m.scrollbarWidth;
        f.part(Part::ListFrame, S(""), lx, ly, lw, lh);
        const char* files[] = {"networks.wri", "printers.txt", "readme.wri", "setup.txt", "sysini.wri", "win.ini", "winini.wri"};
        f.part(Part::SelectionRow, S(""), lx + 2, ly + 2 + 2 * 18, lw - W - 4, 18);
        for (int i = 0; i < 7; ++i) f.text(files[i], lx + 8, ly + 2 + i * 18, 100, 18, i == 2 ? m.selText : m.controlText);
        f.part(Part::ScrollTrackV, S(""), lx + lw - W - 1, ly + 1, W, lh - 2);
        f.part(Part::ScrollKnobV, S(""), lx + lw - W - 1, ly + 1, W, 70);
        f.part(Part::FrameOverlay, S(""), lx, ly, lw, lh);
        f.part(Part::DefaultButton, S("p"), x + 300, y + 14, 76, 24);
        f.text("OK", x + 300, y + 14, 76, 24, m.selText, 0);
        f.part(Part::PushButton, S(""), x + 300, y + 44, 76, 24);
        f.text("Cancel", x + 300, y + 44, 76, 24, m.controlText, 0);
        // drop-down list of a combo box, popped up
        f.part(Part::ListFrame, S(""), x + 176, y + 80, 170, 78);
        f.part(Part::MenuSelection, S(""), x + 180, y + 84, 162, 22);
        f.text("Text Files (*.txt)", x + 188, y + 84, 140, 22, m.selText);
        f.text("All Files (*.*)", x + 188, y + 106, 140, 22, m.controlText);
        f.text("Documentation", x + 188, y + 128, 140, 22, m.controlText);
    });
    f.save(path);
}

// ---------------------------------------------------------------------------
// Checks

@interface SheetWindow : NSWindow
@end
@implementation SheetWindow
- (BOOL)hasKeyAppearance {
    return YES;
}
@end

// Largest per-channel difference between a composed part and AppKit drawing the real
// control. The control sits in a container with a margin, so artwork that AppKit draws
// outside the control's bounds counts as a difference unless `border` accounts for it.
static int compareWithNative(NSView* v, Part p, State st, int w, int h, int s, int border = 0) {
    const int margin = 5;
    static SheetWindow* win;
    if (!win) {
        win = [[SheetWindow alloc] initWithContentRect:NSMakeRect(0, 0, 400, 300)
                                             styleMask:NSWindowStyleMaskTitled
                                               backing:NSBackingStoreBuffered
                                                 defer:YES];
        win.releasedWhenClosed = NO;
        win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    }
    const int cw = w + 2 * margin, ch = h + 2 * margin;
    NSView* box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, cw, ch)];
    v.frame = NSMakeRect(margin + border, margin + border, w - 2 * border, h - 2 * border);
    [box addSubview:v];
    [win.contentView addSubview:box];
    [win.contentView layoutSubtreeIfNeeded];
    NSBitmapImageRep* r = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                  pixelsWide:cw * s
                                                                  pixelsHigh:ch * s
                                                               bitsPerSample:8
                                                             samplesPerPixel:4
                                                                    hasAlpha:YES
                                                                    isPlanar:NO
                                                              colorSpaceName:NSCalibratedRGBColorSpace
                                                                 bytesPerRow:0
                                                                bitsPerPixel:32];
    r = [r bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace];
    r.size = NSMakeSize(cw, ch);
    memset(r.bitmapData, 0, (size_t)r.bytesPerRow * (size_t)(ch * s));
    [box cacheDisplayInRect:box.bounds toBitmapImageRep:r];
    [box removeFromSuperview];
    auto im = theme::render(p, st, w, h, s);
    int worst = 0;
    for (int y = 0; y < ch * s; ++y)
        for (int x = 0; x < cw * s; ++x) {
            const unsigned char* q = r.bitmapData + y * r.bytesPerRow + x * 4;
            const int ix = x - margin * s, iy = y - margin * s;
            const bool in = ix >= 0 && iy >= 0 && ix < w * s && iy < h * s;
            uint32_t c = in ? im->px[(size_t)iy * (size_t)(w * s) + (size_t)ix] : 0;
            worst = std::max({worst, std::abs((int)(c >> 24) - q[3]), std::abs((int)((c >> 16) & 255) - q[0]),
                              std::abs((int)((c >> 8) & 255) - q[1]), std::abs((int)(c & 255) - q[2])});
        }
    return worst;
}

static NSButton* flexButton(NSControlSize cs, bool def, bool pressed) {
    NSButton* b = [[NSButton alloc] initWithFrame:NSZeroRect];
    b.title = @"";
    b.bezelStyle = NSBezelStyleFlexiblePush;
    b.controlSize = cs;
    if (def) b.keyEquivalent = @"\r";
    [b highlight:pressed];
    return b;
}

static double chroma(uint32_t c) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    return std::max({r, g, b}) - std::min({r, g, b});
}
static uint32_t centre(const theme::Image& i) { return i.px[(size_t)(i.h / 2) * (size_t)i.w + (size_t)(i.w / 2)]; }

static void checks() {
    printf("checks\n");
    const theme::Metrics& m = theme::metrics();
    auto act = theme::render(Part::DefaultButton, S(""), 80, 24, 2), ina = theme::render(Part::DefaultButton, S("i"), 80, 24, 2);
    check(chroma(m.accent) < 24 || chroma(centre(*act)) > 40, "active default button is accent coloured");
    check(chroma(centre(*ina)) < 12, "inactive default button is grey");
    check(centre(*theme::render(Part::PushButton, S("p"), 80, 24, 2)) != centre(*theme::render(Part::PushButton, S(""), 80, 24, 2)),
          "pressed differs from normal");

    char buf[120];
    for (int s : {1, 2}) {
        int w = 0;
        for (auto [bw, bh] : {std::pair{75, 24}, std::pair{200, 60}, std::pair{33, 41}, std::pair{16, 22}})
            for (bool def : {false, true})
                for (bool pr : {false, true})
                    w = std::max(w, compareWithNative(flexButton(NSControlSizeRegular, def, pr), def ? Part::DefaultButton : Part::PushButton,
                                                      S(pr ? "p" : ""), bw, bh, s));
        w = std::max(w, compareWithNative(flexButton(NSControlSizeSmall, false, false), Part::PushButton, S(""), 90, 19, s));
        w = std::max(w, compareWithNative(flexButton(NSControlSizeMini, false, false), Part::PushButton, S(""), 32, 14, s));
        snprintf(buf, sizeof buf, "buttons match AppKit at %dx (largest channel difference %d)", s, w);
        check(w <= 3, buf);
        w = 0;
        for (auto [pw, ph] : {std::pair{110, 24}, std::pair{140, 34}, std::pair{61, 22}}) {
            NSPopUpButton* p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
            p.bezelStyle = NSBezelStyleFlexiblePush;
            w = std::max(w, compareWithNative(p, Part::PopUpButton, S(""), pw, ph, s));
        }
        snprintf(buf, sizeof buf, "pop-up buttons match AppKit at %dx (largest difference %d)", s, w);
        check(w <= 6, buf);
        w = std::max(compareWithNative([NSTextField textFieldWithString:@""], Part::TextField, S(""), 120, 24, s, 1),
                     compareWithNative([NSTextField textFieldWithString:@""], Part::TextField, S(""), 200, 90, s, 1));
        snprintf(buf, sizeof buf, "text fields match AppKit at %dx, bar opaque fill (difference %d)", s, w);
        check(w <= 8, buf);
        NSBox* b = [[NSBox alloc] initWithFrame:NSZeroRect];
        b.titlePosition = NSNoTitle;
        w = compareWithNative(b, Part::GroupBox, S(""), 200, 100, s);
        snprintf(buf, sizeof buf, "group box matches AppKit at %dx (difference %d)", s, w);
        check(w <= 3, buf);
    }

    // Every part, state and a spread of sizes: right dimensions, valid premultiplied
    // pixels, no state that draws nothing.
    bool dims = true, premul = true, drawn = true;
    for (int p = 0; p < (int)Part::Count; ++p)
        for (int bits = 0; bits < 128; ++bits)
            for (auto [w, h] : {std::pair{1, 1}, std::pair{3, 9}, std::pair{13, 13}, std::pair{32, 14}, std::pair{70, 23}}) {
                State st{(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0, (bits & 16) != 0, (bits & 32) != 0, (bits & 64) != 0};
                auto im = theme::render((Part)p, st, w, h, 1 + (bits & 1));
                int s = 1 + (bits & 1);
                dims &= im->w == w * s && im->h == h * s && im->px.size() == (size_t)(im->w * im->h);
                uint32_t any = 0;
                for (uint32_t c : im->px) {
                    uint32_t a = c >> 24;
                    any |= a;
                    premul &= ((c >> 16) & 255) <= a && ((c >> 8) & 255) <= a && (c & 255) <= a;
                }
                bool knob = (Part)p == Part::ScrollKnobV || (Part)p == Part::ScrollKnobH;
                if (w >= 13 && !any && !(knob && st.disabled)) drawn = false;
            }
    check(dims, "all parts/states/sizes have the requested dimensions");
    check(premul, "all pixels are valid premultiplied colours");
    check(drawn, "every part draws something in every state");

    bool clean = true;
    for (Part p : {Part::PushButton, Part::DefaultButton, Part::TextField, Part::PopUpButton, Part::GroupBox, Part::SelectionRow})
        for (int s : {1, 2}) {
            auto im = theme::render(p, S(""), 80, 24, s);
            clean &= (im->px[0] >> 24) < 16 && (im->px[(size_t)im->w - 1] >> 24) < 16 && (im->px.back() >> 24) < 16;
        }
    check(clean, "rounded parts have transparent corners");
    bool border = true;
    for (Part p : {Part::TextField, Part::ListFrame, Part::FrameOverlay, Part::GroupBoxOutline})
        for (int s : {1, 2}) {
            auto im = theme::render(p, S(""), 90, 40, s);
            const size_t W = (size_t)im->w, H = (size_t)im->h;
            uint32_t mid = centre(*im);
            for (size_t i : {W / 2, W * (H - 1) + W / 2, W * (H / 2), W * (H / 2) + W - 1})
                border &= im->px[i] != mid && (im->px[i] >> 24) > 8;
        }
    check(border, "frames have a visible border on all four sides");
    check(theme::render(Part::PushButton, S(""), 0, 10, 2)->px.empty(), "empty size gives an empty image");
}

static void threadChecks() {
    printf("threads\n");
    // The "main thread" work is served by a hand-made queue; the real main thread only
    // polls it, as a host would that is busy elsewhere.
    std::mutex mu;
    std::vector<std::function<void()>> queue;
    theme::setMainExecutor([&](std::function<void()> f) {
        std::lock_guard<std::mutex> l(mu);
        queue.push_back(std::move(f));  // asynchronous on purpose
    });
    theme::invalidate();
    std::atomic<int> running{8};
    std::atomic<bool> ok{true};
    std::vector<std::thread> ts;
    for (int t = 0; t < 8; ++t)
        ts.emplace_back([&, t] {
            for (int i = 0; i < 1500; ++i) {
                int w = 10 + (i * 7 + t) % 90, h = 9 + (i * 3 + t) % 40;
                State st = S(i % 3 ? "" : "p");
                auto im = theme::render((Part)(i % (int)Part::Count), st, w, h, 2);
                if (!im || im->w != w * 2) ok = false;
            }
            running--;
        });
    int served = 0;
    while (running) {
        std::vector<std::function<void()>> q;
        {
            std::lock_guard<std::mutex> l(mu);
            q.swap(queue);
        }
        for (auto& f : q) f(), served++;
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    for (auto& t : ts) t.join();
    check(ok, "8 threads render through a custom asynchronous executor");
    printf("  main thread served %d requests\n", served);

    // After prewarm nothing may need the main thread any more.
    theme::invalidate();
    theme::prewarm(2);
    theme::metrics();
    uint64_t before = theme::stats().captures;
    std::thread([&] {
        for (int p = 0; p < (int)Part::Count; ++p)
            for (int bits = 0; bits < 128; ++bits)
                for (auto [w, h] : {std::pair{3, 3}, std::pair{9, 9}, std::pair{12, 30}, std::pair{13, 13}, std::pair{14, 14}, std::pair{16, 16}, std::pair{20, 22}, std::pair{75, 23}, std::pair{300, 200}, std::pair{32, 14}}) {
                    State st{(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0, (bits & 16) != 0, (bits & 32) != 0, (bits & 64) != 0};
                    theme::render((Part)p, st, w, h, 2);
                }
    }).join();
    check(theme::stats().captures == before, "after prewarm() no render needs the main thread");
    theme::setMainExecutor(nullptr);
}

// ---------------------------------------------------------------------------
// Timings

template <class F> static double usPer(int n, F f) {
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) f(i);
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / n;
}

static void timings() {
    printf("timings (2x)\n");
    theme::invalidate();
    printf("  metrics(), first call               %9.1f us\n", usPer(1, [](int) { theme::metrics(); }));
    printf("  render, first button (one capture)  %9.1f us\n", usPer(1, [](int) { theme::render(Part::PushButton, S(""), 75, 24, 2); }));
    printf("  prewarm(2), everything else         %9.1f us\n", usPer(1, [](int) { theme::prewarm(2); }));
    struct { const char* n; Part p; int w, h; } t[] = {{"PushButton 75x24", Part::PushButton, 75, 24}, {"TextField 200x24", Part::TextField, 200, 24},
        {"PopUpButton 120x24", Part::PopUpButton, 120, 24}, {"ComboButton 24x24", Part::ComboButton, 24, 24}, {"Checkbox 14x14", Part::Checkbox, 14, 14},
        {"ScrollTrackV 17x300", Part::ScrollTrackV, 17, 300}, {"ScrollKnobV 17x40", Part::ScrollKnobV, 17, 40}, {"ScrollArrowUp 17x17", Part::ScrollArrowUp, 17, 17},
        {"MdiTitlebar 400x24", Part::MdiTitlebar, 400, 24}, {"FocusRing 208x30", Part::FocusRing, 208, 30}, {"ListFrame 400x300", Part::ListFrame, 400, 300}};
    for (auto& e : t) {
        // Vary the size so that every call misses the image cache.
        double miss = usPer(40, [&](int i) { theme::render(e.p, S(""), e.w + 1 + i, e.h, 2); });
        double hit = usPer(20000, [&](int) { theme::render(e.p, S(""), e.w, e.h, 2); });
        printf("  %-22s uncached %8.2f us   cached %6.3f us\n", e.n, miss, hit);
    }
    std::vector<uint32_t> dst(800 * 600, 0xFFFFFFFF);
    auto b = theme::render(Part::PushButton, S(""), 75, 24, 2);
    printf("  composite of a 75x24 button         %9.2f us\n", usPer(2000, [&](int) { theme::composite(dst.data(), 800, 600, 800, *b, 10, 10); }));
    theme::Stats st = theme::stats();
    printf("  cache: %zu images, %.1f MB, %llu hits, %llu misses, %llu main thread trips\n", st.entries, st.bytes / 1048576.0, st.hits, st.misses, st.captures);
}

int main(int argc, char** argv) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        std::string dir = argc > 1 ? argv[1] : (std::filesystem::temp_directory_path() / "macwin3-theme-sheet").string();
        std::filesystem::create_directories(dir);
        dir += "/";
        const theme::Metrics m = theme::metrics();
        printf("metrics (light)\n  scrollbar %d  titlebar %d  mdi caption %d  checkbox %d  radio %d  button %d  field %d  combo %d  fonts %.0f/%.0f\n",
               m.scrollbarWidth, m.titlebarHeight, m.mdiTitlebarHeight, m.checkboxSize, m.radioSize, m.pushButtonHeight,
               m.textFieldHeight, m.comboHeight, m.systemFontSize, m.smallSystemFontSize);
        for (int d = 0; d < 2; ++d) {
            theme::setDarkMode(d);
            const theme::Metrics& k = theme::metrics();
            printf("  %s accent %06x selection %06x/%06x selText %06x text %06x secondary %06x disabled %06x window %06x control %06x "
                   "separator %06x grid %06x track %06x workspace %06x textsel %06x\n",
                   d ? "dark: " : "light:", k.accent & 0xFFFFFF, k.selection & 0xFFFFFF, k.selectionInactive & 0xFFFFFF, k.selText & 0xFFFFFF,
                   k.controlText & 0xFFFFFF, k.secondaryText & 0xFFFFFF, k.disabledText & 0xFFFFFF, k.windowBg & 0xFFFFFF, k.controlBg & 0xFFFFFF,
                   k.separator & 0xFFFFFF, k.gridline & 0xFFFFFF, k.scrollTrack & 0xFFFFFF, k.appWorkspace & 0xFFFFFF, k.textSelection & 0xFFFFFF);
        }
        theme::setDarkMode(false);
        checks();
        threadChecks();
        timings();
        printf("sheets in %s\n", dir.c_str());
        sheet(dir + "theme_sheet_light.png", 2);
        sheet(dir + "theme_sheet_1x.png", 1);
        mock(dir + "theme_mock_light.png");
        theme::setDarkMode(true);
        sheet(dir + "theme_sheet_dark.png", 2);
        mock(dir + "theme_mock_dark.png");
        printf("%d failed checks\n", gFailures);
    }
    return gFailures;
}
