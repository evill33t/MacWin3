// Icons inside program files, without loading the programs: 16-bit (NE) and 32-bit (PE) executables and
// .ICO files.
#include <sys/stat.h>

#include <algorithm>
#include <list>
#include <map>

#include "ext/shell.h"
#include "kernel/module.h"

namespace shell {
namespace {

struct Span { u32 off = 0, size = 0; };
struct IconFile {
    std::string host;
    timespec mtime{};
    off_t size = 0;
    std::vector<u8> data;
    bool holdsIcons = false;                       // an executable or icon file
    bool ico = false;
    std::vector<Span> groups;
    std::map<u32, Span> images;                    // RT_ICON id -> bytes
};
std::list<IconFile> g_cache;                       // most recent first
constexpr size_t kCacheFiles = 4;                  // Program Manager asks for icon after icon of one file

struct Reader {
    const std::vector<u8>& d;
    bool has(u64 off, u64 n) const { return off + n <= d.size(); }
    u16 w(u64 off) const { return has(off, 2) ? u16(d[off] | d[off + 1] << 8) : 0; }
    u32 l(u64 off) const { return has(off, 4) ? u32(w(off)) | u32(w(off + 2)) << 16 : 0; }
};

void parseNe(const Reader& r, u32 ne, IconFile& f) {
    f.holdsIcons = true;
    const u16 rel = r.w(ne + 0x24);
    if (!rel || rel == r.w(ne + 0x26)) return;     // no resource table
    u64 p = u64(ne) + rel;
    const u16 shift = r.w(p);
    if (shift > 16) return;
    p += 2;
    std::vector<Span> loose;
    while (r.has(p, 8)) {
        const u16 type = r.w(p), count = r.w(p + 2);
        if (!type) break;
        p += 8;
        for (u32 i = 0; i < count && r.has(p, 12); i++, p += 12) {
            Span s{u32(r.w(p)) << shift, u32(r.w(p + 2)) << shift};
            if (s.off >= r.d.size()) continue;
            s.size = std::min<u32>(s.size, u32(r.d.size()) - s.off);
            if (type == (0x8000 | RT_GROUP_ICON)) f.groups.push_back(s);
            else if (type == (0x8000 | RT_ICON)) { f.images[u32(r.w(p + 6)) & 0x7FFF] = s; loose.push_back(s); }
        }
    }
    if (f.groups.empty() && !loose.empty()) {      // Windows 2 programs have icons without groups
        f.images.clear();
        f.groups = loose;
        f.ico = true;
    }
}

void parsePe(const Reader& r, u32 pe, IconFile& f) {
    f.holdsIcons = true;
    const u16 sections = r.w(pe + 6), optSize = r.w(pe + 20), magic = r.w(pe + 24);
    const u32 dir = pe + 24 + (magic == 0x20B ? 112 : 96) + 2 * 8, table = pe + 24 + optSize;
    const u32 rva = r.l(dir);
    if (!rva) return;
    auto fileOff = [&](u32 a) -> u32 {
        for (u32 i = 0; i < sections; i++) {
            const u32 s = table + i * 40, va = r.l(s + 12), raw = r.l(s + 16), size = std::max(r.l(s + 8), raw);
            if (a >= va && a - va < size) return a - va < raw ? r.l(s + 20) + (a - va) : 0;
        }
        return 0;
    };
    const u32 base = fileOff(rva);
    if (!base) return;
    // Three levels: type, name, language. Offsets are relative to base; bit 31 marks a subdirectory.
    auto entries = [&](u32 rel) {
        std::vector<std::pair<u32, u32>> v;
        const u64 d = u64(base) + rel;
        const u32 n = u32(r.w(d + 12)) + r.w(d + 14);
        for (u32 i = 0; i < n && r.has(d + 16 + i * 8, 8); i++) v.emplace_back(r.l(d + 16 + i * 8), r.l(d + 20 + i * 8));
        return v;
    };
    constexpr u32 kSub = 0x80000000u;
    for (auto [type, typeOff] : entries(0)) {
        if ((type != RT_ICON && type != RT_GROUP_ICON) || !(typeOff & kSub)) continue;
        for (auto [name, nameOff] : entries(typeOff & ~kSub)) {
            u32 leaf = nameOff;
            if (leaf & kSub) {
                auto lang = entries(leaf & ~kSub);
                if (lang.empty()) continue;
                leaf = lang[0].second;
            }
            if (leaf & kSub) continue;
            Span s{fileOff(r.l(u64(base) + leaf)), r.l(u64(base) + leaf + 4)};
            if (!s.off || s.off >= r.d.size()) continue;
            s.size = std::min<u32>(s.size, u32(r.d.size()) - s.off);
            if (type == RT_GROUP_ICON) f.groups.push_back(s); else f.images[name] = s;
        }
    }
}

IconFile* load(const std::string& dosPath) {
    auto host = vfs::toHost(dosPath);
    struct stat st;
    if (!host || stat(host->c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (64 << 20)) return nullptr;
    for (auto it = g_cache.begin(); it != g_cache.end(); ++it)
        if (it->host == *host && it->size == st.st_size && it->mtime.tv_sec == st.st_mtimespec.tv_sec && it->mtime.tv_nsec == st.st_mtimespec.tv_nsec) {
            g_cache.splice(g_cache.begin(), g_cache, it);
            return &g_cache.front();
        }
    IconFile f;
    f.host = *host;
    f.size = st.st_size;
    f.mtime = st.st_mtimespec;
    if (!vfs::readAll(dosPath, f.data)) return nullptr;
    const Reader r{f.data};
    if (r.w(0) == 0x5A4D) {
        const u32 h = r.l(0x3C);
        const u16 sig = r.w(h);
        if (sig == 0x454E) parseNe(r, h, f);
        else if (sig == 0x4550) parsePe(r, h, f);
        // Plain DOS programs are executables too, they just never have icons.
        else f.holdsIcons = true;
    } else if (r.w(0) == 0 && r.w(2) == 1 && r.w(4) && r.has(6, u64(r.w(4)) * 16)) {
        f.holdsIcons = f.ico = true;
        f.groups.push_back({0, u32(f.data.size())});
    }
    if (!f.holdsIcons) f.data.clear();
    g_cache.push_front(std::move(f));
    if (g_cache.size() > kCacheFiles) g_cache.pop_back();
    return &g_cache.front();
}

// Images of a group resource or .ICO directory, closest to the wanted size first, then by colours.
struct Candidate { Span at; int w = 0, bpp = 0; };
std::vector<Candidate> candidates(const IconFile& f, const Span& g, int size) {
    const Reader r{f.data};
    std::vector<Candidate> v;
    const bool file = f.ico && r.w(g.off) == 0;
    if (f.ico && !file) return {{g, size, 0}};     // a loose RT_ICON
    const u32 step = file ? 16 : 14;
    for (u32 i = 0; i < r.w(g.off + 4); i++) {
        const u32 e = g.off + 6 + i * step;
        if (!r.has(e, step) || e + step > g.off + g.size) break;
        Candidate c;
        if (file) c.at = {r.l(e + 12), r.l(e + 8)};
        else if (auto it = f.images.find(r.w(e + 12)); it != f.images.end()) c.at = it->second;
        if (!c.at.size || !r.has(c.at.off, 40)) continue;
        c.at.size = std::min<u32>(c.at.size, u32(f.data.size()) - c.at.off);
        // The directory often lies about the depth; the bitmap header does not.
        const bool dib = r.l(c.at.off) == 40;
        c.w = dib ? int(r.l(c.at.off + 4)) : f.data[e] ? f.data[e] : 256;
        c.bpp = dib ? r.w(c.at.off + 14) : r.w(e + 6);
        if (r.l(c.at.off) == 0x474E5089) continue; // PNG images of modern .ICO files
        v.push_back(c);
    }
    std::stable_sort(v.begin(), v.end(), [&](const Candidate& a, const Candidate& b) {
        const s64 da = std::abs(s64(a.w) - size), db = std::abs(s64(b.w) - size);
        return da != db ? da < db : a.bpp > b.bpp;
    });
    return v;
}
}  // namespace

std::optional<int> iconCount(const std::string& dosPath) {
    IconFile* f = load(dosPath);
    if (!f || !f->holdsIcons) return std::nullopt;
    return int(f->groups.size());
}

gdi::IconImage iconFromFile(const std::string& dosPath, int index, int size) {
    IconFile* f = load(dosPath);
    if (!f || index < 0 || index >= int(f->groups.size())) return {};
    for (const Candidate& c : candidates(*f, f->groups[size_t(index)], size)) {
        gdi::IconImage img = gdi::decodeIcon(f->data.data() + c.at.off, c.at.size, false);
        if (img.img) return img;
    }
    return {};
}
}  // namespace shell
