/* SPDX-License-Identifier: GPL-3.0-or-later */
/* x87 F2XM1, FYL2X, FYL2XP1 and FPATAN numerics.
 *
 * Integer-only evaluation in a private 128-bit significand format, then one
 * ext80 rounding through the pinned softfloat packer, so unmasked OE/UE are
 * scaled the same way as other x87 register results. Precision control does
 * not apply to these instructions; RC does. The kernels keep at least about
 * 120 significant bits, so results agree with a correctly rounded value and
 * with measured hardware to within one ext80 ulp. No host floating point,
 * allocation, globals or loops without a fixed bound. */
#include "skrillex/x87_softfloat.h"
#include "softfloat.h"
#include "internals.h"
#include "primitives.h"
#include "specialize.h"

namespace {

struct U128 { uint64_t hi, lo; };

/* value = (m / 2^127) * 2^(exp - 0x3fff); m.hi bit 63 set unless zero. */
struct XF { bool neg; int32_t exp; U128 m; };

bool is_zero(const XF &a) { return !(a.m.hi | a.m.lo); }

XF zero() { return {false, 0, {0, 0}}; }

void normalize(XF &a)
{
    if (is_zero(a)) { a.exp = 0; return; }
    if (!a.m.hi) { a.m.hi = a.m.lo; a.m.lo = 0; a.exp -= 64; }
    const uint8_t shift = softfloat_countLeadingZeros64(a.m.hi);
    if (shift) {
        a.m.hi = (a.m.hi << shift) | (a.m.lo >> (64 - shift));
        a.m.lo <<= shift;
        a.exp -= shift;
    }
}

/* Shift right by n with the lost bits jammed into bit 0. */
U128 shift_right_jam(U128 v, uint32_t n)
{
    if (!n) return v;
    if (n >= 128) return {0, (uint64_t)((v.hi | v.lo) != 0)};
    const uint128 z = softfloat_shiftRightJam128(v.hi, v.lo, n);
    return {z.v64, z.v0};
}

XF mul(const XF &a, const XF &b)
{
    if (is_zero(a) || is_zero(b)) return zero();
    const uint128 ll = softfloat_mul64To128(a.m.lo, b.m.lo);
    const uint128 lh = softfloat_mul64To128(a.m.lo, b.m.hi);
    const uint128 hl = softfloat_mul64To128(a.m.hi, b.m.lo);
    const uint128 hh = softfloat_mul64To128(a.m.hi, b.m.hi);
    /* 256-bit sum, words w3..w0. */
    uint64_t w0 = ll.v0, w1 = ll.v64, w2 = hh.v0, w3 = hh.v64, c;
    w1 += lh.v0; c = w1 < lh.v0; w2 += c; w3 += w2 < c;
    w2 += lh.v64; w3 += w2 < lh.v64;
    w1 += hl.v0; c = w1 < hl.v0; w2 += c; w3 += w2 < c;
    w2 += hl.v64; w3 += w2 < hl.v64;
    XF r = {a.neg != b.neg, a.exp + b.exp - 0x3fff, {w3, w2 | (uint64_t)((w1 | w0) != 0)}};
    /* Product of [1,2) values is [1,4): bit 255 means the upper binade. */
    if (w3 >> 63) {
        r.exp += 1;
    } else {
        r.m.hi = (w3 << 1) | (w2 >> 63);
        r.m.lo = (w2 << 1) | (w1 >> 63) | (uint64_t)(((w1 << 1) | w0) != 0);
    }
    return r;
}

int compare_magnitude(const XF &a, const XF &b)
{
    if (is_zero(a)) return is_zero(b) ? 0 : -1;
    if (is_zero(b)) return 1;
    if (a.exp != b.exp) return a.exp < b.exp ? -1 : 1;
    if (a.m.hi != b.m.hi) return a.m.hi < b.m.hi ? -1 : 1;
    if (a.m.lo != b.m.lo) return a.m.lo < b.m.lo ? -1 : 1;
    return 0;
}

XF add(XF a, XF b)
{
    if (is_zero(a)) return b;
    if (is_zero(b)) return a;
    if (compare_magnitude(a, b) < 0) { const XF t = a; a = b; b = t; }
    const int64_t distance = (int64_t)a.exp - b.exp;
    /* Keep three guard bits below the 128-bit significands. */
    U128 big = {a.m.hi >> 3, (a.m.lo >> 3) | (a.m.hi << 61)};
    U128 small = {b.m.hi >> 3, (b.m.lo >> 3) | (b.m.hi << 61)};
    const uint64_t lost_a = a.m.lo & 7u, lost_b = b.m.lo & 7u;
    big.lo |= lost_a != 0;
    small.lo |= lost_b != 0;
    small = shift_right_jam(small, distance > 200 ? 200u : (uint32_t)distance);
    XF r = {a.neg, a.exp + 3, {0, 0}};
    if (a.neg == b.neg) {
        const uint128 s = softfloat_add128(big.hi, big.lo, small.hi, small.lo);
        r.m = {s.v64, s.v0};
    } else {
        const uint128 s = softfloat_sub128(big.hi, big.lo, small.hi, small.lo);
        r.m = {s.v64, s.v0};
    }
    normalize(r);
    return r;
}

XF negate(XF a) { a.neg = !a.neg; return a; }

/* Bounded restoring division of normalized significands. */
XF divide(const XF &a, const XF &b)
{
    if (is_zero(a)) return zero();
    U128 rest = a.m, quotient = {0, 0};
    const U128 divisor = b.m;
    int32_t exp = a.exp - b.exp + 0x3fff;
    if (rest.hi < divisor.hi || (rest.hi == divisor.hi && rest.lo < divisor.lo)) exp -= 1;
    else {
        const uint128 d = softfloat_sub128(rest.hi, rest.lo, divisor.hi, divisor.lo);
        rest = {d.v64, d.v0};
        quotient.lo = 1;
    }
    for (unsigned i = 0; i < 127; ++i) {
        const unsigned carry = (unsigned)(rest.hi >> 63);
        rest = {(rest.hi << 1) | (rest.lo >> 63), rest.lo << 1};
        quotient = {(quotient.hi << 1) | (quotient.lo >> 63), quotient.lo << 1};
        if (carry || rest.hi > divisor.hi || (rest.hi == divisor.hi && rest.lo >= divisor.lo)) {
            const uint128 d = softfloat_sub128(rest.hi, rest.lo, divisor.hi, divisor.lo);
            rest = {d.v64, d.v0};
            quotient.lo |= 1;
        }
    }
    XF r = {a.neg != b.neg, exp, quotient};
    if (!(r.m.hi >> 63)) {
        /* The first step produced a 0 bit: one more quotient bit fits. */
        const unsigned carry = (unsigned)(rest.hi >> 63);
        rest = {(rest.hi << 1) | (rest.lo >> 63), rest.lo << 1};
        r.m = {(r.m.hi << 1) | (r.m.lo >> 63), r.m.lo << 1};
        if (carry || rest.hi > divisor.hi || (rest.hi == divisor.hi && rest.lo >= divisor.lo)) {
            const uint128 d = softfloat_sub128(rest.hi, rest.lo, divisor.hi, divisor.lo);
            rest = {d.v64, d.v0};
            r.m.lo |= 1;
        }
    }
    r.m.lo |= (uint64_t)((rest.hi | rest.lo) != 0);
    return r;
}

XF from_int(int64_t n)
{
    if (!n) return zero();
    XF r = {n < 0, 0x3fff + 63, {n < 0 ? (uint64_t)0 - (uint64_t)n : (uint64_t)n, 0}};
    normalize(r);
    return r;
}

/* Finite nonzero ext80 operand; denormals and pseudo-denormals normalize. */
XF from_ext80(extFloat80_t v)
{
    int32_t exp = v.signExp & 0x7fff;
    uint64_t sig = v.signif;
    if (!exp) exp = 1;
    XF r = {(v.signExp >> 15) != 0, exp, {sig, 0}};
    normalize(r);
    return r;
}

struct Constant { int32_t unbiased; U128 m; };

const Constant PI = {1, {UINT64_C(0xc90fdaa22168c234), UINT64_C(0xc4c6628b80dc1cd1)}};
const Constant LN2 = {-1, {UINT64_C(0xb17217f7d1cf79ab), UINT64_C(0xc9e3b39803f2f6af)}};
const Constant LOG2E = {0, {UINT64_C(0xb8aa3b295c17f0bb), UINT64_C(0xbe87fed0691d3e88)}};
const Constant SQRT2 = {0, {UINT64_C(0xb504f333f9de6484), UINT64_C(0x597d89b3754abe9f)}};
/* atan(k/8), k = 1..8. */
const Constant ATAN_EIGHTHS[8] = {
    {-4, {UINT64_C(0xfeadd4d5617b6e32), UINT64_C(0xc897989f3e888ef7)}},
    {-3, {UINT64_C(0xfadbafc96406eb15), UINT64_C(0x6dc79ef5f7a217e5)}},
    {-2, {UINT64_C(0xb7b0ca0f26f78473), UINT64_C(0x8aa32122dcfe4483)}},
    {-2, {UINT64_C(0xed63382b0dda7b45), UINT64_C(0x6fe445ecbc3a8d03)}},
    {-1, {UINT64_C(0x8f005d5ef7f59f9b), UINT64_C(0x5c835e1665c43747)}},
    {-1, {UINT64_C(0xa4bc7d1934f70924), UINT64_C(0x19a87f2a457dac9e)}},
    {-1, {UINT64_C(0xb8053e2bc2319e73), UINT64_C(0xcb2da55210a4443d)}},
    {-1, {UINT64_C(0xc90fdaa22168c234), UINT64_C(0xc4c6628b80dc1cd1)}},
};

XF constant(const Constant &c, int32_t extra = 0) { return {false, 0x3fff + c.unbiased + extra, c.m}; }

/* sum_{k>=0} z^(2k+1)/(2k+1), alternating when alternate is set.
 * Callers keep |z| <= 0.18, so 40 terms exceed 128 bits. */
XF odd_series(const XF &z, bool alternate)
{
    XF sum = z, power = z;
    const XF square = mul(z, z);
    for (int k = 1; k < 48; ++k) {
        power = mul(power, square);
        if (alternate) power = negate(power);
        const XF term = divide(power, from_int(2 * k + 1));
        if (is_zero(term)) break;
        /* The first negligible term still reaches the sticky bit with its sign. */
        sum = add(sum, term);
        if (term.exp < sum.exp - 132) break;
    }
    return sum;
}

/* ln(m) for m in [sqrt(2)/2, sqrt(2)). */
XF ln_near_one(const XF &m)
{
    const XF one = from_int(1);
    const XF t = divide(add(m, negate(one)), add(m, one));
    if (is_zero(t)) return zero();
    XF r = odd_series(t, false);
    r.exp += 1;
    return r;
}

/* log2(x) for finite x > 0. */
XF log2_positive(const XF &x)
{
    XF m = x;
    int32_t e = x.exp - 0x3fff;
    m.exp = 0x3fff;
    if (compare_magnitude(m, constant(SQRT2)) > 0) { m.exp -= 1; e += 1; }
    return add(from_int(e), mul(ln_near_one(m), constant(LOG2E)));
}

/* log2(1 + x) for x > -1. Small x keeps full relative precision. */
XF log2_one_plus(const XF &x)
{
    const XF one = from_int(1);
    const XF sum = add(one, x);
    const XF sqrt_half = constant(SQRT2, -1);
    if (compare_magnitude(sum, sqrt_half) < 0 || compare_magnitude(sum, constant(SQRT2)) > 0)
        return log2_positive(sum);
    const XF t = divide(x, add(from_int(2), x));
    if (is_zero(t)) return zero();
    XF r = odd_series(t, false);
    r.exp += 1;
    return mul(r, constant(LOG2E));
}

/* e^u - 1 for |u| < 1, summed as u + u^2/2! + ... */
XF expm1_small(const XF &u)
{
    XF sum = u, term = u;
    for (int n = 2; n < 64; ++n) {
        term = divide(mul(term, u), from_int(n));
        if (is_zero(term)) break;
        sum = add(sum, term);
        if (term.exp < sum.exp - 132) break;
    }
    return sum;
}

/* atan(r) for 0 <= r <= 1. */
XF atan_unit(const XF &r)
{
    if (is_zero(r)) return zero();
    /* k = round(8r) = (floor(16r) + 1) / 2; r < 1/16 gives k = 0. */
    int k = 0;
    const int32_t unbiased = r.exp - 0x3fff;
    if (unbiased >= -4) {
        const uint64_t sixteenths = unbiased >= 0 ? 16u : r.m.hi >> (59 - unbiased);
        k = (int)((sixteenths + 1) >> 1);
        if (k > 8) k = 8;
    }
    if (!k) return odd_series(r, true);
    const XF c = divide(from_int(k), from_int(8));
    const XF z = divide(add(r, negate(c)), add(from_int(1), mul(r, c)));
    return add(constant(ATAN_EIGHTHS[k - 1]), odd_series(z, true));
}

struct Context {
    softfloat_status_t status;
    bool raised_denormal = false;
};

extFloat80_t round(const XF &v, Context &ctx)
{
    if (is_zero(v)) return packToExtF80(v.neg, 0, 0);
    int32_t exp = v.exp;
    if (exp > 0x7fff + 64) exp = 0x7fff + 64;
    if (exp < -0x7fff) exp = -0x7fff;
    const extFloat80_t packed = softfloat_roundPackToExtF80(v.neg, exp, v.m.hi, v.m.lo, 80, &ctx.status);
    /* These instructions always report precision, and hardware then also
     * reports masked underflow for a tiny result that happened to be exact. */
    if (!(packed.signExp & 0x7fff) && packed.signif &&
        (softfloat_getExceptionFlags(&ctx.status) & softfloat_flag_inexact))
        softfloat_raiseFlags(&ctx.status, softfloat_flag_underflow);
    return packed;
}

extFloat80_t default_nan() { return packToExtF80(defaultNaNExtF80UI64, defaultNaNExtF80UI0); }

extFloat80_t invalid(Context &ctx)
{
    softfloat_raiseFlags(&ctx.status, softfloat_flag_invalid);
    return default_nan();
}

struct Operand {
    extFloat80_t raw;
    softfloat_class_t kind;
    bool sign;
};

Operand classify(extFloat80_t raw, Context &ctx)
{
    const softfloat_class_t kind = extF80_class(raw);
    if (kind == softfloat_denormal) ctx.raised_denormal = true;
    return {raw, kind, (raw.signExp >> 15) != 0};
}

bool is_nan(const Operand &a) { return a.kind == softfloat_SNaN || a.kind == softfloat_QNaN; }
bool is_inf(const Operand &a) { return a.kind == softfloat_negative_inf || a.kind == softfloat_positive_inf; }

extFloat80_t signed_inf(bool sign) { return packToExtF80(sign, 0x7fff, UINT64_C(0x8000000000000000)); }

extFloat80_t pi_multiple(bool sign, int quarters, Context &ctx)
{
    /* quarters: 1 = pi/4, 2 = pi/2, 3 = 3pi/4, 4 = pi. */
    XF v = constant(PI, quarters == 4 ? 0 : quarters == 2 ? -1 : -2);
    if (quarters == 3) v = add(v, constant(PI, -1));
    v.neg = sign;
    softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
    return round(v, ctx);
}

extFloat80_t f2xm1(const Operand &x, Context &ctx)
{
    if (is_nan(x)) return softfloat_propagateNaNExtF80UI(x.raw.signExp, x.raw.signif, x.raw.signExp, x.raw.signif, &ctx.status);
    if (x.kind == softfloat_zero) return x.raw;
    if (x.kind == softfloat_positive_inf) return x.raw;
    if (x.kind == softfloat_negative_inf) return packToExtF80(true, 0x3fff, UINT64_C(0x8000000000000000));
    const XF v = from_ext80(x.raw);
    const int32_t unbiased = v.exp - 0x3fff;
    XF result;
    if (unbiased < 0) {
        result = expm1_small(mul(v, constant(LN2)));
    } else if (unbiased > 0 || v.m.hi != UINT64_C(0x8000000000000000) || v.m.lo) {
        /* |x| > 1 is outside the documented domain. Measured x86-64 hardware
         * returns the operand unchanged and reports only precision. */
        softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
        return x.raw;
    } else {
        /* 2^x - 1 = 2^n (e^(f ln 2) - 1) + (2^n - 1), n = trunc(x). */
        const uint64_t integer = v.m.hi >> (63 - unbiased);
        const int64_t n = x.sign ? -(int64_t)integer : (int64_t)integer;
        const XF fraction = add(v, negate(from_int(n)));
        XF scaled = expm1_small(mul(fraction, constant(LN2)));
        if (!is_zero(scaled)) scaled.exp += (int32_t)n;
        XF base = from_int(1);
        base.exp += (int32_t)n;
        result = add(scaled, add(base, from_int(-1)));
    }
    if (!is_zero(result)) softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
    return round(result, ctx);
}

/* FYL2X: st1 * log2(st0). FYL2XP1: st1 * log2(st0 + 1). */
extFloat80_t fyl2x(const Operand &x, const Operand &y, bool plus_one, Context &ctx)
{
    if (is_nan(x) || is_nan(y))
        return softfloat_propagateNaNExtF80UI(x.raw.signExp, x.raw.signif, y.raw.signExp, y.raw.signif, &ctx.status);
    if (!plus_one) {
        if (x.sign && x.kind != softfloat_zero) return invalid(ctx);
        if (x.kind == softfloat_zero) {
            if (y.kind == softfloat_zero) return invalid(ctx);
            if (!is_inf(y)) softfloat_raiseFlags(&ctx.status, softfloat_flag_divbyzero);
            return signed_inf(!y.sign);
        }
        if (x.kind == softfloat_positive_inf) {
            if (y.kind == softfloat_zero) return invalid(ctx);
            return signed_inf(y.sign);
        }
        const XF xv = from_ext80(x.raw);
        const bool exactly_one = xv.exp == 0x3fff && xv.m.hi == UINT64_C(0x8000000000000000) && !xv.m.lo;
        if (exactly_one) {
            if (is_inf(y)) return invalid(ctx);
            return packToExtF80(y.sign, 0, 0); /* log2(1) is +0; y * +0 keeps y's sign. */
        }
        const bool below_one = xv.exp < 0x3fff;
        if (is_inf(y)) return signed_inf(y.sign != below_one);
        if (y.kind == softfloat_zero) return packToExtF80(y.sign != below_one, 0, 0);
        const XF r = mul(from_ext80(y.raw), log2_positive(xv));
        softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
        return round(r, ctx);
    }
    if (x.kind == softfloat_zero) {
        if (is_inf(y)) return invalid(ctx);
        return packToExtF80(x.sign != y.sign, 0, 0);
    }
    if (x.kind == softfloat_negative_inf) return invalid(ctx);
    if (x.kind == softfloat_positive_inf) {
        if (y.kind == softfloat_zero) return invalid(ctx);
        return signed_inf(y.sign);
    }
    if (is_inf(y)) return signed_inf(y.sign != x.sign);
    if (y.kind == softfloat_zero) return packToExtF80(y.sign != x.sign, 0, 0);
    const XF xv = from_ext80(x.raw);
    if (x.sign && compare_magnitude(xv, from_int(1)) >= 0) {
        /* x <= -1 is outside the documented domain. Measured x86-64 hardware
         * returns the operand unchanged and reports only precision. */
        softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
        return x.raw;
    }
    const XF r = mul(from_ext80(y.raw), log2_one_plus(xv));
    softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
    return round(r, ctx);
}

/* FPATAN: atan2(st1, st0). */
extFloat80_t fpatan(const Operand &x, const Operand &y, Context &ctx)
{
    if (is_nan(x) || is_nan(y))
        return softfloat_propagateNaNExtF80UI(x.raw.signExp, x.raw.signif, y.raw.signExp, y.raw.signif, &ctx.status);
    if (y.kind == softfloat_zero) {
        if (x.sign) return pi_multiple(y.sign, 4, ctx);
        return packToExtF80(y.sign, 0, 0);
    }
    if (is_inf(y)) {
        if (is_inf(x)) return pi_multiple(y.sign, x.sign ? 3 : 1, ctx);
        return pi_multiple(y.sign, 2, ctx);
    }
    if (x.kind == softfloat_zero) return pi_multiple(y.sign, 2, ctx);
    if (is_inf(x)) {
        if (x.sign) return pi_multiple(y.sign, 4, ctx);
        return packToExtF80(y.sign, 0, 0);
    }
    XF ax = from_ext80(x.raw), ay = from_ext80(y.raw);
    ax.neg = ay.neg = false;
    XF angle;
    if (compare_magnitude(ay, ax) <= 0) {
        angle = atan_unit(divide(ay, ax));
        if (x.sign) angle = add(constant(PI), negate(angle));
    } else {
        const XF inner = atan_unit(divide(ax, ay));
        angle = x.sign ? add(constant(PI, -1), inner) : add(constant(PI, -1), negate(inner));
    }
    angle.neg = y.sign;
    softfloat_raiseFlags(&ctx.status, softfloat_flag_inexact);
    return round(angle, ctx);
}

} // namespace

extern "C" SkrX87FloatStatus skr_x87_ext80_transcendental(SkrX87Transcendental operation,
    SkrX87Ext80 st0, SkrX87Ext80 st1, uint16_t control_word, SkrX87Ext80Result *result)
{
    if (!result || (unsigned)operation > SKR_X87_FPATAN) return SKR_X87_INVALID_ARGUMENT;
    if (((control_word >> 8) & 3u) == 1u) return SKR_X87_RESERVED_PRECISION;
    Context ctx;
    ctx.status = {};
    ctx.status.softfloat_roundingMode = (uint8_t)((control_word >> 10) & 3u);
    ctx.status.softfloat_exceptionMasks = (uint8_t)(control_word & 0x3fu);
    ctx.status.extF80_roundingPrecision = 80;
    extFloat80_t a = {}, b = {};
    a.signif = st0.significand; a.signExp = st0.sign_exponent;
    b.signif = st1.significand; b.signExp = st1.sign_exponent;
    const bool unary = operation == SKR_X87_F2XM1;
    extFloat80_t value;
    if (extF80_isUnsupported(a) || (!unary && extF80_isUnsupported(b))) {
        value = invalid(ctx);
    } else {
        const Operand x = classify(a, ctx);
        const Operand y = unary ? x : classify(b, ctx);
        if (ctx.raised_denormal && !(is_nan(x) || is_nan(y)))
            softfloat_raiseFlags(&ctx.status, softfloat_flag_denormal);
        switch (operation) {
        case SKR_X87_F2XM1: value = f2xm1(x, ctx); break;
        case SKR_X87_FYL2X: value = fyl2x(x, y, false, ctx); break;
        case SKR_X87_FYL2XP1: value = fyl2x(x, y, true, ctx); break;
        default: value = fpatan(x, y, ctx); break;
        }
    }
    unsigned flags = softfloat_getExceptionFlags(&ctx.status);
    /* Measured hardware reports no denormal operand when the instruction
     * already faults as invalid or divides by zero. */
    if (flags & (softfloat_flag_invalid | softfloat_flag_divbyzero)) flags &= ~(unsigned)softfloat_flag_denormal;
    *result = {{value.signif, value.signExp}, (uint8_t)(flags & 0x3f),
               (uint8_t)((flags & RAISE_SW_C1) != 0)};
    return SKR_X87_OK;
}
