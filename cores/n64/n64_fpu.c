/*
 * n64_fpu.c — arithmetic of the VR4300's floating point unit.
 *
 * Ordinary numbers go through WebAssembly's own arithmetic, which rounds to
 * nearest just as the chip does, with a cheap test for whether the result
 * was exact. Everything else (other rounding modes, infinities, results too
 * large or small) is worked out here in integers. The chip refuses what it
 * can't do: denormal numbers, and "not a number" with the top fraction bit
 * clear. It then raises the unimplemented operation exception.
 */
#include "n64.h"

typedef union { u32 u; float f; } W;
typedef union { u64 u; double f; } D;

/* What kind of number it is, and a number taken apart. */
enum { ZERO, NORMAL, INF, QUIET, REFUSED };

/* man / 2^63 * 2^exp */
typedef struct {
    u32 kind, sign;
    s32 exp;
    u64 man;
} Num;

/* Shifts the top bit to the top, and says how far that was. */
static u32 norm(u64 *m) {
    u32 n = (u32)__builtin_clzll(*m);
    *m <<= n;
    return n;
}

/* Takes a number's bits apart. */
static Num unpack(u64 u, u32 wide) {
    u32 bits = wide ? 52 : 23, max = wide ? 0x7FF : 0xFF, e = (u32)(u >> bits) & max;
    u64 frac = u & ((1ull << bits) - 1);
    Num n = {NORMAL, (u32)(u >> (wide ? 63 : 31)) & 1, (s32)e - (s32)(max >> 1),
        (frac | 1ull << bits) << (63 - bits)};
    if (e == max) n.kind = !frac ? INF : frac >> (bits - 1) ? QUIET : REFUSED;
    else if (!e) n.kind = frac ? REFUSED : ZERO;
    return n;
}

/* Zero or infinity. */
static u64 special(u32 sign, u32 wide, u32 inf) {
    return wide ? (u64)sign << 63 | (inf ? 0x7FF0000000000000ull : 0)
        : (u64)sign << 31 | (inf ? 0x7F800000u : 0);
}

/* The chip's "not a number", for an operation without an answer. */
static u64 invalid(u32 wide, u32 *cause) {
    *cause = FP_INVALID;
    return wide ? 0x7FF7FFFFFFFFFFFFull : 0x7FBFFFFFu;
}

/* Rounds man / 2^63 * 2^exp (the top bit of man set, bit 0 also standing for
 * anything lost below it). */
static u64 pack(u32 sign, s32 exp, u64 man, u32 wide, u32 fcr, u32 *cause) {
    u32 bits = wide ? 52 : 23, drop = 63 - bits, mode = fcr & 3, up;
    s32 bias = wide ? 1023 : 127;
    u64 lost = man & ((1ull << drop) - 1), half = 1ull << (drop - 1), m = man >> drop;
    u32 away = mode == 2 ? !sign : mode == 3 ? sign : 0;
    if (lost) *cause |= FP_INEXACT;
    up = mode ? away && lost : lost > half || (lost == half && (m & 1));
    m += up;
    if (m >> (bits + 1)) { m >>= 1; exp++; }
    if (exp > bias) {
        *cause |= FP_OVERFLOW | FP_INEXACT;
        /* infinity, or the largest number */
        return special(sign, wide, 1) - (mode && !away);
    }
    if (exp <= -bias) {
        if (!(fcr & 0x01000000u) || (fcr & 0x180)) { *cause = FP_REFUSED; return 0; }
        *cause |= FP_UNDERFLOW | FP_INEXACT;
        return special(sign, wide, 0) | (away ? 1ull << bits : 0);
    }
    return special(sign, wide, 0) | (u64)(exp + bias) << bits | (m & ((1ull << bits) - 1));
}

/* The 128-bit product of two 64-bit numbers. */
static u64 mul_high(u64 a, u64 b, u64 *low) {
    u64 a0 = (u32)a, a1 = a >> 32, b0 = (u32)b, b1 = b >> 32, p0 = a0 * b0, p1 = a0 * b1,
        p2 = a1 * b0;
    u64 mid = (p0 >> 32) + (u32)p1 + (u32)p2;
    *low = mid << 32 | (u32)p0;
    return a1 * b1 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
}

/* Add, subtract, multiply, divide or square root, in integers. */
static __attribute__((noinline)) u64 careful(
    u32 op, u64 ua, u64 ub, u32 wide, u32 fcr, u32 *cause) {
    Num a = unpack(ua, wide), b = unpack(ub, wide);
    u32 sign, i;
    if (op == 4) b = a;
    if (a.kind == REFUSED || b.kind == REFUSED) { *cause = FP_REFUSED; return 0; }
    if (a.kind == QUIET || b.kind == QUIET) return invalid(wide, cause);
    if (op == 1) { op = 0; b.sign ^= 1; }
    sign = a.sign ^ b.sign;
    if (op == 0) {
        s32 far;
        if (a.kind == INF || b.kind == INF) {
            if (a.kind == b.kind && sign) return invalid(wide, cause);
            return special(a.kind == INF ? a.sign : b.sign, wide, 1);
        }
        if (a.kind == ZERO && b.kind == ZERO)
            return special(sign ? (fcr & 3) == 3 : a.sign, wide, 0);
        if (a.kind == ZERO) return pack(b.sign, b.exp, b.man, wide, fcr, cause);
        if (b.kind == ZERO) return pack(a.sign, a.exp, a.man, wide, fcr, cause);
        if (b.exp > a.exp || (b.exp == a.exp && b.man > a.man)) {
            Num t = a;
            a = b;
            b = t;
        }
        far = a.exp - b.exp;
        a.man >>= 2; b.man >>= 2;                       /* room to carry; the lowest bits are 0 */
        b.man = far > 62 ? 1 : b.man >> far | ((b.man & ((1ull << far) - 1)) != 0);
        a.man = sign ? a.man - b.man : a.man + b.man;
        if (!a.man) return special((fcr & 3) == 3, wide, 0);
        a.exp += 2 - (s32)norm(&a.man);
        return pack(a.sign, a.exp, a.man, wide, fcr, cause);
    }
    if (op == 2) {
        u64 low, high;
        if (a.kind == INF || b.kind == INF)
            return a.kind == ZERO || b.kind == ZERO ? invalid(wide, cause) : special(sign, wide, 1);
        if (a.kind == ZERO || b.kind == ZERO) return special(sign, wide, 0);
        high = mul_high(a.man, b.man, &low);
        a.exp += b.exp + 1;
        if (!(high >> 63)) {
            high = high << 1 | low >> 63;
            low <<= 1;
            a.exp--;
        }
        return pack(sign, a.exp, high | (low != 0), wide, fcr, cause);
    }
    if (op == 3) {
        u64 q = 0, r = a.man;
        if (a.kind == INF) return b.kind == INF ? invalid(wide, cause) : special(sign, wide, 1);
        if (b.kind == INF) return special(sign, wide, 0);
        if (b.kind == ZERO) {
            if (a.kind == ZERO) return invalid(wide, cause);
            *cause = FP_DIVIDE;
            return special(sign, wide, 1);
        }
        if (a.kind == ZERO) return special(sign, wide, 0);
        r >>= 1; b.man >>= 1; a.exp -= b.exp;
        if (r < b.man) { r <<= 1; a.exp--; }
        for (i = 0; i < 64; i++) {
            q <<= 1;
            if (r >= b.man) {
                r -= b.man;
                q |= 1;
            }
            r <<= 1;
        }
        return pack(sign, a.exp, q | (r != 0), wide, fcr, cause);
    }
    if (a.kind == ZERO) return special(a.sign, wide, 0);
    if (a.sign) return invalid(wide, cause);
    if (a.kind == INF) return special(0, wide, 1);
    {   /* two bits of the number for each bit of the root */
        u64 n = a.exp & 1 ? a.man : a.man >> 1, low = a.exp & 1 ? 0 : a.man << 63, q = 0, r = 0;
        for (i = 0; i < 60; i++) {
            u64 t = q << 2 | 1;
            r = r << 2 | n >> 62;
            n = n << 2 | low >> 62; low <<= 2;
            q <<= 1;
            if (r >= t) { r -= t; q |= 1; }
        }
        return pack(0, a.exp >> 1, q << 4 | (r != 0), wide, fcr, cause);
    }
}

/* A normal number (0 to 1), or a zero, which the quick ways can take. */
#define PLAIN32(u) ((((u) >> 23 & 255) - 1) < 254u || !((u) << 1))
#define PLAIN64(u) (((u32)((u) >> 52) & 2047) - 1 < 2046u || !((u) << 1))
#define SURE32(u) ((((u) >> 23 & 255) - 2) < 253u) /* and not at the edge of being one */
#define SURE64(u) (((u32)((u) >> 52) & 2047) - 2 < 2045u)

/* An operation on single numbers: 0 add, 1 subtract, 2 multiply, 3 divide, 4
 * square root. The quick way finds what rounding lost exactly, to tell whether
 * the result is inexact. */
u32 fp_op32(u32 op, u32 ua, u32 ub, u32 fcr, u32 *cause) {
    W a, b, r;
    *cause = 0;
    if (!(fcr & 0x83) && PLAIN32(ua) && (op == 4 || PLAIN32(ub))) {
        a.u = ua; b.u = ub;
        switch (op) {
        case 1: b.u ^= 0x80000000u; /* fall through */
        case 0: {
            float c;
            r.f = a.f + b.f;
            if (!r.f) return r.u;
            if (!SURE32(r.u)) break;
            c = r.f - a.f;
            if ((a.f - (r.f - c)) + (b.f - c) != 0) *cause = FP_INEXACT;
            return r.u;
        }
        case 2: {
            double x = (double)a.f * b.f;
            r.f = (float)x;
            if (!x) return r.u;
            if (!SURE32(r.u)) break;
            if (r.f != x) *cause = FP_INEXACT;
            return r.u;
        }
        case 3:
            r.f = a.f / b.f;
            if (!SURE32(r.u)) break;
            if ((double)r.f * b.f != a.f) *cause = FP_INEXACT;
            return r.u;
        default:
            r.f = __builtin_sqrtf(a.f);
            if (!SURE32(r.u)) break;
            if ((double)r.f * r.f != a.f) *cause = FP_INEXACT;
            return r.u;
        }
    }
    return (u32)careful(op, ua, ub, 0, fcr, cause);
}

/* The number's digits without the zeros at the end. The product of two such has
 * the digits of the exact result, so it tells whether any were lost. */
static u64 odd_part(u64 u) {
    u = (u & 0xFFFFFFFFFFFFFull) | 0x10000000000000ull;
    return u >> __builtin_ctzll(u);
}

/* The same on double numbers. */
u64 fp_op64(u32 op, u64 ua, u64 ub, u32 fcr, u32 *cause) {
    D a, b, r;
    *cause = 0;
    if (!(fcr & 0x83) && PLAIN64(ua) && (op == 4 || PLAIN64(ub))) {
        a.u = ua; b.u = ub;
        switch (op) {
        case 1: b.u ^= 0x8000000000000000ull; /* fall through */
        case 0: {
            double c;
            r.f = a.f + b.f;
            if (!r.f) return r.u;
            if (!SURE64(r.u)) break;
            c = r.f - a.f;
            if ((a.f - (r.f - c)) + (b.f - c) != 0) *cause = FP_INEXACT;
            return r.u;
        }
        case 2:
            r.f = a.f * b.f;
            if (!SURE64(r.u)) break;
            if ((double)odd_part(ua) * (double)odd_part(ub) >= 9007199254740992.0)
                *cause = FP_INEXACT;
            return r.u;
        case 3:
            r.f = a.f / b.f;
            if (!SURE64(r.u)) break;
            if (odd_part(r.u) * odd_part(ub) != odd_part(ua)) *cause = FP_INEXACT;
            return r.u;
        default:
            r.f = __builtin_sqrt(a.f);
            if (!SURE64(r.u)) break;
            if (odd_part(r.u) * odd_part(r.u) != odd_part(ua)) *cause = FP_INEXACT;
            return r.u;
        }
    }
    return careful(op, ua, ub, 1, fcr, cause);
}

/* ABS and NEG look at their number as arithmetic does; MOV doesn't. */
u64 fp_sign(u64 u, u32 wide, u32 negate, u32 *cause) {
    u32 kind = unpack(u, wide).kind;
    u64 bit = wide ? 1ull << 63 : 1ull << 31;
    *cause = kind == REFUSED ? FP_REFUSED : 0;
    if (kind == QUIET) return invalid(wide, cause);
    return negate ? u ^ bit : u & ~bit;
}

/* Single to double and back. */
u64 fp_resize(u64 u, u32 to_wide, u32 fcr, u32 *cause) {
    Num n = unpack(u, !to_wide);
    *cause = 0;
    if (n.kind == REFUSED) { *cause = FP_REFUSED; return 0; }
    if (n.kind == QUIET) return invalid(to_wide, cause);
    if (n.kind != NORMAL) return special(n.sign, to_wide, n.kind == INF);
    return pack(n.sign, n.exp, n.man, to_wide, fcr, cause);
}

/* From a whole number. The chip refuses 2^55 and up. */
u64 fp_from_int(s64 v, u32 wide, u32 fcr, u32 *cause) {
    u64 m = v < 0 ? 0 - (u64)v : (u64)v;
    *cause = 0;
    if (!v) return 0;
    if (v >= 1ll << 55 || v < -(1ll << 55)) { *cause = FP_REFUSED; return 0; }
    { u32 n = norm(&m); return pack(v < 0, 63 - (s32)n, m, wide, fcr, cause); }
}

/* To a 32-bit or 64-bit whole number (of the latter it can do 53 bits). */
s64 fp_to_int(u64 u, u32 wide, u32 to_long, u32 mode, u32 *cause) {
    Num n = unpack(u, wide);
    u64 whole = 0, lost = n.man;
    u32 up;
    *cause = 0;
    if (n.kind == ZERO) return 0;
    if (n.kind != NORMAL || n.exp > (to_long ? 52 : 31)) { *cause = FP_REFUSED; return 0; }
    if (n.exp >= 0) { whole = n.man >> (63 - n.exp); lost = n.man << 1 << n.exp; }
    else if (n.exp < -1) lost = 1;                      /* below a half */
    if (lost) *cause = FP_INEXACT;
    up = mode == 0 ? lost > 1ull << 63 || (lost == 1ull << 63 && (whole & 1))
        : mode == 2 ? lost && !n.sign
        : mode == 3 ? lost && n.sign
        : 0;
    whole += up;
    if (whole > (to_long ? 1ull << 53 : (1ull << 31) - !n.sign)
        || (to_long && whole == 1ull << 53)) {
        *cause = FP_REFUSED;
        return 0;
    }
    return n.sign ? -(s64)whole : (s64)whole;
}
