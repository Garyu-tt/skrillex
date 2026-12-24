/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_NATIVE_CODE_FIXED_INTERNAL_H
#define SKR_NATIVE_CODE_FIXED_INTERNAL_H
#include "skrillex/native_code.h"
/* Private to the fixed-cache runner. No arbitrary unsynchronized execution.
 * The caller owns the arena lease and must not write to a published slot. */
uint64_t skr_native_code_fixed_pe(void);
SkrNativeCodeStatus skr_native_code_execute_fixed_hit(
    const uint8_t *code, size_t size, uint64_t published_pe,
    UsirMachine *machine, SkrNativeCodeResult *result);
/* The same without the rollback copy: a failed block leaves `machine` part-way. */
SkrNativeCodeStatus skr_native_code_execute_fixed_hit_in_place(
    const uint8_t *code, size_t size, uint64_t published_pe,
    UsirMachine *machine, SkrNativeCodeResult *result);

#endif
