/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X86_SOFTFLOAT_H
#define SKR_X86_SOFTFLOAT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SKR_X86_FLOAT_ADD,
    SKR_X86_FLOAT_SUBTRACT,
    SKR_X86_FLOAT_MULTIPLY,
    SKR_X86_FLOAT_DIVIDE,
    SKR_X86_FLOAT_SQRT,
    SKR_X86_FLOAT_MINIMUM,
    SKR_X86_FLOAT_MAXIMUM,
    SKR_X86_FLOAT_CMP_EQ,
    SKR_X86_FLOAT_CMP_LT,
    SKR_X86_FLOAT_CMP_LE,
    SKR_X86_FLOAT_CMP_UNORDERED,
    SKR_X86_FLOAT_CMP_NE,
    SKR_X86_FLOAT_CMP_NLT,
    SKR_X86_FLOAT_CMP_NLE,
    SKR_X86_FLOAT_CMP_ORDERED,
    SKR_X86_FLOAT_COMI,
    SKR_X86_FLOAT_UCOMI,
    SKR_X86_FLOAT_RECIPROCAL,
    SKR_X86_FLOAT_RECIPROCAL_SQRT
} SkrX86FloatOperation;

typedef enum {
    SKR_X86_FLOAT_OK,
    SKR_X86_FLOAT_INVALID_ARGUMENT,
    SKR_X86_FLOAT_UNMASKED_UNQUALIFIED
} SkrX86FloatStatus;

/* This first arithmetic backend qualifies MASKED IEEE operations only.
 * MXCSR[5:0] are incoming sticky flags; they do not affect the new flags.
 * MXCSR[15:6] provide FTZ, rounding, masks and DAZ. Reserved bits are rejected.
 * Except for the no-exception reciprocal operations below, masked entry
 * points require all six exception masks: unmasked traps are deliberately
 * not approximated by a masked calculation. The caller retains guest state.
 * SQRT and the reciprocal operations read a only. Binary operations preserve
 * x86 operand/NaN precedence.
 * The result contains raw IEEE bits and newly raised MXCSR[5:0] flags. No CPU
 * register, host FPU control, global state, allocation or TLS is touched.
 * This API neither decodes guest instructions nor advertises CPUID features.
 * CMP operations return a zero/all-one lane; COMI/UCOMI return CF/PF/ZF in
 * their RFLAGS bit positions. MIN/MAX preserve the second operand on ties
 * or unordered comparisons, including its original signaling-NaN payload.
 * RECIPROCAL/RECIPROCAL_SQRT exist only for float32. They ignore MXCSR rounding,
 * DAZ, FTZ and exception masks, always treat denormal input as signed zero,
 * flush tiny output and return no new exception flags. Their deterministic
 * SoftFloat calculation satisfies the SSE approximation accuracy contract;
 * it is not a vendor-specific approximation-bit emulation.
 */
typedef struct {
    uint64_t bits;
    uint32_t exceptions;
} SkrX86FloatResult;

SkrX86FloatStatus skr_x86_float32_masked(SkrX86FloatOperation operation,
    uint32_t a, uint32_t b, uint32_t mxcsr, SkrX86FloatResult *result);
SkrX86FloatStatus skr_x86_float64_masked(SkrX86FloatOperation operation,
    uint64_t a, uint64_t b, uint32_t mxcsr, SkrX86FloatResult *result);

/* Evaluate with the actual MXCSR masks. A caller must aggregate the new flags
 * over all packed lanes, prioritize pre-computation flags, and deliver #XM
 * (or #UD without CR4.OSXMMEXCPT) before committing a destination if any new
 * exception is unmasked. A result from a trapping operation is not writeable
 * guest state. Existing sticky flags alone never request a new exception. */
SkrX86FloatStatus skr_x86_float32_mxcsr(SkrX86FloatOperation operation,
    uint32_t a, uint32_t b, uint32_t mxcsr, SkrX86FloatResult *result);
SkrX86FloatStatus skr_x86_float64_mxcsr(SkrX86FloatOperation operation,
    uint64_t a, uint64_t b, uint32_t mxcsr, SkrX86FloatResult *result);

typedef enum {
    SKR_X86_CONVERT_I32_F32, SKR_X86_CONVERT_I64_F32,
    SKR_X86_CONVERT_I32_F64, SKR_X86_CONVERT_I64_F64,
    SKR_X86_CONVERT_F32_I32, SKR_X86_CONVERT_F32_I64,
    SKR_X86_CONVERT_F64_I32, SKR_X86_CONVERT_F64_I64,
    SKR_X86_CONVERT_TRUNC_F32_I32, SKR_X86_CONVERT_TRUNC_F32_I64,
    SKR_X86_CONVERT_TRUNC_F64_I32, SKR_X86_CONVERT_TRUNC_F64_I64,
    SKR_X86_CONVERT_F32_F64, SKR_X86_CONVERT_F64_F32
} SkrX86FloatConversion;

/* Scalar conversion with actual MXCSR masks. Inputs/results are raw bits;
 * integer conversions are signed, and 32-bit results occupy bits 31:0.
 * TRUNC variants ignore RC; exception flags and trap commit remain the
 * caller's responsibility, as with the mxcsr arithmetic entry points. */
SkrX86FloatStatus skr_x86_float_convert(SkrX86FloatConversion conversion,
    uint64_t value, uint32_t mxcsr, SkrX86FloatResult *result);

#ifdef __cplusplus
}
#endif
#endif
