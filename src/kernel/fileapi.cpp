// KERNEL exports for files, temporary names, drives and profile strings.
#include <time.h>

#include <algorithm>

#include "common/log.h"
#include "common/win16_consts.h"
#include "kernel/dosfs.h"

namespace dos {
std::string envVar(std::string_view name) {
    Task* t = sched::cur();
    if (!t || !t->env || !mem::valid(FarPtr(t->env, 0))) return {};
    u32 limit = mem::desc(t->env).limit;
    for (u32 off = 0; off <= limit && off < 0x10000;) {
        std::string s = mem::str(FarPtr(t->env, u16(off)));
        if (s.empty()) break;
        size_t eq = s.find('=');
        if (eq == name.size() && text::icmp(std::string_view(s).substr(0, eq), name) == 0) return s.substr(eq + 1);
        off += u32(s.size()) + 1;
    }
    return {};
}

namespace {
FarPtr g_fileCdr;                                  // FileChange(WORD function, LPSTR path) of the shell
Task* g_fileCdrOwner = nullptr;
bool g_inFileCdr = false;
}  // namespace

// Runs in the program that made the change. File Manager only posts a message to itself.
void notifyChange(u16 function, std::string_view path, std::string_view other) {
    Task* t = sched::cur();
    if (!g_fileCdr || g_inFileCdr || !t || t->terminating) return;
    Cpu& c = t->cpu;
    if (!mem::valid(FarPtr(c.ss(), 0), 2, true) || c.sp() < 0x200) return;
    std::string names = text::ansiToOem(vfs::fullPath(path));
    if (!other.empty()) (names += '\0') += text::ansiToOem(vfs::fullPath(other));
    api::Scratch s(names);
    struct Busy { Busy() { g_inFileCdr = true; } ~Busy() { g_inFileCdr = false; } } busy;
    api::callFar(g_fileCdr, api::Args().w(function).p(s));
}
}  // namespace dos

namespace kernel {
namespace {
using namespace win16;

constexpr s16 kError = -1;

bool readStr(FarPtr p, std::string& out) {
    if (!p.sel() || !mem::valid(p)) return false;
    out = mem::str(p, 1024);
    return true;
}

// ---- OpenFile ------------------------------------------------------------------------------------
// OFSTRUCT: size, fixed disk flag, error code, date, time, OEM path name (128).
constexpr u16 kOfError = 2, kOfDate = 4, kOfTime = 6, kOfPath = 8;
constexpr u8 kOfSize = 136;

bool putStruct(FarPtr of, const std::string& path, u16 error) {
    std::string oem = text::ansiToOem(path).substr(0, kOfSize - kOfPath - 1);
    u8* p = dos::guestBuf(of, u32(kOfPath + oem.size() + 1), true);   // programs may keep a shortened structure
    if (!p) return false;
    p[0] = kOfSize;
    p[1] = path.size() < 2 || path[1] != ':' || path[0] > 'B';
    std::memcpy(p + kOfError, &error, 2);
    std::memcpy(p + kOfPath, oem.c_str(), oem.size() + 1);
    return true;
}

// Full path of the file OpenFile means; false (with the error set) when a search failed.
bool locate(const std::string& name, u16 style, std::string& full) {
    if (std::string dev = vfs::deviceName(name); !dev.empty() && name.find('\\') == std::string::npos) { full = dev; return true; }
    full = vfs::fullPath(name);
    if (style & (OF_PARSE | OF_CREATE)) return true;
    if (dos::exists(full)) return true;
    u16 err = dos::lastError();
    size_t cut = name.find_last_of("\\/:");
    if (cut == std::string::npos || (style & OF_SEARCH)) {
        std::string leaf = cut == std::string::npos ? name : name.substr(cut + 1);
        if (auto hit = vfs::searchPath(leaf)) { full = *hit; return true; }
    }
    return dos::fail(dos::isDir(full) ? u16(dos::kAccessDenied) : err ? err : u16(dos::kFileNotFound));
}

s16 OpenFile(FarPtr lpName, FarPtr of, u16 style) {
    if (!dos::guestBuf(of, kOfPath + 1, true)) return kError;
    std::string name, full;
    auto failed = [&] {
        u16 e = dos::lastError();
        putStruct(of, full, e);
        LOG("file", "OpenFile(%s, %04x) failed: %d", name.c_str(), style, e);
        return kError;
    };
    u16 date = 0, time = 0;
    if (style & OF_REOPEN) {
        full = name = text::oemToAnsi(mem::str(of + kOfPath, kOfSize - kOfPath));
        date = mem::rd16(of + kOfDate);
        time = mem::rd16(of + kOfTime);
        if (!(style & OF_CREATE) && !dos::exists(full) && vfs::deviceName(full).empty()) return failed();
    } else {
        if (!readStr(lpName, name) || name.empty()) { dos::setError(dos::kFileNotFound); return failed(); }
        if (!locate(name, style, full)) return failed();
    }
    if (style & OF_PARSE) { putStruct(of, full, 0); return 0; }
    if (style & OF_DELETE) {
        if (!dos::remove(full)) return failed();
        putStruct(of, full, 0);
        return 1;
    }
    int h = style & OF_CREATE ? dos::createEx(full, 0, false) : dos::openEx(full, u8(style & 0x73));
    if (h < 0) return failed();
    u16 d = 0, t = 0;
    dos::getTime(h, d, t);
    if ((style & (OF_REOPEN | OF_VERIFY)) == (OF_REOPEN | OF_VERIFY) && (d != date || t != time)) {
        vfs::close(h);
        dos::setError(dos::kFileNotFound);
        return failed();
    }
    putStruct(of, full, 0);
    mem::wr16(of + kOfDate, d);
    mem::wr16(of + kOfTime, t);
    if (style & OF_EXIST) vfs::close(h);
    return s16(h);
}

s16 lopen(FarPtr name, s16 mode) {
    std::string n;
    return readStr(name, n) ? s16(dos::openEx(n, u8(mode & 0x73))) : kError;
}
s16 lcreat(FarPtr name, s16 attr) {
    std::string n;
    return readStr(name, n) ? s16(dos::createEx(n, u16(attr) & 7, false)) : kError;
}
s16 lclose(u16 h) { return vfs::close(s16(h)) ? 0 : kError; }
u16 lread(u16 h, FarPtr buf, u16 n) { return u16(dos::readGuest(s16(h), buf, n)); }
u16 lwrite(u16 h, FarPtr buf, u16 n) { return u16(dos::writeGuest(s16(h), buf, n)); }
u32 llseek(u16 h, u32 off, s16 origin) { return u32(vfs::seek(s16(h), s32(off), origin)); }
u32 hread(u16 h, FarPtr buf, u32 n) { return s32(n) < 0 ? ~0u : u32(dos::readGuest(s16(h), buf, n)); }
u32 hwrite(u16 h, FarPtr buf, u32 n) { return s32(n) < 0 ? ~0u : u32(dos::writeGuest(s16(h), buf, n)); }
u16 DeletePathname(FarPtr name) {
    std::string n;
    return readStr(name, n) && dos::remove(dos::pathFromOem(n)) ? 0 : 0xFFFF;
}
s16 OpenPathname(FarPtr name, s16 mode) {
    std::string n;
    return readStr(name, n) ? s16(dos::openEx(dos::pathFromOem(n), u8(mode & 0x73))) : kError;
}
u16 SetHandleCount(u16 n) {
    int want = std::clamp<int>(n, 20, 255);
    dos::setHandleCount(want);
    return u16(dos::handleCount());
}
void FlushCachedFileHandle(u16) {}

// ---- temporary files and directories -------------------------------------------------------------
std::string tempDir() {
    for (const char* v : {"TEMP", "TMP"}) {
        std::string d = dos::envVar(v);
        if (!d.empty() && dos::isDir(d)) return vfs::fullPath(d);
    }
    return vfs::windowsDir() + "\\TEMP";
}
u16 GetTempDrive(u16) { return u16(u8(tempDir()[0]) | ':' << 8); }

s16 GetTempFileName(u16 drive, FarPtr prefix, u16 unique, FarPtr out) {
    std::string pre, dir;
    readStr(prefix, pre);
    if (drive & TF_FORCEDRIVE) {
        int d = text::upper(u8(drive & 0x7F)) - 'A';
        if (vfs::driveMounted(d)) dir = vfs::fullPath(std::string(1, char('A' + d)) + ":");
    }
    if (dir.empty()) dir = tempDir();
    if (dir.back() != '\\') dir += '\\';
    static u16 counter = u16(::time(nullptr));
    auto compose = [&](u16 n) {
        char num[8];
        snprintf(num, sizeof num, "%04X", n);
        return dir + "~" + text::upperStr(pre.substr(0, 3)) + num + ".TMP";
    };
    std::string name;
    u16 n = unique;
    if (!unique) {
        for (int tries = 0; tries < 0x10000; tries++) {
            n = u16(++counter);
            if (!n) continue;
            name = compose(n);
            int h = dos::createEx(name, 0, true);
            if (h >= 0) { vfs::close(h); break; }
            if (dos::lastError() != dos::kFileExists) break;       // unwritable; the caller's open will fail
        }
    } else {
        name = compose(n);
    }
    if (!dos::guestBuf(out, u32(name.size() + 1), true)) return 0;
    mem::putStr(out, name, name.size() + 1);
    return s16(n);
}

u16 putDir(const std::string& dir, FarPtr buf, u16 size) {
    if (size <= dir.size()) return u16(dir.size() + 1);
    if (!dos::guestBuf(buf, u32(dir.size() + 1), true)) return 0;
    mem::putStr(buf, dir, size);
    return u16(dir.size());
}
u16 GetWindowsDirectory(FarPtr buf, u16 size) { return putDir(vfs::windowsDir(), buf, size); }
u16 GetSystemDirectory(FarPtr buf, u16 size) { return putDir(vfs::systemDir(), buf, size); }
u16 GetDriveType(s16 drive) { return vfs::driveMounted(drive) ? DRIVE_FIXED : 0; }

// Registers the shell's file change callback; -1 asks for the current one.
void FileCDR(Cpu& c) {
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        sched::onTaskExit([](Task& t) { if (&t == dos::g_fileCdrOwner) { dos::g_fileCdr = {}; dos::g_fileCdrOwner = nullptr; } });
    }
    FarPtr p = api::stackArg<FarPtr>(c, 0);
    if (p.sel() == 0xFFFF) { c.dxax(dos::g_fileCdr.v); return; }
    dos::g_fileCdr = p;
    dos::g_fileCdrOwner = p ? sched::cur() : nullptr;
    c.ax(1);
}

// ---- profiles ------------------------------------------------------------------------------------
u16 copyOut(const std::string& v, bool list, FarPtr buf, u16 size) {
    if (!size) return 0;
    u8* d = dos::guestBuf(buf, 1, true);
    if (!d) return 0;
    if (!list) {
        size_t n = std::min<size_t>(v.size(), size - 1u);
        if (!dos::guestBuf(buf, u32(n + 1), true)) return 0;
        return u16(mem::putStr(buf, v, n + 1));
    }
    size_t n = std::min<size_t>(v.size(), size > 2 ? size - 2u : 0);
    size_t total = std::min<size_t>(n + (n == v.size() ? 1 : 2), size);
    if (v.empty()) total = std::min<size_t>(2, size);
    if (!(d = dos::guestBuf(buf, u32(total), true))) return 0;
    std::memset(d, 0, total);
    std::memcpy(d, v.data(), n);
    return u16(v.empty() ? 0 : n == v.size() ? n - 1 : n);
}

s16 GetPrivateProfileString(FarPtr sec, FarPtr key, FarPtr def, FarPtr buf, s16 size, FarPtr file) {
    std::string s, k, d, f;
    bool haveSec = readStr(sec, s), haveKey = readStr(key, k), found = false;
    readStr(file, f);
    std::string v = profileQuery(haveSec ? s.c_str() : nullptr, haveKey ? k.c_str() : nullptr, f, found);
    bool list = !haveSec || !haveKey;
    if (!found && readStr(def, d)) {
        while (!d.empty() && d.back() == ' ') d.pop_back();
        return s16(copyOut(d, false, buf, u16(size)));
    }
    return s16(copyOut(v, list, buf, u16(size)));
}
u16 GetPrivateProfileInt(FarPtr sec, FarPtr key, s16 def, FarPtr file) {
    std::string s, k, f;
    readStr(file, f);
    if (!readStr(sec, s) || !readStr(key, k)) return u16(def);
    return u16(profileInt(s, k, def, f));
}
u16 WritePrivateProfileString(FarPtr sec, FarPtr key, FarPtr val, FarPtr file) {
    std::string s, k, v, f;
    readStr(file, f);
    if (!readStr(sec, s)) { flushProfiles(); return 1; }
    bool haveKey = readStr(key, k), haveVal = readStr(val, v);
    return writeProfileString(s, haveKey ? k.c_str() : nullptr, haveVal ? v.c_str() : nullptr, f);
}
u16 GetProfileInt(FarPtr sec, FarPtr key, s16 def) { return GetPrivateProfileInt(sec, key, def, {}); }
s16 GetProfileString(FarPtr sec, FarPtr key, FarPtr def, FarPtr buf, s16 size) { return GetPrivateProfileString(sec, key, def, buf, size, {}); }
u16 WriteProfileString(FarPtr sec, FarPtr key, FarPtr val) { return WritePrivateProfileString(sec, key, val, {}); }
void WriteOutProfiles() { flushProfiles(); }
}  // namespace

void registerFileApi(api::ModuleDef& m) {
    m.fn(57, "GETPROFILEINT", &GetProfileInt);
    m.fn(58, "GETPROFILESTRING", &GetProfileString);
    m.fn(59, "WRITEPROFILESTRING", &WriteProfileString);
    m.fn(74, "OPENFILE", &OpenFile);
    m.fn(75, "OPENPATHNAME", &OpenPathname);
    m.fn(76, "DELETEPATHNAME", &DeletePathname);
    m.fn(81, "_LCLOSE", &lclose);
    m.fn(82, "_LREAD", &lread);
    m.fn(83, "_LCREAT", &lcreat);
    m.fn(84, "_LLSEEK", &llseek);
    m.fn(85, "_LOPEN", &lopen);
    m.fn(86, "_LWRITE", &lwrite);
    m.fn(92, "GETTEMPDRIVE", &GetTempDrive);
    m.fn(97, "GETTEMPFILENAME", &GetTempFileName);
    m.raw(101, "NOHOOKDOSCALL", 0, [](Cpu& c) { int21(c); });
    m.raw(102, "DOS3CALL", 0, [](Cpu& c) { int21(c); });
    m.raw(103, "NETBIOSCALL", 0, [](Cpu& c) { cpuInterrupt(c, 0x5C); });
    m.fn(127, "GETPRIVATEPROFILEINT", &GetPrivateProfileInt);
    m.fn(128, "GETPRIVATEPROFILESTRING", &GetPrivateProfileString);
    m.fn(129, "WRITEPRIVATEPROFILESTRING", &WritePrivateProfileString);
    m.raw(130, "FILECDR", 4, FileCDR);
    m.fn(134, "GETWINDOWSDIRECTORY", &GetWindowsDirectory);
    m.fn(135, "GETSYSTEMDIRECTORY", &GetSystemDirectory);
    m.fn(136, "GETDRIVETYPE", &GetDriveType);
    m.fn(199, "SETHANDLECOUNT", &SetHandleCount);
    m.fn(315, "WRITEOUTPROFILES", &WriteOutProfiles);
    m.fn(319, "FLUSHCACHEDFILEHANDLE", &FlushCachedFileHandle);
    m.fn(349, "_HREAD", &hread);
    m.fn(350, "_HWRITE", &hwrite);
}
}  // namespace kernel
