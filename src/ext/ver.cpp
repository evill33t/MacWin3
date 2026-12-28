// VER.DLL: version resources of files on disk and the installation helpers built on them. The modules that
// MacWin3 implements itself have no file; they report version 3.10 so that installers leave them alone.
#include <algorithm>

#include "common/log.h"
#include "common/win16_consts.h"
#include "ext/ext.h"
#include "ext/lz.h"
#include "kernel/dosfs.h"
#include "kernel/module.h"

namespace {
using namespace win16;
using Bytes = std::vector<u8>;

u16 w16(const Bytes& b, size_t at) { u16 v = 0; if (at + 2 <= b.size()) std::memcpy(&v, &b[at], 2); return v; }
u32 w32(const Bytes& b, size_t at) { u32 v = 0; if (at + 4 <= b.size()) std::memcpy(&v, &b[at], 4); return v; }

// ---- files ---------------------------------------------------------------------------------------
std::string leafOf(const std::string& path) {
    size_t cut = path.find_last_of("\\/:");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}
std::string join(std::string dir, const std::string& leaf) {
    if (!dir.empty() && dir.back() != '\\' && dir.back() != ':') dir += '\\';
    return dir + leaf;
}
std::string locate(const std::string& name) {                // "" when there is no such file
    std::string full = vfs::fullPath(name);
    if (dos::exists(full)) return full;
    return vfs::searchPath(leafOf(name)).value_or("");
}
bool load(const std::string& path, Bytes& out) {             // compressed files are looked into as well
    if (!vfs::readAll(path, out)) return false;
    lz::Header h;
    if (!lz::parse(out.data(), out.size(), h)) return true;
    Bytes plain;
    if (!lz::expand(out, plain)) return false;
    out.swap(plain);
    return true;
}

// Position of a resource in a 16-bit executable.
struct Found { u32 off = 0, size = 0; };
Found findInFile(const Bytes& f, const ResId& type, const ResId& name) {
    if (w16(f, 0) != 0x5A4D) return {};
    size_t ne = w32(f, 0x3C);
    if (ne + 0x40 > f.size() || w16(f, ne) != 0x454E) return {};
    size_t table = ne + w16(f, ne + 0x24), end = ne + w16(f, ne + 0x26);
    if (table >= end || end > f.size()) return {};
    u16 shift = w16(f, table);
    if (shift > 15) return {};
    auto matches = [&](u16 id, const ResId& want) {
        if (id & 0x8000) return want.isInt() && want.id == (id & 0x7FFF);
        size_t s = table + id;
        if (want.isInt() || s >= f.size() || s + 1 + f[s] > f.size()) return false;
        return text::icmp(std::string_view(reinterpret_cast<const char*>(&f[s + 1]), f[s]), want.name) == 0;
    };
    for (size_t at = table + 2; at + 8 <= f.size();) {
        u16 id = w16(f, at), count = w16(f, at + 2);
        if (!id) break;
        at += 8;
        bool hit = matches(id, type);
        for (u16 i = 0; i < count && at + 12 <= f.size(); i++, at += 12) {
            if (!hit || !matches(w16(f, at + 6), name)) continue;
            Found r{u32(w16(f, at)) << shift, u32(w16(f, at + 2)) << shift};
            if (r.off >= f.size()) return {};
            r.size = std::min<u32>(r.size, u32(f.size()) - r.off);
            return r;
        }
    }
    return {};
}

// ---- version blocks --------------------------------------------------------------------------------
void pad4(Bytes& b) { while (b.size() % 4) b.push_back(0); }
void put16(Bytes& b, u16 v) { b.push_back(u8(v)); b.push_back(u8(v >> 8)); }
struct BlockWriter {                                         // a node: sizes, key, value, children
    Bytes& b;
    size_t start;
    BlockWriter(Bytes& out, const char* key, const void* value, u16 len) : b(out) {
        pad4(b);
        start = b.size();
        put16(b, 0);
        put16(b, len);
        b.insert(b.end(), key, key + strlen(key) + 1);
        pad4(b);
        auto* v = static_cast<const u8*>(value);
        b.insert(b.end(), v, v + len);
    }
    ~BlockWriter() { u16 n = u16(b.size() - start); std::memcpy(&b[start], &n, 2); }
};

Bytes syntheticVersion(const Module& m, const std::string& file) {
    static constexpr struct { const char* name; u16 sub; } kDrivers[] = {
        {"KEYBOARD", VFT2_DRV_KEYBOARD}, {"DISPLAY", VFT2_DRV_DISPLAY}, {"MOUSE", VFT2_DRV_MOUSE}, {"SYSTEM", VFT2_DRV_SYSTEM},
        {"SOUND", VFT2_DRV_SOUND}, {"COMM", VFT2_DRV_COMM}};
    u32 type = VFT_DLL, sub = 0;
    for (const auto& d : kDrivers) if (m.name == d.name) { type = VFT_DRV; sub = d.sub; }
    u32 fixed[13] = {VS_FFI_SIGNATURE, VS_FFI_STRUCVERSION, 0x0003000A, 0x00000067, 0x0003000A, 0x00000067,
                     VS_FFI_FILEFLAGSMASK, 0, VOS_DOS_WINDOWS16, type, sub, 0, 0};
    Bytes b;
    {
        BlockWriter root(b, "VS_VERSION_INFO", fixed, sizeof fixed);
        {
            BlockWriter strings(b, "StringFileInfo", nullptr, 0);
            BlockWriter table(b, "040904E4", nullptr, 0);
            std::string desc = m.description.empty() ? m.name : m.description;
            const std::pair<const char*, std::string> kText[] = {
                {"CompanyName", "MacWin3"}, {"FileDescription", desc}, {"FileVersion", "3.10"}, {"InternalName", m.name},
                {"OriginalFilename", file}, {"ProductName", "MacWin3"}, {"ProductVersion", "3.10"}};
            for (const auto& [key, value] : kText) BlockWriter(b, key, value.c_str(), u16(value.size() + 1));
        }
        BlockWriter vars(b, "VarFileInfo", nullptr, 0);
        static constexpr u16 kTranslation[2] = {0x0409, 0x04E4};
        BlockWriter(b, "Translation", kTranslation, sizeof kTranslation);
    }
    return b;
}

// Version data for a file name as programs give it. where is never 0 when something was found.
Bytes versionOf(const std::string& name, u32& where) {
    where = 0;
    std::string path = locate(name);
    if (!path.empty()) {
        Bytes f;
        if (!load(path, f)) return {};
        Found r = findInFile(f, ResId(u16(::RT_VERSION)), ResId(u16(VS_VERSION_INFO)));
        if (!r.size) {
            // The file of a built-in module has no resources.
            for (Module* m : kernel::modules())
                if (m->builtin && !text::icmp(m->dosPath, path)) { where = 1; return syntheticVersion(*m, text::upperStr(leafOf(path))); }
            return {};
        }
        where = r.off;
        // The block knows its exact size; the resource table rounds it up.
        u32 size = w16(f, r.off);
        if (!size || size > r.size) size = r.size;
        return Bytes(f.begin() + r.off, f.begin() + r.off + size);
    }
    std::string leaf = text::upperStr(leafOf(name)), stem = leaf.substr(0, leaf.find('.'));
    if (stem == "KRNL386" || stem == "KRNL286") stem = "KERNEL";
    Module* m = kernel::findModule(stem);
    if (!m || !m->builtin) return {};
    where = 1;
    return syntheticVersion(*m, leaf);
}

// One node of the tree inside a buffer; all offsets are relative to the start of the buffer.
struct Node { u32 at = 0, end = 0, value = 0, valueLen = 0, kids = 0; std::string key; };
bool readNode(const u8* b, u32 at, u32 end, Node& n) {
    if (at + 5 > end) return false;
    u16 size, len;
    std::memcpy(&size, b + at, 2);
    std::memcpy(&len, b + at + 2, 2);
    if (size < 5) return false;
    n.at = at;
    n.end = std::min(at + size, end);
    u32 k = at + 4;
    while (k < n.end && b[k]) k++;
    if (k >= n.end) return false;
    n.key.assign(reinterpret_cast<const char*>(b + at + 4), k - at - 4);
    n.value = std::min((k + 4) & ~3u, n.end);
    n.valueLen = std::min<u32>(len, n.end - n.value);
    n.kids = (n.value + n.valueLen + 3) & ~3u;
    return true;
}
bool queryNode(const u8* b, u32 size, const std::string& path, Node& n) {
    if (!readNode(b, 0, size, n)) return false;
    for (size_t i = 0; i < path.size();) {
        if (path[i] == '\\' || path[i] == '/') { i++; continue; }
        size_t e = std::min(path.find_first_of("\\/", i), path.size());
        std::string_view part(path.data() + i, e - i);
        Node c;
        u32 at = n.kids;
        bool hit = false;
        while (!hit && readNode(b, at, n.end, c)) {
            hit = text::icmp(c.key, part) == 0;
            at = (c.end + 3) & ~3u;
        }
        if (!hit) return false;
        n = c;
        i = e;
    }
    return true;
}

// ---- information functions -----------------------------------------------------------------------
u32 GetFileVersionInfoSize(FarPtr name, FarPtr handle) {
    u32 where = 0;
    Bytes b = mem::valid(name) ? versionOf(mem::str(name, 260), where) : Bytes();
    if (handle.sel() && mem::valid(handle, 4, true)) mem::wr32(handle, where);
    return u32(b.size());
}
u16 GetFileVersionInfo(FarPtr name, u32, u32 len, FarPtr buf) {
    u32 where;
    Bytes b = mem::valid(name) ? versionOf(mem::str(name, 260), where) : Bytes();
    if (b.empty() || !len) return 0;
    u32 n = std::min<u32>(len, u32(b.size()));
    std::memcpy(mem::hugePtr(buf, n), b.data(), n);
    return 1;
}
u16 VerQueryValue(FarPtr block, FarPtr sub, FarPtr outPtr, FarPtr outLen) {
    if (!block.sel() || !mem::valid(block, 6)) return 0;
    u32 size = mem::rd16(block), room = mem::desc(block.sel()).limit + 1 - block.off();
    size = std::min(size, room);
    Node n;
    bool ok = queryNode(mem::ptr(block, size), size, sub.sel() ? mem::str(sub, 512) : std::string(), n);
    if (outLen.sel()) mem::wr16(outLen, ok ? u16(n.valueLen) : 0);
    if (outPtr.sel()) mem::wrFar(outPtr, ok ? block + int(n.value) : FarPtr());
    return ok;
}
u32 GetFileResourceSize(FarPtr name, FarPtr type, FarPtr id, FarPtr offset) {
    Bytes f;
    std::string path = mem::valid(name) ? locate(mem::str(name, 260)) : "";
    if (path.empty() || !load(path, f)) return 0;
    Found r = findInFile(f, ResId::fromGuest(type), ResId::fromGuest(id));
    if (offset.sel()) mem::wr32(offset, r.off);
    return r.size;
}
u16 GetFileResource(FarPtr name, FarPtr type, FarPtr id, u32 offset, u32 len, FarPtr buf) {
    Bytes f;
    std::string path = mem::valid(name) ? locate(mem::str(name, 260)) : "";
    if (path.empty() || !load(path, f)) return 0;
    Found r{offset, len};
    if (!offset) {
        r = findInFile(f, ResId::fromGuest(type), ResId::fromGuest(id));
        r.size = std::min(r.size, len);
    }
    if (!r.size || r.off >= f.size()) return 0;
    u32 n = std::min<u32>(r.size, u32(f.size()) - r.off);
    std::memcpy(mem::hugePtr(buf, n), &f[r.off], n);
    return 1;
}
u16 VerLanguageName(u16 lang, FarPtr buf, u16 size) {
    static constexpr struct { u16 id; const char* name; } kNames[] = {
        {0x0000, "Language Neutral"}, {0x0400, "Process Default Language"}, {0x0401, "Arabic"}, {0x0402, "Bulgarian"},
        {0x0403, "Catalan"}, {0x0404, "Traditional Chinese"}, {0x0405, "Czech"}, {0x0406, "Danish"},
        {0x0407, "German"}, {0x0408, "Greek"}, {0x0409, "U.S. English"}, {0x040A, "Castilian Spanish"},
        {0x040B, "Finnish"}, {0x040C, "French"}, {0x040D, "Hebrew"}, {0x040E, "Hungarian"}, {0x040F, "Icelandic"},
        {0x0410, "Italian"}, {0x0411, "Japanese"}, {0x0412, "Korean"}, {0x0413, "Dutch"},
        {0x0414, "Norwegian - Bokmal"}, {0x0415, "Polish"}, {0x0416, "Brazilian Portuguese"},
        {0x0417, "Rhaeto-Romanic"}, {0x0418, "Romanian"}, {0x0419, "Russian"}, {0x041A, "Croato-Serbian (Latin)"},
        {0x041B, "Slovak"}, {0x041C, "Albanian"}, {0x041D, "Swedish"}, {0x041E, "Thai"}, {0x041F, "Turkish"},
        {0x0420, "Urdu"}, {0x0421, "Bahasa"}, {0x0804, "Simplified Chinese"}, {0x0807, "Swiss German"},
        {0x0809, "U.K. English"}, {0x080A, "Mexican Spanish"}, {0x080C, "Belgian French"}, {0x0810, "Swiss Italian"},
        {0x0813, "Belgian Dutch"}, {0x0814, "Norwegian - Nynorsk"}, {0x0816, "Portuguese"},
        {0x081A, "Serbo-Croatian (Cyrillic)"}, {0x0C07, "Austrian German"}, {0x0C09, "Australian English"},
        {0x0C0A, "Modern Spanish"}, {0x0C0C, "Canadian French"}, {0x1009, "Canadian English"},
        {0x100C, "Swiss French"}};
    std::string name = "Unknown language";
    for (const auto& n : kNames) if (n.id == lang) name = n.name;
    if (size && buf.sel()) mem::putStr(buf, name, size);
    return u16(name.size());
}

// ---- installation --------------------------------------------------------------------------------
std::string arg(FarPtr p) { return p.sel() && mem::valid(p) ? mem::str(p, 260) : std::string(); }
// Copies a string with its length word: buffer size on entry, space needed on return.
bool putCounted(const std::string& s, FarPtr buf, FarPtr len) {
    u16 room = len.sel() ? mem::rd16(len) : 0;
    if (len.sel()) mem::wr16(len, u16(s.size() + 1));
    if (!buf.sel() || room <= s.size()) return false;
    mem::putStr(buf, s, room);
    return true;
}
bool inUse(const std::string& path) {
    for (Module* m : kernel::modules()) if (!m->builtin && text::icmp(m->dosPath, path) == 0) return true;
    return false;
}

u16 VerFindFile(u16 flags, FarPtr fileName, FarPtr winDir, FarPtr appDir, FarPtr curDir, FarPtr curLen, FarPtr destDir, FarPtr destLen) {
    std::string file = arg(fileName), win = arg(winDir), app = arg(appDir);
    if (win.empty()) win = vfs::windowsDir();
    std::string dest = (flags & VFFF_ISSHAREDFILE) || app.empty() ? vfs::systemDir() : vfs::fullPath(app), cur;
    if (!file.empty()) {
        std::vector<std::string> dirs = {dest, win, vfs::systemDir()};
        if (!app.empty()) dirs.push_back(vfs::fullPath(app));
        for (const std::string& d : dirs) if (cur.empty() && dos::exists(join(d, file))) cur = d;
        if (cur.empty())
            if (auto hit = vfs::searchPath(file)) cur = hit->substr(0, std::max<size_t>(hit->find_last_of('\\'), 2));
    }
    u16 r = 0;
    if (!cur.empty() && text::icmp(cur, dest) != 0) r |= VFF_CURNEDEST;
    if (!cur.empty() && inUse(vfs::fullPath(join(cur, file)))) r |= VFF_FILEINUSE;
    if (!putCounted(cur, curDir, curLen)) r |= VFF_BUFFTOOSMALL;
    if (!putCounted(dest, destDir, destLen)) r |= VFF_BUFFTOOSMALL;
    return r;
}

struct Info { bool present = false; u32 fixed[13] = {}; u32 translation = 0; };
Info infoOf(const std::string& path) {
    Info i;
    Bytes f;
    if (!load(path, f)) return i;
    Found r = findInFile(f, ResId(u16(::RT_VERSION)), ResId(u16(VS_VERSION_INFO)));
    Node n;
    if (!r.size || !queryNode(&f[r.off], r.size, "", n) || n.valueLen < sizeof i.fixed) return i;
    std::memcpy(i.fixed, &f[r.off + n.value], sizeof i.fixed);
    i.present = i.fixed[0] == VS_FFI_SIGNATURE;
    if (queryNode(&f[r.off], r.size, "VarFileInfo\\Translation", n) && n.valueLen >= 4) std::memcpy(&i.translation, &f[r.off + n.value], 4);
    return i;
}
u32 createError() {
    switch (dos::lastError()) {
    case dos::kAccessDenied: return VIF_ACCESSVIOLATION;
    case dos::kShareViolation: return VIF_SHARINGVIOLATION;
    default: return VIF_CANNOTCREATE;
    }
}
u32 VerInstallFile(u16 flags, FarPtr srcName, FarPtr destName, FarPtr srcDirP, FarPtr destDirP, FarPtr curDirP, FarPtr tmpName, FarPtr tmpLen) {
    std::string src = arg(srcName), dst = arg(destName), destDir = arg(destDirP), curDir = arg(curDirP), tmp;
    if (dst.empty()) dst = src;
    std::string dstPath = vfs::fullPath(join(destDir, dst)), tmpPath;

    // A forced second call finishes the job with the file left behind by the first one.
    if (flags & VIFF_FORCEINSTALL) {
        tmp = arg(tmpName);
        if (!tmp.empty() && dos::exists(join(destDir, tmp))) tmpPath = join(destDir, tmp);
    }
    if (tmpPath.empty()) {
        Bytes data;
        std::string srcPath = join(arg(srcDirP), src);
        if (!load(srcPath, data)) return VIF_CANNOTREADSRC;
        dos::FileInfo info;
        bool dated = dos::getInfo(srcPath, info);
        std::string made = destDir;
        int fh = -1;
        made = dos::createTemp(made, fh);
        if (fh < 0) return createError();
        bool ok = true;
        for (size_t at = 0; ok && at < data.size(); at += 0x8000) {
            u32 n = u32(std::min<size_t>(0x8000, data.size() - at));
            ok = vfs::write(fh, &data[at], n) == int(n);
        }
        if (dated) dos::setTime(fh, info.date, info.time);
        vfs::close(fh);
        if (!ok) { dos::remove(made); return VIF_OUTOFSPACE; }
        tmpPath = made;
        tmp = leafOf(made);
    }

    u32 r = 0;
    bool exists = dos::exists(dstPath);
    if (exists && !(flags & VIFF_FORCEINSTALL)) {
        Info a = infoOf(tmpPath), b = infoOf(dstPath);
        if (b.present) {
            if (!a.present || std::pair(a.fixed[2], a.fixed[3]) < std::pair(b.fixed[2], b.fixed[3])) r |= VIF_SRCOLD | VIF_MISMATCH;
            if (a.present && lo16(a.translation) != lo16(b.translation)) r |= VIF_DIFFLANG | VIF_MISMATCH;
            if (a.present && hi16(a.translation) != hi16(b.translation)) r |= VIF_DIFFCODEPG | VIF_MISMATCH;
            if (a.present && (a.fixed[9] != b.fixed[9] || a.fixed[10] != b.fixed[10])) r |= VIF_DIFFTYPE | VIF_MISMATCH;
        }
    }
    if (exists) {
        dos::FileInfo info;
        if (dos::getInfo(dstPath, info) && (info.attr & dos::kReadOnly)) r |= VIF_WRITEPROT;
        if (inUse(dstPath)) r |= VIF_FILEINUSE;
    }
    auto keepTemp = [&] {
        if (!putCounted(tmp, tmpName, tmpLen)) r |= VIF_BUFFTOOSMALL;
        return r | VIF_TEMPFILE;
    };
    if (r) return keepTemp();
    if (exists && !dos::remove(dstPath)) { r |= VIF_CANNOTDELETE; return keepTemp(); }
    if (!dos::rename(tmpPath, dstPath)) { r |= VIF_CANNOTRENAME; return keepTemp(); }
    if (tmpLen.sel()) mem::wr16(tmpLen, 0);
    // An older copy elsewhere on the search path would keep being used.
    if (!curDir.empty() && !(flags & VIFF_DONTDELETEOLD)) {
        std::string old = vfs::fullPath(join(curDir, dst));
        if (text::icmp(old, dstPath) != 0 && dos::exists(old) && (inUse(old) || !dos::remove(old))) r |= VIF_CANNOTDELETECUR;
    }
    return r;
}
s16 Wep(s16) { return 1; }
}  // namespace

void ext::registerVer() {
    api::ModuleDef& m = api::module("VER");
    m.fn(1, "WEP", &Wep);
    m.fn(2, "GETFILERESOURCESIZE", &GetFileResourceSize);
    m.fn(3, "GETFILERESOURCE", &GetFileResource);
    m.fn(6, "GETFILEVERSIONINFOSIZE", &GetFileVersionInfoSize);
    m.fn(7, "GETFILEVERSIONINFO", &GetFileVersionInfo);
    m.fn(8, "VERFINDFILE", &VerFindFile);
    m.fn(9, "VERINSTALLFILE", &VerInstallFile);
    m.fn(10, "VERLANGUAGENAME", &VerLanguageName);
    m.fn(11, "VERQUERYVALUE", &VerQueryValue);
}
