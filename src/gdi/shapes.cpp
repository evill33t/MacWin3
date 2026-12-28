// Lines, rectangles, round shapes, polygons, flood fill and single pixels, plus the drawing helpers
// USER calls directly.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

#include "gdi/raster_internal.h"

namespace gdi {
using namespace win16;

// ---- flashing ------------------------------------------------------------------------------------
namespace {
struct { HWND16 hwnd = 0; Rect r; std::chrono::steady_clock::time_point at; bool own = false, waited = false; } g_flash;
HWND16 g_drawnCursor = 0;                                  // window whose program inverts a text cursor of its own
}
void flash(HDC16 hdc, const Rect& r) {
    using namespace std::chrono;
    constexpr milliseconds kVisible{40};                   // two or three frames
    Dc* dc = dcPtr(hdc);
    if (!dc || dc->kind != DcKind::Window || !dc->hwnd) return;
    const Rect d = lpToDp(*dc, r);
    if (d.empty()) return;                                 // an outline that has no size yet
    const bool again = g_flash.hwnd == dc->hwnd && g_flash.r == d && g_drawnCursor != dc->hwnd;
    if (again) std::this_thread::sleep_until(g_flash.at + kVisible);
    g_flash = {dc->hwnd, d, steady_clock::now(), true, again};
}
// With something else painted over the spot in between, the second call is no flash: Write takes its caret away,
// repaints the line and inverts the caret's place again.
void drawnOver(HWND16 hwnd, const Rect& device) {
    if (g_flash.hwnd != hwnd) return;
    if (g_flash.r.intersect(device).empty()) {
        // Terminal shows and hides its cursor around every line it draws. With a wait for each, a page takes seconds.
        if (g_flash.waited) g_drawnCursor = hwnd;
        return;
    }
    if (g_flash.own) g_flash.own = false;                  // the inversion itself
    else g_flash.hwnd = 0;
}
void endFlash() { g_flash.hwnd = 0; }

// ---- round shapes --------------------------------------------------------------------------------
// A pixel belongs to an ellipse when its centre lies inside the ellipse inscribed in the box.
RoundShape::RoundShape(const Rect& b, int ew, int eh, bool grid1x) : box(b) {
    if (box.empty()) return;
    ew = std::min(ew, box.w());
    eh = std::min(eh, box.h());
    if (ew < 2 || eh < 2) return;
    if (grid1x && ew == 3 && eh == 3) { inset.push_back(1); return; }   // a plus, not a square
    for (int k = 0; 2 * k + 1 < eh; k++) {
        double t = double(eh - (2 * k + 1)) / eh, half = std::sqrt(1 - t * t) * ew;
        inset.push_back(std::clamp(int(std::ceil((ew - 1 - half) / 2 - 1e-9)), 0, (ew - 1) / 2));
    }
    inset.back() = 0;                                      // even very flat shapes reach the sides of their box
}
bool RoundShape::row(int y, int& a, int& b) const {
    int k = std::min(y - box.top, box.bottom - 1 - y);
    if (k < 0) return false;
    int in = size_t(k) < inset.size() ? inset[size_t(k)] : 0;
    a = box.left + in;
    b = box.right - in;
    return a < b;
}
Region roundRegion(const Rect& r, int ew, int eh) {
    RoundShape s(r, ew, eh, true);
    std::vector<Rect> rows;
    int a, b;
    for (int y = r.top; y < r.bottom; y++) if (s.row(y, a, b)) rows.push_back({a, y, b, y + 1});
    return Region::fromRects(std::move(rows));
}

namespace {

enum class Cut { Full, Arc, Pie, Chord };

// Directions with y pointing up. The sector runs counterclockwise from s to e.
struct Sector {
    double sx, sy, ex, ey;
    bool full;
    Sector(double sx_, double sy_, double ex_, double ey_) : sx(sx_), sy(sy_), ex(ex_), ey(ey_) {
        full = std::abs(cross(sx, sy, ex, ey)) < 1e-9 && sx * ex + sy * ey >= 0;
    }
    static double cross(double ax, double ay, double bx, double by) { return ax * by - ay * bx; }
    bool contains(double x, double y) const {
        if (full) return true;
        bool afterStart = cross(sx, sy, x, y) >= 0, beforeEnd = cross(x, y, ex, ey) >= 0;
        double c = cross(sx, sy, ex, ey);
        if (c > 0) return afterStart && beforeEnd;
        if (c < 0) return afterStart || beforeEnd;
        return afterStart;
    }
};

template <class F> void walkLine(Point a, Point b, bool includeEnd, F f) {
    const s64 dx = s64(b.x) - a.x, dy = s64(b.y) - a.y, ax = std::abs(dx), ay = std::abs(dy), n = std::max(ax, ay);
    for (s64 i = 0; i < n + (includeEnd ? 1 : 0); i++) {
        s64 m = n ? (2 * i * std::min(ax, ay) + n - 1) / (2 * n) : 0;
        s64 ox = ax >= ay ? i : m, oy = ax >= ay ? m : i;
        if (!f(Point{int(a.x + (dx < 0 ? -ox : ox)), int(a.y + (dy < 0 ? -oy : oy))})) return;
    }
}

constexpr u8 kFill = 1, kInk = 2, kGap = 3;

// Ellipse, arc, pie, chord and rounded rectangle. Everything is composed in one mask first, so every
// pixel is touched once, by the pen or by the brush.
void drawRound(Dc& dc, const Rect& box, int ew, int eh, Cut cut, Point p1 = {}, Point p2 = {}) {
    if (box.empty()) return;
    Canvas cv(dc);
    if (!cv) return;
    const PenInfo pen = penInfo(dc, cv);
    if (pen.null && cut == Cut::Arc) return;
    const int res = curveRes(dc, cv, pen), w = pen.width;
    Rect o = box, i = box;                                 // outside and inside edge of the outline
    int oew = ew, oeh = eh, iew = ew, ieh = eh;
    double shrink = 0.5;                                   // outline centre line, measured from the box edge
    if (pen.null) {
        o.right--;
        o.bottom--;
        i = o;
        shrink = 0;
    } else if (pen.inside) {
        i = {box.left + w, box.top + w, box.right - w, box.bottom - w};
        iew -= 2 * w; ieh -= 2 * w;
        shrink = w / 2.0;
    } else {
        int lo = w / 2, hi = w - lo;
        o = {box.left - lo, box.top - lo, box.right - 1 + hi, box.bottom - 1 + hi};
        i = {box.left + hi, box.top + hi, box.right - 1 - lo, box.bottom - 1 - lo};
        oew += w - 1; oeh += w - 1; iew -= w + 1; ieh -= w + 1;
    }
    auto grid = [res](const Rect& r) { return Rect{r.left * res, r.top * res, r.right * res, r.bottom * res}; };
    if (o.empty()) return;
    const RoundShape outer(grid(o), oew * res, oeh * res, res == 1);
    const RoundShape inner(i.empty() ? Rect{} : grid(i), std::max(iew, 0) * res, std::max(ieh, 0) * res, res == 1);
    const bool thin = !pen.null && !pen.inside && w == 1 && res == 1;
    Mask mk(cv, outer.box, res);
    if (mk.empty()) return;
    for (int y = mk.box.top; y < mk.box.bottom; y++) {
        int a, b, c, d;
        if (!outer.row(y, a, b)) continue;
        if (!pen.null) mk.span(y, a, b, kInk);
        if (thin) {                                        // interior = pixels whose four neighbours are all inside
            int ua, ub, da, db;
            if (outer.row(y - 1, ua, ub) && outer.row(y + 1, da, db))
                mk.span(y, std::max({a + 1, ua, da}), std::min({b - 1, ub, db}), kFill);
        } else if (inner.row(y, c, d)) {
            mk.span(y, std::max(a, c), std::min(b, d), kFill);
        }
    }

    // Geometry for the cut variants and for ordering dashes: res units, y up.
    const double cx = res * (box.left + box.right) / 2.0, cy = res * (box.top + box.bottom) / 2.0;
    const Sector sec((p1.x + 0.5) * res - cx, cy - (p1.y + 0.5) * res, (p2.x + 0.5) * res - cx, cy - (p2.y + 0.5) * res);
    const double rx = std::max(0.01, (box.w() / 2.0 - shrink) * res), ry = std::max(0.01, (box.h() / 2.0 - shrink) * res);
    auto onEllipse = [&](double dx, double dy, double& x, double& y) {
        double l = std::hypot(dx / rx, dy / ry);
        x = l > 0 ? dx / l : 0;
        y = l > 0 ? dy / l : 0;
    };
    double ax = 0, ay = 0, bx = 0, by = 0;
    if (cut != Cut::Full) {
        onEllipse(sec.sx, sec.sy, ax, ay);
        onEllipse(sec.ex, sec.ey, bx, by);
        for (int y = mk.box.top; y < mk.box.bottom; y++) {
            u8* m = mk.row(y);
            for (int k = 0; k < mk.box.w(); k++) {
                if (!m[k]) continue;
                double x = mk.box.left + k + 0.5 - cx, yy = cy - (y + 0.5);
                bool keep;
                if (cut == Cut::Chord) keep = sec.full || Sector::cross(bx - ax, by - ay, x - ax, yy - ay) <= 1e-6;
                else keep = sec.contains(x, yy) && (cut == Cut::Pie || m[k] == kInk);
                if (!keep) m[k] = 0;
            }
        }
    }
    if (pen.dashed) {
        // Number of outline pixels between the rightmost point and (x, y), counterclockwise. The outline is
        // 8-connected: every step moves one row where it is steep and one column where it is flat, with the
        // change at the point of slope 1. The phase therefore needs neither a walk nor the clipped part.
        const double ca = std::clamp((std::min(ew, box.w()) / 2.0 - shrink) * res, 0.01, rx), cb = std::clamp((std::min(eh, box.h()) / 2.0 - shrink) * res, 0.01, ry);
        const double turnX = rx - ca + ca * ca / std::hypot(ca, cb), turnY = ry - cb + cb * cb / std::hypot(ca, cb), quarter = turnX + turnY;
        auto steps = [&](double x, double y) {
            const double s = std::clamp(std::abs(y) < turnY ? std::abs(y) : turnY + turnX - std::abs(x), 0.0, quarter);
            return x >= 0 ? (y >= 0 ? s : 4 * quarter - s) : (y >= 0 ? 2 * quarter - s : 2 * quarter + s);
        };
        const double start = cut == Cut::Full ? 0 : steps(ax, ay);
        Dasher dash(pen.style);
        for (int y = mk.box.top; y < mk.box.bottom; y++) {
            u8* m = mk.row(y);
            for (int k = 0; k < mk.box.w(); k++) {
                if (m[k] != kInk) continue;
                double t = steps(mk.box.left + k + 0.5 - cx, cy - (y + 0.5)) - start;
                m[k] = dash.on(s64(t < 0 ? t + 4 * quarter : t)) ? kInk : kGap;
            }
        }
    }
    if (!pen.null && cut != Cut::Full) {
        auto line = [&](double x0, double y0, double x1, double y1) {
            if (w == 1 && res == 1) {
                Dasher dash(pen.style);
                s64 step = 0;
                Point p{int(std::floor(cx + x0)), int(std::floor(cy - y0))}, q{int(std::floor(cx + x1)), int(std::floor(cy - y1))};
                walkLine(p, q, true, [&](Point t) { mk.span(t.y, t.x, t.x + 1, !pen.dashed || dash.on(step) ? kInk : kGap); step++; return true; });
            } else {
                maskCapsule(mk, cx + x0, cy - y0, cx + x1, cy - y1, w * res / 2.0, kInk);
            }
        };
        if (cut == Cut::Pie) { line(0, 0, ax, ay); line(0, 0, bx, by); }
        if (cut == Cut::Chord) line(ax, ay, bx, by);
        if (cut == Cut::Arc && w > 1) { line(ax, ay, ax, ay); line(bx, by, bx, by); }   // round ends
    }
    const u8 rop = rop2Index(dc.s.rop2);
    if (cut != Cut::Arc) paintMask(cv, mk, kFill, brushPaint(dc, cv, dc.s.brush, rop));
    if (pen.null) return;
    paintMask(cv, mk, kInk, colorPaint(pen.pixel, rop));
    if (pen.dashed && pen.gapOpaque) paintMask(cv, mk, kGap, colorPaint(pen.gapPixel, rop));
}

Region frameRegion(const Rect& outer, const Rect& inner) {
    return Region(outer).subtract(inner.empty() ? Region() : Region(inner));
}

void drawRectangle(Dc& dc, const Rect& r) {
    if (r.empty()) return;
    Canvas cv(dc);
    if (!cv) return;
    const PenInfo pen = penInfo(dc, cv);
    const u8 rop = rop2Index(dc.s.rop2);
    const Paint fill = brushPaint(dc, cv, dc.s.brush, rop);
    if (pen.null) { paintRect(cv, {r.left, r.top, r.right - 1, r.bottom - 1}, fill); return; }
    const int w = pen.width, lo = pen.inside ? 0 : w / 2, hi = w - lo;
    Rect outer{r.left - lo, r.top - lo, r.right - 1 + hi, r.bottom - 1 + hi};
    Rect inner{r.left + hi, r.top + hi, r.right - 1 - lo, r.bottom - 1 - lo};
    if (pen.inside) { outer = r; inner = {r.left + w, r.top + w, r.right - w, r.bottom - w}; }
    paintRect(cv, inner, fill);
    if (!pen.dashed) { paintRegion(cv, frameRegion(outer, inner), colorPaint(pen.pixel, rop)); return; }
    const int x1 = r.right - 1, y1 = r.bottom - 1;
    std::vector<Point> pts;
    if (r.w() == 1 || r.h() == 1) pts = {{r.left, r.top}, {r.w() == 1 ? r.left : r.right, r.h() == 1 ? r.top : r.bottom}};
    else pts = {{r.left, r.top}, {x1, r.top}, {x1, y1}, {r.left, y1}};
    strokeOn(cv, dc, pen, pts, pts.size() == 4);
}

bool flood(Dc& dc, Point p, u32 color, bool surface) {
    Canvas cv(dc);
    if (!cv || !cv.clip.contains(p.x, p.y)) return false;
    const u32 target = pixelFromColor(dc, color) & 0xFFFFFF;
    const int s = cv.scale;
    Rect cb = cv.clip.bounds();
    Mask mk(Rect{cb.left * s, cb.top * s, cb.right * s, cb.bottom * s}, s);
    if (!cv.clip.isRect()) {                               // cells outside a complex clip count as visited
        std::fill(mk.m.begin(), mk.m.end(), u8(9));
        for (const Rect& r : cv.clip.rects()) for (int y = r.top * s; y < r.bottom * s; y++) mk.span(y, r.left * s, r.right * s, 0);
    }
    const u32* base = cv.px + ptrdiff_t(cv.orgY * s) * cv.stride + cv.orgX * s;
    auto open = [&](const u32* row, const u8* m, int x) { return !m[x - mk.box.left] && ((row[x] & 0xFFFFFF) == target) == surface; };
    const Point start{p.x * s, p.y * s};
    if (!open(base + ptrdiff_t(start.y) * cv.stride, mk.row(start.y), start.x)) return false;
    std::vector<Point> stack{start};
    while (!stack.empty()) {
        Point q = stack.back();
        stack.pop_back();
        const u32* row = base + ptrdiff_t(q.y) * cv.stride;
        const u8* m = mk.row(q.y);
        if (!open(row, m, q.x)) continue;
        int a = q.x, b = q.x + 1;
        while (a > mk.box.left && open(row, m, a - 1)) a--;
        while (b < mk.box.right && open(row, m, b)) b++;
        mk.span(q.y, a, b, 1);
        for (int ny : {q.y - 1, q.y + 1}) {
            if (ny < mk.box.top || ny >= mk.box.bottom) continue;
            const u32* nr = base + ptrdiff_t(ny) * cv.stride;
            const u8* nm = mk.row(ny);
            for (int x = a; x < b; x++)
                if (open(nr, nm, x) && (x == a || !open(nr, nm, x - 1))) stack.push_back({x, ny});
        }
    }
    paintMask(cv, mk, 1, brushPaint(dc, cv, dc.s.brush, ropIndex(PATCOPY)));
    return true;
}

// ---- metafile parameters: reverse argument order -------------------------------------------------
std::vector<u16> rev(std::initializer_list<int> args) {
    std::vector<u16> v;
    for (int a : args) v.push_back(u16(a));
    std::reverse(v.begin(), v.end());
    return v;
}
bool metaPoly(Dc& dc, u16 func, const std::vector<Point>& pts) {
    std::vector<u16> v{u16(pts.size())};
    for (Point p : pts) { v.push_back(u16(p.x)); v.push_back(u16(p.y)); }
    metaRecord(dc, func, v);
    return true;
}
std::vector<Point> toDevice(const Dc& dc, const std::vector<Point>& pts) {
    std::vector<Point> out;
    out.reserve(pts.size());
    for (Point p : pts) out.push_back(lpToDp(dc, p));
    return out;
}

// ---- exports -------------------------------------------------------------------------------------
u16 LineTo(u16 hdc, s16 x, s16 y) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_LINETO, rev({x, y}));
    else strokePolyline(*dc, {lpToDp(*dc, dc->s.cur), lpToDp(*dc, Point{x, y})}, false);
    dc->s.cur = {x, y};
    return 1;
}
u16 Polyline(u16 hdc, FarPtr pts, s16 n) {
    Dc* dc = dcPtr(hdc);
    std::vector<Point> p;
    if (!dc || n < 2 || !readPoints(pts, n, p)) return 0;
    if (isMeta(*dc)) return metaPoly(*dc, META_POLYLINE, p);
    strokePolyline(*dc, toDevice(*dc, p), false);
    return 1;
}
void drawPolygons(Dc& dc, const std::vector<std::vector<Point>>& dev) {
    Canvas cv(dc);
    if (!cv) return;
    fillPolygonOn(cv, dc, dev, dc.s.polyFill);
    const PenInfo pen = penInfo(dc, cv);
    for (const auto& p : dev) strokeOn(cv, dc, pen, p, true);
}
u16 Polygon(u16 hdc, FarPtr pts, s16 n) {
    Dc* dc = dcPtr(hdc);
    std::vector<Point> p;
    if (!dc || n < 2 || !readPoints(pts, n, p)) return 0;
    if (isMeta(*dc)) return metaPoly(*dc, META_POLYGON, p);
    drawPolygons(*dc, {toDevice(*dc, p)});
    return 1;
}
u16 PolyPolygon(u16 hdc, FarPtr pts, FarPtr counts, s16 n) {
    Dc* dc = dcPtr(hdc);
    if (!dc || n < 1 || !mem::valid(counts, u32(n) * 2)) return 0;
    std::vector<std::vector<Point>> polys;
    std::vector<u16> head{u16(n)}, body;
    for (int i = 0; i < n; i++) {
        int c = mem::rds16(counts + i * 2);
        polys.emplace_back();
        if (c < 2 || !readPoints(pts, c, polys.back())) return 0;
        pts = mem::hugeAdd(pts, u32(c) * 4);
        head.push_back(u16(c));
        for (Point p : polys.back()) { body.push_back(u16(p.x)); body.push_back(u16(p.y)); }
    }
    if (isMeta(*dc)) {
        head.insert(head.end(), body.begin(), body.end());
        metaRecord(*dc, META_POLYPOLYGON, head);
        return 1;
    }
    for (auto& p : polys) p = toDevice(*dc, p);
    drawPolygons(*dc, polys);
    return 1;
}
bool invertingRop(const Dc& dc) { return dc.s.rop2 == R2_NOT || dc.s.rop2 == R2_XORPEN || dc.s.rop2 == R2_NOTXORPEN; }

u16 Rectangle(u16 hdc, s16 l, s16 t, s16 r, s16 b) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) { metaRecord(*dc, META_RECTANGLE, rev({l, t, r, b})); return 1; }
    if (invertingRop(*dc)) flash(hdc, {l, t, r, b});
    drawRectangle(*dc, lpToDp(*dc, Rect{l, t, r, b}));
    return 1;
}
u16 Ellipse(u16 hdc, s16 l, s16 t, s16 r, s16 b) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) { metaRecord(*dc, META_ELLIPSE, rev({l, t, r, b})); return 1; }
    Rect d = lpToDp(*dc, Rect{l, t, r, b});
    drawRound(*dc, d, d.w(), d.h(), Cut::Full);
    return 1;
}
u16 RoundRect(u16 hdc, s16 l, s16 t, s16 r, s16 b, s16 ew, s16 eh) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) { metaRecord(*dc, META_ROUNDRECT, rev({l, t, r, b, ew, eh})); return 1; }
    if (invertingRop(*dc)) flash(hdc, {l, t, r, b});
    Rect d = lpToDp(*dc, Rect{l, t, r, b});
    int w = std::min(std::abs(scaleX(*dc, ew)), d.w()), h = std::min(std::abs(scaleY(*dc, eh)), d.h());
    if (w < 2 || h < 2) drawRectangle(*dc, d);
    else drawRound(*dc, d, w, h, Cut::Full);
    return 1;
}
u16 arcLike(u16 hdc, u16 func, Cut cut, int l, int t, int r, int b, int xs, int ys, int xe, int ye) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) { metaRecord(*dc, func, rev({l, t, r, b, xs, ys, xe, ye})); return 1; }
    Rect d = lpToDp(*dc, Rect{l, t, r, b});
    drawRound(*dc, d, d.w(), d.h(), cut, lpToDp(*dc, Point{xs, ys}), lpToDp(*dc, Point{xe, ye}));
    return 1;
}
u16 Arc(u16 hdc, s16 l, s16 t, s16 r, s16 b, s16 xs, s16 ys, s16 xe, s16 ye) {
    return arcLike(hdc, META_ARC, Cut::Arc, l, t, r, b, xs, ys, xe, ye);
}
u16 Pie(u16 hdc, s16 l, s16 t, s16 r, s16 b, s16 xs, s16 ys, s16 xe, s16 ye) {
    return arcLike(hdc, META_PIE, Cut::Pie, l, t, r, b, xs, ys, xe, ye);
}
u16 Chord(u16 hdc, s16 l, s16 t, s16 r, s16 b, s16 xs, s16 ys, s16 xe, s16 ye) {
    return arcLike(hdc, META_CHORD, Cut::Chord, l, t, r, b, xs, ys, xe, ye);
}
u16 ExtFloodFill(u16 hdc, s16 x, s16 y, u32 color, u16 type) {
    Dc* dc = dcPtr(hdc);
    if (!dc || type > FLOODFILLSURFACE) return 0;
    if (isMeta(*dc)) { metaRecord(*dc, META_EXTFLOODFILL, {type, lo16(color), hi16(color), u16(y), u16(x)}); return 1; }
    return flood(*dc, lpToDp(*dc, Point{x, y}), color, type == FLOODFILLSURFACE);
}
u16 FloodFill(u16 hdc, s16 x, s16 y, u32 color) {
    Dc* dc = dcPtr(hdc);
    if (dc && isMeta(*dc)) { metaRecord(*dc, META_FLOODFILL, {lo16(color), hi16(color), u16(y), u16(x)}); return 1; }
    return ExtFloodFill(hdc, x, y, color, FLOODFILLBORDER);
}
u32 GetPixel(u16 hdc, s16 x, s16 y) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0xFFFFFFFFu;
    freshenScreen(*dc);
    Point p = lpToDp(*dc, Point{x, y});
    Canvas cv(*dc);
    if (!cv || !cv.clip.contains(p.x, p.y)) return 0xFFFFFFFFu;
    return colorFromPixel(cv.px[size_t((p.y + cv.orgY) * cv.scale) * size_t(cv.stride) + size_t((p.x + cv.orgX) * cv.scale)]);
}
u32 SetPixel(u16 hdc, s16 x, s16 y, u32 color) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0xFFFFFFFFu;
    if (isMeta(*dc)) { metaRecord(*dc, META_SETPIXEL, {lo16(color), hi16(color), u16(y), u16(x)}); return color; }
    Point p = lpToDp(*dc, Point{x, y});
    Canvas cv(*dc);
    if (!cv || !cv.clip.contains(p.x, p.y)) return 0xFFFFFFFFu;
    u32 px = pixelFromColor(*dc, color);
    paintRect(cv, {p.x, p.y, p.x + 1, p.y + 1}, colorPaint(px, ropIndex(PATCOPY)));
    return colorFromPixel(px);
}
void LineDDA(s16 x1, s16 y1, s16 x2, s16 y2, FarPtr proc, u32 data) {
    if (!proc) return;
    walkLine({x1, y1}, {x2, y2}, false, [&](Point p) {
        callGuest(proc, api::Args().w(u16(p.x)).w(u16(p.y)).d(data));
        return true;
    });
}
// Border of cx/cy thickness inside the rectangle, current brush, any pattern raster operation.
u16 FastWindowFrame(u16 hdc, FarPtr pr, u16 cx, u16 cy, u32 rop) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !mem::valid(pr, 8)) return 0;
    Rect r = lpToDp(*dc, mem::rdRect(pr));
    Canvas cv(*dc);
    if (!cv) return 1;
    int w = std::abs(scaleX(*dc, s16(cx))), h = std::abs(scaleY(*dc, s16(cy)));
    paintRegion(cv, frameRegion(r, {r.left + w, r.top + h, r.right - w, r.bottom - h}), brushPaint(*dc, cv, dc->s.brush, ropIndex(rop)));
    return 1;
}

void metaPat(Dc& dc, const Rect& r, u32 rop) {
    metaRecord(dc, META_PATBLT, {lo16(rop), hi16(rop), u16(r.h()), u16(r.w()), u16(r.top), u16(r.left)});
}
void metaBrushed(Dc& dc, HGDIOBJ16 brush, const std::function<void()>& body) {
    HGDIOBJ16 old = dc.s.brush ? dc.s.brush : stock(WHITE_BRUSH);
    metaRecordObject(dc, brush);
    body();
    metaRecordObject(dc, old);
}
}  // namespace

// ---- services for USER ---------------------------------------------------------------------------
void fillRect(HDC16 hdc, const Rect& r, HGDIOBJ16 brush) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !brushPtr(brush)) return;
    if (isMeta(*dc)) { metaBrushed(*dc, brush, [&] { metaPat(*dc, r, PATCOPY); }); return; }
    Canvas cv(*dc);
    if (cv) paintRect(cv, lpToDp(*dc, r), brushPaint(*dc, cv, brush, ropIndex(PATCOPY)));
}
void fillRectColor(HDC16 hdc, const Rect& r, u32 colorref) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    if (isMeta(*dc)) {
        HGDIOBJ16 b = createSolidBrush(colorref);
        fillRect(hdc, r, b);
        eraseObj(b);
        return;
    }
    Canvas cv(*dc);
    if (cv) paintRect(cv, lpToDp(*dc, r), colorPaint(pixelFromColor(*dc, colorref), ropIndex(PATCOPY)));
}
void frameRect(HDC16 hdc, const Rect& r, HGDIOBJ16 brush) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !brushPtr(brush)) return;
    if (isMeta(*dc)) {
        metaBrushed(*dc, brush, [&] {
            metaPat(*dc, {r.left, r.top, r.right, r.top + 1}, PATCOPY);
            metaPat(*dc, {r.left, r.bottom - 1, r.right, r.bottom}, PATCOPY);
            metaPat(*dc, {r.left, r.top, r.left + 1, r.bottom}, PATCOPY);
            metaPat(*dc, {r.right - 1, r.top, r.right, r.bottom}, PATCOPY);
        });
        return;
    }
    Rect d = lpToDp(*dc, r);
    if (d.empty()) return;
    int w = std::max(1, std::abs(scaleX(*dc, 1))), h = std::max(1, std::abs(scaleY(*dc, 1)));
    Canvas cv(*dc);
    if (cv) paintRegion(cv, frameRegion(d, {d.left + w, d.top + h, d.right - w, d.bottom - h}), brushPaint(*dc, cv, brush, ropIndex(PATCOPY)));
}
void invertRect(HDC16 hdc, const Rect& r) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    if (isMeta(*dc)) { metaPat(*dc, r, DSTINVERT); return; }
    Canvas cv(*dc);
    if (cv) paintRect(cv, lpToDp(*dc, r), colorPaint(0, ropIndex(DSTINVERT)));
}
void drawFocusRect(HDC16 hdc, const Rect& r) {
    Dc* dc = dcPtr(hdc);
    if (!dc || isMeta(*dc)) return;
    Rect d = lpToDp(*dc, r);
    if (d.empty()) return;
    // Every other pixel of the frame is inverted. Anchoring the dots to the rectangle keeps the second
    // call an exact undo even when the contents were scrolled in between.
    Paint p;
    p.w = p.h = 2;
    p.ox = d.left;
    p.oy = d.top;
    const PixOp inv{0xFFFFFFu, 0xFFFFFFFFu}, keep{0xFFFFFFu, 0xFF000000u};
    p.ops = {inv, keep, keep, inv};
    Canvas cv(*dc);
    if (cv) paintRegion(cv, frameRegion(d, {d.left + 1, d.top + 1, d.right - 1, d.bottom - 1}), p);
}

void registerShapeApi(api::ModuleDef& m) {
    reg(m, 19, "LINETO", &LineTo);
    reg(m, 23, "ARC", &Arc);
    reg(m, 24, "ELLIPSE", &Ellipse);
    reg(m, 25, "FLOODFILL", &FloodFill);
    reg(m, 26, "PIE", &Pie);
    reg(m, 27, "RECTANGLE", &Rectangle);
    reg(m, 28, "ROUNDRECT", &RoundRect);
    reg(m, 31, "SETPIXEL", &SetPixel);
    reg(m, 36, "POLYGON", &Polygon);
    reg(m, 37, "POLYLINE", &Polyline);
    reg(m, 83, "GETPIXEL", &GetPixel);
    reg(m, 100, "LINEDDA", &LineDDA);
    reg(m, 348, "CHORD", &Chord);
    reg(m, 372, "EXTFLOODFILL", &ExtFloodFill);
    reg(m, 400, "FASTWINDOWFRAME", &FastWindowFrame);
    reg(m, 450, "POLYPOLYGON", &PolyPolygon);
}
}  // namespace gdi
