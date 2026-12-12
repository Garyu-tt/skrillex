/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_EXOBOOT_P0_WITNESS_H
#define SKR_EXOBOOT_P0_WITNESS_H
#include "skrillex/usir.h"

typedef enum SkrP0WitnessStatus {
    SKR_P0_WITNESS_OK = 0,
    SKR_P0_WITNESS_NO_RUNNER,
    SKR_P0_WITNESS_PREPARE_FAILED,
    SKR_P0_WITNESS_RUN_REFUSED,
    SKR_P0_WITNESS_MISMATCH
} SkrP0WitnessStatus;

/* A trusted synchronous platform runner only: owns the executable pages and
 * visibility barriers, bounds execution, and reports 1 only after completion.
 * Do not execute the staging buffer in place or retain any of these pointers.
 * The guest is fixed; this function does not acquire board memory or authorize
 * entry and no firmware caller is installed by the witness. */
typedef int (*SkrP0WitnessRunner)(void *context, const uint8_t *staging,
                                  size_t size, UsirMachine *machine);

typedef struct SkrP0WitnessReceipt {
    uint64_t guest_rax, guest_rcx, next_pc;
} SkrP0WitnessReceipt;

SkrP0WitnessStatus skr_exoboot_p0_witness(SkrP0WitnessRunner runner, void *context,
                                         SkrP0WitnessReceipt *receipt);
#endif
