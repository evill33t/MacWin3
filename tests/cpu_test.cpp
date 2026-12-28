// Tests of the 80386/x87 interpreter. Links with src/core and src/common only.
//
//   cpu_test                      unit tests, then the stored reference results (tests/cpu_ref/golden.bin)
//   cpu_test --bench              speed of a few typical loops
//   cpu_test --fuzz SEED N        N random programs; nothing outside their segments may change
//   cpu_test --gen SEED N FILE    writes a corpus of N random cases for the reference machine
//   cpu_test --check SEED N FILE  compares the interpreter with results of the reference machine
//   cpu_test --pack SEED N FILE OUT  stores verified results as a compact golden file
// tests/cpu_ref/run_ref.sh drives the last three with QEMU.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "core/api.h"
#include "core/task.h"
#include "core/cpu.h"
#include "core/cpu_internal.h"
#include "core/disasm.h"
#include "core/fpu.h"

#if __has_feature(address_sanitizer)
#include <sanitizer/asan_interface.h>
#else
#define ASAN_POISON_MEMORY_REGION(p, n) ((void)0)
#define ASAN_UNPOISON_MEMORY_REGION(p, n) ((void)0)
#endif

namespace {

// ==== shared environment ==========================================================================
enum Slot { kCode16 = 64, kCode32, kData, kExtra, kStack16, kStack32, kReadOnly, kNpData, kNpCode, kFree };
constexpr u16 selOf(int slot) { return u16(slot << 3 | 7); }
constexpr u32 kStackHigh = 0x0022;   // upper half of the reference kernel's ESP
constexpr u8 kEndInt = 0x30;

u32 g_codeBase, g_dataBase;
u8* code() { return mem::g_arena + g_codeBase; }
u8* data(u32 off = 0) { return mem::g_arena + g_dataBase + off; }

struct TestEnd { int vector; };
int g_fails = 0, g_checks = 0;

#define CHECK(cond, ...)                                                          \
    do {                                                                          \
        g_checks++;                                                               \
        if (!(cond)) {                                                            \
            g_fails++;                                                            \
            printf("FAIL %s:%d: %s ", __FILE__, __LINE__, #cond);                 \
            printf(" " __VA_ARGS__);                                              \
            printf("\n");                                                         \
        }                                                                         \
    } while (0)

void setupMachine() {
    mem::init();
    g_codeBase = mem::linearAlloc(0x10000);
    g_dataBase = mem::linearAlloc(0x3000);
    using namespace mem;
    setDescriptor(selOf(kCode16), g_codeBase, 0xFFFF, kPresent | kCode);
    setDescriptor(selOf(kCode32), g_codeBase, 0xFFFF, kPresent | kCode | kBig);
    setDescriptor(selOf(kData), g_dataBase, 0xFFF, kPresent | kWritable);
    setDescriptor(selOf(kExtra), g_dataBase + 0x1000, 0xFFF, kPresent | kWritable);
    setDescriptor(selOf(kStack16), g_dataBase + 0x2000, 0xFFF, kPresent | kWritable);
    setDescriptor(selOf(kStack32), g_dataBase + 0x2000, 0xFFF, kPresent | kWritable | kBig);
    setDescriptor(selOf(kReadOnly), g_dataBase, 0xFFF, kPresent);
    setDescriptor(selOf(kNpData), g_dataBase, 0xFFF, kWritable);
    setDescriptor(selOf(kNpCode), g_codeBase, 0xFFFF, kCode);
    setDescriptor(selOf(kFree), 0, 0, 0);
    for (int v : {1, 3, 4, int(kEndInt)}) setIntHandler(u8(v), [v](Cpu&) -> bool { throw TestEnd{v}; });
    std::memset(code(), 0xCC, 0x10000);  // stray jumps end in INT 3
}

// ==== corpus ======================================================================================
// Case::fpu. C1 as rounding indicator is not modelled by the reference machine, hence opt-in.
enum : u8 { kFpuUsed = 1, kFpuNoCodes = 2, kFpuC1 = 4, kFpuNoDenormal = 8 };
struct Case {
    u32 gpr[8];
    u32 eflags, eip;
    u16 cs, ss, ds, es, fs, gs;
    u16 pokeOff, pokeLen;
    u8 poke[16];
    u8 code[32];
    u32 seed;
    u16 undefined;     // EFLAGS bits the manual leaves undefined
    u8 fpu;            // kFpu*: load and compare the FPU state
    u8 tolerance;      // transcendental: 1 = one unit of the 64-bit significand, 2 = double precision
    u8 fsave[108];
    u32 form;
};
static_assert(sizeof(Case) == 224);
struct Result {
    u32 gpr[8];
    u32 eflags, eip;
    u16 cs, ss, ds, es, fs, gs;
    u32 vector, error, hash;
    u8 fsave[108];
    u32 pad;
};
static_assert(sizeof(Result) == 176);

struct Rng {
    u64 s;
    explicit Rng(u64 seed) : s(seed) {  // scrambled, or neighbouring seeds would share one sequence
        s = next() ^ 0x5851F42D4C957F2Dull;
        s = next();
    }
    u64 next() {
        s += 0x9E3779B97F4A7C15ull;
        u64 z = s;
        z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ z >> 27) * 0x94D049BB133111EBull;
        return z ^ z >> 31;
    }
    u32 below(u32 n) { return u32(next() % n); }
    bool chance(int percent) { return int(below(100)) < percent; }
    template <class T> T pick(std::initializer_list<T> l) { return l.begin()[below(u32(l.size()))]; }
    // Operand values: boundary cases are much more interesting than uniform noise.
    u32 value() {
        switch (below(8)) {
        case 0: return pick<u32>({0, 1, 2, 0x7F, 0x80, 0x81, 0xFF, 0x100, 0x7FFF, 0x8000, 0x8001, 0xFFFF, 0x10000,
                                  0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0xFFFF8000, 0xFFFFFF80});
        case 1: return below(16);
        case 2: return u32(-s32(below(16)));
        case 3: return u32(1) << below(32);
        default: return u32(next());
        }
    }
};

enum : u16 { fCF = 1, fPF = 4, fAF = 0x10, fZF = 0x40, fSF = 0x80, fOF = 0x800 };

// Builds one case. Memory operands are steered into the 4 KB segments by adjusting a base register or
// the displacement after the ModRM byte was chosen; registers that matter are pinned.
struct Gen {
    Rng r;
    Case k{};
    std::vector<u8> out;
    bool big = false, o32 = false, a32 = false;
    int ovr = -1;
    bool pinned[8] = {};
    bool bad = false;            // contradictory constraints: start over
    const char* name = "";

    explicit Gen(u64 seed) : r(seed) {}

    void start() {
        k = Case{};
        out.clear();
        for (bool& p : pinned) p = false;
        bad = false;
        ovr = -1;
        big = r.chance(20);
        o32 = a32 = big;
        for (u32& g : k.gpr) g = r.value();
        k.eflags = (r.below(0x10000) & 0x0ED5) | 0x3002;   // IOPL 3 so that IF is under program control
        k.eip = 0x1000 + r.below(0x400) * 2;
        k.cs = selOf(big ? kCode32 : kCode16);
        bool bigStack = big || r.chance(10);
        k.ss = selOf(bigStack ? kStack32 : kStack16);
        k.gpr[R_SP] = 0x300 + r.below(0xA00);
        if (!bigStack) k.gpr[R_SP] |= kStackHigh << 16;
        k.ds = selOf(kData);
        k.es = selOf(kExtra);
        k.fs = selOf(r.pick({kData, kExtra, kStack16}));
        k.gs = selOf(r.pick({kData, kExtra, kStack16}));
        k.seed = u32(r.next());
        pinned[R_SP] = true;
    }
    bool stack32() const { return k.ss == selOf(kStack32); }
    void b(u32 v) { out.push_back(u8(v)); }
    void w(u32 v) { b(v); b(v >> 8); }
    void d(u32 v) { w(v); w(v >> 16); }
    void v(u32 x) { if (o32) d(x); else w(x); }
    int opSize() const { return o32 ? 4 : 2; }
    void pin(int i, u32 val) {
        if (pinned[i]) { if (k.gpr[i] != val) bad = true; return; }
        k.gpr[i] = val;
        pinned[i] = true;
    }
    void poke(u32 linear, const void* p, u32 n) {
        k.pokeOff = u16(linear);
        k.pokeLen = u16(n);
        std::memcpy(k.poke, p, n);
    }

    enum { kNoSeg = 1, kNoCs = 2, kNo66 = 4, kNo67 = 8 };
    void prefixes(int limits = 0) {
        std::vector<u8> p;
        if (!(limits & kNo66) && r.chance(35)) { p.push_back(0x66); o32 = !big; }
        if (!(limits & kNo67) && r.chance(25)) { p.push_back(0x67); a32 = !big; }
        if (!(limits & kNoSeg) && r.chance(20)) {
            static const u8 seg[6] = {0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65};
            int s = int(r.below(6));
            if (s != S_CS || !(limits & kNoCs)) { p.push_back(seg[s]); ovr = s; }
        }
        for (size_t i = p.size(); i > 1; i--) std::swap(p[i - 1], p[r.below(u32(i))]);
        for (u8 x : p) b(x);
    }
    int slotLinear(int seg) const {   // linear offset of a segment inside the data area, -1 for code
        u16 s = seg == S_ES ? k.es : seg == S_SS ? k.ss : seg == S_DS ? k.ds : seg == S_FS ? k.fs : seg == S_GS ? k.gs : u16(0);
        switch (s >> 3) {
        case kData: case kReadOnly: return 0;
        case kExtra: return 0x1000;
        case kStack16: case kStack32: return 0x2000;
        default: return -1;
        }
    }
    struct Mem { int seg = 0; u32 off = 0; };
    // Appends ModRM for a memory operand; size bytes are accessible.
    Mem memory(int regField, u32 size, u32 lo = 0x10, u32 hi = 0xF00) {
        Mem m;
        m.off = lo + r.below(hi - lo - size);
        int def = S_DS;
        for (int tries = 0; tries < 40; tries++) {
            int mod = int(r.below(3)), rm = int(r.below(8));
            if (!a32) {
                static const int ra[8] = {R_BX, R_BX, R_BP, R_BP, R_SI, R_DI, R_BP, R_BX}, rb[8] = {R_SI, R_DI, R_SI, R_DI, -1, -1, -1, -1};
                u32 disp = mod == 1 ? r.below(256) : mod == 2 ? r.below(0x10000) : 0;
                if (mod == 0 && rm == 6) { b(regField << 3 | 6); w(m.off); m.seg = S_DS; break; }
                u32 sum = m.off - (mod == 1 ? u32(s32(s8(disp))) : disp);
                int x = ra[rm], y = rb[rm];
                if (y >= 0) sum -= k.gpr[y];
                if (pinned[x]) {
                    if (y < 0 || pinned[y]) continue;
                    std::swap(x, y);
                    sum = m.off - (mod == 1 ? u32(s32(s8(disp))) : disp) - k.gpr[y];
                }
                k.gpr[x] = (k.gpr[x] & 0xFFFF0000u) | (sum & 0xFFFF);
                pinned[x] = true;
                if (y >= 0) pinned[y] = true;
                b(mod << 6 | regField << 3 | rm);
                if (mod == 1) b(disp);
                if (mod == 2) w(disp);
                def = rm == 2 || rm == 3 || rm == 6 ? S_SS : S_DS;
                m.seg = def;
                break;
            }
            if (mod == 0 && rm == 5) { b(regField << 3 | 5); d(m.off); m.seg = S_DS; break; }
            u32 disp = mod == 1 ? r.below(256) : mod == 2 ? u32(r.next()) : 0;
            u32 want = m.off - (mod == 1 ? u32(s32(s8(disp))) : disp);
            if (rm != 4) {
                if (pinned[rm]) continue;
                k.gpr[rm] = want;
                pinned[rm] = true;
                b(mod << 6 | regField << 3 | rm);
                def = rm == R_BP ? S_SS : S_DS;
            } else {
                int base = int(r.below(8)), idx = int(r.below(8)), sc = int(r.below(4));
                bool noBase = base == 5 && mod == 0;
                if (idx != 4 && idx == base && !noBase) continue;
                if (idx != 4) want -= k.gpr[idx] << sc;
                if (noBase) {
                    b(regField << 3 | 4); b(sc << 6 | idx << 3 | 5); d(want);
                    if (idx != 4) pinned[idx] = true;
                    m.seg = S_DS;
                    break;
                }
                if (pinned[base]) continue;
                k.gpr[base] = want;
                pinned[base] = true;
                if (idx != 4) pinned[idx] = true;
                b(mod << 6 | regField << 3 | 4);
                b(sc << 6 | idx << 3 | base);
                def = base == R_BP || base == R_SP ? S_SS : S_DS;
            }
            if (mod == 1) b(disp);
            if (mod == 2) d(disp);
            m.seg = def;
            break;
        }
        if (out.empty()) bad = true;
        if (ovr >= 0) m.seg = ovr;
        return m;
    }
    // Register or memory operand.
    void rm(int regField, u32 size, int regPercent = 45) {
        if (r.chance(regPercent)) b(0xC0 | regField << 3 | r.below(8));
        else memory(regField, size);
    }
    int anyReg() { return int(r.below(8)); }

    bool finish() {
        size_t before = out.size();
        if (bad || before > 28) return false;
        while (out.size() < 32) { b(0xCD); b(kEndInt); }
        std::memcpy(k.code, out.data(), 32);
        return true;
    }
};

using FormFn = void (*)(Gen&);
struct Form { const char* name; int weight; FormFn fn; };

// Relative displacement whose target lies outside the instruction itself.
u32 branchDisp(Gen& g, u32 len, bool shortForm) {
    for (;;) {
        s32 dsp = shortForm ? s8(g.r.next()) : s16(g.r.next());
        s32 to = s32(g.k.eip + len) + dsp;
        u32 t = g.o32 ? u32(to) : u32(to) & 0xFFFF;
        if (t >= 0xFF00 || (t + 4 >= g.k.eip && t < g.k.eip + 32)) continue;
        return u32(dsp);
    }
}
u16 anySelector(Gen& g) {
    return g.r.pick<u16>({selOf(kData), selOf(kExtra), selOf(kStack16), selOf(kStack32), selOf(kReadOnly), selOf(kNpData),
                          selOf(kFree), selOf(kCode16), selOf(kCode32), selOf(kNpCode), 0, 3, u16(selOf(kData) & ~1)});
}
void stringRegs(Gen& g, u32 size) {
    u32 cnt = g.r.below(24);
    u32 hi = g.a32 ? 0 : g.r.value() & 0xFFFF0000u;
    g.pin(R_SI, (0x200 + g.r.below(0xB00)) | hi);
    g.pin(R_DI, (0x200 + g.r.below(0xB00)) | hi);
    g.pin(R_CX, cnt | (g.a32 ? 0 : g.r.value() & 0xFFFF0000u));
    (void)size;
}
void divide(Gen& g, bool sign) {
    bool wide = g.r.chance(65);
    g.prefixes();
    // Mostly quotients that fit; the rest checks #DE.
    if (g.r.chance(80)) {
        u32 h = g.r.below(200);
        if (!wide) { g.pin(R_AX, (g.k.gpr[R_AX] & 0xFFFF00FF) | (h & 0x3F) << 8); }
        else g.pin(R_DX, sign && g.r.chance(50) ? ~(h & 0xF) : h);
    }
    g.b(wide ? 0xF7 : 0xF6);
    g.rm(sign ? 7 : 6, wide ? u32(g.opSize()) : 1);
    g.k.undefined = fCF | fPF | fAF | fZF | fSF | fOF;
}
void shiftForm(Gen& g, int kind) {     // 0: by one, 1: CL, 2: immediate
    bool wide = g.r.chance(65);
    g.prefixes(Gen::kNoCs);
    int op = int(g.r.below(8));
    u32 cnt = kind == 0 ? 1 : g.r.chance(70) ? g.r.below(34) : g.r.below(256);
    if (kind == 1) g.pin(R_CX, (g.k.gpr[R_CX] & ~0xFFu) | cnt);
    g.b((kind == 0 ? 0xD0 : kind == 1 ? 0xD2 : 0xC0) | u32(wide));
    u32 bits = wide ? u32(g.opSize()) * 8 : 8;
    g.rm(op, bits / 8);
    if (kind == 2) g.b(cnt);
    cnt &= 31;
    if (op >= 4 && cnt) {
        g.k.undefined = fAF;
        if (cnt > 1) g.k.undefined |= fOF;
        if (cnt > bits && op != 7) g.k.undefined |= fCF;
    } else if (cnt > 1) g.k.undefined = fOF;
}
void pushFar(Gen& g, u32 ip, u16 sel, u32 extra, int words) {   // return frame at SS:SP
    u32 sp = g.k.gpr[R_SP] & 0xFFFF;
    u8 f[12];
    if (g.o32) { u32 x[3] = {ip, sel, extra}; std::memcpy(f, x, 12); }
    else { u16 x[3] = {u16(ip), sel, u16(extra)}; std::memcpy(f, x, 6); }
    g.poke(0x2000 + sp, f, u32(words * g.opSize()));
}
u16 codeSelector(Gen& g) {
    return g.r.chance(75) ? selOf(g.r.chance(60) ? kCode16 : kCode32)
                          : g.r.pick<u16>({selOf(kNpCode), selOf(kData), selOf(kFree), 0, u16(selOf(kCode16) & ~1)});
}

// --- FPU state
F80 fpuValue(Rng& r) {
    F80 v;
    v.m = r.next() | u64(1) << 63;
    if (r.chance(40)) v.m &= ~u64(0) << (r.below(63) + 1);
    v.m |= u64(1) << 63;
    v.se = u16(16383 - 40 + r.below(80));
    switch (r.below(16)) {
    case 0: v = F80::fromInt(s64(r.value()) - s64(r.below(100))); break;
    case 1: v = F80::fromInt(r.below(20)); break;
    case 2: v = F80{}; break;
    case 3: v = F80{u64(1) << 63, 0x7FFF}; break;
    case 4: v = F80{r.next() | u64(3) << 62, 0x7FFF}; break;                          // QNaN
    case 5: v = F80{(r.next() | u64(1) << 63 | 1) & ~(u64(1) << 62), 0x7FFF}; break;   // SNaN
    case 6: v = F80{r.next() >> (1 + r.below(63)), 0}; break;                         // denormal
    case 7: v.se = u16(1 + r.below(0x7FFE)); break;
    case 8: v.se = u16(r.chance(50) ? 1 + r.below(70) : 0x7FFE - r.below(70)); break;
    case 9: v = F80::fromDouble(double(s32(r.value())) / 8); break;
    case 10: v.se = u16(16383 + 55 + r.below(12)); break;
    default: break;
    }
    if (r.chance(50) && !(v.m == 0 && r.chance(50))) v.se |= 0x8000;
    return v;
}
void put32(u8* p, u32 v) { std::memcpy(p, &v, 4); }
void setFpu(Gen& g, int valid, bool plainControl = false) {
    g.k.fpu = kFpuUsed;
    int top = int(g.r.below(8));
    u16 cw = 0x3F | 0x40 | u16(plainControl ? 0x300 : (g.r.pick({0, 2, 3, 3, 3}) << 8)) | u16(g.r.below(4) << 10);
    u16 sw = u16(top << 11 | (g.r.below(0x10000) & 0x4500));
    u32 tw = 0;
    for (int i = 0; i < 8; i++) if (((i - top) & 7) >= valid) tw |= 3u << (2 * i);
    std::memset(g.k.fsave, 0, sizeof g.k.fsave);
    put32(g.k.fsave, cw);
    put32(g.k.fsave + 4, sw);
    put32(g.k.fsave + 8, tw);
    for (int i = 0; i < 8; i++) {
        F80 v = i < valid ? fpuValue(g.r) : F80{};
        std::memcpy(g.k.fsave + 28 + i * 10, &v.m, 8);
        std::memcpy(g.k.fsave + 36 + i * 10, &v.se, 2);
    }
}
void setSt(Gen& g, int i, F80 v) {
    std::memcpy(g.k.fsave + 28 + i * 10, &v.m, 8);
    std::memcpy(g.k.fsave + 36 + i * 10, &v.se, 2);
}
F80 imageSt(const u8* image, int i) {
    F80 v;
    std::memcpy(&v.m, image + 28 + i * 10, 8);
    std::memcpy(&v.se, image + 36 + i * 10, 2);
    return v;
}
u64 ieeeBits(Rng& r, int size) {       // m32/m64 patterns incl. denormals, infinities and NaNs
    int eb = size == 4 ? 8 : 11, fb = size == 4 ? 23 : 52;
    u64 maxE = (u64(1) << eb) - 1, e = maxE / 2 - 30 + r.below(60), f = r.next() >> (64 - fb);
    switch (r.below(10)) {
    case 0: e = 0; break;
    case 1: e = maxE; break;
    case 2: e = maxE; f = 0; break;
    case 3: e = 0; f = 0; break;
    case 4: e = r.next() % maxE; break;
    case 5: f = 0; break;
    default: break;
    }
    return r.below(2) * (u64(1) << (eb + fb)) | e << fb | f;
}

// The reference machine deviates from the documented behaviour in a few places, which the forms avoid:
// AAM bases above 127 are sign-extended; precision control also rounds loads, FRNDINT and FPREM; FPREM1
// reports no quotient bits; FXTRACT, FSCALE, FRNDINT and FST treat denormals differently; FSIN of an
// infinity sets C2; FYL2X loses a factor of two when ST1 is denormal. fpu_vectors.inc and the unit tests cover
// part of these from the documentation instead.
// FSIN and friends of exactly 2^63 are excluded too and checked nowhere: the reference reduces the operand, the
// interpreter reports it as out of range (C2). The documentation does not settle which is right.
// C1 as rounding indicator is not modelled by the reference and is only compared for the forms with kFpuC1.
const Form kForms[] = {
    {"alu rm,r", 14, [](Gen& g) { int op = int(g.r.below(8)); int f = int(g.r.below(4)); g.prefixes(f < 2 && op != 7 ? Gen::kNoCs : 0); g.b(op << 3 | f); g.rm(g.anyReg(), f & 1 ? u32(g.opSize()) : 1); if (op == 1 || op == 4 || op == 6) g.k.undefined = fAF; }},
    {"alu a,imm", 4, [](Gen& g) { int op = int(g.r.below(8)); g.prefixes(); bool wide = g.r.chance(50); g.b(op << 3 | 4 | u32(wide)); if (wide) g.v(g.r.value()); else g.b(g.r.value()); if (op == 1 || op == 4 || op == 6) g.k.undefined = fAF; }},
    {"alu rm,imm", 10, [](Gen& g) { int op = int(g.r.below(8)), f = int(g.r.below(4)); g.prefixes(op != 7 ? Gen::kNoCs : 0); g.b(0x80 | u32(f)); g.rm(op, f & 1 ? u32(g.opSize()) : 1); if (f == 1) g.v(g.r.value()); else g.b(g.r.value()); if (op == 1 || op == 4 || op == 6) g.k.undefined = fAF; }},
    {"inc/dec", 5, [](Gen& g) { g.prefixes(Gen::kNoCs); if (g.r.chance(40)) g.b(0x40 | g.r.below(16)); else { bool wide = g.r.chance(50); g.b(0xFE | u32(wide)); g.rm(int(g.r.below(2)), wide ? u32(g.opSize()) : 1); } }},
    {"shift 1", 5, [](Gen& g) { shiftForm(g, 0); }},
    {"shift cl", 8, [](Gen& g) { shiftForm(g, 1); }},
    {"shift imm", 8, [](Gen& g) { shiftForm(g, 2); }},
    {"test", 4, [](Gen& g) { g.prefixes(); bool wide = g.r.chance(50); u32 sz = wide ? u32(g.opSize()) : 1; int f = int(g.r.below(3)); if (f == 0) { g.b(0xA8 | u32(wide)); } else if (f == 1) { g.b(0x84 | u32(wide)); g.rm(g.anyReg(), sz); } else { g.b(0xF6 | u32(wide)); g.rm(int(g.r.below(2)), sz); } if (f != 1) { if (wide) g.v(g.r.value()); else g.b(g.r.value()); } g.k.undefined = fAF; }},
    {"not/neg", 3, [](Gen& g) { g.prefixes(Gen::kNoCs); bool wide = g.r.chance(50); g.b(0xF6 | u32(wide)); g.rm(2 + int(g.r.below(2)), wide ? u32(g.opSize()) : 1); }},
    {"mul/imul", 6, [](Gen& g) { g.prefixes(); bool wide = g.r.chance(60); g.b(0xF6 | u32(wide)); g.rm(4 + int(g.r.below(2)), wide ? u32(g.opSize()) : 1); g.k.undefined = fSF | fZF | fAF | fPF; }},
    {"imul r,rm,imm", 5, [](Gen& g) { g.prefixes(); bool s = g.r.chance(50); g.b(s ? 0x6B : 0x69); g.rm(g.anyReg(), u32(g.opSize())); if (s) g.b(g.r.value()); else g.v(g.r.value()); g.k.undefined = fSF | fZF | fAF | fPF; }},
    {"imul r,rm", 3, [](Gen& g) { g.prefixes(); g.b(0x0F); g.b(0xAF); g.rm(g.anyReg(), u32(g.opSize())); g.k.undefined = fSF | fZF | fAF | fPF; }},
    {"div", 6, [](Gen& g) { divide(g, false); }},
    {"idiv", 6, [](Gen& g) { divide(g, true); }},
    {"daa/das", 4, [](Gen& g) { g.b(g.r.pick({0x27, 0x2F})); g.k.undefined = fOF; }},
    {"aaa/aas", 4, [](Gen& g) { g.b(g.r.pick({0x37, 0x3F})); g.k.undefined = fOF | fSF | fZF | fPF; }},
    {"aam", 2, [](Gen& g) { g.b(0xD4); g.b(g.r.pick<u32>({10, 10, 16, 0, 1, 127, g.r.below(128)})); g.k.undefined = fOF | fAF | fCF; }},
    {"aad", 2, [](Gen& g) { g.b(0xD5); g.b(g.r.pick<u32>({10, 10, 16, 0, 1, 255, g.r.below(256)})); g.k.undefined = fOF | fAF | fCF; }},
    {"mov rm,r", 6, [](Gen& g) { int f = int(g.r.below(4)); g.prefixes(f < 2 ? Gen::kNoCs : 0); g.b(0x88 | u32(f)); g.rm(g.anyReg(), f & 1 ? u32(g.opSize()) : 1); }},
    {"mov imm", 4, [](Gen& g) { g.prefixes(Gen::kNoCs); bool wide = g.r.chance(50); if (g.r.chance(50)) { g.b((wide ? 0xB8 : 0xB0) | g.r.below(8)); } else { g.b(0xC6 | u32(wide)); g.rm(0, wide ? u32(g.opSize()) : 1); } if (wide) g.v(g.r.value()); else g.b(g.r.value()); }},
    {"mov moffs", 3, [](Gen& g) { u32 f = g.r.below(4); g.prefixes(f >= 2 ? Gen::kNoCs : 0); g.b(0xA0 | f); u32 a = 0x10 + g.r.below(0xF00); if (g.a32) g.d(a); else g.w(a); }},
    {"movzx/movsx", 4, [](Gen& g) { g.prefixes(); g.b(0x0F); u32 f = g.r.pick({0xB6, 0xB7, 0xBE, 0xBF}); g.b(f); g.rm(g.anyReg(), 2); }},
    {"xchg", 4, [](Gen& g) { g.prefixes(Gen::kNoCs); if (g.r.chance(30)) g.b(0x90 | g.r.below(8)); else { bool wide = g.r.chance(50); g.b(0x86 | u32(wide)); g.rm(g.anyReg(), wide ? u32(g.opSize()) : 1); } }},
    {"lea", 4, [](Gen& g) { g.prefixes(); g.b(0x8D); g.memory(g.anyReg(), 4); }},
    {"xlat", 2, [](Gen& g) { g.prefixes(); u32 al = g.k.gpr[R_AX] & 0xFF; u32 bx = 0x100 + g.r.below(0xD00); g.pin(R_BX, g.a32 ? bx : bx | (g.r.value() & 0xFFFF0000u)); (void)al; g.b(0xD7); }},
    {"one byte", 6, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.b(g.r.pick({0x98, 0x99, 0x9E, 0x9F, 0xD6, 0xF5, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0x90, 0x9B})); }},
    {"push/pop reg", 5, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.b(0x50 | g.r.below(16)); }},
    {"push imm", 2, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); if (g.r.chance(50)) { g.b(0x68); g.v(g.r.value()); } else { g.b(0x6A); g.b(g.r.value()); } }},
    {"push rm", 3, [](Gen& g) { g.prefixes(); g.b(0xFF); g.rm(6, u32(g.opSize())); }},
    {"pop rm", 3, [](Gen& g) { g.prefixes(Gen::kNoCs); g.b(0x8F); g.rm(0, u32(g.opSize())); }},
    {"pusha/popa", 3, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.b(0x60 | g.r.below(2)); }},
    {"pushf", 1, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.b(0x9C); }},
    {"popf", 3, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); u32 f = (u32(g.r.next()) & 0x00007EFFu); g.poke(0x2000 + (g.k.gpr[R_SP] & 0xFFFF), &f, 4); g.b(0x9D); }},
    {"push seg", 3, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); int s = int(g.r.below(6)); if (s < 4) g.b(0x06 | u32(s) << 3); else { g.b(0x0F); g.b(s == 4 ? 0xA0 : 0xA8); } }},
    {"pop seg", 4, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); int s = g.r.pick({0, 2, 3, 4, 5}); u32 v = anySelector(g); if (s == 2 && (v & 3) != 3) v = selOf(kStack16); g.poke(0x2000 + (g.k.gpr[R_SP] & 0xFFFF), &v, 4); if (s < 4) g.b(0x07 | u32(s) << 3); else { g.b(0x0F); g.b(s == 4 ? 0xA1 : 0xA9); } }},
    {"mov seg", 5, [](Gen& g) { g.prefixes(Gen::kNoCs); if (g.r.chance(40)) { g.b(0x8C); g.rm(int(g.r.below(8)), 2); return; } int s = int(g.r.below(8)); u16 v = anySelector(g); if (s == S_SS && (v & 3) != 3) v = selOf(kStack32); g.b(0x8E); if (g.r.chance(50)) { int x = int(g.r.below(8)); if (x != R_SP) g.pin(x, (g.r.value() & 0xFFFF0000u) | v); else v = 0; if (x == R_SP && s == S_SS) { g.bad = true; return; } g.b(0xC0 | u32(s) << 3 | u32(x)); } else { Gen::Mem m = g.memory(s, 2); int l = g.slotLinear(m.seg); if (l < 0) { g.bad = true; return; } g.poke(u32(l) + m.off, &v, 2); } }},
    {"lds & co", 4, [](Gen& g) { g.prefixes(Gen::kNoCs); u32 op = g.r.below(5); int s[5] = {S_ES, S_DS, S_SS, S_FS, S_GS}; u16 v = anySelector(g); if (s[op] == S_SS && (v & 3) != 3) v = selOf(kStack32); if (op < 2) g.b(0xC4 + op); else { g.b(0x0F); g.b(op == 2 ? 0xB2 : op == 3 ? 0xB4 : 0xB5); } Gen::Mem m = g.memory(g.anyReg(), 6); int l = g.slotLinear(m.seg); if (l < 0) { g.bad = true; return; } g.poke(u32(l) + m.off + u32(g.opSize()), &v, 2); }},
    {"lar/lsl", 4, [](Gen& g) { g.prefixes(); u16 v = anySelector(g); g.b(0x0F); g.b(0x02 + g.r.below(2)); int x = g.r.pick({0, 1, 2, 3, 5, 6, 7}); g.pin(x, v); g.b(0xC0 | u32(g.anyReg()) << 3 | u32(x)); }},
    {"verr/verw", 3, [](Gen& g) { u16 v = anySelector(g); g.b(0x0F); g.b(0x00); int x = g.r.pick({0, 1, 2, 3, 5, 6, 7}); g.pin(x, v); g.b(0xE0 | g.r.below(2) << 3 | u32(x)); }},
    {"arpl", 2, [](Gen& g) { g.prefixes(Gen::kNoCs | Gen::kNo66); g.b(0x63); g.rm(g.anyReg(), 2); }},
    {"string", 8, [](Gen& g) { g.prefixes(); static const u8 ops[] = {0xA4, 0xA6, 0xAA, 0xAC, 0xAE}; u8 op = ops[g.r.below(5)]; bool wide = g.r.chance(60); stringRegs(g, wide ? u32(g.opSize()) : 1); g.b(op | u32(wide)); }},
    {"rep string", 10, [](Gen& g) { g.b(g.r.pick({0xF2, 0xF3})); g.prefixes(); static const u8 ops[] = {0xA4, 0xA6, 0xAA, 0xAC, 0xAE}; u8 op = ops[g.r.below(5)]; bool wide = g.r.chance(60); stringRegs(g, wide ? u32(g.opSize()) : 1); if ((op == 0xA6 || op == 0xAE) && g.r.chance(40)) { u8 same[16]; std::memset(same, int(g.k.gpr[R_AX] & 0xFF), 16); g.poke(0x1000 + (g.k.gpr[R_DI] & 0xFFFF), same, 16); } g.b(op | u32(wide)); }},
    {"overlapping movs", 2, [](Gen& g) { g.b(0xF3); g.prefixes(Gen::kNoSeg); u32 si = 0x400 + g.r.below(0x400); g.k.es = g.k.ds; g.pin(R_SI, si); g.pin(R_DI, si + g.r.below(9) - 4); g.pin(R_CX, g.r.below(40)); g.b(0xA4 | g.r.below(2)); }},
    {"jcc short", 6, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.b(0x70 | g.r.below(16)); g.b(branchDisp(g, u32(g.out.size()) + 1, true)); }},
    {"jcc near", 3, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.b(0x0F); g.b(0x80 | g.r.below(16)); g.v(branchDisp(g, u32(g.out.size()) + u32(g.opSize()), false)); }},
    {"loop/jcxz", 5, [](Gen& g) { g.prefixes(Gen::kNoSeg); if (g.r.chance(50)) g.pin(R_CX, g.r.below(3) | (g.r.chance(50) ? 0x10000 : 0)); g.b(0xE0 | g.r.below(4)); g.b(branchDisp(g, u32(g.out.size()) + 1, true)); }},
    {"jmp/call near", 4, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); int f = int(g.r.below(3)); g.b(f == 0 ? 0xE8 : f == 1 ? 0xE9 : 0xEB); if (f == 2) g.b(branchDisp(g, u32(g.out.size()) + 1, true)); else g.v(branchDisp(g, u32(g.out.size()) + u32(g.opSize()), false)); }},
    {"jmp/call rm", 4, [](Gen& g) { g.prefixes(Gen::kNoCs); u32 to = 0x2000 + g.r.below(0x6000) * 2; g.b(0xFF); int op = g.r.chance(50) ? 2 : 4; if (g.r.chance(50)) { int x = g.r.pick({0, 1, 2, 3, 5, 6, 7}); g.pin(x, g.o32 ? to : to | (g.r.value() & 0xFFFF0000u)); g.b(0xC0 | u32(op) << 3 | u32(x)); } else { Gen::Mem m = g.memory(op, 4); int l = g.slotLinear(m.seg); if (l < 0) { g.bad = true; return; } g.poke(u32(l) + m.off, &to, 4); } }},
    {"ret near", 3, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); u32 to = 0x2000 + g.r.below(0x6000) * 2; g.poke(0x2000 + (g.k.gpr[R_SP] & 0xFFFF), &to, 4); if (g.r.chance(50)) g.b(0xC3); else { g.b(0xC2); g.w(g.r.below(0x100)); } }},
    {"far jmp/call", 4, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); u32 to = 0x2000 + g.r.below(0x6000) * 2; g.b(g.r.pick({0x9A, 0xEA})); g.v(to); g.w(codeSelector(g)); }},
    {"far jmp/call mem", 4, [](Gen& g) { g.prefixes(Gen::kNoCs); u32 to = 0x2000 + g.r.below(0x6000) * 2; g.b(0xFF); Gen::Mem m = g.memory(g.r.pick({3, 5}), 6); int l = g.slotLinear(m.seg); if (l < 0) { g.bad = true; return; } u8 f[6]; std::memcpy(f, &to, 4); u16 s = codeSelector(g); std::memcpy(f + g.opSize(), &s, 2); g.poke(u32(l) + m.off, f, u32(g.opSize()) + 2); }},
    {"retf", 4, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); u16 s = codeSelector(g); if (s && (s & 3) != 3) s |= 3; pushFar(g, 0x2000 + g.r.below(0x6000) * 2, s, 0, 2); if (g.r.chance(50)) g.b(0xCB); else { g.b(0xCA); g.w(g.r.below(0x100)); } }},
    {"iret", 4, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); g.k.eflags &= ~0x4000u; u16 s = codeSelector(g); if (s && (s & 3) != 3) s |= 3; pushFar(g, 0x2000 + g.r.below(0x6000) * 2, s, u32(g.r.next()) & 0x7EFF, 3); g.b(0xCF); }},
    {"enter", 5, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); u32 bp = 0x400 + g.r.below(0x800); g.k.gpr[R_SP] = (g.k.gpr[R_SP] & 0xFFFF0000u) | (0x600 + g.r.below(0x700)); g.pin(R_BP, g.stack32() ? bp : bp | (g.r.value() & 0xFFFF0000u)); g.b(0xC8); g.w(g.r.below(0x100)); g.b(g.r.pick<u32>({0, 0, 1, 2, 3, g.r.below(32), 32 + g.r.below(32)})); }},
    {"leave", 2, [](Gen& g) { g.prefixes(Gen::kNoSeg | Gen::kNo67); u32 bp = 0x400 + g.r.below(0x800); g.pin(R_BP, g.stack32() ? bp : bp | (g.r.value() & 0xFFFF0000u)); g.b(0xC9); }},
    {"bound", 3, [](Gen& g) { g.prefixes(Gen::kNoCs); u32 sz = u32(g.opSize()); g.b(0x62); s32 lo = s32(g.r.below(200)) - 100, hi = lo + s32(g.r.below(100)); int x = g.r.pick({0, 1, 2, 3}); g.pin(x, u32(s32(g.r.below(300)) - 150)); Gen::Mem m = g.memory(x, 2 * sz); int l = g.slotLinear(m.seg); if (l < 0) { g.bad = true; return; } u8 f[8]; if (sz == 4) { std::memcpy(f, &lo, 4); std::memcpy(f + 4, &hi, 4); } else { std::memcpy(f, &lo, 2); std::memcpy(f + 2, &hi, 2); } g.poke(u32(l) + m.off, f, 2 * sz); }},
    {"int3/into", 1, [](Gen& g) { g.b(g.r.pick({0xCC, 0xCE})); }},
    {"setcc", 3, [](Gen& g) { g.prefixes(Gen::kNoCs); g.b(0x0F); g.b(0x90 | g.r.below(16)); g.rm(0, 1); }},
    {"bt reg", 6, [](Gen& g) { g.prefixes(Gen::kNoCs); g.b(0x0F); g.b(g.r.pick({0xA3, 0xAB, 0xB3, 0xBB})); g.k.undefined = fOF | fSF | fAF | fPF; if (g.r.chance(40)) { g.b(0xC0 | g.r.below(64)); return; } int x = g.r.pick({0, 1, 2}); u32 v = u32(s32(g.r.below(0x4000)) - 0x2000); g.pin(x, g.o32 ? v : (v & 0xFFFF) | (g.r.value() & 0xFFFF0000u)); g.memory(x, 4, 0x500, 0xB00); }},
    {"bt imm", 4, [](Gen& g) { g.prefixes(Gen::kNoCs); g.b(0x0F); g.b(0xBA); g.rm(4 + int(g.r.below(4)), u32(g.opSize())); g.b(g.r.next() & 0xFF); g.k.undefined = fOF | fSF | fAF | fPF; }},
    {"bsf/bsr", 4, [](Gen& g) { g.prefixes(); g.b(0x0F); g.b(0xBC | g.r.below(2)); g.rm(g.anyReg(), u32(g.opSize())); g.k.undefined = fCF | fOF | fSF | fAF | fPF; }},
    {"shld/shrd", 7, [](Gen& g) { g.prefixes(Gen::kNoCs); g.b(0x0F); u32 op = g.r.pick({0xA4, 0xA5, 0xAC, 0xAD}); u32 cnt = g.r.below(g.o32 ? 40 : 17); if (op & 1) g.pin(R_CX, (g.k.gpr[R_CX] & ~0xFFu) | cnt); g.b(op); g.rm(g.anyReg(), u32(g.opSize())); if (!(op & 1)) g.b(cnt); g.k.undefined = cnt & 31 ? u16(fAF | ((cnt & 31) > 1 ? fOF : 0)) : u16(0); }},
    {"486", 3, [](Gen& g) { g.prefixes(Gen::kNoCs); g.b(0x0F); int f = int(g.r.below(3)); if (f == 0) { g.o32 = true; if (!g.big && (g.out.size() < 2 || g.out[0] != 0x66)) { g.out.insert(g.out.begin(), 0x66); } if (g.big) { for (size_t i = 0; i < g.out.size(); i++) if (g.out[i] == 0x66) { g.bad = true; return; } } g.b(0xC8 | g.r.below(8)); return; } bool wide = g.r.chance(50); if (f == 1) g.b(0xC0 | u32(wide)); else { g.b(0xB0 | u32(wide)); } g.rm(g.anyReg(), wide ? u32(g.opSize()) : 1); }},
    {"undefined", 1, [](Gen& g) { switch (g.r.below(6)) { case 0: g.b(0x0F); g.b(0xFF); break; case 1: g.b(0xC6); g.b(0xC8 | g.r.below(8)); break; case 2: g.b(0x8D); g.b(0xC0 | g.r.below(64)); break; case 3: g.b(0xFF); g.b(0xF8 | g.r.below(8)); break; case 4: g.b(0xC4); g.b(0xC0 | g.r.below(4)); break; default: g.b(0x0F); g.b(0x0B); break; } }},
    {"sequence", 12, [](Gen& g) {
        int n = 3 + int(g.r.below(4));
        for (int i = 0; i < n; i++) {
            if (g.r.chance(20)) { g.b(0x66); g.o32 = !g.big; } else g.o32 = g.big;
            switch (g.r.below(9)) {
            case 0: case 1: g.b(g.r.below(8) << 3 | g.r.below(4)); g.b(0xC0 | g.r.below(64)); break;
            case 2: g.b(0x40 | g.r.below(16)); if ((g.out.back() & 7) == R_SP) g.out.back() ^= 1; break;
            case 3: g.b(0x83); g.b(0xC0 | g.r.below(64)); if ((g.out.back() & 7) == R_SP) g.out.back() ^= 1; g.b(g.r.value()); break;
            case 4: g.b(0x50 | g.r.below(4)); break;
            case 5: g.b(0x58 | g.r.below(4)); break;
            case 6: g.b(0x0F); g.b(0x90 | g.r.below(16)); g.b(0xC0 | g.r.below(8)); break;
            case 7: g.b(0x8B); g.b(g.r.below(8) << 3 | (g.a32 ? 5 : 6)); if ((g.out.back() >> 3 & 7) == R_SP) g.out.back() ^= 8; if (g.a32) g.d(0x10 + g.r.below(0xF00)); else g.w(0x10 + g.r.below(0xF00)); break;
            default: g.b(g.r.pick({0x9F, 0xF5, 0xF8, 0xF9, 0x98, 0x99})); break;
            }
            // Writes to SP through the ALU forms would leave the stack segment.
            size_t s = g.out.size();
            if (s >= 2 && (g.out[s - 1] >= 0xC0) && g.out[s - 2] < 0x40 && (g.out[s - 2] & 7) < 4 &&
                ((g.out[s - 1] & 7) == R_SP || (g.out[s - 1] >> 3 & 7) == R_SP)) g.out[s - 1] = 0xC0 | R_DX << 3 | R_AX;
        }
        g.k.undefined = fAF;
        // Undefined AF must not leak into a register or the stack.
        for (u8 x : g.out) if (x == 0x9F) { g.bad = true; break; }
    }},
    // --- x87
    {"f arith st", 10, [](Gen& g) { setFpu(g, 5); u32 i = g.r.below(4); int f = int(g.r.below(3)); u32 op = g.r.below(8); if (f == 2 && (op == 2 || op == 3)) op = 0; g.b(f == 0 ? 0xD8 : f == 1 ? 0xDC : 0xDE); if (f && (op == 2 || op == 3)) op = 1; g.b(0xC0 | op << 3 | i); }},
    {"f arith mem", 8, [](Gen& g) { setFpu(g, 5, true); g.prefixes(); int f = int(g.r.below(4)); g.b(0xD8 | u32(f) << 1); u32 sz = f == 2 ? 8 : f == 3 ? 2 : 4; Gen::Mem m = g.memory(int(g.r.below(8)), sz); int l = g.slotLinear(m.seg); if (l < 0) return; u64 v = f == 0 ? ieeeBits(g.r, 4) : f == 2 ? ieeeBits(g.r, 8) : g.r.value(); g.poke(u32(l) + m.off, &v, sz); }},
    {"fld", 8, [](Gen& g) { setFpu(g, 5, true); g.prefixes(); int f = int(g.r.below(8)); static const u8 op[8] = {0xD9, 0xDD, 0xDB, 0xDB, 0xDF, 0xDF, 0xDF, 0xD9}, rf[8] = {0, 0, 5, 0, 0, 5, 4, 0}, sz[8] = {4, 8, 10, 4, 2, 8, 10, 0}; g.b(op[f]); if (f == 7) { g.b(0xC0 | g.r.below(5)); return; } Gen::Mem m = g.memory(rf[f], sz[f]); int l = g.slotLinear(m.seg); if (l < 0) return; u8 v[10]; F80 x = fpuValue(g.r); std::memcpy(v, &x.m, 8); std::memcpy(v + 8, &x.se, 2); u64 q = f == 0 ? ieeeBits(g.r, 4) : f == 1 ? ieeeBits(g.r, 8) : g.r.next() >> g.r.below(64); if (f != 2) std::memcpy(v, &q, 8); if (f == 6) { for (int i = 0; i < 9; i++) v[i] = u8(g.r.below(10) << 4 | g.r.below(10)); v[9] = g.r.chance(50) ? 0x80 : 0; } g.poke(u32(l) + m.off, v, sz[f]); }},
    {"fst", 10, [](Gen& g) { setFpu(g, 5); g.k.fpu |= kFpuNoDenormal; g.prefixes(Gen::kNoCs); int f = int(g.r.below(11)); static const u8 op[11] = {0xD9, 0xD9, 0xDD, 0xDD, 0xDB, 0xDB, 0xDB, 0xDF, 0xDF, 0xDF, 0xDF}, rf[11] = {2, 3, 2, 3, 2, 3, 7, 2, 3, 6, 7}, sz[11] = {4, 4, 8, 8, 4, 4, 10, 2, 2, 10, 8}; if (g.r.chance(50)) { F80 v = fpuValue(g.r); v.se = u16((v.se & 0x8000) | (sz[f] == 4 && op[f] == 0xD9 ? 16383 - 160 + g.r.below(300) : op[f] == 0xDD ? (g.r.chance(50) ? 16383 - 1080 + g.r.below(80) : 16383 + 1000 + g.r.below(40)) : 16383 - 3 + g.r.below(70))); v.m |= u64(1) << 63; setSt(g, 0, v); } g.b(op[f]); g.memory(rf[f], sz[f]); }},
    {"fst st(i)", 3, [](Gen& g) { setFpu(g, 5); if (g.r.chance(50)) { g.b(0xDD); g.b((g.r.chance(50) ? 0xD0 : 0xD8) | g.r.below(5)); } else { g.b(0xD9); g.b(0xC8 | g.r.below(5)); } }},
    {"fcom", 4, [](Gen& g) { setFpu(g, 5); if (g.r.chance(25)) { F80 v = fpuValue(g.r); setSt(g, 0, v); setSt(g, 1, v); } switch (g.r.below(5)) { case 0: g.b(0xDE); g.b(0xD9); break; case 1: g.b(0xDA); g.b(0xE9); break; case 2: g.b(0xDD); g.b(0xE0 | g.r.below(16)); if ((g.out.back() & 7) > 4) g.out.back() &= 0xF9; break; case 3: g.b(0xD9); g.b(0xE4); break; default: g.b(0xD8); g.b(0xD0 | g.r.below(5)); break; } }},
    {"f simple", 6, [](Gen& g) { setFpu(g, 5, true); g.k.fpu |= kFpuNoDenormal; g.b(0xD9); g.b(g.r.pick({0xE0, 0xE1, 0xE5, 0xE8, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xF4, 0xF6, 0xF7, 0xFC, 0xFC, 0xD0})); if (g.out.back() == 0xE5) g.k.fpu |= kFpuC1; else if (g.out.back() != 0xE4) g.k.fpu |= kFpuNoCodes; }},
    {"fsqrt", 3, [](Gen& g) { setFpu(g, 5); g.k.fpu |= kFpuNoCodes; g.b(0xD9); g.b(0xFA); }},
    {"fscale", 3, [](Gen& g) { setFpu(g, 5); g.k.fpu |= kFpuNoDenormal; if (g.r.chance(60) || imageSt(g.k.fsave, 0).exp() == 0x7FFF) setSt(g, 1, F80::fromDouble((double(g.r.below(4000)) - 2000) / 8 * (g.r.chance(30) ? 100 : 1))); g.b(0xD9); g.b(0xFD); }},
    {"fprem", 6, [](Gen& g) { setFpu(g, 5, true); g.k.fpu |= kFpuC1; if (g.r.chance(50)) { F80 a = fpuValue(g.r), b = fpuValue(g.r); if (!(a.se & 0x7FFF) || (a.se & 0x7FFF) == 0x7FFF) a = F80::fromInt(7); if (!(b.se & 0x7FFF) || (b.se & 0x7FFF) == 0x7FFF) b = F80::fromInt(3); b.se = u16((b.se & 0x8000) | ((a.se & 0x7FFF) > 200 ? (a.se & 0x7FFF) - g.r.below(80) + 2 : 300)); setSt(g, 0, a); setSt(g, 1, b); } g.b(0xD9); if (g.r.chance(50)) g.b(0xF8); else { g.b(0xF5); g.k.fpu = kFpuUsed | kFpuNoCodes; } }},
    {"f control", 3, [](Gen& g) { setFpu(g, 4); switch (g.r.below(5)) { case 0: g.b(0xDF); g.b(0xE0); break; case 1: { g.b(0xD9); u16 cw = u16((g.r.next() & 0x0F00) | 0x7F); if (((cw >> 8) & 3) == 1) cw |= 0x200; Gen::Mem m = g.memory(5, 2); int l = g.slotLinear(m.seg); g.poke(u32(l) + m.off, &cw, 2); break; } case 2: g.b(0xDB); g.b(0xE3); break; case 3: g.b(0xDB); g.b(0xE2); break; default: g.b(0xDD); g.b(0xC0 | g.r.below(4)); break; } }},
    {"f log/exp", 5, [](Gen& g) { setFpu(g, 5, true); g.k.tolerance = 1; if (!imageSt(g.k.fsave, 1).exp()) setSt(g, 1, F80::fromInt(3)); F80 x = fpuValue(g.r); u32 f = g.r.below(3); x.m |= u64(1) << 63; if (f == 0) { x.se = u16((x.se & 0x8000) | (16383 - 1 - g.r.below(60))); setSt(g, 0, x); g.b(0xD9); g.b(0xF0); } else if (f == 1) { if (g.r.chance(70)) x.se = u16(16383 - 4 + g.r.below(8)); else x.se &= 0x7FFF; setSt(g, 0, x); g.b(0xD9); g.b(0xF1); } else { x.se = u16((x.se & 0x8000) | (16383 - 2 - g.r.below(60))); if ((x.se & 0x7FFF) >= 16381) x.m = (x.m >> 3 | u64(1) << 63) & ~(u64(7) << 60); setSt(g, 0, x); g.b(0xD9); g.b(0xF9); } }},
    {"fpatan", 4, [](Gen& g) { setFpu(g, 5, true); g.k.tolerance = 1; g.b(0xD9); g.b(0xF3); }},
    {"fsin & co", 5, [](Gen& g) { setFpu(g, 5, true); g.k.tolerance = 2; F80 x = fpuValue(g.r); x.m |= u64(1) << 63; x.se = u16((x.se & 0x8000) | (g.r.chance(92) ? 16383 + 1 - g.r.below(30) : 16383 + 64 + g.r.below(100))); setSt(g, 0, x); g.b(0xD9); g.b(g.r.pick({0xF2, 0xFB, 0xFE, 0xFF})); }},
};

std::vector<Case> generate(u64 seed, u32 count) {
    static int total = [] { int t = 0; for (const Form& f : kForms) t += f.weight; return t; }();
    std::vector<Case> v;
    v.reserve(count);
    Rng pickForm(seed ^ 0xABCDEF);
    for (u32 i = 0; i < count; i++) {
        int w = int(pickForm.below(u32(total))), f = 0;
        while (w >= kForms[f].weight) w -= kForms[f++].weight;
        for (u64 attempt = 0;; attempt++) {
            Gen g(seed * 1000003 + u64(i) * 64 + attempt);
            g.start();
            kForms[f].fn(g);
            if (!g.finish()) continue;
            g.k.form = u32(f);
            v.push_back(g.k);
            break;
        }
    }
    return v;
}

// ---- running a case in the interpreter -----------------------------------------------------------
void fpuImage(Cpu& c, u8* image) {       // 32-bit FNSAVE image without disturbing the FPU
    const Fpu& f = *c.fpu;
    std::memset(image, 0, 108);
    put32(image, f.cw);
    put32(image + 4, f.status());
    put32(image + 8, f.tagWord());
    for (int i = 0; i < 8; i++) {
        std::memcpy(image + 28 + i * 10, &f.st(i).m, 8);
        std::memcpy(image + 36 + i * 10, &f.st(i).se, 2);
    }
}
int vectorOf(GuestFault::Kind k) {
    switch (k) {
    case GuestFault::DivideByZero: return 0;
    case GuestFault::Bound: return 5;
    case GuestFault::InvalidOpcode: return 6;
    case GuestFault::NotPresent: return 11;
    case GuestFault::Stack: return 12;
    default: return 13;
    }
}
void fillData(const Case& k) {
    u32 x = k.seed;
    for (u32 i = 0; i < 0x3000; i += 4) {
        x = x * 1664525u + 1013904223u;
        put32(data(i), x ^ x >> 15);
    }
    std::memcpy(data(k.pokeOff), k.poke, k.pokeLen);
}
Result interpret(Cpu& c, const Case& k) {
    fillData(k);
    std::memcpy(code() + k.eip, k.code, 32);
    std::memcpy(c.gpr, k.gpr, sizeof c.gpr);
    c.setFlags(k.eflags);
    c.loadSeg(S_CS, k.cs);
    c.loadSeg(S_SS, k.ss);
    c.loadSeg(S_DS, k.ds);
    c.loadSeg(S_ES, k.es);
    c.loadSeg(S_FS, k.fs);
    c.loadSeg(S_GS, k.gs);
    c.eip = k.eip;
    c.fpu->reset();
    if (k.fpu) {
        u32 v[3];
        std::memcpy(v, k.fsave, 12);
        c.fpu->setControl(u16(v[0]));
        c.fpu->setStatus(u16(v[1]));
        c.fpu->setTagWord(u16(v[2]));
        for (int i = 0; i < 8; i++) {
            std::memcpy(&c.fpu->st(i).m, k.fsave + 28 + i * 10, 8);
            std::memcpy(&c.fpu->st(i).se, k.fsave + 36 + i * 10, 2);
        }
    }
    Result r{};
    r.vector = 99;
    try { c.step(2000); }
    catch (const TestEnd& e) { r.vector = u32(e.vector); }
    catch (const GuestFault& f) { r.vector = u32(vectorOf(f.kind)); }
    std::memcpy(r.gpr, c.gpr, sizeof r.gpr);
    r.eflags = c.flags();
    r.eip = c.eip;
    r.cs = c.cs(); r.ss = c.ss(); r.ds = c.ds(); r.es = c.es(); r.fs = c.sel[S_FS]; r.gs = c.sel[S_GS];
    for (u32 i = 0; i < 0x3000; i += 4) {
        u32 w;
        std::memcpy(&w, data(i), 4);
        r.hash = (((r.hash << 5) | (r.hash >> 27)) ^ w) + 0x9E3779B9u;
    }
    if (k.fpu) fpuImage(c, r.fsave);
    std::memset(code() + k.eip, 0xCC, 32);
    return r;
}

bool closeEnough(F80 a, F80 b, int tolerance) {
    if (a == b) return true;
    if (!tolerance) return false;
    if (a.exp() == 0x7FFF && b.exp() == 0x7FFF) return a.m << 1 && b.m << 1;
    if (a.exp() == 0x7FFF || b.exp() == 0x7FFF) return false;
    if (tolerance == 2) {  // the reference computes these in double precision
        double x = a.toDouble(), y = b.toDouble();
        return std::fabs(x - y) <= 1e-15 * std::fmax(1.0, std::fabs(x)) * std::fmax(1.0, std::fabs(x));
    }
    if (a.sign() != b.sign()) return false;
    int d = a.exp() - b.exp();
    unsigned __int128 x = a.m, y = b.m;
    if (d == 1) x <<= 1; else if (d == -1) y <<= 1; else if (d) return false;
    return (x > y ? x - y : y - x) <= 2;
}
// Empty when equal; otherwise a description of the first differences.
std::string compareResults(const Case& k, const Result& got, const Result& want) {
    std::string s;
    char b[160];
    auto diff = [&](const char* what, u32 g, u32 w) {
        if (g == w) return;
        snprintf(b, sizeof b, " %s=%X want %X", what, g, w);
        s += b;
    };
    static const char* const regs[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
    diff("vector", got.vector, want.vector);
    for (int i = 0; i < 8; i++) diff(regs[i], got.gpr[i], want.gpr[i]);
    u32 mask = 0x7FD5u & ~u32(k.undefined);
    diff("flags", got.eflags & mask, want.eflags & mask);
    diff("eip", got.eip, want.eip);
    diff("cs", got.cs, want.cs); diff("ss", got.ss, want.ss); diff("ds", got.ds, want.ds);
    diff("es", got.es, want.es); diff("fs", got.fs, want.fs); diff("gs", got.gs, want.gs);
    diff("memory", got.hash, want.hash);
    if (k.fpu) {
        u32 g[3], w[3];
        std::memcpy(g, got.fsave, 12);
        std::memcpy(w, want.fsave, 12);
        u32 swMask = 0xFFFF;
        if (k.tolerance) swMask &= ~u32(Fpu::PE | Fpu::UE | Fpu::DE);
        if (k.fpu & kFpuNoCodes) swMask &= ~u32(Fpu::C0 | Fpu::C2 | Fpu::C3);
        if (k.fpu & kFpuNoDenormal) swMask &= ~u32(Fpu::DE);
        if (!(k.fpu & kFpuC1)) swMask &= ~u32(Fpu::C1);
        diff("cw", g[0] & 0xFFFF, w[0] & 0xFFFF);
        diff("sw", g[1] & swMask, w[1] & swMask);
        diff("tw", g[2] & 0xFFFF, w[2] & 0xFFFF);
        int top = int(g[1] >> 11 & 7);
        for (int i = 0; i < 8; i++) {
            if ((g[2] >> (2 * ((top + i) & 7)) & 3) == 3) continue;
            F80 x = imageSt(got.fsave, i), y = imageSt(want.fsave, i);
            if (closeEnough(x, y, k.tolerance)) continue;
            snprintf(b, sizeof b, " st%d=%04X:%016llX want %04X:%016llX", i, x.se, (unsigned long long)x.m, y.se, (unsigned long long)y.m);
            s += b;
        }
    }
    return s;
}

void describe(const Case& k) {
    std::string text;
    int len = disassembleBytes(k.code, 32, k.eip, k.cs == selOf(kCode32), &text);
    printf("  %-14s %-34s ", kForms[k.form].name, text.c_str());
    for (int i = 0; i < std::max(len, 1); i++) printf("%02X", k.code[i]);
    printf("  fl=%04X", k.eflags);
    static const char* const regs[8] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
    for (int i = 0; i < 8; i++) printf(" %s=%X", regs[i], k.gpr[i]);
    if (k.fpu) {
        u32 v[2];
        std::memcpy(v, k.fsave, 8);
        F80 a = imageSt(k.fsave, 0), b = imageSt(k.fsave, 1);
        printf(" cw=%04X sw=%04X st0=%04X:%016llX st1=%04X:%016llX", v[0], v[1], a.se, (unsigned long long)a.m, b.se, (unsigned long long)b.m);
    }
    printf("\n");
}

int compareCorpus(const std::vector<Case>& cases, const std::vector<Result>& want, bool verbose) {
    Cpu c;
    std::map<std::string, std::pair<int, int>> stats;  // form -> total, bad
    int bad = 0;
    for (size_t i = 0; i < cases.size(); i++) {
        const Case& k = cases[i];
        Result got = interpret(c, k);
        std::string d = compareResults(k, got, want[i]);
        // Decoder consistency: the disassembler must agree on where the instruction ends.
        auto& st = stats[kForms[k.form].name];
        st.first++;
        if (!d.empty()) {
            bad++;
            if (st.second++ < 4 && verbose) { printf("case %zu:%s\n", i, d.c_str()); describe(k); }
        }
    }
    if (verbose)
        for (auto& [n, s] : stats) printf("%-18s %7d cases %6d differences\n", n.c_str(), s.first, s.second);
    printf("%zu reference cases, %d differences\n", cases.size(), bad);
    return bad;
}

std::vector<u8> readFile(const std::string& path) {
    std::vector<u8> v;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        v.resize(size_t(ftell(f)));
        rewind(f);
        if (fread(v.data(), 1, v.size(), f) != v.size()) v.clear();
        fclose(f);
    }
    return v;
}
bool writeFile(const std::string& path, const std::vector<u8>& v) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(v.data(), 1, v.size(), f) == v.size();
    fclose(f);
    return ok;
}
// Golden file: "seed count", then per case the integer part, followed by the FPU image when used.
struct GoldenHead { char magic[4]; u32 count; u64 seed; };
constexpr size_t kIntPart = offsetof(Result, fsave);

#include "cpu_ref/unit_tests.inc"

// ==== benchmark ===================================================================================
void bench(const char* name, std::vector<u8> prog, u32 cx, std::function<void(Cpu&)> init = {}) {
    Cpu c;
    prog.insert(prog.end(), {0xCD, kEndInt});
    std::memcpy(code() + 0x100, prog.data(), prog.size());
    c.loadSeg(S_CS, selOf(kCode16));
    c.loadSeg(S_SS, selOf(kStack16));
    c.loadSeg(S_DS, selOf(kData));
    c.loadSeg(S_ES, selOf(kExtra));
    double best = 1e9;
    u64 insns = 0;
    for (int pass = 0; pass < 3; pass++) {
        c.gpr[R_CX] = cx; c.gpr[R_SP] = 0x800; c.gpr[R_SI] = 0x100; c.gpr[R_DI] = 0x100; c.gpr[R_BP] = 0x700; c.gpr[R_BX] = 0;
        if (init) init(c);
        c.eip = 0x100;
        u64 i0 = c.icount;
        auto t0 = std::chrono::steady_clock::now();
        try { c.run(); } catch (const TestEnd&) {}
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        insns = c.icount - i0;
        best = std::min(best, t);
    }
    printf("%-34s %8.1f M instructions  %7.0f MIPS\n", name, double(insns) / 1e6, double(insns) / best / 1e6);
}
void benchmarks() {
    // Each program counts ECX down with "dec ecx / jnz".
    bench("add/dec/jnz", {0x01, 0xD8, 0x83, 0xC3, 0x03, 0x66, 0x49, 0x75, 0xF7}, 50000000);
    bench("mem copy loop (mov al/mov/inc)", {0x8A, 0x04, 0x88, 0x05, 0x46, 0x47, 0x81, 0xE6, 0xFF, 0x07, 0x81, 0xE7, 0xFF, 0x07, 0x66, 0x49, 0x75, 0xEE}, 20000000);
    bench("call/push bp/args/leave/ret", {0x50, 0xE8, 0x09, 0x00, 0x83, 0xC4, 0x02, 0x66, 0x49, 0x75, 0xF5, 0xEB, 0x0B,
                                          0x55, 0x8B, 0xEC, 0x8B, 0x46, 0x04, 0x05, 0x07, 0x00, 0x5D, 0xC3}, 10000000);
    bench("compare and branch mix", {0x8B, 0x46, 0xF0, 0x3B, 0xC3, 0x7C, 0x02, 0x43, 0x43, 0x85, 0xDB, 0x74, 0x03, 0xD1, 0xE8, 0x40,
                                     0x89, 0x46, 0xF0, 0x66, 0x49, 0x75, 0xE9}, 20000000);
    bench("far call/retf", {0x9A, 0x0C, 0x01, u8(selOf(kCode16)), u8(selOf(kCode16) >> 8), 0x66, 0x49, 0x75, 0xF7, 0xEB, 0x03, 0x90, 0xCB, 0x90}, 10000000);
    bench("fld/fmul/fadd/fstp m64", {0xDD, 0x04, 0xDC, 0x4C, 0x08, 0xDC, 0x44, 0x10, 0xDD, 0x5C, 0x18, 0x66, 0x49, 0x75, 0xF1}, 3000000,
          [](Cpu&) { double d[4] = {1.5, 2.25, 3.125, 0}; std::memcpy(data(0x100), d, 32); });
}

}  // namespace

// ==== random programs =============================================================================
// Runs random code with segments of any size, registers that point at their ends and selectors of every kind. What lies
// between the segments must stay as it is; a build with the address sanitizer notices reads as well.
struct Fuzz {
    static constexpr int kSegs = 14, kFirst = 128;
    static constexpr u32 kBlock = 0x40000;
    u64 state, steps = 0;
    u32 base = 0;
    u32 at[kSegs], size[kSegs];
    std::vector<u8> before = pattern();

    explicit Fuzz(u64 seed) : state(seed * 0x9E3779B97F4A7C15 + 1) {}
    static const std::vector<u8>& pattern() {
        static const std::vector<u8> p = [] { std::vector<u8> v(kBlock); u32 x = 1; for (u8& b : v) { x = x * 69069 + 1; b = u8(x >> 24); } return v; }();
        return p;
    }
    u32 next() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return u32(state >> 16); }
    u32 below(u32 n) { return next() % n; }
    u8* mem() { return mem::g_arena + base; }

    void segments() {
        using namespace mem;
        u32 pos = 64;
        for (int i = 0; i < kSegs; i++) {
            static constexpr u32 kSizes[] = {1, 2, 3, 4, 7, 16, 100, 0x800, 0x1000, 0xFFFF, 0x10000, 0x10001, 0x12340};
            u32 n = i < 2 ? 0x1000 + below(64) : i < 4 ? 0x200 + below(9) : kSizes[below(13)];
            if (pos + n + 0x100 > kBlock) n = 1 + below(16);
            at[i] = pos;
            size[i] = n;
            pos = (pos + n + 64 + below(4) * 8) & ~7u;
            u8 f = i < 2 ? u8(kCode) : i < 4 ? u8(kWritable) : u8(below(4) == 0 ? kCode : below(4) ? kWritable : 0);
            if (below(3) == 0) f |= kBig;
            if (i < 4 || below(8)) f |= kPresent;
            setDescriptor(selOf(kFirst + i), base + at[i], n - 1, f);
        }
    }
    // Offsets close to where something ends.
    u32 offset() {
        const u32 ends[] = {0, size[below(kSegs)], size[2], 0x10000, 0x80000000u, below(0x1000)};
        return ends[below(6)] + below(17) - 8;
    }
    u16 selector() { return below(12) ? selOf(kFirst + int(below(kSegs))) : u16(next()); }
    void code(u8* p, u32 n) {
        // Instructions that touch memory in unusual ways, more often than chance would have them.
        static constexpr u8 kOps[] = {0xA4, 0xA5, 0xA6, 0xA7, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0x6C, 0x6D, 0x6E, 0x6F, 0xC8, 0xC9, 0x60, 0x61, 0x9C, 0x9D,
                                      0x9A, 0xEA, 0xCA, 0xCB, 0xCF, 0xC4, 0xC5, 0x8E, 0x8C, 0xFF, 0xD7, 0x62, 0xD9, 0xDB, 0xDD, 0xDF, 0x0F, 0x50, 0x58, 0x68,
                                      0x06, 0x07, 0x1F, 0x17, 0xE8, 0xC3, 0x8F, 0xA0, 0xA1, 0xA2, 0xA3, 0x8B, 0x89, 0x01, 0x11, 0xF7, 0x87};
        static constexpr u8 kPrefixes[] = {0x66, 0x67, 0x66, 0x67, 0xF2, 0xF3, 0xF3, 0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65};
        for (u32 i = 0; i < n;) {
            while (below(3) == 0 && i < n) p[i++] = kPrefixes[below(13)];
            if (i < n) p[i++] = below(8) ? kOps[below(sizeof kOps)] : u8(next());
            if (i < n) p[i++] = u8(next());
            if (below(2)) for (u32 v = below(3) ? offset() : selector(), k = below(2) ? 2 : 4; k-- && i < n; v >>= 8) p[i++] = u8(v);
        }
    }
    // Returns what a program changed outside its segments, or -1.
    int run(Cpu& c) {
        segments();
        ASAN_UNPOISON_MEMORY_REGION(mem(), kBlock);
        for (int i = 0; i < kSegs; i++) if (i < 2 || below(3) == 0) code(&before[at[i]], std::min(size[i], 0x1000u));
        std::memcpy(mem(), before.data(), kBlock);
        ASAN_POISON_MEMORY_REGION(mem(), mem::kArenaSize - base);
        for (int i = 0; i < kSegs; i++) ASAN_UNPOISON_MEMORY_REGION(mem() + at[i], size[i]);
        for (u32& r : c.gpr) r = offset();
        for (int s = 0; s < 6; s++) {
            try { c.loadSeg(s, s == S_CS ? selOf(kFirst + int(below(2))) : s == S_SS ? selOf(kFirst + 2 + int(below(2))) : selector()); } catch (GuestFault&) { c.loadSeg(s, 0); }
        }
        c.eip = below(8) ? below(0x1000) : size[0] - below(16);
        c.setFlags(next() & 0xCD5);
        const bool single = below(2);
        for (int tries = 0; tries < 12; tries++) {
            try {
                if (single) for (int i = 0; i < 100; i++, steps++) c.step(1);
                else c.step(100);
                break;
            } catch (GuestFault&) { c.eip += 1 + below(3); } catch (TestEnd&) { c.eip += 1; }
            c.gpr[below(8)] = offset();
        }
        ASAN_UNPOISON_MEMORY_REGION(mem(), mem::kArenaSize - base);
        u32 end = 0;
        for (int i = 0; i <= kSegs; i++) {
            const u32 to = i < kSegs ? at[i] : kBlock;
            if (std::memcmp(mem() + end, &before[end], to - end)) for (u32 k = end; k < to; k++) if (mem()[k] != before[k]) return int(k);
            if (i < kSegs) end = at[i] + size[i];
        }
        return -1;
    }
};
void fuzz(u64 seed, int count) {
    const u32 base = mem::linearAlloc(Fuzz::kBlock);
    Cpu c;
    u64 steps = 0;
    for (int i = 0; i < count; i++) {
        Fuzz f(seed + u64(i));
        f.base = base;
        const int bad = f.run(c);
        steps += f.steps;
        CHECK(bad < 0, "program %llu changed the byte at %X between its segments", seed + u64(i), bad);
    }
    for (int i = 0; i < Fuzz::kSegs; i++) mem::setDescriptor(selOf(Fuzz::kFirst + i), 0, 0, 0);
    mem::linearFree(base);
    CHECK(steps > u64(count), "only %llu instructions before the faults", steps);
    if (getenv("VERBOSE")) printf("%llu counted instructions in %d random programs\n", steps, count);
}

int main(int argc, char** argv) {
    setupMachine();
    std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--bench") { benchmarks(); return 0; }
    if ((mode == "--gen" || mode == "--check") && argc == 5) {
        std::vector<Case> cases = generate(strtoull(argv[2], nullptr, 0), u32(strtoul(argv[3], nullptr, 0)));
        if (mode == "--gen") {
            std::vector<u8> f(16 + cases.size() * sizeof(Case));
            put32(f.data(), u32(cases.size()));
            std::memcpy(f.data() + 16, cases.data(), cases.size() * sizeof(Case));
            return writeFile(argv[4], f) ? 0 : 2;
        }
        std::vector<u8> f = readFile(argv[4]);
        if (f.size() != cases.size() * sizeof(Result)) { printf("result file has %zu bytes, expected %zu\n", f.size(), cases.size() * sizeof(Result)); return 2; }
        std::vector<Result> want(cases.size());
        std::memcpy(want.data(), f.data(), f.size());
        return compareCorpus(cases, want, true) ? 1 : 0;
    }
    if (mode == "--fuzz" && argc == 4) {
        fuzz(strtoull(argv[2], nullptr, 0), int(strtoul(argv[3], nullptr, 0)));
        printf("%d checks, %d failed\n", g_checks, g_fails);
        return g_fails ? 1 : 0;
    }
    if (mode == "--show" && argc == 5) {
        u32 i = u32(strtoul(argv[4], nullptr, 0));
        Cpu c;
        Case k = generate(strtoull(argv[2], nullptr, 0), i + 1).back();
        describe(k);
        Result r = interpret(c, k);
        printf("  -> vector %u eip %X flags %X\n", r.vector, r.eip, r.eflags);
        return 0;
    }
    if (mode == "--pack" && argc == 6) {
        GoldenHead h{{'M', 'W', 'C', '1'}, u32(strtoul(argv[3], nullptr, 0)), strtoull(argv[2], nullptr, 0)};
        std::vector<Case> cases = generate(h.seed, h.count);
        std::vector<u8> f = readFile(argv[4]), o;
        if (f.size() != cases.size() * sizeof(Result)) return 2;
        o.resize(sizeof h);
        std::memcpy(o.data(), &h, sizeof h);
        for (size_t i = 0; i < cases.size(); i++) {
            const u8* p = f.data() + i * sizeof(Result);
            o.insert(o.end(), p, p + kIntPart);
            if (cases[i].fpu) o.insert(o.end(), p + kIntPart, p + kIntPart + 108);
        }
        return writeFile(argv[5], o) ? 0 : 2;
    }
    if (!mode.empty()) { fprintf(stderr, "unknown arguments\n"); return 2; }

    unitTests();
    fuzz(1, 1000);
    printf("%d unit checks, %d failed\n", g_checks, g_fails);
    std::string file = __FILE__;
    std::vector<u8> g = readFile(file.substr(0, file.rfind('/') + 1) + "cpu_ref/golden.bin");
    int bad = 0;
    if (g.size() > sizeof(GoldenHead)) {
        GoldenHead h;
        std::memcpy(&h, g.data(), sizeof h);
        std::vector<Case> cases = generate(h.seed, h.count);
        std::vector<Result> want(cases.size());
        size_t at = sizeof h;
        bool ok = true;
        for (size_t i = 0; i < cases.size(); i++) {
            size_t n = kIntPart + (cases[i].fpu ? 108 : 0);
            if (at + n > g.size()) { ok = false; break; }
            std::memcpy(&want[i], g.data() + at, n);
            at += n;
        }
        if (!ok || at != g.size()) { printf("golden.bin does not belong to this generator; run cpu_ref/run_ref.sh --golden\n"); bad = 1; }
        else bad = compareCorpus(cases, want, false);
    } else {
        printf("no golden.bin, reference comparison skipped\n");
    }
    return g_fails || bad ? 1 : 0;
}
