// Renders the virtual screen: desktop, windows with a title bar like that of a Mac window, menu bar text, pop-up menu.
#include "platform/mac/cocoa.h"

#include <algorithm>
#include <cmath>

#include "platform/headless/headless_internal.h"
#include "platform/mac/imaging.h"
#include "platform/mac/theme.h"

namespace headless {
namespace {

// The greys of title bars and menus, reversed in dark mode.
u32 tone(u32 grey) {
    if (!theme::darkMode()) return grey;
    u32 g = 255 - (grey & 255) * 7 / 8;
    return g << 16 | g << 8 | g;
}

struct Canvas {
    CGContextRef c;
    int h;               // points
    CGRect flip(const Rect& r) const { return CGRectMake(r.left, h - r.bottom, r.w(), r.h()); }
    void fill(const Rect& r, u32 rgb, double a = 1) const {
        CGContextSetRGBFillColor(c, (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, a);
        CGContextFillRect(c, flip(r));
    }
    // Baseline-left text; returns the advance width. max > 0 truncates with an ellipsis.
    double text(double x, double y, const std::string& s, double size, bool bold, u32 rgb, double max = 0, bool measure = false) const {
        CTFontRef f = CTFontCreateUIFontForLanguage(bold ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem, size, nullptr);
        CGColorRef col = CGColorCreateSRGB((rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, 1);
        NSDictionary* at = @{(__bridge id)kCTFontAttributeName : (__bridge id)f, (__bridge id)kCTForegroundColorAttributeName : (__bridge id)col};
        NSString* ns = [NSString stringWithUTF8String:s.c_str()];
        CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:ns ? ns : @"" attributes:at]);
        double w = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
        if (max > 0 && w > max) {
            CTLineRef dots = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:@"…" attributes:at]);
            if (CTLineRef cut = CTLineCreateTruncatedLine(line, max, kCTLineTruncationEnd, dots)) {
                CFRelease(line);
                line = cut;
                w = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
            }
            CFRelease(dots);
        }
        if (!measure) {
            CGContextSetTextMatrix(c, CGAffineTransformIdentity);
            CGContextSetTextPosition(c, x, h - y);
            CTLineDraw(line, c);
        }
        CFRelease(line);
        CGColorRelease(col);
        CFRelease(f);
        return w;
    }
    void round(const Rect& r, double radius, u32 rgb) const {
        CGPathRef p = CGPathCreateWithRoundedRect(flip(r), std::min(radius, r.w() / 2.0), std::min(radius, r.h() / 2.0), nullptr);
        CGContextAddPath(c, p);
        CGContextSetRGBFillColor(c, (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, 1);
        CGContextFillPath(c);
        CGPathRelease(p);
    }
    void part(const Rect& r, theme::Part p, theme::State st, int scale) const {
        const auto a = theme::render(p, st, r.w(), r.h(), scale);
        if (a->px.empty()) return;
        CGImageRef img = imaging::createCGImage(a->px.data(), a->w, a->h, a->w * 4, false);
        CGContextSetInterpolationQuality(c, kCGInterpolationNone);
        CGContextDrawImage(c, flip(r), img);
        CGImageRelease(img);
    }
};

void shadowed(const Canvas& v, double blur, double alpha, const std::function<void()>& draw) {
    CGContextSaveGState(v.c);
    CGColorRef s = CGColorCreateSRGB(0, 0, 0, alpha);
    CGContextSetShadowWithColor(v.c, CGSizeMake(0, -blur / 3), blur, s);
    CGColorRelease(s);
    draw();
    CGContextRestoreGState(v.c);
}

void drawWindow(const Canvas& v, const HWin& w, bool active, bool withShadow) {
    const Rect& f = w.desc.frame;
    if (f.empty()) return;
    if (w.desc.seeThrough && w.surface) {
        CGImageRef img;
        {
            std::lock_guard<std::mutex> lk(w.surface->mu);
            img = imaging::createCGImage(w.surface->px.data(), w.surface->pw(), w.surface->ph(), w.surface->pw() * 4, false);
        }
        CGContextSetInterpolationQuality(v.c, kCGInterpolationNone);
        auto draw = [&] { CGContextDrawImage(v.c, v.flip({f.left, f.top, f.left + w.surface->w, f.top + w.surface->h}), img); };
        if (withShadow && w.desc.shadow) shadowed(v, active ? 24 : 12, active ? 0.45 : 0.3, draw);
        else draw();
        CGImageRelease(img);
        return;
    }
    double radius = w.desc.hasCaption ? 10 : (w.desc.popup && w.desc.owner && w.desc.shadow ? std::min(6.0, f.h() / 4.0) : 0);
    // Background and buttons come from the theme, so that a picture shows what the Mac shows.
    const u32 bar = theme::metrics().windowBg & 0xFFFFFF;
    auto body = [&] { v.round(f, radius, bar); };
    if (withShadow && w.desc.shadow) shadowed(v, active ? 24 : 12, active ? 0.45 : 0.3, body);
    else body();
    CGContextSaveGState(v.c);
    CGPathRef clip = CGPathCreateWithRoundedRect(v.flip(f), std::min(radius, f.w() / 2.0), std::min(radius, f.h() / 2.0), nullptr);
    CGContextAddPath(v.c, clip);
    CGContextClip(v.c);
    int top = f.top;
    if (w.desc.hasCaption) {
        const int cap = HeadlessPlatform::kCaption;
        top += cap;
        v.fill({f.left, top - 1, f.right, top}, tone(0xE5E5E5));
        int lights = 0;
        if (w.desc.closable || w.desc.minimizable || w.desc.maximizable) {
            struct L { bool on, show; theme::Part part; };
            const L l[3] = {{w.desc.closable, true, theme::Part::TitleClose}, {w.desc.minimizable, w.desc.minimizable || !w.desc.dialog, theme::Part::TitleMinimize},
                            {w.desc.maximizable, w.desc.maximizable || (!w.desc.dialog && f.w() >= 260), theme::Part::TitleZoom}};
            for (int i = 0; i < 3; ++i) {
                if (!l[i].show) continue;
                theme::State st;
                st.windowActive = active;
                st.disabled = !l[i].on;
                v.part({f.left + 9 + i * 23, f.top + 9, f.left + 23 + i * 23, f.top + 23}, l[i].part, st, g_headless->opt.scale);
                lights = (i + 1) * 23;
            }
        }
        double room = f.w() - 2 * lights - 16;
        double tw = v.text(0, 0, w.desc.title, 13, true, 0, 0, true);
        // Small windows get their title in smaller type beside the buttons, as fitTitle() does on the desktop.
        if (tw > room) v.text(f.left + lights + 6, f.top + 20, w.desc.title, 11, true, active ? tone(0x303030) : tone(0x9A9A9A), std::max(8, f.w() - lights - 14));
        else v.text(f.left + (f.w() - tw) / 2, f.top + 21, w.desc.title, 13, true, active ? tone(0x303030) : tone(0x9A9A9A), room);
    }
    if (w.surface && w.surface->w > 0 && w.surface->h > 0) {
        CGImageRef img;
        int sw, sh;
        {
            std::lock_guard<std::mutex> lk(w.surface->mu);
            sw = w.surface->w;
            sh = w.surface->h;
            img = imaging::createCGImage(w.surface->px.data(), w.surface->pw(), w.surface->ph(), w.surface->pw() * 4, true);
        }
        CGContextSetInterpolationQuality(v.c, kCGInterpolationNone);
        CGContextDrawImage(v.c, v.flip({f.left, top, f.left + sw, top + sh}), img);
        CGImageRelease(img);
    }
    CGContextRestoreGState(v.c);
    CGPathRelease(clip);
}

void drawMenuBar(const Canvas& v, const std::string& app, const MenuModel* m, bool enabled, int width) {
    v.fill({0, 0, width, HeadlessPlatform::kMenuBar}, tone(0xF7F7F9), 0.96);
    double x = 16;
    x += v.text(x, 17, app, 13, true, tone(0x111111)) + 20;
    if (!m) return;
    for (const auto& i : m->items) {
        if (i.separator) continue;
        x += v.text(x, 17, i.text.empty() ? "\xE2\x96\xA4" : i.text, 13, false, enabled && i.enabled ? tone(0x111111) : tone(0xA0A0A0)) + 20;
    }
}

void drawPopup(const Canvas& v, const Popup& p, const Options& o) {
    int w = 120, h = 10;
    for (const auto& i : p.model->items) {
        w = std::max(w, int(v.text(0, 0, i.text, 13, false, 0, 0, true)) + 60);
        h += i.separator ? 11 : 22;
    }
    Rect r{p.at.x, p.at.y, p.at.x + w, p.at.y + h};
    r = r.offset(std::min(0, o.width - r.right), std::min(0, o.height - r.bottom));
    shadowed(v, 18, 0.35, [&] { v.round(r, 6, tone(0xF4F4F4)); });
    int y = r.top + 5;
    for (const auto& i : p.model->items) {
        if (i.separator) { v.fill({r.left + 10, y + 5, r.right - 10, y + 6}, tone(0xD5D5D5)); y += 11; continue; }
        if (i.checked) v.text(r.left + 8, y + 16, "\xE2\x9C\x93", 13, false, tone(0x222222));
        v.text(r.left + 22, y + 16, i.text + (i.sub ? "  \xE2\x80\xBA" : ""), 13, false, i.enabled ? tone(0x222222) : tone(0xA8A8A8));
        y += 22;
    }
}

CGImageRef compose(HostWin only) {
    HeadlessPlatform& p = *g_headless;
    // Copy the state so that the guest is not held up by the drawing.
    std::vector<HWin> wins;
    HostWin active;
    std::shared_ptr<MenuModel> menu;
    std::shared_ptr<Popup> popup;
    bool enabled = true;
    std::string app;
    {
        std::lock_guard<std::mutex> lk(p.mu);
        for (const HWinRef& w : p.z) if (only ? w->id == only : w->visible && !w->minimized) wins.push_back(*w);
        active = p.topWindow() ? p.topWindow()->id : 0;
        if (HWinRef m = p.menuOwner(&enabled)) menu = m->menu;
        popup = p.popup;
        app = p.appName;
    }
    int w = p.opt.width, h = p.opt.height, s = p.opt.scale;
    if (only) {
        if (wins.empty()) return nullptr;
        Rect f = wins[0].desc.frame;
        w = f.w();
        h = f.h();
        wins[0].desc.frame = {0, 0, w, h};
    }
    if (w <= 0 || h <= 0) return nullptr;
    CGContextRef c = CGBitmapContextCreate(nullptr, size_t(w * s), size_t(h * s), 8, 0, imaging::srgb(), CGBitmapInfo(kCGImageAlphaPremultipliedLast));
    if (!c) return nullptr;
    CGContextScaleCTM(c, s, s);
    CGContextSetShouldSmoothFonts(c, false);
    Canvas v{c, h};
    if (!only) v.fill({0, 0, w, h}, 0x4A7A9C);
    for (auto it = wins.rbegin(); it != wins.rend(); ++it) drawWindow(v, *it, it->id == active, !only);
    // Like on the Mac, the menu bar makes room for a game or a screen saver that covers the screen.
    const bool covered = std::any_of(wins.begin(), wins.end(), [&](const auto& x) {
        const Rect& f = x.desc.frame;
        return !x.desc.hasCaption && f.left <= 0 && f.top <= 0 && f.right >= w && f.bottom >= h;
    });
    if (!only) {
        if (!covered) drawMenuBar(v, app, menu.get(), enabled, w);
        if (popup) drawPopup(v, *popup, p.opt);
    }
    CGImageRef img = CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    return img;
}
}  // namespace

bool writeScreenshot(const std::string& path, HostWin only) {
    @autoreleasepool {
        CGImageRef img = compose(only);
        if (!img) return false;
        bool ok = imaging::writePng(img, path, 72.0 * g_headless->opt.scale);
        CGImageRelease(img);
        return ok;
    }
}

u32 pixelAt(Point p) {
    @autoreleasepool {
        CGImageRef img = compose(0);
        if (!img) return 0;
        int s = g_headless->opt.scale;
        HostImage h = imaging::fromCGImage(img, int(CGImageGetWidth(img)), int(CGImageGetHeight(img)));
        CGImageRelease(img);
        if (p.x < 0 || p.y < 0 || p.x * s >= h.w || p.y * s >= h.h) return 0;
        return h.px[size_t(p.y * s) * size_t(h.w) + size_t(p.x * s)] & 0xFFFFFF;
    }
}

}  // namespace headless
