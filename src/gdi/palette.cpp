// Logical palettes on a true-colour device: colours always resolve exactly, so realising a palette
// changes nothing on the screen. PALETTEINDEX lookups happen in pixelFromColor.
#include "gdi/palette.h"

#include <algorithm>

#include "common/win16_consts.h"
#include "gdi/gdi_internal.h"

namespace gdi {
using namespace win16;

namespace {

constexpr u16 kMaxEntries = 0x4000 - 1;      // what fits in a 64K LOGPALETTE

Palette* palPtr(HGDIOBJ16 h) { return as<Palette>(h, ObjType::Palette); }
u32 rgbOf(u32 entry) { return entry & 0x00FFFFFF; }

// The palette a 256-colour display would show: 20 system colours at both ends, a colour cube between.
u32 systemEntry(int i) {
    static const u32 low[10] = {0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xC0C0C0, 0xC0DCC0, 0xF0CAA6};
    static const u32 high[10] = {0xF0FBFF, 0xA4A0A0, 0x808080, 0x0000FF, 0x00FF00, 0x00FFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF};
    if (i < 10) return low[i];
    if (i >= 246) return high[i - 246];
    i -= 10;
    if (i < 216) { u32 r = u32(i / 36), g = u32(i / 6 % 6), b = u32(i % 6); return r * 51 | g * 51 << 8 | b * 51 << 16; }
    u32 v = u32(i - 216) * 12 + 8;
    return v | v << 8 | v << 16;
}

u16 CreatePalette(FarPtr p) {
    if (!mem::valid(p, 4)) return 0;
    u16 version = mem::rd16(p), n = mem::rd16(p + 2);
    if (version != 0x0300 || n == 0 || n > kMaxEntries || !mem::valid(p + 4, u32(n) * 4)) return 0;
    auto o = std::make_unique<Palette>();
    o->entries.resize(n);
    std::memcpy(o->entries.data(), mem::ptr(p + 4, u32(n) * 4), size_t(n) * 4);
    return addObj(std::move(o));
}

u16 GetPaletteEntries(u16 hpal, u16 start, u16 count, FarPtr out) {
    Palette* p = palPtr(hpal);
    if (!p) return 0;
    if (!out) return u16(p->entries.size());
    if (start >= p->entries.size()) return 0;
    u32 n = std::min<u32>(count, u32(p->entries.size()) - start);
    if (!n || !mem::valid(out, n * 4, true)) return 0;
    std::memcpy(mem::ptr(out, n * 4), &p->entries[start], n * 4);
    return u16(n);
}

u16 SetPaletteEntries(u16 hpal, u16 start, u16 count, FarPtr in) {
    Palette* p = palPtr(hpal);
    if (!p || p->stock || start >= p->entries.size()) return 0;
    u32 n = std::min<u32>(count, u32(p->entries.size()) - start);
    if (!n || !mem::valid(in, n * 4)) return 0;
    std::memcpy(&p->entries[start], mem::ptr(in, n * 4), n * 4);
    return u16(n);
}

void AnimatePalette(u16 hpal, u16 start, u16 count, FarPtr in) {
    Palette* p = palPtr(hpal);
    if (!p || p->stock || start >= p->entries.size()) return;
    u32 n = std::min<u32>(count, u32(p->entries.size()) - start);
    if (!n || !mem::valid(in, n * 4)) return;
    std::vector<u32> e(n);
    std::memcpy(e.data(), mem::ptr(in, n * 4), size_t(n) * 4);
    for (u32 i = 0; i < n; i++)              // only entries created for animation may change
        if (p->entries[start + i] >> 24 & PC_RESERVED) p->entries[start + i] = e[i];
}

u16 ResizePalette(u16 hpal, u16 count) {
    Palette* p = palPtr(hpal);
    if (!p || p->stock || !count || count > kMaxEntries) return 0;
    p->entries.resize(count, 0);
    return 1;
}

u16 GetNearestPaletteIndex(u16 hpal, u32 color) {
    Palette* p = palPtr(hpal);
    if (!p || p->entries.empty()) return 0;
    if ((color >> 24) == 1) return std::min<u16>(u16(color), u16(p->entries.size() - 1));   // PALETTEINDEX
    int best = 0;
    s64 bestDist = INT64_MAX;
    for (size_t i = 0; i < p->entries.size() && bestDist; i++) {
        s64 d = 0;
        for (int sh = 0; sh < 24; sh += 8) { int v = int(rgbOf(p->entries[i]) >> sh & 255) - int(color >> sh & 255); d += v * v; }
        if (d < bestDist) { bestDist = d; best = int(i); }
    }
    return u16(best);
}

u16 GetSystemPaletteEntries(u16 hdc, u16 start, u16 count, FarPtr out) {
    if (!dcPtr(hdc) || start >= 256) return 0;
    if (!out) return 256;
    u32 n = std::min<u32>(count, 256u - start);
    if (!n || !mem::valid(out, n * 4, true)) return 0;
    for (u32 i = 0; i < n; i++) mem::wr32(out + int(i * 4), systemEntry(int(start + i)));
    return u16(n);
}
u16 GetSystemPaletteUse(u16) { return SYSPAL_STATIC; }
u16 SetSystemPaletteUse(u16, u16) { return SYSPAL_STATIC; }

u16 GdiSelectPalette(u16 hdc, u16 hpal, u16 background) { return selectPalette(hdc, hpal, background != 0); }
u32 GdiRealizePalette(u16 hdc) { return realizePalette(hdc); }
void RealizeDefaultPalette(u16) {}
s16 UpdateColors(u16 hdc) { return dcPtr(hdc) ? 1 : 0; }
u16 IsDCCurrentPalette(u16 hdc) { return dcPtr(hdc) ? 1 : 0; }

}  // namespace

HGDIOBJ16 selectPalette(HDC16 hdc, HGDIOBJ16 h, bool) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !palPtr(h)) return 0;
    HGDIOBJ16 old = dc->s.palette ? dc->s.palette : stock(DEFAULT_PALETTE);
    dc->s.palette = h;
    if (isMeta(*dc)) metaRecordObject(*dc, h);
    return old;
}
u16 realizePalette(HDC16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (dc && isMeta(*dc)) metaRecord(*dc, META_REALIZEPALETTE, {});
    return 0;
}

void registerPaletteApi(api::ModuleDef& m) {
    m.fn(360, "CREATEPALETTE", &CreatePalette);
    m.fn(361, "GDISELECTPALETTE", &GdiSelectPalette);
    m.fn(362, "GDIREALIZEPALETTE", &GdiRealizePalette);
    m.fn(363, "GETPALETTEENTRIES", &GetPaletteEntries);
    m.fn(364, "SETPALETTEENTRIES", &SetPaletteEntries);
    m.fn(365, "REALIZEDEFAULTPALETTE", &RealizeDefaultPalette);
    m.fn(366, "UPDATECOLORS", &UpdateColors);
    m.fn(367, "ANIMATEPALETTE", &AnimatePalette);
    m.fn(368, "RESIZEPALETTE", &ResizePalette);
    m.fn(370, "GETNEARESTPALETTEINDEX", &GetNearestPaletteIndex);
    m.fn(373, "SETSYSTEMPALETTEUSE", &SetSystemPaletteUse);
    m.fn(374, "GETSYSTEMPALETTEUSE", &GetSystemPaletteUse);
    m.fn(375, "GETSYSTEMPALETTEENTRIES", &GetSystemPaletteEntries);
    m.fn(412, "ISDCCURRENTPALETTE", &IsDCCurrentPalette);
}

}  // namespace gdi
