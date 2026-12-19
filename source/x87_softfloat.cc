/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x87_softfloat.h"
#include "softfloat.h"
#include "internals.h"
#include "primitives.h"
#include "specialize.h"

static SkrX87FloatStatus prepare(uint16_t control, softfloat_status_t *status)
{
    const unsigned precision = (control >> 8) & 3u;
    if (precision == 1) return SKR_X87_RESERVED_PRECISION;
    *status = {};
    status->softfloat_roundingMode = (uint8_t)((control >> 10) & 3u);
    status->softfloat_exceptionMasks = (uint8_t)(control & 0x3fu);
    status->extF80_roundingPrecision = precision == 0 ? 32 : precision == 2 ? 64 : 80;
    return SKR_X87_OK;
}

static extFloat80_t unpack(SkrX87Ext80 value)
{
    extFloat80_t raw;
    raw.signif = value.significand;
    raw.signExp = value.sign_exponent;
    return raw;
}

static uint8_t exceptions(const softfloat_status_t *status)
{
    return (uint8_t)(softfloat_getExceptionFlags(status) & 0x3f);
}

static uint8_t rounded_up(const softfloat_status_t *status)
{
    return (uint8_t)((softfloat_getExceptionFlags(status) & RAISE_SW_C1) != 0);
}

static void finish(extFloat80_t raw, const softfloat_status_t *status,
    SkrX87Ext80Result *result)
{
    *result = {{raw.signif, raw.signExp}, exceptions(status), rounded_up(status)};
}

extern "C" SkrX87FloatStatus skr_x87_ext80_calculate(SkrX87Operation operation,
    SkrX87Ext80 a, SkrX87Ext80 b, uint16_t control_word, SkrX87Ext80Result *result)
{
    if (!result || (unsigned)operation > SKR_X87_SCALE)
        return SKR_X87_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX87FloatStatus ready = prepare(control_word, &status);
    if (ready != SKR_X87_OK) return ready;
    const extFloat80_t raw_a = unpack(a), raw_b = unpack(b);
    extFloat80_t value = raw_a;
    switch (operation) {
    case SKR_X87_ADD: value = extF80_add(raw_a, raw_b, &status); break;
    case SKR_X87_SUBTRACT: value = extF80_sub(raw_a, raw_b, &status); break;
    case SKR_X87_MULTIPLY: value = extF80_mul(raw_a, raw_b, &status); break;
    case SKR_X87_DIVIDE: value = extF80_div(raw_a, raw_b, &status); break;
    case SKR_X87_SQRT: value = extF80_sqrt(raw_a, &status); break;
    case SKR_X87_ROUND_TO_INT: value = extF80_roundToInt(raw_a, &status); break;
    case SKR_X87_SCALE: value = extF80_scale(raw_a, raw_b, &status); break;
    }
    finish(value, &status, result);
    return SKR_X87_OK;
}

extern "C" SkrX87FloatStatus skr_x87_ext80_extract(SkrX87Ext80 value,
    uint16_t control_word, SkrX87ExtractResult *result)
{
    if (!result) return SKR_X87_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX87FloatStatus ready = prepare(control_word, &status);
    if (ready != SKR_X87_OK) return ready;
    extFloat80_t significand = unpack(value);
    const extFloat80_t exponent = extF80_extract(&significand, &status);
    *result = {{significand.signif, significand.signExp},
               {exponent.signif, exponent.signExp}, exceptions(&status)};
    return SKR_X87_OK;
}

/* Exact division of (significand << shift) by a normalized 64-bit divisor.
 * shift is at most 63. Keep the 65th remainder bit explicitly, so neither
 * a compiler-specific 128-bit integer nor host floating point is required. */
static uint64_t remainder_divide(uint64_t significand, uint64_t divisor,
    unsigned shift, uint64_t *remainder)
{
    uint64_t quotient = significand >= divisor;
    uint64_t rest = quotient ? significand - divisor : significand;
    for (unsigned i = 0; i < shift; ++i) {
        const unsigned carry = (unsigned)(rest >> 63);
        rest <<= 1;
        quotient <<= 1;
        if (carry || rest >= divisor) { rest -= divisor; quotient |= 1; }
    }
    *remainder = rest;
    return quotient;
}

extern "C" SkrX87FloatStatus skr_x87_ext80_remainder(SkrX87Ext80 dividend,
    SkrX87Ext80 divisor, uint16_t control_word, unsigned nearest,
    SkrX87RemainderResult *result)
{
    if (!result || nearest > 1) return SKR_X87_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX87FloatStatus ready = prepare(control_word, &status);
    if (ready != SKR_X87_OK) return ready;
    const extFloat80_t a = unpack(dividend), b = unpack(divisor);
    auto done = [&](extFloat80_t value, uint64_t quotient, unsigned partial, unsigned valid) {
        *result = {{value.signif, value.signExp}, exceptions(&status),
                   (uint8_t)(quotient & 7u), (uint8_t)partial, (uint8_t)valid};
        return SKR_X87_OK;
    };
    auto invalid = [&]() {
        softfloat_raiseFlags(&status, softfloat_flag_invalid);
        return done(packToExtF80(defaultNaNExtF80UI64, defaultNaNExtF80UI0), 0, 0, 0);
    };
    if (extF80_isUnsupported(a) || extF80_isUnsupported(b)) return invalid();
    int32_t ae = a.signExp & 0x7fff, be = b.signExp & 0x7fff;
    uint64_t as = a.signif, bs = b.signif;
    const bool sign = (a.signExp >> 15) != 0;
    if ((ae == 0x7fff && (as << 1)) || (be == 0x7fff && (bs << 1)))
        return done(softfloat_propagateNaNExtF80UI(a.signExp, as, b.signExp, bs, &status), 0, 0, 0);
    if (ae == 0x7fff || (!be && !bs)) return invalid();
    if (!be && bs) {
        softfloat_raiseFlags(&status, softfloat_flag_denormal);
        const exp32_sig64 normalized = softfloat_normSubnormalExtF80Sig(bs);
        be = normalized.exp + 1; bs = normalized.sig;
    }
    if (!ae) {
        if (!as) return done(a, 0, 0, 1);
        softfloat_raiseFlags(&status, softfloat_flag_denormal);
        const exp32_sig64 normalized = softfloat_normSubnormalExtF80Sig(as);
        ae = normalized.exp + 1; as = normalized.sig;
    }
    if (be == 0x7fff)
        return done(ae > 0 ? packToExtF80(sign, ae, as) : a, 0, 0, 1);
    const int32_t difference = ae - be;
    uint128 rest = {};
    int32_t exponent = be;
    uint64_t quotient = 0;
    unsigned partial = 0;
    bool result_sign = sign;
    if (difference < -1) {
        rest.v64 = as; exponent = ae;
    } else if (difference == -1) {
        rest.v64 = as >> 1; rest.v0 = as << 63;
        if (nearest && as > bs) {
            rest = softfloat_sub128(bs, 0, rest.v64, rest.v0);
            quotient = 1; result_sign = !sign;
        }
    } else {
        const unsigned shift = difference >= 64 ? 32u + ((unsigned)difference & 31u) : (unsigned)difference;
        quotient = remainder_divide(as, bs, shift, &rest.v64);
        if (difference >= 64) {
            exponent = ae - (int32_t)shift;
            partial = 1;
            quotient = 0; /* The current cycle does not define the low bits. */
        } else if (nearest && (rest.v64 > (bs >> 1) ||
                   (!(bs & 1u) && rest.v64 == (bs >> 1) && (quotient & 1u)))) {
            rest.v64 = bs - rest.v64;
            ++quotient; result_sign = !sign;
        }
    }
    /* FPREM is exact and ignores precision control. Preserve the actual
     * exception masks when packing tiny register results, as other x87
     * arithmetic does; architectural commit is the caller's responsibility. */
    if (!(rest.v64 | rest.v0)) return done(packToExtF80(sign, 0, 0), quotient, partial, 1);
    const extFloat80_t value = softfloat_normRoundPackToExtF80(result_sign,
        exponent, rest.v64, rest.v0, 80, &status);
    return done(value, quotient, partial, 1);
}

extern "C" SkrX87FloatStatus skr_x87_ext80_compare(SkrX87Ext80 a, SkrX87Ext80 b,
    uint16_t control_word, unsigned quiet, SkrX87CompareResult *result)
{
    if (!result || quiet > 1) return SKR_X87_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX87FloatStatus ready = prepare(control_word, &status);
    if (ready != SKR_X87_OK) return ready;
    const int relation = extF80_compare(unpack(a), unpack(b), (int)quiet, &status);
    *result = {(int8_t)relation, exceptions(&status)};
    return SKR_X87_OK;
}

extern "C" SkrX87FloatStatus skr_x87_ext80_from_bits(SkrX87Format format,
    uint64_t bits, uint16_t control_word, SkrX87Ext80Result *result)
{
    if (!result || (unsigned)format > SKR_X87_SIGNED64)
        return SKR_X87_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX87FloatStatus ready = prepare(control_word, &status);
    if (ready != SKR_X87_OK) return ready;
    extFloat80_t value = {};
    switch (format) {
    case SKR_X87_BINARY32: value = f32_to_extF80((uint32_t)bits, &status); break;
    case SKR_X87_BINARY64: value = f64_to_extF80(bits, &status); break;
    case SKR_X87_SIGNED16: {
        const int32_t n = (int32_t)(bits & 0x7fffu) - ((bits & 0x8000u) ? 32768 : 0);
        value = i32_to_extF80(n); break;
    }
    case SKR_X87_SIGNED32: {
        const uint32_t n = (uint32_t)bits;
        const int32_t signed_n = n & 0x80000000u ? -(int32_t)(~n) - 1 : (int32_t)n;
        value = i32_to_extF80(signed_n); break;
    }
    case SKR_X87_SIGNED64: {
        const int64_t n = bits >> 63 ? -(int64_t)(~bits) - 1 : (int64_t)bits;
        value = i64_to_extF80(n); break;
    }
    }
    finish(value, &status, result);
    return SKR_X87_OK;
}

extern "C" SkrX87FloatStatus skr_x87_ext80_to_bits(SkrX87Format format,
    SkrX87Ext80 value, uint16_t control_word, SkrX87BitsResult *result)
{
    if (!result || (unsigned)format > SKR_X87_SIGNED64)
        return SKR_X87_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX87FloatStatus ready = prepare(control_word, &status);
    if (ready != SKR_X87_OK) return ready;
    const extFloat80_t raw = unpack(value);
    uint64_t bits = 0;
    switch (format) {
    case SKR_X87_BINARY32: bits = extF80_to_f32(raw, &status); break;
    case SKR_X87_BINARY64: bits = extF80_to_f64(raw, &status); break;
    case SKR_X87_SIGNED16: bits = (uint16_t)extF80_to_i16(raw, &status); break;
    case SKR_X87_SIGNED32: bits = (uint32_t)extF80_to_i32(raw, &status); break;
    case SKR_X87_SIGNED64: bits = (uint64_t)extF80_to_i64(raw, &status); break;
    }
    *result = {bits, exceptions(&status), rounded_up(&status)};
    return SKR_X87_OK;
}
