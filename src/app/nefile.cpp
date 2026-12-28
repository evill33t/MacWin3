#include "app/nefile.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

#include "core/memory.h"

namespace {

struct Bytes {
    const std::vector<u8>& v;
    bool has(size_t o, size_t n) const { return o <= v.size() && n <= v.size() - o; }
    u8 b(size_t o) const { return has(o, 1) ? v[o] : 0; }
    u16 w(size_t o) const { return has(o, 2) ? u16(v[o] | v[o + 1] << 8) : 0; }
    u32 d(size_t o) const { return u32(w(o)) | u32(w(o + 2)) << 16; }
    std::string pascal(size_t o) const {
        size_t n = b(o);
        return has(o + 1, n) ? std::string(v.begin() + long(o) + 1, v.begin() + long(o + 1 + n)) : std::string();
    }
};

struct Res { u16 type; u16 id; std::string typeName, name; size_t off, size; };

// Icon DIB: header with doubled height, colour table, XOR bits, AND mask; rows bottom-up, 4-byte aligned.
HostImage decodeIconDib(const Bytes& f, size_t o, size_t size) {
    HostImage img;
    if (!f.has(o, size) || size < 12) return img;
    u32 hdr = f.d(o);
    int w, h2, bpp;
    size_t entry;
    u32 used = 0;
    if (hdr == 12) { w = f.w(o + 4); h2 = f.w(o + 6); bpp = f.w(o + 10); entry = 3; }
    else if (hdr >= 40 && size >= 40) { w = int(f.d(o + 4)); h2 = int(f.d(o + 8)); bpp = f.w(o + 14); used = f.d(o + 32); entry = 4; if (f.d(o + 16)) return img; }
    else return img;
    int h = h2 / 2;
    if (w <= 0 || h <= 0 || w > 256 || h > 256) return img;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return img;
    size_t colors = bpp <= 8 ? (used && used <= (1u << bpp) ? used : size_t(1) << bpp) : 0;
    size_t pal = o + hdr, xorBits = pal + colors * entry;
    size_t xs = size_t((w * bpp + 31) / 32) * 4, as = size_t((w + 31) / 32) * 4;
    size_t andBits = xorBits + xs * size_t(h);
    if (andBits > o + size) return img;
    bool hasAnd = andBits + as * size_t(h) <= o + size;
    img.w = w;
    img.h = h;
    img.px.assign(size_t(w) * size_t(h), 0);
    for (int y = 0; y < h; ++y) {
        size_t xr = xorBits + xs * size_t(h - 1 - y), ar = andBits + as * size_t(h - 1 - y);
        for (int x = 0; x < w; ++x) {
            u32 rgb = 0;
            if (bpp <= 8) {
                u32 i = bpp == 1 ? f.b(xr + size_t(x / 8)) >> (7 - x % 8) & 1 : bpp == 4 ? f.b(xr + size_t(x / 2)) >> (x % 2 ? 0 : 4) & 15 : f.b(xr + size_t(x));
                if (i < colors) { size_t p = pal + i * entry; rgb = u32(f.b(p + 2)) << 16 | u32(f.b(p + 1)) << 8 | f.b(p); }
            } else {
                size_t p = xr + size_t(x) * size_t(bpp / 8);
                rgb = u32(f.b(p + 2)) << 16 | u32(f.b(p + 1)) << 8 | f.b(p);
            }
            bool clear = hasAnd && (f.b(ar + size_t(x / 8)) >> (7 - x % 8) & 1);
            // "Invert the screen" pixels (mask set, colour not black) have no meaning in the Dock: draw them dark.
            if (clear) img.px[size_t(y) * size_t(w) + size_t(x)] = rgb ? 0xFF202020 : 0;
            else img.px[size_t(y) * size_t(w) + size_t(x)] = 0xFF000000 | rgb;
        }
    }
    return img;
}

// 16-bit version resources are nested blocks {u16 size, u16 valueSize, char key[], pad, value, pad, children}.
void readVersion(const Bytes& f, size_t o, size_t end, int depth, bool inStrings, std::map<std::string, std::string>& out) {
    while (o + 4 < end && depth < 6) {
        size_t size = f.w(o), vsize = f.w(o + 2);
        if (size < 5 || o + size > end) return;
        size_t k = o + 4, ke = k;
        while (ke < o + size && f.b(ke)) ++ke;
        std::string key(f.v.begin() + long(k), f.v.begin() + long(ke));
        size_t val = o + ((ke + 1 - o + 3) & ~size_t(3));
        size_t kids = val + ((vsize + 3) & ~size_t(3));
        if (inStrings && depth == 3) {
            std::string s;
            for (size_t i = val; i < val + vsize && i < o + size && f.b(i); ++i) s += char(f.b(i));
            if (!s.empty() && !out.count(key)) out[key] = s;
        } else if (depth == 0 || key == "StringFileInfo" || inStrings) {
            readVersion(f, kids, o + size, depth + 1, inStrings || key == "StringFileInfo", out);
        }
        o += (size + 3) & ~size_t(3);
    }
}

bool isWord(const std::string& s, size_t at, size_t n) {
    return (at == 0 || !isalnum(u8(s[at - 1]))) && (at + n >= s.size() || !isalnum(u8(s[at + n])));
}
void removeWord(std::string& s, const char* w) {
    std::string low = text::upperStr(s), k = text::upperStr(w);
    for (size_t at; (at = low.find(k)) != std::string::npos;) {
        if (!isWord(low, at, k.size())) return;
        s.erase(at, k.size());
        low.erase(at, k.size());
    }
}
std::string squeeze(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (u8(c) < 32) c = ' ';
        if (c == ' ' && (r.empty() || r.back() == ' ')) continue;
        r += c;
    }
    while (!r.empty() && strchr(" -,.:;(", r.back())) r.pop_back();
    size_t b = r.find_first_not_of(" -,.:;");
    return b == std::string::npos ? "" : r.substr(b);
}
}  // namespace

NeInfo NeInfo::load(const std::string& path) {
    NeInfo n;
    std::ifstream in(path, std::ios::binary);
    if (!in) { n.error = "cannot open the file"; return n; }
    std::vector<u8> data((std::istreambuf_iterator<char>(in)), {});
    Bytes f{data};
    if (f.w(0) != 0x5A4D) { n.error = "not a program file"; return n; }
    size_t ne = f.d(0x3C);
    if (f.w(ne) != 0x454E || !f.has(ne, 0x40)) {
        n.error = f.d(ne) == 0x4550 ? "a 32-bit Windows program; MacWin3 runs 16-bit Windows 3.x programs" : "a DOS program; MacWin3 runs Windows 3.x programs";
        return n;
    }
    if (u8 os = f.b(ne + 0x36); os != 2 && os != 0 && os != 4) { n.error = "not a Windows program"; return n; }
    n.isDll = f.w(ne + 0x0C) & 0x8000;
    n.moduleName = f.pascal(ne + f.w(ne + 0x26));
    if (f.d(ne + 0x2C)) n.description = f.pascal(f.d(ne + 0x2C));
    for (size_t i = 0, table = ne + f.w(ne + 0x28); i < f.w(ne + 0x1E) && f.has(table + i * 2, 2); ++i)
        if (std::string s = f.pascal(ne + f.w(ne + 0x2A) + f.w(table + i * 2)); !s.empty()) n.imports.push_back(s);

    // Resource table
    std::vector<Res> res;
    size_t rt = ne + f.w(ne + 0x24);
    if (f.w(ne + 0x24) != f.w(ne + 0x26)) {
        int shift = f.w(rt) & 31;
        for (size_t t = rt + 2; f.has(t, 8) && f.w(t);) {
            u16 type = f.w(t), count = f.w(t + 2);
            for (size_t i = 0; i < count; ++i) {
                size_t e = t + 8 + i * 12;
                if (!f.has(e, 12)) break;
                Res r;
                r.type = type & 0x8000 ? u16(type & 0x7FFF) : 0;
                u16 id = f.w(e + 6);
                r.id = id & 0x8000 ? u16(id & 0x7FFF) : 0;
                if (!r.id) r.name = f.pascal(rt + id);
                r.off = size_t(f.w(e)) << shift;
                r.size = size_t(f.w(e + 2)) << shift;
                if (r.off < data.size()) { r.size = std::min(r.size, data.size() - r.off); res.push_back(r); }
            }
            t += 8 + size_t(count) * 12;
        }
    }
    for (const Res& g : res) {
        if (g.type == 16) readVersion(f, g.off, g.off + g.size, 0, false, n.version);
        if (g.type != 14) continue;
        HostImage best;
        int bestScore = -1;
        for (size_t i = 0; i < f.w(g.off + 4) && i < 32; ++i) {
            size_t e = g.off + 6 + i * 14;
            u16 id = f.w(e + 12);
            for (const Res& r : res) {
                if (r.type != 3 || r.id != id) continue;
                HostImage img = decodeIconDib(f, r.off, r.size);
                if (!img) continue;
                // Prefer 32x32 and larger, then colour depth.
                int score = std::min(img.w, 64) * 100 + int(f.w(r.off + 14));
                if (score > bestScore) { bestScore = score; best = std::move(img); }
                break;
            }
        }
        if (best) n.icons.push_back(std::move(best));
    }
    n.ok = true;
    return n;
}

const std::vector<std::string>& builtinModules() {
    static const std::vector<std::string> names = {
        "KERNEL", "USER", "GDI", "SYSTEM", "KEYBOARD", "MOUSE", "DISPLAY", "SOUND", "COMM", "SHELL", "COMMDLG", "DDEML", "OLECLI",
        "OLESVR", "MMSYSTEM", "TOOLHELP", "LZEXPAND", "VER", "WIN87EM", "MACPRN"};
    return names;
}

std::string NeInfo::displayName(const std::string& hostPath) const {
    std::string base = moduleName.empty() ? text::fromUtf8(std::filesystem::path(hostPath).stem().string()) : moduleName;
    // "Microsoft Windows Notepad application file" and the like: strip the boilerplate, keep what is left
    // when it still looks like a name.
    std::vector<std::string> candidates;
    for (const char* k : {"FileDescription", "ProductName"}) if (auto it = version.find(k); it != version.end()) candidates.push_back(it->second);
    // "Windows Xyz game" is prose; the module description usually has the title.
    bool prose = !candidates.empty() && text::upperStr(candidates[0]).ends_with(" GAME");
    candidates.insert(prose ? candidates.begin() : candidates.end(), description);
    for (std::string s : candidates) {
        for (const char* w : {"Microsoft(R)", "Microsoft\xAE", "Microsoft", "Windows(TM)", "Windows\x99", "Windows", "application file", "application", "applet", "accessory",
                              "accessories", "program file", "for", "game", "(TM)", "(R)", "(C)", "copyright", "version", "3.1", "3.10", "3.0"})
            removeWord(s, w);
        for (const char* sym : {"(TM)", "(R)", "(C)", "\xAE", "\x99", "\xA9"})
            for (size_t at; (at = s.find(sym)) != std::string::npos;) s.erase(at, strlen(sym));
        s = squeeze(s);
        if (s.size() < 2 || s.size() > 24 || std::count(s.begin(), s.end(), ' ') > 2) continue;
        if (std::any_of(s.begin(), s.end(), [](char c) { return isdigit(u8(c)) || c == ',' || c == ':'; })) continue;
        std::string up = text::upperStr(s);
        if (up.find("OPERATING SYSTEM") != std::string::npos || up.ends_with(".EXE") || up == "UTILITY" || up == "PROGRAM") continue;
        if (s == text::upperStr(s)) for (size_t i = 1; i < s.size(); ++i) if (isalpha(u8(s[i - 1]))) s[i] = char(text::lower(u8(s[i])));
        if (islower(u8(s[0]))) s[0] = char(text::upper(u8(s[0])));
        return text::toUtf8(s);
    }
    if (base == text::upperStr(base)) for (size_t i = 1; i < base.size(); ++i) base[i] = char(text::lower(u8(base[i])));
    if (!base.empty()) base[0] = char(text::upper(u8(base[0])));
    return text::toUtf8(base);
}
