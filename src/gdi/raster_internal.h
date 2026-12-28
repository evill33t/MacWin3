// Declarations private to objects/dc/region/raster/bitmap/shapes/theme_glue/gdi.cpp.
#pragma once
#include <atomic>

#include "common/win16_consts.h"
#include "gdi/gdi_internal.h"

namespace gdi {

// ---- API registration ----------------------------------------------------------------------------
// The text, metafile, print and palette files register first; whatever they define wins.
template <class F> void reg(api::ModuleDef& m, u16 ord, const char* nm, F f) {
    for (const api::Export& e : m.exports) if (e.ordinal == ord) return;
    m.fn(ord, nm, f);
}
void registerObjectApi(api::ModuleDef& m);
void registerDcApi(api::ModuleDef& m);
void registerRegionApi(api::ModuleDef& m);
void registerBitmapApi(api::ModuleDef& m);
void registerShapeApi(api::ModuleDef& m);
void objectsInit();              // stock objects + task exit cleanup; idempotent

// ---- objects.cpp ---------------------------------------------------------------------------------
// Bitmaps remember the format the program asked for, so that GetObject and Set/GetBitmapBits round trip.
// Part of the memory all bitmaps together may use, given back with the bitmap.
struct PixelShare {
    PixelShare() = default;
    PixelShare(const PixelShare&) = delete;
    PixelShare& operator=(const PixelShare&) = delete;
    ~PixelShare() { used -= n; }
    bool take(s64 want) {
        constexpr s64 kAll = s64(1) << 30;       // 4 GB; Windows had less than 64 MB for everything
        if (used + want > kAll) return false;
        used += want;
        n += want;
        return true;
    }
    s64 n = 0;
    static inline std::atomic<s64> used = 0;
};
struct BitmapEx : Bitmap {
    u16 planes = 1, bpp = 24;
    bool discardable = false;
    u32 gen = 0;                 // bumped whenever the pixels may have changed
    std::vector<u32> palCache; u32 palGen = ~0u; int palBpp = 0;   // colour table for GetDIBits
    std::vector<u32> slots;      // colour of each 8-bit pixel value on an emulated palette display
    HGDIOBJ16 copiedFrom = 0;    // source bitmap of the last BitBlt into this one
    PixelShare share;
};
void touchBitmap(Bitmap& b);
std::unique_ptr<BitmapEx> newBitmap(int w, int h, int scale, bool mono);   // nullptr when too large
HGDIOBJ16 defaultBitmap();       // the 1x1 monochrome bitmap of a fresh memory DC
bool isSelected(HGDIOBJ16 h);     // in use by the current or a saved state of any DC
void setDefaults(DcState& s, bool memory);                      // stock objects of a fresh DC
void eraseObj(HGDIOBJ16 h);      // destroys unconditionally; DCs fall back to stock objects
void freeTaskObjects(HTASK16 task);
const std::vector<HDC16>& allDcs();
extern const u32 kVgaColors[16];  // 0xRRGGBB, DIB palette order

// ---- guest memory helpers ------------------------------------------------------------------------
// Largest readable run at p, up to want bytes (follows tiled selectors). Never throws.
const u8* guestBytes(FarPtr p, u32 want, u32& got);
bool readPoints(FarPtr p, int n, std::vector<Point>& out);
u32 packXY(int x, int y);        // MAKELONG of two clamped 16-bit values
u32 callGuest(FarPtr proc, const api::Args& a);

// ---- dc.cpp --------------------------------------------------------------------------------------
Rect boundsOf(const Dc& dc);                 // drawable device rectangle
Region clipOf(const Dc& dc);
int compatScale(const Dc* dc);               // pixel scale for bitmaps created compatible with dc
bool isMonoDc(const Dc& dc);
int clipType(const Region& r);               // NULLREGION / SIMPLEREGION / COMPLEXREGION
int selectClip(Dc& dc, const Region* r);     // nullptr removes the clip region
void selectedBitmapChanged(Dc& dc);          // refresh size and visible region of a memory DC
void dcForget(HDC16 h);                      // drop side tables when a DC dies

// ---- raster.cpp ----------------------------------------------------------------------------------
// Any raster operation with known pattern and source bits is D' = (D & a) ^ x.
struct PixOp { u32 a, x; };
struct Rop3 {
    u32 m[8];                    // minterm masks, index = P<<2 | S<<1 | D
    explicit Rop3(u8 idx) { for (int i = 0; i < 8; i++) m[i] = (idx >> i & 1) ? ~0u : 0; }
    static u32 mux(u32 sel, u32 one, u32 zero) { return zero ^ (sel & (one ^ zero)); }
    PixOp op(u32 p, u32 s) const {
        u32 d0 = mux(p, mux(s, m[6], m[4]), mux(s, m[2], m[0]));
        u32 d1 = mux(p, mux(s, m[7], m[5]), mux(s, m[3], m[1]));
        return {(d0 ^ d1) & 0xFFFFFFu, d0 | 0xFF000000u};
    }
};
constexpr bool ropUsesPat(u8 r) { return ((r >> 4) ^ r) & 0x0F; }
constexpr bool ropUsesSrc(u8 r) { return ((r >> 2) ^ r) & 0x33; }
constexpr bool ropUsesDst(u8 r) { return ((r >> 1) ^ r) & 0x55; }
constexpr u8 ropIndex(u32 dwRop) { return u8(dwRop >> 16); }
// ROP2 code (1..16) as an equivalent ternary index.
constexpr u8 rop2Index(u16 rop2) {
    u8 r = u8((rop2 >= 1 && rop2 <= 16 ? rop2 : 13) - 1), out = 0;
    for (int i = 0; i < 8; i++) { int bit = (i >> 2) * 2 + (i & 1); if (r >> bit & 1) out |= u8(1 << i); }
    return out;
}

// A brush resolved for one target: colours of a repeating tile at 1x.
struct Tile {
    int w = 1, h = 1, ox = 0, oy = 0;        // origin in device coordinates
    bool null = false;                       // hollow brush
    std::vector<u32> col;
    std::vector<u8> skip;                    // non-empty: 1 = leave the destination alone
};
Tile brushTile(const Dc& dc, HGDIOBJ16 brush, bool mono);

// Tile combined with a raster operation, ready to be applied.
struct Paint {
    int w = 1, h = 1, ox = 0, oy = 0;
    bool null = false;
    bool usesDst = false;                    // the raster operation reads the destination
    std::vector<PixOp> ops;
    bool solid() const { return ops.size() == 1; }
    const PixOp* row(int devY) const { int y = (devY - oy) % h; if (y < 0) y += h; return &ops[size_t(y) * w]; }
    int col(int devX) const { int x = (devX - ox) % w; return x < 0 ? x + w : x; }
};
Paint makePaint(const Tile& t, u8 rop3);
Paint colorPaint(u32 pixel, u8 rop3);
Paint brushPaint(const Dc& dc, const Canvas& cv, HGDIOBJ16 brush, u8 rop3);

void drawnOver(HWND16 hwnd, const Rect& device);     // window contents changed, see flash()
void paintRect(Canvas& cv, const Rect& dev, const Paint& p);
void paintRegion(Canvas& cv, const Region& dev, const Paint& p);

// Byte mask in device coordinates times res (1 = guest grid, cv.scale = native pixels).
struct Mask {
    int res = 1;
    Rect box;                                // in res units
    std::vector<u8> m;
    Mask(const Canvas& cv, Rect wantedRes, int res);   // clipped to the canvas
    Mask(Rect whole, int res_) : res(res_), box(whole) { if (!box.empty()) m.assign(size_t(box.w()) * size_t(box.h()), 0); }
    bool empty() const { return m.empty(); }
    u8* row(int y) { return m.data() + size_t(y - box.top) * size_t(box.w()); }
    const u8* row(int y) const { return m.data() + size_t(y - box.top) * size_t(box.w()); }
    void span(int y, int x0, int x1, u8 v);
};
void paintMask(Canvas& cv, const Mask& mk, u8 value, const Paint& p);

struct PenInfo {
    bool null = true, inside = false, dashed = false;
    int style = 0, width = 1;                // device units
    u32 pixel = 0, gapPixel = 0;
    bool gapOpaque = false;
};
PenInfo penInfo(const Dc& dc, const Canvas& cv);
int curveRes(const Dc& dc, const Canvas& cv, const PenInfo& pen);  // grid used for curves and wide lines
void strokeOn(Canvas& cv, const Dc& dc, const PenInfo& pen, const std::vector<Point>& dev, bool closed);
// Round-capped strokes, value v, into a mask. The capsule takes res units, maskStroke device points.
void maskCapsule(Mask& mk, double x0, double y0, double x1, double y1, double radius, u8 v);
void maskStroke(Mask& mk, const std::vector<Point>& dev, bool closed, int width, u8 v);
void fillPolygonOn(Canvas& cv, const Dc& dc, const std::vector<std::vector<Point>>& dev, u16 mode);
std::vector<Rect> polygonSpans(const std::vector<std::vector<Point>>& polys, u16 mode, const Rect& clip);
struct Dasher {
    explicit Dasher(int penStyle);
    bool on(s64 i) const;                    // ink or gap at step phase + i
    s64 phase = 0;
private:
    const u8* runs_ = nullptr; int n_ = 0, total_ = 1;
};

// ---- shapes.cpp ----------------------------------------------------------------------------------
// Ellipse and rounded rectangle rows, half-open; shared with the region constructors.
struct RoundShape {
    Rect box; std::vector<int> inset;        // horizontal inset of the first/last rows
    RoundShape(const Rect& b, int ew, int eh, bool grid1x);
    bool row(int y, int& a, int& b) const;
};
Region roundRegion(const Rect& r, int ew, int eh);

// ---- bitmap.cpp ----------------------------------------------------------------------------------
struct SrcImage {
    const u32* px = nullptr; int stride = 0, pw = 0, ph = 0, scale = 1;
    bool mono = false;
    bool holes = false;                      // pixels with alpha 0 are skipped
    u32 bkPixel = 0xFFFFFFFFu;               // colour -> mono: this colour becomes 1
};
// Signed extents mirror. All coordinates are device units of the respective side.
bool stretch(Dc& dst, int dx, int dy, int dw, int dh, const SrcImage& s, int sx, int sy, int sw, int sh, u8 rop, int stretchMode);
void sample1x(const Bitmap& b, std::vector<u32>& out, bool average);       // w*h guest pixels
HGDIOBJ16 ddbFromDib(const u8* dib, u32 size, u16 usage, const Dc* dc);    // dc supplies the palette
std::vector<u8> packDib(const std::vector<u32>& px, int w, int h, bool mono, int minBpp = 0);

}  // namespace gdi
