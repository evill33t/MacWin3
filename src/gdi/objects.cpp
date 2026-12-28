// GDI object table: handles, stock objects, pens and brushes, selection, ownership.
#include <algorithm>

#include "gdi/raster_internal.h"
#include "kernel/module.h"

namespace gdi {
using namespace win16;

// Standard 16 colour table in the order Windows uses for 4 bpp DIBs.
const u32 kVgaColors[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                            0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF};

namespace {

// Handles look like movable local handles (low bits 10), and start high enough never to be mistaken
// for the COLOR_xxx + 1 values that window classes use in place of a brush.
constexpr int kFirstIndex = 0x40, kMaxIndex = 0x4000;
std::vector<std::unique_ptr<Obj>> g_table(kMaxIndex);
int g_next = kFirstIndex;
std::vector<HDC16> g_dcs;
HGDIOBJ16 g_stock[17];
HGDIOBJ16 g_defBitmap = 0;
bool g_ready = false;

HGDIOBJ16 handleOf(int i) { return u16(i << 2 | 2); }

HGDIOBJ16 insert(std::unique_ptr<Obj> o) {
    for (int n = kFirstIndex; n < kMaxIndex; n++) {
        int i = g_next;
        g_next = g_next + 1 < kMaxIndex ? g_next + 1 : kFirstIndex;   // next fit: stale handles stay invalid for long
        if (g_table[i]) continue;
        o->h = handleOf(i);
        if (o->type == ObjType::Dc) g_dcs.push_back(o->h);
        g_table[i] = std::move(o);
        return handleOf(i);
    }
    WARN("gdi", "out of GDI handles");
    return 0;
}

HGDIOBJ16 addStock(std::unique_ptr<Obj> o) { o->stock = true; return insert(std::move(o)); }
HGDIOBJ16 stockBrush(u16 style, u32 color) {
    auto b = std::make_unique<Brush>();
    b->style = style;
    b->color = color;
    return addStock(std::move(b));
}
HGDIOBJ16 stockPen(u16 style, u32 color) {
    auto p = std::make_unique<Pen>();
    p->style = style;
    p->color = color;
    return addStock(std::move(p));
}
HGDIOBJ16 stockFont(s16 height, s16 width, s16 weight, u8 charset, u8 pitch, const char* face) {
    auto f = std::make_unique<Font>();
    f->lf.height = height;
    f->lf.width = width;
    f->lf.weight = weight;
    f->lf.charSet = charset;
    f->lf.outPrecision = 1;
    f->lf.clipPrecision = 2;
    f->lf.quality = 2;
    f->lf.pitchAndFamily = pitch;
    f->lf.face = face;
    return addStock(std::move(f));
}

bool stateUses(const DcState& s, HGDIOBJ16 h) {
    return s.pen == h || s.brush == h || s.font == h || s.bitmap == h || s.palette == h;
}
void dropFromState(DcState& s, HGDIOBJ16 h, bool memory) {
    DcState d;
    setDefaults(d, memory);
    if (s.pen == h) s.pen = d.pen;
    if (s.brush == h) s.brush = d.brush;
    if (s.font == h) s.font = d.font;
    if (s.bitmap == h) s.bitmap = d.bitmap;
    if (s.palette == h) s.palette = d.palette;
}

HGDIOBJ16 makePen(int style, int width, u32 color) {
    auto p = std::make_unique<Pen>();
    p->style = u16(style >= 0 && style <= PS_INSIDEFRAME ? style : PS_SOLID);
    p->width = std::abs(width);
    p->color = color;
    return addObj(std::move(p));
}
HGDIOBJ16 makeHatch(int hatch, u32 color) {
    if (hatch < 0 || hatch > HS_DIAGCROSS) return 0;
    auto b = std::make_unique<Brush>();
    b->style = BS_HATCHED;
    b->hatch = u16(hatch);
    b->color = color;
    return addObj(std::move(b));
}
// Windows 3.1 brushes are 8x8: only the top left corner of a larger bitmap is used.
HGDIOBJ16 patternFrom(const std::vector<u32>& px, int w, int h, bool mono, u16 style, u32 color) {
    auto b = std::make_unique<Brush>();
    b->style = style;
    b->color = color;
    b->patMono = mono;
    b->pw = std::min(w, 8);
    b->ph = std::min(h, 8);
    if (b->pw <= 0 || b->ph <= 0) return 0;
    b->pat.resize(size_t(b->pw) * b->ph);
    for (int y = 0; y < b->ph; y++) std::copy_n(&px[size_t(y) * w], b->pw, &b->pat[size_t(y) * b->pw]);
    return addObj(std::move(b));
}

// ---- exports -------------------------------------------------------------------------------------
u16 CreatePen(s16 style, s16 width, u32 color) { return makePen(style, width, color); }
u16 CreatePenIndirect(FarPtr p) {
    if (!mem::valid(p, 10)) return 0;
    return makePen(mem::rd16(p), mem::rds16(p + 2), mem::rd32(p + 6));
}
u16 CreateSolidBrush(u32 color) { return createSolidBrush(color); }
u16 CreateHatchBrush(s16 hatch, u32 color) { return makeHatch(hatch, color); }
u16 CreatePatternBrush(u16 hbm) {
    Bitmap* b = bitmapPtr(hbm);
    if (!b) return 0;
    std::vector<u32> px;
    sample1x(*b, px, false);
    return patternFrom(px, b->w, b->h, b->mono, BS_PATTERN, 0);
}
u16 CreateDIBPatternBrush(u16 hGlobal, u16 usage) {
    u32 size = kernel::globalSize(hGlobal);
    FarPtr p = kernel::globalLock(hGlobal);
    if (!p) return 0;
    u32 got = 0;
    const u8* d = guestBytes(p, size, got);
    HGDIOBJ16 h = 0;
    HGDIOBJ16 bmp = d ? ddbFromDib(d, got, usage, nullptr) : HGDIOBJ16(0);
    if (bmp) {
        // Unlike a DDB pattern, a monochrome DIB keeps the colours of its colour table.
        std::vector<u32> px;
        Bitmap* b = bitmapPtr(bmp);
        sample1x(*b, px, false);
        h = patternFrom(px, b->w, b->h, false, BS_DIBPATTERN, usage);
        eraseObj(bmp);
    }
    kernel::globalUnlock(hGlobal);
    return h;
}
u16 CreateBrushIndirect(FarPtr p) {
    if (!mem::valid(p, 8)) return 0;
    u16 style = mem::rd16(p);
    u32 color = mem::rd32(p + 2);
    u16 hatch = mem::rd16(p + 6);
    switch (style) {
    case BS_SOLID: return createSolidBrush(color);
    case BS_HATCHED: return makeHatch(hatch, color);
    case BS_PATTERN: return CreatePatternBrush(hatch);
    case BS_DIBPATTERN: return CreateDIBPatternBrush(hatch, lo16(color));
    case BS_NULL: {
        auto b = std::make_unique<Brush>();
        b->style = BS_NULL;
        return addObj(std::move(b));
    }
    default: return 0;
    }
}
u16 DeleteObject(u16 h) { return deleteObject(h); }
u16 SelectObject(u16 hdc, u16 h) { return selectObject(hdc, h); }
u16 SelectBitmap(u16 hdc, u16 h) { return bitmapPtr(h) ? selectObject(hdc, h) : u16(0); }
u16 GetStockObject(s16 i) { return stock(i); }

struct Writer {   // little-endian structure image
    std::vector<u8> d;
    Writer& w8(u8 v) { d.push_back(v); return *this; }
    Writer& w16(u16 v) { return w8(u8(v)).w8(u8(v >> 8)); }
    Writer& w32(u32 v) { return w16(lo16(v)).w16(hi16(v)); }
};
s16 GetObject(u16 h, s16 count, FarPtr out) {
    Obj* o = obj(h);
    if (!o) return 0;
    Writer w;
    switch (o->type) {
    case ObjType::Pen: {
        Pen& p = static_cast<Pen&>(*o);
        w.w16(p.style).w16(u16(p.width)).w16(0).w32(p.color);
        break;
    }
    case ObjType::Brush: {
        Brush& b = static_cast<Brush&>(*o);
        w.w16(b.style).w32(b.color).w16(b.hatch);
        break;
    }
    case ObjType::Font: {
        const LogFont& f = static_cast<Font&>(*o).lf;
        w.w16(u16(f.height)).w16(u16(f.width)).w16(u16(f.escapement)).w16(u16(f.orientation)).w16(u16(f.weight));
        w.w8(f.italic).w8(f.underline).w8(f.strikeOut).w8(f.charSet).w8(f.outPrecision).w8(f.clipPrecision);
        w.w8(f.quality).w8(f.pitchAndFamily);
        for (size_t i = 0; i < 32; i++) w.w8(i < 31 && i < f.face.size() ? u8(f.face[i]) : 0);
        break;
    }
    case ObjType::Bitmap: {
        Bitmap& b = static_cast<Bitmap&>(*o);
        auto* ex = dynamic_cast<BitmapEx*>(&b);
        int planes = ex ? ex->planes : 1, bpp = ex ? ex->bpp : b.mono ? 1 : 24;
        w.w16(0).w16(u16(b.w)).w16(u16(b.h)).w16(u16((b.w * (bpp == 15 ? 16 : bpp) + 15) / 16 * 2)).w8(u8(planes)).w8(u8(bpp)).w32(0);
        break;
    }
    case ObjType::Palette: w.w16(u16(static_cast<Palette&>(*o).entries.size())); break;
    default: return 0;
    }
    if (!out) return s16(w.d.size());
    if (count <= 0) return 0;
    size_t n = std::min<size_t>(size_t(count), w.d.size());
    if (!mem::valid(out, u32(n), true)) return 0;
    std::memcpy(mem::ptr(out, u32(n)), w.d.data(), n);
    return s16(n);
}

s16 EnumObjects(u16 hdc, s16 type, FarPtr proc, u32 lParam) {
    if (!dcPtr(hdc) || !proc || (type != OBJ_PEN && type != OBJ_BRUSH)) return 0;
    s16 last = 0;
    api::Scratch rec(16u);
    auto call = [&](u16 style, u32 color, u16 extra) {
        if (type == OBJ_PEN) {
            mem::wr16(rec, style); mem::wr16(rec.ptr(2), extra); mem::wr16(rec.ptr(4), 0); mem::wr32(rec.ptr(6), color);
        } else {
            mem::wr16(rec, style); mem::wr32(rec.ptr(2), color); mem::wr16(rec.ptr(6), extra);
        }
        last = s16(lo16(callGuest(proc, api::Args().p(rec).d(lParam))));
        return last != 0;
    };
    for (u32 rgb : kVgaColors) {
        u32 cr = colorFromPixel(rgb);
        if (type == OBJ_PEN) {
            for (u16 st = PS_SOLID; st <= PS_DASHDOTDOT; st++) if (!call(st, cr, 1)) return last;
        } else if (!call(BS_SOLID, cr, 0)) {
            return last;
        }
    }
    if (type == OBJ_BRUSH)
        for (u32 rgb : kVgaColors)
            for (u16 hs = HS_HORIZONTAL; hs <= HS_DIAGCROSS; hs++) if (!call(BS_HATCHED, colorFromPixel(rgb), hs)) return last;
    return last;
}

u16 UnrealizeObject(u16 h) { return obj(h) != nullptr; }   // brush origins take effect immediately
u16 IsGDIObject(u16 h) {
    Obj* o = obj(h);
    if (!o) return 0;
    switch (o->type) {
    case ObjType::Pen: return GDIOBJ_PEN;
    case ObjType::Brush: return GDIOBJ_BRUSH;
    case ObjType::Font: return GDIOBJ_FONT;
    case ObjType::Palette: return GDIOBJ_PALETTE;
    case ObjType::Bitmap: return GDIOBJ_BITMAP;
    case ObjType::Region: return GDIOBJ_RGN;
    case ObjType::Metafile: return GDIOBJ_METAFILE;
    case ObjType::Dc: {
        DcKind k = static_cast<Dc*>(o)->kind;
        return k == DcKind::Meta ? GDIOBJ_METADC : k == DcKind::Info ? GDIOBJ_IC : GDIOBJ_DC;
    }
    }
    return 0;
}
void SetObjectOwner(u16 h, u16 owner) { setObjectOwner(h, owner); }
u16 MakeObjectPrivate(u16 h, u16) { return obj(h) != nullptr; }
void GdiTaskTermination(u16 task) { freeTaskObjects(task); }

}  // namespace

// ---- table ---------------------------------------------------------------------------------------
Obj* obj(HGDIOBJ16 h) {
    if ((h & 3) != 2) return nullptr;
    return g_table[h >> 2].get();
}
HGDIOBJ16 addObj(std::unique_ptr<Obj> o) {
    objectsInit();
    Task* t = sched::cur();
    o->owner = t ? t->h : HTASK16(0);
    return insert(std::move(o));
}
const std::vector<HDC16>& allDcs() { return g_dcs; }

void objectsInit() {
    if (g_ready) return;
    g_ready = true;
    g_stock[WHITE_BRUSH] = stockBrush(BS_SOLID, 0xFFFFFF);
    g_stock[LTGRAY_BRUSH] = stockBrush(BS_SOLID, 0xC0C0C0);
    g_stock[GRAY_BRUSH] = stockBrush(BS_SOLID, 0x808080);
    g_stock[DKGRAY_BRUSH] = stockBrush(BS_SOLID, 0x404040);
    g_stock[BLACK_BRUSH] = stockBrush(BS_SOLID, 0x000000);
    g_stock[NULL_BRUSH] = stockBrush(BS_NULL, 0);
    g_stock[WHITE_PEN] = stockPen(PS_SOLID, 0xFFFFFF);
    g_stock[BLACK_PEN] = stockPen(PS_SOLID, 0x000000);
    g_stock[NULL_PEN] = stockPen(PS_NULL, 0);
    g_stock[OEM_FIXED_FONT] = stockFont(12, 8, 400, 255, 0x31, "Terminal");
    g_stock[ANSI_FIXED_FONT] = stockFont(12, 9, 400, 0, 0x31, "Courier");
    g_stock[ANSI_VAR_FONT] = stockFont(12, 9, 400, 0, 0x22, "MS Sans Serif");
    g_stock[SYSTEM_FONT] = stockFont(16, 7, 700, 0, 0x22, "System");
    g_stock[DEVICE_DEFAULT_FONT] = stockFont(16, 7, 700, 0, 0x22, "System");
    g_stock[SYSTEM_FIXED_FONT] = stockFont(15, 8, 400, 0, 0x31, "Fixedsys");
    auto pal = std::make_unique<Palette>();
    const u32 stat[20] = {0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xC0C0C0, 0xC0DCC0, 0xF0CAA6,
                          0xF0FBFF, 0xA4A0A0, 0x808080, 0x0000FF, 0x00FF00, 0x00FFFF, 0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF};
    pal->entries.assign(stat, stat + 20);
    g_stock[DEFAULT_PALETTE] = addStock(std::move(pal));
    auto bm = newBitmap(1, 1, 1, true);
    g_defBitmap = addStock(std::move(bm));
    sched::onTaskExit([](Task& t) { freeTaskObjects(t.h); });
}

HGDIOBJ16 stock(int index) {
    objectsInit();
    return index >= 0 && index <= SYSTEM_FIXED_FONT ? g_stock[index] : HGDIOBJ16(0);
}
HGDIOBJ16 defaultBitmap() { objectsInit(); return g_defBitmap; }

void setDefaults(DcState& s, bool memory) {
    objectsInit();
    s.pen = g_stock[BLACK_PEN];
    s.brush = g_stock[WHITE_BRUSH];
    s.font = g_stock[SYSTEM_FONT];
    s.palette = g_stock[DEFAULT_PALETTE];
    s.bitmap = memory ? g_defBitmap : HGDIOBJ16(0);
}

bool isSelected(HGDIOBJ16 h) {
    for (HDC16 d : g_dcs) {
        const Dc* dc = static_cast<const Dc*>(g_table[d >> 2].get());
        if (stateUses(dc->s, h)) return true;
        for (const DcState& s : dc->saved) if (stateUses(s, h)) return true;
    }
    return false;
}

void eraseObj(HGDIOBJ16 h) {
    Obj* o = obj(h);
    if (!o) return;
    if (o->type == ObjType::Dc) {
        Dc* dc = static_cast<Dc*>(o);
        if (Bitmap* b = bitmapPtr(dc->s.bitmap); b && b->dc == h) b->dc = 0;
        std::erase(g_dcs, h);
        dcForget(h);
    } else {
        for (HDC16 d : g_dcs) {
            Dc* dc = static_cast<Dc*>(g_table[d >> 2].get());
            bool memory = dc->kind == DcKind::Memory, hadBitmap = dc->s.bitmap == h;
            if (stateUses(dc->s, h)) dropFromState(dc->s, h, memory);
            for (DcState& s : dc->saved) if (stateUses(s, h)) dropFromState(s, h, memory);
            if (hadBitmap) selectedBitmapChanged(*dc);
        }
    }
    std::unique_ptr<Obj> dead = std::move(g_table[h >> 2]);   // the slot is free before the destructor runs
}

void freeTaskObjects(HTASK16 task) {
    if (!task) return;
    std::vector<HGDIOBJ16> dcs, rest;
    for (int i = kFirstIndex; i < kMaxIndex; i++) {
        Obj* o = g_table[i].get();
        if (o && !o->stock && o->owner == task) (o->type == ObjType::Dc ? dcs : rest).push_back(o->h);
    }
    for (HGDIOBJ16 h : dcs) eraseObj(h);
    for (HGDIOBJ16 h : rest) eraseObj(h);
}

bool deleteObject(HGDIOBJ16 h) {
    Obj* o = obj(h);
    if (!o || o->type == ObjType::Dc) return false;
    if (o->stock) return true;
    if (isSelected(h)) return false;
    eraseObj(h);
    return true;
}
void setObjectOwner(HGDIOBJ16 h, HTASK16 task) { if (Obj* o = obj(h); o && !o->stock) o->owner = task; }

HGDIOBJ16 createSolidBrush(u32 colorref) {
    auto b = std::make_unique<Brush>();
    b->style = BS_SOLID;
    b->color = colorref;
    return addObj(std::move(b));
}

HGDIOBJ16 selectObject(HDC16 hdc, HGDIOBJ16 h) {
    Dc* dc = dcPtr(hdc);
    Obj* o = obj(h);
    if (!dc || !o) return 0;
    auto swap = [&](HGDIOBJ16& slot, int def) {
        HGDIOBJ16 old = slot ? slot : stock(def);
        slot = h;
        if (isMeta(*dc)) metaRecordObject(*dc, h);
        return old;
    };
    switch (o->type) {
    case ObjType::Pen: return swap(dc->s.pen, BLACK_PEN);
    case ObjType::Brush: return swap(dc->s.brush, WHITE_BRUSH);
    case ObjType::Font: return swap(dc->s.font, SYSTEM_FONT);
    case ObjType::Region:
        if (isMeta(*dc)) return 0;
        return u16(selectClip(*dc, &static_cast<RegionObj*>(o)->rgn));
    case ObjType::Bitmap: {
        if (dc->kind != DcKind::Memory) return 0;
        Bitmap* b = static_cast<Bitmap*>(o);
        HGDIOBJ16 old = dc->s.bitmap;
        if (old == h) return old;
        if (!b->stock) {
            // A bitmap lives in one DC at a time, including DCs that only remember it in a saved state.
            if (b->dc && b->dc != hdc && dcPtr(b->dc)) return 0;
            b->dc = hdc;
        }
        if (Bitmap* p = bitmapPtr(old); p && p->dc == hdc) p->dc = 0;
        dc->s.bitmap = h;
        selectedBitmapChanged(*dc);
        return old;
    }
    default: return 0;   // palettes go through SelectPalette
    }
}

// ---- guest memory helpers ------------------------------------------------------------------------
const u8* guestBytes(FarPtr p, u32 want, u32& got) {
    got = 0;
    int i = p.sel() >> 3;
    const mem::Descriptor& d = mem::g_ldt[i];
    if (!p.sel() || !(d.flags & mem::kPresent) || (d.flags & mem::kHost) || p.off() > d.limit) return nullptr;
    u64 end = u64(d.limit) + 1;                                   // bytes from d.base that are accessible
    while (end - p.off() < want && end % 0x10000 == 0 && ++i < 8192) {
        const mem::Descriptor& n = mem::g_ldt[i];
        if (!(n.flags & mem::kPresent) || n.base != d.base + end) break;
        end += u64(n.limit) + 1;
    }
    got = u32(std::min<u64>(want, end - p.off()));
    return mem::g_arena + d.base + p.off();
}
bool readPoints(FarPtr p, int n, std::vector<Point>& out) {
    out.clear();
    if (n <= 0) return n == 0;
    u32 got = 0;
    const u8* d = guestBytes(p, u32(n) * 4, got);
    if (!d || got < u32(n) * 4) return false;
    out.resize(size_t(n));
    for (int i = 0; i < n; i++) {
        s16 v[2];
        std::memcpy(v, d + i * 4, 4);
        out[size_t(i)] = {v[0], v[1]};
    }
    return true;
}
u32 packXY(int x, int y) {
    auto c = [](int v) { return u16(s16(std::clamp(v, -32768, 32767))); };
    return make32(c(x), c(y));
}
u32 callGuest(FarPtr proc, const api::Args& a) {
    api::CallOpts o;
    if (Task* t = sched::cur()) o.ax = t->hInst;
    return api::callFar(proc, a, o);
}

void registerObjectApi(api::ModuleDef& m) {
    reg(m, 45, "SELECTOBJECT", &SelectObject);
    reg(m, 50, "CREATEBRUSHINDIRECT", &CreateBrushIndirect);
    reg(m, 58, "CREATEHATCHBRUSH", &CreateHatchBrush);
    reg(m, 60, "CREATEPATTERNBRUSH", &CreatePatternBrush);
    reg(m, 61, "CREATEPEN", &CreatePen);
    reg(m, 62, "CREATEPENINDIRECT", &CreatePenIndirect);
    reg(m, 66, "CREATESOLIDBRUSH", &CreateSolidBrush);
    reg(m, 69, "DELETEOBJECT", &DeleteObject);
    reg(m, 71, "ENUMOBJECTS", &EnumObjects);
    reg(m, 82, "GETOBJECT", &GetObject);
    reg(m, 87, "GETSTOCKOBJECT", &GetStockObject);
    reg(m, 150, "UNREALIZEOBJECT", &UnrealizeObject);
    reg(m, 195, "SELECTBITMAP", &SelectBitmap);
    reg(m, 445, "CREATEDIBPATTERNBRUSH", &CreateDIBPatternBrush);
    reg(m, 460, "GDITASKTERMINATION", &GdiTaskTermination);
    reg(m, 461, "SETOBJECTOWNER", &SetObjectOwner);
    reg(m, 462, "ISGDIOBJECT", &IsGDIObject);
    reg(m, 463, "MAKEOBJECTPRIVATE", &MakeObjectPrivate);
}
}  // namespace gdi
