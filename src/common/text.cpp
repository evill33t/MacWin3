// Character set conversion: Windows-1252 and OEM code page 437 <-> UTF-8.
#include <algorithm>

#include "core/memory.h"

namespace text {
namespace {
// Windows-1252 0x80..0x9F; 0 = undefined.
constexpr u16 kCp1252Hi[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
// Code page 437 0x80..0xFF.
constexpr u16 kCp437Hi[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};

void appendUtf8(std::string& o, u32 c) {
    if (c < 0x80) o += char(c);
    else if (c < 0x800) { o += char(0xC0 | c >> 6); o += char(0x80 | (c & 63)); }
    else { o += char(0xE0 | c >> 12); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
}
u32 cp1252ToUni(u8 c) { return (c >= 0x80 && c < 0xA0) ? kCp1252Hi[c - 0x80] : c; }
char uniToCp1252(u32 c) {
    if (c < 0x80 || (c >= 0xA0 && c <= 0xFF)) return char(c);
    for (int i = 0; i < 32; i++) if (kCp1252Hi[i] == c) return char(0x80 + i);
    switch (c) {
        case 0x2010: case 0x2011: case 0x2012: case 0x2212: return '-';
        case 0x2032: return '\''; case 0x2033: return '"';
        case 0x2028: case 0x2029: return '\n';
        case 0x202F: case 0x2009: case 0x2007: return ' ';
        default: return '?';
    }
}
}  // namespace

std::string toUtf8(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (u8 c : s) { u32 u = cp1252ToUni(c); appendUtf8(o, u ? u : 0xFFFD); }
    return o;
}

std::string fromUtf8(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        u8 b = u8(s[i]);
        u32 c; int n;
        if (b < 0x80) { c = b; n = 1; }
        else if (b >= 0xF0) { c = b & 7; n = 4; }
        else if (b >= 0xE0) { c = b & 15; n = 3; }
        else if (b >= 0xC0) { c = b & 31; n = 2; }
        else { i++; o += '?'; continue; }
        bool ok = i + n <= s.size();
        for (int k = 1; ok && k < n; k++) {
            if ((u8(s[i + k]) & 0xC0) != 0x80) ok = false;
            else c = c << 6 | (u8(s[i + k]) & 63);
        }
        if (!ok) { i++; o += '?'; continue; }
        i += n;
        // macOS file names use decomposed accents; fold the common combining marks onto the base letter.
        if (c >= 0x300 && c <= 0x36F && !o.empty()) {
            static const struct { char base; u16 mark; u8 out; } kComp[] = {
                {'A', 0x300, 0xC0}, {'A', 0x301, 0xC1}, {'A', 0x302, 0xC2}, {'A', 0x303, 0xC3}, {'A', 0x308, 0xC4}, {'A', 0x30A, 0xC5},
                {'C', 0x327, 0xC7}, {'E', 0x300, 0xC8}, {'E', 0x301, 0xC9}, {'E', 0x302, 0xCA}, {'E', 0x308, 0xCB}, {'I', 0x300, 0xCC},
                {'I', 0x301, 0xCD}, {'I', 0x302, 0xCE}, {'I', 0x308, 0xCF}, {'N', 0x303, 0xD1}, {'O', 0x300, 0xD2}, {'O', 0x301, 0xD3},
                {'O', 0x302, 0xD4}, {'O', 0x303, 0xD5}, {'O', 0x308, 0xD6}, {'U', 0x300, 0xD9}, {'U', 0x301, 0xDA}, {'U', 0x302, 0xDB},
                {'U', 0x308, 0xDC}, {'Y', 0x301, 0xDD}, {'S', 0x30C, 0x8A}, {'Z', 0x30C, 0x8E}};
            char last = o.back();
            bool low = last >= 'a' && last <= 'z';
            char base = low ? char(last - 32) : last;
            for (auto& k : kComp)
                if (k.base == base && k.mark == c) { o.back() = char(low ? lower(k.out) : k.out); break; }
            continue;
        }
        o += uniToCp1252(c);
    }
    return o;
}

std::string oemToAnsi(std::string_view s) {
    std::string o;
    for (u8 c : s) o += c < 0x80 ? char(c) : uniToCp1252(kCp437Hi[c - 0x80]);
    return o;
}

std::string ansiToOem(std::string_view s) {
    std::string o;
    for (u8 c : s) {
        if (c < 0x80) { o += char(c); continue; }
        u32 u = cp1252ToUni(c);
        const u16* e = std::find(kCp437Hi, kCp437Hi + 128, u16(u));
        o += e != kCp437Hi + 128 ? char(0x80 + (e - kCp437Hi)) : '_';
    }
    return o;
}

u8 upper(u8 c) {
    if (c >= 'a' && c <= 'z') return u8(c - 32);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return u8(c - 32);
    if (c == 0x9A || c == 0x9C || c == 0x9E) return u8(c - 16);
    if (c == 0xFF) return 0x9F;
    return c;
}
u8 lower(u8 c) {
    if (c >= 'A' && c <= 'Z') return u8(c + 32);
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return u8(c + 32);
    if (c == 0x8A || c == 0x8C || c == 0x8E) return u8(c + 16);
    if (c == 0x9F) return 0xFF;
    return c;
}
std::string upperStr(std::string_view s) { std::string o(s); for (char& c : o) c = char(upper(u8(c))); return o; }
int icmp(std::string_view a, std::string_view b) {
    size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; i++) { int d = int(upper(u8(a[i]))) - int(upper(u8(b[i]))); if (d) return d; }
    return a.size() < b.size() ? -1 : a.size() > b.size();
}
}  // namespace text
