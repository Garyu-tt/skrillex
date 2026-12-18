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
    SKR_X86_FLOAT_SQRT
} SkrX86FloatOperation;

typedef enum {
    SKR_X86_FLOAT_OK,
    SKR_X86_FLOAT_INVALID_ARGUMENT,
    SKR_X86_FLOAT_UNMASKED_UNQUALIFIED
} SkrX86FloatStatus;

/* This first arithmetic backend qualifies MASKED IEEE operations only.
 * MXCSR[5:0] are incoming sticky flags; they do not affect the new flags.
 * MXCSR[15:6] provide FTZ, rounding, masks and DAZ. Reserved bits are rejected.
 * All six exception masks must be set: unmasked traps are deliberately not
 * approximated by a masked calculation. The caller retains guest state.
 * SQRT reads a only. Binary operations preserve x86 operand/NaN precedence.
 * The result contains raw IEEE bits and newly raised MXCSR[5:0] flags. No CPU
 * register, host FPU control, global state, allocation or TLS is touched.
 * This API neither decodes guest instructions nor advertises CPUID features.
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

#ifdef __cplusplus
}
#endif
#endif
