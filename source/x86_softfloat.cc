/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_softfloat.h"
#include "softfloat.h"
#include <string.h>

static SkrX86FloatStatus prepare(SkrX86FloatOperation operation, uint32_t mxcsr,
    const SkrX86FloatResult *result, softfloat_status_t *status, bool masked)
{
    if (!result || (unsigned)operation > SKR_X86_FLOAT_UCOMI || (mxcsr & ~0xffffu))
        return SKR_X86_FLOAT_INVALID_ARGUMENT;
    if (masked && (mxcsr & 0x1f80u) != 0x1f80u)
        return SKR_X86_FLOAT_UNMASKED_UNQUALIFIED;
    *status = {};
    status->softfloat_roundingMode = (uint8_t)((mxcsr >> 13) & 3u);
    status->softfloat_exceptionMasks = (uint8_t)((mxcsr >> 7) & 0x3fu);
    status->softfloat_denormals_are_zeros = (mxcsr & 0x40u) != 0;
    status->softfloat_flush_underflow_to_zero = (mxcsr & 0x8800u) == 0x8800u;
    status->extF80_roundingPrecision = 80;
    return SKR_X86_FLOAT_OK;
}

static bool quiet_comparison(SkrX86FloatOperation op)
{
    return op == SKR_X86_FLOAT_CMP_EQ || op == SKR_X86_FLOAT_CMP_UNORDERED ||
           op == SKR_X86_FLOAT_CMP_NE || op == SKR_X86_FLOAT_CMP_ORDERED ||
           op == SKR_X86_FLOAT_UCOMI;
}

static uint64_t comparison_result(SkrX86FloatOperation op, int relation,
    uint64_t a, uint64_t b, uint64_t all_ones)
{
    const bool less = relation == softfloat_relation_less;
    const bool equal = relation == softfloat_relation_equal;
    const bool unordered = relation == softfloat_relation_unordered;
    switch (op) {
    case SKR_X86_FLOAT_MINIMUM: return less ? a : b;
    case SKR_X86_FLOAT_MAXIMUM: return relation == softfloat_relation_greater ? a : b;
    case SKR_X86_FLOAT_CMP_EQ: return equal ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_LT: return less ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_LE: return less || equal ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_UNORDERED: return unordered ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_NE: return !equal ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_NLT: return !less ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_NLE: return !less && !equal ? all_ones : 0;
    case SKR_X86_FLOAT_CMP_ORDERED: return !unordered ? all_ones : 0;
    case SKR_X86_FLOAT_COMI: case SKR_X86_FLOAT_UCOMI:
        return unordered ? 0x45u : equal ? 0x40u : less ? 1u : 0u;
    default: return 0;
    }
}

static SkrX86FloatStatus approximate32(SkrX86FloatOperation operation,
    uint32_t a, uint32_t mxcsr, SkrX86FloatResult *result)
{
    if (!result || (mxcsr & ~0xffffu)) return SKR_X86_FLOAT_INVALID_ARGUMENT;
    const uint32_t sign = a & 0x80000000u;
    const uint32_t magnitude = a & 0x7fffffffu;
    const bool square_root = operation == SKR_X86_FLOAT_RECIPROCAL_SQRT;
    uint32_t value;
    if (magnitude > 0x7f800000u) {
        value = a | 0x00400000u; // Quiet either NaN, retaining its sign/payload.
    } else if (magnitude < 0x00800000u) {
        value = sign | 0x7f800000u; // Both instructions treat denormals as zero.
    } else if (square_root && sign) {
        value = 0xffc00000u; // Negative nonzero (including -infinity): indefinite.
    } else if (magnitude == 0x7f800000u) {
        value = sign;
    } else {
        softfloat_status_t status = {};
        status.softfloat_roundingMode = softfloat_round_near_even;
        status.softfloat_exceptionMasks = 0x3fu;
        // All operands/results here are normal except a tiny reciprocal.
        // RN division, or RN sqrt followed by RN division, is substantially
        // more accurate than the SSE 1.5*2^-12 relative-error requirement.
        const uint32_t divisor = square_root ? f32_sqrt(a, &status) : a;
        value = f32_div(0x3f800000u, divisor, &status);
        if (!(value & 0x7f800000u)) value &= 0x80000000u;
    }
    // RCP/RSQRT never raise SIMD FP exceptions, even with unmasked MXCSR.
    *result = {value, 0};
    return SKR_X86_FLOAT_OK;
}

static SkrX86FloatStatus evaluate32(SkrX86FloatOperation operation,
    uint32_t a, uint32_t b, uint32_t mxcsr, SkrX86FloatResult *result, bool masked)
{
    if (operation == SKR_X86_FLOAT_RECIPROCAL || operation == SKR_X86_FLOAT_RECIPROCAL_SQRT)
        return approximate32(operation, a, mxcsr, result);
    softfloat_status_t status;
    const SkrX86FloatStatus ready = prepare(operation, mxcsr, result, &status, masked);
    if (ready != SKR_X86_FLOAT_OK) return ready;
    uint32_t value = 0;
    switch (operation) {
    case SKR_X86_FLOAT_ADD: value = f32_add(a, b, &status); break;
    case SKR_X86_FLOAT_SUBTRACT: value = f32_sub(a, b, &status); break;
    case SKR_X86_FLOAT_MULTIPLY: value = f32_mul(a, b, &status); break;
    case SKR_X86_FLOAT_DIVIDE: value = f32_div(a, b, &status); break;
    case SKR_X86_FLOAT_SQRT: value = f32_sqrt(a, &status); break;
    default: {
        const int relation = f32_compare(a, b, quiet_comparison(operation), &status);
        if (mxcsr & 0x40u) {
            if ((a & 0x7f800000u) == 0) a &= 0x80000000u;
            if ((b & 0x7f800000u) == 0) b &= 0x80000000u;
        }
        value = (uint32_t)comparison_result(operation, relation, a, b, UINT32_MAX);
        break;
    }
    }
    *result = {value, (uint32_t)softfloat_getExceptionFlags(&status) & 0x3fu};
    return SKR_X86_FLOAT_OK;
}

static SkrX86FloatStatus evaluate64(SkrX86FloatOperation operation,
    uint64_t a, uint64_t b, uint32_t mxcsr, SkrX86FloatResult *result, bool masked)
{
    softfloat_status_t status;
    const SkrX86FloatStatus ready = prepare(operation, mxcsr, result, &status, masked);
    if (ready != SKR_X86_FLOAT_OK) return ready;
    uint64_t value = 0;
    switch (operation) {
    case SKR_X86_FLOAT_ADD: value = f64_add(a, b, &status); break;
    case SKR_X86_FLOAT_SUBTRACT: value = f64_sub(a, b, &status); break;
    case SKR_X86_FLOAT_MULTIPLY: value = f64_mul(a, b, &status); break;
    case SKR_X86_FLOAT_DIVIDE: value = f64_div(a, b, &status); break;
    case SKR_X86_FLOAT_SQRT: value = f64_sqrt(a, &status); break;
    default: {
        const int relation = f64_compare(a, b, quiet_comparison(operation), &status);
        if (mxcsr & 0x40u) {
            if ((a & UINT64_C(0x7ff0000000000000)) == 0) a &= UINT64_C(0x8000000000000000);
            if ((b & UINT64_C(0x7ff0000000000000)) == 0) b &= UINT64_C(0x8000000000000000);
        }
        value = comparison_result(operation, relation, a, b, UINT64_MAX);
        break;
    }
    }
    *result = {value, (uint32_t)softfloat_getExceptionFlags(&status) & 0x3fu};
    return SKR_X86_FLOAT_OK;
}

extern "C" SkrX86FloatStatus skr_x86_float32_masked(SkrX86FloatOperation operation,
    uint32_t a, uint32_t b, uint32_t mxcsr, SkrX86FloatResult *result)
{ return evaluate32(operation, a, b, mxcsr, result, true); }

extern "C" SkrX86FloatStatus skr_x86_float64_masked(SkrX86FloatOperation operation,
    uint64_t a, uint64_t b, uint32_t mxcsr, SkrX86FloatResult *result)
{ return evaluate64(operation, a, b, mxcsr, result, true); }

extern "C" SkrX86FloatStatus skr_x86_float32_mxcsr(SkrX86FloatOperation operation,
    uint32_t a, uint32_t b, uint32_t mxcsr, SkrX86FloatResult *result)
{ return evaluate32(operation, a, b, mxcsr, result, false); }

extern "C" SkrX86FloatStatus skr_x86_float64_mxcsr(SkrX86FloatOperation operation,
    uint64_t a, uint64_t b, uint32_t mxcsr, SkrX86FloatResult *result)
{ return evaluate64(operation, a, b, mxcsr, result, false); }

extern "C" SkrX86FloatStatus skr_x86_float_convert(SkrX86FloatConversion conversion,
    uint64_t value, uint32_t mxcsr, SkrX86FloatResult *result)
{
    if ((unsigned)conversion > SKR_X86_CONVERT_F64_F32)
        return SKR_X86_FLOAT_INVALID_ARGUMENT;
    softfloat_status_t status;
    const SkrX86FloatStatus ready = prepare(SKR_X86_FLOAT_ADD, mxcsr, result, &status, false);
    if (ready != SKR_X86_FLOAT_OK) return ready;
    const uint32_t low = (uint32_t)value;
    int32_t signed32; int64_t signed64;
    memcpy(&signed32, &low, sizeof signed32); memcpy(&signed64, &value, sizeof signed64);
    const uint8_t rounding = conversion >= SKR_X86_CONVERT_TRUNC_F32_I32 &&
        conversion <= SKR_X86_CONVERT_TRUNC_F64_I64 ? (uint8_t)softfloat_round_minMag : status.softfloat_roundingMode;
    uint64_t bits = 0;
    switch (conversion) {
    case SKR_X86_CONVERT_I32_F32: bits = i32_to_f32(signed32, &status); break;
    case SKR_X86_CONVERT_I64_F32: bits = i64_to_f32(signed64, &status); break;
    case SKR_X86_CONVERT_I32_F64: bits = i32_to_f64(signed32); break;
    case SKR_X86_CONVERT_I64_F64: bits = i64_to_f64(signed64, &status); break;
    case SKR_X86_CONVERT_F32_I32: case SKR_X86_CONVERT_TRUNC_F32_I32:
        bits = (uint32_t)f32_to_i32(low, rounding, true, &status); break;
    case SKR_X86_CONVERT_F32_I64: case SKR_X86_CONVERT_TRUNC_F32_I64:
        bits = (uint64_t)f32_to_i64(low, rounding, true, &status); break;
    case SKR_X86_CONVERT_F64_I32: case SKR_X86_CONVERT_TRUNC_F64_I32:
        bits = (uint32_t)f64_to_i32(value, rounding, true, &status); break;
    case SKR_X86_CONVERT_F64_I64: case SKR_X86_CONVERT_TRUNC_F64_I64:
        bits = (uint64_t)f64_to_i64(value, rounding, true, &status); break;
    case SKR_X86_CONVERT_F32_F64: bits = f32_to_f64(low, &status); break;
    case SKR_X86_CONVERT_F64_F32: bits = f64_to_f32(value, &status); break;
    }
    *result = {bits, (uint32_t)softfloat_getExceptionFlags(&status) & 0x3fu};
    return SKR_X86_FLOAT_OK;
}
