#include "gdi/fnt.h"

#include <algorithm>

namespace fnt {
namespace {

// Bounds-checked little-endian reader; out-of-range reads give 0 and mark the reader as failed.
struct Reader {
    const u8* p;
    size_t n;
    bool bad = false;
    u8 b(size_t o) { if (o >= n) { bad = true; return 0; } return p[o]; }
    u16 w(size_t o) { u16 lo = b(o); return u16(lo | b(o + 1) << 8); }
    s16 sw(size_t o) { return s16(w(o)); }
    u32 d(size_t o) { u32 lo = w(o); return lo | u32(w(o + 2)) << 16; }
    std::string z(size_t o, size_t max) {
        std::string s;
        while (s.size() < max && o < n && p[o]) s += char(p[o++]);
        return s;
    }
};

// Offsets in the packed FNT header.
enum : size_t {
    kVersion = 0, kSize = 2, kType = 66, kPoints = 68, kVertRes = 70, kHorizRes = 72, kAscent = 74, kIntLead = 76,
    kExtLead = 78, kItalic = 80, kUnderline = 81, kStrikeOut = 82, kWeight = 83, kCharSet = 85, kPixWidth = 86,
    kPixHeight = 88, kPitchFamily = 90, kAveWidth = 91, kMaxWidth = 93, kFirst = 95, kLast = 96, kDefault = 97,
    kBreak = 98, kFace = 105, kBitsOffset = 113, kTable20 = 118, kTable30 = 148
};

void put16(std::vector<u8>& v, u16 x) { v.push_back(u8(x)); v.push_back(u8(x >> 8)); }
void put32(std::vector<u8>& v, u32 x) { put16(v, u16(x)); put16(v, u16(x >> 16)); }
void patch16(std::vector<u8>& v, size_t at, u16 x) { v[at] = u8(x); v[at + 1] = u8(x >> 8); }

}  // namespace

FontPtr parse(const u8* p, size_t n) {
    Reader r{p, n};
    if (n < kTable20) return nullptr;
    auto f = std::make_shared<Font>();
    f->version = r.w(kVersion);
    if (f->version != 0x200 && f->version != 0x300) return nullptr;
    u32 size = r.d(kSize);
    if (size >= kTable20 && size <= n) { n = size; r.n = size; }
    u16 type = r.w(kType);
    f->vector = type & 1;
    if (type & 4) return nullptr;                       // bits at an absolute memory address: ROM fonts only
    f->points = r.w(kPoints);
    f->vertRes = std::max<int>(1, r.w(kVertRes));
    f->horizRes = std::max<int>(1, r.w(kHorizRes));
    f->ascent = r.w(kAscent);
    f->internalLeading = r.w(kIntLead);
    f->externalLeading = r.w(kExtLead);
    f->italic = r.b(kItalic) != 0;
    f->underline = r.b(kUnderline) != 0;
    f->strikeOut = r.b(kStrikeOut) != 0;
    f->weight = r.w(kWeight) ? r.w(kWeight) : 400;
    f->charSet = r.b(kCharSet);
    f->fixedWidth = r.w(kPixWidth);
    f->height = r.w(kPixHeight);
    f->pitchAndFamily = r.b(kPitchFamily);
    f->aveWidth = r.w(kAveWidth);
    f->maxWidth = r.w(kMaxWidth);
    f->first = r.b(kFirst);
    f->last = r.b(kLast);
    f->defChar = r.b(kDefault);
    f->breakChar = r.b(kBreak);
    f->face = r.z(r.d(kFace), 31);
    if (f->last < f->first || f->height <= 0 || f->height > 4096) return nullptr;
    int count = f->last - f->first + 1;
    if (f->defChar >= count) f->defChar = 0;
    if (f->breakChar >= count) f->breakChar = 0;

    u32 bits = r.d(kBitsOffset);
    f->bitsEnd = u32(n);
    f->glyphs.resize(size_t(count));
    size_t table = f->version == 0x300 ? kTable30 : kTable20;
    if (f->vector) {
        // Fixed pitch stroke fonts list offsets only, proportional ones offset and width.
        size_t step = f->fixedWidth ? 2 : 4;
        for (int i = 0; i < count; i++) {
            Font::Glyph& g = f->glyphs[size_t(i)];
            g.off = bits + r.w(table + size_t(i) * step);
            g.width = f->fixedWidth ? f->fixedWidth : r.w(table + size_t(i) * step + 2);
        }
    } else {
        size_t step = f->version == 0x300 ? 6 : 4;
        for (int i = 0; i < count; i++) {
            Font::Glyph& g = f->glyphs[size_t(i)];
            g.width = r.w(table + size_t(i) * step);
            g.off = f->version == 0x300 ? r.d(table + size_t(i) * step + 2) : r.w(table + size_t(i) * step + 2);
            if (g.width > 4096) return nullptr;
        }
    }
    if (r.bad) return nullptr;
    int widest = 0, sum = 0;
    for (auto& g : f->glyphs) { widest = std::max(widest, g.width); sum += g.width; }
    if (f->maxWidth <= 0) f->maxWidth = widest;
    if (f->aveWidth <= 0) f->aveWidth = std::max(1, sum / count);
    f->data.assign(p, p + n);
    return f;
}

bool Font::pixel(u8 c, int x, int y) const {
    const Glyph& g = glyphs[index(c)];
    if (vector || x < 0 || y < 0 || x >= g.width || y >= height) return false;
    // Glyph bitmaps are stored as byte columns: all rows of the leftmost 8 pixels first.
    size_t at = size_t(g.off) + size_t(x / 8) * size_t(height) + size_t(y);
    return at < data.size() && (data[at] >> (7 - x % 8) & 1);
}

std::vector<Stroke> Font::strokes(u8 c) const {
    std::vector<Stroke> out;
    if (!vector) return out;
    size_t i = index(c);
    size_t at = glyphs[i].off;
    size_t end = i + 1 < glyphs.size() && glyphs[i + 1].off > glyphs[i].off ? glyphs[i + 1].off : data.size();
    end = std::min(end, data.size());
    int x = 0, y = 0;
    bool up = true;
    while (at < end) {
        s8 dx = s8(data[at]);
        if (dx == -128) { up = true; at++; continue; }   // pen up marker
        if (at + 1 >= end) break;
        x += dx;
        y += s8(data[at + 1]);
        at += 2;
        out.push_back({up, x, y});
        up = false;
    }
    return out;
}

std::vector<NeRes> neResources(const u8* p, size_t n) {
    std::vector<NeRes> out;
    Reader r{p, n};
    if (n < 0x40 || r.w(0) != 0x5A4D) return out;
    size_t ne = r.d(0x3C);
    if (r.w(ne) != 0x454E || r.bad) return out;
    size_t table = ne + r.w(ne + 0x24);
    if (table == ne + r.w(ne + 0x26)) return out;        // resource table empty: next table starts here
    unsigned shift = r.w(table);
    if (shift > 16) return out;
    auto nameAt = [&](u16 off) { size_t o = table + off; u8 len = r.b(o); std::string s; for (int i = 0; i < len; i++) s += char(r.b(o + 1 + size_t(i))); return s; };
    size_t at = table + 2;
    while (!r.bad) {
        u16 type = r.w(at), count = r.w(at + 2);
        if (!type) break;
        at += 8;
        for (int i = 0; i < count && !r.bad; i++, at += 12) {
            NeRes e;
            e.off = u32(r.w(at)) << shift;
            e.len = u32(r.w(at + 2)) << shift;
            u16 id = r.w(at + 6);
            if (type & 0x8000) e.typeId = type & 0x7FFF; else e.typeName = nameAt(type);
            if (id & 0x8000) e.nameId = id & 0x7FFF; else e.name = nameAt(id);
            if (e.off >= n) continue;
            e.len = std::min<u32>(e.len, u32(n - e.off));
            if (!r.bad) out.push_back(std::move(e));
        }
    }
    return out;
}

std::vector<FontPtr> parseLibrary(const u8* p, size_t n) {
    std::vector<FontPtr> out;
    if (n >= 2 && p[0] == 'M' && p[1] == 'Z') {
        for (const NeRes& e : neResources(p, n))
            if (e.typeId == 8)
                if (FontPtr f = parse(p + e.off, e.len)) out.push_back(f);
    } else if (FontPtr f = parse(p, n)) {
        out.push_back(f);
    }
    return out;
}

std::string fotTarget(const u8* p, size_t n) {
    std::vector<NeRes> res = neResources(p, n);
    for (const NeRes& e : res) {
        if (e.typeId != 0xCC) continue;                  // resource holding the outline file name
        Reader r{p + e.off, e.len};
        std::string s = r.z(0, 260);
        if (!s.empty()) return s;
    }
    return {};
}

std::vector<u8> makeFot(std::string_view ttfPath, std::string_view moduleName, const Font& m, std::string_view fullName,
                        std::string_view styleName, bool hidden) {
    constexpr int kShift = 4;
    auto align = [](std::vector<u8>& v, size_t a) { while (v.size() % a) v.push_back(0); };

    // FONTDIR: count, then one entry per font (ordinal + the FNT header without its variable part + names).
    std::vector<u8> dir;
    put16(dir, 1);
    put16(dir, 1);
    std::vector<u8> h(kTable20 - 5, 0);                  // header up to and including dfReserved (113 bytes)
    auto h16 = [&](size_t at, int v) { patch16(h, at, u16(v)); };
    h16(kVersion, 0x200);
    h16(kType, hidden ? 0x83 : 0x03);                   // 3 marks a TrueType font: Control Panel picks a size itself
    h16(kPoints, m.points); h16(kVertRes, m.vertRes); h16(kHorizRes, m.horizRes);
    h16(kAscent, m.ascent); h16(kIntLead, m.internalLeading); h16(kExtLead, m.externalLeading);
    h[kItalic] = m.italic; h[kUnderline] = 0; h[kStrikeOut] = 0;
    h16(kWeight, m.weight); h[kCharSet] = m.charSet;
    h16(kPixWidth, m.fixedWidth); h16(kPixHeight, m.height); h[kPitchFamily] = m.pitchAndFamily;
    h16(kAveWidth, m.aveWidth); h16(kMaxWidth, m.maxWidth);
    h[kFirst] = m.first; h[kLast] = m.last; h[kDefault] = m.defChar; h[kBreak] = m.breakChar;
    dir.insert(dir.end(), h.begin(), h.end());
    auto z = [](std::vector<u8>& v, std::string_view s) { v.insert(v.end(), s.begin(), s.end()); v.push_back(0); };
    z(dir, "");                                          // device name
    z(dir, fullName);
    z(dir, m.face);
    z(dir, styleName);

    std::vector<u8> path;
    z(path, ttfPath);

    std::vector<u8> o(0x40, 0);
    o[0] = 'M'; o[1] = 'Z';
    patch16(o, 0x08, 4);                                 // header paragraphs
    patch16(o, 0x18, 0x40);
    patch16(o, 0x3C, 0x80);
    static const u8 stub[] = {0xB8, 0x01, 0x4C, 0xCD, 0x21};   // mov ax,4C01h / int 21h
    o.insert(o.end(), stub, stub + sizeof stub);
    o.resize(0x80, 0);

    size_t ne = o.size();
    o.resize(ne + 0x40, 0);
    o[ne] = 'N'; o[ne + 1] = 'E'; o[ne + 2] = 5; o[ne + 3] = 10;
    patch16(o, ne + 0x0C, 0x8300);                       // library, no automatic data
    patch16(o, ne + 0x32, kShift);
    o[ne + 0x36] = 2;                                    // Windows
    patch16(o, ne + 0x3E, 0x0300);
    patch16(o, ne + 0x22, 0x40);                         // segment table (empty)

    size_t rt = o.size();
    patch16(o, ne + 0x24, u16(rt - ne));
    put16(o, kShift);
    size_t dirEntry = 0, pathEntry = 0;
    put16(o, 0x8007); put16(o, 1); put32(o, 0);
    dirEntry = o.size();
    for (int i = 0; i < 6; i++) put16(o, 0);
    put16(o, 0x80CC); put16(o, 1); put32(o, 0);
    pathEntry = o.size();
    for (int i = 0; i < 6; i++) put16(o, 0);
    put16(o, 0);
    size_t dirName = o.size() - rt;
    static const char kFontDir[] = "FONTDIR";
    o.push_back(7);
    o.insert(o.end(), kFontDir, kFontDir + 7);
    o.push_back(0);

    patch16(o, ne + 0x26, u16(o.size() - ne));           // resident names: module name
    std::string mod(moduleName.substr(0, 8));
    o.push_back(u8(mod.size()));
    o.insert(o.end(), mod.begin(), mod.end());
    put16(o, 0);
    o.push_back(0);
    patch16(o, ne + 0x28, u16(o.size() - ne));           // module references (none)
    patch16(o, ne + 0x2A, u16(o.size() - ne));           // imported names
    o.push_back(0);
    patch16(o, ne + 0x04, u16(o.size() - ne));           // entry table
    patch16(o, ne + 0x06, 2);
    put16(o, 0);
    std::string desc = "FONTRES:" + m.face;
    size_t nonRes = o.size();
    o[ne + 0x2C] = u8(nonRes); o[ne + 0x2D] = u8(nonRes >> 8);
    o.push_back(u8(std::min<size_t>(desc.size(), 255)));
    o.insert(o.end(), desc.begin(), desc.begin() + long(std::min<size_t>(desc.size(), 255)));
    put16(o, 0);
    o.push_back(0);
    patch16(o, ne + 0x20, u16(o.size() - nonRes));

    auto place = [&](size_t entry, const std::vector<u8>& data, u16 id) {
        align(o, 1u << kShift);
        size_t at = o.size();
        o.insert(o.end(), data.begin(), data.end());
        align(o, 1u << kShift);
        patch16(o, entry, u16(at >> kShift));
        patch16(o, entry + 2, u16((o.size() - at) >> kShift));
        patch16(o, entry + 4, 0x0C50);
        patch16(o, entry + 6, id);
    };
    place(dirEntry, dir, u16(dirName));
    place(pathEntry, path, 0x8001);
    return o;
}

}  // namespace fnt
