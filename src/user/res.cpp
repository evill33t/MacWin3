// Icons, cursors, stock bitmaps, strings and wsprintf, rectangles, the text output helpers of USER,
// system metrics, colours and parameters. WinHelp, installable drivers and the network stubs are in
// misc.cpp.
#include "user/res_private.h"
#include "kernel/compat.h"

#include <algorithm>
#include <cstdlib>
#include <map>

#include "gdi/text_api.h"
#include "user/wnd_private.h"

namespace user {
namespace {

// ==== icons and cursors ===========================================================================
// An HICON or HCURSOR is a real global block, because programs lock it and look inside: a header
// {hotspot x, y, width, height, bytes per XOR row, planes, bits}, the AND bits and the XOR bits. The
// drawing code uses the decoded image kept here.
constexpr u16 kHeader = 12;
constexpr int kIconSize = 32;

struct Rec {
    IconObj obj;
    std::string key;                                  // where a shared resource icon came from
    std::vector<u8> bits;                             // what the block held when obj was decoded
};
std::map<u16, std::unique_ptr<Rec>> g_icons;
std::map<std::string, u16> g_loaded;
std::map<u32, u16> g_stock;                           // cursor << 16 | id

int maskRow(int w) { return (w + 15) / 16 * 2; }
int xorRow(int w, int bpp) { return (w * bpp + 15) / 16 * 2; }

// The guest's copy of the bits, in the size the program was told.
std::vector<u8> packIcon(const IconObj& o) {
    const gdi::IconImage& i = o.img;
    const int w = i.w, h = i.h, iw = std::max(1, i.img.w), ih = std::max(1, i.img.h);
    auto at = [&](int x, int y) { return size_t(y * ih / h) * size_t(iw) + size_t(x * iw / w); };
    const size_t n = size_t(iw) * size_t(ih);
    const bool masks = i.andMask.size() == n && i.xorMono.size() == n;
    bool mono = o.cursor;
    for (u32 p : i.img.px) if ((p >> 24) && (p & 0xFFFFFF) && (p & 0xFFFFFF) != 0xFFFFFF) { mono = false; break; }
    const int bpp = mono ? 1 : 24, ar = maskRow(w), xr = xorRow(w, bpp);
    std::vector<u8> b(size_t(kHeader + (ar + xr) * h), 0);
    auto put = [&](size_t off, int v) { b[off] = u8(v); b[off + 1] = u8(v >> 8); };
    put(0, i.hotX); put(2, i.hotY); put(4, w); put(6, h); put(8, xr);
    b[10] = 1; b[11] = u8(bpp);
    u8 *a = &b[kHeader], *x = a + ar * h;
    for (int yy = 0; yy < h; yy++)
        for (int xx = 0; xx < w; xx++) {
            const size_t s = at(xx, yy);
            const u32 p = s < i.img.px.size() ? i.img.px[s] : 0;
            const bool clear = masks ? i.andMask[s] : (p >> 24) < 128;
            const u32 c = clear ? (masks && i.xorMono[s] ? 0xFFFFFF : 0) : p & 0xFFFFFF;
            if (clear) a[yy * ar + xx / 8] |= u8(0x80 >> (xx & 7));
            if (mono) { if (c) x[yy * xr + xx / 8] |= u8(0x80 >> (xx & 7)); }
            else for (int k = 0; k < 3; k++) x[yy * xr + xx * 3 + k] = u8(c >> (8 * k));
        }
    return b;
}

// Device-format bits, as CreateIcon gets them: rows are word aligned and top-down, planes follow each
// other row by row.
gdi::IconImage unpackIcon(int w, int h, int planes, int bpp, const u8* andBits, const u8* xorBits, int hotX, int hotY) {
    gdi::IconImage i;
    i.w = i.img.w = w; i.h = i.img.h = h;
    i.hotX = hotX; i.hotY = hotY;
    const size_t n = size_t(w) * size_t(h);
    i.img.px.assign(n, 0);
    i.andMask.assign(n, 0);
    i.xorMono.assign(n, 0);
    const int ar = maskRow(w), xr = xorRow(w, bpp);
    static const u32 kVga[16] = {0, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                                 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u32 v = 0;
            for (int p = 0; p < planes; p++) {
                const u8* row = xorBits + (y * planes + p) * xr;
                u32 s = bpp == 1 ? row[x / 8] >> (7 - (x & 7)) & 1 : bpp == 4 ? row[x / 2] >> (x & 1 ? 0 : 4) & 15 : row[x * (bpp / 8)];
                if (bpp >= 16) s |= u32(row[x * (bpp / 8) + 1]) << 8;
                if (bpp >= 24) s |= u32(row[x * (bpp / 8) + 2]) << 16;
                v |= planes > 1 ? s << p : s;
            }
            const int depth = planes * bpp;
            u32 c = v;
            if (depth == 1) c = v ? 0xFFFFFF : 0;
            else if (depth <= 4) c = kVga[v & 15];
            else if (depth == 8) c = v * 0x010101;
            else if (depth == 16) c = (v >> 10 & 31) * 255 / 31 << 16 | (v >> 5 & 31) * 255 / 31 << 8 | (v & 31) * 255 / 31;
            c &= 0xFFFFFF;
            const size_t at = size_t(y) * size_t(w) + size_t(x);
            if (!(andBits[y * ar + x / 8] >> (7 - (x & 7)) & 1)) { i.img.px[at] = 0xFF000000u | c; continue; }
            i.andMask[at] = 1;
            if (!c) continue;
            i.xorMono[at] = 1;
            i.hasInvert = true;
            i.img.px[at] = 0xFF000000u | (c ^ 0xFFFFFF);
        }
    return i;
}
bool sane(int w, int h, int planes, int bpp) {
    if (w <= 0 || h <= 0 || w > 256 || h > 256) return false;
    if (planes < 1 || planes > 8 || (planes > 1 && bpp != 1)) return false;
    return bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32;
}

u16 store(IconObj obj, std::string key = {}) {
    if (obj.img.w <= 0 || obj.img.h <= 0 || !obj.img.img) return 0;
    std::vector<u8> bits = packIcon(obj);
    u16 h = newBlock(bits.data(), u32(bits.size()));
    if (!h) return 0;
    auto r = std::make_unique<Rec>();
    r->obj = std::move(obj);
    r->key = std::move(key);
    r->bits = std::move(bits);
    if (!r->key.empty()) g_loaded[r->key] = h;
    g_icons[h] = std::move(r);
    return h;
}
void drop(u16 h) {
    auto it = g_icons.find(h);
    if (it == g_icons.end()) return;
    if (!it->second->key.empty()) g_loaded.erase(it->second->key);
    g_icons.erase(it);
    cursorDestroyed(h);
    kernel::globalFree(h);
}

// A block the program built itself, for example a copy made with GlobalAlloc. Program Manager uses one that
// is larger than necessary and fills it with one icon after the other.
bool adopt(u16 h) {
    std::vector<u8> b = blockBytes(h);
    if (b.size() < kHeader) return false;
    auto word = [&](size_t o) { return int(s16(b[o] | b[o + 1] << 8)); };
    const int w = word(4), hgt = word(6), planes = b[10], bpp = b[11];
    if (!sane(w, hgt, planes, bpp) || word(8) != xorRow(w, bpp)) return false;
    const size_t mask = size_t(maskRow(w) * hgt), need = kHeader + mask + size_t(word(8) * hgt * planes);
    if (b.size() < need || b.size() > need * 2 + 64) return false;
    auto r = std::make_unique<Rec>();
    r->obj.img = unpackIcon(w, hgt, planes, bpp, &b[kHeader], &b[kHeader + mask], word(0), word(2));
    if (Task* t = sched::cur()) r->obj.owner = t->h;
    b.resize(need);
    r->bits = std::move(b);
    g_icons[h] = std::move(r);
    return true;
}
// The program may have written to the block since it was decoded.
Rec* current(u16 h) {
    auto it = g_icons.find(h);
    if (it == g_icons.end()) return nullptr;
    Rec* r = it->second.get();
    const u32 size = u32(r->bits.size()), have = kernel::globalSize(h);
    if (!have) { g_icons.erase(it); return nullptr; }    // freed with GlobalFree
    const FarPtr p = have >= size ? kernel::globalLock(h) : FarPtr();
    if (!p) return r;
    const bool same = std::memcmp(mem::ptr(p, size), r->bits.data(), size) == 0;
    kernel::globalUnlock(h);
    if (same) return r;
    const u16 owner = r->obj.owner;
    const bool cursor = r->obj.cursor, system = r->obj.system;
    const std::string key = r->key;
    if (!adopt(h)) return r;                         // half written: the old picture is the best there is
    r = g_icons[h].get();
    r->obj.owner = owner;
    r->obj.cursor = cursor;
    r->obj.system = system;
    r->key = key;
    return r;
}

// ---- resources -----------------------------------------------------------------------------------
struct Member { int w = 0, h = 0; u32 bpp = 1; u16 id = 0; };
std::vector<Member> groupMembers(const u8* d, u32 size, bool cursor) {
    std::vector<Member> v;
    auto le = [&](u32 o) { return int(d[o] | d[o + 1] << 8); };
    if (size < 6) return v;
    const int n = le(4);
    for (int i = 0; i < n && 6 + u32(i + 1) * 14 <= size; i++) {
        const u32 o = 6 + u32(i) * 14;
        Member m;
        if (cursor) { m.w = le(o); m.h = le(o + 2) / 2; }
        else { m.w = d[o] ? d[o] : 256; m.h = d[o + 1] ? d[o + 1] : 256; }
        m.bpp = u32(std::max(1, le(o + 4))) * u32(std::max(1, le(o + 6)));
        if (!cursor && le(o + 6) == 0) m.bpp = d[o + 2] == 2 ? 1 : d[o + 2] == 8 ? 3 : d[o + 2] == 16 ? 4 : 8;
        m.id = u16(le(o + 12));
        v.push_back(m);
    }
    return v;
}
// Closest to the wanted size, a larger one before a smaller one, then the most colours.
const Member* best(const std::vector<Member>& v, int want) {
    const Member* r = nullptr;
    auto cost = [&](const Member& m) { int d = m.w - want; return d >= 0 ? d : -d * 4; };
    for (const Member& m : v)
        if (!r || cost(m) < cost(*r) || (cost(m) == cost(*r) && m.bpp > r->bpp)) r = &m;
    return r;
}
// Windows 3.1 knows one icon size; other images are shown scaled to it.
void toSystemSize(gdi::IconImage& i) {
    if (i.w <= 0 || i.h <= 0 || (i.w == kIconSize && i.h == kIconSize)) return;
    i.hotX = i.hotX * kIconSize / i.w;
    i.hotY = i.hotY * kIconSize / i.h;
    i.w = i.h = kIconSize;
}

u16 loadShared(HINST16 inst, const ResId& name, bool cursor) {
    Module* m = kernel::moduleFrom(inst);
    if (!m) return 0;
    const std::string key = (m->dosPath.empty() ? m->name : m->dosPath) + (cursor ? "|c|" : "|i|") + (name.isInt() ? "#" + std::to_string(name.id) : name.name);
    if (auto it = g_loaded.find(key); it != g_loaded.end()) return it->second;
    kernel::ResView v;
    if (kernel::ResView g = kernel::findResource(inst, ResId(cursor ? ::RT_GROUP_CURSOR : ::RT_GROUP_ICON), name)) {
        std::vector<Member> all = groupMembers(g.data, g.size, cursor);
        if (const Member* b = best(all, kIconSize)) v = kernel::findResource(inst, ResId(cursor ? ::RT_CURSOR : ::RT_ICON), ResId(b->id));
    } else {
        v = kernel::findResource(inst, ResId(cursor ? ::RT_CURSOR : ::RT_ICON), name);   // Windows 2.x programs
    }
    if (!v) return 0;
    IconObj o;
    o.cursor = cursor;
    o.img = gdi::decodeIcon(v.data, v.size, cursor);
    toSystemSize(o.img);
    o.system = true;                                 // shared: stays until its module is gone
    return store(std::move(o), key);
}

// ---- predefined ones -----------------------------------------------------------------------------
// The host shows its own cursors for these; the drawings serve programs that paint a cursor.
struct Art {
    u8 on[kIconSize][kIconSize] = {};
    void dot(int x, int y) { if (x >= 0 && y >= 0 && x < kIconSize && y < kIconSize) on[y][x] = 1; }
    void line(int x0, int y0, int x1, int y1) {
        int n = std::max({std::abs(x1 - x0), std::abs(y1 - y0), 1});
        for (int i = 0; i <= n; i++) dot(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n);
    }
    void head(int x, int y, int dx, int dy) {        // arrow head with its tip at (x, y)
        for (int i = 0; i < 5; i++) {
            if (dx && dy) line(x - dx * i, y, x - dx * i, y - dy * (5 - i));
            else line(x - dx * i - dy * i, y - dy * i - dx * i, x - dx * i + dy * i, y - dy * i + dx * i);
        }
    }
    void doubleArrow(int dx, int dy) {
        const int r = dx && dy ? 7 : 10, c = 15;
        line(c - dx * r, c - dy * r, c + dx * r, c + dy * r);
        head(c - dx * r, c - dy * r, -dx, -dy);
        head(c + dx * r, c + dy * r, dx, dy);
    }
};
IconObj cursorArt(CursorShape s) {
    Art a;
    IconObj o;
    o.cursor = o.system = true;
    o.shape = s;
    o.img.hotX = o.img.hotY = 15;
    switch (s) {
    case CursorShape::IBeam: a.line(15, 8, 15, 23); a.line(12, 7, 14, 7); a.line(16, 7, 18, 7); a.line(12, 24, 14, 24); a.line(16, 24, 18, 24); break;
    case CursorShape::Cross: a.line(15, 5, 15, 25); a.line(5, 15, 25, 15); break;
    case CursorShape::UpArrow: a.line(15, 5, 15, 25); a.head(15, 5, 0, -1); o.img.hotY = 5; break;
    case CursorShape::SizeAll: a.doubleArrow(1, 0); a.doubleArrow(0, 1); break;
    case CursorShape::SizeNS: a.doubleArrow(0, 1); break;
    case CursorShape::SizeWE: a.doubleArrow(1, 0); break;
    case CursorShape::SizeNWSE: a.doubleArrow(1, 1); break;
    case CursorShape::SizeNESW: a.doubleArrow(1, -1); break;
    case CursorShape::Wait:
        for (int i = 0; i < 8; i++) { a.line(9 + i, 8 + i, 22 - i, 8 + i); a.line(9 + i, 23 - i, 22 - i, 23 - i); }
        a.line(8, 6, 23, 6); a.line(8, 25, 23, 25);
        break;
    default:                                          // the arrow
        for (int y = 0; y < 12; y++) a.line(1, 1 + y, 1 + (y > 10 ? 3 : y), 1 + y);
        for (int y = 9; y < 16; y++) { a.dot(4 + (y - 9) / 2, y); a.dot(5 + (y - 9) / 2, y); }
        o.img.hotX = o.img.hotY = 1;
        break;
    }
    const size_t n = size_t(kIconSize) * kIconSize;
    o.img.w = o.img.h = o.img.img.w = o.img.img.h = kIconSize;
    o.img.img.px.assign(n, 0);
    o.img.andMask.assign(n, 1);
    o.img.xorMono.assign(n, 0);
    for (int y = 0; y < kIconSize; y++)
        for (int x = 0; x < kIconSize; x++) {
            bool near = false;
            for (int j = std::max(0, y - 1); j <= std::min(kIconSize - 1, y + 1); j++)
                for (int i = std::max(0, x - 1); i <= std::min(kIconSize - 1, x + 1); i++) near |= a.on[j][i] != 0;
            if (!near) continue;
            const size_t at = size_t(y) * kIconSize + size_t(x);
            o.img.img.px[at] = a.on[y][x] ? 0xFF000000u : 0xFFFFFFFFu;
            o.img.andMask[at] = 0;
        }
    return o;
}

u16 loadStock(u16 id, bool cursor) {
    const u32 key = u32(cursor) << 16 | id;
    if (auto it = g_stock.find(key); it != g_stock.end() && g_icons.count(it->second)) return it->second;
    IconObj o;
    if (cursor) {
        CursorShape s;
        switch (id) {
        case IDC_ARROW: s = CursorShape::Arrow; break;
        case IDC_IBEAM: s = CursorShape::IBeam; break;
        case IDC_WAIT: s = CursorShape::Wait; break;
        case IDC_CROSS: s = CursorShape::Cross; break;
        case IDC_UPARROW: s = CursorShape::UpArrow; break;
        case IDC_SIZE: case OCR_SIZEALL: s = CursorShape::SizeAll; break;
        case IDC_ICON: case OCR_ICOCUR: s = CursorShape::Arrow; break;
        case IDC_SIZENWSE: s = CursorShape::SizeNWSE; break;
        case IDC_SIZENESW: s = CursorShape::SizeNESW; break;
        case IDC_SIZEWE: s = CursorShape::SizeWE; break;
        case IDC_SIZENS: s = CursorShape::SizeNS; break;
        default: return 0;
        }
        o = cursorArt(s);
    } else {
        if (id < IDI_APPLICATION || id > IDI_ASTERISK) return 0;
        o.system = true;
        o.img.w = o.img.h = kIconSize;
        o.img.img = stockSymbol(id - IDI_APPLICATION, kIconSize * 2);   // crisp on Retina displays
    }
    return g_stock[key] = store(std::move(o));
}

bool stockModule(HINST16 inst) {
    if (!inst) return true;
    Module* m = kernel::moduleFrom(inst);
    return m && m->builtin;
}

// ==== stock bitmaps ===============================================================================
HGDIOBJ16 drawnBitmap(int w, int h, u32 back, const std::function<void(HDC16)>& draw) {
    auto s = std::make_shared<Surface>(w, h, 1);
    HDC16 dc = gdi::createWindowDC(0);
    if (!dc) return 0;
    gdi::bindWindowDC(dc, s, 0, 0, w, h, Region(Rect{0, 0, w, h}), [](Rect) {});
    gdi::fillRectColor(dc, {0, 0, w, h}, back);
    draw(dc);
    gdi::unbindWindowDC(dc);
    gdi::deleteDC(dc);
    HostImage img;
    img.w = w; img.h = h; img.px = s->px;
    std::vector<u8> dib = imageToDib(img);
    return gdi::dibToBitmap(dib.data(), u32(dib.size()));
}
// One string per row, '#' = black.
HGDIOBJ16 monoBitmap(std::initializer_list<const char*> rows) {
    const int w = int(std::strlen(*rows.begin())), h = int(rows.size()), stride = maskRow(w);
    std::vector<u8> bits(size_t(stride * h), 0xFF);
    int y = 0;
    for (const char* r : rows) {
        for (int x = 0; x < w; x++) if (r[x] == '#') bits[size_t(y * stride + x / 8)] &= u8(~(0x80 >> (x & 7)));
        y++;
    }
    api::Scratch s(u32(bits.size()));
    std::memcpy(mem::ptr(s, u32(bits.size())), bits.data(), bits.size());
    return u16(callApi("GDI", 48, api::Args().w(u16(w)).w(u16(h)).w(1).w(1).p(s)));       // CreateBitmap
}

HGDIOBJ16 stockBitmap(u16 id) {
    using gdi::Part;
    const u32 face = gdi::sysColor(COLOR_BTNFACE);
    auto part = [&](Part p, gdi::PartState st, int size) {
        return drawnBitmap(size, size, face, [=](HDC16 dc) { gdi::drawPart(dc, p, st, {0, 0, size, size}); });
    };
    gdi::PartState plain, down, off;
    down.pressed = true;
    off.disabled = true;
    switch (id) {
    case OBM_UPARROW: case OBM_OLD_UPARROW: return part(Part::ScrollArrowUp, plain, kScrollSize);
    case OBM_DNARROW: case OBM_OLD_DNARROW: return part(Part::ScrollArrowDown, plain, kScrollSize);
    case OBM_LFARROW: case OBM_OLD_LFARROW: return part(Part::ScrollArrowLeft, plain, kScrollSize);
    case OBM_RGARROW: case OBM_OLD_RGARROW: return part(Part::ScrollArrowRight, plain, kScrollSize);
    case OBM_UPARROWD: return part(Part::ScrollArrowUp, down, kScrollSize);
    case OBM_DNARROWD: return part(Part::ScrollArrowDown, down, kScrollSize);
    case OBM_LFARROWD: return part(Part::ScrollArrowLeft, down, kScrollSize);
    case OBM_RGARROWD: return part(Part::ScrollArrowRight, down, kScrollSize);
    case OBM_UPARROWI: return part(Part::ScrollArrowUp, off, kScrollSize);
    case OBM_DNARROWI: return part(Part::ScrollArrowDown, off, kScrollSize);
    case OBM_LFARROWI: return part(Part::ScrollArrowLeft, off, kScrollSize);
    case OBM_RGARROWI: return part(Part::ScrollArrowRight, off, kScrollSize);
    case OBM_COMBO: return part(Part::ComboButton, plain, kScrollSize);
    case OBM_SIZE: case OBM_BTSIZE: return part(Part::SizeGrip, plain, kScrollSize);
    case OBM_REDUCE: case OBM_OLD_REDUCE: return part(Part::TitleMinimize, plain, 18);
    case OBM_ZOOM: case OBM_OLD_ZOOM: case OBM_RESTORE: case OBM_OLD_RESTORE: return part(Part::TitleZoom, plain, 18);
    case OBM_REDUCED: return part(Part::TitleMinimize, down, 18);
    case OBM_ZOOMD: case OBM_RESTORED: return part(Part::TitleZoom, down, 18);
    case OBM_CLOSE: case OBM_OLD_CLOSE:               // system menu box and that of MDI children, side by side
        return drawnBitmap(36, 18, face, [=](HDC16 dc) {
            gdi::drawPart(dc, Part::TitleClose, plain, {0, 0, 18, 18});
            gdi::drawPart(dc, Part::TitleClose, plain, {18, 0, 36, 18});
        });
    case OBM_CHECKBOXES:                              // rows: check box, radio button, third state; columns:
        return drawnBitmap(56, 39, gdi::sysColor(COLOR_WINDOW), [](HDC16 dc) {        // off, on, both pressed
            for (int row = 0; row < 3; row++)
                for (int col = 0; col < 4; col++) {
                    gdi::PartState st;
                    st.checked = col & 1;
                    st.pressed = col & 2;
                    st.mixed = row == 2 && st.checked;
                    const int x = col * 14, y = row * 13;
                    gdi::drawPart(dc, row == 1 ? Part::Radio : Part::Checkbox, st, {x, y, x + 14, y + 13});
                }
        });
    case OBM_CHECK:
        return monoBitmap({"..............", "..............", "..........##..", "..........##..", ".........##...", ".........##...", "..##....##....",
                           "..###...##....", "...###.##.....", "....####......", ".....###......", "......#.......", "..............", ".............."});
    case OBM_MNARROW: return monoBitmap({"........", ".#......", ".##.....", ".###....", ".####...", ".###....", ".##.....", ".#......", "........"});
    case OBM_BTNCORNERS: return monoBitmap({"..####..", ".######.", "########", "########", "########", "########", ".######.", "..####.."});
    default: return 0;
    }
}

// ==== wsprintf ====================================================================================
class ArgReader {
public:
    explicit ArgReader(FarPtr p) : p_(p) {}
    u16 word() { u16 v = mem::rd16(p_); p_ = p_ + 2; return v; }
    u32 dword() { u32 v = mem::rd32(p_); p_ = p_ + 4; return v; }
private:
    FarPtr p_;
};
std::string formatGuest(std::string_view f, ArgReader args) {
    std::string out;
    constexpr size_t kMax = 1024;                    // documented size of the buffer
    for (size_t i = 0; i < f.size() && out.size() < kMax;) {
        if (f[i] != '%') { out += f[i++]; continue; }
        if (++i >= f.size()) break;
        if (f[i] == '%') { out += '%'; i++; continue; }
        bool left = false, alt = false, zero = false, isLong = false;
        size_t width = 0, prec = 0;
        bool hasPrec = false;
        for (; i < f.size(); i++) {
            if (f[i] == '-') left = true; else if (f[i] == '#') alt = true; else break;
        }
        if (i < f.size() && f[i] == '0') { zero = true; i++; }
        auto number = [&] { size_t n = 0; while (i < f.size() && f[i] >= '0' && f[i] <= '9') n = std::min<size_t>(n * 10 + size_t(f[i++] - '0'), kMax); return n; };
        width = number();
        if (i < f.size() && f[i] == '.') { i++; hasPrec = true; prec = number(); }
        if (i < f.size() && (f[i] == 'l' || f[i] == 'h')) isLong = f[i++] == 'l';
        if (i >= f.size()) break;
        const char t = f[i++];
        std::string body, sign;
        switch (t) {
        case 'c': {
            u8 c = u8(args.word());
            if (!c) continue;
            body = char(c);
            break;
        }
        case 's': case 'S': {
            FarPtr p(args.dword());
            body = !p ? "(null)" : mem::valid(p) ? mem::str(p, hasPrec ? std::min(prec, kMax) : kMax) : "(invalid)";
            if (hasPrec && body.size() > prec) body.resize(prec);
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': {
            u32 v = isLong ? args.dword() : (t == 'd' || t == 'i') ? u32(s32(s16(args.word()))) : args.word();
            if ((t == 'd' || t == 'i') && s32(v) < 0) { sign = "-"; v = 0 - v; }
            const bool hex = t == 'x' || t == 'X';
            const char* digits = t == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            do { body.insert(body.begin(), digits[v % (hex ? 16 : 10)]); v /= hex ? 16 : 10; } while (v);
            while (body.size() < prec) body.insert(body.begin(), '0');
            if (hex && alt) sign = t == 'X' ? "0X" : "0x";
            if (zero && !left) while (body.size() + sign.size() < width) body.insert(body.begin(), '0');
            break;
        }
        default: out += t; continue;                 // not a format: the character itself
        }
        body = sign + body;
        const size_t pad = width > body.size() ? width - body.size() : 0;
        out += left ? body + std::string(pad, ' ') : std::string(pad, ' ') + body;
    }
    if (out.size() > kMax) out.resize(kMax);
    return out;
}
s16 formatTo(FarPtr buf, FarPtr fmt, FarPtr args) {
    std::string s = formatGuest(mem::str(fmt), ArgReader(args));
    std::memcpy(mem::ptr(buf, u32(s.size() + 1)), s.c_str(), s.size() + 1);
    return s16(s.size());
}
void aWsprintf(Cpu& c) {
    FarPtr buf = api::stackArg<FarPtr>(c, 0), fmt = api::stackArg<FarPtr>(c, 4);
    c.ax(u16(formatTo(buf, fmt, FarPtr(c.ss(), u16(c.sp() + 12)))));
}
s16 aWvsprintf(FarPtr buf, FarPtr fmt, FarPtr args) { return formatTo(buf, fmt, args); }

// ==== strings =====================================================================================
bool isUpper(u8 c) { return text::lower(c) != c; }
bool isLower(u8 c) { return text::upper(c) != c || c == 0xDF || c == 0xFF || c == 0x83; }
bool isAlpha(u8 c) { return isUpper(c) || isLower(c); }

// Sort order of the Windows language drivers for Western Europe: punctuation, digits, letters; accents
// and case only decide between strings that are otherwise equal, small letters first.
u8 baseLetter(u8 c) {
    c = text::lower(c);
    if (c >= 0xE0 && c <= 0xE6) return 'a';
    if (c == 0xE7) return 'c';
    if (c >= 0xE8 && c <= 0xEB) return 'e';
    if (c >= 0xEC && c <= 0xEF) return 'i';
    if (c == 0xF0) return 'd';
    if (c == 0xF1) return 'n';
    if ((c >= 0xF2 && c <= 0xF6) || c == 0xF8 || c == 0x9C) return 'o';
    if (c >= 0xF9 && c <= 0xFC) return 'u';
    if (c == 0xFD || c == 0xFF) return 'y';
    if (c == 0xDF || c == 0x9A) return 's';
    if (c == 0x9E) return 'z';
    if (c == 0x83) return 'f';
    if (c == 0xFE) return 't';
    return c;
}
int primary(u8 c) {
    if (!c) return 0;
    const u8 b = baseLetter(c);
    if (b >= 'a' && b <= 'z') return 0x300 + b;
    if (b >= '0' && b <= '9') return 0x200 + b;
    return 0x100 + b;
}

std::string argStr(FarPtr p) { return p ? mem::str(p) : std::string(); }
s16 aLstrcmp(FarPtr a, FarPtr b) { return s16(collate(argStr(a), argStr(b), false)); }
s16 aLstrcmpi(FarPtr a, FarPtr b) { return s16(collate(argStr(a), argStr(b), true)); }

template <u8 (*F)(u8)> u32 mapString(FarPtr p) {
    if (!p.sel()) return F(u8(p.off()));             // a single character
    for (u8* s = mem::ptr(p, u32(mem::strLen(p)) + 1); *s; s++) *s = F(*s);
    return p.v;
}
template <u8 (*F)(u8)> u16 mapBuffer(FarPtr p, u16 n) {
    const u32 len = n ? n : 65536;
    u8* s = mem::ptr(p, len);
    for (u32 i = 0; i < len; i++) s[i] = F(s[i]);
    return n;
}
u32 aAnsiUpper(FarPtr p) { return mapString<text::upper>(p); }
u32 aAnsiLower(FarPtr p) { return mapString<text::lower>(p); }
u16 aAnsiUpperBuff(FarPtr p, u16 n) { return mapBuffer<text::upper>(p, n); }
u16 aAnsiLowerBuff(FarPtr p, u16 n) { return mapBuffer<text::lower>(p, n); }
u32 aAnsiNext(FarPtr p) { return mem::rd8(p) ? (p + 1).v : p.v; }
u32 aAnsiPrev(FarPtr start, FarPtr p) { return p.off() <= start.off() ? start.v : (p + -1).v; }
u16 aIsCharAlpha(u16 c) { return isAlpha(u8(c)); }
u16 aIsCharAlphaNumeric(u16 c) { return isAlpha(u8(c)) || (u8(c) >= '0' && u8(c) <= '9'); }
u16 aIsCharUpper(u16 c) { return isUpper(u8(c)); }
u16 aIsCharLower(u16 c) { return isLower(u8(c)); }
u16 aIsTwoByteCharPrefix(u16) { return 0; }
s16 aLoadString(u16 inst, u16 id, FarPtr buf, s16 cap) {
    if (cap <= 0 || !buf) return 0;
    return s16(mem::putStr(buf, kernel::loadString(inst, id), size_t(cap)));
}
// CX selects AnsiNext, AnsiPrev, AnsiUpper or AnsiLower; the stack is that of the chosen function.
void aStringFunc(Cpu& c) {
    FarPtr last = api::stackArg<FarPtr>(c, 0);
    u16 pop = 4;
    switch (c.cx()) {
    case 1: c.dxax(aAnsiNext(last)); break;
    case 2: c.dxax(aAnsiPrev(api::stackArg<FarPtr>(c, 4), last)); pop = 8; break;
    case 3: c.dxax(aAnsiUpper(last)); break;
    case 4: c.dxax(aAnsiLower(last)); break;
    default: c.dxax(0); break;
    }
    // The registry pops nothing: move the return address over the arguments.
    const u32 ret = mem::rd32(FarPtr(c.ss(), c.sp()));
    c.sp(u16(c.sp() + pop));
    mem::wr32(FarPtr(c.ss(), c.sp()), ret);
}

// ==== rectangles ==================================================================================
Rect rectArg(FarPtr p) { return mem::rdRect(p); }
void putRect(FarPtr p, int l, int t, int r, int b) {   // 16-bit arithmetic wraps
    const u16 v[4] = {u16(l), u16(t), u16(r), u16(b)};
    std::memcpy(mem::ptr(p, 8), v, 8);
}
void aSetRect(FarPtr p, s16 l, s16 t, s16 r, s16 b) { putRect(p, l, t, r, b); }
void aSetRectEmpty(FarPtr p) { putRect(p, 0, 0, 0, 0); }
void aCopyRect(FarPtr d, FarPtr s) { Rect r = rectArg(s); putRect(d, r.left, r.top, r.right, r.bottom); }
u16 aIsRectEmpty(FarPtr p) { return rectArg(p).empty(); }
u16 aPtInRect(FarPtr p, u32 pt) { Point q = unpackPoint(pt); return rectArg(p).contains(q.x, q.y); }
void aOffsetRect(FarPtr p, s16 dx, s16 dy) { Rect r = rectArg(p); putRect(p, r.left + dx, r.top + dy, r.right + dx, r.bottom + dy); }
void aInflateRect(FarPtr p, s16 dx, s16 dy) { Rect r = rectArg(p); putRect(p, r.left - dx, r.top - dy, r.right + dx, r.bottom + dy); }
u16 putResult(FarPtr d, const Rect& r) {
    if (r.empty()) { aSetRectEmpty(d); return 0; }
    putRect(d, r.left, r.top, r.right, r.bottom);
    return 1;
}
u16 aIntersectRect(FarPtr d, FarPtr a, FarPtr b) {
    Rect x = rectArg(a), y = rectArg(b);
    return putResult(d, x.empty() || y.empty() ? Rect{} : x.intersect(y));
}
u16 aUnionRect(FarPtr d, FarPtr a, FarPtr b) { return putResult(d, rectArg(a).unite(rectArg(b))); }
u16 aSubtractRect(FarPtr d, FarPtr a, FarPtr b) {
    Rect r = rectArg(a), i = rectArg(b);
    i = r.empty() || i.empty() ? Rect{} : r.intersect(i);
    if (!i.empty()) {                                // only a piece spanning a whole side can be cut off
        if (i == r) r = {};
        else if (i.top == r.top && i.bottom == r.bottom) {
            if (i.left == r.left) r.left = i.right; else if (i.right == r.right) r.right = i.left;
        } else if (i.left == r.left && i.right == r.right) {
            if (i.top == r.top) r.top = i.bottom; else if (i.bottom == r.bottom) r.bottom = i.top;
        }
    }
    return putResult(d, r);
}
u16 aEqualRect(FarPtr a, FarPtr b) { return rectArg(a) == rectArg(b); }

// ==== drawing =====================================================================================
HGDIOBJ16 brushArg(u16 b) { return b >= 1 && b <= COLOR_ENDCOLORS + 1 ? gdi::sysColorBrush(b - 1) : b; }
s16 aFillRect(u16 dc, FarPtr p, u16 brush) { gdi::fillRect(dc, rectArg(p), brushArg(brush)); return 1; }
s16 aFrameRect(u16 dc, FarPtr p, u16 brush) { gdi::frameRect(dc, rectArg(p), brushArg(brush)); return 1; }
void aInvertRect(u16 dc, FarPtr p) {
    const Rect r = rectArg(p);
    gdi::flash(dc, r);
    gdi::invertRect(dc, r);
}
void aDrawFocusRect(u16 dc, FarPtr p) { gdi::drawFocusRect(dc, rectArg(p)); }
s16 aDrawText(u16 dc, FarPtr str, s16 n, FarPtr p, u16 flags) {
    std::string s = n < 0 ? mem::str(str) : std::string();
    if (n > 0) { const char* q = reinterpret_cast<const char*>(mem::ptr(str, u32(n))); s.assign(q, size_t(n)); }
    Rect r = rectArg(p);
    const int h = gdi::drawText(dc, s, r, flags);
    if (flags & DT_CALCRECT) mem::wrRect(p, r);
    return s16(h);
}
u16 aGrayString(u16 dc, u16 brush, FarPtr proc, u32 data, s16 n, s16 x, s16 y, s16 w, s16 h) {
    return gdi::grayString(dc, brush, proc, data, n, x, y, w, h);
}
u32 tabbed(u16 dc, int x, int y, FarPtr str, s16 n, s16 stops, FarPtr list, int origin, bool draw) {
    const size_t len = n < 0 ? mem::strLen(str) : size_t(n);
    std::string s;
    if (len) s.assign(reinterpret_cast<const char*>(mem::ptr(str, u32(len))), len);
    std::vector<s16> tabs;
    for (int i = 0; list && i < stops; i++) tabs.push_back(mem::rds16(list + i * 2));
    return gdi::tabbedText(dc, x, y, s, int(tabs.size()), tabs.empty() ? nullptr : tabs.data(), origin, draw);
}
u32 aTabbedTextOut(u16 dc, s16 x, s16 y, FarPtr s, s16 n, s16 stops, FarPtr list, s16 origin) { return tabbed(dc, x, y, s, n, stops, list, origin, true); }
u32 aGetTabbedTextExtent(u16 dc, FarPtr s, s16 n, s16 stops, FarPtr list) { return tabbed(dc, 0, 0, s, n, stops, list, 0, false); }
u16 aDrawIcon(u16 dc, s16 x, s16 y, u16 h) {
    if (!iconObj(h)) return 0;
    drawIcon(dc, x, y, h);
    return 1;
}

// ==== icon API ====================================================================================
u16 aLoadIcon(u16 inst, FarPtr name) { return name.sel() && !mem::valid(name) ? 0 : loadIcon(inst, ResId::fromGuest(name)); }
u16 aLoadCursor(u16 inst, FarPtr name) { return name.sel() && !mem::valid(name) ? 0 : loadCursor(inst, ResId::fromGuest(name)); }
u16 aLoadBitmap(u16 inst, FarPtr name) {
    if (name.sel() && !mem::valid(name)) return 0;
    ResId id = ResId::fromGuest(name);
    if (!inst || (stockModule(inst) && id.isInt())) return id.isInt() ? stockBitmap(id.id) : 0;
    kernel::ResView v = kernel::findResource(inst, ResId(::RT_BITMAP), id);
    return v ? gdi::createBitmapFromResource(v.data, v.size) : 0;
}
u16 makeIcon(int w, int h, int planes, int bpp, FarPtr andBits, FarPtr xorBits, bool cursor, int hotX, int hotY) {
    if (!sane(w, h, planes, bpp)) return 0;
    const u32 an = u32(maskRow(w) * h), xn = u32(xorRow(w, bpp) * h * planes);
    if (!mem::valid(andBits, an) || !mem::valid(xorBits, xn)) return 0;
    IconObj o;
    o.cursor = cursor;
    o.img = unpackIcon(w, h, planes, bpp, mem::ptr(andBits, an), mem::ptr(xorBits, xn), hotX, hotY);
    return createIconObj(std::move(o));
}
u16 aCreateIcon(u16, s16 w, s16 h, u16 planes, u16 bpp, FarPtr a, FarPtr x) { return makeIcon(w, h, u8(planes), u8(bpp), a, x, false, 0, 0); }
u16 aCreateCursor(u16, s16 hx, s16 hy, s16 w, s16 h, FarPtr a, FarPtr x) { return makeIcon(w, h, 1, 1, a, x, true, hx, hy); }
u16 aCreateCursorIconIndirect(u16, FarPtr p, FarPtr a, FarPtr x) {
    if (!mem::valid(p, kHeader)) return 0;
    return makeIcon(mem::rds16(p + 4), mem::rds16(p + 6), mem::rd8(p + 10), mem::rd8(p + 11), a, x, mem::rd8(p + 10) * mem::rd8(p + 11) == 1,
                    mem::rds16(p), mem::rds16(p + 2));
}
u16 aCopyIcon(u16, u16 h) {
    IconObj* o = iconObj(h);
    if (!o) return 0;
    IconObj copy = *o;
    copy.system = false;
    copy.owner = 0;
    return createIconObj(std::move(copy));
}
u16 aDestroyIcon(u16 h) {
    IconObj* o = iconObj(h);
    if (!o) return 0;
    if (!o->system) drop(h);                         // shared ones may be in use elsewhere
    return 1;
}
u32 aDumpIcon(FarPtr p, FarPtr len, FarPtr xorOut, FarPtr andOut) {
    if (!mem::valid(p, kHeader)) return 0;
    const int w = mem::rds16(p + 4), h = mem::rds16(p + 6);
    if (!sane(w, h, mem::rd8(p + 10), mem::rd8(p + 11))) return 0;
    const u16 an = u16(maskRow(w) * h), xn = u16(mem::rds16(p + 8) * h * mem::rd8(p + 10));
    if (len) mem::wr16(len, u16(kHeader + an + xn));
    if (andOut) mem::wrFar(andOut, p + kHeader);
    if (xorOut) mem::wrFar(xorOut, p + (kHeader + an));
    return make32(an, xn);
}
void aGetInternalIconHeader(FarPtr p, FarPtr out) { std::memmove(mem::ptr(out, kHeader), mem::ptr(p, kHeader), kHeader); }
u32 aIconSize() { return make32(kIconSize, kIconSize); }
// Resource id of the image LoadIcon would take from a group resource.
u16 aGetIconId(u16 hGroup, FarPtr type) {
    std::vector<u8> b = blockBytes(hGroup);
    std::vector<Member> v = groupMembers(b.data(), u32(b.size()), type == FarPtr(0, ::RT_CURSOR));
    const Member* m = best(v, kIconSize);
    return m ? m->id : 0;
}
u16 aLoadIconHandler(u16 hRes, u16) {                // an RT_ICON in memory becomes an icon
    std::vector<u8> b = blockBytes(hRes);
    IconObj o;
    o.img = gdi::decodeIcon(b.data(), u32(b.size()), false);
    toSystemSize(o.img);
    return createIconObj(std::move(o));
}

// ==== metrics, colours, parameters ================================================================
struct Params {                                      // SystemParametersInfo; the defaults of Windows 3.1
    bool loaded = false;
    int beep = 1, threshold1 = 5, threshold2 = 10, speed = 1, border = 3, kbdSpeed = 31, kbdDelay = 2, saverTime = 120, saverOn = 0,
        grid = 0, spacingX = 77, spacingY = 72, titleWrap = 1, menuDrop = 0, dblW = 4, dblH = 4, taskSwitch = 1;
    std::string iconFace = "MS Sans Serif";
    int iconHeight = -11, iconWeight = 400;
} g_par;
Params& params() {
    if (!g_par.loaded) {
        g_par.loaded = true;
        g_par.beep = text::icmp(kernel::profileString("windows", "Beep", "yes"), "no") != 0;
        auto n = [](const char* key, int& v) { v = kernel::profileInt("windows", key, v); };
        n("KeyboardSpeed", g_par.kbdSpeed); n("KeyboardDelay", g_par.kbdDelay);
        n("ScreenSaveTimeOut", g_par.saverTime); n("ScreenSaveActive", g_par.saverOn);
        n("DoubleClickWidth", g_par.dblW); n("DoubleClickHeight", g_par.dblH); n("MenuDropAlignment", g_par.menuDrop);
    }
    return g_par;
}
s16 aGetSystemMetrics(s16 i) { return s16(systemMetric(i)); }
u32 aGetSysColor(s16 i) { return i >= 0 && i <= COLOR_ENDCOLORS ? gdi::sysColor(i) : 0; }
void aSetSysColors(s16 n, FarPtr idx, FarPtr colors) {
    for (int i = 0; i < n; i++) {
        const u16 k = mem::rd16(idx + i * 2);
        if (k <= COLOR_ENDCOLORS) gdi::setSysColor(k, mem::rd32(colors + i * 4) & 0xFFFFFF);
    }
    if (n <= 0) return;
    broadcastSysChange(WM_SYSCOLORCHANGE, 0, 0);
    forEachTopLevel([](Wnd* w) { if (w->visible()) invalidateAll(w); });
}
void aMessageBeep(u16 type) { if (params().beep) platform().beep(type); }
// There is no small heap to run out of; the usual healthy values keep monitors and installers calm.
u16 aGetFreeSystemResources(u16 what) { return what <= GFSR_VALID ? 80 : 0; }

u16 aSystemParametersInfo(u16 action, u16 wp, FarPtr lp, u16 flags) {
    Params& p = params();
    const char* key = nullptr;
    int value = 0;
    std::string str;
    auto set = [&](int& slot, int v, const char* k) { slot = v; key = k; value = v; };
    auto get = [&](int v) { if (!lp) return false; mem::wr16(lp, u16(v)); return true; };
    switch (action) {
    case SPI_GETBEEP: return get(p.beep);
    case SPI_SETBEEP: p.beep = wp != 0; key = "Beep"; str = wp ? "yes" : "no"; break;
    case SPI_GETMOUSE:
        if (!mem::valid(lp, 6)) return 0;
        mem::wr16(lp, u16(p.threshold1)); mem::wr16(lp + 2, u16(p.threshold2)); mem::wr16(lp + 4, u16(p.speed));
        return 1;
    case SPI_SETMOUSE:                               // the Mac's own pointer speed stays as it is
        if (!mem::valid(lp, 6)) return 0;
        p.threshold1 = mem::rds16(lp); p.threshold2 = mem::rds16(lp + 2); p.speed = mem::rds16(lp + 4);
        break;
    case SPI_GETBORDER: return get(p.border);
    case SPI_SETBORDER: set(p.border, std::clamp<int>(wp, 1, 49), "BorderWidth"); break;
    case SPI_GETKEYBOARDSPEED: return get(p.kbdSpeed);
    case SPI_SETKEYBOARDSPEED: set(p.kbdSpeed, std::min<int>(wp, 31), "KeyboardSpeed"); break;
    case SPI_GETKEYBOARDDELAY: return get(p.kbdDelay);
    case SPI_SETKEYBOARDDELAY: set(p.kbdDelay, std::min<int>(wp, 3), "KeyboardDelay"); break;
    case SPI_LANGDRIVER: break;
    case SPI_ICONHORIZONTALSPACING: if (lp) return get(p.spacingX); set(p.spacingX, std::max<int>(wp, 32), "IconSpacing"); break;
    case SPI_ICONVERTICALSPACING: if (lp) return get(p.spacingY); set(p.spacingY, std::max<int>(wp, 32), "IconVerticalSpacing"); break;
    case SPI_GETSCREENSAVETIMEOUT: return get(p.saverTime);
    case SPI_SETSCREENSAVETIMEOUT: set(p.saverTime, wp, "ScreenSaveTimeOut"); break;
    case SPI_GETSCREENSAVEACTIVE: return get(p.saverOn);
    case SPI_SETSCREENSAVEACTIVE: set(p.saverOn, wp != 0, "ScreenSaveActive"); break;
    case SPI_GETGRIDGRANULARITY: return get(p.grid);
    case SPI_SETGRIDGRANULARITY: set(p.grid, wp, "GridGranularity"); break;
    case SPI_SETDESKWALLPAPER: case SPI_SETDESKPATTERN: break;   // the Mac desktop is not ours to change
    case SPI_GETICONTITLEWRAP: return get(p.titleWrap);
    case SPI_SETICONTITLEWRAP: set(p.titleWrap, wp != 0, "IconTitleWrap"); break;
    case SPI_GETMENUDROPALIGNMENT: return get(p.menuDrop);
    case SPI_SETMENUDROPALIGNMENT: set(p.menuDrop, wp != 0, "MenuDropAlignment"); break;
    case SPI_SETDOUBLECLKWIDTH: set(p.dblW, std::clamp<int>(wp, 1, 64), "DoubleClickWidth"); break;
    case SPI_SETDOUBLECLKHEIGHT: set(p.dblH, std::clamp<int>(wp, 1, 64), "DoubleClickHeight"); break;
    case SPI_GETICONTITLELOGFONT: {
        if (!mem::valid(lp, 50)) return 0;
        std::memset(mem::ptr(lp, 50), 0, 50);
        mem::wr16(lp, u16(p.iconHeight));
        mem::wr16(lp + 8, u16(p.iconWeight));
        mem::wr8(lp + 17, 0x22);                     // variable pitch, sans serif
        mem::putStr(lp + 18, p.iconFace, 32);
        return 1;
    }
    case SPI_SETICONTITLELOGFONT:
        if (!lp) { p.iconFace = "MS Sans Serif"; p.iconHeight = -11; p.iconWeight = 400; break; }
        if (!mem::valid(lp, 19)) return 0;
        p.iconHeight = mem::rds16(lp); p.iconWeight = mem::rds16(lp + 8); p.iconFace = mem::str(lp + 18, 31);
        break;
    case SPI_SETDOUBLECLICKTIME: callApi("USER", 20, api::Args().w(wp)); key = "DoubleClickSpeed"; value = wp; break;
    case SPI_SETMOUSEBUTTONSWAP: callApi("USER", 186, api::Args().w(wp)); key = "SwapMouseButtons"; value = wp != 0; break;
    case SPI_GETFASTTASKSWITCH: return get(p.taskSwitch);
    case SPI_SETFASTTASKSWITCH: set(p.taskSwitch, wp != 0, "CoolSwitch"); break;
    default: return 0;
    }
    if (key && (flags & SPIF_UPDATEINIFILE)) kernel::writeProfileString("windows", key, (str.empty() ? std::to_string(value) : str).c_str());
    if (flags & SPIF_SENDWININICHANGE) { api::Scratch s(std::string_view("windows")); broadcastSysChange(WM_WININICHANGE, 0, s.ptr().v); }
    return 1;
}
void aControlPanelInfo(u16 action, u16 wp, FarPtr lp) { aSystemParametersInfo(action, wp, lp, 0); }

// ==== palettes ====================================================================================
u16 aSelectPalette(u16 dc, u16 pal, u16 background) { return u16(callApi("GDI", 361, api::Args().w(dc).w(pal).w(background))); }
u16 aRealizePalette(u16 dc) { return lo16(callApi("GDI", 362, api::Args().w(dc))); }
}  // namespace

// ==== shared ======================================================================================
int collate(std::string_view a, std::string_view b, bool ignoreCase) {
    const size_t n = std::max(a.size(), b.size());
    auto at = [](std::string_view s, size_t i) { return i < s.size() ? u8(s[i]) : u8(0); };
    for (size_t i = 0; i < n; i++)
        if (int d = primary(at(a, i)) - primary(at(b, i))) return d < 0 ? -1 : 1;
    for (size_t i = 0; i < n; i++)
        if (int d = int(text::lower(at(a, i))) - int(text::lower(at(b, i)))) return d < 0 ? -1 : 1;
    if (ignoreCase) return 0;
    for (size_t i = 0; i < n; i++)
        if (int d = int(isUpper(at(a, i))) - int(isUpper(at(b, i)))) return d;
    return 0;
}

u16 loadIcon(HINST16 inst, const ResId& name) {
    if (stockModule(inst)) return name.isInt() ? loadStock(name.id, false) : 0;
    return loadShared(inst, name, false);
}
u16 loadCursor(HINST16 inst, const ResId& name) {
    if (stockModule(inst)) return name.isInt() ? loadStock(name.id, true) : 0;
    return loadShared(inst, name, true);
}
IconObj* iconObj(u16 h) {
    if (!h) return nullptr;
    if (Rec* r = current(h)) return &r->obj;
    if (u16 real = kernel::globalHandle(h); real && real != h)
        if (Rec* r = current(real)) return &r->obj;
    return adopt(h) ? &g_icons[h]->obj : nullptr;
}
u16 createIconObj(IconObj obj) {
    if (!obj.owner && !obj.system) if (Task* t = sched::cur()) obj.owner = t->h;
    if (!obj.img.w || !obj.img.h) { obj.img.w = obj.img.img.w; obj.img.h = obj.img.img.h; }
    return store(std::move(obj));
}
void drawIcon(HDC16 dc, int x, int y, u16 h) {
    IconObj* o = iconObj(h);
    if (!o) return;
    const gdi::IconImage& i = o->img;
    const size_t n = size_t(i.img.w) * size_t(i.img.h);
    if (!i.hasInvert || i.img.w != i.w || i.img.h != i.h || i.xorMono.size() != n) { gdi::drawImage(dc, x, y, i.w, i.h, i.img); return; }
    HostImage solid = i.img;
    const std::vector<u8> inv = i.xorMono;
    const int w = i.w, hgt = i.h;
    for (size_t k = 0; k < n; k++) if (inv[k]) solid.px[k] = 0;
    gdi::drawImage(dc, x, y, w, hgt, solid);
    for (int yy = 0; yy < hgt; yy++)
        for (int xx = 0; xx < w;) {
            int e = xx;
            while (e < w && inv[size_t(yy) * size_t(w) + size_t(e)]) e++;
            if (e > xx) gdi::invertRect(dc, {x + xx, y + yy, x + e, y + yy + 1});
            xx = e > xx ? e : xx + 1;
        }
}

HostCursor hostCursorFor(u16 h) {
    HostCursor c;
    if (!h) { c.shape = CursorShape::None; return c; }
    IconObj* o = iconObj(h);
    if (!o) return c;
    if (o->shape != CursorShape::None) { c.shape = o->shape; return c; }
    const gdi::IconImage& i = o->img;
    if (std::none_of(i.img.px.begin(), i.img.px.end(), [](u32 p) { return p >> 24; })) { c.shape = CursorShape::None; return c; }
    c.shape = CursorShape::Icon;
    c.hotX = i.hotX;
    c.hotY = i.hotY;
    if (i.img.w == i.w && i.img.h == i.h) { c.image = i.img; return c; }
    c.image.w = i.w; c.image.h = i.h;
    for (int y = 0; y < i.h; y++)
        for (int x = 0; x < i.w; x++) c.image.px.push_back(i.img.px[size_t(y * i.img.h / i.h) * size_t(i.img.w) + size_t(x * i.img.w / i.w)]);
    return c;
}

HostImage bestIconImage(Module* m, const ResId* name) {
    if (!m) return {};
    kernel::ResView single;
    for (const NeResource& r : m->resources) {
        if (!r.type.isInt() || (name && !(r.name == *name))) continue;
        if (r.type.id == ::RT_ICON && !single) single = kernel::findResource(m->h, r.type, r.name);
        if (r.type.id != ::RT_GROUP_ICON) continue;
        kernel::ResView g = kernel::findResource(m->h, r.type, r.name);
        if (!g) continue;
        std::vector<Member> v = groupMembers(g.data, g.size, false);
        std::sort(v.begin(), v.end(), [](const Member& a, const Member& b) { return a.w != b.w ? a.w > b.w : a.bpp > b.bpp; });
        for (const Member& x : v)
            if (kernel::ResView i = kernel::findResource(m->h, ResId(::RT_ICON), ResId(x.id)))
                if (gdi::IconImage img = gdi::decodeIcon(i.data, i.size, false); img.img) return img.img;
        break;
    }
    return single ? gdi::decodeIcon(single.data, single.size, false).img : HostImage{};
}

int systemMetric(int i) {
    int w = 0, h = 0;
    switch (i) {
    case SM_CXSCREEN: platform().screenSize(w, h); return w;
    case SM_CYSCREEN: platform().screenSize(w, h); return h;
    case SM_CXVSCROLL: case SM_CYHSCROLL: case SM_CYVTHUMB: case SM_CXHTHUMB: case SM_CYVSCROLL: case SM_CXHSCROLL: return kScrollSize;
    case SM_CYCAPTION: return captionHeight();
    case SM_CXBORDER: case SM_CYBORDER: return 1;
    case SM_CXDLGFRAME: case SM_CYDLGFRAME: case SM_CXFRAME: case SM_CYFRAME: return 0;   // native frames have no sides
    case SM_CXICON: case SM_CYICON: case SM_CXCURSOR: case SM_CYCURSOR: return kIconSize;
    case SM_CYMENU: return compat::has("menu-height") ? 18 : 0;   // lives in the menu bar
    case SM_CXFULLSCREEN: return platform().workArea().w();
    case SM_CYFULLSCREEN: return platform().workArea().h() - captionHeight();
    case SM_MOUSEPRESENT: return 1;
    case SM_SWAPBUTTON: return buttonsSwapped();
    case SM_CXMIN: case SM_CXMINTRACK: return 100;
    case SM_CYMIN: case SM_CYMINTRACK: return captionHeight();
    case SM_CXSIZE: case SM_CYSIZE: return 18;
    case SM_CXDOUBLECLK: return params().dblW;
    case SM_CYDOUBLECLK: return params().dblH;
    case SM_CXICONSPACING: return params().spacingX;
    case SM_CYICONSPACING: return params().spacingY;
    case SM_MENUDROPALIGNMENT: return params().menuDrop;
    default: return 0;
    }
}

void resTaskExit(Task& t) {
    std::vector<u16> dead;
    for (auto& [h, r] : g_icons) {
        if (r->key.empty()) { if (!r->obj.system && r->obj.owner == t.h) dead.push_back(h); continue; }
        const std::string from = r->key.substr(0, r->key.find('|'));
        const auto& mods = kernel::modules();
        if (std::none_of(mods.begin(), mods.end(), [&](const Module* m) { return m->dosPath == from || m->name == from; })) dead.push_back(h);
    }
    for (u16 h : dead) drop(h);
    miscTaskExit(t);
}

void registerResApi(api::ModuleDef& m) {
    m.fn(51, "BEAR51", &aIsTwoByteCharPrefix);
    m.fn(72, "SETRECT", &aSetRect);
    m.fn(73, "SETRECTEMPTY", &aSetRectEmpty);
    m.fn(74, "COPYRECT", &aCopyRect);
    m.fn(75, "ISRECTEMPTY", &aIsRectEmpty);
    m.fn(76, "PTINRECT", &aPtInRect);
    m.fn(77, "OFFSETRECT", &aOffsetRect);
    m.fn(78, "INFLATERECT", &aInflateRect);
    m.fn(79, "INTERSECTRECT", &aIntersectRect);
    m.fn(80, "UNIONRECT", &aUnionRect);
    m.fn(81, "FILLRECT", &aFillRect);
    m.fn(82, "INVERTRECT", &aInvertRect);
    m.fn(83, "FRAMERECT", &aFrameRect);
    m.fn(84, "DRAWICON", &aDrawIcon);
    m.fn(85, "DRAWTEXT", &aDrawText);
    m.fn(86, "BEAR86", &aIconSize);
    m.fn(104, "MESSAGEBEEP", &aMessageBeep);
    m.fn(173, "LOADCURSOR", &aLoadCursor);
    m.fn(174, "LOADICON", &aLoadIcon);
    m.fn(175, "LOADBITMAP", &aLoadBitmap);
    m.fn(176, "LOADSTRING", &aLoadString);
    m.fn(179, "GETSYSTEMMETRICS", &aGetSystemMetrics);
    m.fn(180, "GETSYSCOLOR", &aGetSysColor);
    m.fn(181, "SETSYSCOLORS", &aSetSysColors);
    m.fn(185, "GRAYSTRING", &aGrayString);
    m.fn(196, "TABBEDTEXTOUT", &aTabbedTextOut);
    m.fn(197, "GETTABBEDTEXTEXTENT", &aGetTabbedTextExtent);
    m.fn(244, "EQUALRECT", &aEqualRect);
    m.fn(273, "CONTROLPANELINFO", &aControlPanelInfo);
    m.fn(282, "SELECTPALETTE", &aSelectPalette);
    m.fn(283, "REALIZEPALETTE", &aRealizePalette);
    m.fn(284, "GETFREESYSTEMRESOURCES", &aGetFreeSystemResources);
    m.fn(368, "COPYICON", &aCopyIcon);
    m.fn(369, "COPYCURSOR", &aCopyIcon);
    m.fn(372, "GETINTERNALICONHEADER", &aGetInternalIconHeader);
    m.fn(373, "SUBTRACTRECT", &aSubtractRect);
    m.fn(406, "CREATECURSOR", &aCreateCursor);
    m.fn(407, "CREATEICON", &aCreateIcon);
    m.fn(408, "CREATECURSORICONINDIRECT", &aCreateCursorIconIndirect);
    m.raw(420, "_WSPRINTF", 0, aWsprintf);
    m.fn(421, "WVSPRINTF", &aWvsprintf);
    m.fn(430, "LSTRCMP", &aLstrcmp);
    m.fn(431, "ANSIUPPER", &aAnsiUpper);
    m.fn(432, "ANSILOWER", &aAnsiLower);
    m.fn(433, "ISCHARALPHA", &aIsCharAlpha);
    m.fn(434, "ISCHARALPHANUMERIC", &aIsCharAlphaNumeric);
    m.fn(435, "ISCHARUPPER", &aIsCharUpper);
    m.fn(436, "ISCHARLOWER", &aIsCharLower);
    m.fn(437, "ANSIUPPERBUFF", &aAnsiUpperBuff);
    m.fn(438, "ANSILOWERBUFF", &aAnsiLowerBuff);
    m.fn(455, "GETICONID", &aGetIconId);
    m.fn(456, "LOADICONHANDLER", &aLoadIconHandler);
    m.fn(457, "DESTROYICON", &aDestroyIcon);
    m.fn(458, "DESTROYCURSOR", &aDestroyIcon);
    m.fn(459, "DUMPICON", &aDumpIcon);
    m.fn(466, "DRAWFOCUSRECT", &aDrawFocusRect);
    m.raw(470, "STRINGFUNC", 0, aStringFunc);
    m.fn(471, "LSTRCMPI", &aLstrcmpi);
    m.fn(472, "ANSINEXT", &aAnsiNext);
    m.fn(473, "ANSIPREV", &aAnsiPrev);
    m.fn(483, "SYSTEMPARAMETERSINFO", &aSystemParametersInfo);
    registerMiscApi(m);
}
}  // namespace user
