#!/usr/bin/env python3
"""Writes fpu_vectors.inc: x87 results computed with 700-bit integer arithmetic and rounded once.

Covers what the QEMU reference cannot check: transcendentals to the last bit in every rounding mode, and
the quotient bits of FPREM/FPREM1.   Usage: mkvectors.py > fpu_vectors.inc
"""
import random
from fractions import Fraction as Fr
from math import isqrt

P = 700                      # working precision (fraction bits)
ONE = 1 << P
rnd = random.Random(1992)


def fx(fr): return (fr.numerator << P) // fr.denominator
def mul(a, b):               # truncates towards zero so that series terms reach it
    p = a * b
    return p >> P if p >= 0 else -(-p >> P)
def div(a, b): return (a << P) // b


def series_atan(x):          # |x| <= 1/2
    s, t, x2, k = 0, x, mul(x, x), 0
    while t:
        s += (t if k % 2 == 0 else -t) // (2 * k + 1)
        t = mul(t, x2)
        k += 1
    return s


PI = 4 * (4 * series_atan(fx(Fr(1, 5))) - series_atan(fx(Fr(1, 239))))


def atan(x):                 # x >= 0, fixed point
    n = 0
    while x > ONE >> 3:      # halve the angle
        x = div(x, ONE + isqrt((ONE << P) + x * x))
        n += 1
    return series_atan(x) << n


def sincos(fr):              # exact Fraction argument
    a = fr.numerator * (ONE << 80) // fr.denominator
    # reduce with 80 guard bits; arguments go up to 2^63
    twopi = pi_wide() * 2
    a %= twopi
    a >>= 80
    s = c = 0
    t, k = ONE, 0
    while t:
        if k % 2 == 0: c += t if k % 4 == 0 else -t
        else: s += t if k % 4 == 1 else -t
        k += 1
        t = mul(t, a) // k
    return s, c


_wide = None
def pi_wide():
    global _wide, P, ONE
    if _wide is None:
        save = P, ONE
        P += 80; ONE = 1 << P
        _wide = 4 * (4 * series_atan(fx(Fr(1, 5))) - series_atan(fx(Fr(1, 239))))
        P, ONE = save
    return _wide


def ln(x):                   # fixed point, x > 0
    k = 0
    while x > ONE + (ONE >> 1): x >>= 1; k += 1
    while x < ONE - (ONE >> 2): x <<= 1; k -= 1
    z = div(x - ONE, x + ONE)
    s, t, z2, n = 0, z, mul(z, z), 1
    while t:
        s += t // n
        t = mul(t, z2)
        n += 2
    return 2 * s + k * LN2


LN2 = sum((ONE >> k) // k for k in range(1, P))


def exp(x):                  # fixed point
    s, t, k = 0, ONE, 0
    while t:
        s += t
        k += 1
        t = mul(t, x)
        t = t // k if t >= 0 else -(-t // k)
    return s


# --- 80-bit values
def f80(fr):
    """Exact conversion of a representable value."""
    neg, fr = fr < 0, abs(fr)
    if fr == 0: return (0, 0)
    e = fr.numerator.bit_length() - fr.denominator.bit_length()
    if Fr(2) ** e > fr: e -= 1
    m = fr / Fr(2) ** e * (1 << 63)
    assert m.denominator == 1
    return (int(m), (0x8000 if neg else 0) | (e + 16383))


def round80(fr, rc, prec=64):
    neg, a = fr < 0, abs(fr)
    e = a.numerator.bit_length() - a.denominator.bit_length()
    if Fr(2) ** e > a: e -= 1
    q = a / Fr(2) ** e * (1 << (prec - 1))
    m, rem = q.numerator // q.denominator, q - q.numerator // q.denominator
    up = {0: rem > Fr(1, 2) or (rem == Fr(1, 2) and m & 1), 1: neg and rem > 0, 2: not neg and rem > 0, 3: False}[rc]
    m += up
    if m >> prec: m >>= 1; e += 1
    return (m << (64 - prec), (0x8000 if neg else 0) | (e + 16383))


def value(lo, hi, bits=64, signed=True):
    m = rnd.getrandbits(63) | 1 << 63
    if rnd.random() < 0.3: m &= ~((1 << rnd.randrange(63)) - 1)
    v = Fr(m, 1 << 63) * Fr(2) ** rnd.randint(lo, hi)
    return -v if signed and rnd.random() < 0.5 else v


out = []
def emit(op, rc, st0, st1, res, cc=0):
    a, b = f80(st0), f80(st1)
    out.append("{0x%03X, %d, 0x%03X, {0x%016X, 0x%04X}, {0x%016X, 0x%04X}, {0x%016X, 0x%04X}}," %
               (op, rc, cc, a[0], a[1], b[0], b[1], res[0], res[1]))


ops = {'f2xm1': 0x1F0, 'fyl2x': 0x1F1, 'fptan': 0x1F2, 'fpatan': 0x1F3, 'fprem1': 0x1F5, 'fprem': 0x1F8,
       'fyl2xp1': 0x1F9, 'fsin': 0x1FE, 'fcos': 0x1FF}
zero = Fr(0)
for i in range(60):          # circular functions, some of them next to multiples of pi/2
    if i % 4 == 0:
        n = rnd.choice([1, 2, 3, 4, 5, 8, 355, 10 ** 6 + 3])
        m = Fr(PI * n, 2 * ONE)
        e = m.numerator.bit_length() - m.denominator.bit_length()
        x = Fr(int(m * Fr(2) ** (62 - e)), 1) / Fr(2) ** (62 - e)
    else: x = value(-33, 1) if i % 4 < 3 else value(2, 62)
    s, c = sincos(x)
    rc = i % 4 if i > 20 else 0
    emit(ops['fsin'], rc, x, zero, round80(Fr(s, ONE), rc))
    emit(ops['fcos'], rc, x, zero, round80(Fr(c, ONE), rc))
    emit(ops['fptan'], rc, x, zero, round80(Fr(s, c), rc))
for i in range(50):
    rc = i % 4 if i > 20 else 0
    x = value(-60, -1)
    emit(ops['f2xm1'], rc, x, zero, round80(Fr(exp(mul(fx(x), LN2)) - ONE, ONE), rc))
    y = value(-20, 20)
    x = abs(value(-3, 3) if i % 2 else value(-300, 300))
    if i % 5 == 0: x = 1 + Fr(rnd.randrange(1, 1 << 20), 1 << 63) * rnd.choice([2, 4])
    lg = ln(fx(x)) if x > Fr(1, 1 << 200) else ln(fx(x * Fr(2) ** 300)) - 300 * LN2
    if lg and (x.numerator != 1 or x.denominator & (x.denominator - 1)) and (x.denominator != 1 or x.numerator & (x.numerator - 1)):
        emit(ops['fyl2x'], rc, x, y, round80(y * Fr(lg, LN2), rc))
    x = value(-60, -3)
    emit(ops['fyl2xp1'], rc, x, y, round80(y * Fr(ln(ONE + fx(x)), LN2), rc))
    x, y = value(-6, 6), value(-6, 6)
    t = atan(fx(abs(y / x)))
    if x < 0: t = PI - t
    emit(ops['fpatan'], rc, x, y, round80(Fr(-t if y < 0 else t, ONE), rc))
emit(ops['fyl2x'], 0, Fr(10), Fr(2), round80(2 * Fr(ln(10 * ONE), LN2), 0))
for i in range(60):
    b = value(-10, 10)
    a = value(-10, 40) if i % 3 else abs(b) * Fr(rnd.randrange(1, 60), 2)
    try: f80(a)
    except AssertionError: continue
    ea, eb = f80(a)[1] & 0x7FFF, f80(b)[1] & 0x7FFF
    if ea - eb >= 64: continue
    q = abs(a) / abs(b)
    t = q.numerator // q.denominator
    frac = q - t
    def cc(n): return (0x100 if n & 4 else 0) | (0x4000 if n & 2 else 0) | (0x200 if n & 1 else 0)
    sgn = -1 if a < 0 else 1
    r = sgn * (abs(a) - t * abs(b))
    emit(ops['fprem'], 0, a, b, f80(r) if r else (0, 0x8000 if a < 0 else 0), cc(t))
    n = t + (frac > Fr(1, 2) or (frac == Fr(1, 2) and t & 1))
    r = sgn * (abs(a) - n * abs(b))
    emit(ops['fprem1'], 0, a, b, f80(r) if r else (0, 0x8000 if a < 0 else 0), cc(n))
print("// Generated by mkvectors.py. {ESC opcode, rounding control, condition codes, ST0, ST1, expected ST0}")
print("\n".join(out))
