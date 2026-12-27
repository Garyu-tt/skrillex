/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_USIR_OPT_H
#define SKRILLEX_USIR_OPT_H

#include "skrillex/usir.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SkrUsirOptimizeResult {
    size_t folded_instructions;
} SkrUsirOptimizeResult;

/*
 * Conservatively replace executable, side-effect-free integer operations
 * whose result is statically known with same-typed USIR constants.
 *
 * SSA ids, instruction order, effects, and terminators are preserved.  The
 * input must validate before any mutation occurs.  Operations with undefined
 * results (for example an out-of-range shift) and schema-only operations are
 * left unchanged.
 */
UsirStatus skr_usir_fold_constants(UsirProgram *program,
                                   SkrUsirOptimizeResult *result);

/*
 * Remove unused scalar values whose production cannot fail or change state.
 * The pass renumbers retained SSA values and keeps all observable operations
 * in their original order. On success, removed receives the number removed.
 */
/* A GET_FLAG that follows an unconditional SET_FLAG of the same flag reads the
 * value just written, which is defined: use that value instead. A conditional
 * write or an undefinition ends it. The SET_FLAG stays. */
UsirStatus skr_usir_forward_flags(UsirProgram *program, size_t *forwarded);

/* A guest register read after the program wrote or read that register uses the
 * value it already has, where the widths allow. The writes stay. */
UsirStatus skr_usir_forward_registers(UsirProgram *program, size_t *forwarded);

/* Removes flag and register writes that are overwritten before anything can see
 * them: a read, a memory access or anything else that can leave the program. */
UsirStatus skr_usir_eliminate_dead_state(UsirProgram *program, size_t *removed);

UsirStatus skr_usir_eliminate_dead_values(UsirProgram *program, size_t *removed);

#ifdef __cplusplus
}
#endif

#endif
