#include "core/fpu.h"

#include <array>
#include <cmath>

#include "core/cpu_internal.h"

using namespace cpudetail;

namespace {

using u128 = unsigned __int128;
using s128 = __int128;
constexpr u64 kTop = u64(1) << 63;

// ==== number format ===============================================================================
constexpr F80 kIndefinite{0xC000000000000000, 0xFFFF};
constexpr F80 make(bool neg, int biasedExp, u64 m) { return {m, u16((neg ? 0x8000 : 0) | biasedExp)}; }
constexpr F80 zero(bool neg) { return make(neg, 0, 0); }
constexpr F80 infinity(bool neg) { return make(neg, 0x7FFF, kTop); }
constexpr F80 kOne = make(false, 16383, kTop);

enum class Cls : u8 { Zero, Finite, Inf, QNaN, SNaN, Bad };  // Bad: encodings the 387 rejects
struct Num {   // unpacked: value = m / 2^63 * 2^e with the top bit of m set
    Cls cls = Cls::Zero;
    bool neg = false;
    bool denormal = false;
    s32 e = 0;
    u64 m = 0;
    bool nan() const { return cls >= Cls::QNaN; }
    bool isZero() const { return cls == Cls::Zero; }
    bool isInf() const { return cls == Cls::Inf; }
    bool finite() const { return cls == Cls::Finite; }
};

Num unpack(const F80& v) {
    Num n;
    n.neg = v.sign();
    n.m = v.m;
    int x = v.exp();
    if (x == 0x7FFF) {
        n.cls = !(v.m & kTop) ? Cls::Bad : v.m == kTop ? Cls::Inf : v.m & kTop >> 1 ? Cls::QNaN : Cls::SNaN;
    } else if (x == 0) {
        if (!v.m) return n;
        int lz = __builtin_clzll(v.m);
        n.cls = Cls::Finite;
        n.denormal = true;
        n.m = v.m << lz;
        n.e = 1 - 16383 - lz;
    } else if (!(v.m & kTop)) {
        n.cls = Cls::Bad;
    } else {
        n.cls = Cls::Finite;
        n.e = x - 16383;
    }
    return n;
}

// Rounding environment of one operation and the flags it produced.
enum Rc { Nearest, Down, Up, Chop };
struct Sf {
    int rc = Nearest;
    int prec = 64;        // significand bits kept by add/sub/mul/div/sqrt
    u16 flags = 0;
    bool up = false;      // last rounding increased the magnitude (reported in C1)
    bool unmaskedUE = false;

    Sf() = default;
    explicit Sf(const Fpu& f) : rc(f.cw >> 10 & 3), unmaskedUE(!(f.cw & Fpu::UE)) {
        int pc = f.cw >> 8 & 3;
        prec = pc == 0 ? 24 : pc == 2 ? 53 : 64;
    }
    F80 invalid() { flags |= Fpu::IE; return kIndefinite; }
    void denormals(const Num& a) { if (a.denormal) flags |= Fpu::DE; }
    void denormals(const Num& a, const Num& b) { if (a.denormal || b.denormal) flags |= Fpu::DE; }
};

// Does rounding away the tail (rem relative to half, in units of the last kept bit) increment?
bool roundsUp(int rc, bool neg, bool odd, bool inexact, bool aboveHalf, bool half) {
    switch (rc) {
    case Nearest: return aboveHalf || (half && odd);
    case Down: return neg && inexact;
    case Up: return !neg && inexact;
    default: return false;
    }
}

u128 shiftRightJam(u128 v, u32 n) {
    if (n == 0) return v;
    if (n >= 128) return v != 0;
    return v >> n | u128((v << (128 - n)) != 0);
}

struct Rounded { u64 m; bool carry; };
// Rounds a 128-bit significand to `keep` leading bits of its upper half.
Rounded roundTail(Sf& s, bool neg, u128 v, int keep) {
    int drop = 64 - keep;
    u64 hi = u64(v >> 64), lo = u64(v);
    u64 unit = u64(1) << drop, mask = unit - 1;
    u64 rem, half;
    bool sticky;
    if (drop) { rem = hi & mask; half = unit >> 1; sticky = lo != 0; }
    else { rem = lo; half = kTop; sticky = false; }
    bool inexact = rem || sticky;
    bool up = roundsUp(s.rc, neg, hi & unit, inexact, rem > half || (rem == half && sticky), rem == half && !sticky);
    hi &= ~mask;
    s.up = up;
    if (inexact) s.flags |= Fpu::PE;
    if (!up) return {hi, false};
    u64 r = hi + unit;
    return {r, r < hi || r == 0};
}

// Packs value = v / 2^127 * 2^e (top bit of v set) into an 80-bit register with the given precision.
F80 roundPack(Sf& s, bool neg, s32 e, u128 v, int prec) {
    if (e < -16382) [[unlikely]] {  // result below the normal range
        Sf probe = s;               // tininess is detected after rounding with an unbounded exponent
        probe.flags = 0;
        Rounded r = roundTail(probe, neg, v, prec);
        bool tiny = !(e == -16383 && r.carry);
        v = shiftRightJam(v, u32(-16382 - e));
        u16 before = s.flags;
        s.flags = 0;
        r = roundTail(s, neg, v, prec);
        bool inexact = s.flags & Fpu::PE;
        s.flags |= before;
        if (tiny && (inexact || s.unmaskedUE)) s.flags |= Fpu::UE;
        return make(neg, r.m & kTop ? 1 : 0, r.m);
    }
    Rounded r = roundTail(s, neg, v, prec);
    if (r.carry) { r.m = kTop; e++; }
    if (e > 16383) [[unlikely]] {
        s.flags |= Fpu::OE | Fpu::PE;
        bool toInf = s.rc == Nearest || (s.rc == Up && !neg) || (s.rc == Down && neg);
        s.up = toInf;
        return toInf ? infinity(neg) : make(neg, 0x7FFE, ~u64(0) << (64 - prec));
    }
    return make(neg, e + 16383, r.m);
}

F80 quiet(F80 v) { v.m |= kTop >> 1; return v; }

// Result of an operation with at least one NaN or unsupported operand.
F80 propagateNaN(Sf& s, const F80& a, const Num& na, const F80& b, const Num& nb) {
    if (na.cls == Cls::Bad || nb.cls == Cls::Bad) return s.invalid();
    bool sa = na.cls == Cls::SNaN, sb = nb.cls == Cls::SNaN;
    if (sa || sb) s.flags |= Fpu::IE;
    if (!na.nan()) return quiet(b);
    if (!nb.nan()) return quiet(a);
    if (sa != sb) return sa ? b : a;              // the quiet one wins
    if (a.m != b.m) return quiet(a.m > b.m ? a : b);  // then the larger significand
    return quiet(na.neg ? b : a);
}
F80 propagateNaN(Sf& s, const F80& a, const Num& na) {
    if (na.cls == Cls::Bad) return s.invalid();
    if (na.cls == Cls::SNaN) s.flags |= Fpu::IE;
    return quiet(a);
}

// ==== arithmetic ==================================================================================
F80 add(Sf& s, const F80& a, F80 b, bool subtract) {
    Num x = unpack(a), y = unpack(b);
    if (x.nan() || y.nan()) return propagateNaN(s, a, x, b, y);
    if (subtract) { y.neg = !y.neg; b.se ^= 0x8000; }
    if (x.isInf() || y.isInf()) {
        if (x.isInf() && y.isInf() && x.neg != y.neg) return s.invalid();
        s.denormals(x, y);
        return x.isInf() ? a : b;
    }
    s.denormals(x, y);
    if (x.isZero() && y.isZero()) return zero(x.neg == y.neg ? x.neg : s.rc == Down);
    if (y.isZero()) return roundPack(s, x.neg, x.e, u128(x.m) << 64, s.prec);
    if (x.isZero()) return roundPack(s, y.neg, y.e, u128(y.m) << 64, s.prec);
    if (y.e > x.e || (y.e == x.e && y.m > x.m)) std::swap(x, y);
    u128 p = u128(x.m) << 63, q = shiftRightJam(u128(y.m) << 63, u32(x.e - y.e));
    s32 e = x.e + 1;                               // the top bit of a 128-bit sum weighs 2^(e+1)
    u128 r = x.neg == y.neg ? p + q : p - q;
    if (!r) return zero(s.rc == Down);
    u64 hi = u64(r >> 64);
    int lz = hi ? __builtin_clzll(hi) : 64 + __builtin_clzll(u64(r));
    return roundPack(s, x.neg, e - lz, r << lz, s.prec);
}

F80 mul(Sf& s, const F80& a, const F80& b) {
    Num x = unpack(a), y = unpack(b);
    if (x.nan() || y.nan()) return propagateNaN(s, a, x, b, y);
    bool neg = x.neg != y.neg;
    if (x.isInf() || y.isInf()) {
        if (x.isZero() || y.isZero()) return s.invalid();
        s.denormals(x, y);
        return infinity(neg);
    }
    s.denormals(x, y);
    if (x.isZero() || y.isZero()) return zero(neg);
    u128 r = u128(x.m) * y.m;
    s32 e = x.e + y.e + 1;
    if (!(r >> 127)) { r <<= 1; e--; }
    return roundPack(s, neg, e, r, s.prec);
}

struct Quotient { u128 v; s32 e; };
Quotient divideNums(const Num& x, const Num& y) {
    bool less = x.m < y.m;
    u128 n = u128(x.m) << (less ? 64 : 63);
    u64 q = u64(n / y.m), rem = u64(n % y.m);
    // The tail only has to compare correctly with one half.
    u64 lo = rem == 0 ? 0 : rem > y.m - rem ? kTop | 1 : rem == y.m - rem ? kTop : 1;
    return {u128(q) << 64 | lo, x.e - y.e - less};
}
F80 div(Sf& s, const F80& a, const F80& b) {
    Num x = unpack(a), y = unpack(b);
    if (x.nan() || y.nan()) return propagateNaN(s, a, x, b, y);
    bool neg = x.neg != y.neg;
    if (x.isInf()) {
        if (y.isInf()) return s.invalid();
        s.denormals(y);
        return infinity(neg);
    }
    if (y.isInf()) { s.denormals(x); return zero(neg); }
    if (y.isZero()) {
        if (x.isZero()) return s.invalid();
        s.flags |= Fpu::ZE;
        return infinity(neg);
    }
    s.denormals(x, y);
    if (x.isZero()) return zero(neg);
    Quotient q = divideNums(x, y);
    return roundPack(s, neg, q.e, q.v, s.prec);
}

F80 squareRoot(Sf& s, const F80& a) {
    Num x = unpack(a);
    if (x.nan()) return propagateNaN(s, a, x);
    if (x.isZero()) return a;
    if (x.neg) return s.invalid();
    if (x.isInf()) return a;
    s.denormals(x);
    bool odd = x.e & 1;
    u128 v = u128(x.m) << (odd ? 64 : 63);         // in [2^126, 2^128), so the root has exactly 64 bits
    double guess = std::sqrt(double(v));
    u64 r = guess >= 18446744073709551615.0 ? ~u64(0) : u64(guess);
    r = u64((u128(r) + v / r) >> 1);               // one Newton step takes 52 bits beyond 64
    while (u128(r) * r > v) r--;
    while (r != ~u64(0) && u128(r + 1) * (r + 1) <= v) r++;
    u128 rem = v - u128(r) * r;
    u64 lo = rem == 0 ? 0 : rem > r ? kTop | 1 : 1;
    return roundPack(s, false, (x.e - odd) / 2, u128(r) << 64 | lo, s.prec);
}

// Condition codes of a comparison.
u16 compare(Sf& s, const F80& a, const F80& b, bool quietCompare) {
    Num x = unpack(a), y = unpack(b);
    if (x.nan() || y.nan()) {
        // FCOM objects to every NaN, FUCOM only to signalling ones and unsupported encodings.
        if (!quietCompare || x.cls >= Cls::SNaN || y.cls >= Cls::SNaN) s.flags |= Fpu::IE;
        return Fpu::C3 | Fpu::C2 | Fpu::C0;
    }
    s.denormals(x, y);
    if (x.isZero() && y.isZero()) return Fpu::C3;
    auto rank = [](const Num& n) { return n.isZero() ? -(1 << 20) : n.isInf() ? 1 << 20 : n.e; };
    int cmp;                                       // -1, 0, 1 for a < b, a == b, a > b
    bool xn = x.neg && !x.isZero(), yn = y.neg && !y.isZero();
    if (x.isZero()) cmp = yn ? 1 : -1;
    else if (y.isZero()) cmp = xn ? -1 : 1;
    else if (xn != yn) cmp = xn ? -1 : 1;
    else {
        int ex = rank(x), ey = rank(y);
        cmp = ex != ey ? (ex > ey ? 1 : -1) : x.isInf() || x.m == y.m ? 0 : x.m > y.m ? 1 : -1;
        if (xn) cmp = -cmp;
    }
    return cmp < 0 ? Fpu::C0 : cmp == 0 ? Fpu::C3 : 0;
}

// ==== conversions =================================================================================
F80 fromS64(s64 v) {
    if (!v) return zero(false);
    u64 m = v < 0 ? u64(0) - u64(v) : u64(v);
    int lz = __builtin_clzll(m);
    return make(v < 0, 16383 + 63 - lz, m << lz);
}

// IEEE single (8, 23) and double (11, 52).
template <int ExpBits, int FracBits> F80 fromIeee(Sf& s, u64 bits) {
    constexpr int kMax = (1 << ExpBits) - 1, kBias = kMax >> 1;
    bool neg = bits >> (ExpBits + FracBits) & 1;
    int x = int(bits >> FracBits) & kMax;
    u64 frac = bits & ((u64(1) << FracBits) - 1);
    if (x == kMax) {
        if (!frac) return infinity(neg);
        F80 r = make(neg, 0x7FFF, kTop | frac << (63 - FracBits));
        if (!(r.m & kTop >> 1)) s.flags |= Fpu::IE;
        return quiet(r);
    }
    if (x == 0) {
        if (!frac) return zero(neg);
        s.flags |= Fpu::DE;
        int lz = __builtin_clzll(frac);
        return make(neg, 16383 + (1 - kBias) + (63 - FracBits) - lz, frac << lz);
    }
    return make(neg, x - kBias + 16383, kTop | frac << (63 - FracBits));
}
template <int ExpBits, int FracBits> u64 toIeee(Sf& s, const F80& v) {
    constexpr int kMax = (1 << ExpBits) - 1, kBias = kMax >> 1;
    constexpr u64 kFrac = (u64(1) << FracBits) - 1;
    Num n = unpack(v);
    u64 sign = u64(n.neg) << (ExpBits + FracBits);
    u64 inf = u64(kMax) << FracBits;
    switch (n.cls) {
    case Cls::Zero: return sign;
    case Cls::Inf: return sign | inf;
    case Cls::Bad: s.flags |= Fpu::IE; return u64(1) << (ExpBits + FracBits) | inf | u64(1) << (FracBits - 1);
    case Cls::SNaN: s.flags |= Fpu::IE; [[fallthrough]];
    case Cls::QNaN: return sign | inf | u64(1) << (FracBits - 1) | (n.m >> (63 - FracBits) & kFrac);
    case Cls::Finite: break;
    }
    int x = n.e + kBias;
    u128 sig = u128(n.m) << 64;
    if (x <= 0) {
        Sf probe = s;
        Rounded r = roundTail(probe, n.neg, sig, FracBits + 1);
        bool tiny = !(x == 0 && r.carry);
        sig = shiftRightJam(sig, u32(1 - x));
        u16 before = s.flags;
        s.flags = 0;
        r = roundTail(s, n.neg, sig, FracBits + 1);
        bool inexact = s.flags & Fpu::PE;
        s.flags |= before;
        if (tiny && (inexact || s.unmaskedUE)) s.flags |= Fpu::UE;
        return sign | r.m >> (63 - FracBits);      // a carry into the integer bit yields exponent 1
    }
    Rounded r = roundTail(s, n.neg, sig, FracBits + 1);
    if (r.carry) { r.m = kTop; x++; }
    if (x >= kMax) {
        s.flags |= Fpu::OE | Fpu::PE;
        bool toInf = s.rc == Nearest || (s.rc == Up && !n.neg) || (s.rc == Down && n.neg);
        s.up = toInf;
        return sign | (toInf ? inf : inf - 1);
    }
    return sign | u64(x) << FracBits | (r.m >> (63 - FracBits) & kFrac);
}

struct IntParts { u64 mag; bool overflow; };
// |v| rounded to an integer according to the rounding mode.
IntParts toMagnitude(Sf& s, const Num& n) {
    if (n.isZero()) return {0, false};
    if (n.e >= 64) return {0, true};
    if (n.e == 63) return {n.m, false};
    // Put the binary point between the halves.
    u128 v = n.e < -1 ? u128(1) : (u128(n.m) << 64) >> (63 - n.e);
    u64 ip = u64(v >> 64), rem = u64(v);
    bool up = roundsUp(s.rc, n.neg, ip & 1, rem != 0, rem > kTop, rem == kTop);
    if (rem) s.flags |= Fpu::PE;
    s.up = up;
    return {ip + up, false};
}
s64 toInt(Sf& s, const F80& v, int bits) {
    s64 indefinite = s64(~u64(0) << (bits - 1));
    Num n = unpack(v);
    u16 before = s.flags;
    IntParts r = n.nan() || n.isInf() ? IntParts{0, true} : toMagnitude(s, n);
    u64 limit = (u64(1) << (bits - 1)) - (n.neg ? 0 : 1);
    if (r.overflow || r.mag > limit) { s.flags = before | Fpu::IE; s.up = false; return indefinite; }
    return n.neg ? s64(u64(0) - r.mag) : s64(r.mag);
}
F80 roundToInt(Sf& s, const F80& v) {
    Num n = unpack(v);
    if (n.nan()) return propagateNaN(s, v, n);
    if (!n.finite() || n.e >= 63) return v;
    s.denormals(n);
    IntParts r = toMagnitude(s, n);
    if (!r.mag) return zero(n.neg);
    int lz = __builtin_clzll(r.mag);
    return make(n.neg, 16383 + 63 - lz, r.mag << lz);
}

// ==== double-double kernel for the transcendentals ================================================
// About 104 bits; results are then rounded once to 64 bits, so pow(10, 2) style compositions in C
// run-time libraries come out as exact as on the real chip.
struct DD { double h = 0, l = 0; };
DD quickSum(double a, double b) { double s = a + b; return {s, b - (s - a)}; }
DD twoSum(double a, double b) { double s = a + b, bb = s - a; return {s, (a - (s - bb)) + (b - bb)}; }
DD operator+(DD a, DD b) {
    DD s = twoSum(a.h, b.h), t = twoSum(a.l, b.l);
    s = quickSum(s.h, s.l + t.h);
    return quickSum(s.h, s.l + t.l);
}
DD operator-(DD a) { return {-a.h, -a.l}; }
DD operator-(DD a, DD b) { return a + -b; }
DD operator*(DD a, DD b) {
    double p = a.h * b.h, e = __builtin_fma(a.h, b.h, -p);
    return quickSum(p, e + (a.h * b.l + a.l * b.h));
}
DD operator*(DD a, double b) {
    double p = a.h * b, e = __builtin_fma(a.h, b, -p);
    return quickSum(p, e + a.l * b);
}
DD operator/(DD a, DD b) {
    double q1 = a.h / b.h;
    DD r = a - b * q1;
    double q2 = r.h / b.h;
    r = r - b * q2;
    double q3 = r.h / b.h;
    return quickSum(q1, q2) + DD{q3, 0};
}
DD scale(DD a, int e) { return {std::ldexp(a.h, e), std::ldexp(a.l, e)}; }

constexpr DD kPi{0x1.921fb54442d18p+1, 0x1.1a62633145c07p-53};
constexpr DD kPi2{0x1.921fb54442d18p+0, 0x1.1a62633145c07p-54};
constexpr DD kPi4{0x1.921fb54442d18p-1, 0x1.1a62633145c07p-55};
constexpr DD k3Pi4{0x1.2d97c7f3321d2p+1, 0x1.a79394c9e8a0ap-54};
constexpr DD kLn2{0x1.62e42fefa39efp-1, 0x1.abc9e3b39803fp-56};
constexpr DD kInvLn2{0x1.71547652b82fep+0, 0x1.777d0ffda0d24p-56};
constexpr DD k2InvLn2{0x1.71547652b82fep+1, 0x1.777d0ffda0d24p-55};
constexpr DD kAtanEighths[9] = {
    {0, 0},
    {0x1.fd5ba9aac2f6ep-4, -0x1.cd37686760c17p-59},
    {0x1.f5b75f92c80ddp-3, 0x1.8ab6e3cf7afbdp-57},
    {0x1.6f61941e4def1p-2, -0x1.c63aae6f6e918p-56},
    {0x1.dac670561bb4fp-2, 0x1.a2b7f222f65e2p-56},
    {0x1.1e00babdefeb4p-1, -0x1.928df287a668fp-58},
    {0x1.4978fa3269ee1p-1, 0x1.2419a87f2a458p-56},
    {0x1.700a7c5784634p-1, -0x1.8c34d25aadef6p-56},
    {0x1.921fb54442d18p-1, 0x1.1a62633145c07p-55},
};
struct Tables {
    DD invFact[28];
    DD invOdd[20];   // 1 / (2k + 1)
    Tables() {
        invFact[0] = {1, 0};
        for (int i = 1; i < 28; i++) invFact[i] = invFact[i - 1] / DD{double(i), 0};
        for (int i = 0; i < 20; i++) invOdd[i] = DD{1, 0} / DD{double(2 * i + 1), 0};
    }
};
const Tables& tables() { static const Tables t; return t; }

DD sinPoly(DD r) {
    const Tables& t = tables();
    DD z = -(r * r), s = t.invFact[25];
    for (int k = 11; k >= 0; k--) s = s * z + t.invFact[2 * k + 1];
    return r * s;
}
DD cosPoly(DD r) {
    const Tables& t = tables();
    DD z = -(r * r), s = t.invFact[24];
    for (int k = 11; k >= 0; k--) s = s * z + t.invFact[2 * k];
    return s;
}
DD expm1Poly(DD r) {
    const Tables& t = tables();
    DD s = t.invFact[24];
    for (int k = 23; k >= 1; k--) s = s * r + t.invFact[k];
    return r * s;
}
DD atanhOver(DD s) {  // atanh(s) / s
    const Tables& t = tables();
    DD z = s * s, r = t.invOdd[17];
    for (int k = 16; k >= 0; k--) r = r * z + t.invOdd[k];
    return r;
}
DD atanUnit(DD v) {   // 0 <= v <= 1
    const Tables& t = tables();
    int j = int(v.h * 8 + 0.5);
    DD c{j / 8.0, 0};
    DD r = j ? (v - c) / (DD{1, 0} + v * c.h) : v;
    DD z = -(r * r), s = t.invOdd[11];
    for (int k = 10; k >= 0; k--) s = s * z + t.invOdd[k];
    return r * s + kAtanEighths[j];
}

DD significand(const Num& n) { return {double(n.m >> 11 << 11) * 0x1p-63, double(n.m & 0x7FF) * 0x1p-63}; }

// value = v * 2^e, always treated as inexact.
F80 packDD(Sf& s, DD v, s32 e, bool neg = false) {
    if (v.h < 0) { v = -v; neg = !neg; }
    if (v.h == 0) return zero(neg);
    int he;
    double hm = std::frexp(v.h, &he);
    s128 i = s128(u64(std::ldexp(hm, 53))) << 74;
    i += s128(std::ldexp(v.l, 127 - he));
    u128 u = u128(i);
    e += he;
    while (!(u >> 127)) { u <<= 1; e--; }
    return roundPack(s, neg, e, u | 1, 64);
}
// x moved by less than half a unit: the value of x(1 +- tiny) for any rounding mode.
F80 packNudged(Sf& s, const Num& n, bool larger) {
    u128 v = u128(n.m) << 64;
    s32 e = n.e;
    if (larger) v |= 1;
    else if (n.m == kTop) { v = (v - 1) << 1 | 1; e--; }
    else v--;
    return roundPack(s, n.neg, e, v, 64);
}

struct Reduced { DD r; int quadrant; };
// x = quadrant * pi/2 + r, |r| <= pi/4, exact enough for every x below 2^63.
Reduced reduceQuadrant(const Num& n) {
    if (n.e < -1) return {scale(significand(n), n.e), 0};
    static constexpr u64 k2OverPi[4] = {0xFE5163ABDEBBC561, 0xDB6295993C439041, 0xFC2757D1F534DDC0, 0xA2F9836E4E441529};
    u64 w[5] = {};
    u64 carry = 0;
    for (int i = 0; i < 4; i++) {
        u128 t = u128(n.m) * k2OverPi[i] + carry;
        w[i] = u64(t);
        carry = u64(t >> 64);
    }
    w[4] = carry;
    int point = 319 - n.e;                         // bit index of the units digit of x * 2/pi
    auto bits = [&w](int at) -> u64 {
        int i = at >> 6, sh = at & 63;
        u64 lo = i < 5 ? w[i] : 0, hi = i + 1 < 5 ? w[i + 1] : 0;
        return sh ? lo >> sh | hi << (64 - sh) : lo;
    };
    int q = int(bits(point) & 3);
    u64 f[3] = {bits(point - 192), bits(point - 128), bits(point - 64)};
    bool neg = f[2] >> 63;
    if (neg) {
        q = (q + 1) & 3;
        bool c = true;
        for (u64& v : f) { v = ~v + c; c = c && v == 0; }
    }
    int shift = 0;
    while (!f[2] && shift < 128) { f[2] = f[1]; f[1] = f[0]; f[0] = 0; shift += 64; }
    if (!f[2]) return {DD{}, q};
    int lz = __builtin_clzll(f[2]);
    if (lz) { f[2] = f[2] << lz | f[1] >> (64 - lz); f[1] = f[1] << lz | f[0] >> (64 - lz); }
    shift += lz;
    DD v = quickSum(double(f[2] >> 11 << 11), double((f[2] & 0x7FF) << 42 | f[1] >> 22) * 0x1p-42);
    v = scale(v, -64 - shift) * kPi2;
    return {neg ? -v : v, q};
}

struct SinCos { F80 sin, cos; bool range = false; };  // range: |x| >= 2^63, operand left alone
enum : int { kWantSin = 1, kWantCos = 2, kWantTan = 4 };
SinCos circular(Sf& s, const F80& a, int want) {
    Num n = unpack(a);
    SinCos o;
    if (n.nan()) { o.sin = o.cos = propagateNaN(s, a, n); return o; }
    if (n.isInf()) { o.sin = o.cos = s.invalid(); return o; }
    if (n.isZero()) { o.sin = a; o.cos = kOne; return o; }
    if (n.e >= 63) { o.range = true; return o; }
    s.denormals(n);
    if (n.e < -34) {  // sin x and tan x differ from x by less than x^3; cos x from 1 by x^2/2
        if (want & kWantCos) { Num one = unpack(kOne); o.cos = packNudged(s, one, false); }
        if (want & (kWantSin | kWantTan)) o.sin = packNudged(s, n, want & kWantTan);
        return o;
    }
    Reduced r = reduceQuadrant(n);
    DD sn = sinPoly(r.r), cs = cosPoly(r.r);
    if (r.quadrant & 1) { DD t = sn; sn = cs; cs = -t; }
    if (r.quadrant & 2) { sn = -sn; cs = -cs; }
    if (n.neg) sn = -sn;
    if (want & kWantTan) o.sin = packDD(s, sn / cs, 0);
    if (want & kWantCos) o.cos = packDD(s, cs, 0);
    if (want & kWantSin) o.sin = packDD(s, sn, 0);
    return o;
}

F80 exp2m1(Sf& s, const F80& a) {
    Num n = unpack(a);
    if (n.nan()) return propagateNaN(s, a, n);
    if (n.isInf()) return n.neg ? make(true, 16383, kTop) : a;
    if (n.isZero()) return a;
    s.denormals(n);
    if (n.e < -64) return packDD(s, significand(n) * kLn2, n.e, n.neg);
    if (n.e < 0) { DD x = scale(significand(n), n.e) * kLn2; return packDD(s, expm1Poly(n.neg ? -x : x), 0); }
    if (n.e == 0 && n.m == kTop) return n.neg ? make(true, 16382, kTop) : a;
    // Outside the documented range -1..1: continue the function instead of returning garbage.
    if (n.e >= 15) {
        if (n.neg) return packNudged(s, unpack(make(true, 16383, kTop)), false);
        s.flags |= Fpu::OE | Fpu::PE;
        return infinity(false);
    }
    double whole = std::trunc(std::ldexp(double(n.m), n.e - 63));
    DD frac = scale(significand(n), n.e) - DD{whole, 0};
    DD y = expm1Poly((n.neg ? -frac : frac) * kLn2) + DD{1, 0};
    Sf wide = s;
    wide.prec = 64;
    F80 p = packDD(wide, y, s32(n.neg ? -whole : whole));
    F80 r = add(wide, p, kOne, true);
    s.flags |= wide.flags;
    s.up = wide.up;
    return r;
}

// y * (k + log2(m)), where log2(m) = 2 / ln 2 * atanh((m - 1) / (m + 1)) and the caller supplies that
// fraction as numer / denom.
F80 packLog(Sf& s, const Num& y, DD numer, DD denom, s32 k) {
    DD t = numer / denom;
    DD v = t * atanhOver(t) * k2InvLn2;
    if (k) v = DD{double(k), 0} + v;
    return packDD(s, significand(y) * v, y.e, y.neg);
}

F80 yLog2x(Sf& s, const F80& ya, const F80& xa) {
    Num x = unpack(xa), y = unpack(ya);
    if (x.nan() || y.nan()) return propagateNaN(s, ya, y, xa, x);
    if (x.isZero()) {
        if (y.isZero()) return s.invalid();
        if (!y.isInf()) s.flags |= Fpu::ZE;
        return infinity(!y.neg);
    }
    if (x.neg) return s.invalid();
    if (x.isInf()) {
        if (y.isZero()) return s.invalid();
        s.denormals(y);
        return infinity(y.neg);
    }
    bool isOne = x.e == 0 && x.m == kTop, below = x.e < 0;
    if (y.isInf()) {
        if (isOne) return s.invalid();
        s.denormals(x);
        return infinity(y.neg != below);
    }
    s.denormals(x, y);
    if (isOne) return zero(y.neg);
    if (y.isZero()) return zero(y.neg != below);
    if (x.m == kTop) {  // power of two: the logarithm is an integer
        Sf wide = s;
        wide.prec = 64;
        Num n = y;
        u64 k = u64(std::abs(x.e));
        u128 p = u128(n.m) * k;
        int lz = p >> 64 ? __builtin_clzll(u64(p >> 64)) : 64 + __builtin_clzll(u64(p));
        F80 r = roundPack(wide, y.neg != below, n.e + 64 - lz, p << lz, 64);
        s.flags |= wide.flags;
        s.up = wide.up;
        return r;
    }
    s32 k = x.e;
    DD m = significand(x);
    if (m.h > 1.4142135623730951) { m = scale(m, -1); k++; }
    return packLog(s, y, m - DD{1, 0}, m + DD{1, 0}, k);
}

F80 yLog2x1(Sf& s, const F80& ya, const F80& xa) {
    Num x = unpack(xa), y = unpack(ya);
    if (x.nan() || y.nan()) return propagateNaN(s, ya, y, xa, x);
    if (x.neg && (x.isInf() || x.e >= 0)) return s.invalid();
    if (x.isInf()) return y.isZero() ? s.invalid() : infinity(y.neg);
    if (x.isZero()) {
        if (y.isInf()) return s.invalid();
        s.denormals(y);
        return zero(x.neg != y.neg);
    }
    s.denormals(x, y);
    if (y.isInf()) return infinity(y.neg != x.neg);
    if (y.isZero()) return zero(y.neg != x.neg);
    if (x.e < -70) return packDD(s, significand(y) * significand(x) * kInvLn2, x.e + y.e, x.neg != y.neg);
    if (x.e >= -1) {  // may leave the documented range; 1 + x keeps enough bits here
        DD d = scale(significand(x), x.e > 100 ? 100 : x.e);
        if (x.e > 100) return yLog2x(s, ya, xa);
        DD v = DD{1, 0} + (x.neg ? -d : d);
        int k;
        std::frexp(v.h, &k);
        k--;
        DD m = scale(v, -k);
        if (m.h > 1.4142135623730951) { m = scale(m, -1); k++; }
        if (m.h == 1 && m.l == 0) return packDD(s, significand(y) * DD{double(k), 0}, y.e, y.neg);
        return packLog(s, y, m - DD{1, 0}, m + DD{1, 0}, k);
    }
    DD d = scale(significand(x), x.e);
    if (x.neg) d = -d;
    return packLog(s, y, d, DD{2, 0} + d, 0);
}

F80 arcTangent(Sf& s, const F80& ya, const F80& xa) {
    Num x = unpack(xa), y = unpack(ya);
    if (x.nan() || y.nan()) return propagateNaN(s, ya, y, xa, x);
    if (!(y.isZero() && !x.finite())) s.denormals(x, y);
    if (y.isZero() || (x.isInf() && !y.isInf())) return x.neg ? packDD(s, kPi, 0, y.neg) : zero(y.neg);
    if (y.isInf()) return packDD(s, !x.isInf() ? kPi2 : x.neg ? k3Pi4 : kPi4, 0, y.neg);
    if (x.isZero()) return packDD(s, kPi2, 0, y.neg);
    s32 d = y.e - x.e;
    if (d > 66) return packDD(s, kPi2 - DD{x.neg ? -0x1p-66 : 0x1p-66, 0}, 0, y.neg);
    if (d < -66) {
        if (x.neg) return packDD(s, kPi - DD{0x1p-66, 0}, 0, y.neg);
        Quotient q = divideNums(y, x);             // atan t = t - t^3/3, indistinguishable from t - ulp/2^k
        u128 v = q.v ? q.v - 1 : q.v;
        if (!(v >> 127)) { v = v << 1 | 1; q.e--; }
        return roundPack(s, y.neg, q.e, v | 1, 64);
    }
    DD a = scale(significand(y), d), b = significand(x);
    bool swap = a.h > b.h || (a.h == b.h && a.l > b.l);
    DD r = atanUnit(swap ? b / a : a / b);
    if (swap) r = kPi2 - r;
    if (x.neg) r = kPi - r;
    return packDD(s, r, 0, y.neg);
}

// ==== partial remainder, scaling ==================================================================
// Quotient bits go to C0 C3 C1; C2 tells the program to loop.
F80 remainder(Sf& s, const F80& a, const F80& b, bool ieee, u16& cc) {
    Num x = unpack(a), y = unpack(b);
    cc = 0;
    if (x.nan() || y.nan()) return propagateNaN(s, a, x, b, y);
    if (x.isInf() || y.isZero()) return s.invalid();
    s.denormals(x, y);
    if (x.isZero() || y.isInf()) return a;
    s32 d = x.e - y.e;
    bool neg = x.neg;
    u64 q = 0, r;
    s32 e;                                         // the remainder is r / 2^63 * 2^e
    if (d >= 64) {
        // Take 32..63 quotient bits so that the last round of a reduction loop sees the low ones.
        int n = 32 + d % 32;
        r = u64((u128(x.m) << n) % y.m);
        e = x.e - n;
        cc = Fpu::C2;
    } else if (d >= 0) {
        u128 n = u128(x.m) << d;
        q = u64(n / y.m);
        r = u64(n % y.m);
        e = y.e;
        if (ieee && (r > y.m - r || (r == y.m - r && (q & 1)))) { r = y.m - r; q++; neg = !neg; }
    } else if (ieee && d == -1 && x.m > y.m) {     // between half of |b| and |b|: rounds to one
        u128 diff = (u128(y.m) << 1) - x.m;        // in units of 2^(x.e - 63)
        q = 1;
        neg = !neg;
        r = u64(diff);
        e = x.e;
    } else {
        r = x.m;
        e = x.e;
    }
    if (cc == 0) cc = u16((q & 4 ? Fpu::C0 : 0) | (q & 2 ? Fpu::C3 : 0) | (q & 1 ? Fpu::C1 : 0));
    if (!r) return zero(x.neg);
    int lz = __builtin_clzll(r);
    return roundPack(s, neg, e - lz, u128(r << lz) << 64, 64);
}

F80 scaleByPower(Sf& s, const F80& a, const F80& b) {
    Num x = unpack(a), y = unpack(b);
    if (x.nan() || y.nan()) return propagateNaN(s, a, x, b, y);
    if (y.isInf()) {
        if (y.neg) { if (x.isInf()) return s.invalid(); s.denormals(x); return zero(x.neg); }
        if (x.isZero()) return s.invalid();
        s.denormals(x);
        return infinity(x.neg);
    }
    s.denormals(x, y);
    if (!x.finite() || y.isZero()) return a;
    s32 n = y.e < 0 ? 0 : y.e > 16 ? 1 << 17 : s32(y.m >> (63 - y.e));
    return roundPack(s, x.neg, x.e + (y.neg ? -n : n), u128(x.m) << 64, 64);
}

// ==== instruction execution =======================================================================
// Loads one of the built-in constants, rounded as the control word demands.
F80 constant(const Fpu& f, int i) {
    struct K { u16 se; u64 m; bool above; };       // truncated value and whether the tail exceeds 1/2
    static constexpr K k[7] = {
        {0x3FFF, kTop, false},                     // 1 (exact)
        {0x4000, 0xD49A784BCD1B8AFE, false},       // log2 10
        {0x3FFF, 0xB8AA3B295C17F0BB, true},        // log2 e
        {0x4000, 0xC90FDAA22168C234, true},        // pi
        {0x3FFD, 0x9A209A84FBCFF798, true},        // log10 2
        {0x3FFE, 0xB17217F7D1CF79AB, true},        // ln 2
        {0, 0, false},                             // 0 (exact)
    };
    const K& c = k[i];
    int rc = f.cw >> 10 & 3;
    bool exact = i == 0 || i == 6;
    return {c.m + (!exact && (rc == Up || (rc == Nearest && c.above))), c.se};
}

u16 examine(const Fpu& f) {
    const F80& v = f.st();
    u16 r = v.sign() ? Fpu::C1 : 0;
    if (f.isEmpty()) return r | Fpu::C3 | Fpu::C0;
    Num n = unpack(v);
    switch (n.cls) {
    case Cls::Zero: return r | Fpu::C3;
    case Cls::Inf: return r | Fpu::C2 | Fpu::C0;
    case Cls::QNaN: case Cls::SNaN: return r | Fpu::C0;
    case Cls::Bad: return r;
    case Cls::Finite: break;
    }
    return r | (n.denormal ? Fpu::C3 | Fpu::C2 : Fpu::C2);
}

F80 fromBcd(const u8* p) {
    u64 v = 0;
    for (int i = 8; i >= 0; i--) v = v * 100 + (p[i] >> 4) * 10u + (p[i] & 15);
    F80 r = fromS64(s64(v));
    if (p[9] & 0x80) r.se |= 0x8000;
    return r;
}
void toBcd(Sf& s, const F80& v, u8* p) {
    Num n = unpack(v);
    u16 before = s.flags;
    IntParts r = n.nan() || n.isInf() ? IntParts{0, true} : toMagnitude(s, n);
    if (r.overflow || r.mag > 999999999999999999u) {
        s.flags = before | Fpu::IE;
        s.up = false;
        static constexpr u8 kBad[10] = {0, 0, 0, 0, 0, 0, 0, 0xC0, 0xFF, 0xFF};
        std::memcpy(p, kBad, 10);
        return;
    }
    for (int i = 0; i < 9; i++) { u8 d = u8(r.mag % 100); r.mag /= 100; p[i] = u8(d / 10 << 4 | d % 10); }
    p[9] = n.neg ? 0x80 : 0;
}

// One instruction. Every form first performs all memory checks, then changes the FPU.
struct Exec {
    Cpu& c;
    Fpu& f;
    int seg;
    u32 off;
    bool o32;

    const u8* rd(u32 n) { return readPtr(c, seg, off, n); }
    u8* wr(u32 n) { return writePtr(c, seg, off, n); }
    template <class T> T get() { return load<T>(c, seg, off); }

    void clearC1() { f.sw &= u16(~Fpu::C1); }
    void finish(const Sf& s) {
        if (s.up && (s.flags & Fpu::PE)) f.sw |= Fpu::C1;
        f.raise(s.flags);
    }
    void codes(u16 cc) { f.sw = u16((f.sw & ~Fpu::CC) | cc); }
    bool underflow(int i, int j = 0) {             // any of the registers empty: stack fault
        if (!f.isEmpty(i) && !f.isEmpty(j)) return false;
        clearC1();
        f.raise(Fpu::IE | Fpu::SF);
        return true;
    }
    void setSt(int i, const F80& v) {
        int r = (f.top + i) & 7;
        f.reg[r] = v;
        f.emptyMask &= u8(~(1 << r));
    }

    static F80 arith(Sf& s, int op, const F80& a, const F80& b) {
        switch (op) {
        case 0: return add(s, a, b, false);
        case 1: return mul(s, a, b);
        case 4: return add(s, a, b, true);
        case 5: return add(s, b, a, true);
        case 6: return div(s, a, b);
        default: return div(s, b, a);
        }
    }
    // op as in the ModRM reg field: 0 add 1 mul 2 com 3 comp 4 sub 5 subr 6 div 7 divr.
    void memOp(int op, Sf s, const F80& b) {
        clearC1();
        if (op == 2 || op == 3) {
            if (underflow(0)) codes(Fpu::C3 | Fpu::C2 | Fpu::C0);
            else { u16 cc = compare(s, f.st(), b, false); codes(cc); finish(s); }
            if (op == 3) f.drop();
            return;
        }
        if (underflow(0)) { setSt(0, kIndefinite); return; }
        F80 r = arith(s, op, f.st(), b);
        setSt(0, r);
        finish(s);
    }
    void regOp(int op, int i, bool toSti, int pops) {
        clearC1();
        if (op == 2 || op == 3) { compareReg(i, false, pops); return; }
        int dst = toSti ? i : 0;
        if (underflow(0, i)) setSt(dst, kIndefinite);
        else {
            Sf s(f);
            F80 r = arith(s, op, f.st(0), f.st(i));
            setSt(dst, r);
            finish(s);
        }
        if (pops) f.drop();
    }
    void compareReg(int i, bool quietCompare, int pops) {
        clearC1();
        if (underflow(0, i)) codes(Fpu::C3 | Fpu::C2 | Fpu::C0);
        else {
            Sf s(f);
            codes(compare(s, f.st(0), f.st(i), quietCompare));
            finish(s);
        }
        while (pops--) f.drop();
    }
    template <int E, int F, class T> F80 loadIeee(Sf& s) { return fromIeee<E, F>(s, get<T>()); }
    void loadPush(const Sf& s, const F80& v) {
        clearC1();
        f.raise(s.flags);
        f.push(v);
    }
    template <int E, int F, class T> void storeIeee(bool popIt) {
        u8* p = wr(sizeof(T));
        clearC1();
        Sf s(f);
        T v = T(toIeee<E, F>(s, underflow(0) ? kIndefinite : f.st()));
        std::memcpy(p, &v, sizeof v);
        finish(s);
        if (popIt) f.drop();
    }
    template <class T> void storeInt(bool popIt) {
        u8* p = wr(sizeof(T));
        clearC1();
        Sf s(f);
        T v = underflow(0) ? T(T(1) << (sizeof(T) * 8 - 1)) : T(toInt(s, f.st(), int(sizeof(T) * 8)));
        std::memcpy(p, &v, sizeof v);
        finish(s);
        if (popIt) f.drop();
    }

    // Environment image: 7 fields of 2 or 4 bytes (protected-mode layout).
    u32 envSize() const { return o32 ? 28 : 14; }
    void putEnv(u8* p) {
        if (o32) {
            u32 v[7] = {0xFFFF0000u | f.cw, 0xFFFF0000u | f.status(), 0xFFFF0000u | f.tagWord(),
                        f.ip, u32(f.opcode & 0x7FF) << 16 | f.cs, f.dp, 0xFFFF0000u | f.ds};
            std::memcpy(p, v, sizeof v);
        } else {
            u16 v[7] = {f.cw, f.status(), f.tagWord(), u16(f.ip), f.cs, u16(f.dp), f.ds};
            std::memcpy(p, v, sizeof v);
        }
    }
    void getEnv(const u8* p) {
        u32 v[7];
        if (o32) std::memcpy(v, p, sizeof v);
        else for (int i = 0; i < 7; i++) { u16 w; std::memcpy(&w, p + i * 2, 2); v[i] = w; }
        f.cw = u16(v[0]) | 0x40;
        f.setStatus(u16(v[1]));
        f.setTagWord(u16(v[2]));
        f.ip = v[3];
        f.cs = u16(v[4]);
        if (o32) f.opcode = v[4] >> 16 & 0x7FF;
        f.dp = v[5];
        f.ds = u16(v[6]);
        f.setControl(u16(v[0]));
    }

    void memory(u32 op);
    void registers(u32 op);
    void function(int n);
};

[[noreturn, gnu::cold]] void reservedEscape() { raise(GuestFault::InvalidOpcode, 0, 0, "reserved coprocessor opcode"); }

void Exec::memory(u32 op) {
    int esc = int(op >> 8), r = op >> 3 & 7;
    switch (esc) {
    case 0: { Sf s(f); F80 b = loadIeee<8, 23, u32>(s); memOp(r, s, b); return; }
    case 2: { F80 b = fromS64(get<s32>()); memOp(r, Sf(f), b); return; }
    case 4: { Sf s(f); F80 b = loadIeee<11, 52, u64>(s); memOp(r, s, b); return; }
    case 6: { F80 b = fromS64(get<s16>()); memOp(r, Sf(f), b); return; }
    case 1:
        switch (r) {
        case 0: { Sf s(f); F80 v = loadIeee<8, 23, u32>(s); loadPush(s, v); return; }
        case 2: case 3: storeIeee<8, 23, u32>(r == 3); return;
        case 4: getEnv(rd(envSize())); return;
        case 5: f.setControl(get<u16>()); return;
        case 6: putEnv(wr(envSize())); f.setControl(f.cw | 0x3F); return;
        case 7: store<u16>(c, seg, off, f.cw); return;
        default: reservedEscape();
        }
    case 3:
        switch (r) {
        case 0: loadPush(Sf(), fromS64(get<s32>())); return;
        case 2: case 3: storeInt<u32>(r == 3); return;
        case 5: { F80 v; const u8* p = rd(10); std::memcpy(&v.m, p, 8); std::memcpy(&v.se, p + 8, 2); loadPush(Sf(), v); return; }
        case 7: {
            u8* p = wr(10);
            clearC1();
            F80 v = underflow(0) ? kIndefinite : f.st();
            std::memcpy(p, &v.m, 8);
            std::memcpy(p + 8, &v.se, 2);
            f.drop();
            return;
        }
        default: reservedEscape();
        }
    case 5:
        switch (r) {
        case 0: { Sf s(f); F80 v = loadIeee<11, 52, u64>(s); loadPush(s, v); return; }
        case 2: case 3: storeIeee<11, 52, u64>(r == 3); return;
        case 4: {
            const u8* p = rd(envSize() + 80);
            getEnv(p);
            p += envSize();
            for (int i = 0; i < 8; i++, p += 10) { std::memcpy(&f.st(i).m, p, 8); std::memcpy(&f.st(i).se, p + 8, 2); }
            return;
        }
        case 6: {
            u8* p = wr(envSize() + 80);
            putEnv(p);
            p += envSize();
            for (int i = 0; i < 8; i++, p += 10) { std::memcpy(p, &f.st(i).m, 8); std::memcpy(p + 8, &f.st(i).se, 2); }
            f.reset();
            return;
        }
        case 7: store<u16>(c, seg, off, f.status()); return;
        default: reservedEscape();
        }
    default:  // DF
        switch (r) {
        case 0: loadPush(Sf(), fromS64(get<s16>())); return;
        case 2: case 3: storeInt<u16>(r == 3); return;
        case 4: loadPush(Sf(), fromBcd(rd(10))); return;
        case 5: loadPush(Sf(), fromS64(get<s64>())); return;
        case 6: {
            u8* p = wr(10);
            clearC1();
            Sf s(f);
            toBcd(s, underflow(0) ? kIndefinite : f.st(), p);
            finish(s);
            f.drop();
            return;
        }
        case 7: storeInt<u64>(true); return;
        default: reservedEscape();
        }
    }
}

void Exec::registers(u32 op) {
    int esc = int(op >> 8), r = op >> 3 & 7, i = op & 7;
    switch (esc) {
    case 0: regOp(r, i, false, r == 3 ? 1 : 0); return;
    case 1:
        if (r >= 4) { function(op & 31); return; }
        clearC1();
        if (r == 0) {                              // FLD ST(i)
            F80 v = underflow(i) ? kIndefinite : f.st(i);
            f.push(v);
        } else if (r == 1) {                       // FXCH
            bool ei = f.isEmpty(i), e0 = f.isEmpty(0);
            if (ei || e0) underflow(0, i);
            F80 a = e0 ? kIndefinite : f.st(0), b = ei ? kIndefinite : f.st(i);
            setSt(0, b);
            setSt(i, a);
        } else if (r == 2) {
            if (i) reservedEscape();               // FNOP
        } else goto store;                         // FSTP alias
        return;
    case 2: if (op == 0x2E9) { compareReg(1, true, 2); return; } reservedEscape();  // FUCOMPP
    case 3:
        switch (op & 0xFF) {
        case 0xE0: case 0xE1: case 0xE4: return;   // FENI, FDISI, FSETPM: nothing to do on a 387
        case 0xE2:                                 // FNCLEX
            f.sw &= u16(~(Fpu::BUSY | 0xFF));
            f.irq = false;
            return;
        case 0xE3: f.reset(); return;
        default: reservedEscape();
        }
    case 4: regOp(r, i, true, r == 3 ? 1 : 0); return;
    case 5:
        switch (r) {
        case 0: f.emptyMask |= u8(1 << ((f.top + i) & 7)); return;  // FFREE
        case 1: registers(0x1C8 | u32(i)); return;                 // FXCH alias
        case 2: case 3: goto store;
        case 4: compareReg(i, true, 0); return;
        case 5: compareReg(i, true, 1); return;
        default: reservedEscape();
        }
    case 6:
        if (r == 3) { if (i != 1) reservedEscape(); compareReg(1, false, 2); return; }  // FCOMPP
        regOp(r == 2 ? 3 : r, i, true, 1);
        return;
    default:  // DF
        switch (r) {
        case 0: f.emptyMask |= u8(1 << ((f.top + i) & 7)); f.drop(); return;  // FFREEP
        case 1: registers(0x1C8 | u32(i)); return;
        case 2: case 3: r = 3; goto store;
        case 4: if (i) reservedEscape(); c.ax(f.status()); return;
        default: reservedEscape();
        }
    }
store:  // FST/FSTP ST(i)
    clearC1();
    setSt(i, underflow(0) ? kIndefinite : f.st(0));
    if (r == 3) f.drop();
}

// D9 E0..FF: argument-less functions of the stack top.
void Exec::function(int n) {
    clearC1();
    Sf s(f);
    switch (n) {
    case 0x00: if (underflow(0)) setSt(0, kIndefinite); else f.st().se ^= 0x8000; return;      // FCHS
    case 0x01: if (underflow(0)) setSt(0, kIndefinite); else f.st().se &= 0x7FFF; return;      // FABS
    case 0x04:                                                                                 // FTST
        if (underflow(0)) codes(Fpu::C3 | Fpu::C2 | Fpu::C0);
        else { codes(compare(s, f.st(), zero(false), false)); finish(s); }
        return;
    case 0x05: codes(examine(f)); return;                                                      // FXAM
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E:
        f.push(constant(f, n - 8));
        return;
    case 0x16: f.top = (f.top - 1) & 7; return;                                                // FDECSTP
    case 0x17: f.top = (f.top + 1) & 7; return;                                                // FINCSTP
    case 0x02: case 0x03: case 0x06: case 0x07: case 0x0F: reservedEscape();
    default: break;
    }
    bool binary = n == 0x11 || n == 0x13 || n == 0x15 || n == 0x18 || n == 0x19 || n == 0x1D;
    if (underflow(0, binary ? 1 : 0)) {
        if (n == 0x11 || n == 0x13 || n == 0x19) f.drop();
        setSt(0, kIndefinite);
        if (n == 0x12 || n == 0x14 || n == 0x1B) f.push(kIndefinite);
        return;
    }
    const F80 a = f.st(0), b = f.st(1);
    switch (n) {
    case 0x10: setSt(0, exp2m1(s, a)); break;                                                  // F2XM1
    case 0x11: { F80 r = yLog2x(s, b, a); f.drop(); setSt(0, r); break; }                      // FYL2X
    case 0x13: { F80 r = arcTangent(s, b, a); f.drop(); setSt(0, r); break; }                  // FPATAN
    case 0x19: { F80 r = yLog2x1(s, b, a); f.drop(); setSt(0, r); break; }                     // FYL2XP1
    case 0x12: case 0x1B: case 0x1E: case 0x1F: {                                              // FPTAN FSINCOS FSIN FCOS
        int want = n == 0x12 ? kWantTan : n == 0x1B ? kWantSin | kWantCos : n == 0x1E ? kWantSin : kWantCos;
        SinCos r = circular(s, a, want);
        f.sw &= u16(~Fpu::C2);
        if (r.range) { f.sw |= Fpu::C2; return; }
        setSt(0, n == 0x1F ? r.cos : r.sin);
        finish(s);
        if (n == 0x12) f.push(unpack(r.sin).nan() ? r.sin : kOne);
        if (n == 0x1B) f.push(r.cos);
        return;
    }
    case 0x14: {                                                                               // FXTRACT
        Num x = unpack(a);
        F80 ex, sig;
        if (x.nan()) ex = sig = propagateNaN(s, a, x);
        else if (x.isInf()) { ex = infinity(false); sig = a; }
        else if (x.isZero()) { s.flags |= Fpu::ZE; ex = infinity(true); sig = a; }
        else { s.denormals(x); ex = fromS64(x.e); sig = make(x.neg, 16383, x.m); }
        setSt(0, ex);
        finish(s);
        f.push(sig);
        return;
    }
    case 0x15: case 0x18: {                                                                    // FPREM1 FPREM
        u16 cc;
        setSt(0, remainder(s, a, b, n == 0x15, cc));
        s.up = false;
        codes(cc);
        break;
    }
    case 0x1A: setSt(0, squareRoot(s, a)); break;                                              // FSQRT
    case 0x1C: setSt(0, roundToInt(s, a)); break;                                              // FRNDINT
    case 0x1D: setSt(0, scaleByPower(s, a, b)); break;                                         // FSCALE
    default: reservedEscape();
    }
    finish(s);
}

}  // namespace

// ==== public interface ============================================================================
F80 F80::fromDouble(double d) {
    u64 b;
    std::memcpy(&b, &d, 8);
    Sf s;
    return fromIeee<11, 52>(s, b);
}
F80 F80::fromInt(s64 v) { return fromS64(v); }
double F80::toDouble() const {
    Sf s;
    u64 b = toIeee<11, 52>(s, *this);
    double d;
    std::memcpy(&d, &b, 8);
    return d;
}

void Fpu::reset() {
    cw = 0x037F;
    sw = 0;
    top = 0;
    emptyMask = 0xFF;
    ip = dp = 0;
    cs = ds = opcode = 0;
    irq = false;
}

// Recomputes the summary bits. The interrupt line is edge triggered: only a new pending state counts.
static void updateSummary(Fpu& f) {
    bool pending = f.sw & ~f.cw & 0x3F, was = f.sw & Fpu::ES;
    f.sw = u16((f.sw & ~(Fpu::ES | Fpu::BUSY)) | (pending ? Fpu::ES | Fpu::BUSY : 0));
    if (!pending) f.irq = false;
    else if (!was) f.irq = true;
}
void Fpu::setStatus(u16 v) {
    top = v >> 11 & 7;
    sw = u16(v & ~0x3800);
    sw &= u16(~(ES | BUSY));
    updateSummary(*this);
}
void Fpu::setControl(u16 v) {
    cw = v | 0x40;
    updateSummary(*this);
}
void Fpu::raise(u16 exceptions) {
    if (!exceptions) return;
    sw |= exceptions;
    updateSummary(*this);
}

u16 Fpu::tagWord() const {
    u16 t = 0;
    for (int i = 0; i < 8; i++) {
        u16 v = 0;
        if (emptyMask >> i & 1) v = 3;
        else if (reg[i].exp() == 0) v = reg[i].m ? 2 : 1;
        else if (reg[i].exp() == 0x7FFF || !(reg[i].m >> 63)) v = 2;
        t |= u16(v << (2 * i));
    }
    return t;
}
void Fpu::setTagWord(u16 tw) {
    emptyMask = 0;
    for (int i = 0; i < 8; i++) if ((tw >> (2 * i) & 3) == 3) emptyMask |= u8(1 << i);
}

void Fpu::push(F80 v) {
    int r = (top - 1) & 7;
    if (!(emptyMask >> r & 1)) {
        sw |= C1;
        raise(IE | SF);
        v = kIndefinite;
    }
    top = u8(r);
    reg[r] = v;
    emptyMask &= u8(~(1 << r));
}
void Fpu::drop() {
    emptyMask |= u8(1 << top);
    top = (top + 1) & 7;
}

bool fpuIsNoWait(u32 op) {
    if (op == 0x3E0 || op == 0x3E1 || op == 0x3E2 || op == 0x3E3 || op == 0x3E4 || op == 0x7E0) return true;
    if ((op & 0xFF) >= 0xC0) return false;
    u32 k = op >> 8 << 4 | (op >> 3 & 7);
    return k == 0x16 || k == 0x17 || k == 0x56 || k == 0x57;  // FNSTENV FNSTCW FNSAVE FNSTSW
}

void fpuExecute(Cpu& c, u32 op, int seg, u32 off, bool o32, u32 ip) {
    Fpu& f = *c.fpu;
    Exec x{c, f, seg, off, o32};
    bool mem = (op & 0xFF) < 0xC0;
    if (mem) x.memory(op); else x.registers(op);
    // Control instructions leave the "last instruction" pointers alone.
    u32 g = op >> 8;
    int r = op >> 3 & 7;
    bool control = mem ? (g == 1 && r >= 4) || (g == 5 && r >= 4) : g == 3 || op == 0x7E0;
    if (control) return;
    f.ip = ip;
    f.cs = c.sel[S_CS];
    f.opcode = u16(op & 0x7FF);
    if (mem) { f.dp = off; f.ds = c.sel[seg]; }
}
