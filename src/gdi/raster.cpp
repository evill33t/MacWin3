// Rasteriser: brush tiles and raster operations, spans, lines, polygons, coverage masks.
//
// Geometry is computed on the guest grid ("1x") and replicated, so a raster operation hits every guest pixel
// exactly once, and a program that uses its window or a bitmap as a canvas (Paintbrush draws on the screen and
// copies the result into its picture) gets back what a DIB can hold. Curves and wide lines may use the native
// grid of a 2x surface, for programs with the "smooth-curves" flag and only for plain solid copies.
#include <algorithm>
#include <cmath>

#include "gdi/raster_internal.h"
#include "kernel/compat.h"

namespace gdi {
using namespace win16;

namespace {

inline int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// 8x8 ordered dither thresholds; monochrome targets show solid brushes as patterns, as display drivers do.
const u8 kBayer[64] = {0,  32, 8,  40, 2,  34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4,  36, 14, 46,
                       6,  38, 60, 28, 52, 20, 62, 30, 54, 22, 3,  35, 11, 43, 1,  33, 9,  41, 51, 19, 59, 27,
                       49, 17, 57, 25, 15, 47, 7,  39, 13, 45, 5,  37, 63, 31, 55, 23, 61, 29, 53, 21};

int luma(u32 cr) { return int((cr & 0xFF) * 30 + (cr >> 8 & 0xFF) * 59 + (cr >> 16 & 0xFF) * 11) / 100; }

bool hatchBit(int style, int x, int y) {
    switch (style) {
    case HS_HORIZONTAL: return y == 4;
    case HS_VERTICAL: return x == 4;
    case HS_FDIAGONAL: return x == y;
    case HS_BDIAGONAL: return x == 7 - y;
    case HS_CROSS: return x == 4 || y == 4;
    default: return x == y || x == 7 - y;
    }
}

// Applies ops to one row of native pixels; x0/x1 are native coordinates relative to device (0,0).
inline void solidRow(u32* d, int n, PixOp op) {
    if (op.a == 0) std::fill_n(d, n, op.x);
    else for (int i = 0; i < n; i++) d[i] = (d[i] & op.a) ^ op.x;
}
void nativeSpan(Canvas& cv, int py, int x0, int x1, const Paint& p) {
    u32* row = cv.px + size_t(py + cv.orgY * cv.scale) * size_t(cv.stride) + cv.orgX * cv.scale;
    const int s = cv.scale;
    if (cv.seeThrough && p.usesDst) {
        // Programs darken what is behind their pop-up to draw a drop shadow. It has a real one already.
        const PixOp* ops = p.row(floorDiv(py, s));
        for (int x = x0; x < x1; x++) {
            const PixOp op = ops[p.col(floorDiv(x, s))];
            if (row[x] >> 24) row[x] = (row[x] & op.a) ^ op.x;
        }
        return;
    }
    if (p.solid()) { solidRow(row + x0, x1 - x0, p.ops[0]); return; }
    const PixOp* ops = p.row(floorDiv(py, s));
    int dx = floorDiv(x0, s), t = p.col(dx);
    for (int x = x0; x < x1;) {
        int e = std::min(x1, (dx + 1) * s);
        PixOp op = ops[t];
        for (; x < e; x++) row[x] = (row[x] & op.a) ^ op.x;
        dx++;
        if (++t == p.w) t = 0;
    }
}

}  // namespace

// ---- dark appearance -----------------------------------------------------------------------------
// Black on white are the colours of a fresh DC, and many programs count on them: on Windows they match a window with
// the background COLOR_WINDOW. With the dark appearance they do only where a program paints white itself, with
// WHITE_BRUSH for example, and there COLOR_WINDOWTEXT is the one that does not fit. So the pixels decide: on a dark
// system colour black text gets the colour that goes with it, and other dark colours become lighter; on something light
// the light text of the system becomes black. The grey of disabled text needs help with the light appearance as well: it
// is made for a white window and cannot be told from LTGRAY_BRUSH, which the dialogs of many programs are painted with.
// GetTextColor and GetBkColor always tell what the program has set.
namespace {
bool darkSystemColors() { return luma(sysColor(COLOR_WINDOWTEXT)) >= 128; }
bool isDarkSystemColor(u32 px) {
    static constexpr int kBackgrounds[] = {COLOR_WINDOW, COLOR_BTNFACE, COLOR_MENU, COLOR_APPWORKSPACE, COLOR_SCROLLBAR,
                                           COLOR_BACKGROUND, COLOR_ACTIVEBORDER, COLOR_INACTIVEBORDER, COLOR_INACTIVECAPTION, COLOR_BTNSHADOW};
    const u32 c = colorFromPixel(px);
    if (!(px >> 24) || luma(c) >= 100) return false;
    return std::any_of(std::begin(kBackgrounds), std::end(kBackgrounds), [c](int i) { return (sysColor(i) & 0xFFFFFF) == c; });
}
bool isSystemColor(u32 px) {
    for (int i = 0; i <= COLOR_ENDCOLORS; i++) if ((sysColor(i) & 0xFFFFFF) == colorFromPixel(px)) return true;
    return false;
}
bool colorScreen(const Dc& dc) { return (dc.kind == DcKind::Window || dc.kind == DcKind::Memory) && !isMonoDc(dc); }

// The commonest colour of some pixels spread over the area; 0 when there is nothing to see. What was drawn there
// before, the same text perhaps, is in the minority, but a thick letter may come close: its colour does not count.
u32 backdrop(Dc& dc, const Rect& area) {
    Canvas cv(dc);
    if (!cv) return 0;
    const Rect r = area.intersect(cv.clip.bounds());
    if (r.empty()) return 0;
    const u32 ink = pixelFromColor(dc, sysColor(COLOR_WINDOWTEXT));
    const int w = r.w() * cv.scale, h = r.h() * cv.scale, nx = std::min(w, 24), ny = std::min(h, 8);
    std::vector<std::pair<u32, int>> seen;
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            const int x = (2 * i + 1) * w / (2 * nx), y = (2 * j + 1) * h / (2 * ny);
            if (!cv.clip.contains(r.left + x / cv.scale, r.top + y / cv.scale)) continue;
            const u32 px = cv.px[size_t((r.top + cv.orgY) * cv.scale + y) * size_t(cv.stride) + size_t((r.left + cv.orgX) * cv.scale + x)];
            if (px == ink) continue;
            auto it = std::find_if(seen.begin(), seen.end(), [px](auto& s) { return s.first == px; });
            if (it == seen.end()) seen.push_back({px, 1});
            else it->second++;
        }
    const auto best = std::max_element(seen.begin(), seen.end(), [](auto& a, auto& b) { return a.second < b.second; });
    return best == seen.end() ? 0 : best->first;
}

// fg as it can be read on back. The colours of the system fit each other, and text in the colour of its background is
// a way to remove text or to hide it.
u32 readable(const Dc& dc, u32 fg, u32 back) {
    if (fg == back) return fg;
    const int light = luma(colorFromPixel(fg)), behind = luma(colorFromPixel(back));
    if (fg == pixelFromColor(dc, sysColor(COLOR_GRAYTEXT)))
        return std::abs(light - behind) >= 40 ? fg : 0xFF000000u | u32(behind + (behind >= 128 ? -64 : 64)) * 0x010101u;
    if (!darkSystemColors()) return fg;
    const u32 text = pixelFromColor(dc, sysColor(COLOR_WINDOWTEXT));
    if (!isDarkSystemColor(back)) return fg == text && behind >= 150 ? 0xFF000000u : fg;
    if (fg == 0xFF000000u) return text;
    if (light >= behind + 40 || isSystemColor(fg)) return fg;
    const int white = behind + 100 - light, all = 255 - light;           // so much white makes it as bright as it has to be
    u32 out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8) { const int v = int(fg >> s & 0xFF); out |= u32(v + (255 - v) * white / all) << s; }
    return out;
}
}  // namespace

Ink inkFor(Dc& dc, const Rect& area, bool opaque) {
    Ink k{pixelFromColor(dc, dc.s.textColor), pixelFromColor(dc, dc.s.bkColor)};
    const bool dark = darkSystemColors();
    if (!colorScreen(dc) || (!dark && k.fg != pixelFromColor(dc, sysColor(COLOR_GRAYTEXT)))) return k;
    // White that nobody asked for stands for the colour of the window. It does so for text in every colour and for
    // rectangles without text, or a line of several pieces and a page with empty lines would come out in patches.
    const bool asked = opaque && (!dark || dc.s.bkColor != DcState{}.bkColor || dc.s.whiteChosen);
    const u32 behind = asked ? k.bg : backdrop(dc, area);
    if (!asked && isDarkSystemColor(behind)) k.bg = behind;
    if (const u32 back = opaque ? k.bg : behind) k.fg = readable(dc, k.fg, back);
    return k;
}

// ---- paints --------------------------------------------------------------------------------------
Tile brushTile(const Dc& dc, HGDIOBJ16 brush, bool mono) {
    Tile t;
    const Brush* b = brushPtr(brush);
    if (!b || b->style == BS_NULL) { t.null = true; return t; }
    // Patterns are anchored to the surface, i.e. to the top-level window, so that parent and child
    // windows line up. SetBrushOrg shifts them.
    t.ox = dc.s.brushOrg.x - dc.orgX;
    t.oy = dc.s.brushOrg.y - dc.orgY;
    auto shade = [&](u32 px) { return mono ? (luma(colorFromPixel(px)) >= 128 ? 0xFFFFFFFFu : 0xFF000000u) : px | 0xFF000000u; };
    switch (b->style) {
    case BS_HATCHED: {
        t.w = t.h = 8;
        u32 fg = pixelFromColor(dc, b->color), bg = pixelFromColor(dc, dc.s.bkColor);
        bool transparent = dc.s.bkMode == TRANSPARENT;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                bool on = hatchBit(b->hatch, x, y);
                t.col.push_back(on ? fg : bg);
                if (transparent) t.skip.push_back(!on);
            }
        return t;
    }
    case BS_PATTERN: case BS_DIBPATTERN: {
        t.w = b->pw;
        t.h = b->ph;
        u32 fg = pixelFromColor(dc, dc.s.textColor), bg = pixelFromColor(dc, dc.s.bkColor);
        t.col.reserve(b->pat.size());
        for (u32 px : b->pat) t.col.push_back(b->patMono ? ((px & 0xFFFFFF) ? bg : fg) : shade(px));
        return t;
    }
    default: {
        u32 px = pixelFromColor(dc, b->color);
        if (mono) {
            int l = luma(b->color >> 24 ? colorFromPixel(px) : b->color);
            if (l > 4 && l < 251) {
                t.w = t.h = 8;
                for (int i = 0; i < 64; i++) t.col.push_back(l > kBayer[i] * 4 + 1 ? 0xFFFFFFFFu : 0xFF000000u);
                return t;
            }
        }
        t.col.push_back(px);
        return t;
    }
    }
}
Paint makePaint(const Tile& t, u8 rop3) {
    Paint p;
    p.w = t.w; p.h = t.h; p.ox = t.ox; p.oy = t.oy;
    p.usesDst = ropUsesDst(rop3);
    Rop3 r(rop3);
    if (!ropUsesPat(rop3)) {
        p.w = p.h = 1;
        p.ops.push_back(r.op(0, 0));
        return p;
    }
    if (t.null) { p.null = true; return p; }
    p.ops.reserve(t.col.size());
    for (size_t i = 0; i < t.col.size(); i++)
        p.ops.push_back(!t.skip.empty() && t.skip[i] ? PixOp{0xFFFFFFu, 0xFF000000u} : r.op(t.col[i], 0));
    return p;
}
Paint colorPaint(u32 pixel, u8 rop3) {
    Paint p;
    p.usesDst = ropUsesDst(rop3);
    p.ops.push_back(Rop3(rop3).op(pixel, 0));
    return p;
}
Paint brushPaint(const Dc& dc, const Canvas& cv, HGDIOBJ16 brush, u8 rop3) { return makePaint(brushTile(dc, brush, cv.mono), rop3); }

// ---- rectangles and regions ----------------------------------------------------------------------
static void paintClipped(Canvas& cv, const Rect& r, const Paint& p) {
    const int s = cv.scale, x0 = r.left * s, x1 = r.right * s;
    for (int py = r.top * s; py < r.bottom * s; py++) nativeSpan(cv, py, x0, x1, p);
    cv.touch(r);
}
void paintRect(Canvas& cv, const Rect& dev, const Paint& p) {
    if (!cv || p.null || dev.empty()) return;
    for (const Rect& c : cv.clip.rects()) {
        if (c.top >= dev.bottom) break;
        Rect r = c.intersect(dev);
        if (!r.empty()) paintClipped(cv, r, p);
    }
}
void paintRegion(Canvas& cv, const Region& dev, const Paint& p) {
    if (!cv || p.null) return;
    Region r = cv.clip.intersect(dev);
    for (const Rect& q : r.rects()) paintClipped(cv, q, p);
}
void fillRegionBrush(Dc& dc, const Region& dev, HGDIOBJ16 brush, u16 rop2) {
    Canvas cv(dc);
    if (cv) paintRegion(cv, dev, brushPaint(dc, cv, brush, rop2Index(rop2)));
}
void fillRegionColor(Dc& dc, const Region& dev, u32 pixel) {
    Canvas cv(dc);
    if (cv) paintRegion(cv, dev, colorPaint(pixel, ropIndex(PATCOPY)));
}

// ---- masks ---------------------------------------------------------------------------------------
Mask::Mask(const Canvas& cv, Rect wanted, int res_) : res(res_) {
    Rect b = cv.clip.bounds();
    box = wanted.intersect({b.left * res, b.top * res, b.right * res, b.bottom * res});
    if (!box.empty()) m.assign(size_t(box.w()) * size_t(box.h()), 0);
}
void Mask::span(int y, int x0, int x1, u8 v) {
    if (y < box.top || y >= box.bottom) return;
    x0 = std::max(x0, box.left);
    x1 = std::min(x1, box.right);
    if (x0 < x1) std::memset(row(y) + (x0 - box.left), v, size_t(x1 - x0));
}
void paintMask(Canvas& cv, const Mask& mk, u8 value, const Paint& p) {
    if (!cv || p.null || mk.empty()) return;
    const int k = cv.scale / mk.res;                       // native pixels per mask cell
    for (const Rect& c : cv.clip.rects()) {
        Rect r = mk.box.intersect({c.left * mk.res, c.top * mk.res, c.right * mk.res, c.bottom * mk.res});
        if (r.empty()) continue;
        Rect used;
        for (int y = r.top; y < r.bottom; y++) {
            const u8* m = mk.row(y) - mk.box.left;
            for (int x = r.left; x < r.right;) {
                if (m[x] != value) { x++; continue; }
                int e = x + 1;
                while (e < r.right && m[e] == value) e++;
                for (int i = 0; i < k; i++) nativeSpan(cv, y * k + i, x * k, e * k, p);
                used = used.unite({x, y, e, y + 1});
                x = e;
            }
        }
        if (!used.empty())
            cv.touch({floorDiv(used.left, mk.res), floorDiv(used.top, mk.res), floorDiv(used.right + mk.res - 1, mk.res),
                      floorDiv(used.bottom + mk.res - 1, mk.res)});
    }
}
void blendMask(Canvas& cv, int pxX, int pxY, const u8* mask, int mw, int mh, int mstride, u32 pixel) {
    if (!cv || !mask) return;
    const int s = cv.scale;
    const u32 src = cv.mono ? ((pixel & 0xFFFFFF) ? 0xFFFFFFFFu : 0xFF000000u) : pixel | 0xFF000000u;
    const u32 rb = src & 0xFF00FF, g = src & 0x00FF00;
    Rect whole{pxX, pxY, pxX + mw, pxY + mh};
    for (const Rect& c : cv.clip.rects()) {
        Rect r = whole.intersect({c.left * s, c.top * s, c.right * s, c.bottom * s});
        if (r.empty()) continue;
        for (int y = r.top; y < r.bottom; y++) {
            u32* d = cv.px + size_t(y + cv.orgY * s) * size_t(cv.stride) + cv.orgX * s;
            const u8* m = mask + ptrdiff_t(y - pxY) * mstride - pxX;
            for (int x = r.left; x < r.right; x++) {
                u32 a = m[x];
                if (!a) continue;
                if (a == 255 || cv.mono) { if (a >= 128) d[x] = src; continue; }
                a += a >> 7;                               // 0..256
                u32 drb = d[x] & 0xFF00FF, dg = d[x] & 0x00FF00;
                drb = (drb + (((rb - drb) * a) >> 8)) & 0xFF00FF;
                dg = (dg + (((g - dg) * a) >> 8)) & 0x00FF00;
                d[x] = 0xFF000000u | drb | dg;
            }
        }
        cv.touch({floorDiv(r.left, s), floorDiv(r.top, s), floorDiv(r.right + s - 1, s), floorDiv(r.bottom + s - 1, s)});
    }
}

// ---- pens ----------------------------------------------------------------------------------------
Dasher::Dasher(int style) {
    static const u8 dash[] = {18, 6}, dot[] = {3, 3}, dashDot[] = {9, 6, 3, 6}, dashDotDot[] = {9, 3, 3, 3, 3, 3};
    switch (style) {
    case PS_DASH: runs_ = dash; n_ = 2; total_ = 24; break;
    case PS_DOT: runs_ = dot; n_ = 2; total_ = 6; break;
    case PS_DASHDOT: runs_ = dashDot; n_ = 4; total_ = 24; break;
    case PS_DASHDOTDOT: runs_ = dashDotDot; n_ = 6; total_ = 24; break;
    default: break;
    }
}
bool Dasher::on(s64 i) const {
    int t = int((phase + i) % total_);
    for (int k = 0; k < n_; k++) { t -= runs_[k]; if (t < 0) return !(k & 1); }
    return true;
}
PenInfo penInfo(const Dc& dc, const Canvas& cv) {
    PenInfo i;
    const Pen* p = penPtr(dc.s.pen);
    if (!p || p->style == PS_NULL) return i;
    i.null = false;
    i.style = p->style;
    i.width = std::max(1, std::abs(scaleX(dc, p->width)));
    i.dashed = p->style >= PS_DASH && p->style <= PS_DASHDOTDOT && i.width == 1;   // wide pens are always solid
    i.inside = p->style == PS_INSIDEFRAME && i.width > 1;
    i.pixel = pixelFromColor(dc, p->color);
    i.gapPixel = pixelFromColor(dc, dc.s.bkColor);
    i.gapOpaque = dc.s.bkMode != TRANSPARENT;
    return i;
}
int curveRes(const Dc& dc, const Canvas& cv, const PenInfo& pen) {
    return cv.scale > 1 && dc.s.rop2 == R2_COPYPEN && !pen.dashed && compat::has("smooth-curves") ? cv.scale : 1;
}

namespace {

// Bresenham from a to b without the end point. The major axis steps once per pixel.
void thinLine(Canvas& cv, Point a, Point b, const Paint& ink, const Paint* gap, Dasher* dash) {
    const int dx = b.x - a.x, dy = b.y - a.y, sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    const s64 ax = std::abs(s64(dx)), ay = std::abs(s64(dy));
    const bool xMajor = ax >= ay;
    const s64 n = xMajor ? ax : ay, minor = xMajor ? ay : ax;
    if (!n) return;
    if (!minor && !dash) {
        Rect r = xMajor ? (sx > 0 ? Rect{a.x, a.y, b.x, a.y + 1} : Rect{b.x + 1, a.y, a.x + 1, a.y + 1})
                        : (sy > 0 ? Rect{a.x, a.y, a.x + 1, b.y} : Rect{a.x, b.y + 1, a.x + 1, a.y + 1});
        paintRect(cv, r, ink);
        return;
    }
    const Rect cb = cv.clip.bounds();
    // Steps whose major coordinate can be visible.
    s64 lo = xMajor ? cb.left : cb.top, hi = xMajor ? cb.right : cb.bottom;
    s64 start = xMajor ? a.x : a.y, dir = xMajor ? sx : sy;
    s64 i0 = dir > 0 ? lo - start : start - (hi - 1), i1 = dir > 0 ? hi - start : start - lo + 1;
    i0 = std::max<s64>(i0, 0);
    i1 = std::min(i1, n);
    const bool simple = cv.clip.isRect();
    const int s = cv.scale;
    // Minor offset of step i is floor((2*i*minor + n - 1) / (2*n)): exact halves stay on the near side.
    s64 acc = 2 * i0 * minor + n - 1;
    s64 m = acc / (2 * n);
    acc -= m * 2 * n;
    Rect used;
    for (s64 i = i0; i < i1; i++) {
        int x = xMajor ? a.x + sx * int(i) : a.x + sx * int(m);
        int y = xMajor ? a.y + sy * int(m) : a.y + sy * int(i);
        acc += 2 * minor;
        if (acc >= 2 * n) { acc -= 2 * n; m++; }
        if (simple ? !cb.contains(x, y) : !cv.clip.contains(x, y)) continue;
        const Paint* p = !dash || dash->on(i) ? &ink : gap;
        if (!p) continue;
        PixOp op = p->ops[0];
        u32* d = cv.px + size_t((y + cv.orgY) * s) * size_t(cv.stride) + (x + cv.orgX) * s;
        for (int r = 0; r < s; r++, d += cv.stride) for (int c = 0; c < s; c++) d[c] = (d[c] & op.a) ^ op.x;
        used = used.unite({x, y, x + 1, y + 1});
    }
    if (!used.empty()) cv.touch(used);
}

}  // namespace

void maskCapsule(Mask& mk, double x0, double y0, double x1, double y1, double r, u8 v) {
    if (mk.empty()) return;
    if (y0 > y1) { std::swap(x0, x1); std::swap(y0, y1); }
    const double len = std::hypot(x1 - x0, y1 - y0);
    const double nx = len ? (y1 - y0) / len * r : 0, ny = len ? -(x1 - x0) / len * r : 0;   // to the stroke edge
    const double qx[4] = {x0 + nx, x1 + nx, x1 - nx, x0 - nx}, qy[4] = {y0 + ny, y1 + ny, y1 - ny, y0 - ny};
    const int top = std::max(mk.box.top, int(std::floor(y0 - r))), bottom = std::min(mk.box.bottom, int(std::ceil(y1 + r)) + 1);
    for (int y = top; y < bottom; y++) {
        // A capsule is convex, so its intersection with the row is one interval.
        const double yc = y + 0.5;
        double lo = 1e18, hi = -1e18;
        auto cap = [&](double cx, double cy) {
            double d = yc - cy, h2 = r * r - d * d;
            if (h2 < 0) return;
            double h = std::sqrt(h2);
            lo = std::min(lo, cx - h);
            hi = std::max(hi, cx + h);
        };
        cap(x0, y0);
        cap(x1, y1);
        if (len) for (int k = 0; k < 4; k++) {
            const int j = (k + 1) & 3;
            const double ya = qy[k], yb = qy[j];
            if (ya == yb || yc < std::min(ya, yb) || yc > std::max(ya, yb)) continue;
            const double x = qx[k] + (qx[j] - qx[k]) * (yc - ya) / (yb - ya);
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        if (lo <= hi) mk.span(y, int(std::ceil(lo - 0.5 - 1e-9)), int(std::floor(hi - 0.5 + 1e-9)) + 1, v);
    }
}
void maskStroke(Mask& mk, const std::vector<Point>& pts, bool closed, int width, u8 v) {
    if (mk.empty() || pts.empty()) return;
    const double off = (width & 1) ? 0.5 : 0.0;            // odd widths centre on the pixel, even ones on its corner
    double r = mk.res * width / 2.0;
    if (mk.res == 1 && width == 3) r = 1.4;                // a 3 pixel round tip is a plus, not a square
    const size_t n = pts.size(), segs = n == 1 ? 1 : closed ? n : n - 1;
    for (size_t i = 0; i < segs; i++) {
        Point a = pts[i], b = pts[(i + 1) % n];
        maskCapsule(mk, mk.res * (a.x + off), mk.res * (a.y + off), mk.res * (b.x + off), mk.res * (b.y + off), r, v);
    }
}

void strokeOn(Canvas& cv, const Dc& dc, const PenInfo& pen, const std::vector<Point>& pts, bool closed) {
    if (!cv || pen.null || pts.size() < 2) return;
    const u8 rop = rop2Index(dc.s.rop2);
    Paint ink = colorPaint(pen.pixel, rop);
    if (pen.width == 1) {
        Paint gap = colorPaint(pen.gapPixel, rop);
        Dasher d(pen.style);
        size_t n = pts.size(), segs = closed ? n : n - 1;
        for (size_t i = 0; i < segs; i++) {
            Point a = pts[i], b = pts[(i + 1) % n];
            thinLine(cv, a, b, ink, pen.gapOpaque ? &gap : nullptr, pen.dashed ? &d : nullptr);
            d.phase += std::max(std::abs(s64(b.x) - a.x), std::abs(s64(b.y) - a.y));
        }
        return;
    }
    const int res = curveRes(dc, cv, pen), w = pen.width + 1;
    Rect b{pts[0].x, pts[0].y, pts[0].x + 1, pts[0].y + 1};
    for (Point p : pts) b = b.unite({p.x, p.y, p.x + 1, p.y + 1});
    Mask mk(cv, {(b.left - w) * res, (b.top - w) * res, (b.right + w) * res, (b.bottom + w) * res}, res);
    maskStroke(mk, pts, closed, pen.width, 1);
    paintMask(cv, mk, 1, ink);
}
void strokePolyline(Dc& dc, const std::vector<Point>& dev, bool closed) {
    Canvas cv(dc);
    if (cv) strokeOn(cv, dc, penInfo(dc, cv), dev, closed);
}

// ---- polygons ------------------------------------------------------------------------------------
// Vertices sit on pixel centres. A pixel is inside when its centre is; centres exactly on a left or top
// edge belong to the polygon, those on a right or bottom edge do not, so neighbours never overlap.
std::vector<Rect> polygonSpans(const std::vector<std::vector<Point>>& polys, u16 mode, const Rect& clip) {
    struct Edge { int y0, y1, x0; s64 dx, dy; int wind; };
    std::vector<Edge> edges;
    for (const auto& p : polys) {
        size_t n = p.size();
        for (size_t i = 0; i < n; i++) {
            Point a = p[i], b = p[(i + 1) % n];
            if (a.y == b.y) continue;
            int wind = 1;
            if (a.y > b.y) { std::swap(a, b); wind = -1; }
            if (b.y <= clip.top || a.y >= clip.bottom) continue;
            edges.push_back({a.y, b.y, a.x, s64(b.x) - a.x, s64(b.y) - a.y, wind});
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });
    std::vector<Rect> out;
    if (edges.empty()) return out;
    std::vector<const Edge*> active;
    std::vector<std::pair<int, int>> xs;                   // first pixel at or right of the crossing, winding
    size_t next = 0;
    int bottom = clip.top;
    for (const Edge& e : edges) bottom = std::max(bottom, e.y1);
    bottom = std::min(bottom, clip.bottom);
    for (int y = std::max(edges[0].y0, clip.top); y < bottom; y++) {
        while (next < edges.size() && edges[next].y0 <= y) active.push_back(&edges[next++]);
        std::erase_if(active, [y](const Edge* e) { return e->y1 <= y; });
        xs.clear();
        for (const Edge* e : active) {
            s64 num = (s64(y) - e->y0) * e->dx;            // x = x0 + ceil(num / dy)
            s64 q = num >= 0 ? (num + e->dy - 1) / e->dy : -(-num / e->dy);
            xs.push_back({int(e->x0 + q), e->wind});
        }
        std::sort(xs.begin(), xs.end());
        int w = 0;
        for (size_t i = 0; i + 1 < xs.size(); i++) {
            w += mode == WINDING ? xs[i].second : 1;
            bool inside = mode == WINDING ? w != 0 : (w & 1);
            if (!inside) continue;
            int l = std::max(xs[i].first, clip.left), r = std::min(xs[i + 1].first, clip.right);
            if (l < r) out.push_back({l, y, r, y + 1});
        }
    }
    return out;
}
static void paintSpans(Canvas& cv, const std::vector<Rect>& spans, const Paint& p) {
    if (p.null) return;
    if (cv.clip.isRect()) {
        for (const Rect& r : spans) paintClipped(cv, r, p);   // already limited to the clip bounds
    } else {
        paintRegion(cv, Region::fromRects(spans), p);
    }
}
void fillPolygonOn(Canvas& cv, const Dc& dc, const std::vector<std::vector<Point>>& dev, u16 mode) {
    if (cv) paintSpans(cv, polygonSpans(dev, mode, cv.clip.bounds()), brushPaint(dc, cv, dc.s.brush, rop2Index(dc.s.rop2)));
}
void fillPolygon(Dc& dc, const std::vector<std::vector<Point>>& dev, u16 mode) {
    Canvas cv(dc);
    fillPolygonOn(cv, dc, dev, mode);
}
}  // namespace gdi
