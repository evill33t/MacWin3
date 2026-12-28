// Bitmaps: DDBs, DIB conversion, block transfers with ternary raster operations, scrolling, images, icons.
#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "gdi/raster_internal.h"
#include "kernel/compat.h"

namespace gdi {
using namespace win16;

namespace {

constexpr u32 kBlack = 0xFF000000u, kWhite = 0xFFFFFFFFu;
constexpr s64 kMaxPixels = s64(1) << 27;                   // 512 MB

inline u16 le16(const u8* p) { return u16(p[0] | p[1] << 8); }
inline u32 le32(const u8* p) { return u32(le16(p)) | u32(le16(p + 2)) << 16; }
inline void put16(std::vector<u8>& v, u16 x) { v.push_back(u8(x)); v.push_back(u8(x >> 8)); }
inline void put32(std::vector<u8>& v, u32 x) { put16(v, u16(x)); put16(v, u16(x >> 16)); }

inline bool bright(u32 px) { return (px >> 16 & 0xFF) * 30 + (px >> 8 & 0xFF) * 59 + (px & 0xFF) * 11 >= 12800; }
inline u32 toMono(u32 px) { return bright(px) ? kWhite : kBlack; }

// ---- colour tables -------------------------------------------------------------------------------
// Colour tables hold 0xFFRRGGBB.
const std::vector<u32>& vgaTable() {
    static const std::vector<u32> t = [] {
        std::vector<u32> v;
        for (u32 c : kVgaColors) v.push_back(c | kBlack);
        return v;
    }();
    return t;
}
// Colour of index i in a planar 4 bpp device bitmap: plane 0 blue, 1 green, 2 red, 3 intensity.
const std::vector<u32>& planarTable() {
    static const std::vector<u32> t = [] {
        std::vector<u32> v;
        for (int i = 0; i < 16; i++) v.push_back(kVgaColors[(i & 8) | (i >> 2 & 1) | (i & 2) | (i & 1) << 2] | kBlack);
        return v;
    }();
    return t;
}
// 8 bpp device format: the 20 static system colours around a colour cube and a grey ramp.
const std::vector<u32>& systemTable() {
    static const std::vector<u32> t = [] {
        std::vector<u32> v(256, kBlack);
        const Palette* p = as<Palette>(stock(DEFAULT_PALETTE), ObjType::Palette);
        auto px = [](u32 cr) { return kBlack | (cr & 0xFF) << 16 | (cr & 0xFF00) | (cr >> 16 & 0xFF); };
        for (size_t i = 0; i < 10; i++) { v[i] = px(p->entries[i]); v[246 + i] = px(p->entries[10 + i]); }
        size_t n = 10;
        for (u32 r = 0; r < 6; r++) for (u32 g = 0; g < 6; g++) for (u32 b = 0; b < 6; b++) v[n++] = kBlack | r * 51 << 16 | g * 51 << 8 | b * 51;
        for (u32 k = 1; n < 246; k++) { u32 g = k * 255 / 21; v[n++] = kBlack | g * 0x010101; }
        return v;
    }();
    return t;
}

class Matcher {   // nearest entry of a colour table, memoised
public:
    explicit Matcher(const std::vector<u32>& t) : t_(t) { for (size_t i = t.size(); i-- > 0;) memo_[t[i] & 0xFFFFFF] = u8(i); }
    u8 operator()(u32 px) {
        px &= 0xFFFFFF;
        if (px == last_) return lastIdx_;
        auto it = memo_.find(px);
        if (it == memo_.end()) {
            int best = 0, bestD = INT32_MAX;
            for (size_t i = 0; i < t_.size() && i < 256; i++) {
                int dr = int(px >> 16) - int(t_[i] >> 16 & 0xFF), dg = int(px >> 8 & 0xFF) - int(t_[i] >> 8 & 0xFF), db = int(px & 0xFF) - int(t_[i] & 0xFF);
                int d = dr * dr * 3 + dg * dg * 6 + db * db;
                if (d < bestD) { bestD = d; best = int(i); }
            }
            if (memo_.size() > 1 << 16) memo_.clear();
            it = memo_.emplace(px, u8(best)).first;
        }
        last_ = px;
        return lastIdx_ = it->second;
    }
private:
    const std::vector<u32>& t_;
    std::unordered_map<u32, u8> memo_;
    u32 last_ = ~0u; u8 lastIdx_ = 0;
};

// Up to limit distinct colours in ascending order, or empty when there are more.
std::vector<u32> distinct(const std::vector<u32>& px, size_t limit) {
    std::vector<u32> seen;
    u32 last = 0;
    for (u32 c : px) {
        c |= kBlack;
        if (c == last && !seen.empty()) continue;
        last = c;
        auto it = std::lower_bound(seen.begin(), seen.end(), c);
        if (it != seen.end() && *it == c) continue;
        if (seen.size() == limit) return {};
        seen.insert(it, c);
    }
    return seen;
}
std::vector<u32> medianCut(const std::vector<u32>& px, size_t want) {
    struct Bin { u32 n = 0; u64 r = 0, g = 0, b = 0; };
    std::vector<Bin> bins(32768);
    for (u32 c : px) {
        Bin& k = bins[(c >> 19 & 31) << 10 | (c >> 11 & 31) << 5 | (c >> 3 & 31)];
        k.n++; k.r += c >> 16 & 0xFF; k.g += c >> 8 & 0xFF; k.b += c & 0xFF;
    }
    struct Box { std::vector<u16> cells; u64 n = 0; int axis = 0; u64 score = 0; };
    auto measure = [&](Box& b) {
        int lo[3] = {31, 31, 31}, hi[3] = {0, 0, 0};
        b.n = 0;
        for (u16 c : b.cells) {
            b.n += bins[c].n;
            const int v[3] = {c >> 10, c >> 5 & 31, c & 31};
            for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], v[k]); hi[k] = std::max(hi[k], v[k]); }
        }
        const int weight[3] = {3, 4, 2};
        int best = 0;
        for (int k = 0; k < 3; k++) if (int e = (hi[k] - lo[k]) * weight[k]; e > best) { best = e; b.axis = k; }
        b.score = b.n * u64(best);
    };
    std::vector<Box> boxes(1);
    for (int i = 0; i < 32768; i++) if (bins[size_t(i)].n) boxes[0].cells.push_back(u16(i));
    measure(boxes[0]);
    while (boxes.size() < want) {
        auto it = std::max_element(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.score < b.score; });
        if (!it->score) break;
        const int shift = it->axis == 0 ? 10 : it->axis == 1 ? 5 : 0;
        std::stable_sort(it->cells.begin(), it->cells.end(), [shift](u16 a, u16 b) { return (a >> shift & 31) < (b >> shift & 31); });
        u64 half = it->n / 2, sum = 0;
        size_t cut = 0;
        while (cut + 1 < it->cells.size() && (cut == 0 || sum + bins[it->cells[cut]].n <= half)) sum += bins[it->cells[cut++]].n;
        Box right;
        right.cells.assign(it->cells.begin() + ptrdiff_t(cut), it->cells.end());
        it->cells.resize(cut);
        measure(*it);
        measure(right);
        boxes.push_back(std::move(right));
    }
    std::vector<u32> out;
    for (const Box& b : boxes) {
        u64 r = 0, g = 0, bl = 0;
        for (u16 c : b.cells) { r += bins[c].r; g += bins[c].g; bl += bins[c].b; }
        if (b.n) out.push_back(kBlack | u32(r / b.n) << 16 | u32(g / b.n) << 8 | u32(bl / b.n));
    }
    std::sort(out.begin(), out.end());
    return out;
}
// Full-size colour table for storing px with the given depth.
std::vector<u32> tableFor(const std::vector<u32>& px, int bpp) {
    if (bpp == 1) return {kBlack, kWhite};
    if (bpp > 8) return {};
    const size_t n = size_t(1) << bpp;
    std::vector<u32> t = distinct(px, n);
    if (bpp == 4) {
        bool standard = t.empty();
        if (!standard) standard = std::all_of(t.begin(), t.end(), [](u32 c) { return std::find(vgaTable().begin(), vgaTable().end(), c) != vgaTable().end(); });
        if (standard) return vgaTable();
    } else if (t.empty()) {
        t = medianCut(px, n);
    }
    t.resize(n, kBlack);
    return t;
}

// ---- DIB parsing ---------------------------------------------------------------------------------
struct Dib {
    int w = 0, h = 0, bpp = 0;
    bool topDown = false, core = false;
    u32 comp = BI_RGB, hdr = 0, tableOff = 0, tableBytes = 0, stride = 0, sizeImage = 0;
    int nColors = 0;
    u32 mask[3] = {0x7C00, 0x03E0, 0x001F};
    std::vector<u32> pal;
    u32 bitsOff() const { return tableOff + tableBytes; }
    bool rle() const { return comp == BI_RLE8 || comp == BI_RLE4; }
};
constexpr u32 kBitFields = 3;                              // BI_BITFIELDS, met in files written by Win32

u32 rowBytes(int w, int bpp) { return u32((s64(w) * bpp + 31) / 32 * 4); }

bool parseHeader(const u8* p, u32 n, u16 usage, Dib& d) {
    if (n < 12) return false;
    d.hdr = le32(p);
    d.core = d.hdr == 12;
    if (d.core) {
        d.w = le16(p + 4);
        d.h = le16(p + 6);
        d.bpp = le16(p + 10);
    } else {
        if (d.hdr < 16 || d.hdr > 256 || n < d.hdr) return false;
        d.w = s32(le32(p + 4));
        d.h = s32(le32(p + 8));
        d.bpp = le16(p + 14);
        if (d.hdr >= 20) d.comp = le32(p + 16);
        if (d.hdr >= 24) d.sizeImage = le32(p + 20);
    }
    if (d.h < 0) { d.topDown = true; d.h = d.h == INT32_MIN ? 0 : -d.h; }
    if (d.w <= 0 || d.h <= 0 || s64(d.w) * d.h > kMaxPixels || d.w > 0xFFFF || d.h > 0xFFFF) return false;
    if (d.bpp != 1 && d.bpp != 4 && d.bpp != 8 && d.bpp != 16 && d.bpp != 24 && d.bpp != 32) return false;
    if (d.comp > kBitFields || (d.comp == BI_RLE8 && d.bpp != 8) || (d.comp == BI_RLE4 && d.bpp != 4)) return false;
    d.stride = rowBytes(d.w, d.bpp);
    u32 used = d.hdr >= 36 ? le32(p + 32) : 0;
    d.nColors = d.bpp <= 8 ? (used && used < (1u << d.bpp) ? int(used) : 1 << d.bpp) : used <= 256 ? int(used) : 0;
    d.tableOff = d.hdr;
    if (d.comp == kBitFields) {
        if (d.bpp != 16 && d.bpp != 32) return false;
        if (n >= 52) for (int i = 0; i < 3; i++) d.mask[i] = le32(p + 40 + i * 4);
        if (d.hdr < 52) d.tableOff += 12;
    } else if (d.bpp == 32) {
        d.mask[0] = 0xFF0000; d.mask[1] = 0xFF00; d.mask[2] = 0xFF;
    }
    d.tableBytes = u32(d.nColors) * (d.core ? 3 : usage == DIB_PAL_COLORS && d.bpp <= 8 ? 2 : 4);
    return true;
}
bool parseDib(const u8* p, u32 n, u16 usage, const Dc* dc, Dib& d) {
    if (!parseHeader(p, n, usage, d)) return false;
    if (d.bpp > 8) return true;
    d.pal.assign(size_t(1) << d.bpp, kBlack);
    const Palette* lp = as<Palette>(dc ? dc->s.palette : stock(DEFAULT_PALETTE), ObjType::Palette);
    if (!lp) lp = as<Palette>(stock(DEFAULT_PALETTE), ObjType::Palette);
    const u32 each = d.tableBytes / u32(d.nColors);
    for (int i = 0; i < d.nColors; i++) {
        u32 off = d.tableOff + u32(i) * each;
        if (off + each > n) break;
        const u8* e = p + off;
        if (each == 2) {
            size_t k = le16(e);
            u32 cr = lp->entries.empty() ? 0 : lp->entries[k < lp->entries.size() ? k : 0];
            d.pal[size_t(i)] = kBlack | (cr & 0xFF) << 16 | (cr & 0xFF00) | (cr >> 16 & 0xFF);
        } else {
            d.pal[size_t(i)] = kBlack | u32(e[2]) << 16 | u32(e[1]) << 8 | e[0];
        }
    }
    return true;
}
u8 channel(u32 v, u32 mask) {
    if (!mask) return 0;
    u32 x = (v & mask) >> __builtin_ctz(mask), top = mask >> __builtin_ctz(mask);
    return u8(u64(x) * 255 / top);
}
void decodeRow(const Dib& d, const u8* s, int n, u32* out) {
    switch (d.bpp) {
    case 1: for (int x = 0; x < n; x++) out[x] = d.pal[s[x >> 3] >> (7 - (x & 7)) & 1]; break;
    case 4: for (int x = 0; x < n; x++) out[x] = d.pal[(x & 1) ? s[x >> 1] & 15 : s[x >> 1] >> 4]; break;
    case 8: for (int x = 0; x < n; x++) out[x] = d.pal[s[x]]; break;
    case 24: for (int x = 0; x < n; x++, s += 3) out[x] = kBlack | u32(s[2]) << 16 | u32(s[1]) << 8 | s[0]; break;
    default:
        for (int x = 0; x < n; x++) {
            u32 v = d.bpp == 16 ? le16(s + x * 2) : le32(s + x * 4);
            out[x] = kBlack | u32(channel(v, d.mask[0])) << 16 | u32(channel(v, d.mask[1])) << 8 | channel(v, d.mask[2]);
        }
    }
}
// Decodes consecutive stored scans into a top-down image of d.w x scans. Pixels the data does not define
// (RLE skips, truncated input) stay 0, i.e. transparent; the result tells whether there may be any.
bool decodeScans(const Dib& d, const u8* bits, u32 n, int scans, std::vector<u32>& out) {
    out.assign(size_t(d.w) * size_t(scans), 0);
    auto rowOf = [&](int i) { return out.data() + size_t(d.topDown ? i : scans - 1 - i) * size_t(d.w); };
    if (!d.rle()) {
        for (int i = 0; i < scans; i++) {
            u64 off = u64(i) * d.stride;
            if (off >= n) return true;
            int px = int(std::min<u64>(u64(d.w), (n - off) * 8 / u64(d.bpp)));
            decodeRow(d, bits + off, px, rowOf(i));
            if (px < d.w) return true;
        }
        return false;
    }
    // x stops at the right edge: the runs of a damaged file could count beyond what an int holds.
    int x = 0, y = 0;
    auto put = [&](int idx) { if (x < d.w && y < scans) rowOf(y)[x++] = d.pal[size_t(idx)]; };
    const bool four = d.comp == BI_RLE4;
    for (u32 i = 0; i + 1 < n && y < scans;) {
        int count = bits[i], v = bits[i + 1];
        i += 2;
        if (count) {
            for (int k = 0; k < count; k++) put(four ? (k & 1 ? v & 15 : v >> 4) : v);
        } else if (v == 0) {
            x = 0;
            y++;
        } else if (v == 1) {
            break;
        } else if (v == 2) {
            if (i + 1 >= n) break;
            x = std::min(x + bits[i], d.w);
            y += bits[i + 1];
            i += 2;
        } else {
            u32 bytes = four ? u32(v + 1) / 2 : u32(v);
            if (i + bytes > n) break;
            for (int k = 0; k < v; k++) put(four ? (k & 1 ? bits[i + u32(k) / 2] & 15 : bits[i + u32(k) / 2] >> 4) : bits[i + u32(k)]);
            i += (bytes + 1) & ~1u;
        }
    }
    return true;
}

// ---- DIB encoding --------------------------------------------------------------------------------
void encodeRow(const u32* px, int w, int bpp, Matcher* match, u8* out, u32 stride) {
    std::memset(out, 0, stride);
    switch (bpp) {
    case 1: for (int x = 0; x < w; x++) out[x >> 3] |= u8(((*match)(px[x]) & 1) << (7 - (x & 7))); break;
    case 4: for (int x = 0; x < w; x++) out[x >> 1] |= u8((*match)(px[x]) << ((x & 1) ? 0 : 4)); break;
    case 8: for (int x = 0; x < w; x++) out[x] = (*match)(px[x]); break;
    case 16: for (int x = 0; x < w; x++) { u32 p = px[x]; u16 v = u16((p >> 9 & 0x7C00) | (p >> 6 & 0x3E0) | (p >> 3 & 0x1F)); std::memcpy(out + x * 2, &v, 2); } break;
    case 24: for (int x = 0; x < w; x++, out += 3) { out[0] = u8(px[x]); out[1] = u8(px[x] >> 8); out[2] = u8(px[x] >> 16); } break;
    default: for (int x = 0; x < w; x++) { u32 v = px[x] & 0xFFFFFF; std::memcpy(out + x * 4, &v, 4); } break;
    }
}
// Appends one run-length encoded row; units are pixels with values v (0..255 or 0..15).
void encodeRle(const std::vector<u8>& v, bool four, bool last, std::vector<u8>& out) {
    const size_t n = v.size();
    size_t i = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 255 && v[i + run] == v[i]) run++;
        if (run >= 3 || i + run == n) {
            out.push_back(u8(run));
            out.push_back(four ? u8(v[i] << 4 | v[i]) : v[i]);
            i += run;
            continue;
        }
        size_t lit = 0;                                    // literals until the next worthwhile run
        while (i + lit < n && lit < 255) {
            if (i + lit + 2 < n && v[i + lit] == v[i + lit + 1] && v[i + lit] == v[i + lit + 2]) break;
            lit++;
        }
        if (lit < 3) {
            for (size_t k = 0; k < lit; k++) { out.push_back(1); out.push_back(four ? u8(v[i + k] << 4) : v[i + k]); }
        } else {
            out.push_back(0);
            out.push_back(u8(lit));
            size_t start = out.size();
            for (size_t k = 0; k < lit; k += four ? 2 : 1)
                out.push_back(four ? u8(v[i + k] << 4 | (k + 1 < lit ? v[i + k + 1] : 0)) : v[i + k]);
            if ((out.size() - start) & 1) out.push_back(0);
        }
        i += lit;
    }
    out.push_back(0);
    out.push_back(last ? 1 : 0);
}

// ---- DDB formats ---------------------------------------------------------------------------------
// The depths decodeRow and encodeRow can read and write; 15 is 16 with five bits for green.
bool ddbDepth(int bpp) { return bpp == 1 || bpp == 4 || bpp == 8 || bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32; }
int ddbRowBytes(int w, int bpp) { return (w * (bpp == 15 ? 16 : bpp) + 15) / 16 * 2; }
void formatOf(const Bitmap& b, int& planes, int& bpp) {
    auto* ex = dynamic_cast<const BitmapEx*>(&b);
    planes = ex ? ex->planes : 1;
    bpp = ex ? ex->bpp : b.mono ? 1 : 24;
}
void decodeDdbRow(const u8* s, int planes, int bpp, int planeBytes, int w, u32* out) {
    if (planes > 1) {
        const auto& t = planes == 4 && bpp == 1 ? planarTable() : systemTable();
        for (int x = 0; x < w; x++) {
            u32 idx = 0;
            for (int p = 0; p < planes; p++) idx |= u32(s[p * planeBytes + (x >> 3)] >> (7 - (x & 7)) & 1) << p;
            out[x] = t[idx & (t.size() - 1)];
        }
        return;
    }
    Dib d;
    d.bpp = bpp;
    if (bpp == 1) d.pal = {kBlack, kWhite};
    if (bpp == 4) d.pal = vgaTable();
    if (bpp == 8) d.pal = systemTable();
    if (bpp == 16) { d.mask[0] = 0xF800; d.mask[1] = 0x07E0; d.mask[2] = 0x001F; }
    if (bpp == 32) { d.mask[0] = 0xFF0000; d.mask[1] = 0xFF00; d.mask[2] = 0xFF; }
    if (bpp == 15) d.bpp = 16;
    decodeRow(d, s, w, out);
}
class DdbEncoder {
public:
    DdbEncoder(int planes, int bpp) : planes_(planes), bpp_(bpp),
        match_(planes == 4 && bpp == 1 ? planarTable() : planes > 1 || bpp == 8 ? systemTable() : bpp == 4 ? vgaTable() : mono()) {}
    void row(const u32* px, int w, u8* out, int planeBytes) {
        if (planes_ > 1) {
            std::memset(out, 0, size_t(planeBytes * planes_));
            for (int x = 0; x < w; x++) {
                u8 idx = match_(px[x]);
                for (int p = 0; p < planes_; p++) if (idx >> p & 1) out[p * planeBytes + (x >> 3)] |= u8(0x80 >> (x & 7));
            }
        } else if (bpp_ == 16) {
            for (int x = 0; x < w; x++) { u32 p = px[x]; u16 v = u16((p >> 8 & 0xF800) | (p >> 5 & 0x7E0) | (p >> 3 & 0x1F)); std::memcpy(out + x * 2, &v, 2); }
        } else {
            encodeRow(px, w, bpp_ == 15 ? 16 : bpp_, &match_, out, u32(planeBytes));
        }
    }
private:
    static const std::vector<u32>& mono() { static const std::vector<u32> t{kBlack, kWhite}; return t; }
    int planes_, bpp_;
    Matcher match_;
};

// Writes guest pixels into a bitmap row, replicating to its scale. Alpha 0 = leave alone.
void storeRow(Bitmap& b, int y, int x0, const u32* src, int n) {
    if (y < 0 || y >= b.h) return;
    int from = std::max(0, -x0), to = std::min(n, b.w - x0);
    if (from >= to) return;
    const int s = b.scale, pw = b.w * s;
    u32* d = &b.px[size_t(y * s) * size_t(pw)];
    for (int i = from; i < to; i++) {
        u32 c = src[i];
        if (!(c >> 24)) continue;
        if (b.mono) c = toMono(c);
        for (int k = 0; k < s; k++) d[(x0 + i) * s + k] = c;
    }
    for (int k = 1; k < s; k++) std::copy_n(d + (x0 + from) * s, (to - from) * s, d + k * pw + (x0 + from) * s);
}
u32 loadBits(Bitmap& b, const u8* src, u32 n, int planeBytes) {
    int planes, bpp;
    formatOf(b, planes, bpp);
    std::vector<u32> row(size_t(b.w));
    std::vector<u8> tmp(size_t(planeBytes) * size_t(planes));
    u32 pos = 0;
    for (int y = 0; y < b.h && pos < n; y++) {
        size_t have = std::min<size_t>(tmp.size(), n - pos);
        // A partial last row keeps the pixels it does not cover.
        int px = have == tmp.size() ? b.w : planes > 1 ? 0 : int(std::min<s64>(b.w, s64(have) * 8 / bpp));
        std::fill(tmp.begin(), tmp.end(), u8(0));
        std::memcpy(tmp.data(), src + pos, have);
        decodeDdbRow(tmp.data(), planes, bpp, planeBytes, b.w, row.data());
        storeRow(b, y, 0, row.data(), px);
        pos += u32(have);
    }
    touchBitmap(b);
    return pos;
}

// ---- transfer core -------------------------------------------------------------------------------
struct Axis {                                              // destination cell -> source cells
    std::vector<int> a, b;
    int lo = 0, hi = 0;                                    // cells whose source exists
    bool identity = false;                                 // a[i + 1] == a[i] + 1, single cells
    Axis(int from, int to, int dstLen, int srcLen, int ds, int ss, bool flip, int origin, int limit, bool merge) {
        const s64 dn = s64(dstLen) * ds, sn = s64(srcLen) * ss;
        const int n = to - from;
        a.resize(size_t(n));
        b.resize(size_t(n));
        identity = dstLen == srcLen && ds == ss && !flip;
        for (int i = 0; i < n; i++) {
            s64 k = flip ? dn - 1 - (from + i) : from + i, s, e;
            if (dstLen == srcLen) { s = k / ds * ss + k % ds * ss / ds; e = s + 1; }
            else if (!merge || sn <= dn) { s = (2 * k + 1) * sn / (2 * dn); e = s + 1; }
            else { s = k * sn / dn; e = std::max(s + 1, (k + 1) * sn / dn); }
            a[size_t(i)] = int(s + origin);
            b[size_t(i)] = int(e + origin);
        }
        auto ok = [&](int i) { return a[size_t(i)] >= 0 && a[size_t(i)] < limit; };
        lo = 0;
        while (lo < n && !ok(lo)) lo++;
        hi = lo;
        while (hi < n && ok(hi)) { b[size_t(hi)] = std::min(b[size_t(hi)], limit); hi++; }
    }
};
Rect extent(int x, int y, int w, int h) {                  // a negative extent includes its starting pixel
    Rect r{x, y, x + w, y + h};
    if (w < 0) r.left = x + w + 1, r.right = x + 1;
    if (h < 0) r.top = y + h + 1, r.bottom = y + 1;
    return r;
}

struct RopKernel {
    u8 idx;
    Rop3 r;
    bool pat, copy;
    explicit RopKernel(u8 i) : idx(i), r(i), pat(ropUsesPat(i)), copy(i == ropIndex(SRCCOPY)) {}
    void plain(u32* d, const u32* s, int n) const {
        if (copy) { std::memcpy(d, s, size_t(n) * 4); return; }
        const u32 m0 = r.m[0], m1 = r.m[1], x0 = r.m[0] ^ r.m[2], x1 = r.m[1] ^ r.m[3];
        for (int i = 0; i < n; i++) {
            u32 v0 = m0 ^ (s[i] & x0), v1 = m1 ^ (s[i] & x1);
            d[i] = (v0 ^ (d[i] & (v0 ^ v1))) | kBlack;
        }
    }
    u32 one(u32 d, u32 s, u32 p) const { PixOp o = r.op(p, s); return (d & o.a) ^ o.x; }
};

struct Source {                                            // pins or copies the pixels of a source DC
    SrcImage img;
    std::vector<u32> copy;
    int offX = 0, offY = 0;                                // device coordinate of img (0,0)
    // need: device rectangle that will be read; dst: DC that will be written.
    bool open(Dc& src, const Dc& dst, const Rect& need) {
        if (src.kind == DcKind::Memory && !(dst.kind == DcKind::Memory && dst.s.bitmap == src.s.bitmap)) {
            Bitmap* b = bitmapPtr(src.s.bitmap);
            if (!b || b->px.empty()) return false;
            img = {b->px.data(), b->w * b->scale, b->w * b->scale, b->h * b->scale, b->scale, b->mono, false, kWhite};
        } else {
            Canvas cv(src);
            if (!cv) return false;
            Rect r = need.intersect(boundsOf(src));
            const int s = cv.scale;
            copy.resize(size_t(r.w()) * size_t(s) * size_t(r.h()) * size_t(s));
            for (int y = 0; y < r.h() * s; y++)
                std::copy_n(cv.px + size_t((r.top + cv.orgY) * s + y) * size_t(cv.stride) + size_t((r.left + cv.orgX) * s), r.w() * s,
                            copy.data() + size_t(y) * size_t(r.w() * s));
            img = {copy.data(), r.w() * s, r.w() * s, r.h() * s, s, cv.mono, false, kWhite};
            offX = r.left;
            offY = r.top;
        }
        img.bkPixel = pixelFromColor(src, src.s.bkColor);
        return true;
    }
};

}  // namespace

bool stretch(Dc& dst, int dx, int dy, int dw, int dh, const SrcImage& src, int sx, int sy, int sw, int sh, u8 rop, int mode) {
    if (!dw || !dh || !sw || !sh) return true;
    // This operation dithers a black and white symbol to show that its button is disabled. On a dark face the dots get
    // the colour that text has there, see inkFor(). (With SRCAND such a symbol may as well be the mask of a picture.)
    std::optional<Ink> dots;
    if (rop == 0xA8 /* D & (P | S) */ && src.mono) {
        const Ink k = inkFor(dst, extent(dx, dy, dw, dh), false);
        if (k.fg != kBlack && pixelFromColor(dst, dst.s.textColor) == kBlack && pixelFromColor(dst, dst.s.bkColor) == kWhite) dots = k;
    }
    Canvas cv(dst);
    if (!cv) return true;
    const Rect D = extent(dx, dy, dw, dh), S = extent(sx, sy, sw, sh);
    const Rect vis = D.intersect(cv.clip.bounds());
    if (vis.empty()) return true;
    const int ds = cv.scale, ss = src.scale;
    const bool merge = mode == BLACKONWHITE || mode == WHITEONBLACK, orMode = mode == WHITEONBLACK;
    const int nx0 = (vis.left - D.left) * ds, ny0 = (vis.top - D.top) * ds;
    const Axis ax(nx0, nx0 + vis.w() * ds, D.w(), S.w(), ds, ss, (dw < 0) != (sw < 0), S.left * ss, src.pw, merge && D.w() < S.w());
    const Axis ay(ny0, ny0 + vis.h() * ds, D.h(), S.h(), ds, ss, (dh < 0) != (sh < 0), S.top * ss, src.ph, merge && D.h() < S.h());
    if (ax.lo >= ax.hi || ay.lo >= ay.hi) return true;

    const RopKernel k(rop);
    Tile tile;
    if (k.pat) {
        tile = brushTile(dst, dst.s.brush, cv.mono);
        if (tile.null) return true;
    }
    const u32 fg = pixelFromColor(dst, dst.s.textColor), bg = pixelFromColor(dst, dst.s.bkColor), flip = fg ^ bg;
    const u32 key = src.bkPixel & 0xFFFFFF;
    const bool expand = src.mono && !cv.mono, reduce = !src.mono && cv.mono;
    bool blockX = false;
    for (int i = ax.lo; i < ax.hi && !blockX; i++) blockX = ax.b[size_t(i)] - ax.a[size_t(i)] > 1;

    std::vector<u32> line(ax.a.size());
    int lineA = -1, lineB = -1;                            // source rows currently in line
    const u32* row = nullptr;
    auto& rects = cv.clip.rects();
    size_t firstRect = 0;
    for (int j = ay.lo; j < ay.hi; j++) {
        const int devY = vis.top + j / ds;
        while (firstRect < rects.size() && rects[firstRect].bottom <= devY) firstRect++;
        if (firstRect == rects.size()) break;
        if (rects[firstRect].top > devY) continue;
        const int ya = ay.a[size_t(j)], yb = ay.b[size_t(j)];
        if (ya != lineA || yb != lineB) {
            lineA = ya;
            lineB = yb;
            const u32* s = src.px + size_t(ya) * size_t(src.stride);
            const bool direct = ax.identity && yb - ya == 1 && !expand && !reduce;
            if (direct) {
                row = s + ax.a[size_t(ax.lo)] - ax.lo;
            } else {
                if (!blockX && yb - ya == 1) {
                    for (int i = ax.lo; i < ax.hi; i++) line[size_t(i)] = s[ax.a[size_t(i)]];
                } else {
                    for (int i = ax.lo; i < ax.hi; i++) {
                        u32 v = orMode ? 0 : ~0u;
                        for (int y = ya; y < yb; y++) {
                            const u32* q = src.px + size_t(y) * size_t(src.stride);
                            for (int x = ax.a[size_t(i)]; x < ax.b[size_t(i)]; x++) v = orMode ? v | q[x] : v & q[x];
                        }
                        line[size_t(i)] = v;
                    }
                }
                if (expand) for (int i = ax.lo; i < ax.hi; i++) { u32& c = line[size_t(i)]; c = (c >> 24) ? fg ^ (flip & (0u - (c & 1))) : 0; }
                if (reduce) for (int i = ax.lo; i < ax.hi; i++) { u32& c = line[size_t(i)]; if (c >> 24) c = (c & 0xFFFFFF) == key ? kWhite : kBlack; }
                row = line.data();
            }
        }
        const int py = (devY + cv.orgY) * ds + j % ds;
        u32* d = cv.px + size_t(py) * size_t(cv.stride) + (vis.left + cv.orgX) * ds;
        int ty = 0;
        if (k.pat) { ty = (devY - tile.oy) % tile.h; if (ty < 0) ty += tile.h; }
        for (size_t q = firstRect; q < rects.size() && rects[q].top <= devY; q++) {
            const int x0 = std::max(ax.lo, (rects[q].left - vis.left) * ds), x1 = std::min(ax.hi, (rects[q].right - vis.left) * ds);
            if (x0 >= x1) continue;
            if (!k.pat && !src.holes) { k.plain(d + x0, row + x0, x1 - x0); continue; }
            for (int x = x0; x < x1; x++) {
                if (src.holes && !(row[x] >> 24)) continue;
                u32 p = 0;
                if (k.pat) { int tx = (vis.left + x / ds - tile.ox) % tile.w; p = tile.col[size_t(ty * tile.w + (tx < 0 ? tx + tile.w : tx))]; }
                d[x] = dots && row[x] == kBlack && p == kBlack ? dots->fg : k.one(d[x], row[x], p);
            }
        }
    }
    cv.touch(vis);
    return true;
}

// ---- bitmap objects ------------------------------------------------------------------------------
std::unique_ptr<BitmapEx> newBitmap(int w, int h, int scale, bool mono) {
    if (w < 0 || h < 0) return nullptr;
    w = std::max(w, 1);
    h = std::max(h, 1);
    if (mono) scale = 1;
    if (s64(w) * h * scale * scale > kMaxPixels) scale = 1;
    if (s64(w) * h > kMaxPixels) return nullptr;
    auto b = std::make_unique<BitmapEx>();
    b->w = w;
    b->h = h;
    b->scale = scale;
    b->mono = mono;
    b->bpp = mono ? 1 : 24;
    if (!b->share.take(s64(w) * h * scale * scale)) return nullptr;      // endless CreateBitmap must not eat up the Mac
    try {
        b->px.assign(size_t(w) * size_t(scale) * size_t(h) * size_t(scale), kBlack);
    } catch (std::bad_alloc&) {
        return nullptr;
    }
    return b;
}
void touchBitmap(Bitmap& b) { if (auto* ex = dynamic_cast<BitmapEx*>(&b)) ex->gen++; }

void sample1x(const Bitmap& b, std::vector<u32>& out, bool average) {
    if (b.scale == 1) { out = b.px; return; }
    const int s = b.scale, pw = b.w * s;
    out.resize(size_t(b.w) * size_t(b.h));
    for (int y = 0; y < b.h; y++)
        for (int x = 0; x < b.w; x++) {
            const u32* p = &b.px[size_t(y * s) * size_t(pw) + size_t(x * s)];
            u32& o = out[size_t(y) * size_t(b.w) + size_t(x)];
            o = p[0];
            if (!average) continue;
            u32 r = 0, g = 0, bl = 0;
            for (int j = 0; j < s; j++) for (int i = 0; i < s; i++) { u32 c = p[j * pw + i]; r += c >> 16 & 0xFF; g += c >> 8 & 0xFF; bl += c & 0xFF; }
            const u32 n = u32(s * s);
            o = kBlack | (r + n / 2) / n << 16 | (g + n / 2) / n << 8 | (bl + n / 2) / n;
        }
}

std::vector<u8> packDib(const std::vector<u32>& px, int w, int h, bool mono, int minBpp) {
    int bpp = 24;
    std::vector<u32> table;
    if (mono && minBpp <= 1) bpp = 1;
    else if (minBpp <= 4 && !distinct(px, 16).empty()) bpp = 4;
    else if (minBpp <= 8 && !distinct(px, 256).empty()) bpp = 8;
    if (bpp <= 8) table = tableFor(px, bpp);
    const u32 stride = rowBytes(w, bpp);
    std::vector<u8> out;
    out.reserve(40 + table.size() * 4 + size_t(stride) * size_t(h));
    put32(out, 40); put32(out, u32(w)); put32(out, u32(h));
    put16(out, 1); put16(out, u16(bpp));
    put32(out, BI_RGB); put32(out, stride * u32(h));
    put32(out, 0); put32(out, 0); put32(out, 0); put32(out, 0);
    for (u32 c : table) put32(out, c & 0xFFFFFF);
    size_t bits = out.size();
    out.resize(bits + size_t(stride) * size_t(h));
    Matcher m(table);
    for (int y = 0; y < h; y++) encodeRow(&px[size_t(h - 1 - y) * size_t(w)], w, bpp, &m, &out[bits + size_t(y) * stride], stride);
    return out;
}

namespace {

// Bitmap resources of Windows 1/2: type byte 2, a flag byte, a BITMAP structure, then device bits.
HGDIOBJ16 oldBitmap(const u8* p, u32 n) {
    if (n < 16 || p[0] != 2) return 0;
    int w = le16(p + 4), h = le16(p + 6), wb = le16(p + 8), planes = p[10], bpp = p[11];
    if (!w || !h || !planes || planes > 8 || !ddbDepth(bpp) || (planes > 1 && bpp != 1) || wb < ddbRowBytes(w, bpp)) return 0;
    auto b = newBitmap(w, h, 1, planes == 1 && bpp == 1);
    if (!b) return 0;
    b->planes = u16(planes);
    b->bpp = u16(bpp);
    loadBits(*b, p + 16, n - 16, wb);
    b->planes = 1;                                         // from here on it is an ordinary device bitmap
    b->bpp = b->mono ? 1 : 24;
    return addObj(std::move(b));
}
bool isBlackWhite(const Dib& d) {
    return d.bpp == 1 && ((d.pal[0] == kBlack && d.pal[1] == kWhite) || (d.pal[0] == kWhite && d.pal[1] == kBlack));
}

}  // namespace

HGDIOBJ16 ddbFromDib(const u8* p, u32 n, u16 usage, const Dc* dc) {
    Dib d;
    if (!p || n < 12) return 0;
    if (!parseDib(p, n, usage, dc, d) || d.bitsOff() > n) return oldBitmap(p, n);
    auto b = newBitmap(d.w, d.h, 1, isBlackWhite(d));
    if (!b) return 0;
    std::vector<u32> px;
    bool holes = decodeScans(d, p + d.bitsOff(), n - d.bitsOff(), d.h, px);
    if (holes) for (u32& c : px) if (!(c >> 24)) c = d.pal.empty() ? kBlack : d.pal[0];
    b->px = std::move(px);
    return addObj(std::move(b));
}
HGDIOBJ16 dibToBitmap(const u8* dib, u32 size) { return ddbFromDib(dib, size, DIB_RGB_COLORS, nullptr); }
HGDIOBJ16 createBitmapFromResource(const u8* dib, u32 size) { return dibToBitmap(dib, size); }

HGDIOBJ16 createCompatibleBitmap(HDC16 hdc, int w, int h) {
    Dc* dc = dcPtr(hdc);
    auto b = newBitmap(w, h, compatScale(dc), dc && isMonoDc(*dc));
    return b ? addObj(std::move(b)) : HGDIOBJ16(0);
}
void bitmapSize(HGDIOBJ16 h, int& w, int& hgt) {
    Bitmap* b = bitmapPtr(h);
    w = b ? b->w : 0;
    hgt = b ? b->h : 0;
}
std::vector<u8> bitmapToDib(HGDIOBJ16 h) {
    Bitmap* b = bitmapPtr(h);
    if (!b) return {};
    std::vector<u32> px;
    sample1x(*b, px, true);
    return packDib(px, b->w, b->h, b->mono);
}
HostImage bitmapToImage(HGDIOBJ16 color, HGDIOBJ16 mask) {
    HostImage img;
    Bitmap *c = bitmapPtr(color), *m = bitmapPtr(mask);
    if (!c) return img;
    img.w = c->w * c->scale;
    img.h = c->h * c->scale;
    img.px = c->px;
    if (m) for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w; x++) {                  // mask: 1 = transparent
            int mx = x * m->scale / c->scale, my = y * m->scale / c->scale;
            if (mx < m->w * m->scale && my < m->h * m->scale && (m->px[size_t(my) * size_t(m->w * m->scale) + size_t(mx)] & 1))
                img.px[size_t(y) * size_t(img.w) + size_t(x)] = 0;
        }
    return img;
}

// ---- block transfer entry points -----------------------------------------------------------------
namespace {

// Pixels of a source rectangle at guest resolution, normalised, for metafile records.
std::vector<u8> grabDib(Dc& src, const Dc& dst, const Rect& r) {
    Source s;
    if (r.empty() || !s.open(src, dst, r)) return {};
    std::vector<u32> px(size_t(r.w()) * size_t(r.h()), s.img.mono ? kBlack : kWhite);
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) {
            int nx = (x - s.offX) * s.img.scale, ny = (y - s.offY) * s.img.scale;
            if (nx >= 0 && ny >= 0 && nx < s.img.pw && ny < s.img.ph)
                px[size_t(y - r.top) * size_t(r.w()) + size_t(x - r.left)] = s.img.px[size_t(ny) * size_t(s.img.stride) + size_t(nx)];
        }
    return packDib(px, r.w(), r.h(), s.img.mono);
}
void appendBytes(std::vector<u16>& v, const u8* p, size_t n) {
    for (size_t i = 0; i < n; i += 2) v.push_back(u16(p[i] | (i + 1 < n ? p[i + 1] << 8 : 0)));
}

bool patBlt(Dc& dc, int x, int y, int w, int h, u32 rop) {
    if (ropUsesSrc(ropIndex(rop))) return false;
    if (isMeta(dc)) { metaRecord(dc, META_PATBLT, {lo16(rop), hi16(rop), u16(h), u16(w), u16(y), u16(x)}); return true; }
    Point a = lpToDp(dc, Point{x, y}), b = lpToDp(dc, Point{x + w, y + h});
    Canvas cv(dc);
    if (cv && a.x != b.x && a.y != b.y) paintRect(cv, extent(a.x, a.y, b.x - a.x, b.y - a.y), brushPaint(dc, cv, dc.s.brush, ropIndex(rop)));
    return true;
}
bool blt(Dc& dst, int x, int y, int w, int h, Dc* src, int sx, int sy, int sw, int sh, u32 rop) {
    if (!ropUsesSrc(ropIndex(rop))) return patBlt(dst, x, y, w, h, rop);
    if (!src || isMeta(*src)) return false;
    freshenScreen(*src);
    Point s0 = lpToDp(*src, Point{sx, sy}), s1 = lpToDp(*src, Point{sx + sw, sy + sh});
    const Rect need = extent(s0.x, s0.y, s1.x - s0.x, s1.y - s0.y);
    if (isMeta(dst)) {
        std::vector<u8> dib = grabDib(*src, dst, need);
        if (dib.empty()) return false;
        std::vector<u16> v{lo16(rop), hi16(rop)};
        if (w == sw && h == sh) for (int k : {0, 0, h, w, y, x}) v.push_back(u16(k));
        else for (int k : {need.h(), need.w(), 0, 0, h, w, y, x}) v.push_back(u16(k));
        appendBytes(v, dib.data(), dib.size());
        metaRecord(dst, w == sw && h == sh ? META_DIBBITBLT : META_DIBSTRETCHBLT, v);
        return true;
    }
    Point d0 = lpToDp(dst, Point{x, y}), d1 = lpToDp(dst, Point{x + w, y + h});
    Source s;
    if (!s.open(*src, dst, need)) return true;             // nothing to read, e.g. an unmapped window
    return stretch(dst, d0.x, d0.y, d1.x - d0.x, d1.y - d0.y, s.img, s0.x - s.offX, s0.y - s.offY, s1.x - s0.x, s1.y - s0.y, ropIndex(rop),
                   dst.s.stretchMode);
}

u16 PatBlt(u16 hdc, s16 x, s16 y, s16 w, s16 h, u32 rop) {
    Dc* dc = dcPtr(hdc);
    if (rop == DSTINVERT || rop == PATINVERT) flash(hdc, {x, y, x + w, y + h});
    return dc && patBlt(*dc, x, y, w, h, rop);
}
u16 BitBlt(u16 hdst, s16 x, s16 y, s16 w, s16 h, u16 hsrc, s16 sx, s16 sy, u32 rop) {
    Dc *d = dcPtr(hdst), *src = dcPtr(hsrc);
    if (d && src && d->kind == DcKind::Memory && src->kind == DcKind::Memory)
        if (auto* ex = dynamic_cast<BitmapEx*>(obj(d->s.bitmap))) ex->copiedFrom = src->s.bitmap;
    return d && blt(*d, x, y, w, h, src, sx, sy, w, h, rop);
}
u16 StretchBlt(u16 hdst, s16 x, s16 y, s16 w, s16 h, u16 hsrc, s16 sx, s16 sy, s16 sw, s16 sh, u32 rop) {
    Dc* d = dcPtr(hdst);
    return d && blt(*d, x, y, w, h, dcPtr(hsrc), sx, sy, sw, sh, rop);
}

// ---- bitmap exports ------------------------------------------------------------------------------
HGDIOBJ16 createBitmap(int w, int h, int planes, int bpp, FarPtr bits, int planeBytes) {
    if (w < 0 || h < 0 || planes < 1 || planes > 8 || !ddbDepth(bpp) || (planes > 1 && bpp != 1)) return 0;
    auto b = newBitmap(w, h, 1, planes == 1 && bpp == 1);
    if (!b) return 0;
    b->planes = u16(planes);
    b->bpp = u16(bpp);
    if (bits) {
        const int pb = std::max(planeBytes, ddbRowBytes(b->w, bpp));
        u32 got = 0;
        const u8* p = guestBytes(bits, u32(pb) * u32(planes) * u32(b->h), got);
        if (p) loadBits(*b, p, got, pb);
    }
    return addObj(std::move(b));
}
u16 CreateBitmap(s16 w, s16 h, u16 planes, u16 bpp, FarPtr bits) { return createBitmap(w, h, planes, bpp, bits, 0); }
u16 CreateBitmapIndirect(FarPtr p) {
    if (!mem::valid(p, 14)) return 0;
    return createBitmap(mem::rds16(p + 2), mem::rds16(p + 4), mem::rd8(p + 8), mem::rd8(p + 9), mem::rdFar(p + 10), mem::rds16(p + 6));
}
u16 CreateCompatibleBitmap(u16 hdc, s16 w, s16 h) { return dcPtr(hdc) ? createCompatibleBitmap(hdc, w, h) : HGDIOBJ16(0); }
u16 CreateDiscardableBitmap(u16 hdc, s16 w, s16 h) {
    HGDIOBJ16 b = CreateCompatibleBitmap(hdc, w, h);
    if (auto* ex = dynamic_cast<BitmapEx*>(obj(b))) ex->discardable = true;
    return b;
}
u16 CreateUserBitmap(u16 w, u16 h, u16 planes, u16 bpp, FarPtr bits) { return createBitmap(s16(w), s16(h), planes, bpp, bits, 0); }
u16 CreateUserDiscardableBitmap(u16 hdc, u16 w, u16 h) { return CreateDiscardableBitmap(hdc, s16(w), s16(h)); }

u32 SetBitmapBits(u16 h, u32 count, FarPtr bits) {
    Bitmap* b = bitmapPtr(h);
    if (!b || b->stock) return 0;
    int planes, bpp;
    formatOf(*b, planes, bpp);
    const int pb = ddbRowBytes(b->w, bpp);
    u32 got = 0;
    const u8* p = guestBytes(bits, std::min(count, u32(pb) * u32(planes) * u32(b->h)), got);
    return p ? loadBits(*b, p, got, pb) : 0;
}
u32 GetBitmapBits(u16 h, u32 count, FarPtr bits) {
    Bitmap* b = bitmapPtr(h);
    if (!b) return 0;
    int planes, bpp;
    formatOf(*b, planes, bpp);
    const int pb = ddbRowBytes(b->w, bpp), rowLen = pb * planes;
    const u32 total = u32(rowLen) * u32(b->h);
    if (!bits || !count) return bits ? 0 : total;
    count = std::min(count, total);
    u32 got = 0;
    if (!guestBytes(bits, count, got) || !got) return 0;
    u8* out = mem::hugePtr(bits, got);
    std::vector<u32> px;
    sample1x(*b, px, bpp > 8);
    DdbEncoder enc(planes, bpp);
    std::vector<u8> row(static_cast<size_t>(rowLen));
    u32 pos = 0;
    for (int y = 0; y < b->h && pos < got; y++) {
        std::fill(row.begin(), row.end(), u8(0));
        enc.row(&px[size_t(y) * size_t(b->w)], b->w, row.data(), pb);
        u32 n = std::min(u32(rowLen), got - pos);
        std::memcpy(out + pos, row.data(), n);
        pos += n;
    }
    return pos;
}
u32 SetBitmapDimension(u16 h, s16 x, s16 y) {
    Bitmap* b = bitmapPtr(h);
    if (!b) return 0;
    u32 old = make32(b->dimX, b->dimY);
    b->dimX = u16(x);
    b->dimY = u16(y);
    return old;
}
u32 GetBitmapDimension(u16 h) { Bitmap* b = bitmapPtr(h); return b ? make32(b->dimX, b->dimY) : 0; }
u16 SetBitmapDimensionEx(u16 h, s16 x, s16 y, FarPtr out) {
    if (!bitmapPtr(h) || (out && !mem::valid(out, 4, true))) return 0;
    u32 old = SetBitmapDimension(h, x, y);
    if (out) mem::wr32(out, old);
    return 1;
}
u16 GetBitmapDimensionEx(u16 h, FarPtr out) {
    if (!bitmapPtr(h) || !mem::valid(out, 4, true)) return 0;
    mem::wr32(out, GetBitmapDimension(h));
    return 1;
}

// ---- DIB exports ---------------------------------------------------------------------------------
// Programs replace the light grey in the colour table of their small pictures by COLOR_BTNFACE, so that they match the
// buttons, and leave the lines black. On a dark face these could not be seen: such a picture keeps its greys. It is
// recognised by a table of the 16 standard colours with some system colours in it. When the lines have become
// COLOR_BTNTEXT as well, everything fits already.
void keepLightFace(Dib& d) {
    if (d.pal.size() != 16) return;
    auto sys = [](int i) { return kBlack | colorFromPixel(sysColor(i)); };     // the swap works both ways
    const u32 face = sys(COLOR_BTNFACE), shadow = sys(COLOR_BTNSHADOW), light = sys(COLOR_BTNHIGHLIGHT), text = sys(COLOR_BTNTEXT);
    if (bright(face) || !bright(text) || std::find(d.pal.begin(), d.pal.end(), face) == d.pal.end()) return;
    std::vector<u32> standard;
    for (u32 c : d.pal) {
        if (c == text) return;
        bool vga = true;                                   // half and full intensity as different paint programs write them
        for (int s = 0; s < 24; s += 8) { const u32 v = c >> s & 0xFF; vga &= !v || v == 0x7F || v == 0x80 || v == 0xBF || v == 0xC0 || v == 0xFF; }
        if (vga) { if (std::find(standard.begin(), standard.end(), c) == standard.end()) standard.push_back(c); continue; }
        bool known = false;
        for (int i = 0; i <= COLOR_ENDCOLORS; i++) known |= c == sys(i);
        if (!known) return;
    }
    // A picture of the screen has a table of the colours in it, so it is told apart by the many it does not use.
    if (standard.size() < 8 || std::find(standard.begin(), standard.end(), kBlack) == standard.end()) return;
    for (u32& c : d.pal) c = c == face ? 0xFFC0C0C0u : c == shadow ? 0xFF808080u : c == light ? kWhite : c;
}
bool guestDib(FarPtr bmi, u16 usage, const Dc* dc, Dib& d) {
    u32 got = 0;
    const u8* p = guestBytes(bmi, 256 + 12 + 1024, got);
    if (!p || !parseDib(p, got, usage, dc, d)) return false;
    if (usage == DIB_RGB_COLORS) keepLightFace(d);
    return true;
}
// Decodes scans [0, scans) stored at bits into a top-down image.
bool guestScans(const Dib& d, FarPtr bits, int scans, std::vector<u32>& px, bool& holes) {
    u32 want = d.rle() ? (d.sizeImage ? d.sizeImage : 0x7FFFFFFF) : u32(std::min<u64>(u64(d.stride) * u64(scans), 0x7FFFFFFF)), got = 0;
    const u8* p = guestBytes(bits, want, got);
    if (!p) return false;
    holes = decodeScans(d, p, got, scans, px);
    return true;
}
SrcImage dibSource(const Dc& dst, std::vector<u32>& px, int w, int h, bool holes) {
    SrcImage s{px.data(), w, w, h, 1, false, holes, kWhite};
    if (isMonoDc(dst)) {                                   // by brightness, not by background colour
        for (u32& c : px) if (c >> 24) c = toMono(c);
        s.mono = true;
    }
    return s;
}
// A DIB that is not as high as the bitmap lines up with its top edge: programs load a large file in bands
// through one bitmap, and the last band is shorter.
int storeScans(Bitmap& b, const Dib& d, int start, int scans, const std::vector<u32>& px) {
    for (int i = 0; i < scans; i++) storeRow(b, d.h - start - scans + i, 0, &px[size_t(i) * size_t(d.w)], d.w);
    touchBitmap(b);
    return scans;
}

u16 CreateDIBitmap(u16 hdc, FarPtr hdr, u32 init, FarPtr bits, FarPtr bmi, u16 usage) {
    Dc* dc = dcPtr(hdc);
    if (hdc && !dc) return 0;
    u32 got = 0;
    const u8* p = guestBytes(hdr, 40, got);
    if (!p || got < 12) return 0;
    const bool core = le32(p) == 12;
    if (!core && got < 16) return 0;
    const s64 w = core ? le16(p + 4) : s32(le32(p + 4)), h = std::abs(s64(core ? le16(p + 6) : s32(le32(p + 8))));
    if (w <= 0 || h <= 0 || w > 32767 || h > 32767) return 0;
    Dib d;
    std::vector<u32> px;
    bool holes = false, have = (init & CBM_INIT) && bits && guestDib(bmi, usage, dc, d);
    if (have) have = guestScans(d, bits, d.h, px, holes);
    if ((init & CBM_INIT) && !have) return 0;
    const bool mono = dc ? isMonoDc(*dc) && dc->s.bitmap != defaultBitmap() : have && isBlackWhite(d);
    auto b = newBitmap(int(w), int(h), w * h > 2'000'000 ? 1 : compatScale(dc), mono);
    if (!b) return 0;
    if (have) storeScans(*b, d, 0, d.h, px);
    return addObj(std::move(b));
}
s16 SetDIBits(u16 hdc, u16 hbm, u16 start, u16 scans, FarPtr bits, FarPtr bmi, u16 usage) {
    Bitmap* b = bitmapPtr(hbm);
    Dib d;
    if (!b || b->stock || !guestDib(bmi, usage, dcPtr(hdc), d) || start >= d.h) return 0;
    const int n = std::min<int>(scans, d.h - start);
    std::vector<u32> px;
    bool holes;
    if (n <= 0 || !guestScans(d, bits, n, px, holes)) return 0;
    return s16(storeScans(*b, d, start, n, px));
}

const std::vector<u32>& cachedTable(Bitmap& b, const std::vector<u32>& px, int bpp) {
    static std::vector<u32> t;
    auto* ex = dynamic_cast<BitmapEx*>(&b);
    if (!ex) return t = tableFor(px, bpp);
    if (ex->palGen != ex->gen || ex->palBpp != bpp) {
        ex->palCache = b.mono ? tableFor({kBlack, kWhite}, bpp) : tableFor(px, bpp);
        ex->palGen = ex->gen;
        ex->palBpp = bpp;
    }
    return ex->palCache;
}
// The pixel values of an 8-bit display ("palette-device"). Programs read a picture there row by row as raw
// values, through a bitmap of one row, and ask for the colours at the end. So a value keeps its meaning as
// long as the bitmap lives, and the first choice considers the whole picture that the row was copied from.
const std::vector<u32>& slotTable(BitmapEx& b, const std::vector<u32>& px) {
    std::vector<u32>& t = b.slots;
    if (t.empty()) {
        std::vector<u32> all;
        if (Bitmap* from = bitmapPtr(b.copiedFrom); from && !from->mono) sample1x(*from, all, false);
        t = distinct(all, 256);
        if (t.empty() && !all.empty()) t = medianCut(all, 256);
    }
    for (u32 c : distinct(px, 256))
        if (t.size() < 256 && std::find(t.begin(), t.end(), c) == t.end()) t.push_back(c);
    if (t.empty()) t = medianCut(px, 256);
    return t;
}
s16 GetDIBits(u16 hdc, u16 hbm, u16 start, u16 scans, FarPtr bits, FarPtr bmi, u16 usage) {
    Bitmap* b = bitmapPtr(hbm);
    if (!b || !mem::valid(bmi, 4, true)) return 0;
    const u32 hdr = mem::rd32(bmi);
    const bool core = hdr == 12;
    if ((!core && hdr < 40) || hdr > 256 || !mem::valid(bmi, hdr, true)) return 0;
    int bpp = mem::rd16(bmi + (core ? 10 : 14));
    u32 comp = core ? BI_RGB : mem::rd32(bmi + 16);
    // With bits, the header says how many scans the DIB has, aligned with the top of the bitmap: programs save and
    // print a picture in bands through one bitmap, and the last band is shorter.
    int w = b->w, h = b->h;
    if (bits && bpp) {
        const s32 dw = core ? s32(mem::rd16(bmi + 4)) : s32(mem::rd32(bmi + 4)), dh = core ? s32(mem::rd16(bmi + 6)) : s32(mem::rd32(bmi + 8));
        if (dw > 0 && dh > 0 && dw <= 0x7FFF && dh <= 0x7FFF && s64(dw) * dh <= kMaxPixels) { w = dw; h = dh; }
    }
    if (!bpp) {                                            // "describe the bitmap"
        bpp = b->mono ? 1 : 24;
        mem::wr16(bmi + (core ? 10 : 14), u16(bpp));
        if (!core) { mem::wr32(bmi + 16, BI_RGB); mem::wr32(bmi + 24, 0); mem::wr32(bmi + 28, 0); mem::wr32(bmi + 32, 0); mem::wr32(bmi + 36, 0); }
        comp = BI_RGB;
    }
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0;
    if ((comp == BI_RLE8 && bpp != 8) || (comp == BI_RLE4 && bpp != 4) || comp > BI_RLE4) return 0;
    if (core) { mem::wr16(bmi + 4, u16(w)); mem::wr16(bmi + 6, u16(h)); mem::wr16(bmi + 8, 1); }
    else { mem::wr32(bmi + 4, u32(w)); mem::wr32(bmi + 8, u32(h)); mem::wr16(bmi + 12, 1); }
    const u32 stride = rowBytes(w, bpp);
    if (!bits && comp == BI_RGB && !core) mem::wr32(bmi + 20, stride * u32(h));
    if (!bits && comp == BI_RGB && bpp > 8) return s16(h);

    std::vector<u32> px;
    sample1x(*b, px, bpp > 8);
    std::vector<u32> table;
    if (bpp <= 8) {
        const Dc* dc = dcPtr(hdc);
        const Palette* lp = usage == DIB_PAL_COLORS && dc ? as<Palette>(dc->s.palette, ObjType::Palette) : nullptr;
        auto* ex = bpp == 8 && !b->mono && compat::has("palette-device") ? dynamic_cast<BitmapEx*>(b) : nullptr;
        if (ex && (usage == DIB_PAL_COLORS || (!bits && !ex->slots.empty()))) {
            table = slotTable(*ex, px);
        } else if (lp && !lp->entries.empty()) {
            for (size_t i = 0; i < lp->entries.size() && i < size_t(1) << bpp; i++) { u32 e = lp->entries[i]; table.push_back(kBlack | (e & 0xFF) << 16 | (e & 0xFF00) | (e >> 16 & 0xFF)); }
        } else {
            table = cachedTable(*b, px, bpp);
        }
    }
    Matcher match(table);
    if (w != b->w || h != b->h) {
        std::vector<u32> part(size_t(w) * size_t(h), kBlack);
        for (int y = 0; y < std::min(h, b->h); y++)
            std::copy_n(&px[size_t(y) * size_t(b->w)], std::min(w, b->w), &part[size_t(y) * size_t(w)]);
        px.swap(part);
    }
    if (bits && start >= h) return 0;
    const int n = std::min<int>(bits ? scans : h, h - (bits ? start : 0));
    if (n <= 0) return 0;
    if (!bits) start = 0;
    std::vector<u8> out;
    if (comp == BI_RGB) {
        if (bits) out.resize(size_t(stride) * size_t(n));
        for (int i = 0; bits && i < n; i++) encodeRow(&px[size_t(h - 1 - start - i) * size_t(w)], w, bpp, &match, &out[size_t(i) * stride], stride);
    } else {
        std::vector<u8> idx(static_cast<size_t>(w));
        for (int i = 0; i < n; i++) {
            const u32* r = &px[size_t(h - 1 - start - i) * size_t(w)];
            for (int x = 0; x < w; x++) idx[size_t(x)] = match(r[x]);
            encodeRle(idx, comp == BI_RLE4, i + 1 == n, out);
        }
    }
    if (!core) mem::wr32(bmi + 20, comp == BI_RGB ? stride * u32(h) : u32(out.size()));
    if (bpp <= 8) {                                        // also without bits: that is how to ask for the colours
        const u32 count = 1u << bpp, each = usage == DIB_PAL_COLORS ? 2 : core ? 3 : 4;
        FarPtr t = bmi + int(hdr);
        if (!mem::valid(t, count * each, true)) return bits ? s16(0) : s16(h);
        for (u32 i = 0; i < count; i++) {
            u32 c = i < table.size() ? table[i] : 0;
            if (each == 2) { mem::wr16(t + int(i * 2), u16(i < table.size() ? i : 0)); continue; }
            u8* e = mem::ptr(t + int(i * each), each);
            e[0] = u8(c); e[1] = u8(c >> 8); e[2] = u8(c >> 16);
            if (each == 4) e[3] = 0;
        }
    }
    if (!bits) return s16(h);
    u32 got = 0;
    if (!guestBytes(bits, u32(out.size()), got)) return 0;
    if (comp == BI_RGB) got = got / stride * stride;
    if (!got) return 0;
    std::memcpy(mem::hugePtr(bits, got), out.data(), got);
    return s16(comp == BI_RGB ? got / stride : u32(n));
}

void metaDib(Dc& dc, u16 func, std::vector<u16> head, const Dib& d, FarPtr bmi, FarPtr bits, int scans) {
    u32 got = 0, want = d.rle() ? d.sizeImage : d.stride * u32(scans);
    const u8* p = guestBytes(bmi, d.bitsOff(), got);
    if (p) appendBytes(head, p, got);
    p = guestBytes(bits, want, got);
    if (p) appendBytes(head, p, got);
    metaRecord(dc, func, head);
}
s16 SetDIBitsToDevice(u16 hdc, s16 xd, s16 yd, s16 cx, s16 cy, s16 xs, s16 ys, u16 start, u16 scans, FarPtr bits, FarPtr bmi, u16 usage) {
    Dc* dc = dcPtr(hdc);
    Dib d;
    if (!dc || !guestDib(bmi, usage, dc, d) || start >= d.h) return 0;
    const int n = std::min<int>(scans, d.h - start);
    if (n <= 0) return 0;
    if (isMeta(*dc)) {
        metaDib(*dc, META_SETDIBTODEV, {usage, scans, start, u16(ys), u16(xs), u16(cy), u16(cx), u16(yd), u16(xd)}, d, bmi, bits, n);
        return s16(n);
    }
    std::vector<u32> px;
    bool holes;
    if (!guestScans(d, bits, n, px, holes)) return 0;
    // Source rows count from the bottom of the DIB; the image holds scans start .. start+n-1.
    Point o = lpToDp(*dc, Point{xd, yd});
    stretch(*dc, o.x, o.y, cx, cy, dibSource(*dc, px, d.w, n, holes), xs, start + n - ys - cy, cx, cy, ropIndex(SRCCOPY), COLORONCOLOR);
    return s16(n);
}
s16 StretchDIBits(u16 hdc, s16 xd, s16 yd, s16 dw, s16 dh, s16 xs, s16 ys, s16 sw, s16 sh, FarPtr bits, FarPtr bmi, u16 usage, u32 rop) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (!ropUsesSrc(ropIndex(rop))) return patBlt(*dc, xd, yd, dw, dh, rop);
    Dib d;
    if (!guestDib(bmi, usage, dc, d)) return 0;
    if (isMeta(*dc)) {
        metaDib(*dc, META_STRETCHDIB, {lo16(rop), hi16(rop), usage, u16(sh), u16(sw), u16(ys), u16(xs), u16(dh), u16(dw), u16(yd), u16(xd)}, d, bmi, bits, d.h);
        return s16(d.h);
    }
    std::vector<u32> px;
    bool holes;
    if (!guestScans(d, bits, d.h, px, holes)) return 0;
    Point a = lpToDp(*dc, Point{xd, yd}), b = lpToDp(*dc, Point{xd + dw, yd + dh});
    const int top = sh >= 0 ? d.h - ys - sh : d.h - 2 - ys - sh;   // same rows, counted from the top
    stretch(*dc, a.x, a.y, b.x - a.x, b.y - a.y, dibSource(*dc, px, d.w, d.h, holes), xs, top, sw, sh, ropIndex(rop), dc->s.stretchMode);
    return s16(d.h);
}

// ---- images --------------------------------------------------------------------------------------
// Resamples premultiplied pixels: exact coverage when shrinking, linear interpolation when enlarging.
std::vector<u32> resample(const HostImage& img, int tw, int th) {
    struct Tap { int first; std::vector<float> w; };
    auto taps = [](int from, int to) {
        std::vector<Tap> v(static_cast<size_t>(to));
        const double scale = double(from) / to;
        for (int i = 0; i < to; i++) {
            Tap& t = v[size_t(i)];
            if (scale > 1) {
                double a = i * scale, b = a + scale;
                t.first = int(a);
                for (int k = t.first; k < from && k < b; k++) t.w.push_back(float((std::min<double>(b, k + 1) - std::max<double>(a, k)) / scale));
            } else {
                double c = std::clamp((i + 0.5) * scale - 0.5, 0.0, double(from - 1));
                t.first = int(c);
                float f = float(c - t.first);
                t.w = {1 - f};
                if (t.first + 1 < from) t.w.push_back(f); else t.w[0] = 1;
            }
        }
        return v;
    };
    const auto tx = taps(img.w, tw), ty = taps(img.h, th);
    std::vector<float> mid(size_t(tw) * size_t(img.h) * 4);
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < tw; x++) {
            float* o = &mid[(size_t(y) * size_t(tw) + size_t(x)) * 4];
            const Tap& t = tx[size_t(x)];
            for (size_t k = 0; k < t.w.size(); k++) {
                u32 c = img.px[size_t(y) * size_t(img.w) + size_t(t.first) + k];
                for (int ch = 0; ch < 4; ch++) o[ch] += float(c >> (ch * 8) & 0xFF) * t.w[k];
            }
        }
    std::vector<u32> out(size_t(tw) * size_t(th));
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            float acc[4] = {};
            const Tap& t = ty[size_t(y)];
            for (size_t k = 0; k < t.w.size(); k++)
                for (int ch = 0; ch < 4; ch++) acc[ch] += mid[((size_t(t.first) + k) * size_t(tw) + size_t(x)) * 4 + size_t(ch)] * t.w[k];
            u32 c = 0;
            for (int ch = 0; ch < 4; ch++) c |= u32(std::clamp(acc[ch] + 0.5f, 0.0f, 255.0f)) << (ch * 8);
            out[size_t(y) * size_t(tw) + size_t(x)] = c;
        }
    return out;
}

void metaImage(Dc& dc, int x, int y, int w, int h, const HostImage& img) {
    std::vector<u32> mask, color;                          // classic AND/OR pair
    for (u32 c : img.px) { bool on = (c >> 24) >= 128; mask.push_back(on ? kBlack : kWhite); color.push_back(on ? c | kBlack : kBlack); }
    auto emit = [&](const std::vector<u8>& dib, u32 rop) {
        std::vector<u16> v{lo16(rop), hi16(rop)};
        for (int k : {img.h, img.w, 0, 0, h, w, y, x}) v.push_back(u16(k));
        appendBytes(v, dib.data(), dib.size());
        metaRecord(dc, META_DIBSTRETCHBLT, v);
    };
    emit(packDib(mask, img.w, img.h, false), SRCAND);
    emit(packDib(color, img.w, img.h, false), SRCPAINT);
}
}  // namespace

void bitBlt(HDC16 dst, int x, int y, int w, int h, HDC16 src, int sx, int sy, u32 rop) {
    if (Dc* d = dcPtr(dst)) blt(*d, x, y, w, h, dcPtr(src), sx, sy, w, h, rop);
}

// The position is logical; the size is in device units, like icons in every mapping mode.
void drawImage(HDC16 hdc, int x, int y, int w, int h, const HostImage& img) {
    Dc* dc = dcPtr(hdc);
    if (!dc || !img || w <= 0 || h <= 0 || img.px.size() < size_t(img.w) * size_t(img.h)) return;
    if (isMeta(*dc)) { metaImage(*dc, x, y, w, h, img); return; }
    Point o = lpToDp(*dc, Point{x, y});
    Canvas cv(*dc);
    if (!cv) return;
    const int s = cv.scale, tw = w * s, th = h * s;
    if (!cv.clip.intersects({o.x, o.y, o.x + w, o.y + h})) return;
    // Whole multiples keep the pixel art of icons crisp; anything else is filtered.
    const bool whole = tw % img.w == 0 && th % img.h == 0;
    std::vector<u32> scaled;
    if (!whole) scaled = resample(img, tw, th);
    const u32* px = whole ? img.px.data() : scaled.data();
    const int kx = whole ? tw / img.w : 1, ky = whole ? th / img.h : 1, sw = whole ? img.w : tw;
    const Rect full{o.x * s, o.y * s, o.x * s + tw, o.y * s + th};
    for (const Rect& c : cv.clip.rects()) {
        Rect r = full.intersect({c.left * s, c.top * s, c.right * s, c.bottom * s});
        for (int py = r.top; py < r.bottom; py++) {
            u32* d = cv.px + size_t(py + cv.orgY * s) * size_t(cv.stride) + cv.orgX * s;
            const u32* q = px + size_t((py - full.top) / ky) * size_t(sw);
            for (int p = r.left; p < r.right; p++) {
                const u32 c2 = q[(p - full.left) / kx], a = c2 >> 24;
                if (!a) continue;
                if (cv.mono) { if (a >= 128) d[p] = toMono(c2); continue; }
                if (a == 255) { d[p] = c2; continue; }
                const u32 ia = 255 - a;
                u32 rb = (d[p] & 0xFF00FF) * ia + 0x800080, g = (d[p] >> 8 & 0xFF) * ia + 0x80;
                rb = ((rb + (rb >> 8 & 0xFF00FF)) >> 8) & 0xFF00FF;
                g = (g + (g >> 8)) >> 8;
                u32 cr = std::min(255u, (c2 >> 16 & 0xFF) + (rb >> 16)), cg = std::min(255u, (c2 >> 8 & 0xFF) + g), cb = std::min(255u, (c2 & 0xFF) + (rb & 0xFF));
                d[p] = kBlack | cr << 16 | cg << 8 | cb;
            }
        }
    }
    cv.touch({o.x, o.y, o.x + w, o.y + h});
}

// Moves the pixels of area by (dx, dy). Only pixels inside clip change. uncovered receives everything
// that should have been written but had no valid source.
void scroll(HDC16 hdc, const Rect& area, const Rect& clip, int dx, int dy, Region* uncovered) {
    if (uncovered) *uncovered = Region();
    Dc* dc = dcPtr(hdc);
    if (!dc || isMeta(*dc)) return;
    const Rect a = lpToDp(*dc, area), c = lpToDp(*dc, clip);
    const int mx = scaleX(*dc, dx), my = scaleY(*dc, dy);
    const Region visible = clipOf(*dc).intersect(Region(c)), source = visible.intersect(Region(a));
    Region moved = source;
    moved.offset(mx, my);
    moved = moved.intersect(visible);
    if (uncovered) *uncovered = visible.intersect(Region(a).unite(Region(a.offset(mx, my)))).subtract(moved);
    if ((!mx && !my) || moved.empty()) return;
    Canvas cv(*dc);
    if (!cv) return;
    const int s = cv.scale;
    auto at = [&](int px, int py) { return cv.px + size_t(py + cv.orgY * s) * size_t(cv.stride) + size_t(px + cv.orgX * s); };
    if (moved.isRect()) {
        const Rect r = moved.rects()[0];
        const size_t bytes = size_t(r.w() * s) * 4;
        const int rows = r.h() * s;
        for (int i = 0; i < rows; i++) {
            int y = r.top * s + (my > 0 ? rows - 1 - i : i);   // never overwrite rows that are still needed
            std::memmove(at(r.left * s, y), at((r.left - mx) * s, y - my * s), bytes);
        }
    } else {
        const Rect b = moved.bounds();
        const int w = b.w() * s, h = b.h() * s;
        std::vector<u32> tmp(size_t(w) * size_t(h));
        const Rect canvas{-cv.orgX, -cv.orgY, cv.pw / s - cv.orgX, cv.ph / s - cv.orgY};
        for (const Rect& r0 : moved.rects()) {
            Rect r = r0.offset(-mx, -my).intersect(canvas);
            for (int y = r.top * s; y < r.bottom * s; y++)
                std::copy_n(at(r.left * s, y), r.w() * s, &tmp[size_t(y + my * s - b.top * s) * size_t(w) + size_t((r.left + mx - b.left) * s)]);
        }
        for (const Rect& r : moved.rects())
            for (int y = r.top * s; y < r.bottom * s; y++)
                std::copy_n(&tmp[size_t(y - b.top * s) * size_t(w) + size_t((r.left - b.left) * s)], r.w() * s, at(r.left * s, y));
    }
    cv.touch(moved.bounds());
}

// ---- icons and cursors ---------------------------------------------------------------------------
// andMask and xorMono hold one byte per pixel. AND=1 with a non-black XOR colour inverts the screen; img
// shows those pixels as if drawn over white (usually opaque black), and xorMono marks them with 1 so that
// USER can invert them for real when hasInvert is set.
namespace {
void composeIcon(IconImage& out, const std::vector<u32>& xorPx) {
    const size_t n = size_t(out.w) * size_t(out.h);
    out.img.w = out.w;
    out.img.h = out.h;
    out.img.px.assign(n, 0);
    out.xorMono.assign(n, 0);
    for (size_t i = 0; i < n; i++) {
        const u32 c = xorPx[i] & 0xFFFFFF;
        if (!out.andMask[i]) { out.img.px[i] = kBlack | c; continue; }
        if (!c) continue;
        out.xorMono[i] = 1;
        out.hasInvert = true;
        out.img.px[i] = kBlack | (c ^ 0xFFFFFF);
    }
}
// Windows 1/2 resources: type (1 icon, 3 cursor), flag byte, then hotspot, width, height, bytes per
// row and colour word, followed by top-down AND and XOR masks.
bool oldIcon(const u8* p, u32 n, IconImage& out) {
    if (n < 14 || (p[0] != 1 && p[0] != 3) || p[1] > 2) return false;
    const int w = le16(p + 6), h = le16(p + 8), wb = le16(p + 10);
    if (w <= 0 || h <= 0 || w > 256 || h > 256 || wb < ddbRowBytes(w, 1) || 14 + u32(wb) * u32(h) * 2 > n) return false;
    out.hotX = s16(le16(p + 2));
    out.hotY = s16(le16(p + 4));
    out.w = w;
    out.h = h;
    std::vector<u32> xorPx;
    auto bit = [&](u32 base, int x, int y) { return p[base + u32(y * wb + (x >> 3))] >> (7 - (x & 7)) & 1; };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            out.andMask.push_back(u8(bit(14, x, y)));
            xorPx.push_back(bit(14 + u32(wb * h), x, y) ? kWhite : kBlack);
        }
    composeIcon(out, xorPx);
    return true;
}
}  // namespace

IconImage decodeIcon(const u8* p, u32 n, bool isCursor) {
    IconImage out;
    if (!p || n < 12) return out;
    auto headerAt = [&](u32 off) { return off + 12 <= n && (le32(p + off) == 40 || le32(p + off) == 12); };
    if (isCursor && !headerAt(0) && headerAt(4)) {
        out.hotX = s16(le16(p));
        out.hotY = s16(le16(p + 2));
        p += 4;
        n -= 4;
    } else if (!headerAt(0) && n >= 22 && le16(p) == 0 && (le16(p + 2) == 1 || le16(p + 2) == 2) && le16(p + 4)) {
        // A complete .ICO/.CUR file: take the image with the most pixels, then the most colours.
        const int count = le16(p + 4), type = le16(p + 2);
        u64 best = 0;
        u32 at = 0, len = 0;
        for (int i = 0; i < count && 22 + u32(i) * 16 <= n; i++) {
            const u8* e = p + 6 + i * 16;
            u32 off = le32(e + 12), size = le32(e + 8);
            if (off >= n || off + 16 > n) continue;
            u64 score = u64(le32(p + off) == 40 ? le32(p + off + 4) : 1) << 8 | (le32(p + off) == 40 ? p[off + 14] : 1);
            if (score <= best) continue;
            best = score;
            at = off;
            len = std::min(size, n - off);
            if (type == 2) { out.hotX = le16(e + 4); out.hotY = le16(e + 6); }
        }
        if (!best) return out;
        p += at;
        n = len;
    }
    Dib d;
    if (!parseDib(p, n, DIB_RGB_COLORS, nullptr, d) || d.rle()) { oldIcon(p, n, out); return out; }
    // The header counts both masks. A few tools write the plain height; the data size tells.
    const u32 maskStride = rowBytes(d.w, 1), avail = n > d.bitsOff() ? n - d.bitsOff() : 0;
    if (!(d.h & 1) && !(d.w == d.h && avail >= u64(d.stride + maskStride) * u64(d.h))) d.h /= 2;
    if (d.w > 1024 || d.h > 1024) return out;
    out.w = d.w;
    out.h = d.h;
    std::vector<u32> px;
    decodeScans(d, p + std::min(n, d.bitsOff()), avail, d.h, px);
    const u64 maskOff = u64(d.bitsOff()) + u64(d.stride) * u64(d.h);
    out.andMask.assign(size_t(d.w) * size_t(d.h), 0);
    for (int y = 0; y < d.h; y++) {
        const u64 off = maskOff + u64(d.topDown ? y : d.h - 1 - y) * maskStride;
        if (off + maskStride > n) continue;
        for (int x = 0; x < d.w; x++) out.andMask[size_t(y) * size_t(d.w) + size_t(x)] = p[off + u64(x >> 3)] >> (7 - (x & 7)) & 1;
    }
    composeIcon(out, px);
    if (d.bpp == 32) {                                     // 32 bpp icons may carry their own alpha channel
        const u8* bits = p + d.bitsOff();
        std::vector<u8> alpha(size_t(d.w) * size_t(d.h));
        bool any = false;
        for (int y = 0; y < d.h; y++)
            for (int x = 0; x < d.w; x++) {
                const u64 off = u64(y) * d.stride + u64(x) * 4 + 3;
                u8 a = off < avail ? bits[off] : 0;
                alpha[size_t(d.topDown ? y : d.h - 1 - y) * size_t(d.w) + size_t(x)] = a;
                any |= a != 0;
            }
        if (any) for (size_t i = 0; i < alpha.size(); i++) {
            const u32 a = alpha[i], c = px[i];
            out.img.px[i] = a << 24 | (c >> 16 & 0xFF) * a / 255 << 16 | (c >> 8 & 0xFF) * a / 255 << 8 | (c & 0xFF) * a / 255;
        }
    }
    return out;
}

void registerBitmapApi(api::ModuleDef& m) {
    reg(m, 29, "PATBLT", &PatBlt);
    reg(m, 34, "BITBLT", &BitBlt);
    reg(m, 35, "STRETCHBLT", &StretchBlt);
    reg(m, 48, "CREATEBITMAP", &CreateBitmap);
    reg(m, 49, "CREATEBITMAPINDIRECT", &CreateBitmapIndirect);
    reg(m, 51, "CREATECOMPATIBLEBITMAP", &CreateCompatibleBitmap);
    reg(m, 74, "GETBITMAPBITS", &GetBitmapBits);
    reg(m, 106, "SETBITMAPBITS", &SetBitmapBits);
    reg(m, 156, "CREATEDISCARDABLEBITMAP", &CreateDiscardableBitmap);
    reg(m, 162, "GETBITMAPDIMENSION", &GetBitmapDimension);
    reg(m, 163, "SETBITMAPDIMENSION", &SetBitmapDimension);
    reg(m, 407, "CREATEUSERBITMAP", &CreateUserBitmap);
    reg(m, 409, "CREATEUSERDISCARDABLEBITMAP", &CreateUserDiscardableBitmap);
    reg(m, 439, "STRETCHDIBITS", &StretchDIBits);
    reg(m, 440, "SETDIBITS", &SetDIBits);
    reg(m, 441, "GETDIBITS", &GetDIBits);
    reg(m, 442, "CREATEDIBITMAP", &CreateDIBitmap);
    reg(m, 443, "SETDIBITSTODEVICE", &SetDIBitsToDevice);
    reg(m, 468, "GETBITMAPDIMENSIONEX", &GetBitmapDimensionEx);
    reg(m, 478, "SETBITMAPDIMENSIONEX", &SetBitmapDimensionEx);
}
}  // namespace gdi
