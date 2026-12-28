// Region algebra on y-x banded rectangle lists, plus the HRGN exports.
//
// Canonical form: rectangles sorted by top, then left; rectangles of one band share top and bottom and do
// not touch each other; vertically adjacent bands with identical x spans are merged. Two regions are equal
// exactly when their lists are equal.
#include <algorithm>
#include <climits>

#include "gdi/raster_internal.h"

namespace {

using Rects = std::vector<Rect>;

// Appends bands to a list and merges them with the previous band when possible.
class BandWriter {
public:
    explicit BandWriter(Rects& out) : out_(out) {}
    void begin(int top, int bottom) { cur_ = out_.size(); top_ = top; bottom_ = bottom; }
    void span(int l, int r) {
        if (l >= r) return;
        if (out_.size() > cur_ && out_.back().right >= l) { out_.back().right = std::max(out_.back().right, r); return; }
        out_.push_back({l, top_, r, bottom_});
    }
    void end() {
        size_t n = out_.size() - cur_;
        if (!n) { hasPrev_ = false; return; }
        if (hasPrev_ && cur_ - prev_ == n && out_[prev_].bottom == top_) {
            bool same = true;
            for (size_t i = 0; i < n && same; i++)
                same = out_[prev_ + i].left == out_[cur_ + i].left && out_[prev_ + i].right == out_[cur_ + i].right;
            if (same) {
                for (size_t i = 0; i < n; i++) out_[prev_ + i].bottom = bottom_;
                out_.resize(cur_);
                return;
            }
        }
        prev_ = cur_;
        hasPrev_ = true;
    }
private:
    Rects& out_;
    size_t cur_ = 0, prev_ = 0;
    int top_ = 0, bottom_ = 0;
    bool hasPrev_ = false;
};

// Walks the bands of one operand in step with increasing y.
struct BandCursor {
    const Rects& r;
    size_t i = 0, e = 0;
    explicit BandCursor(const Rects& rs) : r(rs) { findEnd(); }
    void findEnd() { e = i; while (e < r.size() && r[e].top == r[i].top) e++; }
    bool done() const { return i >= r.size(); }
    void skipTo(int y) { while (!done() && r[i].bottom <= y) { i = e; findEnd(); } }
    bool covers(int y) const { return !done() && r[i].top <= y; }
    int nextEdge(int y) const { return done() ? INT_MAX : r[i].top > y ? r[i].top : r[i].bottom; }
};

template <class Op> Rects combine(const Rects& a, const Rects& b, Op op) {
    Rects out;
    if (a.empty() && b.empty()) return out;
    BandWriter w(out);
    BandCursor ca(a), cb(b);
    int y = std::min(a.empty() ? INT_MAX : a[0].top, b.empty() ? INT_MAX : b[0].top);
    for (;;) {
        ca.skipTo(y);
        cb.skipTo(y);
        if (ca.done() && cb.done()) break;
        int y1 = std::min(ca.nextEdge(y), cb.nextEdge(y));
        size_t ia = ca.covers(y) ? ca.i : ca.e, ea = ca.e;
        size_t ib = cb.covers(y) ? cb.i : cb.e, eb = cb.e;
        bool inA = false, inB = false, inside = false;
        int start = 0;
        w.begin(y, y1);
        while (ia < ea || ib < eb) {
            int xa = ia < ea ? (inA ? a[ia].right : a[ia].left) : INT_MAX;
            int xb = ib < eb ? (inB ? b[ib].right : b[ib].left) : INT_MAX;
            int x = std::min(xa, xb);
            if (xa == x) { if (inA) ia++; inA = !inA; }
            if (xb == x) { if (inB) ib++; inB = !inB; }
            bool now = op(inA, inB);
            if (now != inside) { if (now) start = x; else w.span(start, x); inside = now; }
        }
        w.end();
        y = y1;
    }
    return out;
}

}  // namespace

// ---- Region --------------------------------------------------------------------------------------
Region Region::fromRects(Rects rs) {
    std::erase_if(rs, [](const Rect& r) { return r.empty(); });
    Region out;
    if (rs.empty()) return out;
    std::vector<int> ys;
    ys.reserve(rs.size() * 2);
    for (const Rect& r : rs) { ys.push_back(r.top); ys.push_back(r.bottom); }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    std::sort(rs.begin(), rs.end(), [](const Rect& a, const Rect& b) { return a.top != b.top ? a.top < b.top : a.left < b.left; });
    BandWriter w(out.rects_);
    Rects active;
    size_t next = 0;
    for (size_t k = 0; k + 1 < ys.size(); k++) {
        int y = ys[k];
        std::erase_if(active, [y](const Rect& r) { return r.bottom <= y; });
        bool added = false;
        while (next < rs.size() && rs[next].top == y) { active.push_back(rs[next++]); added = true; }
        if (added) std::sort(active.begin(), active.end(), [](const Rect& a, const Rect& b) { return a.left < b.left; });
        w.begin(y, ys[k + 1]);
        for (const Rect& r : active) w.span(r.left, r.right);
        w.end();
    }
    return out;
}
Rect Region::bounds() const {
    if (rects_.empty()) return {};
    Rect b = rects_.front();
    b.bottom = rects_.back().bottom;
    for (const Rect& r : rects_) { b.left = std::min(b.left, r.left); b.right = std::max(b.right, r.right); }
    return b;
}
bool Region::contains(int x, int y) const {
    auto it = std::lower_bound(rects_.begin(), rects_.end(), y, [](const Rect& r, int v) { return r.bottom <= v; });
    for (; it != rects_.end() && it->top <= y; ++it) if (x >= it->left && x < it->right) return true;
    return false;
}
bool Region::intersects(const Rect& q) const {
    if (q.empty()) return false;
    auto it = std::lower_bound(rects_.begin(), rects_.end(), q.top, [](const Rect& r, int v) { return r.bottom <= v; });
    for (; it != rects_.end() && it->top < q.bottom; ++it) if (q.left < it->right && it->left < q.right) return true;
    return false;
}
void Region::offset(int dx, int dy) { for (Rect& r : rects_) r = r.offset(dx, dy); }
Region Region::intersect(const Region& o) const {
    Region out;
    if (rects_.empty() || o.rects_.empty()) return out;
    if (isRect() && o.isRect()) return Region(rects_[0].intersect(o.rects_[0]));
    out.rects_ = combine(rects_, o.rects_, [](bool a, bool b) { return a && b; });
    return out;
}
Region Region::unite(const Region& o) const {
    if (rects_.empty()) return o;
    if (o.rects_.empty()) return *this;
    Region out;
    out.rects_ = combine(rects_, o.rects_, [](bool a, bool b) { return a || b; });
    return out;
}
Region Region::subtract(const Region& o) const {
    if (rects_.empty() || o.rects_.empty()) return *this;
    Region out;
    out.rects_ = combine(rects_, o.rects_, [](bool a, bool b) { return a && !b; });
    return out;
}
Region Region::xorWith(const Region& o) const {
    if (rects_.empty()) return o;
    if (o.rects_.empty()) return *this;
    Region out;
    out.rects_ = combine(rects_, o.rects_, [](bool a, bool b) { return a != b; });
    return out;
}

// ---- HRGN ----------------------------------------------------------------------------------------
namespace gdi {
using namespace win16;

static RegionObj* rgnPtr(u16 h) { return as<RegionObj>(h, ObjType::Region); }

u16 createRegion(const Region& r) {
    auto o = std::make_unique<RegionObj>();
    o->rgn = r;
    return addObj(std::move(o));
}
bool getRegion(u16 hrgn, Region& out) {
    RegionObj* o = rgnPtr(hrgn);
    if (!o) return false;
    out = o->rgn;
    return true;
}
bool setRegion(u16 hrgn, const Region& r) {
    RegionObj* o = rgnPtr(hrgn);
    if (!o) return false;
    o->rgn = r;
    return true;
}
int clipType(const Region& r) { return r.empty() ? NULLREGION : r.isRect() ? SIMPLEREGION : COMPLEXREGION; }

namespace {

Rect ordered(int l, int t, int r, int b) {
    if (l > r) std::swap(l, r);
    if (t > b) std::swap(t, b);
    return {l, t, r, b};
}

u16 CreateRectRgn(s16 l, s16 t, s16 r, s16 b) { return createRegion(Region(ordered(l, t, r, b))); }
u16 CreateRectRgnIndirect(FarPtr p) {
    if (!mem::valid(p, 8)) return 0;
    Rect r = mem::rdRect(p);
    return createRegion(Region(ordered(r.left, r.top, r.right, r.bottom)));
}
u16 CreateEllipticRgn(s16 l, s16 t, s16 r, s16 b) {
    Rect q = ordered(l, t, r, b);
    return createRegion(roundRegion(q, q.w(), q.h()));
}
u16 CreateEllipticRgnIndirect(FarPtr p) {
    if (!mem::valid(p, 8)) return 0;
    Rect r = mem::rdRect(p);
    return CreateEllipticRgn(s16(r.left), s16(r.top), s16(r.right), s16(r.bottom));
}
u16 CreateRoundRectRgn(s16 l, s16 t, s16 r, s16 b, s16 ew, s16 eh) {
    return createRegion(roundRegion(ordered(l, t, r, b), std::abs(ew), std::abs(eh)));
}
const Rect kEverything{-0x10000, -0x10000, 0x10000, 0x10000};
u16 CreatePolygonRgn(FarPtr pts, s16 n, s16 mode) {
    std::vector<std::vector<Point>> polys(1);
    if (n < 2 || !readPoints(pts, n, polys[0])) return 0;
    return createRegion(Region::fromRects(polygonSpans(polys, u16(mode), kEverything)));
}
u16 CreatePolyPolygonRgn(FarPtr pts, FarPtr counts, s16 n, s16 mode) {
    if (n <= 0 || !mem::valid(counts, u32(n) * 2)) return 0;
    std::vector<std::vector<Point>> polys;
    FarPtr p = pts;
    for (int i = 0; i < n; i++) {
        int c = mem::rds16(counts + i * 2);
        if (c < 2) return 0;
        polys.emplace_back();
        if (!readPoints(p, c, polys.back())) return 0;
        p = mem::hugeAdd(p, u32(c) * 4);
    }
    return createRegion(Region::fromRects(polygonSpans(polys, u16(mode), kEverything)));
}
s16 CombineRgn(u16 dst, u16 s1, u16 s2, s16 mode) {
    RegionObj *d = rgnPtr(dst), *a = rgnPtr(s1), *b = rgnPtr(s2);
    if (!d || !a || (!b && mode != RGN_COPY)) return ERROR;
    Region r;
    switch (mode) {
    case RGN_AND: r = a->rgn.intersect(b->rgn); break;
    case RGN_OR: r = a->rgn.unite(b->rgn); break;
    case RGN_XOR: r = a->rgn.xorWith(b->rgn); break;
    case RGN_DIFF: r = a->rgn.subtract(b->rgn); break;
    case RGN_COPY: r = a->rgn; break;
    default: return ERROR;
    }
    d->rgn = std::move(r);
    return s16(clipType(d->rgn));
}
u16 EqualRgn(u16 a, u16 b) {
    RegionObj *x = rgnPtr(a), *y = rgnPtr(b);
    return x && y && x->rgn == y->rgn;
}
s16 OffsetRgn(u16 h, s16 dx, s16 dy) {
    RegionObj* o = rgnPtr(h);
    if (!o) return ERROR;
    o->rgn.offset(dx, dy);
    return s16(clipType(o->rgn));
}
s16 GetRgnBox(u16 h, FarPtr out) {
    RegionObj* o = rgnPtr(h);
    if (!o || !mem::valid(out, 8, true)) return ERROR;
    mem::wrRect(out, o->rgn.bounds());
    return s16(clipType(o->rgn));
}
u16 PtInRegion(u16 h, s16 x, s16 y) { RegionObj* o = rgnPtr(h); return o && o->rgn.contains(x, y); }
u16 RectInRegion(u16 h, FarPtr p) {
    RegionObj* o = rgnPtr(h);
    if (!o || !mem::valid(p, 8)) return 0;
    Rect r = mem::rdRect(p);
    return o->rgn.intersects(ordered(r.left, r.top, r.right, r.bottom));
}
void SetRectRgn(u16 h, s16 l, s16 t, s16 r, s16 b) {
    if (RegionObj* o = rgnPtr(h)) o->rgn = Region(ordered(l, t, r, b));
}

// A metafile has no portable way to store a region, so region painting is recorded as rectangles.
void metaPatRegion(Dc& dc, const Region& r, u32 rop) {
    for (const Rect& q : r.rects())
        metaRecord(dc, META_PATBLT, {lo16(rop), hi16(rop), u16(q.h()), u16(q.w()), u16(q.top), u16(q.left)});
}
Region eroded(const Region& r, int w, int h) {
    std::vector<Rect> in;
    for (Rect q : r.rects()) { q.left += w; q.right -= w; if (!q.empty()) in.push_back(q); }
    Region e = Region::fromRects(std::move(in));
    for (int left = std::min(h, e.bounds().h()); left > 0 && !e.empty(); left--) {
        Region up = e, down = e;
        up.offset(0, -1);
        down.offset(0, 1);
        e = e.intersect(up).intersect(down);
    }
    return e;
}

// Region coordinates are device units in Windows 3.1, whatever the mapping mode.
u16 FillRgn(u16 hdc, u16 hrgn, u16 hbr) {
    Dc* dc = dcPtr(hdc);
    RegionObj* o = rgnPtr(hrgn);
    if (!dc || !o || !brushPtr(hbr)) return 0;
    if (isMeta(*dc)) {
        HGDIOBJ16 old = dc->s.brush;
        metaRecordObject(*dc, hbr);
        metaPatRegion(*dc, o->rgn, PATCOPY);
        metaRecordObject(*dc, old ? old : stock(WHITE_BRUSH));
        return 1;
    }
    fillRegionBrush(*dc, o->rgn, hbr, dc->s.rop2);
    return 1;
}
u16 PaintRgn(u16 hdc, u16 hrgn) {
    Dc* dc = dcPtr(hdc);
    RegionObj* o = rgnPtr(hrgn);
    if (!dc || !o) return 0;
    if (isMeta(*dc)) { metaPatRegion(*dc, o->rgn, PATCOPY); return 1; }
    fillRegionBrush(*dc, o->rgn, dc->s.brush, dc->s.rop2);
    return 1;
}
u16 InvertRgn(u16 hdc, u16 hrgn) {
    Dc* dc = dcPtr(hdc);
    RegionObj* o = rgnPtr(hrgn);
    if (!dc || !o) return 0;
    if (isMeta(*dc)) { metaPatRegion(*dc, o->rgn, DSTINVERT); return 1; }
    fillRegionBrush(*dc, o->rgn, stock(BLACK_BRUSH), R2_NOT);
    return 1;
}
u16 FrameRgn(u16 hdc, u16 hrgn, u16 hbr, s16 w, s16 h) {
    Dc* dc = dcPtr(hdc);
    RegionObj* o = rgnPtr(hrgn);
    if (!dc || !o || !brushPtr(hbr)) return 0;
    if (isMeta(*dc)) {
        HGDIOBJ16 old = dc->s.brush;
        metaRecordObject(*dc, hbr);
        metaPatRegion(*dc, o->rgn.subtract(eroded(o->rgn, std::abs(w), std::abs(h))), PATCOPY);
        metaRecordObject(*dc, old ? old : stock(WHITE_BRUSH));
        return 1;
    }
    int dw = std::max(1, std::abs(scaleX(*dc, w))), dh = std::max(1, std::abs(scaleY(*dc, h)));
    fillRegionBrush(*dc, o->rgn.subtract(eroded(o->rgn, dw, dh)), hbr, dc->s.rop2);
    return 1;
}
}  // namespace

void registerRegionApi(api::ModuleDef& m) {
    reg(m, 40, "FILLRGN", &FillRgn);
    reg(m, 41, "FRAMERGN", &FrameRgn);
    reg(m, 42, "INVERTRGN", &InvertRgn);
    reg(m, 43, "PAINTRGN", &PaintRgn);
    reg(m, 47, "COMBINERGN", &CombineRgn);
    reg(m, 54, "CREATEELLIPTICRGN", &CreateEllipticRgn);
    reg(m, 55, "CREATEELLIPTICRGNINDIRECT", &CreateEllipticRgnIndirect);
    reg(m, 63, "CREATEPOLYGONRGN", &CreatePolygonRgn);
    reg(m, 64, "CREATERECTRGN", &CreateRectRgn);
    reg(m, 65, "CREATERECTRGNINDIRECT", &CreateRectRgnIndirect);
    reg(m, 72, "EQUALRGN", &EqualRgn);
    reg(m, 101, "OFFSETRGN", &OffsetRgn);
    reg(m, 134, "GETRGNBOX", &GetRgnBox);
    reg(m, 161, "PTINREGION", &PtInRegion);
    reg(m, 172, "SETRECTRGN", &SetRectRgn);
    reg(m, 181, "RECTINREGION", &RectInRegion);
    reg(m, 444, "CREATEROUNDRECTRGN", &CreateRoundRectRgn);
    reg(m, 451, "CREATEPOLYPOLYGONRGN", &CreatePolyPolygonRgn);
    reg(m, 466, "RECTINREGION_EHH", &RectInRegion);
}
}  // namespace gdi
