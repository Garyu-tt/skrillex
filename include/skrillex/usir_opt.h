/* SPDX-License-Identifier: GPL-3.0-or-later */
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

#ifdef __cplusplus
}
#endif

#endif
