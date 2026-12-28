// Device contexts: canvases, mapping modes, attributes, clipping, save/restore, capabilities.
#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "gdi/print.h"
#include "gdi/raster_internal.h"
#include "kernel/compat.h"

namespace gdi {
using namespace win16;

namespace {

// Rarely used per-DC data that does not belong into the shared Dc structure.
struct DcExtra {
    u16 visRgn = 0, clipRgn = 0;             // handles given out by InquireVisRgn / GetClipRgn
    std::vector<Region> visStack;
    bool boundsOn = false; Rect bounds;      // SetBoundsRect accumulation, device units
    FarPtr hook; u32 hookData = 0;
};
std::unordered_map<HDC16, DcExtra> g_extra;
int g_boundsUsers = 0;

// Surfaces locked by canvases of this thread. A nested canvas on the same surface must not lock again.
thread_local std::vector<std::mutex*> t_held;

constexpr int kDevMax = 1 << 22;             // keeps later products inside 64 bits
int mulDiv(s64 a, s64 b, s64 c) {
    if (!c) return 0;
    s64 n = a * b;
    if (c < 0) { c = -c; n = -n; }
    s64 q = n >= 0 ? (n + c / 2) / c : -((-n + c / 2) / c);
    return int(std::clamp<s64>(q, -kDevMax, kDevMax));
}

struct Metrics { int w, h; };
Metrics deviceSize(const Dc& dc) {
    if (dc.kind == DcKind::Printer || (dc.kind == DcKind::Info && dc.dpiX != 96)) return {dc.devW, dc.devH};
    int w = 0, h = 0;
    platform().screenSize(w, h);
    return {w, h};
}

void applyMapMode(Dc& dc, int mode) {
    DcState& s = dc.s;
    int perInch = 0;
    switch (mode) {
    case MM_TEXT:
        s.winExtX = s.winExtY = s.vpExtX = s.vpExtY = 1;
        break;
    case MM_LOMETRIC: case MM_ISOTROPIC: perInch = 254; break;
    case MM_HIMETRIC: perInch = 2540; break;
    case MM_LOENGLISH: perInch = 100; break;
    case MM_HIENGLISH: perInch = 1000; break;
    case MM_TWIPS: perInch = 1440; break;
    default: break;                          // MM_ANISOTROPIC keeps the current extents
    }
    if (perInch) {
        // Extents close to the device size whose ratio is exact, and which fit into 16 bits.
        Metrics d = deviceSize(dc);
        int kx = std::clamp(d.w / dc.dpiX, 1, 32767 / std::max(perInch, dc.dpiX));
        int ky = std::clamp(d.h / dc.dpiY, 1, 32767 / std::max(perInch, dc.dpiY));
        s.winExtX = perInch * kx; s.vpExtX = dc.dpiX * kx;
        s.winExtY = perInch * ky; s.vpExtY = -dc.dpiY * ky;
    }
    s.mapMode = u16(mode);
}
// MM_ISOTROPIC: shrink one viewport extent so that a logical unit is equally long on both axes.
void fixIsotropic(Dc& dc) {
    DcState& s = dc.s;
    if (s.mapMode != MM_ISOTROPIC) return;
    double ux = std::abs(double(s.vpExtX) / dc.dpiX / s.winExtX), uy = std::abs(double(s.vpExtY) / dc.dpiY / s.winExtY);
    if (ux > uy) {
        int v = std::max(1, int(std::lround(uy * dc.dpiX * std::abs(s.winExtX))));
        s.vpExtX = s.vpExtX < 0 ? -v : v;
    } else if (uy > ux) {
        int v = std::max(1, int(std::lround(ux * dc.dpiY * std::abs(s.winExtY))));
        s.vpExtY = s.vpExtY < 0 ? -v : v;
    }
}
bool scalable(const Dc& dc) { return dc.s.mapMode == MM_ISOTROPIC || dc.s.mapMode == MM_ANISOTROPIC; }

}  // namespace

// ---- the whole screen ----------------------------------------------------------------------------
static std::shared_ptr<Surface> (*g_screenPicture)(bool current) = nullptr;
static void (*g_screenDrawn)(Rect r) = nullptr;
void setScreenPicture(std::shared_ptr<Surface> (*picture)(bool current), void (*drawn)(Rect r)) {
    g_screenPicture = picture;
    g_screenDrawn = drawn;
}
// From CreateDC("DISPLAY"). The DCs that USER makes have no owner.
static bool isDisplayDC(const Dc& dc) { return dc.kind == DcKind::Window && !dc.hwnd && dc.owner; }
void freshenScreen(Dc& dc) {
    // The other kind is GetDC(0), which USER binds without wanting to know what is drawn.
    const bool desktop = dc.kind == DcKind::Window && dc.surface && !dc.onDirty && !dc.vis.empty();
    if (g_screenPicture && (desktop || isDisplayDC(dc))) dc.surface = g_screenPicture(true);
}

// ---- canvas --------------------------------------------------------------------------------------
Canvas::Canvas(Dc& dc) : dc_(dc) {
    switch (dc.kind) {
    case DcKind::Memory: {
        Bitmap* b = bitmapPtr(dc.s.bitmap);
        if (!b || b->px.empty()) return;
        touchBitmap(*b);
        px = b->px.data();
        scale = b->scale;
        pw = stride = b->w * scale;
        ph = b->h * scale;
        mono = b->mono;
        break;
    }
    case DcKind::Window: {
        // What is drawn goes to the windows as a rectangle, so its surroundings have to be right.
        if (t_held.empty() && isDisplayDC(dc)) freshenScreen(dc);
        Surface* s = dc.surface.get();
        if (!s) return;
        if (std::find(t_held.begin(), t_held.end(), &s->mu) == t_held.end()) lock_ = std::unique_lock<std::mutex>(s->mu);
        t_held.push_back(&s->mu);
        if (s->px.empty()) return;
        px = s->px.data();
        scale = s->scale;
        pw = stride = s->pw();
        ph = s->ph();
        orgX = dc.orgX;
        orgY = dc.orgY;
        seeThrough = s->seeThrough;
        break;
    }
    case DcKind::Printer:
        if (!printerCanvas(dc, *this, lock_)) { px = nullptr; return; }
        break;
    default: return;
    }
    Rect whole{-orgX, -orgY, pw / scale - orgX, ph / scale - orgY};
    clip = clipOf(dc).intersect(Region(whole));
}
Canvas::~Canvas() {
    if (dc_.kind == DcKind::Window && dc_.surface) {
        auto it = std::find(t_held.rbegin(), t_held.rend(), &dc_.surface->mu);
        if (it != t_held.rend()) t_held.erase(std::next(it).base());
    }
    if (lock_.owns_lock()) lock_.unlock();
    if (!px || dirty.empty()) return;
    Rect d = dirty.intersect(clip.bounds());
    if (d.empty()) return;
    if (dc_.kind == DcKind::Window) drawnOver(dc_.hwnd, d);
    if (g_boundsUsers) {
        auto it = g_extra.find(dc_.h);
        if (it != g_extra.end() && it->second.boundsOn) it->second.bounds = it->second.bounds.unite(d);
    }
    if (!dc_.onDirty) return;
    Rect r = d.offset(orgX, orgY);
    if (dc_.layerDepth > 0) dc_.pendingDirty = dc_.pendingDirty.unite(r);
    else dc_.onDirty(r);
}

Rect boundsOf(const Dc& dc) {
    if (dc.kind == DcKind::Memory) {
        const Bitmap* b = bitmapPtr(dc.s.bitmap);
        return b ? Rect{0, 0, b->w, b->h} : Rect{};
    }
    if (dc.kind == DcKind::Window && dc.surface)
        return {-dc.orgX, -dc.orgY, dc.surface->w - dc.orgX, dc.surface->h - dc.orgY};
    return {0, 0, dc.devW, dc.devH};
}
Region clipOf(const Dc& dc) {
    const Region base = dc.kind == DcKind::Printer && dc.vis.empty() ? Region(Rect{0, 0, dc.devW, dc.devH}) : dc.vis;
    return dc.s.clip ? base.intersect(*dc.s.clip) : base;
}
bool isMonoDc(const Dc& dc) {
    if (dc.kind != DcKind::Memory) return false;
    const Bitmap* b = bitmapPtr(dc.s.bitmap);
    return b && b->mono;
}
int compatScale(const Dc* dc) {
    if (dc) {
        if (dc->kind == DcKind::Printer) return 1;
        if (dc->kind == DcKind::Window && dc->surface) return dc->surface->scale;
        if (dc->kind == DcKind::Memory) if (Bitmap* b = bitmapPtr(dc->s.bitmap); b && !b->mono) return b->scale;
        if (dc->dpiX != 96) return 1;        // printer information contexts and memory DCs made from them
    }
    return std::clamp(platform().scale(), 1, 4);
}
void selectedBitmapChanged(Dc& dc) {
    if (dc.kind != DcKind::Memory) return;
    Rect r = boundsOf(dc);
    dc.devW = r.right;
    dc.devH = r.bottom;
    dc.vis = Region(r);
}
void dcForget(HDC16 h) {
    auto it = g_extra.find(h);
    if (it == g_extra.end()) return;
    DcExtra x = std::move(it->second);
    g_extra.erase(it);
    if (x.boundsOn) g_boundsUsers--;
    if (x.visRgn) eraseObj(x.visRgn);
    if (x.clipRgn) eraseObj(x.clipRgn);
}

// ---- coordinates ---------------------------------------------------------------------------------
Point lpToDp(const Dc& dc, Point p) {
    const DcState& s = dc.s;
    return {mulDiv(s64(p.x) - s.winOrg.x, s.vpExtX, s.winExtX) + s.vpOrg.x, mulDiv(s64(p.y) - s.winOrg.y, s.vpExtY, s.winExtY) + s.vpOrg.y};
}
Point dpToLp(const Dc& dc, Point p) {
    const DcState& s = dc.s;
    return {mulDiv(s64(p.x) - s.vpOrg.x, s.winExtX, s.vpExtX) + s.winOrg.x, mulDiv(s64(p.y) - s.vpOrg.y, s.winExtY, s.vpExtY) + s.winOrg.y};
}
Rect lpToDp(const Dc& dc, const Rect& r) {
    Point a = lpToDp(dc, Point{r.left, r.top}), b = lpToDp(dc, Point{r.right, r.bottom});
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
}
int scaleX(const Dc& dc, int v) { return mulDiv(v, dc.s.vpExtX, dc.s.winExtX); }
int scaleY(const Dc& dc, int v) { return mulDiv(v, dc.s.vpExtY, dc.s.winExtY); }
int unscaleX(const Dc& dc, int v) { return mulDiv(v, dc.s.winExtX, dc.s.vpExtX); }
int unscaleY(const Dc& dc, int v) { return mulDiv(v, dc.s.winExtY, dc.s.vpExtY); }

// ---- colours -------------------------------------------------------------------------------------
static u32 resolveColor(const Dc& dc, u32 cr) {
    bool byIndex = (cr >> 24) == 1 || (cr >> 16) == 0x10FF;
    if (byIndex) {
        const Palette* p = as<Palette>(dc.s.palette, ObjType::Palette);
        size_t i = cr & 0xFFFF;
        cr = p && !p->entries.empty() ? p->entries[i < p->entries.size() ? i : 0] : 0;
    }
    return cr & 0xFFFFFF;
}
u32 pixelFromColor(const Dc& dc, u32 colorref) {
    u32 cr = resolveColor(dc, colorref);
    u32 r = cr & 0xFF, g = cr >> 8 & 0xFF, b = cr >> 16;
    if (isMonoDc(dc)) return r * 30 + g * 59 + b * 11 >= 12800 ? 0xFFFFFFFFu : 0xFF000000u;
    return 0xFF000000u | r << 16 | g << 8 | b;
}
u32 colorFromPixel(u32 px) { return (px >> 16 & 0xFF) | (px & 0xFF00) | (px & 0xFF) << 16; }

// ---- clip region ---------------------------------------------------------------------------------
static int effectiveClipType(const Dc& dc) {
    if (dc.s.clip && clipOf(dc).empty()) return NULLREGION;
    return clipType(dc.s.clip ? *dc.s.clip : dc.vis);
}
int selectClip(Dc& dc, const Region* r) {
    if (r) dc.s.clip = *r; else dc.s.clip.reset();
    return effectiveClipType(dc);
}

// ---- services for USER ---------------------------------------------------------------------------
HDC16 createWindowDC(HWND16 hwnd) {
    auto d = std::make_unique<Dc>();
    d->kind = DcKind::Window;
    d->hwnd = hwnd;
    setDefaults(d->s, false);
    HDC16 h = addObj(std::move(d));
    setObjectOwner(h, 0);                    // USER decides about its lifetime
    return h;
}
void bindWindowDC(HDC16 hdc, std::shared_ptr<Surface> s, int originX, int originY, int w, int h, const Region& visRgn,
                  std::function<void(Rect)> onDirty) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    dc->surface = std::move(s);
    dc->orgX = originX;
    dc->orgY = originY;
    dc->devW = w;
    dc->devH = h;
    dc->vis = visRgn;
    dc->onDirty = std::move(onDirty);
}
void unbindWindowDC(HDC16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    if (dc->onDirty && !dc->pendingDirty.empty()) dc->onDirty(dc->pendingDirty);
    dc->pendingDirty = {};
    dc->layerDepth = 0;
    dc->surface.reset();
    dc->onDirty = nullptr;
    dc->vis = {};
}
void resetDC(HDC16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    dc->saved.clear();
    HGDIOBJ16 bm = dc->s.bitmap;
    dc->s = DcState{};
    setDefaults(dc->s, dc->kind == DcKind::Memory);
    if (dc->kind == DcKind::Memory && bm) dc->s.bitmap = bm;
    dcForget(hdc);
}
void deleteDC(HDC16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return;
    if (dc->kind == DcKind::Window) unbindWindowDC(hdc);
    eraseObj(hdc);
}
HWND16 windowFromDC(HDC16 hdc) { Dc* dc = dcPtr(hdc); return dc ? dc->hwnd : HWND16(0); }
void setVisRgn(HDC16 hdc, const Region& r) { if (Dc* dc = dcPtr(hdc)) dc->vis = r; }
Region dcClip(HDC16 hdc) { Dc* dc = dcPtr(hdc); return dc ? clipOf(*dc) : Region(); }
Point dcOrigin(HDC16 hdc) { Dc* dc = dcPtr(hdc); return dc ? Point{dc->orgX, dc->orgY} : Point{}; }
void saveLayer(HDC16 hdc) { if (Dc* dc = dcPtr(hdc)) dc->layerDepth++; }
void restoreLayer(HDC16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc || dc->layerDepth <= 0 || --dc->layerDepth) return;
    Rect r = dc->pendingDirty;
    dc->pendingDirty = {};
    if (!r.empty() && dc->onDirty) dc->onDirty(r);
}

u32 setTextColor(HDC16 hdc, u32 c) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0xFFFFFFFFu;
    if (isMeta(*dc)) metaRecord(*dc, META_SETTEXTCOLOR, {lo16(c), hi16(c)});
    return std::exchange(dc->s.textColor, c);
}
u32 setBkColor(HDC16 hdc, u32 c) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0xFFFFFFFFu;
    if (isMeta(*dc)) metaRecord(*dc, META_SETBKCOLOR, {lo16(c), hi16(c)});
    // Setting white where it is white already is a choice. White after another colour is mostly the old value again,
    // which SetBkColor has returned.
    if (c == DcState{}.bkColor && dc->s.bkColor == c) dc->s.whiteChosen = true;
    return std::exchange(dc->s.bkColor, c);
}
int setBkMode(HDC16 hdc, int mode) {
    Dc* dc = dcPtr(hdc);
    if (!dc || mode < 1 || mode > 2) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SETBKMODE, {u16(mode)});
    return std::exchange(dc->s.bkMode, u16(mode));
}

s16 saveDC(HDC16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SAVEDC, {});
    dc->saved.push_back(dc->s);
    return s16(dc->saved.size());
}
bool restoreDC(HDC16 hdc, s16 level) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return false;
    int n = level < 0 ? int(dc->saved.size()) + level + 1 : level;
    if (n < 1 || n > int(dc->saved.size())) return false;
    if (isMeta(*dc)) metaRecord(*dc, META_RESTOREDC, {u16(level)});
    HGDIOBJ16 old = dc->s.bitmap;
    dc->s = std::move(dc->saved[size_t(n) - 1]);
    dc->saved.resize(size_t(n) - 1);
    if (dc->kind == DcKind::Memory && dc->s.bitmap != old) {
        if (Bitmap* b = bitmapPtr(old); b && b->dc == hdc) b->dc = 0;
        Bitmap* b = bitmapPtr(dc->s.bitmap);
        if (!b || (b->dc && b->dc != hdc)) dc->s.bitmap = defaultBitmap();
        else if (!b->stock) b->dc = hdc;
        selectedBitmapChanged(*dc);
    }
    return true;
}

namespace {
// ---- exports: creation ---------------------------------------------------------------------------
u16 createDisplayDC(DcKind kind) {
    auto d = std::make_unique<Dc>();
    d->kind = kind;
    platform().screenSize(d->devW, d->devH);
    d->vis = Region(Rect{0, 0, d->devW, d->devH});
    if (kind == DcKind::Window && g_screenPicture) {
        d->surface = g_screenPicture(false);
        d->onDirty = g_screenDrawn;
    }
    setDefaults(d->s, false);
    return addObj(std::move(d));
}
u16 createDeviceDC(FarPtr driver, FarPtr devmode, bool info) {
    if (!mem::valid(driver)) return 0;
    std::string name = mem::str(driver, 260);
    if (text::icmp(name, "DISPLAY") == 0) return createDisplayDC(info ? DcKind::Info : DcKind::Window);
    std::unique_ptr<Dc> d = createPrinterDC(info, devmode);
    if (!d) return 0;
    if (!d->s.pen) setDefaults(d->s, false);
    if (d->vis.empty()) d->vis = Region(Rect{0, 0, d->devW, d->devH});
    return addObj(std::move(d));
}
u16 CreateDC(FarPtr driver, FarPtr, FarPtr, FarPtr devmode) { return createDeviceDC(driver, devmode, false); }
u16 CreateIC(FarPtr driver, FarPtr, FarPtr, FarPtr devmode) { return createDeviceDC(driver, devmode, true); }
u16 CreateCompatibleDC(u16 hdc) {
    Dc* src = dcPtr(hdc);
    if (hdc && !src) return 0;
    auto d = std::make_unique<Dc>();
    d->kind = DcKind::Memory;
    if (src) { d->dpiX = src->dpiX; d->dpiY = src->dpiY; }
    setDefaults(d->s, true);
    selectedBitmapChanged(*d);
    return addObj(std::move(d));
}
u16 DeleteDC(u16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (dc->kind == DcKind::Window && !dc->owner) return 1;   // from GetDC: stays with USER until ReleaseDC
    deleteDC(hdc);
    return 1;
}
s16 SaveDC(u16 hdc) { return saveDC(hdc); }
u16 RestoreDC(u16 hdc, s16 level) { return restoreDC(hdc, level); }

// ---- exports: attributes -------------------------------------------------------------------------
u32 SetBkColor(u16 hdc, u32 c) { return setBkColor(hdc, c); }
u32 SetTextColor(u16 hdc, u32 c) { return setTextColor(hdc, c); }
s16 SetBkMode(u16 hdc, s16 mode) { return s16(setBkMode(hdc, mode)); }
u32 GetBkColor(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? dc->s.bkColor : 0; }
u32 GetTextColor(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? dc->s.textColor : 0; }
s16 GetBkMode(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? s16(dc->s.bkMode) : s16(0); }

s16 setAttr(u16 hdc, u16 DcState::* field, s16 v, int lo, int hi, u16 metaFunc) {
    Dc* dc = dcPtr(hdc);
    if (!dc || v < lo || v > hi) return 0;
    if (isMeta(*dc)) metaRecord(*dc, metaFunc, {u16(v)});
    return s16(std::exchange(dc->s.*field, u16(v)));
}
s16 getAttr(u16 hdc, u16 DcState::* field) { Dc* dc = dcPtr(hdc); return dc ? s16(dc->s.*field) : s16(0); }
s16 SetROP2(u16 hdc, s16 v) { return setAttr(hdc, &DcState::rop2, v, 1, 16, META_SETROP2); }
s16 GetROP2(u16 hdc) { return getAttr(hdc, &DcState::rop2); }
s16 SetPolyFillMode(u16 hdc, s16 v) { return setAttr(hdc, &DcState::polyFill, v, 1, 2, META_SETPOLYFILLMODE); }
s16 GetPolyFillMode(u16 hdc) { return getAttr(hdc, &DcState::polyFill); }
s16 SetStretchBltMode(u16 hdc, s16 v) { return setAttr(hdc, &DcState::stretchMode, v, 1, 4, META_SETSTRETCHBLTMODE); }
s16 GetStretchBltMode(u16 hdc) { return getAttr(hdc, &DcState::stretchMode); }
s16 GetMapMode(u16 hdc) { return getAttr(hdc, &DcState::mapMode); }
s16 SetRelAbs(u16 hdc, s16 v) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SETRELABS, {u16(v)});
    return ABSOLUTE;                         // relative coordinates never got implemented in Windows either
}
s16 GetRelAbs(u16 hdc) { return dcPtr(hdc) ? s16(ABSOLUTE) : s16(0); }

s16 SetMapMode(u16 hdc, s16 mode) {
    Dc* dc = dcPtr(hdc);
    if (!dc || mode < MM_TEXT || mode > MM_ANISOTROPIC) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_SETMAPMODE, {u16(mode)});
    s16 old = s16(dc->s.mapMode);
    applyMapMode(*dc, mode);
    return old;
}

// Origins and extents. Each has a packed and an "Ex" flavour; the core returns the previous value.
enum class Var { WinOrg, VpOrg, WinExt, VpExt };
Point readVar(const Dc& dc, Var v) {
    switch (v) {
    case Var::WinOrg: return dc.s.winOrg;
    case Var::VpOrg: return dc.s.vpOrg;
    case Var::WinExt: return {dc.s.winExtX, dc.s.winExtY};
    default: return {dc.s.vpExtX, dc.s.vpExtY};
    }
}
bool putPoint(FarPtr out, Point p) {
    if (!out) return true;
    if (!mem::valid(out, 4, true)) return false;
    mem::wr32(out, packXY(p.x, p.y));
    return true;
}
bool writeVar(u16 hdc, Var v, int x, int y, Point& old, bool relative = false) {
    static const u16 funcs[4] = {META_SETWINDOWORG, META_SETVIEWPORTORG, META_SETWINDOWEXT, META_SETVIEWPORTEXT};
    Dc* dc = dcPtr(hdc);
    if (!dc) return false;
    if (isMeta(*dc)) {
        u16 f = !relative ? funcs[int(v)] : v == Var::WinOrg ? META_OFFSETWINDOWORG : META_OFFSETVIEWPORTORG;
        metaRecord(*dc, f, {u16(y), u16(x)});
    }
    old = readVar(*dc, v);
    if (relative) { x += old.x; y += old.y; }
    switch (v) {
    case Var::WinOrg: dc->s.winOrg = {x, y}; break;
    case Var::VpOrg: dc->s.vpOrg = {x, y}; break;
    case Var::WinExt:
        if (!scalable(*dc)) break;           // ignored in the fixed modes
        if (!x || !y) return false;
        dc->s.winExtX = x;
        dc->s.winExtY = y;
        fixIsotropic(*dc);
        break;
    case Var::VpExt:
        if (!scalable(*dc)) break;
        if (!x || !y) return false;
        dc->s.vpExtX = x;
        dc->s.vpExtY = y;
        fixIsotropic(*dc);
        break;
    }
    return true;
}
bool scaleVar(u16 hdc, Var v, int xn, int xd, int yn, int yd, Point& old) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return false;
    if (isMeta(*dc)) metaRecord(*dc, v == Var::WinExt ? META_SCALEWINDOWEXT : META_SCALEVIEWPORTEXT, {u16(yd), u16(yn), u16(xd), u16(xn)});
    old = readVar(*dc, v);
    if (!scalable(*dc)) return true;
    if (!xn || !xd || !yn || !yd) return false;
    int x = int(s64(old.x) * xn / xd), y = int(s64(old.y) * yn / yd);
    if (!x) x = 1;
    if (!y) y = 1;
    (v == Var::WinExt ? dc->s.winExtX : dc->s.vpExtX) = x;
    (v == Var::WinExt ? dc->s.winExtY : dc->s.vpExtY) = y;
    fixIsotropic(*dc);
    return true;
}
template <Var V, bool Rel> u32 SetVar(u16 hdc, s16 x, s16 y) {
    Point old;
    return writeVar(hdc, V, x, y, old, Rel) ? packXY(old.x, old.y) : 0;
}
template <Var V, bool Rel> u16 SetVarEx(u16 hdc, s16 x, s16 y, FarPtr out) {
    Point old;
    return writeVar(hdc, V, x, y, old, Rel) && putPoint(out, old);
}
template <Var V> u32 GetVar(u16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    Point p = readVar(*dc, V);
    return packXY(p.x, p.y);
}
template <Var V> u16 GetVarEx(u16 hdc, FarPtr out) { Dc* dc = dcPtr(hdc); return dc && out && putPoint(out, readVar(*dc, V)); }
template <Var V> u32 ScaleVar(u16 hdc, s16 xn, s16 xd, s16 yn, s16 yd) {
    Point old;
    return scaleVar(hdc, V, xn, xd, yn, yd, old) ? packXY(old.x, old.y) : 0;
}
template <Var V> u16 ScaleVarEx(u16 hdc, s16 xn, s16 xd, s16 yn, s16 yd, FarPtr out) {
    Point old;
    return scaleVar(hdc, V, xn, xd, yn, yd, old) && putPoint(out, old);
}

u32 moveTo(u16 hdc, int x, int y, bool& ok) {
    Dc* dc = dcPtr(hdc);
    ok = dc != nullptr;
    if (!dc) return 0;
    if (isMeta(*dc)) metaRecord(*dc, META_MOVETO, {u16(y), u16(x)});
    Point old = std::exchange(dc->s.cur, Point{x, y});
    return packXY(old.x, old.y);
}
u32 MoveTo(u16 hdc, s16 x, s16 y) { bool ok; return moveTo(hdc, x, y, ok); }
u16 MoveToEx(u16 hdc, s16 x, s16 y, FarPtr out) {
    bool ok;
    u32 old = moveTo(hdc, x, y, ok);
    if (ok && out) { if (!mem::valid(out, 4, true)) return 0; mem::wr32(out, old); }
    return ok;
}
u32 GetCurrentPosition(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? packXY(dc->s.cur.x, dc->s.cur.y) : 0; }
u16 GetCurrentPositionEx(u16 hdc, FarPtr out) { Dc* dc = dcPtr(hdc); return dc && out && putPoint(out, dc->s.cur); }

u32 SetBrushOrg(u16 hdc, s16 x, s16 y) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    Point old = std::exchange(dc->s.brushOrg, Point{x, y});
    return packXY(old.x, old.y);
}
u32 GetBrushOrg(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? packXY(dc->s.brushOrg.x, dc->s.brushOrg.y) : 0; }
u16 GetBrushOrgEx(u16 hdc, FarPtr out) { Dc* dc = dcPtr(hdc); return dc && out && putPoint(out, dc->s.brushOrg); }

// Screen position of device (0,0). USER knows where windows are; ask it through its public API so that
// GDI does not depend on USER's internals.
u32 GetDCOrg(u16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc || dc->kind != DcKind::Window || !dc->hwnd) return 0;
    FarPtr toScreen = api::lookup("USER", "CLIENTTOSCREEN"), winRect = api::lookup("USER", "GETWINDOWRECT"),
           cliRect = api::lookup("USER", "GETCLIENTRECT");
    if (!toScreen || !winRect || !cliRect) return packXY(dc->orgX, dc->orgY);
    u16 hwnd = dc->hwnd;
    int w = dc->devW, h = dc->devH;
    api::Scratch buf(8u);
    api::callFar(winRect, api::Args().w(hwnd).p(buf));
    Rect outer = mem::rdRect(buf);
    api::callFar(cliRect, api::Args().w(hwnd).p(buf));
    Rect client = mem::rdRect(buf);
    if (w == outer.w() && h == outer.h() && (client.w() != w || client.h() != h)) return packXY(outer.left, outer.top);
    mem::wr32(buf, 0);
    api::callFar(toScreen, api::Args().w(hwnd).p(buf));
    Point p = mem::rdPoint(buf);
    return packXY(p.x, p.y);
}
u32 SetDCOrg(u16 hdc, s16, s16) { return GetDCOrg(hdc); }   // origins always follow the window here

u16 convertPoints(u16 hdc, FarPtr pts, s16 n, bool toDevice) {
    Dc* dc = dcPtr(hdc);
    if (!dc || n < 0) return 0;
    if (!n) return 1;
    u32 got = 0;
    if (!guestBytes(pts, u32(n) * 4, got) || got < u32(n) * 4) return 0;
    u8* p = mem::hugePtr(pts, u32(n) * 4);
    for (int i = 0; i < n; i++, p += 4) {
        s16 v[2];
        std::memcpy(v, p, 4);
        Point q = toDevice ? lpToDp(*dc, Point{v[0], v[1]}) : dpToLp(*dc, Point{v[0], v[1]});
        u32 out = packXY(q.x, q.y);
        std::memcpy(p, &out, 4);
    }
    return 1;
}
u16 LPtoDP(u16 hdc, FarPtr pts, s16 n) { return convertPoints(hdc, pts, n, true); }
u16 DPtoLP(u16 hdc, FarPtr pts, s16 n) { return convertPoints(hdc, pts, n, false); }

// ---- exports: clipping ---------------------------------------------------------------------------
s16 SelectClipRgn(u16 hdc, u16 hrgn) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return ERROR;
    if (!hrgn) {
        if (isMeta(*dc)) metaRecord(*dc, META_SELECTCLIPREGION, {0});
        return s16(selectClip(*dc, nullptr));
    }
    Region r;
    if (!getRegion(hrgn, r)) return ERROR;
    if (isMeta(*dc)) {
        // Recorded as its bounding box: regions themselves have no device independent representation.
        Rect b = r.bounds();
        metaRecord(*dc, META_SELECTCLIPREGION, {0});
        metaRecord(*dc, META_INTERSECTCLIPRECT, {u16(b.bottom), u16(b.right), u16(b.top), u16(b.left)});
    }
    return s16(selectClip(*dc, &r));
}
const Rect kEverything{-kDevMax, -kDevMax, kDevMax, kDevMax};
s16 IntersectClipRect(u16 hdc, s16 l, s16 t, s16 r, s16 b) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return ERROR;
    if (isMeta(*dc)) metaRecord(*dc, META_INTERSECTCLIPRECT, {u16(b), u16(r), u16(t), u16(l)});
    Region q(lpToDp(*dc, Rect{l, t, r, b}));
    Region c = dc->s.clip ? dc->s.clip->intersect(q) : q;
    return s16(selectClip(*dc, &c));
}
s16 ExcludeClipRect(u16 hdc, s16 l, s16 t, s16 r, s16 b) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return ERROR;
    if (isMeta(*dc)) metaRecord(*dc, META_EXCLUDECLIPRECT, {u16(b), u16(r), u16(t), u16(l)});
    Region q(lpToDp(*dc, Rect{l, t, r, b}));
    Region c = (dc->s.clip ? *dc->s.clip : Region(kEverything)).subtract(q);
    return s16(selectClip(*dc, &c));
}
s16 OffsetClipRgn(u16 hdc, s16 x, s16 y) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return ERROR;
    if (isMeta(*dc)) metaRecord(*dc, META_OFFSETCLIPRGN, {u16(y), u16(x)});
    if (dc->s.clip) dc->s.clip->offset(scaleX(*dc, x), scaleY(*dc, y));
    return s16(effectiveClipType(*dc));
}
s16 GetClipBox(u16 hdc, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc || isMeta(*dc) || !mem::valid(out, 8, true)) return ERROR;
    Region r = clipOf(*dc);
    Rect b = r.bounds();
    Point p = dpToLp(*dc, Point{b.left, b.top}), q = dpToLp(*dc, Point{b.right, b.bottom});
    mem::wrRect(out, r.empty() ? Rect{} : Rect{p.x, p.y, q.x, q.y});
    return s16(clipType(r));
}
u16 PtVisible(u16 hdc, s16 x, s16 y) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    Point p = lpToDp(*dc, Point{x, y});
    return clipOf(*dc).contains(p.x, p.y);
}
u16 RectVisible(u16 hdc, FarPtr pr) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !mem::valid(pr, 8)) return 0;
    return clipOf(*dc).intersects(lpToDp(*dc, mem::rdRect(pr)));
}

// Visible region manipulation, exported for USER and a few shell replacements.
s16 changeVis(u16 hdc, const std::function<void(Dc&)>& f) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return ERROR;
    f(*dc);
    return s16(clipType(dc->vis));
}
s16 ExcludeVisRect(u16 hdc, s16 l, s16 t, s16 r, s16 b) {
    return changeVis(hdc, [&](Dc& d) { d.vis = d.vis.subtract(Region(lpToDp(d, Rect{l, t, r, b}))); });
}
s16 IntersectVisRect(u16 hdc, s16 l, s16 t, s16 r, s16 b) {
    return changeVis(hdc, [&](Dc& d) { d.vis = d.vis.intersect(Region(lpToDp(d, Rect{l, t, r, b}))); });
}
s16 OffsetVisRgn(u16 hdc, s16 x, s16 y) { return changeVis(hdc, [&](Dc& d) { d.vis.offset(x, y); }); }
s16 SelectVisRgn(u16 hdc, u16 hrgn) {
    Region r;
    if (!getRegion(hrgn, r)) return ERROR;
    return changeVis(hdc, [&](Dc& d) { d.vis = r; });
}
s16 SaveVisRgn(u16 hdc) { return changeVis(hdc, [&](Dc& d) { g_extra[d.h].visStack.push_back(d.vis); }); }
s16 RestoreVisRgn(u16 hdc) {
    return changeVis(hdc, [&](Dc& d) {
        auto it = g_extra.find(d.h);
        if (it == g_extra.end() || it->second.visStack.empty()) return;
        d.vis = std::move(it->second.visStack.back());
        it->second.visStack.pop_back();
    });
}
u16 liveRegion(u16& slot, const Region& r) {
    if (!setRegion(slot, r)) { slot = createRegion(r); setObjectOwner(slot, 0); }
    return slot;
}
u16 InquireVisRgn(u16 hdc) { Dc* dc = dcPtr(hdc); return dc ? liveRegion(g_extra[hdc].visRgn, dc->vis) : u16(0); }
u16 GetClipRgn(u16 hdc) {
    Dc* dc = dcPtr(hdc);
    return dc && dc->s.clip ? liveRegion(g_extra[hdc].clipRgn, *dc->s.clip) : u16(0);
}

u16 SetBoundsRect(u16 hdc, FarPtr pr, u16 flags) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    DcExtra& x = g_extra[hdc];
    u16 old = u16((x.boundsOn ? DCB_ENABLE : DCB_DISABLE) | (x.bounds.empty() ? DCB_RESET : DCB_SET));
    if (flags & DCB_RESET) x.bounds = {};
    if ((flags & DCB_ACCUMULATE) && mem::valid(pr, 8)) x.bounds = x.bounds.unite(lpToDp(*dc, mem::rdRect(pr)));
    if ((flags & DCB_ENABLE) && !x.boundsOn) { x.boundsOn = true; g_boundsUsers++; }
    if ((flags & DCB_DISABLE) && x.boundsOn) { x.boundsOn = false; g_boundsUsers--; }
    return old;
}
u16 GetBoundsRect(u16 hdc, FarPtr pr, u16 flags) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !mem::valid(pr, 8, true)) return 0;
    auto it = g_extra.find(hdc);
    Rect b = it == g_extra.end() ? Rect{} : it->second.bounds;
    Point p = dpToLp(*dc, Point{b.left, b.top}), q = dpToLp(*dc, Point{b.right, b.bottom});
    mem::wrRect(pr, {p.x, p.y, q.x, q.y});
    if ((flags & DCB_RESET) && it != g_extra.end()) it->second.bounds = {};
    return b.empty() ? DCB_RESET : DCB_SET;
}
u16 SetDCHook(u16 hdc, FarPtr proc, u32 data) {
    if (!dcPtr(hdc)) return 0;
    DcExtra& x = g_extra[hdc];
    x.hook = proc;
    x.hookData = data;
    return 1;
}
FarPtr GetDCHook(u16 hdc, FarPtr outData) {
    auto it = dcPtr(hdc) ? g_extra.find(hdc) : g_extra.end();
    if (it == g_extra.end()) return {};
    if (mem::valid(outData, 4, true)) mem::wr32(outData, it->second.hookData);
    return it->second.hook;
}

// ---- exports: capabilities -----------------------------------------------------------------------
s16 GetDeviceCaps(u16 hdc, s16 index) {
    Dc* dc = dcPtr(hdc);
    if (!dc || isMeta(*dc)) return 0;
    if (dc->kind == DcKind::Printer || (dc->kind == DcKind::Info && dc->dpiX != 96)) return s16(printerDeviceCaps(*dc, index));
    const Metrics d = deviceSize(*dc);
    switch (index) {
    case DRIVERVERSION: return 0x030A;
    case TECHNOLOGY: return DT_RASDISPLAY;
    case HORZSIZE: return s16(std::lround(d.w * 25.4 / dc->dpiX));
    case VERTSIZE: return s16(std::lround(d.h * 25.4 / dc->dpiY));
    case HORZRES: return s16(d.w);
    case VERTRES: return s16(d.h);
    case BITSPIXEL: return compat::has("depth-8") || compat::has("palette-device") ? 8 : 24;
    case PLANES: return 1;
    case NUMBRUSHES: case NUMPENS: return -1;
    // Documented as -1 for true colour, but programs compare it as a signed number ("more than 2?") and
    // would fall back to their monochrome artwork.
    case NUMCOLORS: return 2048;
    case NUMMARKERS: case NUMFONTS: return 0;
    case PDEVICESIZE: return 64;
    case CURVECAPS:
        return s16(CC_CIRCLES | CC_PIE | CC_CHORD | CC_ELLIPSES | CC_WIDE | CC_STYLED | CC_WIDESTYLED | CC_INTERIORS | CC_ROUNDRECT);
    case LINECAPS: return s16(LC_POLYLINE | LC_MARKER | LC_POLYMARKER | LC_WIDE | LC_STYLED | LC_WIDESTYLED | LC_INTERIORS);
    case POLYGONALCAPS:
        return s16(PC_POLYGON | PC_RECTANGLE | PC_WINDPOLYGON | PC_SCANLINE | PC_WIDE | PC_STYLED | PC_WIDESTYLED | PC_INTERIORS);
    case TEXTCAPS:
        return s16(TC_OP_CHARACTER | TC_OP_STROKE | TC_CP_STROKE | TC_CR_ANY | TC_CR_90 | TC_SF_X_YINDEP | TC_SA_CONTIN |
                   TC_EA_DOUBLE | TC_IA_ABLE | TC_UA_ABLE | TC_SO_ABLE | TC_RA_ABLE | TC_VA_ABLE);
    case CLIPCAPS: return CP_RECTANGLE;
    case RASTERCAPS:
        return s16(RC_BITBLT | RC_BITMAP64 | RC_GDI20_OUTPUT | RC_GDI20_STATE | RC_DI_BITMAP | RC_DIBTODEV | RC_BIGFONT |
                   RC_STRETCHBLT | RC_FLOODFILL | RC_STRETCHDIB | RC_OP_DX_OUTPUT |
                   (compat::has("palette-device") ? RC_PALETTE : 0));
    case SIZEPALETTE: return compat::has("palette-device") ? 256 : 0;
    case NUMRESERVED: return compat::has("palette-device") ? 20 : 0;
    case COLORRES: return compat::has("palette-device") ? 18 : 0;
    case ASPECTX: case ASPECTY: return 36;
    case ASPECTXY: return 51;
    case LOGPIXELSX: return s16(dc->dpiX);
    case LOGPIXELSY: return s16(dc->dpiY);
    default: return 0;
    }
}
u32 GetNearestColor(u16 hdc, u32 c) {
    Dc* dc = dcPtr(hdc);
    return dc ? colorFromPixel(pixelFromColor(*dc, c)) : 0xFFFFFFFFu;
}
}  // namespace

void registerDcApi(api::ModuleDef& m) {
    reg(m, 1, "SETBKCOLOR", &SetBkColor);
    reg(m, 2, "SETBKMODE", &SetBkMode);
    reg(m, 3, "SETMAPMODE", &SetMapMode);
    reg(m, 4, "SETROP2", &SetROP2);
    reg(m, 5, "SETRELABS", &SetRelAbs);
    reg(m, 6, "SETPOLYFILLMODE", &SetPolyFillMode);
    reg(m, 7, "SETSTRETCHBLTMODE", &SetStretchBltMode);
    reg(m, 9, "SETTEXTCOLOR", &SetTextColor);
    reg(m, 11, "SETWINDOWORG", &SetVar<Var::WinOrg, false>);
    reg(m, 12, "SETWINDOWEXT", &SetVar<Var::WinExt, false>);
    reg(m, 13, "SETVIEWPORTORG", &SetVar<Var::VpOrg, false>);
    reg(m, 14, "SETVIEWPORTEXT", &SetVar<Var::VpExt, false>);
    reg(m, 15, "OFFSETWINDOWORG", &SetVar<Var::WinOrg, true>);
    reg(m, 16, "SCALEWINDOWEXT", &ScaleVar<Var::WinExt>);
    reg(m, 17, "OFFSETVIEWPORTORG", &SetVar<Var::VpOrg, true>);
    reg(m, 18, "SCALEVIEWPORTEXT", &ScaleVar<Var::VpExt>);
    reg(m, 20, "MOVETO", &MoveTo);
    reg(m, 21, "EXCLUDECLIPRECT", &ExcludeClipRect);
    reg(m, 22, "INTERSECTCLIPRECT", &IntersectClipRect);
    reg(m, 30, "SAVEDC", &SaveDC);
    reg(m, 32, "OFFSETCLIPRGN", &OffsetClipRgn);
    reg(m, 39, "RESTOREDC", &RestoreDC);
    reg(m, 44, "SELECTCLIPRGN", &SelectClipRgn);
    reg(m, 52, "CREATECOMPATIBLEDC", &CreateCompatibleDC);
    reg(m, 53, "CREATEDC", &CreateDC);
    reg(m, 67, "DPTOLP", &DPtoLP);
    reg(m, 68, "DELETEDC", &DeleteDC);
    reg(m, 73, "EXCLUDEVISRECT", &ExcludeVisRect);
    reg(m, 75, "GETBKCOLOR", &GetBkColor);
    reg(m, 76, "GETBKMODE", &GetBkMode);
    reg(m, 77, "GETCLIPBOX", &GetClipBox);
    reg(m, 78, "GETCURRENTPOSITION", &GetCurrentPosition);
    reg(m, 79, "GETDCORG", &GetDCOrg);
    reg(m, 80, "GETDEVICECAPS", &GetDeviceCaps);
    reg(m, 81, "GETMAPMODE", &GetMapMode);
    reg(m, 84, "GETPOLYFILLMODE", &GetPolyFillMode);
    reg(m, 85, "GETROP2", &GetROP2);
    reg(m, 86, "GETRELABS", &GetRelAbs);
    reg(m, 88, "GETSTRETCHBLTMODE", &GetStretchBltMode);
    reg(m, 90, "GETTEXTCOLOR", &GetTextColor);
    reg(m, 94, "GETVIEWPORTEXT", &GetVar<Var::VpExt>);
    reg(m, 95, "GETVIEWPORTORG", &GetVar<Var::VpOrg>);
    reg(m, 96, "GETWINDOWEXT", &GetVar<Var::WinExt>);
    reg(m, 97, "GETWINDOWORG", &GetVar<Var::WinOrg>);
    reg(m, 98, "INTERSECTVISRECT", &IntersectVisRect);
    reg(m, 99, "LPTODP", &LPtoDP);
    reg(m, 102, "OFFSETVISRGN", &OffsetVisRgn);
    reg(m, 103, "PTVISIBLE", &PtVisible);
    reg(m, 104, "RECTVISIBLE", &RectVisible);
    reg(m, 105, "SELECTVISRGN", &SelectVisRgn);
    reg(m, 117, "SETDCORG", &SetDCOrg);
    reg(m, 129, "SAVEVISRGN", &SaveVisRgn);
    reg(m, 130, "RESTOREVISRGN", &RestoreVisRgn);
    reg(m, 131, "INQUIREVISRGN", &InquireVisRgn);
    reg(m, 148, "SETBRUSHORG", &SetBrushOrg);
    reg(m, 149, "GETBRUSHORG", &GetBrushOrg);
    reg(m, 153, "CREATEIC", &CreateIC);
    reg(m, 154, "GETNEARESTCOLOR", &GetNearestColor);
    reg(m, 173, "GETCLIPRGN", &GetClipRgn);
    reg(m, 190, "SETDCHOOK", &SetDCHook);
    reg(m, 191, "GETDCHOOK", &GetDCHook);
    reg(m, 193, "SETBOUNDSRECT", &SetBoundsRect);
    reg(m, 194, "GETBOUNDSRECT", &GetBoundsRect);
    reg(m, 465, "RECTVISIBLE_EHH", &RectVisible);
    reg(m, 469, "GETBRUSHORGEX", &GetBrushOrgEx);
    reg(m, 470, "GETCURRENTPOSITIONEX", &GetCurrentPositionEx);
    reg(m, 472, "GETVIEWPORTEXTEX", &GetVarEx<Var::VpExt>);
    reg(m, 473, "GETVIEWPORTORGEX", &GetVarEx<Var::VpOrg>);
    reg(m, 474, "GETWINDOWEXTEX", &GetVarEx<Var::WinExt>);
    reg(m, 475, "GETWINDOWORGEX", &GetVarEx<Var::WinOrg>);
    reg(m, 476, "OFFSETVIEWPORTORGEX", &SetVarEx<Var::VpOrg, true>);
    reg(m, 477, "OFFSETWINDOWORGEX", &SetVarEx<Var::WinOrg, true>);
    reg(m, 479, "SETVIEWPORTEXTEX", &SetVarEx<Var::VpExt, false>);
    reg(m, 480, "SETVIEWPORTORGEX", &SetVarEx<Var::VpOrg, false>);
    reg(m, 481, "SETWINDOWEXTEX", &SetVarEx<Var::WinExt, false>);
    reg(m, 482, "SETWINDOWORGEX", &SetVarEx<Var::WinOrg, false>);
    reg(m, 483, "MOVETOEX", &MoveToEx);
    reg(m, 484, "SCALEVIEWPORTEXTEX", &ScaleVarEx<Var::VpExt>);
    reg(m, 485, "SCALEWINDOWEXTEX", &ScaleVarEx<Var::WinExt>);
}
}  // namespace gdi
