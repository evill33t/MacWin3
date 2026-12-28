// Windows metafiles: recording, storage in global memory or on disk, enumeration and playback.
//
// A metafile handle is a global memory handle, as programs expect that pass it to GlobalSize or treat
// the result of GetMetaFileBits as the same block. Memory metafiles hold header and records. Metafiles
// on disk hold only a header of type 2, followed by the DOS path.
#include <algorithm>

#include "common/win16_consts.h"
#include "gdi/palette.h"
#include "gdi/raster_internal.h"
#include "kernel/module.h"
#include "kernel/kernel_internal.h"

namespace gdi {
using namespace win16;

struct MetaRecorder {
    std::vector<u8> records;                 // everything after the header
    u32 maxRecord = 0;                       // words
    std::string path;                        // DOS path of a disk metafile
    struct Slot { std::vector<u16> what; u32 used = 0; };   // creation record: function, parameters
    std::vector<Slot> slots;
    u32 clock = 0;
    bool nested = false;                     // SaveDC was recorded, so any object may come back
    int selected[4] = {-1, -1, -1, -1};      // slot of the current pen, brush, font, palette

    void put(u16 func, const u16* p, size_t n) {
        auto w = [&](u32 v) { records.push_back(u8(v)); records.push_back(u8(v >> 8)); };
        u32 size = u32(n) + 3;
        records.reserve(records.size() + size_t(size) * 2);
        w(lo16(size));
        w(hi16(size));
        w(func);
        for (size_t i = 0; i < n; i++) w(p[i]);
        maxRecord = std::max(maxRecord, size);
    }
};

namespace {

constexpr u32 kHeader = 18, kPlaceable = 22;
constexpr u16 kNoObject = 0xFFFF;            // keeps the slot of an object that could not be created

u16 le16(const u8* p) { return u16(p[0] | p[1] << 8); }
u32 le32(const u8* p) { return u32(le16(p)) | u32(le16(p + 2)) << 16; }
void set16(u8* p, u32 v) { p[0] = u8(v); p[1] = u8(v >> 8); }
void set32(u8* p, u32 v) { set16(p, v); set16(p + 2, v >> 16); }

// Bytes of a placeable header in front of the metafile, or 0.
size_t placeableSize(const u8* p, size_t n) { return n >= kPlaceable + kHeader && le32(p) == 0x9AC6CDD7u ? kPlaceable : 0; }
bool goodHeader(const u8* p, size_t n) {
    return n >= kHeader && (le16(p) == 1 || le16(p) == 2) && le16(p + 2) == 9 && (le16(p + 4) == 0x0300 || le16(p + 4) == 0x0100);
}

// ---- storage -------------------------------------------------------------------------------------
// GDI owns metafiles, so that one on the clipboard outlives the program that made it.
u16 newBlock(const u8* p, u32 n) {
    Module* gdi = kernel::findModule("GDI");
    u16 h = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_SHARE, n, gdi ? gdi->h : 0);
    if (!h) return 0;
    FarPtr q = kernel::globalLock(h);
    if (q) std::memcpy(mem::hugePtr(q, n), p, n);
    kernel::globalUnlock(h);
    return q ? h : u16(0);
}
bool blockBytes(u16 h, std::vector<u8>& out) {
    u32 n = h ? kernel::globalSize(h) : 0;
    if (n < kHeader) return false;
    FarPtr p = kernel::globalLock(h);
    if (!p) return false;
    const u8* b = mem::hugePtr(p, n);
    out.assign(b, b + n);
    kernel::globalUnlock(h);
    return true;
}
std::string diskPath(const std::vector<u8>& b) {
    return {b.begin() + kHeader, std::find(b.begin() + kHeader, b.end(), u8(0))};
}
// Header and records of any metafile handle, whatever its storage.
bool loadMeta(u16 h, std::vector<u8>& out) {
    if (!blockBytes(h, out) || !goodHeader(out.data(), out.size())) return false;
    if (le16(&out[0]) == 1) {
        u32 n = le32(&out[6]);               // the block may be larger than the metafile
        if (n >= 12 && u64(n) * 2 < out.size()) out.resize(size_t(n) * 2);
        return true;
    }
    std::string path = diskPath(out);
    if (path.empty() || !vfs::readAll(path, out)) return false;
    if (size_t skip = placeableSize(out.data(), out.size())) out.erase(out.begin(), out.begin() + long(skip));
    if (!goodHeader(out.data(), out.size())) return false;
    set16(&out[0], 1);
    return true;
}
bool saveMeta(const std::string& path, const std::vector<u8>& data) {
    int fh = vfs::create(path, 0);
    if (fh < 0) return false;
    bool ok = vfs::write(fh, data.data(), u32(data.size())) == int(data.size());
    vfs::close(fh);
    return ok;
}
u16 diskHandle(const std::string& path, const std::vector<u8>& data) {
    std::vector<u8> b(data.begin(), data.begin() + kHeader);
    set16(&b[0], 2);
    b.insert(b.end(), path.begin(), path.end());
    b.push_back(0);
    return newBlock(b.data(), u32(b.size()));
}

// ---- playback ------------------------------------------------------------------------------------
struct PlayContext {                         // one per PlayMetaFile or EnumMetaFile in progress
    HDC16 hdc;
    std::optional<Region> clip;              // what "no clip region" means while playing
    size_t savedDepth;
};
std::vector<PlayContext*> g_playing;
PlayContext* contextOf(HDC16 hdc) {
    for (size_t i = g_playing.size(); i-- > 0;) if (g_playing[i]->hdc == hdc) return g_playing[i];
    return nullptr;
}

u32 call(u16 ordinal, const api::Args& a) {
    static std::unordered_map<u16, FarPtr> cache;
    FarPtr& p = cache[ordinal];
    if (!p) p = api::lookup("GDI", ordinal);
    return p ? api::callFar(p, a) : 0;
}

// Guest copy of record data, of any size.
class GuestCopy {
public:
    GuestCopy(const u8* p, size_t n, size_t room = 0) {
        size_t total = std::max({n, room, size_t(2)});
        h_ = kernel::globalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, u32(total));
        ptr_ = h_ ? kernel::globalLock(h_) : FarPtr();
        if (ptr_ && n) std::memcpy(mem::hugePtr(ptr_, u32(n)), p, n);
    }
    ~GuestCopy() { if (h_) { kernel::globalUnlock(h_); kernel::globalFree(h_); } }
    GuestCopy(const GuestCopy&) = delete;
    FarPtr ptr(u32 off = 0) const { return off ? mem::hugeAdd(ptr_, off) : ptr_; }
    u16 handle() const { return h_; }
    explicit operator bool() const { return bool(ptr_); }
private:
    u16 h_ = 0;
    FarPtr ptr_;
};

// Distance from a packed DIB to its bits, 0 when malformed.
u32 dibBits(const u8* p, size_t n, u16 usage) {
    if (n < 12) return 0;
    u32 hdr = le32(p);
    if (hdr != 12 && (hdr < 40 || hdr > 256)) return 0;
    if (n < hdr) return 0;
    u32 bpp = hdr == 12 ? le16(p + 10) : le16(p + 14), used = hdr == 12 ? 0 : le32(p + 32);
    u32 colors = bpp <= 8 ? (used ? std::min(used, 1u << bpp) : 1u << bpp) : (hdr == 12 ? 0 : std::min(used, 256u));
    u32 off = hdr + colors * (usage == DIB_PAL_COLORS ? 2 : hdr == 12 ? 3 : 4);
    if (hdr != 12 && le32(p + 16) == 3 && hdr == 40) off += 12;       // BI_BITFIELDS masks
    return off <= n ? off : 0;
}

class Player {
public:
    Player(HDC16 hdc, std::vector<u16>& table) : hdc_(hdc), table_(table) {}

    // rec points at the size field. Returns false when the DC is gone.
    bool play(const u8* rec, size_t bytes);

private:
    HDC16 hdc_;
    std::vector<u16>& table_;
    const u8* d_ = nullptr;                  // parameters
    size_t n_ = 0;                           // their number of words

    u16 p(size_t i) const { return i < n_ ? le16(d_ + i * 2) : u16(0); }
    u32 dw(size_t i) const { return make32(p(i), p(i + 1)); }
    u16 object(size_t i) const { return p(i) < table_.size() ? table_[p(i)] : u16(0); }
    std::string chars(size_t word, size_t count) const {
        if (word > n_) return {};
        count = std::min(count, (n_ - word) * 2);
        return {reinterpret_cast<const char*>(d_ + word * 2), count};
    }
    void add(u16 h) {
        if (!h) h = kNoObject;
        for (u16& t : table_) if (!t) { t = h; return; }
        table_.push_back(h);
    }
    // Plain calls take their arguments from the record in reverse order.
    void reversed(u16 ordinal, size_t count) {
        api::Args a;
        a.w(hdc_);
        for (size_t i = count; i-- > 0;) a.w(p(i));
        call(ordinal, a);
    }
    void withData(u16 ordinal, size_t word, size_t room, u16 lead, bool hasLead) {   // xxx([h,] pointer)
        GuestCopy g(d_ + word * 2, word < n_ ? (n_ - word) * 2 : 0, room);
        api::Args a;
        if (hasLead) a.w(lead);
        if (g) add(u16(call(ordinal, a.p(g.ptr()))));
        else add(0);
    }
    void poly(u16 ordinal);
    void polyPolygon();
    void selectClip(u16 region);
    void deleteEntry(u16 index);
    void patternBrush(bool dib);
    void region();
    void bitmapBlt(bool stretched, bool dib);
    void textOut();
    void extText();
};

void Player::poly(u16 ordinal) {
    size_t n = p(0);
    if (n < 2 || n_ < 1 + n * 2) return;
    GuestCopy g(d_ + 2, n * 4);
    if (g) call(ordinal, api::Args().w(hdc_).p(g.ptr()).w(u16(n)));
}
void Player::polyPolygon() {
    size_t n = p(0), total = 0;
    if (!n || n_ < 1 + n) return;
    for (size_t i = 0; i < n; i++) total += p(1 + i);
    if (n_ < 1 + n + total * 2) return;
    GuestCopy counts(d_ + 2, n * 2), pts(d_ + 2 + n * 2, total * 4);
    if (counts && pts) call(450, api::Args().w(hdc_).p(pts.ptr()).p(counts.ptr()).w(u16(n)));
}
void Player::selectClip(u16 region) {
    if (region) { call(44, api::Args().w(hdc_).w(region)); return; }
    // "No clipping" inside a picture must not escape the area the program gave it.
    PlayContext* c = contextOf(hdc_);
    Dc* dc = dcPtr(hdc_);
    if (c && c->clip && dc && !isMeta(*dc)) dc->s.clip = c->clip;
    else call(44, api::Args().w(hdc_).w(0));
}
void Player::deleteEntry(u16 index) {
    if (index >= table_.size() || !table_[index]) return;
    u16 h = std::exchange(table_[index], u16(0));
    Dc* dc = dcPtr(hdc_);
    if (!dc) return;
    // An object must leave the DC before it can go away.
    if (dc->s.pen == h) selectObject(hdc_, stock(BLACK_PEN));
    if (dc->s.brush == h) selectObject(hdc_, stock(WHITE_BRUSH));
    if (dc->s.font == h) selectObject(hdc_, stock(SYSTEM_FONT));
    if (dc->s.palette == h) selectPalette(hdc_, stock(DEFAULT_PALETTE), false);
    deleteObject(h);
}
void Player::patternBrush(bool dib) {
    if (!dib) {                              // 3.0: BITMAP, 18 unused bytes, device bits
        u16 w = p(1), h = p(2), wb = p(3), fmt = p(4);
        size_t bits = 16 * 2, need = size_t(wb) * h;
        if (!w || !h || n_ * 2 < bits + need) { add(0); return; }
        GuestCopy g(d_ + bits, need);
        u16 bmp = g ? u16(call(48, api::Args().w(w).w(h).w(fmt & 255).w(fmt >> 8).p(g.ptr()))) : u16(0);
        add(bmp ? u16(call(60, api::Args().w(bmp))) : u16(0));
        if (bmp) deleteObject(bmp);
        return;
    }
    u16 type = p(0), usage = p(1);
    if (n_ < 8) { add(0); return; }
    if (type == BS_PATTERN) {                // a device bitmap originally; monochrome ones take the text colours
        HGDIOBJ16 bmp = ddbFromDib(d_ + 4, u32(n_ * 2 - 4), usage, dcPtr(hdc_));
        add(bmp ? u16(call(60, api::Args().w(bmp))) : u16(0));
        if (bmp) deleteObject(bmp);
        return;
    }
    GuestCopy g(d_ + 4, n_ * 2 - 4);
    add(g ? u16(call(445, api::Args().w(g.handle()).w(usage))) : u16(0));
}
void Player::region() {
    // Region object: 11 header words, then scans of {count, top, bottom, count x-coordinates, count}.
    size_t at = 11;
    std::vector<Rect> rects;
    for (int scan = p(5); scan > 0 && at + 3 < n_; scan--) {
        size_t count = p(at);
        s16 top = s16(p(at + 1)), bottom = s16(p(at + 2));
        if (at + 3 + count > n_) break;
        for (size_t i = 0; i + 1 < count; i += 2) {
            Rect r{s16(p(at + 3 + i)), top, s16(p(at + 4 + i)), bottom};
            if (!r.empty()) rects.push_back(r);
        }
        at += count + 4;
    }
    add(createRegion(Region::fromRects(std::move(rects))));
}
void Player::bitmapBlt(bool stretched, bool dib) {
    const u32 rop = dw(0);
    size_t at = 2;
    s16 sw = 0, sh = 0;
    if (stretched) { sh = s16(p(at)); sw = s16(p(at + 1)); at += 2; }
    s16 ys = s16(p(at)), xs = s16(p(at + 1));
    at += 2;
    const bool noBitmap = n_ == (stretched ? 11u : 9u);     // one spare word stands for the source DC
    if (noBitmap) at++;
    s16 h = s16(p(at)), w = s16(p(at + 1)), yd = s16(p(at + 2)), xd = s16(p(at + 3));
    at += 4;
    if (!stretched) { sw = w; sh = h; }
    if (noBitmap || at >= n_) { call(29, api::Args().w(hdc_).w(u16(xd)).w(u16(yd)).w(u16(w)).w(u16(h)).d(rop)); return; }
    HGDIOBJ16 bmp = 0;
    if (dib) {
        bmp = ddbFromDib(d_ + at * 2, u32((n_ - at) * 2), DIB_RGB_COLORS, dcPtr(hdc_));
    } else {                                 // BITMAP structure without the pointer, then device bits
        u16 bw = p(at + 1), bh = p(at + 2), wb = p(at + 3), fmt = p(at + 4);
        size_t need = size_t(wb) * bh;
        if (bw && bh && n_ * 2 >= (at + 5) * 2 + need) {
            GuestCopy g(d_ + (at + 5) * 2, need);
            if (g) bmp = u16(call(48, api::Args().w(bw).w(bh).w(fmt & 255).w(fmt >> 8).p(g.ptr())));
        }
    }
    if (!bmp) return;
    if (u16 mdc = u16(call(52, api::Args().w(hdc_)))) {
        u16 old = selectObject(mdc, bmp);
        call(35, api::Args().w(hdc_).w(u16(xd)).w(u16(yd)).w(u16(w)).w(u16(h)).w(mdc).w(u16(xs)).w(u16(ys)).w(u16(sw)).w(u16(sh)).d(rop));
        selectObject(mdc, old);
        deleteDC(mdc);
    }
    deleteObject(bmp);
}
void Player::textOut() {
    size_t count = p(0), words = (count + 1) / 2;
    if (n_ < words + 3) return;
    std::string s = chars(1, count);
    if (Dc* dc = dcPtr(hdc_)) extTextOut(*dc, s16(p(words + 2)), s16(p(words + 1)), 0, nullptr, s, nullptr);
}
void Player::extText() {
    s16 y = s16(p(0)), x = s16(p(1));
    size_t count = p(2), at = 4;
    u16 options = p(3);
    Rect r;
    bool rect = options & (ETO_OPAQUE | ETO_CLIPPED);
    if (rect) { r = {s16(p(4)), s16(p(5)), s16(p(6)), s16(p(7))}; at = 8; }
    size_t words = (count + 1) / 2;
    if (n_ < at + words) return;
    std::string s = chars(at, count);
    at += words;
    std::vector<s16> dx;
    if (count && n_ >= at + count) for (size_t i = 0; i < count; i++) dx.push_back(s16(p(at + i)));
    if (Dc* dc = dcPtr(hdc_)) extTextOut(*dc, x, y, options, rect ? &r : nullptr, s, dx.empty() ? nullptr : dx.data());
}

bool Player::play(const u8* rec, size_t bytes) {
    Dc* dc = dcPtr(hdc_);
    if (!dc) return false;
    if (bytes < 6) return true;
    const u16 func = le16(rec + 4);
    d_ = rec + 6;
    n_ = (bytes - 6) / 2;
    api::Args a;
    switch (func) {
    case 0: break;
    // state
    case META_SAVEDC: call(30, a.w(hdc_)); break;
    case META_RESTOREDC: {
        // Never beyond the state the picture started with.
        s16 level = s16(p(0));
        PlayContext* c = contextOf(hdc_);
        int target = level < 0 ? int(dc->saved.size()) + level + 1 : level;
        if (!c || target > int(c->savedDepth)) call(39, a.w(hdc_).w(p(0)));
        break;
    }
    case META_SETBKMODE: reversed(2, 1); break;
    case META_SETMAPMODE: reversed(3, 1); break;
    case META_SETROP2: reversed(4, 1); break;
    case META_SETRELABS: reversed(5, 1); break;
    case META_SETPOLYFILLMODE: reversed(6, 1); break;
    case META_SETSTRETCHBLTMODE: reversed(7, 1); break;
    case META_SETTEXTCHAREXTRA: reversed(8, 1); break;
    case META_SETTEXTALIGN: reversed(346, 1); break;
    case META_SETTEXTJUSTIFICATION: reversed(10, 2); break;
    case META_SETWINDOWORG: reversed(11, 2); break;
    case META_SETWINDOWEXT: reversed(12, 2); break;
    case META_SETVIEWPORTORG: reversed(13, 2); break;
    case META_SETVIEWPORTEXT: reversed(14, 2); break;
    case META_OFFSETWINDOWORG: reversed(15, 2); break;
    case META_SCALEWINDOWEXT: reversed(16, 4); break;
    case META_OFFSETVIEWPORTORG: reversed(17, 2); break;
    case META_SCALEVIEWPORTEXT: reversed(18, 4); break;
    case META_SETBKCOLOR: call(1, a.w(hdc_).d(dw(0))); break;
    case META_SETTEXTCOLOR: call(9, a.w(hdc_).d(dw(0))); break;
    case META_SETMAPPERFLAGS: call(349, a.w(hdc_).d(dw(0))); break;
    // clipping
    case META_OFFSETCLIPRGN: reversed(32, 2); break;
    case META_EXCLUDECLIPRECT: reversed(21, 4); break;
    case META_INTERSECTCLIPRECT: reversed(22, 4); break;
    case META_SELECTCLIPREGION: {
        u16 h = object(0);
        selectClip(as<RegionObj>(h, ObjType::Region) ? h : u16(0));
        break;
    }
    // objects
    case META_CREATEPENINDIRECT: withData(62, 0, 10, 0, false); break;
    case META_CREATEBRUSHINDIRECT: withData(50, 0, 8, 0, false); break;
    case META_CREATEFONTINDIRECT: withData(57, 0, 50, 0, false); break;
    case META_CREATEPALETTE: withData(360, 0, 8, 0, false); break;
    case META_DIBCREATEPATTERNBRUSH: patternBrush(true); break;
    case META_CREATEPATTERNBRUSH: patternBrush(false); break;
    case META_CREATEREGION: region(); break;
    case META_CREATEBRUSH: case META_CREATEBITMAP: case META_CREATEBITMAPINDIRECT: add(0); break;   // never defined further
    case META_SELECTOBJECT: {
        u16 h = object(0);
        if (as<RegionObj>(h, ObjType::Region)) selectClip(h);
        else if (h && h != kNoObject) selectObject(hdc_, h);
        break;
    }
    case META_DELETEOBJECT: deleteEntry(p(0)); break;
    // palettes
    case META_SELECTPALETTE: if (u16 h = object(0)) selectPalette(hdc_, h, false); break;
    case META_REALIZEPALETTE: realizePalette(hdc_); break;
    case META_RESIZEPALETTE: call(368, a.w(dc->s.palette).w(p(0))); break;
    case META_SETPALENTRIES:
    case META_ANIMATEPALETTE:
        if (n_ > 2 && dc->s.palette) {
            GuestCopy g(d_ + 4, n_ * 2 - 4, size_t(p(1)) * 4);
            if (g) call(func == META_SETPALENTRIES ? 364 : 367, a.w(dc->s.palette).w(p(0)).w(p(1)).p(g.ptr()));
        }
        break;
    // figures
    case META_LINETO: reversed(19, 2); break;
    case META_MOVETO: reversed(20, 2); break;
    case META_ARC: reversed(23, 8); break;
    case META_ELLIPSE: reversed(24, 4); break;
    case META_PIE: reversed(26, 8); break;
    case META_RECTANGLE: reversed(27, 4); break;
    case META_ROUNDRECT: reversed(28, 6); break;
    case META_CHORD: reversed(348, 8); break;
    case META_POLYGON: poly(36); break;
    case META_POLYLINE: poly(37); break;
    case META_POLYPOLYGON: polyPolygon(); break;
    case META_FLOODFILL: call(25, a.w(hdc_).w(p(3)).w(p(2)).d(dw(0))); break;
    case META_EXTFLOODFILL: call(372, a.w(hdc_).w(p(4)).w(p(3)).d(dw(1)).w(p(0))); break;
    case META_SETPIXEL: call(31, a.w(hdc_).w(p(3)).w(p(2)).d(dw(0))); break;
    case META_FILLREGION:
    case META_FRAMEREGION:
    case META_INVERTREGION:
    case META_PAINTREGION: {
        u16 rgn = object(0);
        if (!as<RegionObj>(rgn, ObjType::Region)) break;
        if (func == META_FILLREGION) call(40, a.w(hdc_).w(rgn).w(object(1)));
        else if (func == META_FRAMEREGION) call(41, a.w(hdc_).w(rgn).w(object(1)).w(p(3)).w(p(2)));
        else call(func == META_INVERTREGION ? 42 : 43, a.w(hdc_).w(rgn));
        break;
    }
    // text
    case META_TEXTOUT: textOut(); break;
    case META_EXTTEXTOUT: extText(); break;
    case META_DRAWTEXT: {                    // format, count, rectangle, string
        Rect r{s16(p(2)), s16(p(3)), s16(p(4)), s16(p(5))};
        drawText(hdc_, chars(6, p(1)), r, u16(p(0) & ~DT_CALCRECT));
        break;
    }
    // bitmaps
    case META_PATBLT: call(29, a.w(hdc_).w(p(5)).w(p(4)).w(p(3)).w(p(2)).d(dw(0))); break;
    case META_BITBLT: bitmapBlt(false, false); break;
    case META_STRETCHBLT: bitmapBlt(true, false); break;
    case META_DIBBITBLT: bitmapBlt(false, true); break;
    case META_DIBSTRETCHBLT: bitmapBlt(true, true); break;
    case META_SETDIBTODEV:
    case META_STRETCHDIB: {
        const bool toDev = func == META_SETDIBTODEV;
        const size_t at = toDev ? 9 : 11;
        const u16 usage = toDev ? p(0) : p(2);
        if (n_ <= at) {                      // no picture: only possible for raster operations without source
            if (!toDev) call(29, a.w(hdc_).w(p(10)).w(p(9)).w(p(8)).w(p(7)).d(dw(0)));
            break;
        }
        const u8* dib = d_ + at * 2;
        size_t size = (n_ - at) * 2;
        u32 bits = dibBits(dib, size, usage);
        if (!bits) break;
        GuestCopy g(dib, size);
        if (!g) break;
        a.w(hdc_);
        if (toDev) for (size_t i : {8, 7, 6, 5, 4, 3, 2, 1}) a.w(p(i));
        else for (size_t i : {10, 9, 8, 7, 6, 5, 4, 3}) a.w(p(i));
        a.p(g.ptr(bits)).p(g.ptr()).w(usage);
        if (!toDev) a.d(dw(0));
        call(toDev ? 443 : 439, a);
        break;
    }
    // Printer control belongs to the program that prints, not to the picture.
    case META_ESCAPE: case META_STARTPAGE: case META_ENDPAGE: case META_ABORTDOC: case META_ENDDOC: case META_RESETDC: case META_STARTDOC: break;
    default: LOG("gdi", "metafile record %04X ignored", func); break;
    }
    return dcPtr(hdc_) != nullptr;
}

// What a playback has to put back: objects, clip region and saved states.
class PlayScope {
public:
    explicit PlayScope(HDC16 hdc) {
        ctx_.hdc = hdc;
        if (Dc* dc = dcPtr(hdc)) {
            pen_ = dc->s.pen; brush_ = dc->s.brush; font_ = dc->s.font; palette_ = dc->s.palette;
            ctx_.clip = dc->s.clip;
            ctx_.savedDepth = dc->saved.size();
        }
        g_playing.push_back(&ctx_);
    }
    ~PlayScope() {
        g_playing.erase(std::remove(g_playing.begin(), g_playing.end(), &ctx_), g_playing.end());
        Dc* dc = dcPtr(ctx_.hdc);
        if (dc && !isMeta(*dc)) {
            dc->s.pen = pen_; dc->s.brush = brush_; dc->s.font = font_; dc->s.palette = palette_;
            dc->s.clip = ctx_.clip;
        } else if (dc) {
            for (u16 h : {pen_, brush_, font_}) if (h) selectObject(ctx_.hdc, h);
            dc->s.palette = palette_;
        }
        if (dc && dc->saved.size() > ctx_.savedDepth) dc->saved.resize(ctx_.savedDepth);
        for (u16 h : table) if (h && h != kNoObject) deleteObject(h);
    }
    PlayScope(const PlayScope&) = delete;
    std::vector<u16> table;
private:
    PlayContext ctx_{};
    HGDIOBJ16 pen_ = 0, brush_ = 0, font_ = 0, palette_ = 0;
};

// Calls f(record, bytes) for every complete record until it returns false.
template <class F> bool eachRecord(const std::vector<u8>& m, F f) {
    size_t at = kHeader;
    while (at + 6 <= m.size()) {
        u64 bytes = u64(le32(&m[at])) * 2;
        if (bytes < 6 || at + bytes > m.size() || !le16(&m[at + 4])) return true;
        if (!f(&m[at], size_t(bytes))) return false;
        at += size_t(bytes);
    }
    return true;
}
bool playBytes(HDC16 hdc, const std::vector<u8>& m) {
    if (!dcPtr(hdc)) return false;
    PlayScope scope(hdc);
    scope.table.assign(std::min<size_t>(le16(&m[10]), 0x4000), 0);
    Player pl(hdc, scope.table);
    return eachRecord(m, [&](const u8* r, size_t n) { return pl.play(r, n); });
}

// ---- exports -------------------------------------------------------------------------------------
std::string pathArg(FarPtr p) { return p && mem::valid(p) ? vfs::fullPath(mem::str(p, 260)) : std::string(); }

u16 CreateMetaFile(FarPtr file) {
    auto d = std::make_unique<Dc>();
    d->kind = DcKind::Meta;
    d->meta = std::make_shared<MetaRecorder>();
    d->meta->path = pathArg(file);
    if (file && !d->meta->path.empty() && !saveMeta(d->meta->path, {})) return 0;     // must be writable
    setDefaults(d->s, false);
    return addObj(std::move(d));
}
u16 CloseMetaFile(u16 hdc) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !isMeta(*dc) || !dc->meta) return 0;
    std::shared_ptr<MetaRecorder> r = dc->meta;
    deleteDC(hdc);
    r->put(0, nullptr, 0);
    std::vector<u8> m(kHeader);
    set16(&m[0], 1);
    set16(&m[2], 9);
    set16(&m[4], 0x0300);
    set32(&m[6], u32((kHeader + r->records.size()) / 2));
    set16(&m[10], u32(r->slots.size()));
    set32(&m[12], r->maxRecord);
    m.insert(m.end(), r->records.begin(), r->records.end());
    if (r->path.empty()) return newBlock(m.data(), u32(m.size()));
    return saveMeta(r->path, m) ? diskHandle(r->path, m) : u16(0);
}
u16 IsValidMetaFile(u16 h) {
    std::vector<u8> b;
    return blockBytes(h, b) && goodHeader(b.data(), b.size());
}
u16 DeleteMetaFile(u16 h) { return IsValidMetaFile(h) && !kernel::globalFree(h); }
u16 GetMetaFile(FarPtr file) {
    std::string path = pathArg(file);
    std::vector<u8> m;
    if (path.empty() || !vfs::readAll(path, m)) return 0;
    if (size_t skip = placeableSize(m.data(), m.size())) m.erase(m.begin(), m.begin() + long(skip));
    return goodHeader(m.data(), m.size()) ? diskHandle(path, m) : u16(0);
}
u16 CopyMetaFile(u16 h, FarPtr file) {
    std::vector<u8> m;
    if (!loadMeta(h, m)) return 0;
    std::string path = pathArg(file);
    if (path.empty()) return newBlock(m.data(), u32(m.size()));
    return saveMeta(path, m) ? diskHandle(path, m) : u16(0);
}
u16 GetMetaFileBits(u16 h) {
    std::vector<u8> m;
    if (!loadMeta(h, m)) return 0;
    FarPtr p = kernel::globalLock(h);
    bool memory = mem::rd16(p) == 1;
    kernel::globalUnlock(h);
    if (memory) return h;                    // the handle changes its meaning, not its value
    u16 bits = newBlock(m.data(), u32(m.size()));
    if (bits) kernel::globalFree(h);
    return bits;
}
u16 SetMetaFileBits(u16 h) { return IsValidMetaFile(h) ? h : u16(0); }
u16 SetMetaFileBitsBetter(u16 h) {           // the block passes from the program to GDI
    std::vector<u8> m;
    if (!blockBytes(h, m) || !goodHeader(m.data(), m.size())) return 0;
    // Programs keep using the handle they passed in; only its lifetime is GDI's business from now on.
    if (Module* gdi = kernel::findModule("GDI")) kernel::setBlockOwner(h, gdi->h);
    return h;
}
u16 PlayMetaFile(u16 hdc, u16 h) {
    std::vector<u8> m;
    return dcPtr(hdc) && loadMeta(h, m) && playBytes(hdc, m);
}
u16 EnumMetaFile(u16 hdc, u16 h, FarPtr proc, u32 lParam) {
    std::vector<u8> m;
    if (!proc || (hdc && !dcPtr(hdc)) || !loadMeta(h, m)) return 0;
    PlayScope scope(hdc);
    const u16 count = le16(&m[10]);
    scope.table.assign(count, 0);
    size_t largest = 6;
    eachRecord(m, [&](const u8*, size_t n) { largest = std::max(largest, n); return true; });
    GuestCopy table(nullptr, 0, size_t(std::max<int>(count, 1)) * 2), rec(nullptr, 0, largest);
    if (!table || !rec) return 0;
    u16 result = 1;
    eachRecord(m, [&](const u8* r, size_t n) {
        std::memcpy(mem::hugePtr(rec.ptr(), u32(n)), r, n);
        result = u16(callGuest(proc, api::Args().w(hdc).p(table.ptr()).p(rec.ptr()).w(count).d(lParam)));
        // PlayMetaFileRecord works on the guest table; keep track so that leftovers are deleted.
        for (u16 i = 0; i < count; i++) scope.table[i] = mem::rd16(mem::hugeAdd(table.ptr(), u32(i) * 2));
        return result != 0 && (!hdc || dcPtr(hdc));
    });
    return result;
}
void PlayMetaFileRecord(u16 hdc, FarPtr table, FarPtr rec, u16 count) {
    if (!dcPtr(hdc) || !mem::valid(rec, 6)) return;
    u32 words = mem::rd32(rec), got = 0;
    if (words < 3) return;
    const u8* r = guestBytes(rec, words * 2, got);
    if (!r || got < 6) return;
    std::vector<u8> copy(r, r + got);        // callbacks into GDI may move guest memory
    if (count && !mem::valid(table, u32(count) * 2, true)) count = 0;
    std::vector<u16> t(count);
    for (u16 i = 0; i < count; i++) t[i] = mem::rd16(table + i * 2);
    Player(hdc, t).play(copy.data(), copy.size());
    for (u16 i = 0; i < count; i++) mem::wr16(table + i * 2, t[i]);
    for (size_t i = count; i < t.size(); i++) if (t[i] != kNoObject) deleteObject(t[i]);    // no room in the program's table
}

}  // namespace

// ---- recording -----------------------------------------------------------------------------------
void metaRecord(Dc& dc, u16 func, const std::vector<u16>& params) {
    if (!isMeta(dc) || !dc.meta) return;
    if (func == META_SAVEDC) dc.meta->nested = true;
    dc.meta->put(func, params.data(), params.size());
}

void metaRecordObject(Dc& dc, HGDIOBJ16 h) {
    if (!isMeta(dc) || !dc.meta) return;
    MetaRecorder& r = *dc.meta;
    std::vector<u16> what;
    auto bytes = [&](const u8* p, size_t n) { for (size_t i = 0; i < n; i += 2) what.push_back(u16(p[i] | (i + 1 < n ? p[i + 1] << 8 : 0))); };
    int kind;
    Obj* o = obj(h);
    if (!o) return;
    switch (o->type) {
    case ObjType::Pen: {
        Pen* p = static_cast<Pen*>(o);
        kind = 0;
        what = {META_CREATEPENINDIRECT, p->style, u16(p->width), 0, lo16(p->color), hi16(p->color)};
        break;
    }
    case ObjType::Brush: {
        Brush* b = static_cast<Brush*>(o);
        kind = 1;
        if (b->style == BS_PATTERN || b->style == BS_DIBPATTERN) {
            what = {META_DIBCREATEPATTERNBRUSH, b->style, DIB_RGB_COLORS};
            std::vector<u8> dib = packDib(b->pat, b->pw, b->ph, b->patMono);
            bytes(dib.data(), dib.size());
        } else {
            what = {META_CREATEBRUSHINDIRECT, b->style, lo16(b->color), hi16(b->color), b->hatch};
        }
        break;
    }
    case ObjType::Font: {
        const LogFont& f = static_cast<Font*>(o)->lf;
        kind = 2;
        what = {META_CREATEFONTINDIRECT, u16(f.height), u16(f.width), u16(f.escapement), u16(f.orientation), u16(f.weight),
                u16(f.italic | f.underline << 8), u16(f.strikeOut | f.charSet << 8), u16(f.outPrecision | f.clipPrecision << 8),
                u16(f.quality | f.pitchAndFamily << 8)};
        u8 face[32] = {};
        std::memcpy(face, f.face.data(), std::min<size_t>(f.face.size(), 31));
        bytes(face, 32);
        break;
    }
    case ObjType::Palette: {
        const std::vector<u32>& e = static_cast<Palette*>(o)->entries;
        kind = 3;
        what = {META_CREATEPALETTE, 0x0300, u16(e.size())};
        for (u32 v : e) { what.push_back(lo16(v)); what.push_back(hi16(v)); }
        break;
    }
    default: return;
    }
    // Objects never change once selected, so equal contents can share one table entry whatever the handle.
    int slot = -1, empty = -1;
    for (size_t i = 0; i < r.slots.size(); i++) {
        if (r.slots[i].what == what) slot = int(i);
        else if (r.slots[i].what.empty() && empty < 0) empty = int(i);
    }
    if (slot < 0) {
        constexpr size_t kComfortable = 64;
        if (empty < 0 && r.slots.size() >= kComfortable && !r.nested) {    // replace the one unused for longest
            for (size_t i = 0; i < r.slots.size(); i++) {
                if (std::find(std::begin(r.selected), std::end(r.selected), int(i)) != std::end(r.selected)) continue;
                if (empty < 0 || r.slots[i].used < r.slots[size_t(empty)].used) empty = int(i);
            }
            if (empty >= 0) { u16 i = u16(empty); r.put(META_DELETEOBJECT, &i, 1); }
        }
        if (empty < 0) { empty = int(r.slots.size()); r.slots.emplace_back(); }
        slot = empty;
        r.put(what[0], what.data() + 1, what.size() - 1);
        r.slots[size_t(slot)].what = std::move(what);
    }
    r.slots[size_t(slot)].used = ++r.clock;
    if (r.selected[kind] == slot && !r.nested) return;                     // already current
    r.selected[kind] = slot;
    u16 i = u16(slot);
    r.put(kind == 3 ? META_SELECTPALETTE : META_SELECTOBJECT, &i, 1);
}

// ---- pictures from the clipboard and from files --------------------------------------------------
bool playMetafile(HDC16 hdc, const u8* data, u32 size, const Rect* viewport) {
    Dc* dc = dcPtr(hdc);
    size_t skip = placeableSize(data, size);
    if (!dc || !goodHeader(data + skip, size - skip)) return false;
    std::vector<u8> m(data + skip, data + size);
    DcState saved = dc->s;
    if (viewport && !isMeta(*dc)) {
        dc->s.mapMode = MM_ANISOTROPIC;
        dc->s.vpOrg = {viewport->left, viewport->top};
        dc->s.vpExtX = std::max(1, viewport->w());
        dc->s.vpExtY = std::max(1, viewport->h());
        dc->s.winOrg = {};
        dc->s.winExtX = dc->s.vpExtX;
        dc->s.winExtY = dc->s.vpExtY;
        if (skip) {                          // the placeable header knows the picture's frame
            s16 l = s16(le16(data + 6)), t = s16(le16(data + 8)), r = s16(le16(data + 10)), b = s16(le16(data + 12));
            if (r != l && b != t) { dc->s.winOrg = {l, t}; dc->s.winExtX = r - l; dc->s.winExtY = b - t; }
        }
        Region area(*viewport);
        dc->s.clip = dc->s.clip ? dc->s.clip->intersect(area) : area;
    }
    bool ok = playBytes(hdc, m);
    if ((dc = dcPtr(hdc)) && !isMeta(*dc)) dc->s = std::move(saved);
    return ok;
}

void registerMetafileApi(api::ModuleDef& m) {
    m.fn(123, "PLAYMETAFILE", &PlayMetaFile);
    m.fn(124, "GETMETAFILE", &GetMetaFile);
    m.fn(125, "CREATEMETAFILE", &CreateMetaFile);
    m.fn(126, "CLOSEMETAFILE", &CloseMetaFile);
    m.fn(127, "DELETEMETAFILE", &DeleteMetaFile);
    m.fn(151, "COPYMETAFILE", &CopyMetaFile);
    m.fn(159, "GETMETAFILEBITS", &GetMetaFileBits);
    m.fn(160, "SETMETAFILEBITS", &SetMetaFileBits);
    m.fn(175, "ENUMMETAFILE", &EnumMetaFile);
    m.fn(176, "PLAYMETAFILERECORD", &PlayMetaFileRecord);
    m.fn(196, "SETMETAFILEBITSBETTER", &SetMetaFileBitsBetter);
    m.fn(410, "ISVALIDMETAFILE", &IsValidMetaFile);
}

}  // namespace gdi
