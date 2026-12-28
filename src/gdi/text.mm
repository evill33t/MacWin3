// Text output and the font API: ExtTextOut and friends, DrawText, tabbed and grey text, metrics.
#include "gdi/realfont.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <list>

#include "common/win16_consts.h"
#include "gdi/print.h"
#include "gdi/text_api.h"
// MacTypes.h already has a typedef of this name.
#define ResType Win16ResType
#include "kernel/module.h"
#undef ResType

namespace gdi {
using namespace win16;

void loadIniFonts();

namespace {

bool g_showMnemonics = false;

int clamp16(int v) { return std::clamp(v, -32768, 32767); }
bool isBreakSpace(char c) { return c == ' '; }

// Copies n guest bytes. Text may cross into the next tiled selector of a huge block.
bool guestText(FarPtr p, int n, std::string& out) {
    out.clear();
    if (n <= 0) return n == 0;
    if (mem::valid(p, u32(n))) { out.assign(reinterpret_cast<const char*>(mem::ptr(p, u32(n))), size_t(n)); return true; }
    if (!mem::valid(p)) return false;
    out.reserve(size_t(n));
    for (int i = 0; i < n; i++) {
        FarPtr q = mem::hugeAdd(p, u32(i));
        if (!mem::valid(q)) return !out.empty();
        out += char(mem::rd8(q));
    }
    return true;
}
std::string guestStr(FarPtr p, size_t max = 260) { return p.sel() && mem::valid(p) ? mem::str(p, max) : std::string(); }

// ---- layout --------------------------------------------------------------------------------------
struct Layout {
    std::vector<int> ix;                     // n + 1 integer pen positions, what the program calculates with
    std::vector<double> x;                   // n drawing positions
    int width() const { return ix.back(); }
};

Layout layoutText(const Dc& dc, const RealFont& rf, std::string_view s, const s16* dx) {
    size_t n = s.size();
    Layout l;
    l.ix.resize(n + 1);
    l.x.resize(n);
    std::vector<int> added(n, 0);            // character and justification spacing included in ix
    if (dx) {
        s64 sum = 0;
        for (size_t i = 0; i < n; i++) { sum += dx[i]; l.ix[i + 1] = scaleX(dc, int(sum)); }
    } else {
        int extra = dc.s.charExtra ? scaleX(dc, dc.s.charExtra) : 0;
        s64 just = dc.s.breakCount > 0 && dc.s.breakExtra ? scaleX(dc, dc.s.breakExtra) : 0;
        s64 count = std::max(1, dc.s.breakCount), k = 0;
        auto share = [&](s64 i) { return int(std::floor(double(just) * double(i) / double(count) + 0.5)); };
        int at = 0;
        for (size_t i = 0; i < n; i++) {
            u8 c = u8(s[i]);
            if (just && c == rf.tm.breakChar) { added[i] = share(k + 1) - share(k); k++; }
            added[i] += extra;
            at += rf.adv[c] + added[i];
            l.ix[i + 1] = at;
        }
    }
    if (rf.kind == RealFont::Kind::Raster) {
        for (size_t i = 0; i < n; i++) l.x[i] = l.ix[i];
        return l;
    }
    // Rounded advances would make the native glyphs look badly spaced. Each word (with the spaces after
    // it) keeps its integer extent, but inside it the glyphs sit at their true fractional distances,
    // scaled by the small amount needed to end exactly at the next word.
    double slack = std::max(1.01, rf.em * 0.06);
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && !isBreakSpace(s[j])) j++;
        while (j < n && isBreakSpace(s[j])) j++;
        double natural = 0;
        bool even = true;
        for (size_t k = i; k < j; k++) {
            double nat = rf.nat[u8(s[k])] + added[k];
            natural += nat;
            if (dx && std::abs(l.ix[k + 1] - l.ix[k] - nat) > slack) even = false;
        }
        int total = l.ix[j] - l.ix[i];
        if (natural <= 0 || total <= 0 || !even) {
            for (size_t k = i; k < j; k++) l.x[k] = l.ix[k];
        } else {
            double f = total / natural, at = l.ix[i];
            for (size_t k = i; k < j; k++) { l.x[k] = at; at += (rf.nat[u8(s[k])] + added[k]) * f; }
        }
        i = j;
    }
    return l;
}

// ---- drawing -------------------------------------------------------------------------------------
struct Bars { std::vector<TextRun::Bar> v; };

Bars lineBars(const RealFont& rf, int width, int scale) {
    Bars b;
    if (width <= 0) return b;
    double unit = 1.0 / scale;
    double thick = std::max(1.0, std::round(rf.underlineThick * scale)) * unit;
    if (rf.tm.underlined) b.v.push_back({0, std::max(1.0, std::round(rf.underlineTop * scale)) * unit, double(width), thick});
    if (rf.tm.struckOut) b.v.push_back({0, -std::round(rf.strikeTop * scale) * unit, double(width), thick});
    return b;
}

struct Placed { const GlyphMask* m; int x, y; };

// Programs move text over a picture by drawing it a second time in the colour of the background. Smooth edges
// keep a trace of the first colour then, which hard Windows glyphs never did. The last runs drawn without a
// background are remembered, and a repetition starts from what was below them.
struct DrawnRun {
    HWND16 hwnd;
    const RealFont* font;
    std::string chars;
    Rect box;                                              // pixels of the window surface
    u32 pixel;
    std::vector<u32> below, result;
};
std::list<DrawnRun> g_drawnRuns;
size_t g_drawnPixels = 0;

class Overdraw {
public:
    Overdraw(const Dc& dc, Canvas& cv, const RealFont& rf, std::string_view s, const Rect& ink, u32 pixel) : cv_(cv) {
        if (dc.kind != DcKind::Window || dc.s.bkMode == OPAQUE || cv.mono || rf.kind != RealFont::Kind::Outline) return;
        const int ox = cv.orgX * cv.scale, oy = cv.orgY * cv.scale;
        const Rect box = ink.offset(ox, oy).intersect({0, 0, cv.pw, cv.ph});
        const size_t n = box.empty() ? 0 : size_t(box.w()) * size_t(box.h());
        if (!n || n > kMost / 4) return;
        run_ = {dc.hwnd, &rf, std::string(s), box, pixel | 0xFF000000u, std::vector<u32>(n), {}};
        for (auto it = g_drawnRuns.begin(); it != g_drawnRuns.end(); ++it) {
            if (it->hwnd != run_.hwnd || it->font != run_.font || !(it->box == box) || it->chars != run_.chars) continue;
            auto each = [&](auto f) {
                for (const Rect& c : cv.clip.rects()) {
                    const Rect r = Rect{c.left * cv.scale, c.top * cv.scale, c.right * cv.scale, c.bottom * cv.scale}.offset(ox, oy).intersect(box);
                    for (int y = r.top; y < r.bottom; y++)
                        for (int x = r.left; x < r.right; x++) {
                            const size_t i = size_t(y - box.top) * size_t(box.w()) + size_t(x - box.left);
                            f(cv.px[size_t(y) * size_t(cv.stride) + size_t(x)], it->below[i], it->result[i]);
                        }
                }
            };
            // The mixed colours of the edges tell whether the old text is still there or the place was filled anew.
            size_t edges = 0, kept = 0;
            each([&](u32 d, u32 below, u32 result) {
                if (result == below || result == it->pixel) return;
                edges++;
                kept += d == result;
            });
            if (kept * 8 < edges || !kept) { drop(it); break; }
            // Where something else has crossed the text since, its pixels are set outright, as Windows does.
            const bool recolored = it->pixel != run_.pixel;
            each([&](u32& d, u32 below, u32 result) {
                if (d == result) d = below;
                else if (recolored && result != below) d = run_.pixel;
            });
            drop(it);
            break;
        }
        copy(run_.below);
    }
    ~Overdraw() {
        if (run_.below.empty()) return;
        run_.result.resize(run_.below.size());
        copy(run_.result);
        if (run_.result == run_.below) return;             // taken away again, nothing left to remember
        g_drawnPixels += run_.below.size();
        g_drawnRuns.push_back(std::move(run_));
        while (g_drawnPixels > kMost || g_drawnRuns.size() > 256) drop(g_drawnRuns.begin());
    }
    Overdraw(const Overdraw&) = delete;
private:
    static constexpr size_t kMost = 4 << 20;
    static void drop(std::list<DrawnRun>::iterator it) { g_drawnPixels -= it->below.size(); g_drawnRuns.erase(it); }
    void copy(std::vector<u32>& to) const {
        const size_t w = size_t(run_.box.w());
        for (int y = 0; y < run_.box.h(); y++)
            std::copy_n(cv_.px + size_t(y + run_.box.top) * size_t(cv_.stride) + run_.box.left, w, to.data() + size_t(y) * w);
    }
    Canvas& cv_;
    DrawnRun run_{};
};

// Horizontal text. ox, base: device coordinates of the pen start and the baseline.
void drawStraight(Dc& dc, Canvas& cv, RealFont& rf, const RealFontPtr& keep, int ox, int base, std::string_view s, const Layout& l, u32 pixel) {
    const int sc = cv.scale;
    const bool mono = cv.mono;
    Rect cb = cv.clip.bounds();
    int clipL = cb.left * sc, clipR = cb.right * sc;
    auto place = [&](size_t i, GlyphMask const*& m, int& px) {
        u8 c = u8(s[i]);
        double at = (ox + l.x[i]) * sc;
        int q = 0;
        if (mono || rf.kind != RealFont::Kind::Outline || rf.gkind[c] == RealFont::Glyph::Box) px = int(std::lround(at));
        else { double f = std::floor(at * 4 + 0.5) / 4; px = int(std::floor(f)); q = int((f - px) * 4 + 0.5); }
        if (px > clipR + rf.em * 4 * sc || px < clipL - rf.em * 8 * sc) { m = nullptr; return; }   // far outside: skip rasterising
        m = &rf.mask(c, sc, q, mono);
    };
    Bars bars = lineBars(rf, l.width(), sc);
    auto barRect = [&](const TextRun::Bar& b) {
        int x = int(std::lround((ox + b.x) * sc)), y = int(std::lround((base + b.y) * sc));
        return Rect{x, y, x + int(std::lround(b.w * sc)), y + std::max(1, int(std::lround(b.h * sc)))};
    };
    const bool paper = dc.kind == DcKind::Printer;
    Rect u;
    if (paper || dc.s.bkMode != OPAQUE) {
        for (size_t i = 0; i < s.size(); i++) {
            const GlyphMask* m; int px;
            place(i, m, px);
            if (m && m->w) u = u.unite({px + m->left, base * sc + m->top, px + m->left + m->w, base * sc + m->top + m->h});
        }
        for (auto& b : bars.v) u = u.unite(barRect(b));
    }
    if (paper) printTextBegin(dc, u);
    const Overdraw over(dc, cv, rf, s, u, pixel);
    for (size_t i = 0; i < s.size(); i++) {
        const GlyphMask* m; int px;
        place(i, m, px);
        if (m && m->w) blendMask(cv, px + m->left, base * sc + m->top, m->a.data(), m->w, m->h, m->w, pixel);
    }
    for (auto& b : bars.v) {
        Rect r = barRect(b);
        r.left = std::max(r.left, clipL - 1);
        r.right = std::min(r.right, clipR + 1);
        if (r.empty()) continue;
        std::vector<u8> solid(size_t(r.w()) * size_t(r.h()), 255);
        blendMask(cv, r.left, r.top, solid.data(), r.w(), r.h(), r.w(), pixel);
    }
    if (paper) {
        TextRun run;
        run.font = keep;
        run.chars = s;
        run.x = l.x;
        run.originX = ox;
        run.originY = base;
        run.pixel = pixel;
        run.clip = cv.clip;
        run.bars = bars.v;
        printTextEnd(dc, std::move(run));
    }
}

// Rotated text: the whole run is rendered into one mask.
void drawRotated(Dc& dc, Canvas& cv, RealFont& rf, const RealFontPtr& keep, double ox, double base, std::string_view s, const Layout& l, u32 pixel) {
    const int sc = cv.scale;
    const double ca = std::cos(rf.angle), sa = std::sin(rf.angle);
    // Run coordinates (along, down) to device pixels.
    auto dev = [&](double a, double d) { return CGPointMake((ox + a * ca + d * sa) * sc, (base - a * sa + d * ca) * sc); };
    double pad = rf.em * 0.5 + 2, up = rf.tm.ascent + pad, down = rf.tm.descent + pad;
    CGPoint c[4] = {dev(-pad, -up), dev(l.width() + pad, -up), dev(-pad, down), dev(l.width() + pad, down)};
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (auto& p : c) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
    Rect cb = cv.clip.bounds();
    Rect r = Rect{int(std::floor(x0)), int(std::floor(y0)), int(std::ceil(x1)), int(std::ceil(y1))}
                 .intersect({cb.left * sc, cb.top * sc, cb.right * sc, cb.bottom * sc});
    if (r.empty()) return;
    int w = r.w(), h = r.h();
    std::vector<u8> mask(size_t(w) * size_t(h), 0);
    Bars bars = lineBars(rf, l.width(), sc);
    if (rf.kind == RealFont::Kind::Outline) {
        CGContextRef ctx = CGBitmapContextCreate(mask.data(), size_t(w), size_t(h), 8, size_t(w), nullptr, kCGImageAlphaOnly);
        if (!ctx) return;
        CGContextSetShouldAntialias(ctx, !cv.mono);
        CGContextSetShouldSmoothFonts(ctx, false);
        CGContextSetShouldSubpixelPositionFonts(ctx, true);
        CGContextSetShouldSubpixelQuantizeFonts(ctx, false);
        CGContextTranslateCTM(ctx, ox * sc - r.left, h - (base * sc - r.top));   // CoreGraphics: y up
        CGContextRotateCTM(ctx, rf.angle);
        CGContextScaleCTM(ctx, sc, sc);
        CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
        if (rf.synthBold) { CGContextSetTextDrawingMode(ctx, kCGTextFillStroke); CGContextSetLineWidth(ctx, std::max(1.0, rf.em / 24.0)); }
        for (size_t i = 0; i < s.size(); i++) {
            u8 ch = u8(s[i]);
            if (rf.gkind[ch] != RealFont::Glyph::Normal) continue;
            CGContextSaveGState(ctx);
            CGContextTranslateCTM(ctx, l.x[i], 0);
            CGContextScaleCTM(ctx, rf.hscale, 1);
            CGPoint zero = CGPointZero;
            CTFontDrawGlyphs(rf.fonts[rf.fontOf[ch]].get(), &rf.gid[ch], &zero, 1, ctx);
            CGContextRestoreGState(ctx);
        }
        for (auto& b : bars.v) CGContextFillRect(ctx, CGRectMake(b.x, -b.y - b.h, b.w, b.h));
        CGContextRelease(ctx);
    } else {
        // Raster and stroke glyphs: look every target pixel up in the upright masks.
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                double px = (r.left + x + 0.5) / sc - ox, py = (r.top + y + 0.5) / sc - base;
                double along = px * ca - py * sa, below = px * sa + py * ca;
                u8 v = 0;
                size_t i = size_t(std::upper_bound(l.ix.begin(), l.ix.end(), int(std::floor(along))) - l.ix.begin());
                for (size_t k = i > 1 ? i - 2 : 0; k < std::min(i + 1, s.size()); k++) {
                    const GlyphMask& g = rf.mask(u8(s[k]), 1, 0, cv.mono);
                    int gx = int(std::floor(along - l.x[k])) - g.left, gy = int(std::floor(below)) - g.top;
                    if (gx >= 0 && gy >= 0 && gx < g.w && gy < g.h) v = std::max(v, g.a[size_t(gy) * size_t(g.w) + size_t(gx)]);
                }
                for (auto& b : bars.v) if (along >= b.x && along < b.x + b.w && below >= b.y && below < b.y + b.h) v = 255;
                mask[size_t(y) * size_t(w) + size_t(x)] = v;
            }
    }
    const bool paper = dc.kind == DcKind::Printer;
    if (paper) printTextBegin(dc, r);
    const Overdraw over(dc, cv, rf, s, r, pixel);
    blendMask(cv, r.left, r.top, mask.data(), w, h, w, pixel);
    if (paper) {
        TextRun run;
        run.font = keep;
        run.chars = s;
        run.x = l.x;
        run.originX = ox;
        run.originY = base;
        run.angle = rf.angle;
        run.pixel = pixel;
        run.clip = cv.clip;
        run.bars = bars.v;
        printTextEnd(dc, std::move(run));
    }
}

// Background of rotated opaque text.
void fillRotatedCell(Dc& dc, const RealFont& rf, double ox, double base, int width, u32 pixel) {
    const double ca = std::cos(rf.angle), sa = std::sin(rf.angle);
    auto dev = [&](double a, double d) { return CGPointMake(ox + a * ca + d * sa, base - a * sa + d * ca); };
    CGPoint c[4] = {dev(0, -rf.tm.ascent), dev(width, -rf.tm.ascent), dev(width, rf.tm.descent), dev(0, rf.tm.descent)};
    if (std::abs(ca) < 1e-6 || std::abs(sa) < 1e-6) {          // quarter turns stay rectangles
        Rect r{int(std::lround(std::min(c[0].x, c[2].x))), int(std::lround(std::min(c[0].y, c[2].y))),
               int(std::lround(std::max(c[0].x, c[2].x))), int(std::lround(std::max(c[0].y, c[2].y)))};
        fillRegionColor(dc, Region(r), pixel);
        return;
    }
    double y0 = 1e9, y1 = -1e9;
    for (auto& p : c) { y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
    std::vector<Rect> rows;
    int from = std::max(int(std::floor(y0)), -32000), to = std::min(int(std::ceil(y1)), 32000);
    for (int y = from; y < to; y++) {
        double my = y + 0.5, l = 1e9, r = -1e9;
        for (int i = 0; i < 4; i++) {
            CGPoint a = c[i], b = c[(i + 1) % 4];
            if ((a.y <= my) == (b.y <= my)) continue;
            double x = a.x + (my - a.y) * (b.x - a.x) / (b.y - a.y);
            l = std::min(l, x);
            r = std::max(r, x);
        }
        Rect row{int(std::lround(l)), y, int(std::lround(r)), y + 1};
        if (l < r && !row.empty()) rows.push_back(row);
    }
    fillRegionColor(dc, Region::fromRects(std::move(rows)), pixel);
}

void recordExtTextOut(Dc& dc, int x, int y, u16 options, const Rect* r, std::string_view s, const s16* dx) {
    std::vector<u16> p{u16(y), u16(x), u16(s.size()), u16(r ? options : options & ~(ETO_OPAQUE | ETO_CLIPPED))};
    if (r && (options & (ETO_OPAQUE | ETO_CLIPPED))) for (int v : {r->left, r->top, r->right, r->bottom}) p.push_back(u16(clamp16(v)));
    for (size_t i = 0; i < s.size(); i += 2) p.push_back(u16(u8(s[i]) | (i + 1 < s.size() ? u8(s[i + 1]) << 8 : 0)));
    if (dx) for (size_t i = 0; i < s.size(); i++) p.push_back(u16(dx[i]));
    metaRecord(dc, META_EXTTEXTOUT, p);
}

int absUnscaleX(const Dc& dc, int v) { return std::abs(unscaleX(dc, v)); }
int absUnscaleY(const Dc& dc, int v) { return std::abs(unscaleY(dc, v)); }

TextMetrics logicalMetrics(const Dc& dc, const TextMetrics& t) {
    TextMetrics o = t;
    o.ascent = absUnscaleY(dc, t.ascent);
    o.height = absUnscaleY(dc, t.height);
    o.descent = o.height - o.ascent;
    o.internalLeading = absUnscaleY(dc, t.internalLeading);
    o.externalLeading = absUnscaleY(dc, t.externalLeading);
    o.aveCharWidth = std::max(1, absUnscaleX(dc, t.aveCharWidth));
    o.maxCharWidth = std::max(1, absUnscaleX(dc, t.maxCharWidth));
    o.overhang = absUnscaleX(dc, t.overhang);
    return o;
}

int extentWidth(const Dc& dc, const RealFont& rf, std::string_view s) {
    if (s.empty()) return 0;
    return absUnscaleX(dc, layoutText(dc, rf, s, nullptr).width() + rf.tm.overhang);
}

// Temporarily forces text attributes of a DC; tolerates the DC dying in between.
struct AttrGuard {
    HDC16 h; u16 align, bkMode;
    explicit AttrGuard(Dc& dc) : h(dc.h), align(dc.s.textAlign), bkMode(dc.s.bkMode) {}
    ~AttrGuard() { if (Dc* d = dcPtr(h)) { d->s.textAlign = align; d->s.bkMode = bkMode; } }
};

}  // namespace

// ---- ExtTextOut ----------------------------------------------------------------------------------
bool extTextOut(Dc& dc, int x, int y, u16 options, const Rect* logicalRect, std::string_view s, const s16* dx) {
    if (isMeta(dc)) { recordExtTextOut(dc, x, y, options, logicalRect, s, dx); return true; }
    const bool clipped = logicalRect && (options & ETO_CLIPPED), filled = logicalRect && (options & ETO_OPAQUE);
    Rect box = logicalRect ? lpToDp(dc, *logicalRect) : Rect{};
    Ink ink{};
    if (filled) ink = inkFor(dc, box, true);
    if (filled && !box.empty()) fillRegionColor(dc, Region(box), ink.bg);
    if (s.empty()) return true;

    RealFontPtr keep = realize(dc);
    RealFont& rf = *keep;
    const u16 align = dc.s.textAlign;
    const bool useCp = align & TA_UPDATECP;
    Point ref = lpToDp(dc, useCp ? dc.s.cur : Point{x, y});
    Layout l = layoutText(dc, rf, s, dx);
    const int width = l.width() + rf.tm.overhang;
    int offX = 0, offY = rf.tm.ascent;
    if ((align & TA_CENTER) == TA_CENTER) offX = -width / 2;
    else if (align & TA_RIGHT) offX = -width;
    if ((align & TA_BASELINE) == TA_BASELINE) offY = 0;
    else if (align & TA_BOTTOM) offY = -rf.tm.descent;

    const bool opaque = dc.s.bkMode == OPAQUE;
    double ca = 1, sa = 0;
    if (rf.angle == 0) {
        int ox = ref.x + offX, base = ref.y + offY;
        Rect cell{ox, base - rf.tm.ascent, ox + width, base + rf.tm.descent};
        if (clipped) cell = cell.intersect(box);
        if (!filled) ink = inkFor(dc, cell, opaque);
        if (opaque && !cell.empty() && !(filled && cell.intersect(box) == cell)) fillRegionColor(dc, Region(cell), ink.bg);
        Canvas cv(dc);
        if (cv) {
            if (clipped) cv.clip = cv.clip.intersect(Region(box));
            if (!cv.clip.empty()) drawStraight(dc, cv, rf, keep, ox, base, s, l, ink.fg);
        }
    } else {
        ca = std::cos(rf.angle);
        sa = std::sin(rf.angle);
        double ox = ref.x + offX * ca + offY * sa, base = ref.y - offX * sa + offY * ca;
        if (!filled) {
            const double dx = width * ca, dy = -width * sa;      // from the start of the base line to its end
            const Rect around{int(ox + std::min(0.0, dx)), int(base + std::min(0.0, dy)), int(ox + std::max(0.0, dx)), int(base + std::max(0.0, dy))};
            const int m = rf.tm.height;
            ink = inkFor(dc, {around.left - m, around.top - m, around.right + m, around.bottom + m}, opaque);
        }
        if (opaque) fillRotatedCell(dc, rf, ox, base, width, ink.bg);
        Canvas cv(dc);
        if (cv) {
            if (clipped) cv.clip = cv.clip.intersect(Region(box));
            if (!cv.clip.empty()) drawRotated(dc, cv, rf, keep, ox, base, s, l, ink.fg);
        }
    }
    if (useCp && (align & TA_CENTER) != TA_CENTER) {
        int w = align & TA_RIGHT ? -l.width() : l.width();
        if (rf.angle == 0) dc.s.cur.x += unscaleX(dc, w);
        else dc.s.cur = dpToLp(dc, {ref.x + int(std::lround(w * ca)), ref.y - int(std::lround(w * sa))});
    }
    return true;
}

// ---- services for USER ---------------------------------------------------------------------------
HGDIOBJ16 createFontIndirect(int height, int weight, bool italic, const char* face, u8 charset, u8 pitch) {
    auto f = std::make_unique<Font>();
    f->lf.height = s16(height);
    f->lf.weight = s16(weight);
    f->lf.italic = italic ? 1 : 0;
    f->lf.charSet = charset;
    f->lf.pitchAndFamily = pitch;
    f->lf.face = std::string(face ? face : "").substr(0, 31);
    return addObj(std::move(f));
}

void textOut(HDC16 hdc, int x, int y, std::string_view s, const Rect* clip, bool opaque) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    AttrGuard g(*dc);
    dc->s.textAlign = 0;
    dc->s.bkMode = opaque ? OPAQUE : TRANSPARENT;
    extTextOut(*dc, x, y, clip ? ETO_CLIPPED : 0, clip, s, nullptr);
}

void textExtent(HDC16 hdc, std::string_view s, int& w, int& h) {
    w = h = 0;
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    RealFontPtr rf = realize(*dc);
    w = extentWidth(*dc, *rf, s);
    h = absUnscaleY(*dc, rf->tm.height);
}

std::vector<int> caretPositions(HDC16 hdc, std::string_view s) {
    std::vector<int> out(s.size() + 1, 0);
    Dc* dc = dcPtr(hdc);
    if (!dc) return out;
    RealFontPtr rf = realize(*dc);
    Layout l = layoutText(*dc, *rf, s, nullptr);
    for (size_t i = 0; i < s.size(); i++) out[i] = absUnscaleX(*dc, int(std::lround(l.x[i])));
    out[s.size()] = absUnscaleX(*dc, l.width());
    return out;
}

FontInfo fontInfo(HDC16 hdc) {
    FontInfo f{};
    Dc* dc = dcPtr(hdc);
    if (!dc) return f;
    TextMetrics t = logicalMetrics(*dc, realize(*dc)->tm);
    f.height = t.height;
    f.ascent = t.ascent;
    f.descent = t.descent;
    f.internalLeading = t.internalLeading;
    f.externalLeading = t.externalLeading;
    f.aveCharWidth = t.aveCharWidth;
    f.maxCharWidth = t.maxCharWidth;
    f.fixedPitch = !(t.pitchAndFamily & TMPF_FIXED_PITCH);
    return f;
}

void setShowMnemonics(bool show) { g_showMnemonics = show; }
bool showMnemonics() { return g_showMnemonics; }

std::string stripPrefix(std::string_view s, int* mnemonicPos) {
    std::string o;
    int pos = -1;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '&') {
            if (i + 1 == s.size()) break;                    // a trailing & disappears
            i++;
            if (s[i] != '&') pos = int(o.size());
        }
        o += s[i];
    }
    if (mnemonicPos) *mnemonicPos = pos;
    return o;
}

namespace {

// DrawText measures in device units, so that wrapping agrees with what ExtTextOut puts on the screen.
struct DrawTextRun {
    Dc& dc;
    const RealFont& rf;
    int extra;
    int tab = 0;                             // tab distance, 0 = tabs are ordinary characters

    int width(std::string_view s, int at = 0) const {
        int x = at;
        for (char ch : s) {
            u8 c = u8(ch);
            if (c == '\t' && tab) x = (x / tab + 1) * tab;
            else x += rf.adv[c] + extra;
        }
        return x - at;
    }
};

}  // namespace

int drawText(HDC16 hdc, std::string_view text, Rect& r, u16 fmt) {
    Dc* dcp = dcPtr(hdc);
    if (!dcp) return 0;
    Dc& dc = *dcp;
    int tabChars = 8;
    if (fmt & DT_TABSTOP) {                  // the high byte is the tab distance, not flags
        tabChars = std::max(1, fmt >> 8);
        fmt = u16((fmt & 0xFF) | DT_EXPANDTABS);
    }
    RealFontPtr keep = realize(dc);
    const RealFont& rf = *keep;
    const bool single = fmt & DT_SINGLELINE;

    std::string s;
    std::vector<size_t> marks;               // characters with a mnemonic underline
    s.reserve(text.size());
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        if (c == '&' && !(fmt & DT_NOPREFIX)) {
            if (++i >= text.size()) break;
            if (text[i] != '&') marks.push_back(s.size());
            s += text[i];
        } else if (single && (c == '\r' || c == '\n')) {
            if (c == '\n' || i + 1 >= text.size() || text[i + 1] != '\n') s += ' ';
        } else {
            s += c;
        }
    }

    DrawTextRun m{dc, rf, dc.s.charExtra ? scaleX(dc, dc.s.charExtra) : 0};
    if (fmt & DT_EXPANDTABS) m.tab = std::max(1, tabChars * rf.tm.aveCharWidth);
    const int wrap = (fmt & DT_WORDBREAK) && !single ? std::abs(scaleX(dc, r.right - r.left)) : -1;

    struct Line { size_t from, to; int width; };
    std::vector<Line> lines;
    if (single) {
        lines.push_back({0, s.size(), m.width(s)});
    } else {
        size_t at = 0;
        std::string_view v(s);
        while (at < s.size()) {
            size_t end = at;
            while (end < s.size() && s[end] != '\r' && s[end] != '\n') end++;
            size_t next = end;
            if (next < s.size()) next += s[next] == '\r' && next + 1 < s.size() && s[next + 1] == '\n' ? 2 : 1;
            if (wrap < 0) {
                lines.push_back({at, end, m.width(v.substr(at, end - at))});
            } else {
                size_t p = at;
                do {
                    // Take words while they fit; the first word of a line always goes in.
                    size_t good = p, q = p;
                    int x = 0;
                    while (q < end) {
                        size_t w = q;
                        while (w < end && (s[w] == ' ' || s[w] == '\t')) w++;
                        while (w < end && s[w] != ' ' && s[w] != '\t') w++;
                        int nx = x + m.width(v.substr(q, w - q), x);
                        if (nx > wrap && good > p) break;
                        x = nx;
                        good = q = w;
                        if (nx > wrap) break;
                    }
                    if (good >= end) { lines.push_back({p, end, m.width(v.substr(p, end - p))}); break; }
                    lines.push_back({p, good, m.width(v.substr(p, good - p))});
                    p = good;
                    while (p < end && s[p] == ' ') p++;     // blanks at the break disappear
                } while (p < end);
            }
            at = next;
        }
    }

    const int lineH = rf.tm.height + ((fmt & DT_EXTERNALLEADING) ? rf.tm.externalLeading : 0);
    const int down = scaleY(dc, 100) < 0 ? -1 : 1, across = scaleX(dc, 100) < 0 ? -1 : 1;
    const int total = lineH * int(lines.size());
    int widest = 0;
    for (const Line& l : lines) widest = std::max(widest, l.width);
    const int height = absUnscaleY(dc, total);
    if (fmt & DT_CALCRECT) {
        r.right = r.left + across * absUnscaleX(dc, widest);
        r.bottom = r.top + down * height;
        return height;
    }
    if (s.empty()) return height;

    // From here on in device units; converted back for each piece because metafile DCs need logical ones.
    const Rect clipRect = r;
    AttrGuard g(dc);
    dc.s.textAlign = 0;
    const int boxW = std::abs(scaleX(dc, r.right - r.left)), boxH = std::abs(scaleY(dc, r.bottom - r.top));
    int y = 0;
    if (single && (fmt & DT_VCENTER)) y = (boxH - total) / 2;
    else if (single && (fmt & DT_BOTTOM)) y = boxH - total;
    const bool clip = !(fmt & DT_NOCLIP);
    for (const Line& l : lines) {
        int x = 0;
        if (fmt & DT_CENTER) x = (boxW - l.width) / 2;
        else if (fmt & DT_RIGHT) x = boxW - l.width;
        const int ly = r.top + down * absUnscaleY(dc, std::abs(y)) * (y < 0 ? -1 : 1);
        if (!clip || (y + lineH > 0 && y < boxH)) {
            auto lx = [&](int dx) { return r.left + across * (dx < 0 ? -absUnscaleX(dc, dx) : absUnscaleX(dc, dx)); };
            size_t p = l.from;
            int col = 0;                     // distance from the start of the line
            while (p < l.to) {
                size_t q = p;
                if (m.tab) while (q < l.to && s[q] != '\t') q++;
                else q = l.to;
                std::string_view seg = std::string_view(s).substr(p, q - p);
                if (!seg.empty()) {
                    extTextOut(dc, lx(x + col), ly, clip ? ETO_CLIPPED : 0, clip ? &clipRect : nullptr, seg, nullptr);
                    if (g_showMnemonics)
                        for (size_t k : marks) {
                            if (k < p || k >= q) continue;
                            Layout ll = layoutText(dc, rf, seg, nullptr);
                            Point o = lpToDp(dc, Point{lx(x + col), ly});
                            int a = o.x + int(std::lround(ll.x[k - p])), b = a + rf.adv[u8(s[k])];
                            int uy = o.y + rf.tm.ascent + std::max(1, int(std::lround(rf.underlineTop)));
                            Rect u{a, uy, b, uy + std::max(1, int(std::lround(rf.underlineThick)))};
                            if (clip) u = u.intersect(lpToDp(dc, clipRect));
                            if (!u.empty() && !isMeta(dc)) fillRegionColor(dc, Region(u), inkFor(dc, {o.x, o.y, o.x + ll.width(), o.y + rf.tm.height}, dc.s.bkMode == OPAQUE).fg);
                        }
                    col += m.width(seg, col);
                }
                if (q < l.to) { col = (col / m.tab + 1) * m.tab; q++; }
                p = q;
            }
        }
        y += lineH;
    }
    return height;
}

u32 tabbedText(HDC16 hdc, int x, int y, std::string_view s, int tabCount, const s16* tabs, int tabOrigin, bool draw) {
    Dc* dcp = dcPtr(hdc);
    if (!dcp) return 0;
    Dc& dc = *dcp;
    RealFontPtr keep = realize(dc);
    const RealFont& rf = *keep;
    const int ave = std::max(1, absUnscaleX(dc, rf.tm.aveCharWidth)), height = absUnscaleY(dc, rf.tm.height);
    const int every = tabCount == 1 && tabs ? std::max(1, std::abs(int(tabs[0]))) : 8 * ave;
    const bool listed = tabCount > 1 && tabs;
    AttrGuard g(dc);
    const bool useCp = draw && (dc.s.textAlign & TA_UPDATECP);
    if (useCp) { x = dc.s.cur.x; y = dc.s.cur.y; }
    if (draw) dc.s.textAlign &= TA_BASELINE;       // keep only the vertical alignment
    const int startX = x;
    int nextTab = 0;
    size_t p = 0;
    while (true) {
        size_t q = s.find('\t', p);
        if (q == std::string_view::npos) q = s.size();
        std::string_view seg = s.substr(p, q - p);
        int w = extentWidth(dc, rf, seg);
        if (draw && !seg.empty()) extTextOut(dc, x, y, 0, nullptr, seg, nullptr);
        x += w;
        if (q >= s.size()) break;
        // Move to the next stop beyond the pen; past the end of the list the default spacing continues.
        int rel = x - tabOrigin, stop = -1;
        while (listed && nextTab < tabCount) {
            int t = tabs[nextTab++];
            if (t < 0) {                     // right-aligned stop: the next piece ends there
                size_t e = s.find('\t', q + 1);
                if (e == std::string_view::npos) e = s.size();
                t = -t - extentWidth(dc, rf, s.substr(q + 1, e - q - 1));
            }
            if (t > rel) { stop = t; break; }
        }
        if (stop < 0) stop = rel < 0 ? 0 : (rel / every + 1) * every;
        int to = tabOrigin + stop;
        if (draw && dc.s.bkMode == OPAQUE && !isMeta(dc) && to > x) {
            int top = y;
            if ((dc.s.textAlign & TA_BASELINE) == TA_BASELINE) top = y - absUnscaleY(dc, rf.tm.ascent);
            else if (dc.s.textAlign & TA_BOTTOM) top = y - height;
            const Rect gap = lpToDp(dc, Rect{x, top, to, top + height});
            fillRegionColor(dc, Region(gap), inkFor(dc, gap, true).bg);
        }
        x = to;
        p = q + 1;
    }
    if (useCp) dc.s.cur.x = x;
    return make32(u16(clamp16(x - startX)), u16(clamp16(height)));
}

bool grayString(HDC16 hdc, HGDIOBJ16 brush, FarPtr proc, u32 data, int count, int x, int y, int w, int h) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return false;
    std::string s;
    FarPtr text(data);
    if (!proc || !count || !w || !h) {                       // measuring takes the data for text, too
        if (count == 0) { s = guestStr(text, 65535); count = int(s.size()); }
        else if (!guestText(text, count, s)) return false;
        if (!w || !h) {
            int tw, th;
            textExtent(hdc, s, tw, th);
            if (!w) w = tw;
            if (!h) h = th;
        }
    }
    u32 color = sysColor(COLOR_GRAYTEXT);
    if (Brush* b = brushPtr(brush); b && b->style == BS_SOLID) color = b->color;
    DcState saved = dc->s;
    dc->s.textColor = color;
    dc->s.bkMode = TRANSPARENT;
    bool ok = true;
    if (!proc) {
        dc->s.textAlign = 0;
        extTextOut(*dc, x, y, 0, nullptr, s, nullptr);
    } else {
        // The callback draws its item at (0, 0). Give it the real DC with the origin moved there, so that
        // its text comes out at full resolution, in the grey colour.
        Point o = lpToDp(*dc, Point{x, y}), z = lpToDp(*dc, Point{0, 0});
        dc->s.vpOrg.x += o.x - z.x;
        dc->s.vpOrg.y += o.y - z.y;
        Rect box = lpToDp(*dc, Rect{0, 0, w, h});
        Region clip(box);
        dc->s.clip = dc->s.clip ? dc->s.clip->intersect(clip) : clip;
        api::CallOpts co;
        if (Task* t = sched::cur()) co.ax = t->hInst;
        ok = u16(api::callFar(proc, api::Args().w(hdc).d(data).w(u16(count)), co)) != 0;
        dc = dcPtr(hdc);
        if (!dc) return false;
    }
    dc->s = std::move(saved);
    return ok;
}

// ---- exports: text output and attributes ---------------------------------------------------------
namespace {

u16 TextOut(u16 hdc, s16 x, s16 y, FarPtr str, s16 n) {
    Dc* dc = dcPtr(hdc);
    std::string s;
    if (!dc || !guestText(str, n, s)) return 0;
    if (isMeta(*dc)) {
        std::vector<u16> p{u16(s.size())};
        for (size_t i = 0; i < s.size(); i += 2) p.push_back(u16(u8(s[i]) | (i + 1 < s.size() ? u8(s[i + 1]) << 8 : 0)));
        p.push_back(u16(y));
        p.push_back(u16(x));
        metaRecord(*dc, META_TEXTOUT, p);
        return 1;
    }
    return extTextOut(*dc, x, y, 0, nullptr, s, nullptr);
}

u16 ExtTextOut(u16 hdc, s16 x, s16 y, u16 options, FarPtr rect, FarPtr str, u16 n, FarPtr dx) {
    Dc* dc = dcPtr(hdc);
    std::string s;
    if (!dc || n > 0x7FFF || !guestText(str, s16(n), s)) return 0;
    Rect r;
    bool haveRect = rect && mem::valid(rect, 8);
    if (haveRect) r = mem::rdRect(rect);
    std::vector<s16> d;
    if (dx && !s.empty()) {
        if (!mem::valid(dx, u32(s.size()) * 2)) return 0;
        d.resize(s.size());
        std::memcpy(d.data(), mem::ptr(dx, u32(s.size()) * 2), s.size() * 2);
    }
    return extTextOut(*dc, x, y, options, haveRect ? &r : nullptr, s, d.empty() ? nullptr : d.data());
}

bool extentOf(u16 hdc, FarPtr str, s16 n, int& w, int& h) {
    Dc* dc = dcPtr(hdc);
    std::string s;
    if (!dc || !guestText(str, n, s)) return false;
    textExtent(hdc, s, w, h);
    return true;
}
u32 GetTextExtent(u16 hdc, FarPtr str, s16 n) {
    int w = 0, h = 0;
    if (!extentOf(hdc, str, n, w, h)) return 0;
    return make32(u16(std::min(w, 0xFFFF)), u16(std::min(h, 0xFFFF)));
}
u16 GetTextExtentPoint(u16 hdc, FarPtr str, s16 n, FarPtr out) {
    int w = 0, h = 0;
    if (!mem::valid(out, 4, true) || !extentOf(hdc, str, n, w, h)) return 0;
    mem::wr16(out, u16(clamp16(w)));
    mem::wr16(out + 2, u16(clamp16(h)));
    return 1;
}

u16 GetTextAlign(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? dc->s.textAlign : 0; }
u16 SetTextAlign(u16 hdc, u16 v) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SETTEXTALIGN, {v});
    return std::exchange(dc->s.textAlign, u16(v & 0x1F));
}
s16 GetTextCharacterExtra(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? s16(dc->s.charExtra) : s16(-32768); }
s16 SetTextCharacterExtra(u16 hdc, s16 v) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return -32768;
    if (isMeta(*dc)) metaRecord(*dc, META_SETTEXTCHAREXTRA, {u16(v)});
    return s16(std::exchange(dc->s.charExtra, std::abs(int(v))));
}
s16 SetTextJustification(u16 hdc, s16 extra, s16 count) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SETTEXTJUSTIFICATION, {u16(count), u16(extra)});
    dc->s.breakExtra = extra && count > 0 ? std::abs(int(extra)) : 0;
    dc->s.breakCount = extra && count > 0 ? count : 0;
    return 1;
}
u32 SetMapperFlags(u16 hdc, u32 flags) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SETMAPPERFLAGS, {lo16(flags), hi16(flags)});
    return std::exchange(dc->s.mapperFlags, flags);
}
u32 GetAspectRatioFilter(u16) { return 0; }
u16 GetAspectRatioFilterEx(u16 hdc, FarPtr out) {
    if (!dcPtr(hdc) || !mem::valid(out, 4, true)) return 0;
    mem::wr32(out, 0);
    return 1;
}

// ---- exports: fonts and metrics ------------------------------------------------------------------
u16 newFont(LogFont lf) {
    loadIniFonts();
    auto f = std::make_unique<Font>();
    f->lf = std::move(lf);
    return addObj(std::move(f));
}
u16 CreateFont(s16 height, s16 width, s16 esc, s16 orient, s16 weight, u16 italic, u16 underline, u16 strike, u16 charset, u16 outPrec,
               u16 clipPrec, u16 quality, u16 pitch, FarPtr face) {
    LogFont lf;
    lf.height = height; lf.width = width; lf.escapement = esc; lf.orientation = orient; lf.weight = weight;
    lf.italic = u8(italic); lf.underline = u8(underline); lf.strikeOut = u8(strike); lf.charSet = u8(charset);
    lf.outPrecision = u8(outPrec); lf.clipPrecision = u8(clipPrec); lf.quality = u8(quality); lf.pitchAndFamily = u8(pitch);
    lf.face = guestStr(face, 31);
    return newFont(std::move(lf));
}
u16 CreateFontIndirect(FarPtr p) { return mem::valid(p, 18) ? newFont(readLogFont(p)) : u16(0); }

s16 GetTextFace(u16 hdc, s16 n, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    std::string face = realize(*dc)->face;
    if (!out) return s16(face.size() + 1);
    if (n <= 0 || !mem::valid(out, u32(n), true)) return 0;
    return s16(mem::putStr(out, face, size_t(n)));
}
u16 GetTextMetrics(u16 hdc, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !mem::valid(out, 31, true)) return 0;
    encodeTextMetric(logicalMetrics(*dc, realize(*dc)->tm), dc->dpiX, dc->dpiY, mem::ptr(out, 31));
    return 1;
}
u16 GetCharWidth(u16 hdc, u16 first, u16 last, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc || first > last || last > 255 || !mem::valid(out, u32(last - first + 1) * 2, true)) return 0;
    RealFontPtr rf = realize(*dc);
    for (int c = first; c <= last; c++) mem::wr16(out + (c - first) * 2, u16(absUnscaleX(*dc, rf->adv[c])));
    return 1;
}
u16 GetCurLogFont(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? dc->s.font : 0; }

// Ink box of a character in device units, y up from the baseline. False when it has no ink.
bool inkBox(const RealFont& rf, u8 c, CGRect& box) {
    if (rf.gkind[c] != RealFont::Glyph::Normal || !rf.ct()) return false;
    CGGlyph g = rf.gid[c];
    CGRect b = CTFontGetBoundingRectsForGlyphs(rf.fonts[rf.fontOf[c]].get(), kCTFontOrientationHorizontal, &g, nullptr, 1);
    if (CGRectIsNull(b) || b.size.width <= 0 || b.size.height <= 0) return false;
    box = CGRectMake(b.origin.x * rf.hscale, b.origin.y, b.size.width * rf.hscale, b.size.height);
    return true;
}
u16 GetCharABCWidths(u16 hdc, u16 first, u16 last, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc || first > last || last > 255 || !mem::valid(out, u32(last - first + 1) * 6, true)) return 0;
    RealFontPtr rf = realize(*dc);
    if (!rf->trueType) return 0;             // only TrueType fonts have ABC widths
    for (int c = first; c <= last; c++) {
        int a = 0, b = rf->adv[c];
        CGRect box;
        if (inkBox(*rf, u8(c), box)) {
            a = int(std::floor(box.origin.x + 0.25));
            b = std::max(1, int(std::ceil(CGRectGetMaxX(box) - 0.25)) - a);
        }
        int cc = rf->adv[c] - a - b;
        FarPtr p = out + (c - first) * 6;
        mem::wr16(p, u16(unscaleX(*dc, a)));
        mem::wr16(p + 2, u16(absUnscaleX(*dc, b)));
        mem::wr16(p + 4, u16(unscaleX(*dc, cc)));
    }
    return 1;
}

int be16(const std::vector<u8>& t, size_t o) { return o + 1 < t.size() ? t[o] << 8 | t[o + 1] : 0; }
int bes16(const std::vector<u8>& t, size_t o) { return s16(be16(t, o)); }

u16 GetOutlineTextMetrics(u16 hdc, u16 size, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    RealFontPtr rf = realize(*dc);
    if (!rf->trueType || !rf->ct()) return 0;
    auto cf = [&](CFStringRef key) {
        CfRef<CFStringRef> s(CTFontCopyName(rf->ct(), key));
        const char* c = s ? ((__bridge NSString*)s.get()).UTF8String : nullptr;
        return text::fromUtf8(c ? c : "");
    };
    std::string family = rf->face, style = cf(kCTFontStyleNameKey), full = cf(kCTFontFullNameKey), unique = cf(kCTFontUniqueNameKey);
    u32 need = 114 + u32(family.size() + full.size() + style.size() + unique.size()) + 4;
    if (!out) return u16(need);
    if (size < 114 || !mem::valid(out, size, true)) return 0;
    std::vector<u8> b(need, 0);
    auto w = [&](size_t at, int v) { b[at] = u8(v); b[at + 1] = u8(v >> 8); };
    double upem = CTFontGetUnitsPerEm(rf->ct()), k = rf->em / upem;
    auto lx = [&](double units) { return unscaleX(*dc, int(std::lround(units * k * rf->hscale))); };
    auto ly = [&](double units) { int v = int(std::lround(units * k)); return v < 0 ? -absUnscaleY(*dc, v) : absUnscaleY(*dc, v); };
    std::vector<u8> os2 = fontTable(*rf, "OS/2"), hhea = fontTable(*rf, "hhea"), head = fontTable(*rf, "head"), post = fontTable(*rf, "post");
    w(0, int(need));
    encodeTextMetric(logicalMetrics(*dc, rf->tm), dc->dpiX, dc->dpiY, &b[2]);
    for (size_t i = 0; i < 10 && 32 + i < os2.size(); i++) b[34 + i] = os2[32 + i];   // PANOSE
    w(44, be16(os2, 62));                                     // fsSelection
    w(46, be16(os2, 8));                                      // fsType
    w(48, hhea.size() >= 22 ? bes16(hhea, 18) : 1);
    w(50, hhea.size() >= 22 ? bes16(hhea, 20) : 0);
    w(52, post.size() >= 8 ? int(std::lround((bes16(post, 4) + be16(post, 6) / 65536.0) * 10)) : 0);
    w(54, int(upem));
    w(56, ly(os2.size() >= 72 ? bes16(os2, 68) : CTFontGetAscent(rf->ct()) / k));
    w(58, ly(os2.size() >= 72 ? bes16(os2, 70) : -CTFontGetDescent(rf->ct()) / k));
    w(60, ly(os2.size() >= 74 ? be16(os2, 72) : 0));
    w(62, absUnscaleY(*dc, int(std::lround(CTFontGetCapHeight(rf->ct())))));
    w(64, absUnscaleY(*dc, int(std::lround(CTFontGetXHeight(rf->ct())))));
    if (head.size() >= 44) { w(66, lx(bes16(head, 36))); w(68, ly(bes16(head, 42))); w(70, lx(bes16(head, 40))); w(72, ly(bes16(head, 38))); }
    w(74, ly(bes16(hhea, 4)));
    w(76, ly(bes16(hhea, 6)));
    w(78, ly(bes16(hhea, 8)));
    w(80, head.size() >= 48 ? be16(head, 46) : 9);
    for (int i = 0; i < 8; i++) { double v = bes16(os2, size_t(10 + i * 2)); w(size_t(82 + i * 2), i & 1 ? ly(v) : lx(v)); }   // sub/superscripts
    w(98, ly(bes16(os2, 26)));
    w(100, ly(bes16(os2, 28)));
    w(102, ly(post.size() >= 12 ? bes16(post, 8) : -upem * 0.1));
    w(104, std::max(1, ly(post.size() >= 12 ? bes16(post, 10) : upem * 0.05)));
    size_t at = 114, slot = 106;
    for (const std::string* s : {&family, &full, &style, &unique}) {   // face name is the full name
        w(slot, int(at));
        slot += 2;
        std::copy(s->begin(), s->end(), b.begin() + long(at));
        at += s->size() + 1;
    }
    std::memcpy(mem::ptr(out, size), b.data(), std::min<size_t>(size, b.size()));
    return u16(std::min<u32>(size, need));
}

// ---- GetGlyphOutline -----------------------------------------------------------------------------
struct Contour { CGPoint start; std::vector<std::pair<u16, std::vector<CGPoint>>> curves; CGPoint last; };

void collectPath(void* info, const CGPathElement* e) {
    auto& cs = *static_cast<std::vector<Contour>*>(info);
    auto add = [&](u16 type, std::initializer_list<CGPoint> pts) {
        if (cs.empty()) return;
        Contour& c = cs.back();
        if (type == TT_PRIM_LINE && !c.curves.empty() && c.curves.back().first == TT_PRIM_LINE) c.curves.back().second.push_back(*pts.begin());
        else c.curves.push_back({type, pts});
        c.last = *(pts.end() - 1);
    };
    const CGPoint* p = e->points;
    switch (e->type) {
    case kCGPathElementMoveToPoint: cs.push_back({p[0], {}, p[0]}); break;
    case kCGPathElementAddLineToPoint: add(TT_PRIM_LINE, {p[0]}); break;
    case kCGPathElementAddQuadCurveToPoint: add(TT_PRIM_QSPLINE, {p[0], p[1]}); break;
    case kCGPathElementAddCurveToPoint: {
        if (cs.empty()) break;
        // Cubic outlines become quadratic pieces, which is all TrueType consumers understand.
        CGPoint a = cs.back().last;
        auto mix = [](CGPoint u, CGPoint v, double t) { return CGPointMake(u.x + (v.x - u.x) * t, u.y + (v.y - u.y) * t); };
        auto at = [&](double t) { CGPoint q0 = mix(a, p[0], t), q1 = mix(p[0], p[1], t), q2 = mix(p[1], p[2], t); return mix(mix(q0, q1, t), mix(q1, q2, t), t); };
        auto tangent = [&](double t) {
            CGPoint d0 = mix(a, p[0], t), d1 = mix(p[0], p[1], t), d2 = mix(p[1], p[2], t), e0 = mix(d0, d1, t), e1 = mix(d1, d2, t);
            return CGPointMake((e1.x - e0.x) * 3, (e1.y - e0.y) * 3);
        };
        constexpr int kParts = 4;
        for (int i = 0; i < kParts; i++) {
            double t0 = double(i) / kParts, h = 1.0 / kParts;
            CGPoint s = at(t0), m = tangent(t0), end = i + 1 == kParts ? p[2] : at(t0 + h);
            CGPoint ctl = CGPointMake(s.x + m.x * h / 2, s.y + m.y * h / 2);
            add(TT_PRIM_QSPLINE, {ctl, end});
        }
        break;
    }
    case kCGPathElementCloseSubpath: break;
    }
}

u32 GetGlyphOutline(u16 hdc, u16 ch, u16 format, FarPtr gm, u32 cb, FarPtr buf, FarPtr pmat) {
    constexpr u32 kError = 0xFFFFFFFF;
    Dc* dc = dcPtr(hdc);
    if (!dc || ch > 255 || format > GGO_NATIVE) return kError;
    RealFontPtr rf = realize(*dc);
    if (!rf->trueType || !rf->ct()) return kError;
    if (gm && !mem::valid(gm, 12, true)) return kError;
    CGAffineTransform t = CGAffineTransformIdentity;
    if (pmat && mem::valid(pmat, 16)) {
        auto fx = [&](int at) { return mem::rds16(pmat + (at + 2)) + mem::rd16(pmat + at) / 65536.0; };
        t = CGAffineTransformMake(fx(0), fx(4), fx(8), fx(12), 0, 0);
    }
    u8 c = u8(ch);
    CGAffineTransform full = CGAffineTransformConcat(CGAffineTransformMakeScale(rf->hscale, 1), t);
    CfRef<CGPathRef> path;
    if (rf->gkind[c] == RealFont::Glyph::Normal) path = CfRef<CGPathRef>(CTFontCreatePathForGlyph(rf->fonts[rf->fontOf[c]].get(), rf->gid[c], &full));
    CGRect bb = path && !CGPathIsEmpty(path.get()) ? CGPathGetPathBoundingBox(path.get()) : CGRectZero;
    int x0 = int(std::floor(bb.origin.x)), x1 = int(std::ceil(CGRectGetMaxX(bb))), y0 = int(std::floor(bb.origin.y)), y1 = int(std::ceil(CGRectGetMaxY(bb)));
    bool ink = bb.size.width > 0 && bb.size.height > 0;
    if (!ink) { x0 = y0 = 0; x1 = y1 = 1; }
    if (gm) {
        CGPoint inc = CGPointApplyAffineTransform(CGPointMake(rf->adv[c], 0), t);
        int v[6] = {x1 - x0, y1 - y0, x0, y1, int(std::lround(inc.x)), int(std::lround(inc.y))};
        for (int i = 0; i < 6; i++) mem::wr16(gm + i * 2, u16(clamp16(v[i])));
    }
    if (format == GGO_METRICS) return 0;
    if (!ink) return 0;
    std::vector<u8> out;
    if (format == GGO_BITMAP) {
        int w = x1 - x0, h = y1 - y0;
        size_t stride = size_t((w + 31) / 32 * 4);
        if (w > 8192 || h > 8192) return kError;
        std::vector<u8> gray(size_t(w) * size_t(h), 0);
        CGContextRef ctx = CGBitmapContextCreate(gray.data(), size_t(w), size_t(h), 8, size_t(w), nullptr, kCGImageAlphaOnly);
        if (!ctx) return kError;
        CGContextTranslateCTM(ctx, -x0, -y0);
        CGContextAddPath(ctx, path.get());
        CGContextFillPath(ctx);
        CGContextRelease(ctx);
        out.assign(stride * size_t(h), 0);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (gray[size_t(y) * size_t(w) + size_t(x)] >= 128) out[size_t(y) * stride + size_t(x / 8)] |= u8(0x80 >> (x & 7));
    } else {
        std::vector<Contour> cs;
        CGPathApply(path.get(), &cs, collectPath);
        auto p32 = [&](u32 v) { for (int i = 0; i < 4; i++) out.push_back(u8(v >> (8 * i))); };
        auto p16 = [&](u16 v) { out.push_back(u8(v)); out.push_back(u8(v >> 8)); };
        auto pt = [&](CGPoint p) { p32(u32(s32(std::lround(p.x * 65536)))); p32(u32(s32(std::lround(p.y * 65536)))); };
        for (const Contour& k : cs) {
            if (k.curves.empty()) continue;
            size_t head = out.size();
            p32(0);
            p32(TT_POLYGON_TYPE);
            pt(k.start);
            for (auto& [type, pts] : k.curves) {
                p16(type);
                p16(u16(pts.size()));
                for (CGPoint p : pts) pt(p);
            }
            u32 len = u32(out.size() - head);
            for (int i = 0; i < 4; i++) out[head + size_t(i)] = u8(len >> (8 * i));
        }
    }
    if (!buf || !cb) return u32(out.size());
    if (cb < out.size()) return kError;
    std::memcpy(mem::hugePtr(buf, u32(out.size())), out.data(), out.size());
    return u32(out.size());
}

s16 GetKerningPairs(u16 hdc, s16 count, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    RealFontPtr rf = realize(*dc);
    if (!rf->trueType || !rf->ct()) return 0;
    std::vector<u8> t = fontTable(*rf, "kern");
    std::unordered_map<int, std::vector<u8>> chars;           // glyph -> characters
    for (int c = 32; c < 256; c++) if (rf->gkind[c] == RealFont::Glyph::Normal && rf->fontOf[c] == 0) chars[rf->gid[c]].push_back(u8(c));
    double k = rf->em / double(CTFontGetUnitsPerEm(rf->ct())) * rf->hscale;
    struct Pair { u8 a, b; int amount; };
    std::vector<Pair> pairs;
    size_t at = 4;
    if (t.size() > 4 && be16(t, 0) == 0) {
        for (int n = be16(t, 2); n > 0 && at + 14 <= t.size(); n--) {
            size_t len = size_t(be16(t, at + 2));
            int cover = be16(t, at + 4);
            if ((cover >> 8) == 0 && (cover & 5) == 1) {      // format 0, horizontal, not cross-stream
                size_t np = size_t(be16(t, at + 6));
                for (size_t i = 0; i < np && at + 14 + i * 6 + 6 <= t.size(); i++) {
                    size_t e = at + 14 + i * 6;
                    auto l = chars.find(be16(t, e)), r = chars.find(be16(t, e + 2));
                    int v = int(std::lround(bes16(t, e + 4) * k));
                    if (l == chars.end() || r == chars.end()) continue;
                    for (u8 a : l->second) for (u8 b : r->second) pairs.push_back({a, b, v});
                }
            }
            at += std::max<size_t>(len, 6);
        }
    }
    int total = std::min<int>(int(pairs.size()), 32767);
    if (!out || count <= 0) return s16(total);
    int n = std::min<int>(count, total);
    if (n && !mem::valid(out, u32(n) * 6, true)) return 0;
    for (int i = 0; i < n; i++) {
        FarPtr p = out + i * 6;
        mem::wr16(p, pairs[size_t(i)].a);
        mem::wr16(p + 2, pairs[size_t(i)].b);
        mem::wr16(p + 4, u16(unscaleX(*dc, pairs[size_t(i)].amount)));
    }
    return s16(n);
}

u32 GetFontData(u16 hdc, u32 table, u32 offset, FarPtr buf, u32 cb) {
    constexpr u32 kError = 0xFFFFFFFF;
    Dc* dc = dcPtr(hdc);
    if (!dc) return kError;
    RealFontPtr rf = realize(*dc);
    if (!rf->trueType || !rf->ct()) return kError;
    std::vector<u8> d;
    if (table) {
        char tag[5] = {char(table), char(table >> 8), char(table >> 16), char(table >> 24), 0};   // first letter in the low byte
        d = fontTable(*rf, tag);
    } else {
        CfRef<CFURLRef> url(static_cast<CFURLRef>(CTFontCopyAttribute(rf->ct(), kCTFontURLAttribute)));
        NSData* f = url ? [NSData dataWithContentsOfURL:(__bridge NSURL*)url.get()] : nil;
        const u8* p = static_cast<const u8*>(f.bytes);
        if (f.length > 12 && !(p[0] == 't' && p[1] == 't' && p[2] == 'c')) d.assign(p, p + f.length);   // collections hold several fonts
    }
    if (d.empty() || offset > d.size()) return kError;
    if (!buf || !cb) return u32(d.size()) - offset;
    u32 n = std::min(cb, u32(d.size()) - offset);
    if (n) std::memcpy(mem::hugePtr(buf, n), d.data() + offset, n);
    return n;
}

u16 GetRasterizerCaps(FarPtr out, s16 cb) {
    if (cb < 2 || !mem::valid(out, u32(cb), true)) return 0;
    u16 v[3] = {6, TT_AVAILABLE | TT_ENABLED, 0x0409};
    std::memcpy(mem::ptr(out, u32(cb)), v, std::min<size_t>(size_t(cb), 6));
    return 1;
}

// ---- enumeration ---------------------------------------------------------------------------------
s16 enumFontsImpl(u16 hdc, FarPtr face, FarPtr proc, u32 lParam, bool families) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !proc) return 0;
    loadIniFonts();
    const int dpi = dc->dpiY;
    std::string name = guestStr(face, 64);
    std::vector<FontFace> list;
    if (name.empty()) {
        for (const std::string& f : enumFamilies(dpi >= 150)) {
            auto one = enumFaces(f, dpi, true);
            if (!one.empty()) list.push_back(std::move(one[0]));
        }
    } else {
        list = enumFaces(name, dpi, false);
    }
    api::Scratch lf(146), tm(48);
    api::CallOpts co;
    if (Task* t = sched::cur()) co.ax = t->hInst;
    s16 result = 1;
    for (const FontFace& f : list) {
        u8 a[146] = {}, b[41] = {};
        encodeLogFont(f.lf, a);
        std::memcpy(a + 50, f.fullName.data(), std::min<size_t>(f.fullName.size(), 63));
        std::memcpy(a + 114, f.style.data(), std::min<size_t>(f.style.size(), 31));
        encodeTextMetric(f.tm, dpi, dpi, b);
        for (int i = 0; i < 4; i++) b[31 + i] = u8(f.ntmFlags >> (8 * i));
        u16 v[3] = {f.emUnits, f.cellHeight, f.avgWidth};
        std::memcpy(b + 35, v, 6);
        std::memcpy(mem::ptr(lf, 146), a, 146);
        std::memcpy(mem::ptr(tm, 41), b, 41);
        result = s16(api::callFar(proc, api::Args().p(lf).p(tm).w(f.type).d(lParam), co));
        if (!result) break;
    }
    return result;
}
s16 EnumFonts(u16 hdc, FarPtr face, FarPtr proc, u32 lParam) { return enumFontsImpl(hdc, face, proc, lParam, false); }
s16 EnumFontFamilies(u16 hdc, FarPtr face, FarPtr proc, u32 lParam) { return enumFontsImpl(hdc, face, proc, lParam, true); }

// ---- font files ----------------------------------------------------------------------------------
// Adds a font library, a .FOT stub or an outline font. Returns the number of fonts, 0 on failure.
int addFontPath(const std::string& path) {
    std::vector<u8> bytes;
    if (!vfs::readAll(path, bytes)) return 0;
    std::string target = fnt::fotTarget(bytes.data(), bytes.size());
    std::string real = path;
    if (!target.empty()) {                   // stubs name the outline file, often without a directory
        std::optional<std::string> t;
        if (target.find_first_of(":\\/") == std::string::npos) {
            size_t cut = path.find_last_of('\\');
            if (cut != std::string::npos && vfs::readAll(path.substr(0, cut + 1) + target, bytes)) t = path.substr(0, cut + 1) + target;
        }
        if (!t) t = vfs::searchPath(target);
        if (!t || !vfs::readAll(*t, bytes)) return 0;
        real = *t;
    }
    std::optional<std::string> host = vfs::toHost(real);
    return addFontFile(bytes, text::upperStr(path), host ? *host : std::string());
}
std::string resolveFont(const std::string& name) {
    if (std::optional<std::string> p = vfs::searchPath(name)) return vfs::fullPath(*p);
    return vfs::fullPath(name);
}
std::string moduleKey(u16 h) { char b[16]; snprintf(b, sizeof b, "#%04X", h); return b; }

s16 AddFontResource(FarPtr arg) {
    if (!arg.sel()) {                        // MAKELP(0, hModule): fonts in the resources of a loaded module
        Module* m = kernel::moduleFrom(arg.off());
        if (!m || m->image.empty()) return 0;
        return s16(addFontFile(m->image, moduleKey(m->h), {}));
    }
    std::string name = guestStr(arg);
    return name.empty() ? s16(0) : s16(addFontPath(resolveFont(name)));
}
u16 RemoveFontResource(FarPtr arg) {
    if (!arg.sel()) {
        Module* m = kernel::moduleFrom(arg.off());
        return m && removeFontFile(moduleKey(m->h));
    }
    std::string name = guestStr(arg);
    return !name.empty() && removeFontFile(text::upperStr(resolveFont(name)));
}

// Writes the .FOT stub res for the outline font at the DOS path full.
bool writeFot(const std::string& res, const std::string& full, bool hidden) {
    std::optional<std::string> host = vfs::toHost(full);
    if (!host) return false;
    fnt::Font m;
    std::string fullName, style;
    NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:host->c_str()]];
    CfRef<CFArrayRef> ds(CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)url));
    if (!ds || !CFArrayGetCount(ds.get())) return false;
    CfRef<CTFontRef> f(CTFontCreateWithFontDescriptor(static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(ds.get(), 0)), 1000, nullptr));
    auto str = [&](CFStringRef key) { CfRef<CFStringRef> s(CTFontCopyName(f.get(), key)); const char* c = s ? ((__bridge NSString*)s.get()).UTF8String : nullptr; return text::fromUtf8(c ? c : ""); };
    m.face = str(kCTFontFamilyNameKey).substr(0, 31);
    fullName = str(kCTFontFullNameKey);
    style = str(kCTFontStyleNameKey);
    CTFontSymbolicTraits st = CTFontGetSymbolicTraits(f.get());
    m.points = 12;
    m.height = int(std::lround(CTFontGetAscent(f.get()) + CTFontGetDescent(f.get())));
    m.ascent = int(std::lround(CTFontGetAscent(f.get())));
    m.internalLeading = std::max(0, m.height - 1000);
    m.aveWidth = 500;
    m.maxWidth = 1000;
    m.weight = st & kCTFontTraitBold ? 700 : 400;
    m.italic = st & kCTFontTraitItalic;
    m.pitchAndFamily = u8((st & kCTFontTraitMonoSpace ? 0 : TMPF_FIXED_PITCH) | TMPF_VECTOR | TMPF_TRUETYPE);
    m.first = 30;
    m.defChar = 1;
    m.breakChar = 2;
    size_t cut = res.find_last_of(":\\/");
    std::string modName = text::upperStr(cut == std::string::npos ? res : res.substr(cut + 1));
    modName = modName.substr(0, modName.find('.'));
    std::vector<u8> bytes = fnt::makeFot(full, modName, m, fullName, style, hidden);
    int fh = vfs::create(res, 0);
    if (fh < 0) return false;
    bool ok = vfs::write(fh, bytes.data(), u32(bytes.size())) == int(bytes.size());
    vfs::close(fh);
    return ok;
}

u16 CreateScalableFontResource(u16 hidden, FarPtr resFile, FarPtr fontFile, FarPtr curPath) {
    std::string res = guestStr(resFile), font = guestStr(fontFile), dir = guestStr(curPath);
    if (res.empty() || font.empty()) return 0;
    std::string full = font;
    if (!dir.empty() && font.find_first_of(":\\/") == std::string::npos) full = dir + (dir.back() == '\\' ? "" : "\\") + font;
    std::vector<u8> probe;
    if (vfs::readAll(res, probe)) return 0;                   // must not exist yet
    return writeFot(res, full, hidden != 0);
}

// The standard fonts of WIN.INI are those of the Mac. Control Panel and installers look for their .FOT files.
// Returns true when the entry needs no loading.
bool standardFont(const std::string& entry, const std::string& file) {
    static constexpr std::pair<const char*, const char*> kFonts[] = {
        {"Arial (TrueType)", "/System/Library/Fonts/Supplemental/Arial.ttf"},
        {"Courier New (TrueType)", "/System/Library/Fonts/Supplemental/Courier New.ttf"},
        {"Times New Roman (TrueType)", "/System/Library/Fonts/Supplemental/Times New Roman.ttf"},
        {"Symbol (TrueType)", "/System/Library/Fonts/Symbol.ttf"},
        {"Wingdings (TrueType)", "/System/Library/Fonts/Supplemental/Wingdings.ttf"}};
    for (auto& [name, host] : kFonts) {
        if (text::icmp(entry, name) != 0) continue;
        const std::string fot = vfs::systemDir() + "\\" + file;
        std::optional<std::string> p = vfs::searchPath(file);
        if (p) {
            std::vector<u8> bytes;
            const std::string target = vfs::readAll(*p, bytes) ? fnt::fotTarget(bytes.data(), bytes.size()) : std::string();
            std::optional<std::string> real = target.empty() ? std::nullopt : vfs::toHost(target);
            return real && *real == host;
        }
        std::error_code ec;
        if (file.find_first_of(":\\/") == std::string::npos && std::filesystem::exists(host, ec)) writeFot(fot, vfs::toDos(host), false);
        return true;
    }
    return false;
}

}  // namespace

void textInit() {
    installPrinter();
    // The first use of the system font costs tens of milliseconds; have it ready before a window opens.
    LogFont lf;
    lf.height = 16;
    lf.weight = 700;
    lf.face = "System";
    realizeAt(lf, 16, 0, 96)->mask('A', 1, 0, false);
}

// Fonts listed in the [fonts] section of WIN.INI, as installed by setup programs. File access needs a
// running task, so this waits for the first call from a program.
void loadIniFonts() {
    static bool done = false;
    if (done || !sched::cur()) return;
    done = true;
    installPrinter();
    std::vector<u8> ini;
    if (!vfs::readAll(vfs::windowsDir() + "\\WIN.INI", ini)) return;
    std::string line;
    bool inside = false;
    ini.push_back('\n');
    for (u8 c : ini) {
        if (c != '\n') { if (c != '\r') line += char(c); continue; }
        size_t a = line.find_first_not_of(" \t"), eq = line.find('=');
        if (a != std::string::npos && line[a] == '[') {
            inside = text::icmp(line.substr(a, 7), "[fonts]") == 0;
        } else if (inside && a != std::string::npos && line[a] != ';' && eq != std::string::npos) {
            std::string file = line.substr(eq + 1);
            size_t b = file.find_first_not_of(" \t"), e = file.find_last_not_of(" \t");
            if (b != std::string::npos) {
                file = file.substr(b, e - b + 1);
                if (file.find('.') == std::string::npos) file += ".FON";
                const size_t last = line.find_last_not_of(" \t", eq ? eq - 1 : 0);
                if (standardFont(line.substr(a, last + 1 - a), file)) { line.clear(); continue; }
                if (std::optional<std::string> p = vfs::searchPath(file)) addFontPath(vfs::fullPath(*p));
            }
        }
        line.clear();
    }
}

void registerTextApi(api::ModuleDef& m) {
    m.fn(8, "SETTEXTCHARACTEREXTRA", &SetTextCharacterExtra);
    m.fn(10, "SETTEXTJUSTIFICATION", &SetTextJustification);
    m.fn(33, "TEXTOUT", &TextOut);
    m.fn(56, "CREATEFONT", &CreateFont);
    m.fn(57, "CREATEFONTINDIRECT", &CreateFontIndirect);
    m.fn(70, "ENUMFONTS", &EnumFonts);
    m.fn(89, "GETTEXTCHARACTEREXTRA", &GetTextCharacterExtra);
    m.fn(91, "GETTEXTEXTENT", &GetTextExtent);
    m.fn(92, "GETTEXTFACE", &GetTextFace);
    m.fn(93, "GETTEXTMETRICS", &GetTextMetrics);
    m.fn(119, "ADDFONTRESOURCE", &AddFontResource);
    m.fn(136, "REMOVEFONTRESOURCE", &RemoveFontResource);
    m.fn(307, "GETCHARABCWIDTHS", &GetCharABCWidths);
    m.fn(308, "GETOUTLINETEXTMETRICS", &GetOutlineTextMetrics);
    m.fn(309, "GETGLYPHOUTLINE", &GetGlyphOutline);
    m.fn(310, "CREATESCALABLEFONTRESOURCE", &CreateScalableFontResource);
    m.fn(311, "GETFONTDATA", &GetFontData);
    m.fn(313, "GETRASTERIZERCAPS", &GetRasterizerCaps);
    m.fn(330, "ENUMFONTFAMILIES", &EnumFontFamilies);
    m.fn(332, "GETKERNINGPAIRS", &GetKerningPairs);
    m.fn(345, "GETTEXTALIGN", &GetTextAlign);
    m.fn(346, "SETTEXTALIGN", &SetTextAlign);
    m.fn(349, "SETMAPPERFLAGS", &SetMapperFlags);
    m.fn(350, "GETCHARWIDTH", &GetCharWidth);
    m.fn(351, "EXTTEXTOUT", &ExtTextOut);
    m.fn(353, "GETASPECTRATIOFILTER", &GetAspectRatioFilter);
    m.fn(411, "GETCURLOGFONT", &GetCurLogFont);
    m.fn(471, "GETTEXTEXTENTPOINT", &GetTextExtentPoint);
    m.fn(486, "GETASPECTRATIOFILTEREX", &GetAspectRatioFilterEx);
}

}  // namespace gdi
