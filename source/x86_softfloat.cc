/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_softfloat.h"
#include "softfloat.h"

static SkrX86FloatStatus prepare(SkrX86FloatOperation operation, uint32_t mxcsr,
    const SkrX86FloatResult *result, softfloat_status_t *status, bool masked)
{
    if (!result || (unsigned)operation > SKR_X86_FLOAT_SQRT || (mxcsr & ~0xffffu))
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

static SkrX86FloatStatus evaluate32(SkrX86FloatOperation operation,
    uint32_t a, uint32_t b, uint32_t mxcsr, SkrX86FloatResult *result, bool masked)
{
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
