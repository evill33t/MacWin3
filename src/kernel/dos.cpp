// Software interrupts available to protected mode Windows programs: DOS (21h), multiplex (2Fh), DPMI (31h)
// and the parts of the BIOS that 16-bit run-time libraries touch.
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

#include "common/guestclock.h"
#include "common/log.h"
#include "core/cpu_internal.h"
#include "kernel/dosfs.h"
#include "kernel/kernel_internal.h"

namespace dos {
namespace {

constexpr u16 kDosVersion = 0x0005;      // AL = major, AH = minor
constexpr u16 kDpmiVersion = 0x005A;     // 0.90
constexpr u32 kFlagsArith = 0x8D5;       // CF PF AF ZF SF OF

// ---- guest data owned by "DOS" -------------------------------------------------------------------
enum DataOffs : u16 { kInDos = 0, kMedia = 2, kDbcs = 4, kUpper = 0x10, kFileChars = 0xA0, kCollate = 0xC0, kListOfLists = 0x200, kDataSize = 0x400 };
u16 g_data = 0;

FarPtr data(u16 off) {
    if (!g_data) {
        u32 base = dosMemAlloc(kDataSize);          // tables in here are followed with real mode addresses
        if (!base) base = mem::linearAlloc(kDataSize);
        g_data = mem::allocSelectors(1);
        mem::setDescriptor(g_data, base, kDataSize - 1, mem::kPresent | mem::kWritable, 0);
        mem::wr8(FarPtr(g_data, kMedia), 0xF8);
        mem::wr16(FarPtr(g_data, kUpper), 128);
        mem::wr16(FarPtr(g_data, kCollate), 256);
        auto upperOem = [](u8 c) {
            std::string a = text::oemToAnsi(std::string(1, char(c)));
            std::string o = text::ansiToOem(text::upperStr(a));
            return a == "?" || o == "_" ? c : u8(o[0]);
        };
        for (int i = 0; i < 128; i++) mem::wr8(FarPtr(g_data, u16(kUpper + 2 + i)), upperOem(u8(128 + i)));
        for (int i = 0; i < 256; i++) {
            u8 c = i < 128 ? text::upper(u8(i)) : upperOem(u8(i));
            mem::wr8(FarPtr(g_data, u16(kCollate + 2 + i)), c);
        }
        // Legal range 0..FF, excluded range 0..20, 14 terminators.
        static const u8 kChars[] = {22, 0, 1, 0, 0xFF, 0, 0, 0x20, 2, 14, '.', '"', '/', '\\', '[', ']', ':', '|', '<', '>', '+', '=', ';', ','};
        for (size_t i = 0; i < sizeof kChars; i++) mem::wr8(FarPtr(g_data, u16(kFileChars + i)), kChars[i]);
    }
    return FarPtr(g_data, off);
}

// ---- conventional memory -------------------------------------------------------------------------
u32 g_convBase = 0, g_convSize = 0;
std::map<u32, u32> g_convUsed;           // base -> size

void reserveConventional() {
    for (u32 size = 0x60000; size >= 0x20000 && !g_convBase; size -= 0x10000) {
        u32 b = mem::linearAlloc(size);
        // The API entry segment and small blocks still have to fit below A0000h, because the heap code
        // reserves the adapter area right after them.
        if (b && b + size <= 0x80000) { g_convBase = b; g_convSize = size; }
        else if (b) mem::linearFree(b);
    }
    if (!g_convBase) WARN("dos", "no memory below 1 MB left for DOS blocks");
}

// ---- system file table ---------------------------------------------------------------------------
// INT 21h AH=52h: process and file viewers go from the list of lists to the open files. The pointers in it
// are real mode addresses, as DOS stores them. The tables are a snapshot taken by the call.
FarPtr listOfLists() {
    constexpr u16 kMaxFiles = 99, kEntry = 0x3B, kHeader = 6;
    static u32 table = 0;
    FarPtr lol = data(kListOfLists);
    if (!table) {
        table = dosMemAlloc(kHeader + kMaxFiles * kEntry);
        mem::wr32(lol, 0xFFFFFFFF);
        mem::wr32(lol + 4, table ? table >> 4 << 16 : 0xFFFFFFFF);
        mem::wr32(lol + 0x12, 0xFFFFFFFF);
        mem::wr16(lol + 0x10, 512);
        mem::wr8(lol + 0x20, 3);
        mem::wr8(lol + 0x21, 26);
        static const u8 kNul[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x04, 0x80, 0, 0, 0, 0, 'N', 'U', 'L', ' ', ' ', ' ', ' ', ' '};
        std::memcpy(mem::ptr(lol + 0x22, sizeof kNul), kNul, sizeof kNul);
    }
    if (!table) return lol;
    u8* t = mem::g_arena + table;
    auto w16 = [](u8* p, u16 v) { std::memcpy(p, &v, 2); };
    auto w32 = [](u8* p, u32 v) { std::memcpy(p, &v, 4); };
    std::memset(t, 0, kHeader + kMaxFiles * kEntry);
    w32(t, 0xFFFFFFFF);                             // no further table
    w16(t + 4, kMaxFiles);
    u8* e = t + kHeader;
    std::vector<OpenFileInfo> files = openFiles();
    files.resize(std::min<size_t>(files.size(), kMaxFiles));
    for (const OpenFileInfo& f : files) {
        w16(e, f.refs);
        w16(e + 2, f.mode);
        e[4] = f.attr;
        w16(e + 5, f.devInfo);
        w16(e + 0x0D, f.time);
        w16(e + 0x0F, f.date);
        w32(e + 0x11, f.size);
        w32(e + 0x15, f.pos);
        makeTemplate(f.leaf, reinterpret_cast<char*>(e + 0x20));
        w16(e + 0x31, f.owner->psp ? u16(mem::desc(f.owner->psp).base >> 4) : u16(0));
        e += kEntry;
    }
    return lol;
}

// ---- clock ---------------------------------------------------------------------------------------
u32 midnightTicks() {
    timespec ts = guestclock::now();
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    double sec = tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec + double(ts.tv_nsec) / 1e9;
    return u32(sec * 1193182.0 / 65536.0);
}

// ---- interrupt vectors ---------------------------------------------------------------------------
struct Vector { FarPtr guest; Task* owner = nullptr; FarPtr chain; };
Vector g_vec[256];
// Windows keeps these for each task: processor faults that C run-times handle, and the ones of the floating point
// emulator. Otherwise a run-time that restores what it found at its start could put back the handler of a program
// that is gone by then.
constexpr u8 kTaskVectors[] = {0x00, 0x02, 0x04, 0x06, 0x07, 0x3E, 0x75};
std::map<std::pair<Task*, u8>, FarPtr> g_taskVec;
bool isTaskVector(u8 n) { return std::find(std::begin(kTaskVectors), std::end(kTaskVectors), n) != std::end(kTaskVectors); }
FarPtr guestVector(u8 n) {
    if (!isTaskVector(n)) return g_vec[n].guest;
    auto it = g_taskVec.find({sched::cur(), n});
    return it == g_taskVec.end() ? FarPtr() : it->second;
}
std::map<u8, IntHandler> g_native;
struct ExcHandler { FarPtr proc; Task* owner = nullptr; };
ExcHandler g_exc[32];                    // DPMI 0203h
CpuFaultHook g_prevHook = nullptr;
FaultFilter g_filter = nullptr;

void enterGuest(Cpu& c, FarPtr proc) {   // like the CPU does for INT n
    c.push16(u16(c.flags()));
    c.push16(c.cs());
    c.push16(u16(c.eip));
    c.iflag = c.tf = false;
    c.loadSeg(S_CS, proc.sel());
    c.eip = proc.off();
}
bool dispatch(u8 n, Cpu& c) {
    if (FarPtr p = guestVector(n)) { enterGuest(c, p); return true; }
    auto it = g_native.find(n);
    return it != g_native.end() && it->second(c);
}
void install(u8 n, IntHandler h) {
    g_native[n] = std::move(h);
    setIntHandler(n, [n](Cpu& c) { return dispatch(n, c); });
}
// Address that behaves like the original handler when a program chains to it (PUSHF + CALL FAR).
FarPtr chainEntry(u8 n) {
    Vector& v = g_vec[n];
    if (!v.chain) {
        char name[16];
        snprintf(name, sizeof name, "INT %02Xh", n);
        v.chain = api::addHostEntry([n](Cpu& c) {
            auto it = g_native.find(n);
            if (it != g_native.end()) it->second(c);
            u32 now = c.flags();
            u16 ip = c.pop16(), cs = c.pop16(), fl = c.pop16();
            c.setFlags((fl & ~kFlagsArith) | (now & kFlagsArith));
            if (cs != c.cs()) c.loadSeg(S_CS, cs);
            c.eip = ip;
        }, name);
    }
    return v.chain;
}
FarPtr getVector(u8 n) { FarPtr p = guestVector(n); return p ? p : chainEntry(n); }
void setVector(u8 n, FarPtr p) {
    Vector& v = g_vec[n];
    bool original = !p || p == v.chain;
    if (isTaskVector(n)) {
        if (original) g_taskVec.erase({sched::cur(), n});
        else g_taskVec[{sched::cur(), n}] = p;
    } else {
        v.guest = original ? FarPtr() : p;
        v.owner = original ? nullptr : sched::cur();
    }
    if (!g_native.count(n)) setIntHandler(n, [n](Cpu& c) { return dispatch(n, c); });
}

int exceptionNumber(GuestFault::Kind k) {
    switch (k) {
        case GuestFault::DivideByZero: return 0;
        case GuestFault::Bound: return 5;
        case GuestFault::InvalidOpcode: return 6;
        case GuestFault::NotPresent: return 11;
        case GuestFault::Stack: return 12;
        default: return 13;
    }
}
// DPMI exception handlers end with RETF to this entry; they may have edited the saved registers.
void dpmiExceptionReturn(Cpu& c) {
    c.pop16();                                                    // error code
    u16 ip = c.pop16(), cs = c.pop16(), fl = c.pop16(), sp = c.pop16(), ss = c.pop16();
    c.setFlags(fl);
    c.loadSeg(S_SS, ss);
    c.sp(sp);
    c.loadSeg(S_CS, cs);
    c.eip = ip;
}
bool onFault(Cpu& c, const GuestFault& f) {
    if (g_prevHook && g_prevHook(c, f)) return true;
    int n = exceptionNumber(f.kind);
    try {
        if (g_filter && g_filter(c, f)) return true;
        if (g_exc[n].proc) {
            static FarPtr back = api::addHostEntry(dpmiExceptionReturn, "DPMI exception return");
            u16 sp = c.sp(), ss = c.ss();
            for (u16 w : {ss, sp, u16(c.flags()), c.cs(), u16(c.eip), u16(n >= 11 ? f.sel & ~3 : 0), back.sel(), back.off()}) c.push16(w);
            c.loadSeg(S_CS, g_exc[n].proc.sel());
            c.eip = g_exc[n].proc.off();
            return true;
        }
        // C run-times hook INT 0 to report a division by zero their own way.
        if (FarPtr p = n <= 6 ? guestVector(u8(n)) : FarPtr()) { enterGuest(c, p); return true; }
    } catch (GuestFault&) {
        // No usable stack left: let the default handling end the task.
    }
    return false;
}

// ---- INT 21h helpers -----------------------------------------------------------------------------
bool good(Cpu& c) { c.cf = false; return true; }
bool bad(Cpu& c, u16 e) { setError(e); c.ax(e); c.cf = true; return true; }
bool result(Cpu& c, bool ok) { return ok ? good(c) : bad(c, lastError()); }
void setBX(Cpu& c, FarPtr esbx) { c.loadSeg(S_ES, esbx.sel()); c.bx(esbx.off()); }

bool path(FarPtr p, std::string& out) {
    if (!mem::valid(p)) return fail(kPathNotFound);
    out = pathFromOem(mem::str(p, 260));
    return true;
}
bool put(FarPtr p, const void* src, u32 n) {
    u8* d = guestBuf(p, n, true);
    if (!d) return false;
    std::memcpy(d, src, n);
    return true;
}
bool putZ(FarPtr p, std::string_view s, size_t cap) {
    if (s.size() >= cap) s = s.substr(0, cap - 1);
    std::string z(s);
    return put(p, z.c_str(), u32(z.size() + 1));
}
int driveArg(u8 d) { Task* t = sched::cur(); return d ? d - 1 : t->curDrive; }

struct tm now(int* hundredths = nullptr) {
    timespec ts = guestclock::now();
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    if (hundredths) *hundredths = int(ts.tv_nsec / 10000000);
    return tm;
}

FarPtr dta(Task& t) { return t.dta ? t.dta : FarPtr(t.psp, 0x80); }

void saveFind(u8* d, const FindState& s) {
    d[0] = s.attr;
    std::memcpy(d + 1, s.tmpl, 11);
    std::memcpy(d + 12, &s.dirId, 2);
    std::memcpy(d + 14, &s.snapshot, 2);
    std::memcpy(d + 16, &s.index, 2);
    d[18] = 'M'; d[19] = 'W'; d[20] = '3';
}
bool loadFind(const u8* d, FindState& s) {
    if (d[18] != 'M' || d[19] != 'W' || d[20] != '3') return false;
    s.attr = d[0];
    std::memcpy(s.tmpl, d + 1, 11);
    std::memcpy(&s.dirId, d + 12, 2);
    std::memcpy(&s.snapshot, d + 14, 2);
    std::memcpy(&s.index, d + 16, 2);
    return true;
}
bool find(Cpu& c, bool first) {
    Task& t = *sched::cur();
    u8* d = guestBuf(dta(t), 43, true);
    if (!d) return bad(c, kNoMoreFiles);
    FindState st;
    FindData fd;
    if (first) {
        std::string p;
        if (!path(FarPtr(c.ds(), c.dx()), p) || !findFirst(p, c.cl() & u8(~kLinks), st, fd)) return bad(c, lastError());
    } else if (!loadFind(d, st) || !findNext(st, fd)) {
        return bad(c, kNoMoreFiles);
    }
    std::memset(d, 0, 43);
    saveFind(d, st);
    d[21] = fd.info.attr;
    std::memcpy(d + 22, &fd.info.time, 2);
    std::memcpy(d + 24, &fd.info.date, 2);
    std::memcpy(d + 26, &fd.info.size, 4);
    std::string oem = text::ansiToOem(fd.name);
    std::memcpy(d + 30, oem.data(), std::min<size_t>(oem.size(), 12));
    c.ax(0);
    return good(c);
}

// --- file control blocks: only what programs still use, searching (volume labels) and deleting
struct Fcb { bool ok = false, extended = false; u8 attr = 0; u8* p = nullptr; int drive = 2; char tmpl[11] = {}; };
Fcb readFcb(FarPtr at) {
    Fcb f;
    u8* p = guestBuf(at, 44, true);
    if (!p) return f;
    if (p[0] == 0xFF) { f.extended = true; f.attr = p[6]; p += 7; }
    f.p = p;
    f.drive = driveArg(p[0]);
    for (int i = 0; i < 11; i++) f.tmpl[i] = char(text::upper(u8(text::oemToAnsi(std::string(1, char(p[1 + i])))[0])));
    f.ok = vfs::driveMounted(f.drive);
    return f;
}
std::string cwdOf(int drive) {
    Task* t = sched::cur();
    return std::string(1, char('A' + drive)) + ":\\" + (t ? t->curDir[drive] : std::string());
}
bool fcbSearch(Cpu& c, bool first) {
    static std::unordered_map<u32, FindState> states;
    FarPtr at(c.ds(), c.dx());
    Fcb f = readFcb(at);
    Task& t = *sched::cur();
    u8* out = f.ok ? guestBuf(dta(t), f.extended ? 40 : 33, true) : nullptr;
    c.al(0xFF);
    if (!out) { fail(kNoMoreFiles); return true; }
    FindData fd;
    FindState st;
    if (first) {
        bool label = f.extended && (f.attr & 0x3F) == kLabel;
        std::string dir = cwdOf(f.drive);
        if (dir.back() != '\\') dir += '\\';
        if (!findFirst(label ? dir.substr(0, 3) + "*.*" : dir + "*.*", f.attr & u8(~kLinks), st, fd)) return true;
        std::memcpy(st.tmpl, f.tmpl, 11);
        while (!matchTemplate(st.tmpl, fd.name)) if (!findNext(st, fd)) return true;
    } else {
        auto it = states.find(at.v);
        if (it == states.end() || !findNext(st = it->second, fd)) return true;
    }
    if (states.size() > 32) states.clear();
    states[at.v] = st;
    if (f.extended) { std::memset(out, 0, 7); out[0] = 0xFF; out[6] = f.attr; out += 7; }
    std::memset(out, 0, 33);
    out[0] = u8(f.drive + 1);
    std::memset(out + 1, ' ', 11);
    std::string oem = text::ansiToOem(fd.name);
    size_t dot = oem[0] == '.' ? std::string::npos : oem.find('.');
    std::memcpy(out + 1, oem.data(), std::min<size_t>(std::min(dot, oem.size()), 8));
    if (dot != std::string::npos) std::memcpy(out + 9, oem.data() + dot + 1, std::min<size_t>(oem.size() - dot - 1, 3));
    out[12] = fd.info.attr;
    std::memcpy(out + 23, &fd.info.time, 2);
    std::memcpy(out + 25, &fd.info.date, 2);
    std::memcpy(out + 29, &fd.info.size, 4);
    c.al(0);
    return true;
}
bool fcbDelete(Cpu& c) {
    Fcb f = readFcb(FarPtr(c.ds(), c.dx()));
    c.al(0xFF);
    if (!f.ok) return true;
    std::string dir = cwdOf(f.drive);
    if (dir.back() != '\\') dir += '\\';
    FindState st;
    FindData fd;
    for (bool more = findFirst(dir + "*.*", 0, st, fd); more; more = findNext(st, fd))
        if (matchTemplate(f.tmpl, fd.name) && remove(dir + fd.name)) c.al(0);
    return true;
}
bool parseName(Cpu& c) {           // AH=29h
    u8 mode = c.al();
    u16 si = c.si();
    u8* f = guestBuf(FarPtr(c.es(), c.di()), 37, true);
    if (!f || !mem::valid(FarPtr(c.ds(), si))) { c.al(0xFF); return true; }
    std::string s = mem::str(FarPtr(c.ds(), si), 128);
    auto sep = [](char ch) { return ch && std::strchr(":.;,=+\t ", ch); };
    auto term = [&](char ch) { return !ch || sep(ch) || u8(ch) < ' ' || std::strchr("/\"[]<>|\\", ch); };
    size_t i = 0;
    if (mode & 1) while (i < s.size() && sep(s[i])) i++;
    else while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    bool wild = false, badDrive = false;
    if (i + 1 < s.size() && s[i + 1] == ':') {
        int d = text::upper(u8(s[i])) - 'A';
        f[0] = u8(d + 1);
        badDrive = !vfs::driveMounted(d);
        i += 2;
    } else if (!(mode & 2)) f[0] = 0;
    auto field = [&](u8* dst, int len, bool keep) {
        int n = 0;
        if (i < s.size() && !term(s[i])) {
            std::memset(dst, ' ', size_t(len));
            for (; i < s.size() && !term(s[i]); i++) {
                if (s[i] == '*') { while (n < len) dst[n++] = '?'; wild = true; continue; }
                if (s[i] == '?') wild = true;
                if (n < len) dst[n++] = text::upper(u8(s[i]));
            }
        } else if (!keep) std::memset(dst, ' ', size_t(len));
    };
    field(f + 1, 8, mode & 4);
    if (i < s.size() && s[i] == '.') { i++; field(f + 9, 3, false); }
    else if (!(mode & 8)) std::memset(f + 9, ' ', 3);
    std::memset(f + 12, 0, 4);
    c.si(u16(si + i));
    c.al(badDrive ? 0xFF : wild ? 1 : 0);
    return true;
}

// --- country information
void countryBlock(u8 out[34]) {
    Country k = country();
    std::memset(out, 0, 34);
    auto str = [&](int at, const std::string& s, size_t cap) { std::string o = text::ansiToOem(s); std::memcpy(out + at, o.data(), std::min(o.size(), cap)); };
    std::memcpy(out, &k.dateFormat, 2);
    str(2, k.currency == "\x80" ? "EUR" : k.currency, 4);
    str(7, k.thousand, 1);
    str(9, k.decimal, 1);
    str(11, k.dateSep, 1);
    str(13, k.timeSep, 1);
    out[15] = k.currencyFormat;
    out[16] = k.currencyDigits;
    out[17] = k.timeFormat;
    FarPtr caseMap = chainEntry(0xFE);       // far routine; callers only store it
    std::memcpy(out + 18, &caseMap.v, 4);
    str(22, k.list, 1);
}
bool countryInfo(Cpu& c) {                   // AH=65h
    FarPtr out(c.es(), c.di());
    u8 buf[48] = {};
    auto table = [&](u8 id, u16 off) {
        if (c.cx() < 5) return bad(c, kBadFunction);
        buf[0] = id;
        FarPtr t = data(off);
        std::memcpy(buf + 1, &t.v, 4);
        if (!put(out, buf, 5)) return bad(c, kAccessDenied);
        c.cx(5);
        return good(c);
    };
    switch (c.al()) {
        case 1: {
            Country k = country();
            u16 size = 38;
            buf[0] = 1;
            std::memcpy(buf + 1, &size, 2);
            std::memcpy(buf + 3, &k.code, 2);
            std::memcpy(buf + 5, &k.codePage, 2);
            countryBlock(buf + 7);
            u16 n = std::min<u16>(c.cx(), 41);
            if (n < 5) return bad(c, kBadFunction);
            if (!put(out, buf, n)) return bad(c, kAccessDenied);
            c.cx(n);
            return good(c);
        }
        case 2: return table(2, kUpper);
        case 4: return table(4, kUpper);
        case 5: return table(5, kFileChars);
        case 6: return table(6, kCollate);
        case 7: return table(7, kDbcs);
        case 0x20: case 0xA0: {
            u8 ch = c.dl();
            u8 up = ch < 128 ? text::upper(ch) : mem::rd8(data(u16(kUpper + 2 + ch - 128)));
            c.set16(R_DX, u16((c.dx() & 0xFF00) | up));
            return good(c);
        }
        case 0x21: case 0x22: case 0xA1: case 0xA2: {
            FarPtr s(c.ds(), c.dx());
            u32 n = c.al() & 1 ? c.cx() : mem::valid(s) ? u32(mem::str(s).size()) : 0;
            u8* p = guestBuf(s, n, true);
            if (!p) return bad(c, kAccessDenied);
            for (u32 i = 0; i < n; i++) p[i] = p[i] < 128 ? text::upper(p[i]) : mem::rd8(data(u16(kUpper + 2 + p[i] - 128)));
            return good(c);
        }
        case 0x23: {
            u8 ch = text::upper(c.dl());
            c.ax(ch == 'Y' ? 1 : ch == 'N' ? 0 : 2);
            return good(c);
        }
        default: return bad(c, kBadFunction);
    }
}

bool ioctl(Cpu& c) {               // AH=44h
    int fh = c.bx();
    auto drive = [&] { return driveArg(c.bl()); };
    switch (c.al()) {
        case 0x00:
            if (!handleOk(fh)) return bad(c, kBadHandle);
            c.dx(deviceInfo(fh));
            c.ax(c.dx());
            return good(c);
        case 0x01: return handleOk(fh) ? good(c) : bad(c, kBadHandle);
        case 0x06:
            if (!handleOk(fh)) return bad(c, kBadHandle);
            c.al(!(deviceInfo(fh) & 0x80) && atEof(fh) ? 0 : deviceInfo(fh) & 1 ? 0 : 0xFF);
            return good(c);
        case 0x07:
            if (!handleOk(fh)) return bad(c, kBadHandle);
            c.al(0xFF);
            return good(c);
        case 0x08:
            if (!vfs::driveMounted(drive())) return bad(c, kBadDrive);
            c.ax(1);               // fixed medium
            return good(c);
        case 0x09:
            if (!vfs::driveMounted(drive())) return bad(c, kBadDrive);
            c.dx(0);
            return good(c);
        case 0x0A:
            if (!handleOk(fh)) return bad(c, kBadHandle);
            c.dx(deviceInfo(fh) & 0x7FFF);
            return good(c);
        case 0x0B: return good(c);
        case 0x0D: {
            int d = drive();
            if (!vfs::driveMounted(d)) return bad(c, kBadDrive);
            FarPtr out(c.ds(), c.dx());
            if ((c.cx() & 0xFF) == 0x60) {
                u8 p[38] = {};
                p[1] = 5; p[2] = 1;                                  // hard disk, not removable
                DiskSpace ds;
                diskSpace(d, ds);
                auto w = [&](int at, u32 v, int n) { std::memcpy(p + at, &v, size_t(n)); };
                w(4, 1024, 2);
                w(7, 512, 2); w(9, ds.secPerCluster, 1); w(10, 1, 2); w(12, 2, 1); w(13, 512, 2);
                w(17, 0xF8, 1); w(18, 256, 2); w(20, 63, 2); w(22, 64, 2); w(24, 63, 4);
                w(28, u32(ds.clusters) * ds.secPerCluster, 4);
                return put(out, p, sizeof p) ? good(c) : bad(c, kAccessDenied);
            }
            if ((c.cx() & 0xFF) == 0x66) {
                u8 p[25] = {};
                u32 serial = volumeSerial(d);
                std::memcpy(p + 2, &serial, 4);
                std::memset(p + 6, ' ', 11);
                std::string label = volumeLabel(d);
                std::memcpy(p + 6, label.data(), std::min<size_t>(label.size(), 11));
                std::memcpy(p + 17, "FAT16   ", 8);
                return put(out, p, sizeof p) ? good(c) : bad(c, kAccessDenied);
            }
            return bad(c, kBadFunction);
        }
        case 0x0E: case 0x0F:
            if (!vfs::driveMounted(drive())) return bad(c, kBadDrive);
            c.al(0);
            return good(c);
        default: return bad(c, kBadFunction);
    }
}

bool extendedOpen(Cpu& c) {        // AH=6Ch
    std::string p;
    if (!path(FarPtr(c.ds(), c.si()), p)) return bad(c, lastError());
    u16 action = c.dx();
    int fh;
    u16 done;
    if (exists(p) || !vfs::deviceName(p).empty()) {
        switch (action & 15) {
            case 1: fh = openEx(p, u8(c.bx())); done = 1; break;
            case 2: fh = createEx(p, c.cx(), false); done = 3; break;
            default: return bad(c, kFileExists);
        }
    } else {
        if (!(action & 0x10)) return bad(c, kFileNotFound);
        fh = createEx(p, c.cx(), true);
        done = 2;
    }
    if (fh < 0) return bad(c, lastError());
    c.ax(u16(fh));
    c.cx(done);
    return good(c);
}

bool exec(Cpu& c) {                // AH=4Bh
    if (c.al() != 0) return bad(c, kBadFunction);
    std::string p, tail;
    if (!path(FarPtr(c.ds(), c.dx()), p)) return bad(c, lastError());
    FarPtr block(c.es(), c.bx());
    if (mem::valid(block, 6)) {
        FarPtr cmd = mem::rdFar(block + 2);
        if (mem::valid(cmd, 1)) {
            u8 n = mem::rd8(cmd);
            if (const u8* s = guestBuf(cmd + 1, n, false)) tail.assign(reinterpret_cast<const char*>(s), n);
            tail = tail.substr(0, tail.find('\r'));
        }
    }
    while (!tail.empty() && tail[0] == ' ') tail.erase(0, 1);
    u16 r = kernel::winExec(vfs::fullPath(p), text::oemToAnsi(tail), 1);
    if (r < 32) return bad(c, r ? r : u16(kNoMemory));
    c.ax(r);
    return good(c);
}

bool memory(Cpu& c) {              // AH=48h..4Ah on the global heap
    constexpr u16 kZeroInit = 0x40;
    if (c.ah() == 0x48) {
        u32 size = u32(c.bx()) * 16;
        u16 h = c.bx() == 0xFFFF ? 0 : kernel::globalAlloc(kZeroInit, size);
        if (!h) {
            c.bx(u16(std::min<u32>(mem::linearLargestFree() / 16, 0xFFFE)));
            return bad(c, kNoMemory);
        }
        c.ax(kernel::globalLock(h).sel());
        return good(c);
    }
    Task& t = *sched::cur();
    u16 h = kernel::globalHandle(c.es());
    if (c.es() == t.psp || c.es() == t.hInst) return good(c);      // run-time start-up trimming its own block
    if (!h) return bad(c, kBadBlock);
    if (c.ah() == 0x49) return kernel::globalFree(h) == 0 ? good(c) : bad(c, kBadBlock);
    if (!kernel::globalReAlloc(h, u32(c.bx()) * 16, kZeroInit)) {
        c.bx(u16(std::min<u32>(mem::linearLargestFree() / 16, 0xFFFE)));
        return bad(c, kNoMemory);
    }
    c.refreshSegs();
    return good(c);
}

bool extendedError(Cpu& c) {       // AH=59h
    u16 e = lastError();
    u8 cls = 13, action = 4, locus = 1;     // unknown class, abort, unknown place
    switch (e) {
        case kNone: cls = 0; action = 0; locus = 0; break;
        case kFileNotFound: case kPathNotFound: case kNoMoreFiles: cls = 8; action = 3; locus = 2; break;
        case kTooManyOpen: case kNoMemory: cls = 1; action = 4; locus = 1; break;
        case kAccessDenied: cls = 3; action = 3; locus = 2; break;
        case kBadHandle: cls = 7; action = 4; locus = 1; break;
        case kBadDrive: cls = 8; action = 3; locus = 2; break;
        case kShareViolation: case kLockViolation: cls = 10; action = 2; locus = 2; break;
        case kFileExists: cls = 12; action = 3; locus = 2; break;
        default: break;
    }
    c.ax(e);
    c.bx(u16(cls << 8 | action));
    c.cx(u16(locus << 8 | (c.cx() & 0xFF)));
    return good(c);
}

void conOut(const std::string& s) { vfs::write(1, s.data(), u32(s.size())); }

// ---- INT 31h (DPMI) ------------------------------------------------------------------------------
bool dpmiFail(Cpu& c, u16 e) { c.ax(e); c.cf = true; return true; }
bool usable(u16 sel) { return (sel >> 3) >= 0x20 && (mem::desc(sel).flags || mem::desc(sel).owner) && !(mem::desc(sel).flags & mem::kHost); }
bool inArena(u64 base, u64 limit) { return base + limit < mem::kArenaSize; }

u8 accessByte(const mem::Descriptor& d) {
    u8 a = 0x72;                              // DPL 3, data, writable
    if (!(d.flags & mem::kWritable)) a &= ~2;
    if (d.flags & mem::kCode) a = 0x7A;       // code, readable
    return u8(a | (d.flags & mem::kPresent ? 0x80 : 0));
}
u8 flagsFromAccess(u8 a, u8 ext) {
    u8 f = 0;
    if (a & 0x80) f |= mem::kPresent;
    if (a & 0x08) f |= mem::kCode;
    else if (a & 0x02) f |= mem::kWritable;
    if (ext & 0x40) f |= mem::kBig;
    return f;
}

// Frees the selectors of a block from DPMI function 0100h, beginning with that of its from-th 64K. Their number comes
// from the size in our own list: a program can give a selector any limit.
void freeDosSelectors(u16 first, u32 base, u32 size, u32 from) {
    for (u32 i = from, n = std::max<u32>((size + 0xFFFF) >> 16, 1); i < n && (first >> 3) + i < 8192; i++) {
        const u16 s = u16(first + i * mem::kSelInc);
        if (usable(s) && !mem::desc(s).owner && mem::desc(s).base == base + (i << 16)) mem::freeSelectors(s, 1);
    }
}

std::set<u32> g_dpmiBlocks;                   // from function 0501h; everything else in the arena is not a program's to free

struct RealRegs { u32 edi, esi, ebp, res, ebx, edx, ecx, eax; u16 flags, es, ds, fs, gs, ip, cs, sp, ss; };
static_assert(sizeof(RealRegs) == 52);
constexpr u32 kRealRegsSize = 50;

bool simulateRealInt(Cpu& c) {
    FarPtr at(c.es(), c.di());
    u8* p = guestBuf(at, kRealRegsSize, true);
    u8 n = c.bl();
    auto it = g_native.find(n);
    if (!p) return dpmiFail(c, 0x8021);
    RealRegs r = {};
    std::memcpy(&r, p, kRealRegsSize);
    // There is no DPMI in real mode. A register structure that asks for this function again would never end.
    if (it == g_native.end() || n == 0x31) { r.flags |= 1; std::memcpy(p, &r, kRealRegsSize); return good(c); }
    u32 gpr[8];
    u16 sel[6];
    std::memcpy(gpr, c.gpr, sizeof gpr);
    std::memcpy(sel, c.sel, sizeof sel);
    u16 ds = segmentSelector(r.ds), es = segmentSelector(r.es);
    c.gpr[R_AX] = r.eax; c.gpr[R_BX] = r.ebx; c.gpr[R_CX] = r.ecx; c.gpr[R_DX] = r.edx;
    c.gpr[R_SI] = r.esi; c.gpr[R_DI] = r.edi;
    c.loadSeg(S_DS, ds);
    c.loadSeg(S_ES, es);
    c.cf = r.flags & 1;
    it->second(c);
    r.eax = c.gpr[R_AX]; r.ebx = c.gpr[R_BX]; r.ecx = c.gpr[R_CX]; r.edx = c.gpr[R_DX];
    r.esi = c.gpr[R_SI]; r.edi = c.gpr[R_DI];
    r.flags = u16(c.flags());
    if (c.es() != es) r.es = u16(mem::desc(c.es()).base >> 4);
    std::memcpy(c.gpr, gpr, sizeof gpr);
    std::memcpy(c.sel, sel, sizeof sel);
    c.refreshSegs();
    if (u8* q = guestBuf(at, kRealRegsSize, true)) std::memcpy(q, &r, kRealRegsSize);
    return good(c);
}

bool int31(Cpu& c) {
    u16 bx = c.bx();
    switch (c.ax()) {
        case 0x0000: {
            u16 s = c.cx() ? mem::allocSelectors(c.cx()) : 0;
            if (!s) return dpmiFail(c, 0x8011);
            c.ax(s);
            return good(c);
        }
        case 0x0001:
            if (!usable(bx) || mem::desc(bx).owner) return dpmiFail(c, 0x8022);      // those of the global heap go with their block
            mem::freeSelectors(bx, 1);
            c.refreshSegs();
            return good(c);
        case 0x0002: {
            u16 s = segmentSelector(bx);
            if (!s) return dpmiFail(c, 0x8011);
            c.ax(s);
            return good(c);
        }
        case 0x0003: c.ax(mem::kSelInc); return good(c);
        case 0x0004: case 0x0005: return good(c);
        case 0x0006: {
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            u32 b = mem::desc(bx).base;
            c.cx(hi16(b));
            c.dx(lo16(b));
            return good(c);
        }
        case 0x0007: {
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            const mem::Descriptor d = mem::desc(bx);
            u32 b = make32(c.dx(), c.cx());
            if (b >= mem::kArenaSize) return dpmiFail(c, 0x8025);
            mem::setDescriptor(bx, b, d.limit, d.flags, d.owner);
            c.refreshSegs();
            return good(c);
        }
        case 0x0008: {
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            u32 l = make32(c.dx(), c.cx());
            const mem::Descriptor d = mem::desc(bx);
            if (!inArena(d.base, l)) return dpmiFail(c, 0x8021);
            mem::setDescriptor(bx, d.base, l, d.flags, d.owner);
            c.refreshSegs();
            return good(c);
        }
        case 0x0009: {
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            const mem::Descriptor d = mem::desc(bx);
            mem::setDescriptor(bx, d.base, d.limit, flagsFromAccess(c.cl(), c.ch()), d.owner);
            c.refreshSegs();
            return good(c);
        }
        case 0x000A: {
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            u16 s = mem::allocSelectors(1);
            if (!s) return dpmiFail(c, 0x8011);
            mem::setDescriptor(s, mem::desc(bx).base, mem::desc(bx).limit, mem::kPresent | mem::kWritable, 0);
            c.ax(s);
            return good(c);
        }
        case 0x000B: {
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            const mem::Descriptor& d = mem::desc(bx);
            bool pages = d.limit > 0xFFFFF;
            u32 lim = pages ? d.limit >> 12 : d.limit;
            u8 raw[8] = {u8(lim), u8(lim >> 8), u8(d.base), u8(d.base >> 8), u8(d.base >> 16), accessByte(d),
                         u8((lim >> 16 & 15) | (d.flags & mem::kBig ? 0x40 : 0) | (pages ? 0x80 : 0)), u8(d.base >> 24)};
            return put(FarPtr(c.es(), c.di()), raw, 8) ? good(c) : dpmiFail(c, 0x8021);
        }
        case 0x000C: {
            const u8* r = guestBuf(FarPtr(c.es(), c.di()), 8, false);
            if (!usable(bx)) return dpmiFail(c, 0x8022);
            if (!r) return dpmiFail(c, 0x8021);
            u32 base = r[2] | u32(r[3]) << 8 | u32(r[4]) << 16 | u32(r[7]) << 24;
            u32 lim = r[0] | u32(r[1]) << 8 | u32(r[6] & 15) << 16;
            if (r[6] & 0x80) lim = lim << 12 | 0xFFF;
            if (!inArena(base, lim)) return dpmiFail(c, 0x8025);
            mem::setDescriptor(bx, base, lim, flagsFromAccess(r[5], r[6]), mem::desc(bx).owner);
            c.refreshSegs();
            return good(c);
        }
        case 0x000D:
            if ((bx >> 3) < 0x10 || mem::desc(bx).flags || mem::desc(bx).owner) return dpmiFail(c, 0x8022);
            mem::setDescriptor(bx, 0, 0, mem::kPresent | mem::kWritable, 0);
            return good(c);
        case 0x0100: {
            u32 size = u32(bx) * 16;
            u32 b = size ? dosMemAlloc(size) : 0;
            u16 s = b ? mem::allocSelectors(int((size + 0xFFFF) >> 16)) : 0;
            if (!s) {
                if (b) dosMemFree(b);
                c.bx(u16(dosMemLargest() / 16));
                return dpmiFail(c, 8);
            }
            for (u32 off = 0, i = 0; off < size; off += 0x10000, i++)
                mem::setDescriptor(u16(s + i * mem::kSelInc), b + off, i ? std::min<u32>(size - off, 0x10000) - 1 : size - 1, mem::kPresent | mem::kWritable, 0);
            c.ax(u16(b >> 4));
            c.dx(s);
            return good(c);
        }
        case 0x0101: {
            u16 s = c.dx();
            u32 b = usable(s) ? mem::desc(s).base : 0;
            auto it = g_convUsed.find(b);
            if (it == g_convUsed.end()) return dpmiFail(c, 9);
            if (mem::desc(s).owner) return kernel::globalFree(s) == 0 ? good(c) : dpmiFail(c, 9);     // from GlobalDosAlloc
            freeDosSelectors(s, b, it->second, 0);
            dosMemFree(b);
            c.refreshSegs();
            return good(c);
        }
        case 0x0102: {
            u16 s = c.dx();
            u32 b = usable(s) ? mem::desc(s).base : 0;
            auto it = g_convUsed.find(b);
            if (it == g_convUsed.end()) return dpmiFail(c, 9);
            u32 want = std::max<u32>(u32(bx) * 16, 16);
            auto next = std::next(it);
            u32 room = (next == g_convUsed.end() ? g_convBase + g_convSize : next->first) - b;
            if (want > room || want > 0x10000) { c.bx(u16(room / 16)); return dpmiFail(c, 8); }
            freeDosSelectors(s, b, it->second, 1);
            it->second = want;
            const mem::Descriptor d = mem::desc(s);
            mem::setDescriptor(s, b, want - 1, d.flags, d.owner);
            c.refreshSegs();
            return good(c);
        }
        case 0x0200: case 0x0204: { FarPtr v = getVector(c.bl()); c.cx(v.sel()); c.dx(v.off()); return good(c); }
        case 0x0201: case 0x0205: setVector(c.bl(), FarPtr(c.cx(), c.dx())); return good(c);
        case 0x0202: {
            if (c.bl() > 31) return dpmiFail(c, 0x8021);
            FarPtr p = g_exc[c.bl()].proc;
            c.cx(p.sel());
            c.dx(p.off());
            return good(c);
        }
        case 0x0203:
            if (c.bl() > 31) return dpmiFail(c, 0x8021);
            g_exc[c.bl()] = {FarPtr(c.cx(), c.dx()), sched::cur()};
            return good(c);
        case 0x0300: return simulateRealInt(c);
        case 0x0301: case 0x0302: return dpmiFail(c, 0x8001);     // there is no real mode code to run
        case 0x0303: return dpmiFail(c, 0x8015);
        case 0x0304: return good(c);
        case 0x0305: { FarPtr e = chainEntry(0xFE); c.ax(0); c.bx(0); c.cx(0); c.loadSeg(S_ES, e.sel()); c.di(e.off()); return good(c); }
        case 0x0400:
            c.ax(kDpmiVersion);
            c.bx(5);                       // 386 host, no virtual memory restrictions
            c.cx(4);                       // 486
            c.dx(0x0870);
            return good(c);
        case 0x0500: {
            u32 info[12];
            std::fill(std::begin(info), std::end(info), 0xFFFFFFFFu);
            u32 pages = mem::linearFreeBytes() / 4096;
            info[0] = mem::linearLargestFree();
            info[1] = info[2] = info[5] = pages;
            info[3] = info[6] = mem::kArenaSize / 4096;
            info[4] = info[7] = pages;
            info[8] = 0;
            return put(FarPtr(c.es(), c.di()), info, sizeof info) ? good(c) : dpmiFail(c, 0x8021);
        }
        case 0x0501: {
            u32 size = make32(c.cx(), bx), b = size && size < mem::kArenaSize ? mem::linearAlloc(size) : 0;
            if (!b) return dpmiFail(c, 0x8013);
            g_dpmiBlocks.insert(b);
            c.bx(hi16(b)); c.cx(lo16(b));
            c.si(hi16(b)); c.di(lo16(b));
            return good(c);
        }
        case 0x0502: {
            u32 b = make32(c.di(), c.si());
            if (!g_dpmiBlocks.erase(b)) return dpmiFail(c, 0x8023);
            mem::linearFree(b);
            return good(c);
        }
        case 0x0503: {
            u32 b = make32(c.di(), c.si()), size = make32(c.cx(), bx), have = mem::linearSize(b);
            if (!g_dpmiBlocks.count(b)) return dpmiFail(c, 0x8023);
            if (size > have) {
                u32 n = size < mem::kArenaSize ? mem::linearAlloc(size) : 0;
                if (!n) return dpmiFail(c, 0x8013);
                std::memcpy(mem::g_arena + n, mem::g_arena + b, have);
                mem::linearFree(b);
                g_dpmiBlocks.erase(b);
                g_dpmiBlocks.insert(b = n);
            }
            c.bx(hi16(b)); c.cx(lo16(b));
            c.si(hi16(b)); c.di(lo16(b));
            return good(c);
        }
        case 0x0600: case 0x0601: case 0x0602: case 0x0603: case 0x0701: case 0x0702: case 0x0703: return good(c);
        case 0x0604: c.bx(0); c.cx(4096); return good(c);
        case 0x0800: return dpmiFail(c, 0x8001);
        case 0x0900: case 0x0901: case 0x0902: {
            u8 old = c.iflag;
            if (c.al() != 2) c.iflag = c.al() == 1;
            c.al(old);
            return good(c);
        }
        case 0x0A00: return dpmiFail(c, 0x8001);
        case 0x0E00: c.ax(0x45); return good(c);                 // 80487, real coprocessor, in use
        case 0x0E01: return good(c);
        default:
            LOG("int", "INT 31h AX=%04X not supported", c.ax());
            return dpmiFail(c, 0x8001);
    }
}

// ---- INT 2Fh -------------------------------------------------------------------------------------
bool int2F(Cpu& c) {
    switch (c.ax()) {
        case 0x1600: c.ax(0x0A03); return true;                    // AL = 3, AH = 10: enhanced mode 3.10
        case 0x160A: c.ax(0); c.bx(0x030A); c.cx(3); return true;
        case 0x1605: case 0x1606: case 0x1607: case 0x1608: case 0x1609: return true;
        case 0x1680: sched::yield(); c.al(0); return true;
        case 0x1681: case 0x1682: case 0x1689: return true;
        case 0x1683: c.bx(1); return true;                         // the system VM
        case 0x1684: c.loadSeg(S_ES, 0); c.di(0); return true;     // no virtual device API
        case 0x1685: c.ax(1); c.cf = true; return true;
        case 0x1686: c.ax(0); return true;                         // running in protected mode
        case 0x1687: {
            FarPtr e = chainEntry(0xFE);
            c.ax(0);
            c.bx(1);
            c.cx(u16((c.cx() & 0xFF00) | 4));
            c.dx(kDpmiVersion);
            c.si(0);
            c.loadSeg(S_ES, e.sel());
            c.di(e.off());
            return true;
        }
        case 0x168A: return true;                                  // AL unchanged: no vendor extensions
        case 0x1000: c.al(0xFF); return true;                      // SHARE is loaded
        case 0x1100: c.al(0); return true;
        case 0x1500: c.bx(0); return true;                         // no CD-ROM extensions
        case 0x150B: c.bx(0); return true;
        case 0x1A00: c.al(0); return true;
        case 0x4001: case 0x4002: c.al(0); return true;
        case 0x4300: c.al(0); return true;                         // no XMS driver
        case 0x4A01: case 0x4A02: c.bx(0); c.di(0xFFFF); return true;
        default: return true;
    }
}

// ---- BIOS ----------------------------------------------------------------------------------------
u8 bcd(int v) { return u8(v / 10 << 4 | v % 10); }

bool int1A(Cpu& c) {
    struct tm tm = now();
    switch (c.ah()) {
        case 0: { u32 t = midnightTicks(); c.cx(hi16(t)); c.dx(lo16(t)); c.al(0); break; }
        case 2: c.cx(u16(bcd(tm.tm_hour) << 8 | bcd(tm.tm_min))); c.dx(u16(bcd(tm.tm_sec) << 8)); c.cf = false; break;
        case 4: {
            int y = tm.tm_year + 1900;
            c.cx(u16(bcd(y / 100) << 8 | bcd(y % 100)));
            c.dx(u16(bcd(tm.tm_mon + 1) << 8 | bcd(tm.tm_mday)));
            c.cf = false;
            break;
        }
        case 1: case 3: case 5: case 7: c.cf = false; break;
        default: c.cf = true;
    }
    return true;
}
bool int10(Cpu& c) {
    switch (c.ah()) {
        case 0x03: c.cx(0x0607); c.dx(0); break;
        case 0x0E: conOut(std::string(1, char(c.al()))); break;
        case 0x0F: c.ax(0x5003); c.bx(u16(c.bl())); break;         // 80 columns, mode 3, page 0
        case 0x12: if (c.bl() == 0x10) { c.bx(0x0003); c.cx(0x0009); } break;
        case 0x1A: if (c.al() == 0) { c.ax(0x001A); c.bx(0x0008); } break;   // VGA with colour monitor
        default: break;
    }
    return true;
}
bool int15(Cpu& c) {
    switch (c.ah()) {
        case 0x86: {
            auto end = sched::Clock::now() + std::chrono::microseconds(make32(c.dx(), c.cx()));
            while (sched::Clock::now() < end) sched::wait(end);
            c.cf = false;
            return true;
        }
        case 0x88: c.ax(0); c.cf = false; return true;
        case 0x4F: c.cf = true; return true;
        default: c.ah(0x86); c.cf = true; return true;
    }
}
bool int16(Cpu& c) {
    switch (c.ah()) {
        case 0x01: case 0x11: c.setFlags(c.flags() | 0x40); return true;    // no key waiting
        case 0x02: case 0x12: c.ax(u16(c.ah() << 8)); return true;
        case 0x00: case 0x10: c.ax(0); return true;
        case 0x05: c.al(1); return true;
        default: return true;
    }
}
bool netbios(Cpu& c) {
    constexpr u8 kNotInstalled = 0xFB;
    FarPtr ncb(c.es(), c.bx());
    if (u8* p = guestBuf(ncb, 64, true)) { p[1] = kNotInstalled; p[49] = kNotInstalled; }
    c.al(kNotInstalled);
    return true;
}
// INT 25h/26h return with the caller's flags still on the stack.
bool absoluteDisk(Cpu& c) {
    c.push16(u16(c.flags()));
    c.ax(0x0207);
    c.cf = true;
    return true;
}
}  // namespace

// ---- shared with other files ---------------------------------------------------------------------
u32 dosMemAlloc(u32 size) {
    size = std::max<u32>((size + 15) & ~15u, 16);
    u32 at = g_convBase;
    for (auto& [b, n] : g_convUsed) {
        if (b - at >= size) break;
        at = b + n;
    }
    if (!g_convBase || at + size > g_convBase + g_convSize) return 0;
    g_convUsed[at] = size;
    std::memset(mem::g_arena + at, 0, size);
    return at;
}
bool dosMemFree(u32 base) { return g_convUsed.erase(base) != 0; }
u32 dosMemLargest() {
    u32 at = g_convBase, best = 0;
    for (auto& [b, n] : g_convUsed) { best = std::max(best, b - at); at = b + n; }
    return g_convBase ? std::max(best, g_convBase + g_convSize - at) : 0;
}

u16 segmentSelector(u16 para) {
    static std::unordered_map<u16, u16> cache;
    auto it = cache.find(para);
    if (it != cache.end()) return it->second;
    if (para == 0 || para == 0x40) kernel::biosClockNeeded();
    if (para == 0x40 && mem::valid(FarPtr(0x40, 0))) return cache[para] = 0x40;
    u16 s = mem::allocSelectors(1);
    if (!s) return 0;
    mem::setDescriptor(s, u32(para) << 4, 0xFFFF, mem::kPresent | mem::kWritable, 0);
    return cache[para] = s;
}
void setFaultFilter(FaultFilter f) { g_filter = f; }
}  // namespace dos

namespace kernel {
using namespace dos;

bool int21(Cpu& c) {
    Task* tp = sched::cur();
    if (!tp) return false;
    Task& t = *tp;
    u8 ah = c.ah(), al = c.al();
    FarPtr dsdx(c.ds(), c.dx());
    std::string p, q;
    LOG("int21", "AX=%04X BX=%04X CX=%04X DX=%04X DS=%04X ES=%04X", c.ax(), c.bx(), c.cx(), c.dx(), c.ds(), c.es());
    switch (ah) {
        case 0x00: throw TaskExit{0};
        case 0x01: case 0x07: case 0x08: c.al(0); return true;       // there is no console keyboard
        case 0x02: case 0x04: case 0x05: conOut(std::string(1, char(c.dl()))); c.al(c.dl()); return true;
        case 0x03: c.al(0x1A); return true;
        case 0x06:
            if (c.dl() == 0xFF) { c.setFlags(c.flags() | 0x40); c.al(0); }
            else { conOut(std::string(1, char(c.dl()))); c.al(c.dl()); }
            return true;
        case 0x09:
            if (mem::valid(dsdx)) {
                u32 max = std::min<u32>(mem::desc(dsdx.sel()).limit + 1 - dsdx.off(), 0xFFFF);
                const u8* s = guestBuf(dsdx, max, false);
                const void* e = s ? std::memchr(s, '$', max) : nullptr;
                if (e) conOut(std::string(reinterpret_cast<const char*>(s), size_t(static_cast<const u8*>(e) - s)));
            }
            c.al('$');
            return true;
        case 0x0A: if (u8* b = guestBuf(dsdx, 3, true)) { b[1] = 0; b[2] = 13; } return true;
        case 0x0B: c.al(0); return true;
        case 0x0C: c.al(0); return true;
        case 0x0D: return good(c);
        case 0x0E: if (vfs::driveMounted(c.dl())) t.curDrive = c.dl(); c.al(26); return true;
        case 0x11: return fcbSearch(c, true);
        case 0x12: return fcbSearch(c, false);
        case 0x13: return fcbDelete(c);
        case 0x0F: case 0x10: case 0x14: case 0x15: case 0x16: case 0x17: case 0x21: case 0x22: case 0x23: case 0x24:
        case 0x27: case 0x28: c.al(0xFF); return true;
        case 0x19: c.al(t.curDrive); return true;
        case 0x1A: t.dta = dsdx; return true;
        case 0x1B: case 0x1C: {
            DiskSpace d;
            if (!diskSpace(ah == 0x1B ? t.curDrive : driveArg(c.dl()), d)) { c.al(0xFF); return true; }
            FarPtr m = data(kMedia);
            c.al(u8(d.secPerCluster));
            c.cx(d.bytesPerSec);
            c.dx(d.clusters);
            c.loadSeg(S_DS, m.sel());
            c.bx(m.off());
            return true;
        }
        case 0x1F: case 0x32: c.al(0xFF); return true;
        case 0x25: setVector(al, dsdx); return true;
        case 0x26: case 0x55: return true;
        case 0x29: return parseName(c);
        case 0x2A: {
            struct tm tm = now();
            c.cx(u16(tm.tm_year + 1900));
            c.dx(u16((tm.tm_mon + 1) << 8 | tm.tm_mday));
            c.al(u8(tm.tm_wday));
            return true;
        }
        case 0x2B: c.al(c.cx() >= 1980 && c.cx() <= 2099 && c.dh() >= 1 && c.dh() <= 12 && c.dl() >= 1 && c.dl() <= 31 ? 0 : 0xFF); return true;
        case 0x2C: {
            int hs = 0;
            struct tm tm = now(&hs);
            c.cx(u16(tm.tm_hour << 8 | tm.tm_min));
            c.dx(u16(std::min(tm.tm_sec, 59) << 8 | hs));
            return true;
        }
        case 0x2D: c.al(c.ch() < 24 && c.cl() < 60 && c.dh() < 60 && c.dl() < 100 ? 0 : 0xFF); return true;   // the Mac's clock is not ours to set
        case 0x2E: return true;
        case 0x2F: setBX(c, dta(t)); return true;
        case 0x30: c.ax(kDosVersion); c.bx(al == 1 ? 0 : 0xFF00); c.cx(0); return true;
        case 0x31: throw TaskExit{al};
        case 0x33:
            switch (al) {
                case 0: c.set16(R_DX, u16(c.dx() & 0xFF00)); break;
                case 5: c.set16(R_DX, u16((c.dx() & 0xFF00) | 3)); break;
                case 6: c.bx(kDosVersion); c.dx(0); break;
                default: break;
            }
            return good(c);
        case 0x34: setBX(c, data(kInDos)); return true;
        case 0x35: setBX(c, getVector(al)); return true;
        case 0x36: {
            DiskSpace d;
            if (!diskSpace(driveArg(c.dl()), d)) { c.ax(0xFFFF); return true; }
            c.ax(d.secPerCluster);
            c.bx(d.freeClusters);
            c.cx(d.bytesPerSec);
            c.dx(d.clusters);
            return true;
        }
        case 0x37: if (al == 0) c.set16(R_DX, u16((c.dx() & 0xFF00) | '/')); c.al(0); return true;
        case 0x38: {
            if (c.dx() == 0xFFFF) return good(c);
            u8 b[34];
            countryBlock(b);
            if (!put(dsdx, b, sizeof b)) return bad(c, kAccessDenied);
            c.bx(country().code);
            c.ax(c.bx());
            return good(c);
        }
        case 0x39: return result(c, path(dsdx, p) && makeDir(p));
        case 0x3A: return result(c, path(dsdx, p) && removeDir(p));
        case 0x3B: return result(c, path(dsdx, p) && changeDir(p));
        case 0x3C: case 0x5B: {
            int h = path(dsdx, p) ? createEx(p, c.cx(), ah == 0x5B) : -1;
            if (h < 0) return bad(c, lastError());
            c.ax(u16(h));
            return good(c);
        }
        case 0x3D: {
            int h = path(dsdx, p) ? openEx(p, al) : -1;
            if (h < 0) return bad(c, lastError());
            c.ax(u16(h));
            return good(c);
        }
        case 0x3E: return result(c, vfs::close(c.bx()));
        case 0x3F: case 0x40: {
            s32 n = ah == 0x3F ? readGuest(c.bx(), dsdx, c.cx()) : writeGuest(c.bx(), dsdx, c.cx());
            if (n < 0) return bad(c, lastError());
            c.ax(u16(n));
            return good(c);
        }
        case 0x41: return result(c, path(dsdx, p) && dos::remove(p));
        case 0x42: {
            if (!handleOk(c.bx())) return bad(c, kBadHandle);
            if (al > 2) return bad(c, kBadFunction);
            s32 pos = vfs::seek(c.bx(), s32(make32(c.dx(), c.cx())), al);
            if (pos < 0) return bad(c, lastError());
            c.dxax(u32(pos));
            return good(c);
        }
        case 0x43: {
            if (!path(dsdx, p)) return bad(c, lastError());
            if (al == 1) return result(c, setAttr(p, u8(c.cx())));
            if (al != 0) return bad(c, kBadFunction);
            FileInfo i;
            if (!getInfo(p, i)) return bad(c, lastError());
            c.cx(i.attr);
            c.ax(i.attr);
            return good(c);
        }
        case 0x44: return ioctl(c);
        case 0x45: {
            int h = dos::dup(c.bx());
            if (h < 0) return bad(c, lastError());
            c.ax(u16(h));
            return good(c);
        }
        case 0x46: return result(c, dupTo(c.bx(), c.cx()));
        case 0x47: {
            int d = driveArg(c.dl());
            if (!vfs::driveMounted(d)) return bad(c, kBadDrive);
            if (!putZ(FarPtr(c.ds(), c.si()), text::ansiToOem(t.curDir[d]), 67)) return bad(c, kAccessDenied);
            c.ax(0x0100);
            return good(c);
        }
        case 0x48: case 0x49: case 0x4A: return memory(c);
        case 0x4B: return exec(c);
        case 0x4C: throw TaskExit{al};
        case 0x4D: c.ax(0); return good(c);
        case 0x4E: return find(c, true);
        case 0x4F: return find(c, false);
        case 0x50: return true;                 // the PSP belongs to the task
        case 0x51: case 0x62: c.bx(t.psp); return true;
        case 0x52: setBX(c, listOfLists()); return true;
        case 0x54: c.al(0); return true;
        case 0x56: return result(c, path(dsdx, p) && path(FarPtr(c.es(), c.di()), q) && dos::rename(p, q));
        case 0x57: {
            if (al == 0) {
                u16 d = 0, tm = 0;
                if (!getTime(c.bx(), d, tm)) return bad(c, lastError());
                c.cx(tm);
                c.dx(d);
                return good(c);
            }
            if (al == 1) return result(c, setTime(c.bx(), c.dx(), c.cx()));
            return bad(c, kBadFunction);
        }
        case 0x58: if (al == 0 || al == 2) c.ax(0); return al <= 3 ? good(c) : bad(c, kBadFunction);
        case 0x59: return extendedError(c);
        case 0x5A: {
            int h = -1;
            if (!path(dsdx, p)) return bad(c, lastError());
            std::string name = createTemp(p, h);
            if (h < 0) return bad(c, lastError());
            if (!putZ(dsdx, text::ansiToOem(name), name.size() + 1)) { vfs::close(h); dos::remove(name); return bad(c, kAccessDenied); }
            c.ax(u16(h));
            return good(c);
        }
        case 0x5C: return al > 1 ? bad(c, kBadFunction) : result(c, lockRange(c.bx(), make32(c.dx(), c.cx()), make32(c.di(), c.si()), al == 0));
        case 0x5D: return al == 0x0A ? good(c) : bad(c, kBadFunction);
        case 0x5E:
            if (al != 0) return bad(c, kBadFunction);
            put(dsdx, "MACWIN3        ", 16);
            c.cx(0);
            return good(c);
        case 0x5F: return bad(c, al == 2 ? u16(kNoMoreFiles) : u16(kBadFunction));
        case 0x60: {
            if (!path(FarPtr(c.ds(), c.si()), p) || p.empty()) return bad(c, kFileNotFound);
            vfs::Resolved r = vfs::resolve(p);
            if (r.err) return bad(c, kPathNotFound);
            return putZ(FarPtr(c.es(), c.di()), text::ansiToOem(vfs::fullPath(p)), 128) ? good(c) : bad(c, kAccessDenied);
        }
        case 0x63: if (al == 0) { FarPtr d = data(kDbcs); c.loadSeg(S_DS, d.sel()); c.si(u16(d.off() + 2)); } c.al(0); return good(c);
        case 0x65: return countryInfo(c);
        case 0x66: if (al == 1) { c.bx(437); c.dx(437); } return al == 1 || al == 2 ? good(c) : bad(c, kBadFunction);
        case 0x67: return result(c, setHandleCount(std::clamp<int>(c.bx(), 1, 255)));
        case 0x68: case 0x6A: return result(c, commit(c.bx()));
        case 0x69: {
            int d = driveArg(c.bl());
            if (!vfs::driveMounted(d)) return bad(c, kBadDrive);
            if (al != 0) return bad(c, kAccessDenied);
            u8 b[25] = {};
            u32 serial = volumeSerial(d);
            std::memcpy(b + 2, &serial, 4);
            std::memset(b + 6, ' ', 11);
            std::string label = volumeLabel(d);
            std::memcpy(b + 6, label.data(), std::min<size_t>(label.size(), 11));
            std::memcpy(b + 17, "FAT16   ", 8);
            return put(dsdx, b, sizeof b) ? good(c) : bad(c, kAccessDenied);
        }
        case 0x6C: return al == 0 ? extendedOpen(c) : bad(c, kBadFunction);
        case 0x71: c.ax(0x7100); c.cf = true; return true;     // no long file name API, as on Windows 3.1
        default:
            LOG("int", "INT 21h AH=%02X not supported", ah);
            return bad(c, kBadFunction);
    }
}

void dosInit() {
    reserveConventional();
    // GUI processes start with a limit of 256 descriptors, less than one program may ask for.
    rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < 4096) {
        rl.rlim_cur = std::min<rlim_t>(4096, rl.rlim_max);
        setrlimit(RLIMIT_NOFILE, &rl);
    }
    installTaskCleanup();
    sched::onTaskExit([](Task& t) {
        for (Vector& v : g_vec) if (v.owner == &t) { v.guest = {}; v.owner = nullptr; }
        std::erase_if(g_taskVec, [&](const auto& v) { return v.first.first == &t; });
        for (ExcHandler& e : g_exc) if (e.owner == &t) e = {};
    });
    g_prevHook = g_cpuFaultHook;
    g_cpuFaultHook = onFault;

    install(0x10, int10);
    install(0x11, [](Cpu& c) { c.ax(0x4463); return true; });  // FPU, colour text, 2 serial, 1 parallel
    install(0x12, [](Cpu& c) { c.ax(640); return true; });
    install(0x13, [](Cpu& c) { c.ah(1); c.cf = true; return true; });
    install(0x14, [](Cpu& c) { c.ax(0x8000); return true; });
    install(0x15, int15);
    install(0x16, int16);
    install(0x17, [](Cpu& c) { c.ah(0x30); return true; });        // no printer port: time-out, not selected
    install(0x1A, int1A);
    install(0x20, [](Cpu&) -> bool { throw TaskExit{0}; });
    install(0x21, int21);
    install(0x25, absoluteDisk);
    install(0x26, absoluteDisk);
    install(0x28, [](Cpu&) { sched::yield(); return true; });
    install(0x2A, [](Cpu& c) { c.ah(0); return true; });
    install(0x2F, int2F);
    install(0x31, int31);
    install(0x33, [](Cpu& c) { c.ax(0); c.bx(0); return true; });  // no DOS mouse driver
    install(0x41, [](Cpu&) { return true; });                      // no kernel debugger
    install(0x4B, [](Cpu& c) { c.cf = true; c.ax(0x000F); return true; });
    install(0x5C, netbios);
    install(0x67, [](Cpu& c) { c.ah(0x84); return true; });        // no EMS
}
}  // namespace kernel
