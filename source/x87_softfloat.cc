/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x87_softfloat.h"
#include "softfloat.h"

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
    if (!result || (unsigned)operation > SKR_X87_ROUND_TO_INT)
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
    }
    finish(value, &status, result);
    return SKR_X87_OK;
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
