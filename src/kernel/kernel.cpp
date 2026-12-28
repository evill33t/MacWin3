// KERNEL module: registration and the functions that belong to no other file (strings, version and
// configuration queries, debugging aids, and harmless versions of undocumented internals).
#include "kernel/kernel_internal.h"

using namespace win16;

namespace kernel {
bool (*g_notify)(u16 id, u32 data) = nullptr;
void notifyWords(u16 id, std::initializer_list<u16> words) {
    if (!g_notify) return;
    api::Scratch s(u32(4 + words.size() * 2));
    mem::wr32(s, u32(4 + words.size() * 2));
    u16 at = 4;
    for (u16 w : words) { mem::wr16(s.ptr(at), w); at = u16(at + 2); }
    notify(id, s.ptr().v);
}

namespace {

constexpr u16 kWinFlags = WF_PMODE | WF_CPU386 | WF_ENHANCED | WF_80x87;

// ---- strings -------------------------------------------------------------------------------------
// Length of a guest string or -1 when it is not terminated inside its segment.
int safeLen(FarPtr p) {
    if (!mem::valid(p)) return -1;
    u32 avail = std::min<u32>(mem::desc(p.sel()).limit + 1 - p.off(), 0x10000u - p.off());
    const u8* s = mem::ptr(p, avail);
    const void* e = std::memchr(s, 0, avail);
    return e ? int(static_cast<const u8*>(e) - s) : -1;
}
FarPtr copyString(FarPtr dst, FarPtr ret, FarPtr src, const char* who) {
    int n = safeLen(src);
    if (n < 0 || !mem::valid(dst, u32(n) + 1, true)) {
        // Windows traps the fault inside these functions and returns NULL.
        WARN("kernel", "%s: bad pointer (%04x:%04x <- %04x:%04x)", who, dst.sel(), dst.off(), src.sel(), src.off());
        return {};
    }
    std::memmove(mem::ptr(dst, u32(n) + 1), mem::ptr(src, u32(n) + 1), size_t(n) + 1);
    return ret;
}
FarPtr lstrcpy(FarPtr dst, FarPtr src) { return copyString(dst, dst, src, "lstrcpy"); }
FarPtr lstrcat(FarPtr dst, FarPtr src) {
    int n = safeLen(dst);
    return n < 0 ? FarPtr() : copyString(dst + n, dst, src, "lstrcat");
}
s16 lstrlen(FarPtr s) { return s16(std::max(0, safeLen(s))); }
FarPtr lstrcpyn(FarPtr dst, FarPtr src, s16 cap) {
    if (cap <= 0 || !mem::valid(src) || !mem::valid(dst, 1, true)) return {};
    std::string s = mem::str(src, size_t(cap) - 1);
    if (!mem::valid(dst, u32(s.size()) + 1, true)) return {};
    mem::putStr(dst, s, size_t(cap));
    return dst;
}
s16 lstrOriginal(FarPtr a, FarPtr b) {
    int r = mem::str(a).compare(mem::str(b));
    return s16(r < 0 ? -1 : r > 0);
}
FarPtr AnsiNext(FarPtr p) { return mem::valid(p) && mem::rd8(p) ? p + 1 : p; }
FarPtr AnsiPrev(FarPtr start, FarPtr p) { return p.sel() == start.sel() && p.off() <= start.off() ? start : p + -1; }
FarPtr mapCase(FarPtr p, u8 (*f)(u8)) {
    if (!p.sel()) return FarPtr(0, u16((p.off() & 0xFF00) | f(u8(p.off()))));
    int n = safeLen(p);
    if (n > 0 && mem::valid(p, u32(n), true)) {
        u8* s = mem::ptr(p, u32(n));
        for (int i = 0; i < n; i++) s[i] = f(s[i]);
    }
    return p;
}
FarPtr AnsiUpper(FarPtr p) { return mapCase(p, text::upper); }
FarPtr AnsiLower(FarPtr p) { return mapCase(p, text::lower); }
u16 IsDBCSLeadByte(u16) { return 0; }

void hmemcpy(FarPtr dst, FarPtr src, u32 n) {
    if (!n) return;
    if (!(mem::desc(dst.sel()).flags & mem::kWritable)) mem::fault(dst.sel(), dst.off(), "hmemcpy: destination is not writable");
    const u8* s = mem::hugePtr(src, n);
    std::memmove(mem::hugePtr(dst, n), s, n);
}

// ---- configuration -------------------------------------------------------------------------------
u32 GetVersion() { return 0x05000A03; }            // DOS 5.0, Windows 3.10
u32 GetWinFlags() { return kWinFlags; }

// ---- debugging -----------------------------------------------------------------------------------
void OutputDebugString(FarPtr p) {
    if (!mem::valid(p)) return;
    notify(NFY_OUTSTR, p.v);
    std::string s = mem::str(p);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    LOG("debug", "%s", text::toUtf8(s).c_str());
}
void DebugOutput(Cpu& c) {                         // cdecl: flags, format, ...
    FarPtr fmt = api::stackArg<FarPtr>(c, 2);
    if (!mem::valid(fmt)) return;
    LOG("debug", "%s", text::toUtf8(mem::str(fmt)).c_str());
    // The arguments follow the format on the stack, so wvsprintf can expand them for a listener.
    static FarPtr wvsprintf = api::lookup("USER", u16(421));
    if (!g_notify || !wvsprintf) return;
    const FarPtr rest(c.ss(), u16(c.sp() + 10));
    api::Scratch out(1024u);
    api::callFar(wvsprintf, api::Args().p(out).p(fmt).p(rest));
    notify(NFY_OUTSTR, out.ptr().v);
}
void LogError(u16 code, FarPtr info) {
    LOG("debug", "LogError %04x", code);
    notifyWords(NFY_LOGERROR, {code, info.off(), info.sel()});
}
void LogParamError(u16 code, FarPtr proc, FarPtr param) {
    notifyWords(NFY_LOGPARAMERROR, {code, proc.off(), proc.sel(), param.off(), param.sel()});
    LOG("debug", "LogParamError %04x in %s, parameter %08x", code, describeAddress(proc).c_str(), param.v);
}
void DiagOutput(FarPtr p) { OutputDebugString(p); }
void DebugBreak() { LOG("debug", "DebugBreak from %s", describeAddress(mem::rdFar(cpu().ssPtr())).c_str()); }

// ---- internals that programs occasionally touch; all of them can do nothing safely ------------------
FarPtr zeroBlock() {                               // 256 zero bytes, for exported variables
    static u16 sel = 0;
    if (!sel) {
        sel = globalAllocEx(GMEM_FIXED, 256, kSystemOwner, mem::kPresent | mem::kWritable);
        if (GBlock* b = blockFrom(sel)) b->pinned = true;
    }
    return FarPtr(sel, 0);
}
void nop0() {}
void nop1(u16) {}
void nopP(FarPtr) {}
void nopL(u32) {}
void nopPW(FarPtr, u16) {}
u16 zeroW(u16) { return 0; }
u16 zeroP(FarPtr) { return 0; }
u16 zeroPW(FarPtr, u16) { return 0; }
u16 zeroPPW(FarPtr, FarPtr, u16) { return 0; }
u16 zero() { return 0; }
u32 zeroL() { return 0; }
u32 zeroLW(u16) { return 0; }
u32 GetCurPID(u16, u16) { return 0; }
void EmsCopy(u16, u16, u16, u32, u32) {}
void DebugDefineSegment(FarPtr, u16, u16, u16, u16) {}
FarPtr GetLPErrMode() { return zeroBlock(); }
// "Install a hook, get the previous one" exports.
template <int N> FarPtr swapHook(FarPtr p) { static FarPtr cur; return std::exchange(cur, p); }

void registerMisc(Exports& x) {
    x.fn(3, "GETVERSION", &GetVersion);
    x.fn(77, "RESERVED1", &AnsiNext);
    x.fn(78, "RESERVED2", &AnsiPrev);
    x.fn(79, "RESERVED3", &AnsiUpper);
    x.fn(80, "RESERVED4", &AnsiLower);
    x.fn(87, "RESERVED5", &lstrOriginal);
    x.fn(88, "LSTRCPY", &lstrcpy);
    x.fn(89, "LSTRCAT", &lstrcat);
    x.fn(90, "LSTRLEN", &lstrlen);
    x.equate(113, "__AHSHIFT", 3);
    x.equate(114, "__AHINCR", mem::kSelInc);
    x.fn(115, "OUTPUTDEBUGSTRING", &OutputDebugString);
    x.fn(132, "GETWINFLAGS", &GetWinFlags);
    x.equate(178, "__WINFLAGS", kWinFlags);
    x.fn(203, "DEBUGBREAK", &DebugBreak);
    x.address(205, "CVWBREAK", api::addHostEntry([](Cpu& c) {     // entered like an interrupt handler
        u16 ip = c.pop16(), cs = c.pop16(), flags = c.pop16();
        c.setFlags(flags);
        c.loadSeg(S_CS, cs);
        c.eip = ip;
    }, "KERNEL.205 CVWBREAK"));
    x.fn(207, "ISDBCSLEADBYTE", &IsDBCSLeadByte);
    x.fn(324, "LOGERROR", &LogError);
    x.fn(325, "LOGPARAMERROR", &LogParamError);
    x.raw(328, "_DEBUGOUTPUT", 0, &DebugOutput);
    x.fn(340, "DIAGOUTPUT", &DiagOutput);
    x.fn(348, "HMEMCPY", &hmemcpy);
    x.fn(353, "LSTRCPYN", &lstrcpyn);

    x.fn(41, "ENABLEDOS", &nop0);
    x.fn(42, "DISABLEDOS", &nop0);
    x.fn(98, "GETLASTDISKCHANGE", &zero);
    x.fn(99, "GETLPERRMODE", &GetLPErrMode);
    x.fn(123, "KBDRST", &nop0);
    x.fn(124, "ENABLEKERNEL", &nop0);
    x.fn(125, "DISABLEKERNEL", &nop0);
    x.fn(139, "DOSIGNAL", &nop0);
    x.fn(151, "WINOLDAPCALL", &zeroW);
    x.fn(156, "LIMITEMSPAGES", &nopL);
    x.fn(157, "GETCURPID", &GetCurPID);
    x.fn(158, "ISWINOLDAPTASK", &zeroW);
    x.fn(160, "EMSCOPY", &EmsCopy);
    x.fn(165, "A20PROC", &nop1);
    x.fn(200, "VALIDATEFREESPACES", &nop0);
    x.fn(201, "REPLACEINST", &nopPW);
    x.fn(202, "REGISTERPTRACE", &nopP);
    x.fn(204, "SWAPRECORDING", &nop1);
    x.fn(311, "GETSETKERNELDOSPROC", &swapHook<311>);
    x.fn(314, "DEBUGDEFINESEGMENT", &DebugDefineSegment);
    x.fn(318, "FATALEXITHOOK", &swapHook<318>);
    x.fn(326, "ISROMFILE", &zeroPPW);
    x.fn(329, "K329", &nopPW);
    x.address(332, "THHOOK", zeroBlock());
    x.fn(338, "HASGPHANDLER", &zeroP);
    x.fn(339, "DIAGQUERY", &zero);
    x.fn(341, "TOOLHELPHOOK", &swapHook<341>);
    x.address(342, "__GP", zeroBlock() + 0x40);
    x.fn(343, "REGISTERWINOLDAPHOOK", &zeroPW);
    x.fn(344, "GETWINOLDAPHOOKS", &zeroL);
    x.fn(351, "BUNNY_351", &nop0);
    x.fn(354, "GETAPPCOMPATFLAGS", &zeroLW);
    x.fn(355, "GETWINDEBUGINFO", &zeroPW);
    x.fn(356, "SETWINDEBUGINFO", &zeroP);
}

}  // namespace

void registerFileApi(api::ModuleDef& m);           // fileapi.cpp

void registerApi() {
    mem::init();
    api::ModuleDef& m = api::module("KERNEL");
    registerFileApi(m);
    Exports x(m);
    initLowMemory(x);
    registerHeapApi(x);
    registerLocalApi(x);
    registerModuleApi(x);
    registerResourceApi(x);
    registerAtomApi(x);
    registerTaskApi(x);
    registerMisc(x);
}

}  // namespace kernel
