// GDI and DISPLAY module registration, start-up, and the exports that belong nowhere else.
#include <algorithm>

#include "gdi/raster_internal.h"

namespace gdi {
using namespace win16;

void registerPaletteApi(api::ModuleDef& m);                // palette.cpp

namespace {

s16 MulDiv(s16 a, s16 b, s16 c) {                          // rounds to nearest; -32768 on overflow
    if (!c) return -32768;
    s32 n = s32(a) * b, d = c;
    if (d < 0) { d = -d; n = -n; }
    s32 q = n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d);
    return q > 32767 || q < -32767 ? s16(-32768) : s16(q);
}
void Copy(FarPtr dst, FarPtr src, u16 n) {
    if (!n) return;
    const u8* s = mem::hugePtr(src, n);
    std::memmove(mem::hugePtr(dst, n), s, n);
}
u16 Wep(u16) { return 1; }

// Finds the first pixel left or right of (x, y) whose colour equals (style bit 0) or differs from color.
s16 ScanLR(u16 hdc, s16 x, s16 y, u32 color, u16 style) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return -32768;
    Canvas cv(*dc);
    if (!cv || !cv.clip.contains(x, y)) return -32768;
    const u32 want = pixelFromColor(*dc, color);
    const bool equal = style & 1;
    const int step = (style & 2) ? -1 : 1;
    for (int p = x; cv.clip.contains(p, y); p += step) {
        u32 px = cv.px[size_t((y + cv.orgY) * cv.scale) * size_t(cv.stride) + size_t((p + cv.orgX) * cv.scale)];
        if ((px == want) == equal) return s16(p);
    }
    return -1;
}

// Priority queues for printer drivers: entries are (tag, key), the smallest key comes first.
struct Pq { std::vector<std::pair<s16, s16>> e; size_t cap; };   // key, tag
std::vector<std::unique_ptr<Pq>> g_pq;
Pq* pq(u16 h) { return h && h <= g_pq.size() ? g_pq[h - 1].get() : nullptr; }
u16 CreatePQ(s16 size) {
    if (size <= 0) return 0;
    auto q = std::make_unique<Pq>();
    q->cap = size_t(size);
    for (size_t i = 0; i < g_pq.size(); i++) if (!g_pq[i]) { g_pq[i] = std::move(q); return u16(i + 1); }
    g_pq.push_back(std::move(q));
    return u16(g_pq.size());
}
s16 MinPQ(u16 h) { Pq* q = pq(h); return q && !q->e.empty() ? q->e.front().second : s16(-1); }
s16 ExtractPQ(u16 h) {
    Pq* q = pq(h);
    if (!q || q->e.empty()) return -1;
    s16 tag = q->e.front().second;
    q->e.erase(q->e.begin());
    return tag;
}
s16 InsertPQ(u16 h, s16 tag, s16 key) {
    Pq* q = pq(h);
    if (!q || q->e.size() >= q->cap) return -1;
    auto at = std::upper_bound(q->e.begin(), q->e.end(), key, [](s16 k, const auto& e) { return k < e.first; });
    q->e.insert(at, {key, tag});
    return 1;
}
s16 SizePQ(u16 h, s16 delta) {
    Pq* q = pq(h);
    if (!q || int(q->cap) + delta < int(q->e.size())) return -1;
    q->cap = size_t(int(q->cap) + delta);
    return s16(q->cap);
}
void DeletePQ(u16 h) { if (pq(h)) g_pq[h - 1].reset(); }

// Switching the display to text mode and back has no meaning here; report success so callers go on.
u16 Death(u16) { return 1; }
u16 Resurrection(u16, FarPtr, FarPtr, FarPtr) { return 1; }
u16 IsDCDirty(u16, FarPtr) { return 0; }
u16 SetHookFlags(u16, u16) { return 0; }
void ShrinkGdiHeap() {}
void GdiMoveBitmap(u16) {}
void FinalGdiInit(u16) {}
u16 GdiInit2(u16, u16) { return 1; }

// ---- DISPLAY -------------------------------------------------------------------------------------
u16 Inquire(FarPtr info) {                                 // CURSORINFO: mickeys per pixel, x and y
    if (mem::valid(info, 4, true)) { mem::wr16(info, 1); mem::wr16(info + 2, 1); }
    return 4;
}
void DisplaySetCursor(FarPtr) {}
void DisplayMoveCursor(u16, u16) {}
void DisplayCheckCursor() {}
u16 SaveScreenBitmap(FarPtr, u16) { return 0; }            // 0: USER has to repaint instead
u16 PaletteAccess(u16, u16, FarPtr) { return 0; }          // true colour device: no hardware palette
void UserRepaintDisable(u16) {}

}  // namespace

void registerApi() {
    api::ModuleDef& m = api::module("GDI");
    registerTextApi(m);
    registerMetafileApi(m);
    registerPrintApi(m);
    registerPaletteApi(m);
    registerObjectApi(m);
    registerDcApi(m);
    registerRegionApi(m);
    registerBitmapApi(m);
    registerShapeApi(m);
    reg(m, 59, "WEP", &Wep);
    reg(m, 121, "DEATH", &Death);
    reg(m, 122, "RESURRECTION", &Resurrection);
    reg(m, 128, "MULDIV", &MulDiv);
    reg(m, 135, "SCANLR", &ScanLR);
    reg(m, 169, "ISDCDIRTY", &IsDCDirty);
    reg(m, 192, "SETHOOKFLAGS", &SetHookFlags);
    reg(m, 230, "CREATEPQ", &CreatePQ);
    reg(m, 231, "MINPQ", &MinPQ);
    reg(m, 232, "EXTRACTPQ", &ExtractPQ);
    reg(m, 233, "INSERTPQ", &InsertPQ);
    reg(m, 234, "SIZEPQ", &SizePQ);
    reg(m, 235, "DELETEPQ", &DeletePQ);
    reg(m, 250, "COPY", &Copy);
    reg(m, 354, "SHRINKGDIHEAP", &ShrinkGdiHeap);
    reg(m, 401, "GDIMOVEBITMAP", &GdiMoveBitmap);
    reg(m, 403, "GDIINIT2", &GdiInit2);
    reg(m, 405, "FINALGDIINIT", &FinalGdiInit);

    api::ModuleDef& d = api::module("DISPLAY");
    reg(d, 22, "SETPALETTE", &PaletteAccess);
    reg(d, 23, "GETPALETTE", &PaletteAccess);
    reg(d, 92, "SAVESCREENBITMAP", &SaveScreenBitmap);
    reg(d, 101, "INQUIRE", &Inquire);
    reg(d, 102, "SETCURSOR", &DisplaySetCursor);
    reg(d, 103, "MOVECURSOR", &DisplayMoveCursor);
    reg(d, 104, "CHECKCURSOR", &DisplayCheckCursor);
    reg(d, 500, "USERREPAINTDISABLE", &UserRepaintDisable);
}
void init() {
    objectsInit();
    textInit();
    colorsInit();
}
}  // namespace gdi
