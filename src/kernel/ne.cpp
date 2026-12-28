// NE executables: parsing, segment loading, relocation, module list, and the module functions of KERNEL.
#include <cstdio>
#include <fstream>

#include "kernel/compat.h"
#include "kernel/dosfs.h"
#include "kernel/kernel_internal.h"

using namespace win16;

namespace kernel {
namespace {

// Error codes returned by LoadLibrary and WinExec.
enum : u16 { kNoFile = 2, kSeparateData = 6, kNoMemory = 8, kWrongWindows = 10, kBadExe = 11, kOs2Exe = 12, kDos4Exe = 13,
             kUnknownExe = 14, kMultipleData = 16, kBadDll = 20, kWin32Exe = 21 };

// Segment table flags.
enum : u16 { kSegData = 0x0001, kSegAllocated = 0x0002, kSegLoaded = 0x0004, kSegIterated = 0x0008, kSegMoveable = 0x0010,
             kSegRelocs = 0x0100, kSegDiscardable = 0x1000, kSegBig = 0x2000 };
// Header flags.
enum : u16 { kSingleData = 0x0001, kMultipleData2 = 0x0002, kSelfLoad = 0x0800, kLinkErrors = 0x2000, kLibrary = 0x8000 };

constexpr u32 kDgroupMax = 0x10000 - 16;      // LocalAlloc never grows a data segment beyond this
constexpr u16 kGoodStack = 0x2000;            // Windows raises small stacks as well; nested callbacks need room

struct LoadFail { u16 code; std::string detail; };

std::vector<Module*> g_modules;               // in load order, built-ins first
Module* g_selMod[8192];
u16 g_selSeg[8192];

void bindSelector(u16 sel, Module* m, int seg) {
    if (!sel) return;
    g_selMod[sel >> 3] = m;
    g_selSeg[sel >> 3] = u16(seg);
}
void unbindSelector(u16 sel) { bindSelector(sel, nullptr, 0); }

void dbWrite(Module* m, u16 off, u16 v) {
    if (m->h && mem::valid(FarPtr(m->h, off), 2)) std::memcpy(mem::g_arena + mem::desc(m->h).base + off, &v, 2);
}
void setUsage(Module* m, int n) { m->usage = n; dbWrite(m, 2, u16(n)); }

// Tells listeners about a loaded segment; copy counts the instances of a program's data segment.
void segmentLoaded(const Mod& m, int segNo, u16 copy = 0) {
    if (!g_notify || !m.segs[segNo - 1].sel) return;
    api::Scratch name(m.name);
    notifyWords(NFY_LOADSEG, {m.segs[segNo - 1].sel, u16(segNo), u16(m.segs[segNo - 1].flags & kSegData), copy, name.ptr().off(), name.ptr().sel()});
}

void link(Module* m) {
    if (!g_modules.empty()) dbWrite(g_modules.back(), 6, m->h);
    g_modules.push_back(m);
}
void unlink(Module* m) {
    auto it = std::find(g_modules.begin(), g_modules.end(), m);
    if (it == g_modules.end()) return;
    if (it != g_modules.begin()) dbWrite(*(it - 1), 6, it + 1 == g_modules.end() ? 0 : (*(it + 1))->h);
    g_modules.erase(it);
}

// ---- built-in modules ----------------------------------------------------------------------------
struct Builtin { const char* name; const char* file; };
constexpr Builtin kBuiltins[] = {
    {"KERNEL", "KRNL386.EXE"}, {"SYSTEM", "SYSTEM.DRV"}, {"KEYBOARD", "KEYBOARD.DRV"}, {"MOUSE", "MOUSE.DRV"},
    {"DISPLAY", "VGA.DRV"}, {"SOUND", "SOUND.DRV"}, {"COMM", "COMM.DRV"}, {"GDI", "GDI.EXE"}, {"USER", "USER.EXE"},
    {"MMSYSTEM", "MMSYSTEM.DLL"}, {"TIMER", "TIMER.DRV"}, {"TOOLHELP", "TOOLHELP.DLL"}, {"SHELL", "SHELL.DLL"},
    {"COMMDLG", "COMMDLG.DLL"}, {"DDEML", "DDEML.DLL"}, {"LZEXPAND", "LZEXPAND.DLL"}, {"VER", "VER.DLL"},
    {"WIN87EM", "WIN87EM.DLL"}, {"OLECLI", "OLECLI.DLL"}, {"OLESVR", "OLESVR.DLL"}, {"PENWIN", "PENWIN.DLL"},
    {"MACPRN", "MACPRN.DRV"},
};
// File names under which programs look for a system module.
constexpr Builtin kAliases[] = {{"KERNEL", "KRNL286.EXE"}, {"KERNEL", "KERNEL.EXE"}, {"SOUND", "MMSOUND.DRV"},
                                {"DISPLAY", "DISPLAY.DRV"}, {"USER", "USER.DLL"}, {"GDI", "GDI.DLL"}, {"KERNEL", "KERNEL.DLL"}};

bool nativeWanted(const std::string& name) {
    return text::icmp(profileString("modules", name, "", "macwin3.ini"), "native") == 0;
}

// Built-in module for a module name ("SHELL") or file name ("SHELL.DLL"); "" when there is none.
std::string builtinName(std::string_view nameOrFile) {
    std::string f = baseName(nameOrFile);
    bool hasExt = !extension(f).empty();
    std::string found;
    for (const Builtin& b : kBuiltins) if (hasExt ? f == b.file : f == b.name || f == stem(b.file)) found = b.name;
    for (const Builtin& b : kAliases) if (hasExt ? f == b.file : f == stem(b.file)) found = b.name;
    if (found.empty() && !hasExt && api::findModule(f)) found = f;
    return !found.empty() && api::findModule(found) ? found : "";
}

// ---- module database -------------------------------------------------------------------------------
// Handle of a module = selector of a copy of its NE header, laid out the way Windows 3.1 keeps it in
// memory. Self-loading programs and module walkers read it directly.
class DbBuilder {
public:
    std::vector<u8> d = std::vector<u8>(0x40, 0);
    void w(u32 at, u16 v) { if (at + 2 <= d.size()) std::memcpy(&d[at], &v, 2); }
    u16 here() const { return u16(d.size()); }
    void add8(u8 v) { d.push_back(v); }
    void add16(u16 v) { d.push_back(u8(v)); d.push_back(u8(v >> 8)); }
    void addBytes(const u8* p, size_t n) { d.insert(d.end(), p, p + n); }
    void addPascal(std::string_view s) { add8(u8(std::min<size_t>(s.size(), 255))); addBytes(reinterpret_cast<const u8*>(s.data()), std::min<size_t>(s.size(), 255)); }
};

struct RawTables {              // file offsets needed only while building the database
    u32 ne = 0, resTable = 0, resTableLen = 0, resNames = 0, resNamesLen = 0, impNames = 0, impNamesLen = 0;
};

void createDb(Mod& m, const RawTables* raw) {
    DbBuilder b;
    if (raw) std::copy_n(m.image.begin() + raw->ne, 0x40, b.d.begin());
    b.w(0x00, 0x454E);
    b.w(0x02, 0);
    b.w(0x06, 0);
    if (!raw) {
        b.w(0x0C, kLibrary | kSingleData);
        b.w(0x36, 2);
        b.w(0x3E, 0x030A);
    }
    // Segment table with one extra word per entry: the handle.
    m.dbSegTable = b.here();
    b.w(0x22, m.dbSegTable);
    b.w(0x1C, u16(m.segs.size()));
    for (const NeSegment& s : m.segs) {
        b.add16(0);
        b.add16(u16(s.fileLen));
        b.add16(s.flags);
        b.add16(u16(s.minAlloc));
        b.add16(0);
    }
    b.w(0x08, m.autoDataSeg ? u16(m.dbSegTable + (m.autoDataSeg - 1) * 10) : 0);
    if (raw) for (size_t i = 0; i < m.segs.size(); i++)       // keep the original sector numbers
        std::memcpy(&b.d[m.dbSegTable + i * 10], &m.image[raw->ne + (m.image[raw->ne + 0x22] | m.image[raw->ne + 0x23] << 8) + i * 8], 2);
    if (b.d.size() > 0x8000) throw LoadFail{kBadExe, ""};         // offsets have 16 bits
    // Resources: the file format is also the memory format.
    b.w(0x24, b.here());
    if (raw && raw->resTableLen && b.d.size() + raw->resTableLen < 0xC000) {
        u16 at = b.here();
        b.addBytes(&m.image[raw->resTable], raw->resTableLen);
        for (u16& off : m.resOff) off = u16(off + at);
    } else {
        for (size_t i = 0; i < m.resOff.size(); i++) m.resOff[i] = u16(i + 1);
    }
    b.w(0x26, b.here());
    if (raw && raw->resNamesLen && b.d.size() + raw->resNamesLen < 0xD000) b.addBytes(&m.image[raw->resNames], raw->resNamesLen);
    else { b.addPascal(m.name); b.add16(0); b.add8(0); }
    b.w(0x28, b.here());
    for (size_t i = 0; i < m.imports.size(); i++) b.add16(0);       // filled in by bindImports
    b.w(0x2A, b.here());
    if (raw && raw->impNamesLen && b.d.size() + raw->impNamesLen < 0xE000) b.addBytes(&m.image[raw->impNames], raw->impNamesLen);
    else b.add8(0);
    // Entry table: bundles {first, last, next}, then {type, flags, segment, offset} per entry.
    b.w(0x04, b.here());
    for (size_t i = 0; i < m.entries.size() && b.d.size() < 0xFE00;) {
        if (!m.entries[i].seg) { i++; continue; }
        size_t j = i;
        while (j < m.entries.size() && m.entries[j].seg) j++;
        size_t room = (0xFE00 - b.d.size()) / 5;
        j = std::min(j, i + room);
        size_t more = j;
        while (more < m.entries.size() && !m.entries[more].seg) more++;
        u16 next = more < m.entries.size() ? u16(b.here() + 6 + (j - i) * 5) : 0;
        b.add16(u16(i)); b.add16(u16(j)); b.add16(next);
        for (; i < j; i++) { const NeEntry& e = m.entries[i]; b.add8(0xFF); b.add8(e.flags); b.add8(e.seg); b.add16(e.off); }
        if (!room) break;
    }
    b.add16(0); b.add16(0); b.add16(0);
    // File information: an OFSTRUCT.
    b.w(0x0A, b.here());
    b.add8(u8(8 + m.dosPath.size()));
    b.add8(1); b.add16(0); b.add16(0); b.add16(0);
    b.addBytes(reinterpret_cast<const u8*>(m.dosPath.c_str()), m.dosPath.size() + 1);
    if (b.d.size() > 0x10000) throw LoadFail{kBadExe, ""};

    u16 h = globalAllocEx(GMEM_FIXED, u32(b.d.size()), kSystemOwner, mem::kPresent | mem::kWritable);
    if (!h) throw LoadFail{kNoMemory, ""};
    std::memcpy(mem::g_arena + mem::desc(h).base, b.d.data(), b.d.size());
    GBlock* g = blockFrom(h);
    g->pinned = true;
    g->owner = h;
    m.h = h;
    bindSelector(h, &m, 0);
}

void dbSetSegment(Mod& m, int seg) {
    const NeSegment& s = m.segs[seg - 1];
    u16 at = u16(m.dbSegTable + (seg - 1) * 10);
    const GBlock* b = blockFrom(s.sel);
    dbWrite(&m, u16(at + 8), b ? b->handle : s.sel);
    dbWrite(&m, u16(at + 4), u16(s.flags | (s.sel ? kSegAllocated | kSegLoaded : 0)));
}

// ---- parsing -------------------------------------------------------------------------------------
class Image {
public:
    explicit Image(const std::vector<u8>& d) : d_(d) {}
    bool has(u32 at, u32 n) const { return at <= d_.size() && n <= d_.size() - at; }
    u8 b(u32 at) const { need(at, 1); return d_[at]; }
    u16 w(u32 at) const { need(at, 2); return u16(d_[at] | d_[at + 1] << 8); }
    u32 d(u32 at) const { return make32(w(at), w(at + 2)); }
    std::string pascal(u32 at) const { u8 n = b(at); need(at + 1, n); return std::string(reinterpret_cast<const char*>(&d_[at + 1]), n); }
private:
    const std::vector<u8>& d_;
    void need(u32 at, u32 n) const { if (!has(at, n)) throw LoadFail{kBadExe, ""}; }
};

void parseResources(Mod& m, const Image& f, u32 table) {
    u16 shift = f.w(table);
    if (shift > 16) return;
    u32 at = table + 2;
    auto id = [&](u16 v) { return v & 0x8000 ? ResId(u16(v & 0x7FFF)) : ResId(text::upperStr(f.pascal(table + v))); };
    while (u16 type = f.w(at)) {
        u16 count = f.w(at + 2);
        ResId t = id(type);
        at += 8;
        for (u16 i = 0; i < count; i++, at += 12) {
            NeResource r;
            r.type = t;
            r.fileOff = u32(f.w(at)) << shift;
            r.size = u32(f.w(at + 2)) << shift;
            r.flags = f.w(at + 4);
            r.name = id(f.w(at + 6));
            if (r.fileOff >= m.image.size()) r.size = 0;
            else r.size = std::min<u32>(r.size, u32(m.image.size()) - r.fileOff);
            m.resources.push_back(std::move(r));
            m.resOff.push_back(u16(at - table));
            m.resRefs.push_back(0);
        }
    }
}

void parse(Mod& m, RawTables& raw) {
    Image f(m.image);
    if (!f.has(0, 0x40) || f.w(0) != 0x5A4D) throw LoadFail{kBadExe, ""};
    // Plain DOS programs either have no extended header pointer or one that points nowhere.
    u32 ne = f.d(0x3C);
    if (!ne || !f.has(ne, 4)) throw LoadFail{kBadExe, "This is an MS-DOS program."};
    u16 magic = f.w(ne);
    if (magic == 0x4550) throw LoadFail{kWin32Exe, "This is a 32-bit Windows program."};
    if (magic == 0x454C) throw LoadFail{kWin32Exe, "This is a 32-bit driver or OS/2 program."};
    if (magic != 0x454E || !f.has(ne, 0x40)) throw LoadFail{kBadExe, "This is an MS-DOS program."};
    u8 os = f.b(ne + 0x36);
    if (os == 1) throw LoadFail{kOs2Exe, "This is an OS/2 program."};
    if (os == 3) throw LoadFail{kDos4Exe, ""};

    raw.ne = ne;
    m.neFlags = f.w(ne + 0x0C);
    m.isDll = m.neFlags & kLibrary;
    // Every instance of a program has its own data and stack, also when the file says SINGLE (Media Player).
    if (!m.isDll) m.neFlags = u16((m.neFlags & ~kSingleData) | kMultipleData2);
    m.selfLoading = m.neFlags & kSelfLoad;
    m.autoDataSeg = f.w(ne + 0x0E);
    m.heapSize = f.w(ne + 0x10);
    m.stackSize = f.w(ne + 0x12);
    m.ipOff = f.w(ne + 0x14); m.csSeg = f.w(ne + 0x16);
    m.spOff = f.w(ne + 0x18); m.ssSeg = f.w(ne + 0x1A);
    m.expVer = f.w(ne + 0x3E);
    if (!m.expVer) m.expVer = 0x0200;
    u16 segCount = f.w(ne + 0x1C), modCount = f.w(ne + 0x1E);
    u16 align = f.w(ne + 0x32);
    if (!align) align = 9;
    if (align > 16) throw LoadFail{kBadExe, ""};

    u32 segTab = ne + f.w(ne + 0x22);
    for (u16 i = 0; i < segCount; i++) {
        u32 at = segTab + i * 8;
        NeSegment s;
        s.fileOff = u32(f.w(at)) << align;
        s.fileLen = f.w(at + 2);
        s.flags = u16(f.w(at + 4) & ~(kSegAllocated | kSegLoaded));
        s.minAlloc = f.w(at + 6);
        if (!s.fileOff) s.fileLen = 0;
        else if (!s.fileLen) s.fileLen = 0x10000;
        if (!s.minAlloc) s.minAlloc = 0x10000;
        if (s.fileLen && !f.has(s.fileOff, s.fileLen)) {
            if (s.fileOff >= m.image.size()) throw LoadFail{kBadExe, ""};
            s.fileLen = u32(m.image.size()) - s.fileOff;        // truncated file: Windows loads what is there
        }
        m.segs.push_back(s);
    }
    // Resource-only libraries (MORICONS.DLL) name an automatic data segment without having any segments.
    if (!segCount) m.autoDataSeg = m.csSeg = m.ssSeg = 0;
    if (m.autoDataSeg > segCount || m.csSeg > segCount || m.ssSeg > segCount) throw LoadFail{kBadExe, ""};

    // Lengths of tables follow from where the next one begins, which may be anywhere in a damaged file.
    const u32 fileEnd = u32(m.image.size());
    auto lengthTo = [&](u32 from, u32 to) { to = std::min(to, fileEnd); return to > from ? to - from : 0; };
    raw.resNames = ne + f.w(ne + 0x26);
    auto readNames = [&](u32 at, u32 end, std::string& first) {
        bool head = true;
        while (at < end && f.has(at, 1) && f.b(at)) {
            std::string n = f.pascal(at);
            at += 1 + u32(n.size());
            u16 ord = f.w(at);
            at += 2;
            if (head) first = n;
            else {
                m.names.emplace_back(n, ord);
                m.nameIndex.emplace(text::upperStr(n), ord);
            }
            head = false;
        }
        return at + 1;
    };
    raw.resNamesLen = lengthTo(raw.resNames, readNames(raw.resNames, fileEnd, m.name));
    m.name = text::upperStr(m.name);
    if (m.name.empty()) m.name = stem(m.dosPath);
    u32 nonRes = f.d(ne + 0x2C);
    u16 nonResLen = f.w(ne + 0x20);
    if (nonRes && nonResLen && nonRes < m.image.size()) {
        try { readNames(nonRes, nonRes + nonResLen, m.description); } catch (LoadFail&) {}
    }

    u32 resTab = ne + f.w(ne + 0x24);
    if (resTab != raw.resNames && f.has(resTab, 4)) {
        raw.resTable = resTab;
        raw.resTableLen = lengthTo(resTab, raw.resNames);
        parseResources(m, f, resTab);
    }

    u32 modTab = ne + f.w(ne + 0x28), impTab = ne + f.w(ne + 0x2A);
    raw.impNames = impTab;
    u32 entTab = ne + f.w(ne + 0x04);
    raw.impNamesLen = lengthTo(impTab, entTab);
    for (u16 i = 0; i < modCount; i++) m.imports.push_back(text::upperStr(f.pascal(impTab + f.w(modTab + i * 2))));

    for (u32 at = entTab; u8 count = f.b(at);) {
        u8 type = f.b(at + 1);
        at += 2;
        if (m.entries.size() + count > 0xFFFF) throw LoadFail{kBadExe, ""};      // two bytes stand for up to 255 unused ones
        for (int i = 0; i < count; i++) {
            NeEntry e;
            if (type == 0xFF) {
                e = {f.b(at), f.b(at + 3), f.w(at + 4)};
                at += 6;
            } else if (type) {
                e = {f.b(at), type, f.w(at + 1)};
                at += 3;
            }
            m.entries.push_back(e);
        }
    }
}

// ---- segments ------------------------------------------------------------------------------------
std::vector<u8> segmentBytes(const Mod& m, const NeSegment& s) {
    if (!s.fileLen) return {};
    auto from = m.image.begin() + s.fileOff;
    std::vector<u8> raw(from, from + s.fileLen);
    if (!(s.flags & kSegIterated)) return raw;
    std::vector<u8> out;
    for (size_t i = 0; i + 4 <= raw.size();) {
        u32 times = raw[i] | raw[i + 1] << 8, len = raw[i + 2] | raw[i + 3] << 8;
        i += 4;
        if (!times && !len) break;
        if (i + len > raw.size() || out.size() + u64(times) * len > 0x10000) throw LoadFail{kBadExe, ""};
        for (u32 k = 0; k < times; k++) out.insert(out.end(), raw.begin() + i, raw.begin() + i + len);
        i += len;
    }
    return out;
}

u8 descFlags(const NeSegment& s) {
    u8 f = mem::kPresent;
    f |= s.flags & kSegData ? mem::kWritable : mem::kCode;
    if (s.flags & kSegBig) f |= mem::kBig;
    return f;
}

void fill(u16 sel, const std::vector<u8>& bytes) {
    if (const mem::SegBytes to = mem::segment(sel); to.size) std::memcpy(to.p, bytes.data(), std::min<size_t>(bytes.size(), to.size));
}

// Allocates and fills the automatic data segment: data, then the stack (programs), then the local heap.
u16 createDgroup(Mod& m) {
    const NeSegment& s = m.segs[m.autoDataSeg - 1];
    std::vector<u8> bytes = segmentBytes(m, s);
    u32 fixed = std::max<u32>(s.minAlloc, u32(bytes.size()));
    fixed = std::min<u32>((fixed + 1) & ~1u, 0x10000);
    u32 total = fixed;
    if (!m.isDll && (!m.ssSeg || m.ssSeg == m.autoDataSeg)) {
        if (m.ssSeg && m.spOff) {
            total = std::max<u32>(fixed, m.spOff);
        } else {
            u32 stack = std::max<u32>(m.stackSize, 0x0400);
            if (stack < kGoodStack && fixed + kGoodStack + m.heapSize <= kDgroupMax) stack = kGoodStack;
            stack = (stack + 1) & ~1u;
            if (fixed + stack > 0x10000) {
                if (fixed + 0x0400 > 0x10000) throw LoadFail{kNoMemory, "The program's data segment is too large."};
                stack = 0x10000 - fixed;
            }
            m.stackSize = u16(std::min<u32>(stack, 0xFFFE));
            total = fixed + stack;
        }
    }
    m.staticSize = u16(std::min<u32>(fixed, 0xFFFE));
    if (m.heapSize && total < kDgroupMax) total = std::min<u32>(total + m.heapSize, kDgroupMax);
    // Reserving 64K of address space lets the local heap grow without moving the segment.
    u16 h = globalAllocEx(GMEM_FIXED, std::max<u32>(total, 32), m.h, descFlags(s), 0x10000);
    if (!h) throw LoadFail{kNoMemory, ""};
    blockFrom(h)->pinned = true;
    bindSelector(h, &m, m.autoDataSeg);
    fill(h, bytes);
    return h;
}

void allocateSegments(Mod& m) {
    for (size_t i = 0; i < m.segs.size(); i++) {
        NeSegment& s = m.segs[i];
        int no = int(i) + 1;
        if (no == m.autoDataSeg) {
            s.sel = createDgroup(m);
            m.dgroup = s.sel;
        } else {
            if (m.selfLoading && no != 1) continue;
            std::vector<u8> bytes = segmentBytes(m, s);
            compat::correctSegment(m.name, no, bytes.data(), bytes.size());
            u32 size = std::max<u32>({s.minAlloc, u32(bytes.size()), 1});
            u16 g = u16((s.flags & kSegMoveable ? GMEM_MOVEABLE : 0) | (s.flags & kSegDiscardable ? GMEM_DISCARDABLE : 0));
            u16 h = globalAllocEx(g, size, m.h, descFlags(s));
            if (!h) throw LoadFail{kNoMemory, ""};
            GBlock* b = blockFrom(h);
            b->pinned = true;
            s.sel = b->sel;
            bindSelector(s.sel, &m, no);
            fill(s.sel, bytes);
        }
        dbSetSegment(m, no);
    }
}

// ---- relocation ------------------------------------------------------------------------------------
struct Target { FarPtr addr; bool constant = false; };

constexpr char kManyMissing[] = "a missing function";
FarPtr missingEntry(const std::string& what, const std::string& by) {
    static std::map<std::string, FarPtr> made;
    auto it = made.find(what);
    if (it != made.end()) return it->second;
    // The segment of host entries is shared by all programs; a damaged file must not fill it up.
    if (made.size() >= 4096 && what != kManyMissing) return missingEntry(kManyMissing, by);
    FarPtr p = api::addHostEntry([what](Cpu& c) {
        FarPtr from(mem::rd16(c.ssPtr(2)), mem::rd16(c.ssPtr(0)));
        std::string who = describeAddress(from);
        WARN("ne", "call to missing function %s from %s", what.c_str(), who.c_str());
        taskMessage("Application Error", "The program called " + what + ", which does not exist in this version of Windows.\n\n" + who);
        terminateTask(0xFF);
    }, "missing " + what);
    WARN("ne", "%s: unresolved import %s", by.c_str(), what.c_str());
    made.emplace(what, p);
    return p;
}

const api::Export* builtinExport(const std::string& module, u16 ordinal, const std::string* name) {
    struct Index { size_t n = 0; std::unordered_map<u16, size_t> byOrd; std::unordered_map<std::string, size_t> byName; };
    static std::map<std::string, Index> cache;
    api::ModuleDef* def = api::findModule(module);
    if (!def) return nullptr;
    Index& ix = cache[module];
    if (ix.n != def->exports.size()) {
        ix = {};
        ix.n = def->exports.size();
        for (size_t i = 0; i < ix.n; i++) {
            ix.byOrd.emplace(def->exports[i].ordinal, i);
            ix.byName.emplace(text::upperStr(def->exports[i].name), i);
        }
    }
    if (name) {
        auto it = ix.byName.find(*name);
        return it == ix.byName.end() ? nullptr : &def->exports[it->second];
    }
    auto it = ix.byOrd.find(ordinal);
    return it == ix.byOrd.end() ? nullptr : &def->exports[it->second];
}

Target importTarget(Mod& m, u16 modIndex, u16 ordinal, const std::string* name) {
    if (!modIndex || modIndex > m.imports.size()) throw LoadFail{kBadExe, ""};
    const std::string& modName = m.imports[modIndex - 1];
    std::string what = modName + "." + (name ? *name : std::to_string(ordinal));
    Module* t = modIndex <= m.importMods.size() ? m.importMods[modIndex - 1] : nullptr;
    if (!t) return {missingEntry(what, m.name)};
    if (t->builtin) {
        const api::Export* e = builtinExport(t->name, ordinal, name);
        if (!e) return {missingEntry(what, m.name)};
        if (t->name == "KERNEL" && (e->ordinal == 193 || e->ordinal == 183)) biosClockNeeded();
        return {e->addr, e->isEquate};
    }
    Mod& tm = *mod(t);
    u16 ord = ordinal;
    if (name) {
        auto it = tm.nameIndex.find(*name);
        if (it == tm.nameIndex.end()) return {missingEntry(what, m.name)};
        ord = it->second;
    }
    if (!ord || ord > tm.entries.size() || !tm.entries[ord - 1].seg) return {missingEntry(what, m.name)};
    return {entryAddress(tm, ord), tm.entries[ord - 1].seg == 0xFE};
}

void applyFixup(u8* seg, u32 size, u32 at, u8 type, Target t, bool additive) {
    static constexpr u8 kWidth[16] = {1, 0, 2, 4, 0, 2, 0, 0, 0, 0, 0, 6, 0, 4, 0, 0};
    u8 width = kWidth[type & 15];
    if (!width) throw LoadFail{kBadExe, ""};
    if (at + width > size) return;
    auto rd = [&](u32 o) { u16 v; std::memcpy(&v, seg + o, 2); return v; };
    auto wr = [&](u32 o, u16 v) { std::memcpy(seg + o, &v, 2); };
    const u16 off = t.addr.off(), sel = t.constant ? t.addr.off() : t.addr.sel();
    const u16 base16 = additive && width >= 2 ? rd(at) : 0;
    switch (type & 15) {
        case 0: seg[at] = u8((additive ? seg[at] : 0) + off); break;
        case 2: wr(at, u16(base16 + sel)); break;
        case 5: wr(at, u16(base16 + off)); break;
        case 3:
            wr(at, u16(base16 + off));
            wr(at + 2, t.constant ? 0xFFFF : sel);
            break;
        case 13:
        case 11: {
            u32 o32 = off;
            if (additive) o32 += make32(rd(at), rd(at + 2));
            wr(at, lo16(o32));
            wr(at + 2, hi16(o32));
            if ((type & 15) == 11) wr(at + 4, t.constant ? 0xFFFF : sel);
            break;
        }
    }
}

void relocate(Mod& m, int segNo, u16 sel) {
    const NeSegment& s = m.segs[segNo - 1];
    if (!(s.flags & kSegRelocs) || !s.fileLen) return;
    Image f(m.image);
    u32 at = s.fileOff + s.fileLen;
    if (!f.has(at, 2)) return;
    u16 count = f.w(at);
    at += 2;
    const mem::SegBytes seg = mem::segment(sel);
    u8* base = seg.p;
    const u32 size = std::min<u32>(seg.size, 0x10000);
    u32 links = 0;                              // followed so far; every place in the segment is patched only once
    for (u16 i = 0; i < count; i++, at += 8) {
        const u8 type = f.b(at), flags = f.b(at + 1);
        const u16 first = f.w(at + 2), a = f.w(at + 4), b = f.w(at + 6);
        Target t;
        switch (flags & 3) {
            case 0:
                if ((a & 0xFF) == 0xFF) {
                    if (!b || b > m.entries.size() || !m.entries[b - 1].seg) throw LoadFail{kBadExe, ""};
                    t.addr = entryAddress(m, b);
                    t.constant = m.entries[b - 1].seg == 0xFE;
                } else {
                    u16 n = a & 0xFF;
                    if (!n || n > m.segs.size()) throw LoadFail{kBadExe, ""};
                    t.addr = FarPtr(m.segs[n - 1].sel, b);
                }
                break;
            case 1: t = importTarget(m, a, b, nullptr); break;
            case 2: {
                Image im(m.image);
                u32 names = m.image.size() > 0x40 ? im.d(0x3C) : 0;
                std::string nm = text::upperStr(im.pascal(names + im.w(names + 0x2A) + b));
                t = importTarget(m, a, 0, &nm);
                break;
            }
            case 3: continue;               // floating point emulator fixup; the FPU is always there
        }
        if (flags & 4) { applyFixup(base, size, first, type, t, true); continue; }
        // The fields to patch are linked through their own contents.
        u32 pos = first;
        for (int guard = 0; pos != 0xFFFF && guard < 0x8000; guard++) {
            if (++links > 0x40000) throw LoadFail{kBadExe, ""};
            if (pos + 2 > size) { WARN("ne", "%s: bad relocation chain in segment %d", m.name.c_str(), segNo); break; }
            u16 next;
            std::memcpy(&next, base + pos, 2);
            applyFixup(base, size, pos, type, t, false);
            if (next == pos) break;
            pos = next;
        }
    }
}

// Exported functions begin with code that copies DS to AX, which only works for calls from the same
// data segment. The loader makes them take the right one: programs get it in AX from MakeProcInstance
// thunks and window management, single-data libraries load their own.
void patchPrologues(Mod& m, int onlySeg = 0) {
    if (!m.autoDataSeg || !(m.neFlags & (kSingleData | kMultipleData2))) return;
    bool single = m.neFlags & kSingleData;
    for (const NeEntry& e : m.entries) {
        if (!(e.flags & 1) || !e.seg || e.seg == 0xFE || e.seg > m.segs.size() || (onlySeg && e.seg != onlySeg)) continue;
        const NeSegment& s = m.segs[e.seg - 1];
        if (!s.sel || (s.flags & kSegData)) continue;
        const mem::SegBytes seg = mem::segment(s.sel);
        if (u32(e.off) + 3 > seg.size) continue;
        u8* p = seg.p + e.off;
        bool pushPop = p[0] == 0x1E && p[1] == 0x58 && p[2] == 0x90;
        bool movAx = p[0] == 0x8C && p[1] == 0xD8 && p[2] == 0x90;
        if (!pushPop && !movAx) continue;
        if (single) { p[0] = 0xB8; p[1] = u8(m.dgroup); p[2] = u8(m.dgroup >> 8); }
        else p[0] = p[1] = p[2] = 0x90;
    }
}

// Programs that reach the tick counter through a hard-coded selector 40h need the clock too.
void scanForBiosClock(const Mod& m) {
    for (const NeSegment& s : m.segs) {
        if (!s.sel || (s.flags & kSegData)) continue;
        const auto [p, size] = mem::segment(s.sel);
        for (u32 i = 0; i + 5 <= size; i++)
            if (p[i] == 0xB8 && p[i + 1] == 0x40 && !p[i + 2] && p[i + 3] == 0x8E) { biosClockNeeded(); return; }
    }
}

// ---- self-loading programs -------------------------------------------------------------------------
// Segment 1 starts with a table of entry points; the program's own loader (in that segment) reads,
// unpacks and relocates everything else.
FarPtr selfLoadHelper(int which) {
    static FarPtr alloc, entry;
    if (!alloc) {
        alloc = api::addHostEntry([](Cpu& c) {
            u16 shift = api::stackArg<u16>(c, 0), size = api::stackArg<u16>(c, 2), flags = api::stackArg<u16>(c, 4);
            u32 bytes = u32(size) << (shift & 15);
            u16 g = u16((flags & kSegMoveable ? GMEM_MOVEABLE : 0) | (flags & kSegDiscardable ? GMEM_DISCARDABLE | GMEM_MOVEABLE : 0));
            NeSegment s;
            s.flags = flags;
            u16 h = bytes || (g & GMEM_MOVEABLE) ? globalAllocEx(g, bytes, currentOwner(), descFlags(s)) : 0;
            GBlock* b = blockFrom(h);
            c.dxax(!b ? 0 : bytes ? make32(h, b->sel) : make32(0, h));
            api::farReturn(c, 6);
        }, "MyAlloc");
        entry = api::addHostEntry([](Cpu& c) {
            u16 ord = api::stackArg<u16>(c, 0);
            Module* m = moduleFrom(api::stackArg<u16>(c, 2));
            c.dxax(m ? procAddress(m, ord).v : 0);
            api::farReturn(c, 4);
        }, "EntryAddrProc");
    }
    return which ? entry : alloc;
}

void runSelfLoader(Mod& m) {
    Task* t = sched::cur();
    if (!t || m.segs.empty() || !m.segs[0].sel) throw LoadFail{kBadExe, "Self-loading program without a loader."};
    FarPtr table(m.segs[0].sel, 0);
    if (mem::rd16(table) != 0x3041) throw LoadFail{kBadExe, "Unknown self-loading format."};
    const mem::SegBytes seg = mem::segment(table.sel());
    if (seg.size < 0x28) throw LoadFail{kBadExe, "Unknown self-loading format."};
    auto put = [&](u32 at, FarPtr v) { std::memcpy(seg.p + at, &v.v, 4); };     // a code segment
    put(0x10, selfLoadHelper(0));
    put(0x14, selfLoadHelper(1));
    put(0x24, api::lookup("KERNEL", u16(403)));
    FarPtr boot = mem::rdFar(table + 4), loadSeg = mem::rdFar(table + 8);

    m.selfLoadFile = vfs::open(m.dosPath, OF_READ);
    if (m.selfLoadFile < 0) throw LoadFail{kNoFile, m.dosPath};
    // A new task has no stack before its data segment is complete.
    Cpu& c = t->cpu;
    const bool lend = !mem::valid(FarPtr(c.ss(), 0), 2, true);
    std::optional<api::Scratch> stack;
    if (lend) {
        stack.emplace(0xFFF0u);
        c.loadSeg(S_SS, stack->ptr().sel());
        c.sp(0xFFE0);
    }
    api::CallOpts o;
    o.ax = m.dgroup ? m.dgroup : m.h;
    try {
        api::callFar(boot, api::Args().w(m.h).w(u16(m.selfLoadFile)), o);
        for (int no = 2; no <= int(m.segs.size()); no++) {
            NeSegment& s = m.segs[no - 1];
            if (s.fileLen || no != m.autoDataSeg) {
                u16 h = u16(api::callFar(loadSeg, api::Args().w(m.h).w(u16(m.selfLoadFile)).w(u16(no)), o));
                if (!h) h = mem::rd16(FarPtr(m.h, u16(m.dbSegTable + (no - 1) * 10 + 8)));
                GBlock* b = blockFrom(h);
                if (!b) throw LoadFail{kBadExe, "The program's own loader failed."};
                if (no == m.autoDataSeg && b->sel != s.sel) {
                    unbindSelector(s.sel);
                    globalFreeEx(s.sel, true);
                    m.dgroup = b->sel;
                }
                b->pinned = true;
                b->owner = m.h;
                s.sel = b->sel;
                bindSelector(s.sel, &m, no);
            }
            dbSetSegment(m, no);
        }
    } catch (GuestFault& e) {
        WARN("ne", "%s: fault in the self-loader: %s", m.name.c_str(), e.what.c_str());
        if (lend) c.loadSeg(S_SS, 0x40);
        throw LoadFail{kBadExe, "The program's own loader failed."};
    }
    if (lend) c.loadSeg(S_SS, 0x40);          // anything valid until the real stack is set
    vfs::close(m.selfLoadFile);
    m.selfLoadFile = -1;
}

// ---- files of the built-in modules ---------------------------------------------------------------
// Programs look for SHELL.DLL or USER.EXE on the disk before they load it; WinHelp does so for every RegisterRoutine
// macro and installers compare versions. So each built-in module has a file: a library without code or resources.
constexpr std::string_view kPlaceholder = "MacWin3 has this module built in.\r\n$";
constexpr size_t kPlaceholderAt = 0x40;

void writePlaceholder(const Module& m) {
    const vfs::Resolved r = vfs::resolve(m.dosPath);
    if (r.err || r.exists) return;
    std::vector<u8> d(0x80, 0);
    auto w = [&](size_t at, size_t v) { d[at] = u8(v); d[at + 1] = u8(v >> 8); };
    auto name = [&](const std::string& s) { d.push_back(u8(s.size())); d.insert(d.end(), s.begin(), s.end()); d.insert(d.end(), 2, 0); };
    w(0, 0x5A4D);
    w(8, 4);                                     // paragraphs of the DOS header
    w(0x18, 0x40);
    w(0x3C, d.size());
    std::copy(kPlaceholder.begin(), kPlaceholder.end(), d.begin() + kPlaceholderAt);
    const size_t ne = d.size();
    d.resize(ne + 0x40, 0);
    w(ne, 0x454E);
    w(ne + 2, 0x0A05);                           // linker 5.10
    w(ne + 0x0C, kLibrary | kSingleData);
    for (size_t at : {0x22, 0x24, 0x26}) w(ne + at, 0x40);     // segments, resources: none; resident names
    name(m.name);
    d.push_back(0);
    w(ne + 0x28, d.size() - ne);                 // no module references
    w(ne + 0x2A, d.size() - ne);
    d.push_back(0);                              // imported names begin with an empty one
    w(ne + 4, d.size() - ne);
    w(ne + 6, 2);
    d.insert(d.end(), 2, 0);                     // the end of the entry table
    w(ne + 0x2C, d.size());                      // file offset below 64K
    const size_t text = d.size();
    name(m.description);
    d.push_back(0);
    w(ne + 0x20, d.size() - text);
    w(ne + 0x32, 4);                             // sectors of 16 bytes
    d[ne + 0x36] = 2;                            // for Windows
    w(ne + 0x3E, 0x030A);
    std::ofstream(r.host, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
    vfs::changed(r.hostDir);
}
bool isPlaceholder(const std::string& dosPath) {
    std::vector<u8> d;
    return dirName(dosPath) == vfs::systemDir() && vfs::readAll(dosPath, d) && d.size() >= kPlaceholderAt + kPlaceholder.size() &&
           std::equal(kPlaceholder.begin(), kPlaceholder.end(), d.begin() + kPlaceholderAt);
}
// Where a library is; the files above count as missing.
std::optional<std::string> findLibrary(const std::string& name) {
    std::optional<std::string> path = vfs::searchPath(name);
    return path && isPlaceholder(*path) ? std::nullopt : path;
}

// ---- loading -------------------------------------------------------------------------------------
Module* createBuiltin(const std::string& name, const std::string& file) {
    auto own = std::make_unique<Mod>();
    Mod& m = *own;
    m.builtin = true;
    m.isDll = true;
    m.name = name;
    m.description = "MacWin3 " + name;
    m.dosPath = vfs::systemDir() + "\\" + file;
    m.neFlags = kLibrary | kSingleData;
    m.expVer = 0x030A;
    try { createDb(m, nullptr); } catch (LoadFail&) { return nullptr; }
    link(own.get());
    setUsage(own.get(), 1);
    return own.release();
}

Module* builtinModule(const std::string& name) {
    ensureBuiltins();
    for (Module* m : g_modules) if (m->builtin && m->name == name) return m;
    // Registered with api::module() but not one of the usual system modules.
    return api::findModule(name) ? createBuiltin(name, name + ".DLL") : nullptr;
}

// Every module counts its users together with the users of all modules that need it: a second copy of a program adds
// one to each of its libraries.
void changeUse(Module* m, int by, std::vector<Module*>& seen) {
    if (std::find(seen.begin(), seen.end(), m) != seen.end()) return;
    seen.push_back(m);
    const bool ready = m->usage > 0;                 // else it is still being loaded and has part of its imports
    setUsage(m, by < 0 ? std::max(m->usage + by, 1) : m->usage + by);
    if (!m->builtin && ready) for (Module* d : mod(m)->deps) changeUse(d, by, seen);
}
Module* addUse(Module* m) {
    std::vector<Module*> seen;
    changeUse(m, 1, seen);
    return m;
}

Module* findLoadedFile(const std::string& dosPath) {
    std::string base = baseName(dosPath);
    for (Module* m : g_modules) if (!m->builtin && m->dosPath == dosPath) return m;
    for (Module* m : g_modules) if (!m->builtin && m->isDll && baseName(m->dosPath) == base) return m;
    return nullptr;
}

Mod* mapFile(const std::string& dosPath, bool asProgram, std::vector<Module*>& inits);
void unload(Mod* m);

Module* importModule(const std::string& name, const Mod& by, std::vector<Module*>& inits) {
    const bool native = nativeWanted(name);
    if (!native) if (Module* b = builtinModule(name)) return addUse(b);
    // Programs and their libraries sometimes share a module name; the library is what is meant.
    for (bool dll : {true, false})
        for (Module* m : g_modules)
            if (!m->builtin && m->isDll == dll && m->name == name && m != &by) {
                if (!dll && vfs::searchPath(dirName(by.dosPath) + "\\" + name + ".DLL")) break;
                return addUse(m);
            }
    for (const char* ext : {".DLL", ".EXE", ".DRV"}) {
        std::string file = name + ext;
        // The importing module's own folder first: its private libraries belong to it.
        std::optional<std::string> path = findLibrary(dirName(by.dosPath) + "\\" + file);
        if (!path) path = findLibrary(file);
        if (!path) continue;
        if (Module* m = findLoadedFile(*path)) return addUse(m);
        Mod* m = mapFile(*path, false, inits);
        setUsage(m, 1);
        return m;
    }
    if (native) if (Module* b = builtinModule(name)) return addUse(b);
    throw LoadFail{kNoFile, name + ".DLL"};
}

Mod* mapFile(const std::string& dosPath, bool asProgram, std::vector<Module*>& inits) {
    auto own = std::make_unique<Mod>();
    Mod& m = *own;
    m.dosPath = dosPath;
    if (auto host = vfs::toHost(dosPath)) m.hostPath = *host;
    if (!vfs::readAll(dosPath, m.image)) throw LoadFail{kNoFile, baseName(dosPath)};
    RawTables raw;
    parse(m, raw);
    if (asProgram && m.isDll) throw LoadFail{kBadExe, baseName(dosPath) + " is a library and cannot be started."};
    createDb(m, &raw);
    Mod* p = own.release();                   // from here on unload() owns the cleanup
    link(p);
    try {
        if (asProgram) if (Task* t = sched::cur()) if (!t->module) t->module = p;     // for the search path
        allocateSegments(*p);
        u16 modTab = mem::rd16(FarPtr(p->h, 0x28));
        for (size_t i = 0; i < p->imports.size(); i++) {
            Module* d = importModule(p->imports[i], *p, inits);
            p->importMods.push_back(d);
            p->deps.push_back(d);
            dbWrite(p, u16(modTab + i * 2), d->h);
        }
        for (int no = 1; no <= int(p->segs.size()); no++)
            if (!p->selfLoading || no == 1) relocate(*p, no, p->segs[no - 1].sel);
        if (p->selfLoading) runSelfLoader(*p);
        patchPrologues(*p);
        scanForBiosClock(*p);
    } catch (...) {
        p->initPending = true;                // nothing ran, so no exit procedure either
        setUsage(p, 0);
        unload(p);
        throw;
    }
    if (p->isDll) { p->initPending = true; inits.push_back(p); }
    for (int no = 1; g_notify && no <= int(p->segs.size()); no++) segmentLoaded(*p, no);
    LOG("ne", "loaded %s (%s) h=%04x dgroup=%04x, %zu segments, %zu resources", p->name.c_str(), dosPath.c_str(), p->h, p->dgroup,
        p->segs.size(), p->resources.size());
    if (mwlog::enabled("ne"))
        for (size_t i = 0; i < p->segs.size(); i++)
            mwlog::write("ne", "  segment %zu: %04x, %u bytes, flags %04x", i + 1, p->segs[i].sel, mem::desc(p->segs[i].sel).limit + 1, p->segs[i].flags);
    return p;
}

// Calls LibMain. True when the library agreed to load.
bool initLibrary(Mod& m) {
    m.initPending = false;
    if (!m.csSeg) return true;
    if (!sched::cur()) { WARN("ne", "%s: no task to run the library entry point", m.name.c_str()); return true; }
    static u16 empty = 0;                     // "" for ES:SI
    if (!empty) {
        empty = globalAllocEx(GMEM_FIXED, 32, kSystemOwner, mem::kPresent | mem::kWritable);
        if (GBlock* b = blockFrom(empty)) b->pinned = true;
    }
    api::CallOpts o;
    const u16 inst = m.dgroup ? m.dgroup : m.h;
    o.ax = inst;
    u32 heapRoom = m.dgroup ? mem::desc(m.dgroup).limit + 1 - std::min<u32>(m.staticSize, mem::desc(m.dgroup).limit + 1) : 0;
    o.cx = u16(std::min<u32>(m.heapSize, heapRoom));
    o.di = inst;
    o.si = u16(0);
    o.es = empty;
    LOG("ne", "LibMain of %s", m.name.c_str());
    if (g_notify) notifyWords(NFY_STARTDLL, {m.h, m.segs[m.csSeg - 1].sel, m.ipOff});
    u32 r = api::callFar(FarPtr(m.segs[m.csSeg - 1].sel, m.ipOff), {}, o);
    if (!u16(r)) LOG("ne", "%s refused to load", m.name.c_str());
    return u16(r) != 0;
}

void unload(Mod* m) {
    if (m->unloading) return;
    m->unloading = true;
    // Exit procedures are code of the program. Whatever they throw, the module is gone afterwards: half unloaded it
    // could neither be used nor loaded again. What is not a fault (the program ends, Throw) goes on from the end.
    std::exception_ptr left;
    if (sched::cur() && !m->initPending && m->isDll) {
        api::CallOpts o;
        o.ax = m->dgroup ? m->dgroup : m->h;
        const api::SavedRegs regs;                // the libraries behind this one need a stack for theirs, too
        try {
            if (m->selfLoading) {
                FarPtr exitProc = mem::rdFar(FarPtr(m->segs[0].sel, 0x18));
                if (exitProc) api::callFar(exitProc, api::Args().w(m->h), o);
            }
            if (FarPtr wep = procAddress(m, "WEP")) api::callFar(wep, api::Args().w(WEP_FREE_DLL), o);
        } catch (GuestFault& f) {
            WARN("ne", "%s: fault in the exit procedure: %s", m->name.c_str(), f.what.c_str());
            regs.restore();
        } catch (api::GuestThrow&) {
            left = std::current_exception();      // Throw has set the registers for the place where the program goes on
        } catch (...) {
            left = std::current_exception();
            regs.restore();
        }
    }
    LOG("ne", "unloading %s", m->name.c_str());
    if (sched::cur() && g_notify) {
        notify(NFY_DELMODULE, m->h);
        for (const NeSegment& s : m->segs) if (s.sel) notify(NFY_FREESEG, s.sel);
    }
    if (m->selfLoadFile >= 0) vfs::close(m->selfLoadFile);
    unlink(m);
    resourceBlockGone(m->h);
    for (NeSegment& s : m->segs) { unbindSelector(s.sel); s.sel = 0; }
    for (HINST16 i : m->instances) unbindSelector(i);
    unbindSelector(m->h);
    u16 h = m->h;
    m->h = 0;
    m->dgroup = 0;
    m->instances.clear();
    globalFreeOwner(h);                       // segments, shared memory and the database itself
    std::vector<Module*> deps;
    deps.swap(m->deps);
    for (auto it = deps.rbegin(); it != deps.rend(); ++it) {
        try { freeModule(*it); } catch (...) { if (!left) left = std::current_exception(); }
    }
    // Window classes and crash reports may still point here, so only the bulky parts go away.
    m->importMods.clear();
    m->resources.clear();
    m->resOff.clear();
    m->image.clear();
    m->image.shrink_to_fit();
    if (left) std::rethrow_exception(left);
}

void report(LoadError* err, const LoadFail& f, const std::string& path) {
    LOG("ne", "cannot load %s: error %u %s", path.c_str(), f.code, f.detail.c_str());
    if (err) *err = {f.code, f.detail};
}

}  // namespace

// ---- shared helpers ------------------------------------------------------------------------------
std::string baseName(std::string_view p) {
    size_t i = p.find_last_of("\\/:");
    return text::upperStr(i == std::string_view::npos ? p : p.substr(i + 1));
}
std::string extension(std::string_view p) {
    std::string b = baseName(p);
    size_t i = b.rfind('.');
    return i == std::string::npos ? "" : b.substr(i);
}
std::string stem(std::string_view p) {
    std::string b = baseName(p);
    size_t i = b.rfind('.');
    return i == std::string::npos ? b : b.substr(0, i);
}
std::string dirName(std::string_view p) {
    size_t i = p.find_last_of("\\/");
    if (i == std::string_view::npos) return "";
    if (i == 2 && p[1] == ':') return std::string(p.substr(0, 3));
    return std::string(p.substr(0, i));
}

void ensureBuiltins() {
    static size_t created = 0;
    static bool busy = false;
    if (created == std::size(kBuiltins) || busy) return;
    busy = true;
    for (const Builtin& b : kBuiltins) {
        if (!api::findModule(b.name)) continue;
        bool have = false;
        for (Module* m : g_modules) if (m->builtin && m->name == b.name) have = true;
        if (have) continue;
        Module* m = createBuiltin(b.name, b.file);
        if (!m) continue;
        writePlaceholder(*m);
        created++;
    }
    busy = false;
}

const std::vector<Module*>& modules() { ensureBuiltins(); return g_modules; }

SegRef segmentOf(u16 sel) { return {g_selMod[sel >> 3], g_selSeg[sel >> 3]}; }

Module* callerModule() {
    Task* t = sched::cur();
    if (!t) return nullptr;
    FarPtr ret = t->cpu.ssPtr(2);
    if (mem::valid(ret, 2)) if (Module* m = segmentOf(mem::rd16(ret)).module) return m;
    return t->module;
}

Module* moduleFrom(u16 h) {
    if ((h & 6) != 6) return nullptr;
    if (Module* m = g_selMod[h >> 3]) return m;
    ensureBuiltins();
    if (Module* m = g_selMod[h >> 3]) return m;
    if (Task* t = sched::find(u16(h | 1))) return t->module;
    if (Task* t = sched::find(h)) return t->module;
    GBlock* b = blockFrom(globalHandle(h));
    if (!b || b->owner == kSystemOwner) return nullptr;
    if (Module* m = g_selMod[b->owner >> 3]; m && m->h == b->owner) return m;
    if (Task* t = sched::find(b->owner)) return t->module;
    return nullptr;
}

Module* findModule(std::string_view nameOrPath) {
    ensureBuiltins();
    std::string s = text::upperStr(nameOrPath);
    if (s.empty()) return nullptr;
    const bool path = s.find_first_of("\\/:") != std::string::npos;
    if (path) for (Module* m : g_modules) if (m->dosPath == s) return m;
    std::string base = baseName(s);
    if (extension(base).empty()) {
        for (Module* m : g_modules) if (m->name == base) return m;
        for (Module* m : g_modules) if (stem(m->dosPath) == base) return m;
    } else {
        for (Module* m : g_modules) if (baseName(m->dosPath) == base) return m;
    }
    std::string bi = builtinName(base);
    return bi.empty() ? nullptr : builtinModule(bi);
}

FarPtr entryAddress(Mod& m, u16 ord) {
    if (!ord || ord > m.entries.size()) return {};
    const NeEntry& e = m.entries[ord - 1];
    if (!e.seg) return {};
    if (e.seg == 0xFE) return FarPtr(0, e.off);
    if (e.seg > m.segs.size()) return {};
    return FarPtr(m.segs[e.seg - 1].sel, e.off);
}
FarPtr procAddress(Module* m, u16 ordinal) {
    if (!m) return {};
    if (m->builtin) {
        const api::Export* e = builtinExport(m->name, ordinal, nullptr);
        return e ? e->addr : FarPtr();
    }
    return entryAddress(*mod(m), ordinal);
}
FarPtr procAddress(Module* m, std::string_view name) {
    if (!m || name.empty()) return {};
    if (name[0] == '#') return procAddress(m, u16(atoi(std::string(name.substr(1)).c_str())));
    std::string up = text::upperStr(name);
    if (m->builtin) {
        const api::Export* e = builtinExport(m->name, 0, &up);
        return e ? e->addr : FarPtr();
    }
    Mod& nm = *mod(m);
    auto it = nm.nameIndex.find(up);
    return it == nm.nameIndex.end() ? FarPtr() : entryAddress(nm, it->second);
}

bool runInits(Module* root, LoadError& err) {
    std::vector<Module*> list;
    list.swap(mod(root)->inits);
    for (Module* m : list) {
        Mod& l = *mod(m);
        if (!l.h || !l.initPending) continue;
        if (!initLibrary(l)) {
            l.initPending = true;             // its exit procedure must not run
            err = {kBadDll, baseName(l.dosPath)};
            return false;
        }
    }
    return true;
}

Module* loadModule(const std::string& name, HINST16* outInst, LoadError* err) {
    ensureBuiltins();
    if (outInst) *outInst = 0;
    auto done = [&](Module* m) { if (outInst) *outInst = m->dgroup ? m->dgroup : m->h; return m; };
    std::string bi = builtinName(name);
    if (!bi.empty() && !nativeWanted(bi)) {
        Module* m = builtinModule(bi);
        return done(addUse(m));
    }
    std::optional<std::string> path = findLibrary(name);
    if (extension(name).empty())
        for (const char* ext : {".DLL", ".EXE", ".DRV"}) if (!path) path = findLibrary(name + ext);
    if (!path) {
        // Already loaded under that name from a folder that is no longer searched?
        for (Module* m : g_modules)
            if (!m->builtin && (baseName(m->dosPath) == baseName(name) || (extension(name).empty() && m->name == baseName(name)))) {
                return done(addUse(m));
            }
        if (!bi.empty()) return done(addUse(builtinModule(bi)));
        report(err, {kNoFile, baseName(name)}, name);
        return nullptr;
    }
    if (Module* m = findLoadedFile(*path)) {
        addUse(m);
        if (mod(m)->initPending && m->isDll && sched::cur() && !initLibrary(*mod(m))) {
            mod(m)->initPending = true;
            report(err, {kBadDll, baseName(*path)}, name);
            freeModule(m);
            return nullptr;
        }
        return done(m);
    }
    try {
        std::vector<Module*> inits;
        Mod* m = mapFile(*path, false, inits);
        m->inits = std::move(inits);
        setUsage(m, 1);
        LoadError e{0, ""};
        if (!runInits(m, e)) {
            report(err, {e.code, e.detail}, name);
            freeModule(m);
            return nullptr;
        }
        return done(m);
    } catch (LoadFail& f) {
        report(err, f, *path);
        return nullptr;
    }
}

void freeModule(Module* m) {
    if (!m || !m->h) return;
    if (m->builtin) { if (m->usage > 1) setUsage(m, m->usage - 1); return; }
    if (mod(m)->unloading) return;
    if (m->usage > 1) {
        std::vector<Module*> seen;
        changeUse(m, -1, seen);
        return;
    }
    setUsage(m, 0);
    unload(mod(m));
}

Module* loadProgram(const std::string& dosPath, LoadError& err) {
    ensureBuiltins();
    for (Module* m : g_modules)
        if (!m->builtin && !m->isDll && m->dosPath == dosPath) return addUse(m);
    try {
        std::vector<Module*> inits;
        Mod* m = mapFile(dosPath, true, inits);
        m->inits = std::move(inits);
        setUsage(m, 1);
        return m;
    } catch (LoadFail& f) {
        report(&err, f, dosPath);
        return nullptr;
    }
}

HINST16 addInstance(Module* mp, HINST16& prev, LoadError& err) {
    Mod& m = *mod(mp);
    prev = 0;
    if (!m.autoDataSeg) return m.h;
    if (m.instances.empty()) {
        // The module can outlive its last task when something also loaded it as a library.
        if (m.dgroupUsed) {
            if (const mem::SegBytes data = mem::segment(m.dgroup); data.size) std::memset(data.p, 0, data.size);
            fill(m.dgroup, segmentBytes(m, m.segs[m.autoDataSeg - 1]));
            relocate(m, m.autoDataSeg, m.dgroup);
        }
        m.dgroupUsed = true;
        m.instances.push_back(m.dgroup);
        return m.dgroup;
    }
    // Segments other than DGROUP are shared, so a program with more writable data cannot run twice.
    for (size_t i = 0; i < m.segs.size(); i++)
        if ((m.segs[i].flags & kSegData) && int(i) + 1 != m.autoDataSeg && !(m.segs[i].flags & 0x0080)) {
            err = {kMultipleData, m.name};
            return 0;
        }
    prev = m.instances.back();
    const u16 oldSel = m.segs[m.autoDataSeg - 1].sel;
    try {
        u16 sel = createDgroup(m);
        m.segs[m.autoDataSeg - 1].sel = sel;
        relocate(m, m.autoDataSeg, sel);
        dbSetSegment(m, m.autoDataSeg);
        m.dgroup = sel;
        m.instances.push_back(sel);
        segmentLoaded(m, m.autoDataSeg, u16(m.instances.size() - 1));
        return sel;
    } catch (LoadFail& f) {
        m.segs[m.autoDataSeg - 1].sel = oldSel;
        err = {f.code, f.detail};
        return 0;
    }
}

void removeInstance(Module* mp, HINST16 hInst) {
    Mod& m = *mod(mp);
    auto it = std::find(m.instances.begin(), m.instances.end(), hInst);
    if (it == m.instances.end()) return;
    m.instances.erase(it);
    if (m.instances.empty() || std::find(m.instances.begin(), m.instances.end(), hInst) != m.instances.end()) return;  // unload() frees the last one
    notify(NFY_FREESEG, hInst);
    unbindSelector(hInst);
    globalFreeEx(hInst, true);
    m.dgroup = m.instances.back();
    m.segs[m.autoDataSeg - 1].sel = m.dgroup;
    dbSetSegment(m, m.autoDataSeg);
}

std::string describeAddress(FarPtr p) {
    char b[160];
    if (api::isHostEntry(p)) return api::hostEntryName(p);
    SegRef r = segmentOf(p.sel());
    if (!r.module || !r.seg) { snprintf(b, sizeof b, "%04X:%04X", p.sel(), p.off()); return b; }
    snprintf(b, sizeof b, "%s %d:%04X", r.module->name.c_str(), r.seg, p.off());
    std::string s = b;
    // Nearest exported name at or below the address.
    const Mod& m = *mod(r.module);
    const std::string* best = nullptr;
    u32 dist = 0x10000;
    for (const auto& [name, ord] : m.names) {
        if (!ord || ord > m.entries.size()) continue;
        const NeEntry& e = m.entries[ord - 1];
        if (e.seg == r.seg && e.off <= p.off() && u32(p.off() - e.off) < dist) { dist = p.off() - e.off; best = &name; }
    }
    if (best) { snprintf(b, sizeof b, " (%s+%X)", best->c_str(), dist); s += b; }
    return s;
}

// ==================================================================================================
// Exported functions
// ==================================================================================================
namespace {

u16 LoadLibrary(FarPtr name) {
    if (!mem::valid(name)) return kNoFile;
    std::string n = mem::str(name);
    HINST16 inst = 0;
    LoadError err{0, ""};
    Module* m = loadModule(n, &inst, &err);
    if (m) return inst;
    if (err.code == kNoFile) taskMessage("File Error", "Cannot find " + (err.detail.empty() ? baseName(n) : err.detail) + ".");
    return err.code;
}
void FreeLibrary(u16 h) { if (h >= HINSTANCE_ERROR) freeModule(moduleFrom(h)); }
u16 FreeModule(u16 h) {
    Module* m = moduleFrom(h);
    if (!m) return 0;
    freeModule(m);
    return m->h != 0;
}
void GetModuleHandle(Cpu& c) {
    FarPtr name = api::stackArg<FarPtr>(c, 0);
    Module* m = nullptr;
    if (!name.sel()) m = moduleFrom(name.off());       // MAKELP(0, hInstance)
    else if (mem::valid(name)) m = findModule(mem::str(name));
    c.ax(m ? m->h : 0);
    c.cx(c.ax());
    c.dx(modules().empty() ? 0 : modules().front()->h);  // undocumented: head of the module list
}
s16 GetModuleUsage(u16 h) { Module* m = moduleFrom(h); return m ? s16(m->usage) : 0; }
s16 GetModuleFileName(u16 h, FarPtr buf, s16 size) {
    Module* m = h ? moduleFrom(h) : (sched::cur() ? sched::cur()->module : nullptr);
    if (size <= 0 || !mem::valid(buf, 1, true)) return 0;
    if (!m) { mem::wr8(buf, 0); return 0; }
    return s16(mem::putStr(buf, m->dosPath, size_t(size)));
}
FarPtr GetProcAddress(u16 h, FarPtr name) {
    Module* m = h ? moduleFrom(h) : (sched::cur() ? sched::cur()->module : nullptr);
    if (!m) return {};
    if (!name.sel()) return procAddress(m, name.off());
    if (!mem::valid(name)) return {};
    std::string n = mem::str(name);
    FarPtr p = procAddress(m, n);
    if (!p) LOG("ne", "GetProcAddress(%s, \"%s\") not found", m->name.c_str(), n.c_str());
    return p;
}
u16 GetExePtr(u16 h) { Module* m = moduleFrom(h); return m ? m->h : 0; }
u32 GetExpWinVer(u16 h) { Module* m = moduleFrom(h); return m ? m->expVer : 0; }
u16 IsRomModule(FarPtr, u16) { return 0; }
u32 GetCodeHandle(FarPtr proc) {
    GBlock* b = blockFrom(proc.sel());
    return b ? make32(b->handle, b->sel) : 0;
}
void GetCodeInfo(FarPtr proc, FarPtr info) {
    SegRef r = segmentOf(proc.sel());
    if (!mem::valid(info, 16, true)) return;
    std::memset(mem::ptr(info, 16), 0, 16);
    if (!r.module || !r.seg) return;
    const NeSegment& s = r.module->segs[r.seg - 1];
    const u16 at = u16(mod(r.module)->dbSegTable + (r.seg - 1) * 10);
    mem::wr16(info, mem::rd16(FarPtr(r.module->h, at)));
    mem::wr16(info + 2, u16(s.fileLen));
    mem::wr16(info + 4, s.flags);
    mem::wr16(info + 6, u16(s.minAlloc));
    mem::wr16(info + 8, blockFrom(s.sel) ? blockFrom(s.sel)->handle : 0);
    mem::wr16(info + 10, mem::rd16(FarPtr(r.module->h, 0x32)));
}
u32 PatchCodeHandle(u16 h) {
    GBlock* b = blockFrom(h);
    if (!b) return 0;
    SegRef r = segmentOf(b->sel);
    if (r.module && r.seg) patchPrologues(*mod(r.module), r.seg);
    return make32(b->handle, b->sel);
}
u16 GetExeVersion() { Task* t = sched::cur(); return t ? t->expWinVer : 0x030A; }
void ValidateCodeSegments() {}
void UndefDynlink() { missingEntry("an undefined function", "?"); terminateTask(0xFF); }

}  // namespace

void registerModuleApi(Exports& x) {
    x.fn(46, "FREEMODULE", &FreeModule);
    x.raw(47, "GETMODULEHANDLE", 4, &GetModuleHandle);
    x.fn(48, "GETMODULEUSAGE", &GetModuleUsage);
    x.fn(49, "GETMODULEFILENAME", &GetModuleFileName);
    x.fn(50, "GETPROCADDRESS", &GetProcAddress);
    x.fn(93, "GETCODEHANDLE", &GetCodeHandle);
    x.fn(95, "LOADLIBRARY", &LoadLibrary);
    x.fn(96, "FREELIBRARY", &FreeLibrary);
    x.fn(100, "VALIDATECODESEGMENTS", &ValidateCodeSegments);
    x.fn(104, "GETCODEINFO", &GetCodeInfo);
    x.fn(105, "GETEXEVERSION", &GetExeVersion);
    x.fn(110, "PATCHCODEHANDLE", &PatchCodeHandle);
    x.fn(120, "UNDEFDYNLINK", &UndefDynlink);
    x.fn(133, "GETEXEPTR", &GetExePtr);
    x.fn(167, "GETEXPWINVER", &GetExpWinVer);
    x.fn(323, "ISROMMODULE", &IsRomModule);
}

}  // namespace kernel
