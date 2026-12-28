// 80386 interpreter. Every opcode is a small function that ends in a guaranteed tail call to the next
// one ("threaded code"): the compiler keeps the machine state below in registers for the whole run and
// each handler gets its own indirect branch, which is what makes this fast.
//
// Handler state:
//   c    guest CPU (general registers and flags live in memory there)
//   x    per-run context, see Ctx
//   p    host address of the opcode byte (prefixes already consumed)
//   end  highest instruction start that needs no "does it fit into CS" check
//   n    instructions left before control returns to execute()
//   st   prefix state of the current instruction, defaults in the upper half
//
// Faults are C++ exceptions. x.start always designates the current instruction, so execute() can restore
// CS:IP no matter how deep the throw happened; handlers only have to make sure that they touch guest
// registers after the last thing that can throw.
#include "core/cpu.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <type_traits>

#include "common/guestclock.h"
#include "common/log.h"
#include "core/cpu_internal.h"
#include "core/disasm.h"
#include "core/fpu.h"

using namespace cpudetail;

CpuFaultHook g_cpuFaultHook = nullptr;

namespace {

// ---- run context ---------------------------------------------------------------------------------
enum : u32 {
    kO32 = 1,        // operand size
    kA32 = 2,        // address size
    kRepNe = 4,
    kRepE = 8,
    kSegShift = 4,   // override segment in bits 4..6
    kSegOvr = 0x80,
};
constexpr u32 kTailZone = 32;       // no instruction incl. tolerated prefixes is longer than this
constexpr u64 kChunk = 4096;        // instructions between unconditional polls

struct Ctx {
    const u8* code = nullptr;       // host address of CS:0
    const u8* start = nullptr;      // first byte of the current instruction, prefixes included
    const u8* end = nullptr;
    u64 bytes = 0;                  // accessible bytes in CS
    u64 synced = 0;                 // value of n when c.icount was last brought up to date
    u64 left = 0;                   // n when the handlers returned
    u32 st0 = 0;                    // default prefix state for CS
    u32 tailOk = 0;                 // bit k: the instruction k+1 bytes before the end of CS fits
    bool trap = false;              // host-return trap reached
    bool inHost = false;            // native code is running; CS:IP belong to it

    void load(const Cpu& c) {
        const Cpu::SegCache& g = c.seg[S_CS];
        bytes = u64(g.limit) + (g.flags & 1u);
        // Decoding may look a few bytes ahead; keep that inside the arena.
        u64 room = mem::kArenaSize - kTailZone > g.base ? mem::kArenaSize - kTailZone - g.base : 0;
        if (bytes > room) bytes = room;
        code = mem::g_arena + g.base;
        end = reinterpret_cast<const u8*>(reinterpret_cast<uintptr_t>(code) + bytes - kTailZone);
        u32 d = g.flags & mem::kBig ? kO32 | kA32 : 0;
        st0 = d | d << 16;
        tailOk = 0;
    }
};

#define OP __attribute__((preserve_none)) void
#define ARGS Cpu &c, Ctx &x, const u8 *p, const u8 *end, u64 n, u32 st
#define PASS c, x, p, end, n, st
#define TAIL [[clang::musttail]] return
using Fn = __attribute__((preserve_none)) void (*)(ARGS);

extern const std::array<std::array<Fn, 256>, 4> kOps;
extern const std::array<std::array<Fn, 256>, 4> kOps0F;

OP leave(ARGS) {
    x.left = n;
    c.eip = u32(p - x.code);
}
OP nearEnd(ARGS);

#define DISPATCH() TAIL kOps[st & 3][*p](PASS)
#define NEXT(np)                                          \
    do {                                                  \
        p = (np);                                         \
        if (--n == 0) [[unlikely]] TAIL leave(PASS);      \
        if (p > end) [[unlikely]] TAIL nearEnd(PASS);     \
        x.start = p;                                      \
        st = (st & 0xFFFF0000u) | st >> 16;               \
        DISPATCH();                                       \
    } while (0)
// Taken branch: the place where another thread's request for attention is noticed.
#define JUMP(np)                                                                    \
    do {                                                                            \
        if (c.poll.load(std::memory_order_relaxed)) [[unlikely]] { p = (np); --n; TAIL leave(PASS); }               \
        NEXT(np);                                                                   \
    } while (0)
// After anything that may have changed CS or its descriptor.
#define RELOAD()                                          \
    do {                                                  \
        x.load(c);                                        \
        end = x.end;                                      \
        st = x.st0;                                       \
        p = x.code + c.eip;                               \
        x.start = p;                                      \
    } while (0)

OP begin(ARGS) {
    x.start = p;
    if (p > end) [[unlikely]] TAIL nearEnd(PASS);
    DISPATCH();
}

[[noreturn, gnu::cold, gnu::noinline]] void badIp(Cpu& c, u32 ip) {
    raise(GuestFault::GP, c.sel[S_CS], ip, "execution beyond the code segment limit");
}
[[noreturn, gnu::cold, gnu::noinline]] void undefined() {
    raise(GuestFault::InvalidOpcode, 0, 0, "invalid opcode");
}
[[noreturn, gnu::cold, gnu::noinline]] void privileged() {
    raise(GuestFault::GP, 0, 0, "privileged instruction");
}
[[noreturn, gnu::cold, gnu::noinline]] void divideError() {
    raise(GuestFault::DivideByZero, 0, 0, "divide error");
}

// The last bytes of a code segment: make sure the instruction does not run over the limit.
OP nearEnd(ARGS) {
    u64 ip = u64(p - x.code);
    if (ip >= x.bytes) {
        // A bad jump is reported at the jump. Straight-line execution over the end is reported there.
        if (p > x.start && p - x.start <= 15 &&
            disassembleBytes(x.start, 15, 0, x.st0 & kO32, nullptr) == p - x.start) x.start = p;
        badIp(c, u32(ip));
    }
    x.start = p;
    u32 avail = u32(x.bytes - ip);
    if (!(x.tailOk >> (avail - 1) & 1)) {
        int len = disassembleBytes(p, avail, u32(ip), x.st0 & kO32, nullptr);
        if (len == 0) badIp(c, u32(ip));
        x.tailOk |= 1u << (avail - 1);
    }
    st = (st & 0xFFFF0000u) | st >> 16;
    DISPATCH();
}

// ---- registers and flags -------------------------------------------------------------------------
template <class T> MW_AI T fetch(const u8* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
template <class T> MW_AI T reg(const Cpu& c, int i) {
    if constexpr (sizeof(T) == 1) return reinterpret_cast<const u8*>(&c.gpr[i & 3])[i >> 2 & 1];
    else return fetch<T>(reinterpret_cast<const u8*>(&c.gpr[i]));
}
template <class T> MW_AI void setReg(Cpu& c, int i, T v) {
    if constexpr (sizeof(T) == 1) reinterpret_cast<u8*>(&c.gpr[i & 3])[i >> 2 & 1] = v;
    else std::memcpy(&c.gpr[i], &v, sizeof v);
}
// Index and count registers: the address size decides how much of them is used and updated.
template <bool A> MW_AI u32 areg(const Cpu& c, int i) { return A ? c.gpr[i] : u16(c.gpr[i]); }
template <bool A> MW_AI void setAreg(Cpu& c, int i, u32 v) {
    if constexpr (A) c.gpr[i] = v;
    else c.set16(i, u16(v));
}

template <class T> constexpr int kBits = int(sizeof(T) * 8);
template <class T> MW_AI bool msb(T v) { return v >> (kBits<T> - 1) & 1; }
template <class T> MW_AI u32 sext(T v) { return u32(s32(std::make_signed_t<T>(v))); }

template <class T> MW_AI void setSZP(Cpu& c, T r) {
    c.flagRes = sext(r);
    c.flagPar = u8(r);
}
template <class T> MW_AI void setFl(Cpu& c, T r, bool cf, bool of, bool af) {
    setSZP(c, r);
    c.cf = cf;
    c.of = of;
    c.af = af;
}
// Results never leave flagRes == 0 with flagPar != 0, so setFlags() uses that combination for the state
// "ZF and SF both set", which only POPF/SAHF/IRET can create: bit 1 of flagPar is then SF.
MW_AI bool zf(const Cpu& c) { return c.flagRes == 0; }
MW_AI bool sf(const Cpu& c) { return (c.flagRes >> 31) | (u32(c.flagRes == 0) & (c.flagPar >> 1)); }
MW_AI bool pf(const Cpu& c) { return 0x9669 >> ((c.flagPar ^ c.flagPar >> 4) & 15) & 1; }

void setStatusFlags(Cpu& c, bool s, bool z, bool a, bool p, bool cy) {
    if (z) { c.flagRes = 0; c.flagPar = u8(s ? (p ? 3 : 2) : (p ? 0 : 1)); }
    else { c.flagRes = s ? 0x80000000u : 1u; c.flagPar = p ? 0 : 1; }
    c.af = a;
    c.cf = cy;
}
void setZF(Cpu& c, bool z) { setStatusFlags(c, sf(c), z, c.af, pf(c), c.cf); }

template <int CC> MW_AI bool cond(const Cpu& c) {
    bool r;
    if constexpr (CC >> 1 == 0) r = c.of;
    else if constexpr (CC >> 1 == 1) r = c.cf;
    else if constexpr (CC >> 1 == 2) r = zf(c);
    else if constexpr (CC >> 1 == 3) r = c.cf || zf(c);
    else if constexpr (CC >> 1 == 4) r = sf(c);
    else if constexpr (CC >> 1 == 5) r = pf(c);
    else if constexpr (CC >> 1 == 6) r = sf(c) != c.of;
    else r = zf(c) || sf(c) != c.of;
    return r != bool(CC & 1);
}

// ---- ALU -----------------------------------------------------------------------------------------
struct Add {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) {
        T r = T(a + b);
        setFl(c, r, r < a, msb(T((a ^ r) & (b ^ r))), (a ^ b ^ r) >> 4 & 1);
        return r;
    }
};
struct Adc {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) {
        u64 w = u64(a) + b + c.cf;
        T r = T(w);
        setFl(c, r, w >> kBits<T> & 1, msb(T((a ^ r) & (b ^ r))), (a ^ b ^ r) >> 4 & 1);
        return r;
    }
};
struct Sub {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) {
        T r = T(a - b);
        setFl(c, r, a < b, msb(T((a ^ b) & (a ^ r))), (a ^ b ^ r) >> 4 & 1);
        return r;
    }
};
struct Sbb {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) {
        u64 w = u64(a) - b - c.cf;
        T r = T(w);
        setFl(c, r, w >> kBits<T> & 1, msb(T((a ^ b) & (a ^ r))), (a ^ b ^ r) >> 4 & 1);
        return r;
    }
};
struct Cmp {
    static constexpr bool kWrite = false;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) { return Sub::f<T>(c, a, b); }
};
struct And {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) { T r = a & b; setFl(c, r, false, false, false); return r; }
};
struct Or {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) { T r = a | b; setFl(c, r, false, false, false); return r; }
};
struct Xor {
    static constexpr bool kWrite = true;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) { T r = a ^ b; setFl(c, r, false, false, false); return r; }
};
struct Test {
    static constexpr bool kWrite = false;
    template <class T> static MW_AI T f(Cpu& c, T a, T b) { return And::f<T>(c, a, b); }
};
template <class T> MW_AI T inc(Cpu& c, T a) {
    T r = T(a + 1);
    setSZP(c, r);
    c.of = r == T(T(1) << (kBits<T> - 1));
    c.af = (r & 15) == 0;
    return r;
}
template <class T> MW_AI T dec(Cpu& c, T a) {
    T r = T(a - 1);
    setSZP(c, r);
    c.of = a == T(T(1) << (kBits<T> - 1));
    c.af = (a & 15) == 0;
    return r;
}
template <class T> MW_AI T alu(Cpu& c, int op, T a, T b) {
    switch (op) {
    case 0: return Add::f<T>(c, a, b);
    case 1: return Or::f<T>(c, a, b);
    case 2: return Adc::f<T>(c, a, b);
    case 3: return Sbb::f<T>(c, a, b);
    case 4: return And::f<T>(c, a, b);
    case 5: return Sub::f<T>(c, a, b);
    case 6: return Xor::f<T>(c, a, b);
    default: Sub::f<T>(c, a, b); return a;
    }
}

// Shift group (C0/C1/D0-D3). cnt is the raw count; only its low five bits matter from the 80186 on.
// OF for counts above one is undefined; the values here follow the usual one-bit-at-a-time hardware.
template <class T> T shift(Cpu& c, int op, T v, u32 cnt) {
    constexpr int B = kBits<T>;
    cnt &= 31;
    if (cnt == 0) return v;
    switch (op) {
    case 0: {  // ROL
        int k = cnt % B;
        T r = k ? T(v << k | v >> (B - k)) : v;
        c.cf = r & 1;
        c.of = msb(r) ^ c.cf;
        return r;
    }
    case 1: {  // ROR
        int k = cnt % B;
        T r = k ? T(v >> k | v << (B - k)) : v;
        c.cf = msb(r);
        c.of = msb(r) ^ msb(T(r << 1));
        return r;
    }
    case 2: {  // RCL
        int k = cnt % (B + 1);
        if (!k) return v;
        u64 w = u64(v) | u64(c.cf) << B;           // B+1 bit value rotated left
        u64 r = (w << k | w >> (B + 1 - k)) & ((u64(1) << (B + 1)) - 1);
        c.cf = r >> B & 1;
        c.of = msb(T(r)) ^ c.cf;
        return T(r);
    }
    case 3: {  // RCR
        int k = cnt % (B + 1);
        if (!k) return v;
        u64 w = u64(v) | u64(c.cf) << B;
        u64 r = (w >> k | w << (B + 1 - k)) & ((u64(1) << (B + 1)) - 1);
        c.cf = r >> B & 1;
        c.of = msb(T(r)) ^ msb(T(T(r) << 1));
        return T(r);
    }
    case 5: {  // SHR
        T r = cnt < u32(B) ? T(v >> cnt) : T(0);
        bool cf = cnt <= u32(B) ? v >> (cnt - 1) & 1 : 0;
        setFl(c, r, cf, cnt == 1 ? msb(v) : false, false);
        return r;
    }
    case 7: {  // SAR
        s32 s = s32(std::make_signed_t<T>(v));
        T r = T(s >> cnt);
        setFl(c, r, s >> (cnt - 1) & 1, false, false);
        return r;
    }
    default: {  // SHL, and its undocumented alias /6
        u64 w = u64(v) << cnt;
        T r = T(w);
        bool cf = w >> B & 1;
        setFl(c, r, cf, msb(r) ^ cf, false);
        return r;
    }
    }
}
// Double shifts. Counts above the operand size (16-bit only) are undefined; like Intel parts since the
// P6 the destination is treated as if it followed the source again.
template <class T> T shld(Cpu& c, T d, T s, u32 cnt) {
    constexpr int B = kBits<T>;
    cnt &= 31;
    if (!cnt) return d;
    T r;
    bool cf;
    if constexpr (B == 16) {
        u64 w = u64(d) << 32 | u64(s) << 16 | d;
        w <<= cnt;
        r = T(w >> 32);
        cf = w >> 48 & 1;
    } else {
        u64 w = (u64(d) << 32 | s) << (cnt - 1);
        cf = w >> 63;
        r = T(w << 1 >> 32);
    }
    setFl(c, r, cf, msb(T(d ^ r)), false);
    return r;
}
template <class T> T shrd(Cpu& c, T d, T s, u32 cnt) {
    constexpr int B = kBits<T>;
    cnt &= 31;
    if (!cnt) return d;
    u64 w = B == 16 ? u64(d) << 32 | u64(s) << 16 | d : u64(s) << 32 | d;
    w >>= cnt - 1;
    bool cf = w & 1;
    T r = T(w >> 1);
    setFl(c, r, cf, msb(T(d ^ r)), false);
    return r;
}

// ---- effective addresses -------------------------------------------------------------------------
struct Ea16 {
    u8 a, b;         // register indexes
    u16 ma, mb;      // 0xFFFF when the register takes part
    u8 seg;          // default segment
    u8 len;          // displacement bytes
};
constexpr std::array<Ea16, 192> kEa16 = [] {
    std::array<Ea16, 192> t{};
    constexpr u8 a[8] = {R_BX, R_BX, R_BP, R_BP, R_SI, R_DI, R_BP, R_BX};
    constexpr u8 b[8] = {R_SI, R_DI, R_SI, R_DI, R_AX, R_AX, R_AX, R_AX};
    for (int m = 0; m < 192; m++) {
        int mod = m >> 6, rm = m & 7;
        bool direct = mod == 0 && rm == 6;
        t[size_t(m)] = Ea16{a[rm], b[rm], u16(direct ? 0 : 0xFFFF), u16(rm < 4 ? 0xFFFF : 0),
                            u8(!direct && (rm == 2 || rm == 3 || rm == 6) ? S_SS : S_DS),
                            u8(direct ? 2 : mod)};
    }
    return t;
}();

MW_AI int segOf(u32 st, int def) { return st & kSegOvr ? int(st >> kSegShift & 7) : def; }

// Decodes the memory operand whose ModRM byte is at q, leaves q behind it and returns the offset.
template <bool A> MW_AI u32 ea(const Cpu& c, const u8*& q, u32 st, int& seg) {
    u8 m = *q++;
    if constexpr (!A) {
        const Ea16& e = kEa16[m];
        u32 off = (reg<u16>(c, e.a) & e.ma) + (reg<u16>(c, e.b) & e.mb);
        if (e.len == 1) { off += u32(s32(s8(*q))); q += 1; }
        else if (e.len == 2) { off += fetch<u16>(q); q += 2; }
        seg = segOf(st, e.seg);
        return u16(off);
    } else {
        int mod = m >> 6, rm = m & 7, def = S_DS;
        u32 off = 0;
        if (rm == 4) {
            u8 sib = *q++;
            int base = sib & 7, idx = sib >> 3 & 7;
            if (base == 5 && mod == 0) { off = fetch<u32>(q); q += 4; }
            else { off = c.gpr[base]; if (base == R_SP || base == R_BP) def = S_SS; }
            if (idx != 4) off += c.gpr[idx] << (sib >> 6);
        } else if (rm == 5 && mod == 0) {
            off = fetch<u32>(q); q += 4;
        } else {
            off = c.gpr[rm];
            if (rm == R_BP) def = S_SS;
        }
        if (mod == 1) { off += u32(s32(s8(*q))); q += 1; }
        else if (mod == 2) { off += fetch<u32>(q); q += 4; }
        seg = segOf(st, def);
        return off;
    }
}

// ---- stack ---------------------------------------------------------------------------------------
MW_AI bool bigStack(const Cpu& c) { return c.seg[S_SS].flags & mem::kBig; }
MW_AI u32 stackPtr(const Cpu& c) { return bigStack(c) ? c.gpr[R_SP] : u16(c.gpr[R_SP]); }
MW_AI void setStackPtr(Cpu& c, u32 v) {
    if (bigStack(c)) [[unlikely]] c.gpr[R_SP] = v;
    else c.set16(R_SP, u16(v));
}
MW_AI u32 stackAdd(const Cpu& c, u32 sp, int d) { return bigStack(c) ? sp + u32(d) : u16(sp + u32(d)); }

template <class T> MW_AI void push(Cpu& c, T v) {
    u32 sp = stackAdd(c, c.gpr[R_SP], -int(sizeof(T)));
    store<T>(c, S_SS, sp, v);
    setStackPtr(c, sp);
}
template <class T> MW_AI T peek(const Cpu& c, int byteOff = 0) {
    return load<T>(c, S_SS, stackAdd(c, c.gpr[R_SP], byteOff));
}
template <class T> MW_AI T pop(Cpu& c) {
    T v = peek<T>(c);
    setStackPtr(c, stackAdd(c, c.gpr[R_SP], sizeof(T)));
    return v;
}

// ---- segments ------------------------------------------------------------------------------------
Cpu::SegCache makeCache(const mem::Descriptor& d) {
    if (!(d.flags & mem::kPresent) || d.base >= mem::kArenaSize) return {};
    // A descriptor may claim more than the arena holds (flat 4 GB selectors); the excess faults.
    return {d.base, std::min(d.limit, mem::kArenaSize - 1 - d.base), d.flags};
}
// Everything the CPU checks before a selector enters a segment register.
Cpu::SegCache checkedCache(int s, u16 sel) {
    if (!(sel & 0xFFFC)) {
        if (s == S_CS || s == S_SS) raise(GuestFault::GP, sel, 0, s == S_CS ? "null selector in CS" : "null selector in SS");
        return {};
    }
    const mem::Descriptor& d = mem::desc(sel);
    if (d.flags == mem::kFreeSel) raise(GuestFault::GP, sel, 0, "invalid selector loaded");
    if (s == S_CS && !(d.flags & mem::kCode)) raise(GuestFault::GP, sel, 0, "jump into a data segment");
    if (s == S_SS && !(d.flags & mem::kWritable)) raise(GuestFault::GP, sel, 0, "SS loaded with a read-only segment");
    if (!(d.flags & mem::kPresent))
        raise(s == S_SS ? GuestFault::Stack : GuestFault::NotPresent, sel, 0, "segment not present");
    return makeCache(d);
}

// ---- I/O ports -----------------------------------------------------------------------------------
// There is no hardware behind the ports. The model only has to look alive enough for delay loops,
// retrace polling, timer reads and presence probes to terminate.
struct Ports {
    u16 pitReload[3] = {};          // 0 = 65536
    u16 pitLatch[3] = {};
    u8 pitLatched[3] = {};          // latched bytes still to be read
    u8 pitHigh[3] = {};             // next unlatched access is the high byte
    u8 pitMode[3] = {3, 3, 3};      // access mode: 1 low, 2 high, 3 low then high
    u8 port61 = 0;
    u8 picMask[2] = {0xB8, 0xFF};
    u8 cmosIndex = 0;
    u8 retrace = 0;
    u8 crtc[32] = {}, crtcIndex = 0;

    static u64 pitTicks() {
        using namespace std::chrono;
        u64 ns = u64(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
        return u64(static_cast<unsigned __int128>(ns) * 1193182u / 1000000000u);
    }
    u16 counter(int ch) const {
        u32 reload = pitReload[ch] ? pitReload[ch] : 0x10000;
        return u16(reload - pitTicks() % reload);
    }
    u8 cmos(u8 i) const {
        time_t t = guestclock::seconds();
        tm l{};
        localtime_r(&t, &l);
        auto bcd = [](int v) { return u8((v / 10 % 10) << 4 | v % 10); };
        switch (i) {
        case 0x00: return bcd(l.tm_sec);
        case 0x02: return bcd(l.tm_min);
        case 0x04: return bcd(l.tm_hour);
        case 0x06: return u8(l.tm_wday + 1);
        case 0x07: return bcd(l.tm_mday);
        case 0x08: return bcd(l.tm_mon + 1);
        case 0x09: return bcd(l.tm_year % 100);
        case 0x32: return bcd(19 + l.tm_year / 100);
        case 0x0A: return 0x26;
        case 0x0B: return 0x02;
        case 0x0D: return 0x80;                        // battery good
        case 0x10: return 0x40;                        // one 1.44 MB drive
        case 0x14: return 0x03;                        // FPU, one floppy
        case 0x15: return 0x80; case 0x16: return 0x02;  // 640 KB base
        default: return 0;
        }
    }
    u8 in(u16 port) {
        switch (port) {
        case 0x20: case 0xA0: return 0;                // no interrupt in service
        case 0x21: return picMask[0];
        case 0xA1: return picMask[1];
        case 0x40: case 0x41: case 0x42: {
            int ch = port & 3;
            if (pitLatched[ch]) {
                u8 v = pitLatched[ch] == 2 && pitMode[ch] != 2 ? u8(pitLatch[ch]) : u8(pitLatch[ch] >> 8);
                if (pitMode[ch] != 3) { v = pitMode[ch] == 1 ? u8(pitLatch[ch]) : u8(pitLatch[ch] >> 8); pitLatched[ch] = 0; }
                else pitLatched[ch]--;
                return v;
            }
            u16 v = counter(ch);
            if (pitMode[ch] == 1) return u8(v);
            if (pitMode[ch] == 2) return u8(v >> 8);
            pitHigh[ch] ^= 1;
            return pitHigh[ch] ? u8(v) : u8(v >> 8);
        }
        case 0x60: return 0;
        case 0x61: {
            u64 t = pitTicks();                        // bit 4: DRAM refresh (~15 us), bit 5: timer 2 output
            u32 rl = pitReload[2] ? pitReload[2] : 0x10000;
            return u8((port61 & 0x0F) | (t / 18 & 1) << 4 | u8(t % rl >= rl / 2) << 5);
        }
        case 0x64: return 0x14;                        // both buffers empty
        case 0x71: return cmos(cmosIndex & 0x7F);
        case 0x3BA: case 0x3DA: retrace ^= 0x09; return retrace;
        case 0x3B4: case 0x3D4: return crtcIndex;
        case 0x3B5: case 0x3D5: return crtc[crtcIndex & 31];
        default: return 0xFF;                          // open bus: no such device
        }
    }
    void out(u16 port, u8 v) {
        switch (port) {
        case 0x21: picMask[0] = v; break;
        case 0xA1: picMask[1] = v; break;
        case 0x40: case 0x41: case 0x42: {
            int ch = port & 3;
            if (pitMode[ch] == 1) pitReload[ch] = v;
            else if (pitMode[ch] == 2) pitReload[ch] = u16(v << 8);
            else {
                pitReload[ch] = pitHigh[ch] ? u16((pitReload[ch] & 0x00FF) | v << 8) : u16((pitReload[ch] & 0xFF00) | v);
                pitHigh[ch] ^= 1;
            }
            break;
        }
        case 0x43: {
            int ch = v >> 6;
            if (ch == 3) break;
            if (!(v & 0x30)) { if (!pitLatched[ch]) { pitLatch[ch] = counter(ch); pitLatched[ch] = 2; } }
            else { pitMode[ch] = v >> 4 & 3; pitHigh[ch] = 0; pitLatched[ch] = 0; }
            break;
        }
        case 0x61: port61 = v; break;
        case 0x70: cmosIndex = v; break;
        case 0x3B4: case 0x3D4: crtcIndex = v; break;
        case 0x3B5: case 0x3D5: crtc[crtcIndex & 31] = v; break;
        default: break;
        }
    }
};
Ports g_ports;  // guarded by the guest baton like all guest-visible state

template <class T> T portIn(u16 port) {
    u32 v = 0;
    for (u32 i = 0; i < sizeof(T); i++) v |= u32(g_ports.in(u16(port + i))) << (8 * i);
    LOG("port", "in %03X -> %0*X", port, int(sizeof(T) * 2), v);
    return T(v);
}
template <class T> void portOut(u16 port, T v) {
    LOG("port", "out %03X <- %0*X", port, int(sizeof(T) * 2), u32(v));
    for (u32 i = 0; i < sizeof(T); i++) g_ports.out(u16(port + i), u8(u32(v) >> (8 * i)));
}

// ==== opcode handlers =============================================================================
OP opUndefined(ARGS) { undefined(); }
OP opPrivileged(ARGS) { privileged(); }

// ---- prefixes ------------------------------------------------------------------------------------
#define PREFIX_DONE()                                                                                   \
    do {                                                                                                \
        p++;                                                                                            \
        if (p - x.start > 14) [[unlikely]] raise(GuestFault::GP, 0, 0, "instruction longer than 15 bytes"); \
        DISPATCH();                                                                                     \
    } while (0)
template <int S> OP preSeg(ARGS) { st = (st & ~0x70u) | u32(S) << kSegShift | kSegOvr; PREFIX_DONE(); }
template <u32 Bit> OP preSize(ARGS) { st = (st & ~Bit) | (~(st >> 16) & Bit); PREFIX_DONE(); }
template <u32 Bit> OP preRep(ARGS) { st = (st & ~(kRepE | kRepNe)) | Bit; PREFIX_DONE(); }
OP preLock(ARGS) { PREFIX_DONE(); }
OP pre0F(ARGS) { p++; TAIL kOps0F[st & 3][*p](PASS); }

// ---- ALU forms -----------------------------------------------------------------------------------
template <class T, bool A, class F> OP aluEG(ARGS) {
    u8 m = p[1];
    T b = reg<T>(c, m >> 3 & 7);
    if (m >= 0xC0) {
        T r = F::template f<T>(c, reg<T>(c, m & 7), b);
        if constexpr (F::kWrite) setReg<T>(c, m & 7, r);
        NEXT(p + 2);
    }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    u8* mp = F::kWrite ? writePtr(c, seg, off, sizeof(T)) : readPtr(c, seg, off, sizeof(T));
    T r = F::template f<T>(c, fetch<T>(mp), b);
    if constexpr (F::kWrite) std::memcpy(mp, &r, sizeof r);
    NEXT(q);
}
template <class T, bool A, class F> OP aluGE(ARGS) {
    u8 m = p[1];
    int g = m >> 3 & 7;
    if (m >= 0xC0) {
        T r = F::template f<T>(c, reg<T>(c, g), reg<T>(c, m & 7));
        if constexpr (F::kWrite) setReg<T>(c, g, r);
        NEXT(p + 2);
    }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    T r = F::template f<T>(c, reg<T>(c, g), load<T>(c, seg, off));
    if constexpr (F::kWrite) setReg<T>(c, g, r);
    NEXT(q);
}
template <class T, class F> OP aluAI(ARGS) {
    T r = F::template f<T>(c, reg<T>(c, R_AX), fetch<T>(p + 1));
    if constexpr (F::kWrite) setReg<T>(c, R_AX, r);
    NEXT(p + 1 + sizeof(T));
}
// 80/81/82/83. I is the immediate's type; it is sign-extended to T.
template <class T, bool A, class I> OP grp1(ARGS) {
    u8 m = p[1];
    int op = m >> 3 & 7;
    if (m >= 0xC0) {
        T b = T(sext(fetch<I>(p + 2)));
        T r = alu<T>(c, op, reg<T>(c, m & 7), b);
        if (op != 7) setReg<T>(c, m & 7, r);
        NEXT(p + 2 + sizeof(I));
    }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    T b = T(sext(fetch<I>(q)));
    if (op == 7) {
        Sub::f<T>(c, load<T>(c, seg, off), b);
    } else {
        u8* mp = writePtr(c, seg, off, sizeof(T));
        T r = alu<T>(c, op, fetch<T>(mp), b);
        std::memcpy(mp, &r, sizeof r);
    }
    NEXT(q + sizeof(I));
}
template <class T, int R> OP incReg(ARGS) { setReg<T>(c, R, inc<T>(c, reg<T>(c, R))); NEXT(p + 1); }
template <class T, int R> OP decReg(ARGS) { setReg<T>(c, R, dec<T>(c, reg<T>(c, R))); NEXT(p + 1); }

enum class CountFrom { One, Cl, Imm };
template <class T, bool A, CountFrom N> OP grp2(ARGS) {
    u8 m = p[1];
    int op = m >> 3 & 7;
    if (m >= 0xC0) {
        u32 cnt = N == CountFrom::One ? 1 : N == CountFrom::Cl ? c.cl() : p[2];
        setReg<T>(c, m & 7, shift<T>(c, op, reg<T>(c, m & 7), cnt));
        NEXT(p + (N == CountFrom::Imm ? 3 : 2));
    }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    u32 cnt = N == CountFrom::One ? 1 : N == CountFrom::Cl ? c.cl() : *q++;
    u8* mp = writePtr(c, seg, off, sizeof(T));
    T r = shift<T>(c, op, fetch<T>(mp), cnt);
    std::memcpy(mp, &r, sizeof r);
    NEXT(q);
}

template <class T> void multiply(Cpu& c, T v) {
    u64 w = u64(reg<T>(c, R_AX)) * v;
    if constexpr (sizeof(T) == 1) c.ax(u16(w));
    else { setReg<T>(c, R_AX, T(w)); setReg<T>(c, R_DX, T(w >> kBits<T>)); }
    bool hi = T(w >> kBits<T>) != 0;
    setFl(c, T(w), hi, hi, false);
}
template <class T> void multiplySigned(Cpu& c, T v) {
    using S = std::make_signed_t<T>;
    s64 w = s64(S(reg<T>(c, R_AX))) * S(v);
    if constexpr (sizeof(T) == 1) c.ax(u16(w));
    else { setReg<T>(c, R_AX, T(w)); setReg<T>(c, R_DX, T(u64(w) >> kBits<T>)); }
    bool big = w != S(w);
    setFl(c, T(w), big, big, false);
}
template <class T> void divide(Cpu& c, T v) {
    if (!v) divideError();
    u64 a = sizeof(T) == 1 ? c.ax() : u64(reg<T>(c, R_DX)) << kBits<T> | reg<T>(c, R_AX);
    u64 q = a / v;
    if (q > T(~T(0))) divideError();
    T r = T(a % v);
    if constexpr (sizeof(T) == 1) c.ax(u16(r << 8 | q));
    else { setReg<T>(c, R_AX, T(q)); setReg<T>(c, R_DX, r); }
}
template <class T> void divideSigned(Cpu& c, T v) {
    using S = std::make_signed_t<T>;
    if (!v) divideError();
    s64 a;
    if constexpr (sizeof(T) == 1) a = s16(c.ax());
    else if constexpr (sizeof(T) == 2) a = s32(u32(c.dx()) << 16 | c.ax());
    else a = s64(u64(c.gpr[R_DX]) << 32 | c.gpr[R_AX]);
    s64 d = S(v);
    if (d == -1 && a == INT64_MIN) divideError();
    s64 q = a / d;
    if (q != S(q)) divideError();
    T r = T(a % d);
    if constexpr (sizeof(T) == 1) c.ax(u16(r << 8 | u8(q)));
    else { setReg<T>(c, R_AX, T(q)); setReg<T>(c, R_DX, r); }
}
template <class T, bool A> OP grp3(ARGS) {  // F6/F7
    u8 m = p[1];
    int op = m >> 3 & 7;
    const u8* q = p + 1;
    u8* mp = nullptr;
    T v;
    if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
    else {
        int seg;
        u32 off = ea<A>(c, q, st, seg);
        mp = op == 2 || op == 3 ? writePtr(c, seg, off, sizeof(T)) : readPtr(c, seg, off, sizeof(T));
        v = fetch<T>(mp);
    }
    switch (op) {
    case 0: case 1: And::f<T>(c, v, fetch<T>(q)); q += sizeof(T); break;
    case 2: case 3: {
        T r = op == 2 ? T(~v) : Sub::f<T>(c, 0, v);
        if (mp) std::memcpy(mp, &r, sizeof r); else setReg<T>(c, m & 7, r);
        break;
    }
    case 4: multiply<T>(c, v); break;
    case 5: multiplySigned<T>(c, v); break;
    case 6: divide<T>(c, v); break;
    case 7: divideSigned<T>(c, v); break;
    }
    NEXT(q);
}
template <class T> MW_AI T imul2(Cpu& c, T a, T b) {
    using S = std::make_signed_t<T>;
    s64 w = s64(S(a)) * S(b);
    bool big = w != S(w);
    setFl(c, T(w), big, big, false);
    return T(w);
}
// IMUL Gv,Ev,imm (I = immediate type) and IMUL Gv,Ev (I = void).
template <class T, bool A, class I> OP imulGE(ARGS) {
    const u8* q = p + 1;
    u8 m = *q;
    T v;
    if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); v = load<T>(c, seg, off); }
    T b;
    if constexpr (std::is_void_v<I>) b = reg<T>(c, m >> 3 & 7);
    else { b = T(sext(fetch<I>(q))); q += sizeof(I); }
    setReg<T>(c, m >> 3 & 7, imul2<T>(c, v, b));
    NEXT(q);
}

// ---- decimal arithmetic --------------------------------------------------------------------------
OP opDaa(ARGS) {
    u8 old = c.al(), v = old;
    bool cy = c.cf, a = (old & 15) > 9 || c.af;
    if (a) v = u8(v + 6);
    bool h = old > 0x99 || cy;
    if (h) v = u8(v + 0x60);
    c.al(v);
    setSZP<u8>(c, v);
    c.cf = h; c.af = a; c.of = false;
    NEXT(p + 1);
}
OP opDas(ARGS) {
    u8 old = c.al(), v = old;
    bool cy = c.cf, a = (old & 15) > 9 || c.af, out = false;
    if (a) { out = cy || old < 6; v = u8(v - 6); }
    if (old > 0x99 || cy) { v = u8(v - 0x60); out = true; }
    c.al(v);
    setSZP<u8>(c, v);
    c.cf = out; c.af = a; c.of = false;
    NEXT(p + 1);
}
template <int Sign> OP opAaaAas(ARGS) {
    bool adj = (c.al() & 15) > 9 || c.af;
    if (adj) c.ax(u16(c.ax() + Sign * 0x106));
    c.al(c.al() & 15);
    setSZP<u8>(c, c.al());
    c.cf = c.af = adj;
    c.of = false;
    NEXT(p + 1);
}
OP opAam(ARGS) {
    u8 base = p[1];
    if (!base) divideError();
    u8 v = c.al();
    c.ax(u16((v / base) << 8 | v % base));
    setFl<u8>(c, c.al(), false, false, false);
    NEXT(p + 2);
}
OP opAad(ARGS) {
    u8 v = u8(c.al() + c.ah() * p[1]);
    c.ax(v);
    setFl<u8>(c, v, false, false, false);
    NEXT(p + 2);
}

// ---- moves ---------------------------------------------------------------------------------------
template <class T, bool A> OP movEG(ARGS) {
    u8 m = p[1];
    T v = reg<T>(c, m >> 3 & 7);
    if (m >= 0xC0) { setReg<T>(c, m & 7, v); NEXT(p + 2); }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    store<T>(c, seg, off, v);
    NEXT(q);
}
template <class T, bool A> OP movGE(ARGS) {
    u8 m = p[1];
    if (m >= 0xC0) { setReg<T>(c, m >> 3 & 7, reg<T>(c, m & 7)); NEXT(p + 2); }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    setReg<T>(c, m >> 3 & 7, load<T>(c, seg, off));
    NEXT(q);
}
template <class T, bool A> OP movEI(ARGS) {
    u8 m = p[1];
    if (m & 0x38) [[unlikely]] undefined();
    if (m >= 0xC0) { setReg<T>(c, m & 7, fetch<T>(p + 2)); NEXT(p + 2 + sizeof(T)); }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    store<T>(c, seg, off, fetch<T>(q));
    NEXT(q + sizeof(T));
}
template <class T, int R> OP movRI(ARGS) { setReg<T>(c, R, fetch<T>(p + 1)); NEXT(p + 1 + sizeof(T)); }
template <class T, bool A> OP movAO(ARGS) {
    u32 off = A ? fetch<u32>(p + 1) : fetch<u16>(p + 1);
    setReg<T>(c, R_AX, load<T>(c, segOf(st, S_DS), off));
    NEXT(p + 1 + (A ? 4 : 2));
}
template <class T, bool A> OP movOA(ARGS) {
    u32 off = A ? fetch<u32>(p + 1) : fetch<u16>(p + 1);
    store<T>(c, segOf(st, S_DS), off, reg<T>(c, R_AX));
    NEXT(p + 1 + (A ? 4 : 2));
}
// MOVZX/MOVSX: T destination, F source.
template <class T, bool A, class F, bool Signed> OP movX(ARGS) {
    const u8* q = p + 1;
    u8 m = *q;
    F v;
    if (m >= 0xC0) { v = reg<F>(c, m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); v = load<F>(c, seg, off); }
    setReg<T>(c, m >> 3 & 7, Signed ? T(sext(v)) : T(v));
    NEXT(q);
}
template <class T, bool A> OP opXchg(ARGS) {
    u8 m = p[1];
    T v = reg<T>(c, m >> 3 & 7);
    if (m >= 0xC0) {
        T w = reg<T>(c, m & 7);
        setReg<T>(c, m & 7, v);
        setReg<T>(c, m >> 3 & 7, w);
        NEXT(p + 2);
    }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    u8* mp = writePtr(c, seg, off, sizeof(T));
    setReg<T>(c, m >> 3 & 7, fetch<T>(mp));
    std::memcpy(mp, &v, sizeof v);
    NEXT(q);
}
template <class T, int R> OP xchgA(ARGS) {
    T v = reg<T>(c, R);
    setReg<T>(c, R, reg<T>(c, R_AX));
    setReg<T>(c, R_AX, v);
    NEXT(p + 1);
}
OP opNop(ARGS) { NEXT(p + 1); }
template <class T, bool A> OP opLea(ARGS) {
    if (p[1] >= 0xC0) undefined();
    int g = p[1] >> 3 & 7;
    const u8* q = p + 1;
    int seg;
    setReg<T>(c, g, T(ea<A>(c, q, st, seg)));
    NEXT(q);
}
template <bool A> OP opXlat(ARGS) {
    u32 off = areg<A>(c, R_BX) + c.al();
    c.al(load<u8>(c, segOf(st, S_DS), A ? off : u16(off)));
    NEXT(p + 1);
}
template <class T> OP opCbw(ARGS) {  // CBW / CWDE
    if constexpr (sizeof(T) == 2) c.ax(u16(sext(c.al())));
    else c.gpr[R_AX] = sext(c.ax());
    NEXT(p + 1);
}
template <class T> OP opCwd(ARGS) {  // CWD / CDQ
    setReg<T>(c, R_DX, msb(reg<T>(c, R_AX)) ? T(~T(0)) : T(0));
    NEXT(p + 1);
}

// ---- segment registers ---------------------------------------------------------------------------
template <class T, bool A> OP movES(ARGS) {  // MOV Ev,Sw
    u8 m = p[1];
    int s = m >> 3 & 7;
    if (s > S_GS) undefined();
    if (m >= 0xC0) { setReg<T>(c, m & 7, c.sel[s]); NEXT(p + 2); }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    store<u16>(c, seg, off, c.sel[s]);
    NEXT(q);
}
template <bool A> OP movSE(ARGS) {  // MOV Sw,Ew
    const u8* q = p + 1;
    u8 m = *q;
    int s = m >> 3 & 7;
    if (s > S_GS || s == S_CS) undefined();
    u16 v;
    if (m >= 0xC0) { v = c.r16(m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); v = load<u16>(c, seg, off); }
    c.loadSeg(s, v);
    NEXT(q);
}
// LDS and friends. Len: opcode bytes from p to ModRM.
template <class T, bool A, int S> OP loadFar(ARGS) {
    if (p[1] >= 0xC0) undefined();
    int g = p[1] >> 3 & 7;
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    const u8* mp = readPtr(c, seg, off, sizeof(T) + 2);
    T v = fetch<T>(mp);
    c.loadSeg(S, fetch<u16>(mp + sizeof(T)));
    setReg<T>(c, g, v);
    NEXT(q);
}
template <class T, int S> OP pushSeg(ARGS) { push<T>(c, c.sel[S]); NEXT(p + 1); }
template <class T, int S> OP popSeg(ARGS) {
    c.loadSeg(S, u16(peek<T>(c)));
    setStackPtr(c, stackAdd(c, c.gpr[R_SP], sizeof(T)));
    NEXT(p + 1);
}
template <class T> OP popSS(ARGS) {
    // The new stack segment may have the other stack size; the pop itself uses the old one.
    u16 v = u16(peek<T>(c));
    Cpu::SegCache g = checkedCache(S_SS, v);
    setStackPtr(c, stackAdd(c, c.gpr[R_SP], sizeof(T)));
    c.sel[S_SS] = v;
    c.seg[S_SS] = g;
    NEXT(p + 1);
}

// ---- stack instructions --------------------------------------------------------------------------
template <class T, int R> OP pushReg(ARGS) { push<T>(c, reg<T>(c, R)); NEXT(p + 1); }
template <class T, int R> OP popReg(ARGS) { T v = pop<T>(c); setReg<T>(c, R, v); NEXT(p + 1); }
template <class T, class I> OP pushImm(ARGS) { push<T>(c, T(sext(fetch<I>(p + 1)))); NEXT(p + 1 + sizeof(I)); }
template <class T, bool A> OP popE(ARGS) {
    u8 m = p[1];
    if (m & 0x38) undefined();
    if (m >= 0xC0) { T v = pop<T>(c); setReg<T>(c, m & 7, v); NEXT(p + 2); }
    // An ESP based operand sees the incremented stack pointer; undo that when the store faults.
    u32 old = c.gpr[R_SP];
    T v = pop<T>(c);
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    if (!canWrite(c, seg, off, sizeof(T))) { c.gpr[R_SP] = old; segFault(c, seg, off, sizeof(T), true); }
    store<T>(c, seg, off, v);
    NEXT(q);
}
template <class T> OP opPusha(ARGS) {
    u32 sp = stackPtr(c);
    for (int i = 0; i < 8; i++) {
        sp = stackAdd(c, sp, -int(sizeof(T)));
        store<T>(c, S_SS, sp, reg<T>(c, i));  // SP is still the original value
    }
    setStackPtr(c, sp);
    NEXT(p + 1);
}
template <class T> OP opPopa(ARGS) {
    T v[8];
    for (int i = 0; i < 8; i++) v[i] = peek<T>(c, i * int(sizeof(T)));
    u32 sp = stackAdd(c, c.gpr[R_SP], 8 * int(sizeof(T)));
    for (int i = 0; i < 8; i++) if (7 - i != R_SP) setReg<T>(c, 7 - i, v[i]);
    setStackPtr(c, sp);
    NEXT(p + 1);
}
template <class T> OP opPushf(ARGS) { push<T>(c, T(c.flags())); NEXT(p + 1); }
// The application runs with IOPL 0 on a real system and cannot change that field.
MW_AI void restoreFlags(Cpu& c, u32 f) { c.setFlags((f & ~0x3000u) | (c.otherFlags & 0x3000u)); }
template <class T> OP opPopf(ARGS) {
    restoreFlags(c, pop<T>(c));
    if (c.tf) { p++; --n; TAIL leave(PASS); }  // execute() does the single-stepping
    NEXT(p + 1);
}
template <class T> OP opEnter(ARGS) {
    u32 alloc = fetch<u16>(p + 1);
    int level = p[3] & 31;
    u32 sp = stackPtr(c);
    auto put = [&](T v) __attribute__((always_inline)) { sp = stackAdd(c, sp, -int(sizeof(T))); store<T>(c, S_SS, sp, v); };
    put(reg<T>(c, R_BP));
    u32 frame = bigStack(c) ? sp : (c.gpr[R_SP] & 0xFFFF0000u) | sp;  // all of ESP, even on a 16-bit stack
    if (level) {
        u32 bp = bigStack(c) ? c.gpr[R_BP] : c.bp();
        for (int i = 1; i < level; i++) {
            bp = stackAdd(c, bp, -int(sizeof(T)));
            put(load<T>(c, S_SS, bp));
        }
        put(T(frame));
    }
    sp = stackAdd(c, sp, -int(alloc));
    setReg<T>(c, R_BP, T(frame));
    setStackPtr(c, sp);
    NEXT(p + 4);
}
template <class T> OP opLeave(ARGS) {
    u32 bp = bigStack(c) ? c.gpr[R_BP] : c.bp();
    T v = load<T>(c, S_SS, bp);
    setStackPtr(c, stackAdd(c, bp, sizeof(T)));
    setReg<T>(c, R_BP, v);
    NEXT(p + 1);
}

// ---- control transfer ----------------------------------------------------------------------------
// Relative targets are computed in the operand size: 16-bit code wraps at 64K.
template <class T> MW_AI const u8* target(const Ctx& x, const u8* next, u32 disp) {
    return x.code + T(u32(next - x.code) + disp);
}
template <class T, int CC> OP jcc8(ARGS) {
    if (!cond<CC>(c)) NEXT(p + 2);
    JUMP(target<T>(x, p + 2, u32(s32(s8(p[1])))));
}
template <class T, int CC> OP jccV(ARGS) {
    if (!cond<CC>(c)) NEXT(p + 1 + sizeof(T));
    JUMP(target<T>(x, p + 1 + sizeof(T), fetch<T>(p + 1)));
}
template <class T> OP jmp8(ARGS) { JUMP(target<T>(x, p + 2, u32(s32(s8(p[1]))))); }
template <class T> OP jmpV(ARGS) { JUMP(target<T>(x, p + 1 + sizeof(T), fetch<T>(p + 1))); }
template <class T, bool A, int Kind> OP opLoop(ARGS) {  // 0 LOOPNE, 1 LOOPE, 2 LOOP, 3 JCXZ
    bool go;
    if constexpr (Kind == 3) go = areg<A>(c, R_CX) == 0;
    else {
        u32 cnt = areg<A>(c, R_CX) - 1;
        setAreg<A>(c, R_CX, cnt);
        go = (A ? cnt : u16(cnt)) != 0;
        if constexpr (Kind == 0) go = go && !zf(c);
        if constexpr (Kind == 1) go = go && zf(c);
    }
    if (!go) NEXT(p + 2);
    JUMP(target<T>(x, p + 2, u32(s32(s8(p[1])))));
}
template <class T> OP callV(ARGS) {
    const u8* ret = p + 1 + sizeof(T);
    const u8* to = target<T>(x, ret, fetch<T>(p + 1));
    if (u64(to - x.code) >= x.bytes) [[unlikely]] badIp(c, u32(to - x.code));
    push<T>(c, T(ret - x.code));
    JUMP(to);
}
template <class T, bool Pop> OP retN(ARGS) {
    u32 ip = peek<T>(c);
    if (ip >= x.bytes) [[unlikely]] badIp(c, ip);
    setStackPtr(c, stackAdd(c, c.gpr[R_SP], int(sizeof(T)) + (Pop ? fetch<u16>(p + 1) : 0)));
    JUMP(x.code + ip);
}

// Validates a far destination without changing anything.
MW_AI Cpu::SegCache checkFar(u16 sel, u32 ip) {
    Cpu::SegCache g = checkedCache(S_CS, sel);
    if (ip > g.limit) [[unlikely]] raise(GuestFault::GP, sel, ip, "far transfer beyond the segment limit");
    return g;
}
MW_AI void enterSegment(Cpu& c, u16 sel, const Cpu::SegCache& g, u32 ip) {
    c.sel[S_CS] = u16((sel & ~3) | 3);  // RPL becomes CPL; code always runs in ring 3
    c.seg[S_CS] = g;
    c.eip = ip;
}
template <class T> void callFarTo(Cpu& c, const Ctx& x, u16 sel, u32 ip, const u8* ret) {
    Cpu::SegCache g = checkFar(sel, ip);
    u32 sp1 = stackAdd(c, c.gpr[R_SP], -int(sizeof(T))), sp2 = stackAdd(c, sp1, -int(sizeof(T)));
    store<T>(c, S_SS, sp1, c.sel[S_CS]);
    store<T>(c, S_SS, sp2, T(ret - x.code));
    setStackPtr(c, sp2);
    enterSegment(c, sel, g, ip);
}
template <class T> OP callFar(ARGS) {
    callFarTo<T>(c, x, fetch<u16>(p + 1 + sizeof(T)), fetch<T>(p + 1), p + 3 + sizeof(T));
    RELOAD();
    JUMP(p);
}
template <class T> OP jmpFar(ARGS) {
    u16 sel = fetch<u16>(p + 1 + sizeof(T));
    u32 ip = fetch<T>(p + 1);
    enterSegment(c, sel, checkFar(sel, ip), ip);
    RELOAD();
    JUMP(p);
}
template <class T, bool Pop> OP retFar(ARGS) {
    u32 ip = peek<T>(c);
    u16 sel = u16(peek<T>(c, sizeof(T)));
    Cpu::SegCache g = checkFar(sel, ip);
    setStackPtr(c, stackAdd(c, c.gpr[R_SP], int(2 * sizeof(T)) + (Pop ? fetch<u16>(p + 1) : 0)));
    enterSegment(c, sel, g, ip);
    RELOAD();
    JUMP(p);
}
template <class T> OP opIret(ARGS) {
    u32 ip = peek<T>(c);
    u16 sel = u16(peek<T>(c, sizeof(T)));
    u32 fl = peek<T>(c, 2 * sizeof(T));
    Cpu::SegCache g = checkFar(sel, ip);
    setStackPtr(c, stackAdd(c, c.gpr[R_SP], 3 * int(sizeof(T))));
    enterSegment(c, sel, g, ip);
    restoreFlags(c, fl);
    RELOAD();
    if (c.tf) { --n; TAIL leave(PASS); }
    JUMP(p);
}

template <class T, bool A> OP grp5(ARGS) {  // FE (T = u8) and FF
    u8 m = p[1];
    int op = m >> 3 & 7;
    if constexpr (sizeof(T) == 1) if (op > 1) undefined();
    if (op == 7) undefined();
    const u8* q = p + 1;
    if (op <= 1) {
        if (m >= 0xC0) {
            T v = reg<T>(c, m & 7);
            setReg<T>(c, m & 7, op ? dec<T>(c, v) : inc<T>(c, v));
            NEXT(p + 2);
        }
        int seg;
        u32 off = ea<A>(c, q, st, seg);
        u8* mp = writePtr(c, seg, off, sizeof(T));
        T v = fetch<T>(mp);
        T r = op ? dec<T>(c, v) : inc<T>(c, v);
        std::memcpy(mp, &r, sizeof r);
        NEXT(q);
    }
    if constexpr (sizeof(T) > 1) {
        if (op == 3 || op == 5) {  // far pointer in memory
            if (m >= 0xC0) undefined();
            int seg;
            u32 off = ea<A>(c, q, st, seg);
            const u8* mp = readPtr(c, seg, off, sizeof(T) + 2);
            u32 ip = fetch<T>(mp);
            u16 sel = fetch<u16>(mp + sizeof(T));
            if (op == 3) callFarTo<T>(c, x, sel, ip, q);
            else enterSegment(c, sel, checkFar(sel, ip), ip);
            RELOAD();
            JUMP(p);
        }
        T v;
        if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
        else { int seg; u32 off = ea<A>(c, q, st, seg); v = load<T>(c, seg, off); }
        if (op == 6) { push<T>(c, v); NEXT(q); }
        if (v >= x.bytes) [[unlikely]] badIp(c, v);
        if (op == 2) push<T>(c, T(q - x.code));
        JUMP(x.code + v);
    }
    __builtin_unreachable();
}

// ---- interrupts, host calls ----------------------------------------------------------------------
// Runs native code with the architectural state published in c, then picks up whatever it changed.
#define HOST_CALL(call)                                                        \
    do {                                                                       \
        c.icount += x.synced - n;                                              \
        x.synced = n;                                                          \
        x.inHost = true;                                                       \
        call;                                                                  \
        x.inHost = false;                                                      \
        RELOAD();                                                              \
        if (c.tf) [[unlikely]] { --n; TAIL leave(PASS); }                      \
        JUMP(p);                                                               \
    } while (0)

OP opHost(ARGS) {
    if (!(c.seg[S_CS].flags & mem::kHost)) undefined();
    u16 idx = fetch<u16>(p + 1);
    if (idx == 0) {  // CS:IP stays on the trap
        x.trap = true;
        p = x.start;
        TAIL leave(PASS);
    }
    c.eip = u32(p + 3 - x.code);
    HOST_CALL(cpuHostCall(c, idx));
}
OP opInt(ARGS) {
    u8 v = p[1];
    c.eip = u32(p + 2 - x.code);
    HOST_CALL(cpuInterrupt(c, v));
}
OP opInt3(ARGS) {
    c.eip = u32(p + 1 - x.code);
    HOST_CALL(cpuInterrupt(c, 3));
}
OP opInto(ARGS) {
    if (!c.of) NEXT(p + 1);
    c.eip = u32(p + 1 - x.code);
    HOST_CALL(cpuInterrupt(c, 4));
}
template <class T, bool A> OP opBound(ARGS) {
    if (p[1] >= 0xC0) undefined();
    using S = std::make_signed_t<T>;
    S v = S(reg<T>(c, p[1] >> 3 & 7));
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    const u8* mp = readPtr(c, seg, off, 2 * sizeof(T));
    if (v < S(fetch<T>(mp)) || v > S(fetch<T>(mp + sizeof(T))))
        raise(GuestFault::Bound, c.sel[seg], off, "BOUND range exceeded");
    NEXT(q);
}

// ---- flags and misc ------------------------------------------------------------------------------
OP opSahf(ARGS) {
    u8 h = c.ah();
    setStatusFlags(c, h & 0x80, h & 0x40, h & 0x10, h & 4, h & 1);
    NEXT(p + 1);
}
OP opLahf(ARGS) { c.ah(u8(c.flags())); NEXT(p + 1); }
OP opSalc(ARGS) { c.al(c.cf ? 0xFF : 0); NEXT(p + 1); }
OP opCmc(ARGS) { c.cf = !c.cf; NEXT(p + 1); }
template <bool V> OP setCF(ARGS) { c.cf = V; NEXT(p + 1); }
template <bool V> OP setDF(ARGS) { c.df = V; NEXT(p + 1); }
template <bool V> OP setIF(ARGS) { c.iflag = V; NEXT(p + 1); }
// The VMM treats HLT as "nothing to do right now"; leaving the handlers gives the poll hook a chance.
OP opHlt(ARGS) { p++; --n; TAIL leave(PASS); }

template <class T> OP inI(ARGS) { setReg<T>(c, R_AX, portIn<T>(p[1])); NEXT(p + 2); }
template <class T> OP outI(ARGS) { portOut<T>(p[1], reg<T>(c, R_AX)); NEXT(p + 2); }
template <class T> OP inD(ARGS) { setReg<T>(c, R_AX, portIn<T>(c.dx())); NEXT(p + 1); }
template <class T> OP outD(ARGS) { portOut<T>(c.dx(), reg<T>(c, R_AX)); NEXT(p + 1); }

// ---- string instructions -------------------------------------------------------------------------
// Registers are updated after every element, so a fault in the middle leaves a restartable state.
template <bool A> MW_AI u64 addressable(const Cpu& c, int s) {  // bytes reachable without a fault or wrap
    u64 b = u64(c.seg[s].limit) + (c.seg[s].flags & 1u);
    return A ? b : std::min<u64>(b, 0x10000);
}
template <class T> MW_AI u32 strStep(const Cpu& c) { return c.df ? u32(-int(sizeof(T))) : u32(sizeof(T)); }
template <bool A> MW_AI void advance(Cpu& c, int r, u32 by) { setAreg<A>(c, r, areg<A>(c, r) + by); }

template <class T, bool A> void movsRep(Cpu& c, int src) {
    u32 cnt = areg<A>(c, R_CX);
    u32 si = areg<A>(c, R_SI), di = areg<A>(c, R_DI);
    u64 len = u64(cnt) * sizeof(T);
    if (!c.df && si + len <= addressable<A>(c, src) && di + len <= addressable<A>(c, S_ES) && (c.seg[S_ES].flags & mem::kWritable)) {
        const u8* s = mem::g_arena + c.seg[src].base + si;
        u8* d = mem::g_arena + c.seg[S_ES].base + di;
        if (d > s && d < s + len) {  // overlapping forward copy replicates a pattern
            for (u32 i = 0; i < cnt; i++, s += sizeof(T), d += sizeof(T)) { T v = fetch<T>(s); std::memcpy(d, &v, sizeof v); }
        } else {
            std::memmove(d, s, len);
        }
        setAreg<A>(c, R_SI, u32(si + len));
        setAreg<A>(c, R_DI, u32(di + len));
        setAreg<A>(c, R_CX, 0);
        return;
    }
    u32 step = strStep<T>(c);
    for (; cnt; cnt--) {
        store<T>(c, S_ES, areg<A>(c, R_DI), load<T>(c, src, areg<A>(c, R_SI)));
        advance<A>(c, R_SI, step);
        advance<A>(c, R_DI, step);
        setAreg<A>(c, R_CX, cnt - 1);
    }
}
template <class T, bool A> OP opMovs(ARGS) {
    int src = segOf(st, S_DS);
    if (st & (kRepE | kRepNe)) {
        movsRep<T, A>(c, src);
    } else {
        store<T>(c, S_ES, areg<A>(c, R_DI), load<T>(c, src, areg<A>(c, R_SI)));
        u32 step = strStep<T>(c);
        advance<A>(c, R_SI, step);
        advance<A>(c, R_DI, step);
    }
    NEXT(p + 1);
}
template <class T, bool A> void stosRep(Cpu& c) {
    u32 cnt = areg<A>(c, R_CX), di = areg<A>(c, R_DI);
    u64 len = u64(cnt) * sizeof(T);
    T v = reg<T>(c, R_AX);
    if (!c.df && di + len <= addressable<A>(c, S_ES) && (c.seg[S_ES].flags & mem::kWritable)) {
        u8* d = mem::g_arena + c.seg[S_ES].base + di;
        if constexpr (sizeof(T) == 1) std::memset(d, v, len);
        else for (u32 i = 0; i < cnt; i++) std::memcpy(d + i * sizeof(T), &v, sizeof v);
        setAreg<A>(c, R_DI, u32(di + len));
        setAreg<A>(c, R_CX, 0);
        return;
    }
    u32 step = strStep<T>(c);
    for (; cnt; cnt--) {
        store<T>(c, S_ES, areg<A>(c, R_DI), v);
        advance<A>(c, R_DI, step);
        setAreg<A>(c, R_CX, cnt - 1);
    }
}
template <class T, bool A> OP opStos(ARGS) {
    if (st & (kRepE | kRepNe)) stosRep<T, A>(c);
    else { store<T>(c, S_ES, areg<A>(c, R_DI), reg<T>(c, R_AX)); advance<A>(c, R_DI, strStep<T>(c)); }
    NEXT(p + 1);
}
template <class T, bool A> OP opLods(ARGS) {
    int src = segOf(st, S_DS);
    u32 step = strStep<T>(c);
    if (st & (kRepE | kRepNe)) {
        for (u32 cnt = areg<A>(c, R_CX); cnt; cnt--) {
            setReg<T>(c, R_AX, load<T>(c, src, areg<A>(c, R_SI)));
            advance<A>(c, R_SI, step);
            setAreg<A>(c, R_CX, cnt - 1);
        }
    } else {
        setReg<T>(c, R_AX, load<T>(c, src, areg<A>(c, R_SI)));
        advance<A>(c, R_SI, step);
    }
    NEXT(p + 1);
}
template <class T, bool A> void scasRep(Cpu& c, bool whileEqual) {
    T v = reg<T>(c, R_AX), last = 0;
    u32 cnt = areg<A>(c, R_CX), di = areg<A>(c, R_DI);
    if (!cnt) return;
    if (!c.df && di < addressable<A>(c, S_ES)) {  // scan what is certainly accessible at host speed
        u32 room = u32(std::min<u64>((addressable<A>(c, S_ES) - di) / sizeof(T), cnt));
        const u8* s = mem::g_arena + c.seg[S_ES].base + di;
        u32 i = 0;
        bool hit = false;
        while (i < room) {
            last = fetch<T>(s + size_t(i) * sizeof(T));
            i++;
            if ((last == v) != whileEqual) { hit = true; break; }
        }
        cnt -= i;
        if (i) { setAreg<A>(c, R_DI, di + i * u32(sizeof(T))); setAreg<A>(c, R_CX, cnt); }
        if (hit || !cnt) { Sub::f<T>(c, v, last); return; }
    }
    u32 step = strStep<T>(c);
    while (cnt) {
        last = load<T>(c, S_ES, areg<A>(c, R_DI));
        Sub::f<T>(c, v, last);
        advance<A>(c, R_DI, step);
        setAreg<A>(c, R_CX, --cnt);
        if ((last == v) != whileEqual) break;
    }
}
template <class T, bool A> OP opScas(ARGS) {
    if (st & (kRepE | kRepNe)) scasRep<T, A>(c, st & kRepE);
    else {
        Sub::f<T>(c, reg<T>(c, R_AX), load<T>(c, S_ES, areg<A>(c, R_DI)));
        advance<A>(c, R_DI, strStep<T>(c));
    }
    NEXT(p + 1);
}
template <class T, bool A> void cmpsRep(Cpu& c, int src, bool whileEqual) {
    u32 cnt = areg<A>(c, R_CX), step = strStep<T>(c);
    while (cnt) {
        T a = load<T>(c, src, areg<A>(c, R_SI)), b = load<T>(c, S_ES, areg<A>(c, R_DI));
        advance<A>(c, R_SI, step);
        advance<A>(c, R_DI, step);
        setAreg<A>(c, R_CX, --cnt);
        if (!cnt || (a == b) != whileEqual) { Sub::f<T>(c, a, b); break; }
    }
}
template <class T, bool A> OP opCmps(ARGS) {
    int src = segOf(st, S_DS);
    if (st & (kRepE | kRepNe)) cmpsRep<T, A>(c, src, st & kRepE);
    else {
        T a = load<T>(c, src, areg<A>(c, R_SI)), b = load<T>(c, S_ES, areg<A>(c, R_DI));
        Sub::f<T>(c, a, b);
        u32 step = strStep<T>(c);
        advance<A>(c, R_SI, step);
        advance<A>(c, R_DI, step);
    }
    NEXT(p + 1);
}
template <class T, bool A> OP opIns(ARGS) {
    bool rep = st & (kRepE | kRepNe);
    u32 step = strStep<T>(c);
    for (u32 cnt = rep ? areg<A>(c, R_CX) : 1; cnt; cnt--) {
        u8* mp = writePtr(c, S_ES, areg<A>(c, R_DI), sizeof(T));  // fault before touching the port
        T v = portIn<T>(c.dx());
        std::memcpy(mp, &v, sizeof v);
        advance<A>(c, R_DI, step);
        if (rep) setAreg<A>(c, R_CX, cnt - 1);
    }
    NEXT(p + 1);
}
template <class T, bool A> OP opOuts(ARGS) {
    bool rep = st & (kRepE | kRepNe);
    int src = segOf(st, S_DS);
    u32 step = strStep<T>(c);
    for (u32 cnt = rep ? areg<A>(c, R_CX) : 1; cnt; cnt--) {
        portOut<T>(c.dx(), load<T>(c, src, areg<A>(c, R_SI)));
        advance<A>(c, R_SI, step);
        if (rep) setAreg<A>(c, R_CX, cnt - 1);
    }
    NEXT(p + 1);
}

// ---- coprocessor ---------------------------------------------------------------------------------
#define DELIVER_FPU_IRQ()                                 \
    do {                                                  \
        c.fpu->irq = false;                               \
        c.eip = u32(x.start - x.code);                    \
        HOST_CALL(cpuInterrupt(c, 0x75));                 \
    } while (0)
OP opFwait(ARGS) {
    if (c.fpu->irq) [[unlikely]] DELIVER_FPU_IRQ();
    NEXT(p + 1);
}
template <class T, bool A> OP opEsc(ARGS) {
    u32 op = u32(p[0] & 7) << 8 | p[1];
    if (c.fpu->irq && !fpuIsNoWait(op)) [[unlikely]] DELIVER_FPU_IRQ();
    const u8* q = p + 1;
    int seg = S_DS;
    u32 off = 0;
    if (p[1] < 0xC0) off = ea<A>(c, q, st, seg); else q++;
    fpuExecute(c, op, seg, off, sizeof(T) == 4, u32(x.start - x.code));
    NEXT(q);
}

// ---- 0F page -------------------------------------------------------------------------------------
// Access rights byte (bits 8..15 of LAR) as the descriptor would have it in a DPL 3 LDT.
u32 accessRights(const mem::Descriptor& d) {
    u32 v = d.flags & mem::kCode ? 0x7B : d.flags & mem::kWritable ? 0x73 : 0x71;
    if (d.flags & mem::kPresent) v |= 0x80;
    v <<= 8;
    if (d.flags & mem::kBig) v |= 1u << 22;
    if (d.limit > 0xFFFFF) v |= 1u << 23;
    return v;
}
template <class T, bool A, bool Limit> OP opLarLsl(ARGS) {
    const u8* q = p + 1;
    u8 m = *q;
    u16 sel;
    if (m >= 0xC0) { sel = c.r16(m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); sel = load<u16>(c, seg, off); }
    const mem::Descriptor& d = mem::desc(sel);
    bool ok = (sel & 0xFFFC) && d.flags != mem::kFreeSel;
    if (ok) setReg<T>(c, m >> 3 & 7, T(Limit ? d.limit : accessRights(d)));
    setZF(c, ok);
    NEXT(q);
}
template <class T, bool A> OP grp6(ARGS) {
    const u8* q = p + 1;
    u8 m = *q;
    int op = m >> 3 & 7;
    if (op == 2 || op == 3) privileged();
    if (op > 5) undefined();
    int seg = 0;
    u32 off = 0;
    if (m >= 0xC0) q++; else off = ea<A>(c, q, st, seg);
    if (op < 2) {
        T v = op == 0 ? 0x00A8 : 0x0018;  // plausible GDT selectors for LDT and TSS
        if (m >= 0xC0) setReg<T>(c, m & 7, v); else store<u16>(c, seg, off, u16(v));
    } else {
        u16 sel = m >= 0xC0 ? c.r16(m & 7) : load<u16>(c, seg, off);
        const mem::Descriptor& d = mem::desc(sel);
        bool ok = (sel & 0xFFFC) && d.flags != mem::kFreeSel;
        if (op == 5) ok = ok && (d.flags & mem::kWritable) && !(d.flags & mem::kCode);
        setZF(c, ok);
    }
    NEXT(q);
}
template <class T, bool A> OP grp7(ARGS) {
    const u8* q = p + 1;
    u8 m = *q;
    int op = m >> 3 & 7;
    if (op == 5) undefined();
    if (op == 2 || op == 3 || op >= 6) privileged();  // LGDT LIDT LMSW INVLPG
    int seg = 0;
    u32 off = 0;
    if (m >= 0xC0) q++; else off = ea<A>(c, q, st, seg);
    if (op == 4) {
        constexpr u32 kMsw = 0x0013;  // PE, MP, ET
        if (m >= 0xC0) setReg<T>(c, m & 7, T(kMsw)); else store<u16>(c, seg, off, u16(kMsw));
    } else {  // SGDT / SIDT
        if (m >= 0xC0) undefined();
        u8* mp = writePtr(c, seg, off, 6);
        u16 lim = op == 0 ? 0x010F : 0x02FF;
        u32 base = op == 0 ? 0x80111000 : 0x80110000;  // system arena, out of the application's reach
        std::memcpy(mp, &lim, 2);
        std::memcpy(mp + 2, &base, 4);
    }
    NEXT(q);
}
OP movFromCr(ARGS) {  // the VMM lets applications look at CR0
    u8 m = p[1];
    if ((m >> 3 & 7) > 3 || (m >> 3 & 7) == 1) undefined();
    c.gpr[m & 7] = (m >> 3 & 7) == 0 ? 0x80000013u : 0;
    NEXT(p + 2);
}
template <int CC, bool A> OP opSet(ARGS) {
    u8 v = cond<CC>(c);
    const u8* q = p + 1;
    if (*q >= 0xC0) { setReg<u8>(c, *q & 7, v); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); store<u8>(c, seg, off, v); }
    NEXT(q);
}
enum class Bit { Test, Set, Reset, Flip };
template <Bit K, class T> MW_AI T bitOp(Cpu& c, T v, int n) {
    c.cf = v >> n & 1;
    T b = T(T(1) << n);
    if constexpr (K == Bit::Set) return v | b;
    if constexpr (K == Bit::Reset) return v & T(~b);
    if constexpr (K == Bit::Flip) return v ^ b;
    return v;
}
template <class T, bool A, Bit K> OP opBtReg(ARGS) {
    u8 m = p[1];
    T n8 = reg<T>(c, m >> 3 & 7);
    int bit = n8 & (kBits<T> - 1);
    if (m >= 0xC0) { setReg<T>(c, m & 7, bitOp<K, T>(c, reg<T>(c, m & 7), bit)); NEXT(p + 2); }
    const u8* q = p + 1;
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    // A register bit index is signed and reaches beyond the addressed word.
    off += u32((s32(sext(n8)) >> (sizeof(T) == 2 ? 4 : 5)) * int(sizeof(T)));
    if (!A) off = u16(off);
    u8* mp = K == Bit::Test ? readPtr(c, seg, off, sizeof(T)) : writePtr(c, seg, off, sizeof(T));
    T r = bitOp<K, T>(c, fetch<T>(mp), bit);
    if constexpr (K != Bit::Test) std::memcpy(mp, &r, sizeof r);
    NEXT(q);
}
template <class T, bool A> OP grp8(ARGS) {
    u8 m = p[1];
    int op = m >> 3 & 7;
    if (op < 4) undefined();
    const u8* q = p + 1;
    u8* mp = nullptr;
    T v;
    if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
    else {
        int seg;
        u32 off = ea<A>(c, q, st, seg);
        mp = op == 4 ? readPtr(c, seg, off, sizeof(T)) : writePtr(c, seg, off, sizeof(T));
        v = fetch<T>(mp);
    }
    int bit = *q++ & (kBits<T> - 1);
    switch (op) {
    case 5: v = bitOp<Bit::Set, T>(c, v, bit); break;
    case 6: v = bitOp<Bit::Reset, T>(c, v, bit); break;
    case 7: v = bitOp<Bit::Flip, T>(c, v, bit); break;
    default: bitOp<Bit::Test, T>(c, v, bit); break;
    }
    if (op != 4) { if (mp) std::memcpy(mp, &v, sizeof v); else setReg<T>(c, m & 7, v); }
    NEXT(q);
}
template <class T, bool A, bool Reverse> OP opBitScan(ARGS) {
    const u8* q = p + 1;
    u8 m = *q;
    T v;
    if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); v = load<T>(c, seg, off); }
    if (v) setReg<T>(c, m >> 3 & 7, T(Reverse ? 31 - __builtin_clz(v) : __builtin_ctz(v)));
    c.flagRes = c.flagPar = v ? 1 : 0;
    NEXT(q);
}
template <class T, bool A, bool Left, bool ByCl> OP opDoubleShift(ARGS) {
    u8 m = p[1];
    const u8* q = p + 1;
    T s = reg<T>(c, m >> 3 & 7);
    u8* mp = nullptr;
    T v;
    if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); mp = writePtr(c, seg, off, sizeof(T)); v = fetch<T>(mp); }
    u32 cnt = ByCl ? c.cl() : *q++;
    v = Left ? shld<T>(c, v, s, cnt) : shrd<T>(c, v, s, cnt);
    if (mp) std::memcpy(mp, &v, sizeof v); else setReg<T>(c, m & 7, v);
    NEXT(q);
}
// 80486 additions. They cost nothing and some 486-tuned libraries use them unconditionally.
template <int R> OP opBswap(ARGS) { c.gpr[R] = __builtin_bswap32(c.gpr[R]); NEXT(p + 1); }
template <class T, bool A> OP opXadd(ARGS) {
    u8 m = p[1];
    const u8* q = p + 1;
    T b = reg<T>(c, m >> 3 & 7);
    if (m >= 0xC0) {
        T a = reg<T>(c, m & 7), r = Add::f<T>(c, a, b);
        setReg<T>(c, m >> 3 & 7, a);
        setReg<T>(c, m & 7, r);
        NEXT(p + 2);
    }
    int seg;
    u32 off = ea<A>(c, q, st, seg);
    u8* mp = writePtr(c, seg, off, sizeof(T));
    T a = fetch<T>(mp), r = Add::f<T>(c, a, b);
    std::memcpy(mp, &r, sizeof r);
    setReg<T>(c, m >> 3 & 7, a);
    NEXT(q);
}
template <class T, bool A> OP opCmpxchg(ARGS) {
    u8 m = p[1];
    const u8* q = p + 1;
    u8* mp = nullptr;
    T v;
    if (m >= 0xC0) { v = reg<T>(c, m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); mp = writePtr(c, seg, off, sizeof(T)); v = fetch<T>(mp); }
    T acc = reg<T>(c, R_AX), src = reg<T>(c, m >> 3 & 7);
    Sub::f<T>(c, acc, v);
    if (acc == v) { if (mp) std::memcpy(mp, &src, sizeof src); else setReg<T>(c, m & 7, src); }
    else setReg<T>(c, R_AX, v);
    NEXT(q);
}
template <bool A> OP opArpl(ARGS) {
    u8 m = p[1];
    const u8* q = p + 1;
    u16 src = c.r16(m >> 3 & 7), v;
    u8* mp = nullptr;
    if (m >= 0xC0) { v = c.r16(m & 7); q++; }
    else { int seg; u32 off = ea<A>(c, q, st, seg); mp = writePtr(c, seg, off, 2); v = fetch<u16>(mp); }
    bool adjust = (v & 3) < (src & 3);
    if (adjust) {
        v = u16((v & ~3) | (src & 3));
        if (mp) std::memcpy(mp, &v, 2); else c.set16(m & 7, v);
    }
    setZF(c, adjust);
    NEXT(q);
}

// ---- dispatch tables -----------------------------------------------------------------------------
template <size_t... I, class F> constexpr void each(std::index_sequence<I...>, F f) {
    (f(std::integral_constant<int, int(I)>{}), ...);
}
template <int N, class F> constexpr void times(F f) { each(std::make_index_sequence<size_t(N)>{}, f); }

template <bool O, bool A> constexpr std::array<Fn, 256> makeOps() {
    using V = std::conditional_t<O, u32, u16>;
    std::array<Fn, 256> t{};
    for (Fn& f : t) f = opUndefined;

    auto aluRow = [&t]<class F>(int base, F) constexpr {
        t[size_t(base) + 0] = aluEG<u8, A, F>;
        t[size_t(base) + 1] = aluEG<V, A, F>;
        t[size_t(base) + 2] = aluGE<u8, A, F>;
        t[size_t(base) + 3] = aluGE<V, A, F>;
        t[size_t(base) + 4] = aluAI<u8, F>;
        t[size_t(base) + 5] = aluAI<V, F>;
    };
    aluRow(0x00, Add{}); aluRow(0x08, Or{});  aluRow(0x10, Adc{}); aluRow(0x18, Sbb{});
    aluRow(0x20, And{}); aluRow(0x28, Sub{}); aluRow(0x30, Xor{}); aluRow(0x38, Cmp{});

    t[0x06] = pushSeg<V, S_ES>; t[0x07] = popSeg<V, S_ES>;
    t[0x0E] = pushSeg<V, S_CS>; t[0x0F] = pre0F;
    t[0x16] = pushSeg<V, S_SS>; t[0x17] = popSS<V>;
    t[0x1E] = pushSeg<V, S_DS>; t[0x1F] = popSeg<V, S_DS>;
    t[0x26] = preSeg<S_ES>; t[0x27] = opDaa;
    t[0x2E] = preSeg<S_CS>; t[0x2F] = opDas;
    t[0x36] = preSeg<S_SS>; t[0x37] = opAaaAas<1>;
    t[0x3E] = preSeg<S_DS>; t[0x3F] = opAaaAas<-1>;

    times<8>([&t](auto r) constexpr {
        constexpr int R = decltype(r)::value;
        t[0x40 + R] = incReg<V, R>; t[0x48 + R] = decReg<V, R>;
        t[0x50 + R] = pushReg<V, R>; t[0x58 + R] = popReg<V, R>;
        t[0x90 + R] = R ? Fn(xchgA<V, R>) : Fn(opNop);
        t[0xB0 + R] = movRI<u8, R>; t[0xB8 + R] = movRI<V, R>;
        t[0xD8 + R] = opEsc<V, A>;
    });
    times<16>([&t](auto r) constexpr { constexpr int CC = decltype(r)::value; t[0x70 + CC] = jcc8<V, CC>; });

    t[0x60] = opPusha<V>; t[0x61] = opPopa<V>;
    t[0x62] = opBound<V, A>; t[0x63] = opArpl<A>;
    t[0x64] = preSeg<S_FS>; t[0x65] = preSeg<S_GS>;
    t[0x66] = preSize<kO32>; t[0x67] = preSize<kA32>;
    t[0x68] = pushImm<V, V>; t[0x69] = imulGE<V, A, V>;
    t[0x6A] = pushImm<V, u8>; t[0x6B] = imulGE<V, A, u8>;
    t[0x6C] = opIns<u8, A>; t[0x6D] = opIns<V, A>;
    t[0x6E] = opOuts<u8, A>; t[0x6F] = opOuts<V, A>;

    t[0x80] = t[0x82] = grp1<u8, A, u8>;
    t[0x81] = grp1<V, A, V>; t[0x83] = grp1<V, A, u8>;
    t[0x84] = aluEG<u8, A, Test>; t[0x85] = aluEG<V, A, Test>;
    t[0x86] = opXchg<u8, A>; t[0x87] = opXchg<V, A>;
    t[0x88] = movEG<u8, A>; t[0x89] = movEG<V, A>;
    t[0x8A] = movGE<u8, A>; t[0x8B] = movGE<V, A>;
    t[0x8C] = movES<V, A>; t[0x8D] = opLea<V, A>; t[0x8E] = movSE<A>; t[0x8F] = popE<V, A>;

    t[0x98] = opCbw<V>; t[0x99] = opCwd<V>;
    t[0x9A] = callFar<V>; t[0x9B] = opFwait;
    t[0x9C] = opPushf<V>; t[0x9D] = opPopf<V>; t[0x9E] = opSahf; t[0x9F] = opLahf;

    t[0xA0] = movAO<u8, A>; t[0xA1] = movAO<V, A>; t[0xA2] = movOA<u8, A>; t[0xA3] = movOA<V, A>;
    t[0xA4] = opMovs<u8, A>; t[0xA5] = opMovs<V, A>; t[0xA6] = opCmps<u8, A>; t[0xA7] = opCmps<V, A>;
    t[0xA8] = aluAI<u8, Test>; t[0xA9] = aluAI<V, Test>;
    t[0xAA] = opStos<u8, A>; t[0xAB] = opStos<V, A>; t[0xAC] = opLods<u8, A>; t[0xAD] = opLods<V, A>;
    t[0xAE] = opScas<u8, A>; t[0xAF] = opScas<V, A>;

    t[0xC0] = grp2<u8, A, CountFrom::Imm>; t[0xC1] = grp2<V, A, CountFrom::Imm>;
    t[0xC2] = retN<V, true>; t[0xC3] = retN<V, false>;
    t[0xC4] = loadFar<V, A, S_ES>; t[0xC5] = loadFar<V, A, S_DS>;
    t[0xC6] = movEI<u8, A>; t[0xC7] = movEI<V, A>;
    t[0xC8] = opEnter<V>; t[0xC9] = opLeave<V>;
    t[0xCA] = retFar<V, true>; t[0xCB] = retFar<V, false>;
    t[0xCC] = opInt3; t[0xCD] = opInt; t[0xCE] = opInto; t[0xCF] = opIret<V>;

    t[0xD0] = grp2<u8, A, CountFrom::One>; t[0xD1] = grp2<V, A, CountFrom::One>;
    t[0xD2] = grp2<u8, A, CountFrom::Cl>; t[0xD3] = grp2<V, A, CountFrom::Cl>;
    t[0xD4] = opAam; t[0xD5] = opAad; t[0xD6] = opSalc; t[0xD7] = opXlat<A>;

    t[0xE0] = opLoop<V, A, 0>; t[0xE1] = opLoop<V, A, 1>; t[0xE2] = opLoop<V, A, 2>; t[0xE3] = opLoop<V, A, 3>;
    t[0xE4] = inI<u8>; t[0xE5] = inI<V>; t[0xE6] = outI<u8>; t[0xE7] = outI<V>;
    t[0xE8] = callV<V>; t[0xE9] = jmpV<V>; t[0xEA] = jmpFar<V>; t[0xEB] = jmp8<V>;
    t[0xEC] = inD<u8>; t[0xED] = inD<V>; t[0xEE] = outD<u8>; t[0xEF] = outD<V>;

    t[0xF0] = preLock; t[0xF1] = opHost; t[0xF2] = preRep<kRepNe>; t[0xF3] = preRep<kRepE>;
    t[0xF4] = opHlt; t[0xF5] = opCmc; t[0xF6] = grp3<u8, A>; t[0xF7] = grp3<V, A>;
    t[0xF8] = setCF<false>; t[0xF9] = setCF<true>; t[0xFA] = setIF<false>; t[0xFB] = setIF<true>;
    t[0xFC] = setDF<false>; t[0xFD] = setDF<true>; t[0xFE] = grp5<u8, A>; t[0xFF] = grp5<V, A>;
    return t;
}

template <bool O, bool A> constexpr std::array<Fn, 256> makeOps0F() {
    using V = std::conditional_t<O, u32, u16>;
    std::array<Fn, 256> t{};
    for (Fn& f : t) f = opUndefined;
    t[0x00] = grp6<V, A>; t[0x01] = grp7<V, A>;
    t[0x02] = opLarLsl<V, A, false>; t[0x03] = opLarLsl<V, A, true>;
    t[0x06] = t[0x08] = t[0x09] = opPrivileged;  // CLTS INVD WBINVD
    t[0x20] = movFromCr;
    t[0x21] = t[0x22] = t[0x23] = opPrivileged;
    times<16>([&t](auto r) constexpr {
        constexpr int CC = decltype(r)::value;
        t[0x80 + CC] = jccV<V, CC>;
        t[0x90 + CC] = opSet<CC, A>;
    });
    t[0xA0] = pushSeg<V, S_FS>; t[0xA1] = popSeg<V, S_FS>; t[0xA8] = pushSeg<V, S_GS>; t[0xA9] = popSeg<V, S_GS>;
    t[0xA3] = opBtReg<V, A, Bit::Test>; t[0xAB] = opBtReg<V, A, Bit::Set>;
    t[0xB3] = opBtReg<V, A, Bit::Reset>; t[0xBB] = opBtReg<V, A, Bit::Flip>;
    t[0xA4] = opDoubleShift<V, A, true, false>; t[0xA5] = opDoubleShift<V, A, true, true>;
    t[0xAC] = opDoubleShift<V, A, false, false>; t[0xAD] = opDoubleShift<V, A, false, true>;
    t[0xAF] = imulGE<V, A, void>;
    t[0xB0] = opCmpxchg<u8, A>; t[0xB1] = opCmpxchg<V, A>;
    t[0xB2] = loadFar<V, A, S_SS>; t[0xB4] = loadFar<V, A, S_FS>; t[0xB5] = loadFar<V, A, S_GS>;
    t[0xB6] = movX<V, A, u8, false>; t[0xB7] = movX<V, A, u16, false>;
    t[0xBE] = movX<V, A, u8, true>; t[0xBF] = movX<V, A, u16, true>;
    t[0xBA] = grp8<V, A>;
    t[0xBC] = opBitScan<V, A, false>; t[0xBD] = opBitScan<V, A, true>;
    t[0xC0] = opXadd<u8, A>; t[0xC1] = opXadd<V, A>;
    times<8>([&t](auto r) constexpr { constexpr int R = decltype(r)::value; t[0xC8 + R] = opBswap<R>; });
    return t;
}

constexpr std::array<std::array<Fn, 256>, 4> kOps = {
    makeOps<false, false>(), makeOps<true, false>(), makeOps<false, true>(), makeOps<true, true>()};
constexpr std::array<std::array<Fn, 256>, 4> kOps0F = {
    makeOps0F<false, false>(), makeOps0F<true, false>(), makeOps0F<false, true>(), makeOps0F<true, true>()};

// ---- run loop ------------------------------------------------------------------------------------
void traceInstruction(const Cpu& c) {
    const Cpu::SegCache& g = c.seg[S_CS];
    if (g.flags & mem::kHost) return;
    std::string text = "??";
    if (c.eip <= g.limit && g.flags) disassembleBytes(mem::g_arena + g.base + c.eip, u64(g.limit) + 1 - c.eip, c.eip, g.flags & mem::kBig, &text);
    mwlog::write("cpu", "%04X:%04X %-36s AX=%04X BX=%04X CX=%04X DX=%04X SI=%04X DI=%04X BP=%04X SP=%04X DS=%04X ES=%04X SS=%04X F=%04X",
                 c.cs(), c.eip, text.c_str(), c.ax(), c.bx(), c.cx(), c.dx(), c.si(), c.di(), c.bp(), c.sp(),
                 c.ds(), c.es(), c.ss(), c.flags() & 0xFFFF);
}

// The only ordinary call of a handler. It lives in a function of its own because preserve_none callees
// clobber every register, including the frame base pointer a function with a complex frame relies on.
[[gnu::noinline]] void enterHandlers(Cpu& c, Ctx& x, u64 n) { begin(c, x, x.code + c.eip, x.end, n, x.st0); }

// Executes up to budget instructions. Returns false when the host-return trap was reached.
bool execute(Cpu& c, u64 budget) {
    static const bool trace = mwlog::enabled("cpu");
    Ctx x;
    for (;;) {
        x.inHost = false;
        try {
            while (budget) {
                if (c.poll.load(std::memory_order_relaxed)) {
                    x.inHost = true;
                    cpuPoll(c);
                    x.inHost = false;
                }
                bool stepping = c.tf;
                u64 want = stepping || trace ? 1 : std::min(budget, kChunk);
                if (trace) traceInstruction(c);
                x.load(c);
                x.trap = false;
                x.synced = want;
                x.left = 0;
                enterHandlers(c, x, want);
                c.icount += x.synced - x.left;
                if (x.trap) return false;
                budget -= want - x.left;
                if (stepping) {
                    x.inHost = true;
                    cpuInterrupt(c, 1);
                    x.inHost = false;
                }
            }
            return true;
        } catch (const GuestFault& f) {
            // Faults of native API code carry their own meaning; CS:IP already tell which API it was.
            if (x.inHost) throw;
            c.eip = u32(x.start - x.code);
            if (!g_cpuFaultHook || !g_cpuFaultHook(c, f)) throw;
        }
    }
}

}  // namespace

namespace cpudetail {

void raise(GuestFault::Kind k, u16 sel, u32 off, const char* what) {
    GuestFault f;
    f.kind = k;
    f.sel = sel;
    f.off = off;
    f.what = what;
    throw f;
}

void segFault(const Cpu& c, int s, u32 off, u32 size, bool write) {
    static const char* const names[] = {"ES", "CS", "SS", "DS", "FS", "GS"};
    const Cpu::SegCache& g = c.seg[s];
    std::string what = write ? "write" : "read";
    if (!g.flags) what += c.sel[s] & 0xFFFC ? " through a freed selector" : " through a null selector";
    else if (u64(off) + size > u64(g.limit) + 1) what += " beyond the segment limit";
    else what += " to a read-only segment";
    what += std::string(" (") + names[s] + ")";
    raise(s == S_SS ? GuestFault::Stack : GuestFault::GP, c.sel[s], off, what.c_str());
}

}  // namespace cpudetail

// ==== Cpu =========================================================================================
Cpu::Cpu() : fpu(std::make_unique<Fpu>()) {}
Cpu::~Cpu() = default;

void Cpu::loadSeg(int s, u16 selector) {
    SegCache g = checkedCache(s, selector);
    sel[s] = s == S_CS ? u16((selector & ~3) | 3) : selector;
    seg[s] = g;
}

void Cpu::refreshSegs() {
    for (int s = 0; s < 6; s++) seg[s] = sel[s] & 0xFFFC ? makeCache(mem::desc(sel[s])) : SegCache{};
}

u32 Cpu::flags() const {
    return (otherFlags & 0x7000u) | 2u | u32(cf) | u32(pf(*this)) << 2 | u32(af) << 4 | u32(zf(*this)) << 6 |
           u32(sf(*this)) << 7 | u32(tf) << 8 | u32(iflag) << 9 | u32(df) << 10 | u32(of) << 11;
}

void Cpu::setFlags(u32 f) {
    setStatusFlags(*this, f & 0x80, f & 0x40, f & 0x10, f & 4, f & 1);
    tf = f & 0x100;
    iflag = f & 0x200;
    df = f & 0x400;
    of = f & 0x800;
    otherFlags = 2u | (f & 0x7000u);  // IOPL, NT; a 386 has neither AC nor ID
}

void Cpu::push16(u16 v) { push<u16>(*this, v); }
void Cpu::push32(u32 v) { push<u32>(*this, v); }
u16 Cpu::pop16() { return pop<u16>(*this); }
u32 Cpu::pop32() { return pop<u32>(*this); }

void Cpu::run() { while (execute(*this, ~u64(0))) {} }
bool Cpu::step(u64 n) { return execute(*this, n); }
