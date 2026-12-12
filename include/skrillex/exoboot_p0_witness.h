/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_EXOBOOT_P0_WITNESS_H
#define SKR_EXOBOOT_P0_WITNESS_H
#include "skrillex/usir.h"

typedef enum SkrP0WitnessStatus {
    SKR_P0_WITNESS_OK = 0,
    SKR_P0_WITNESS_NO_RUNNER,
    SKR_P0_WITNESS_PREPARE_FAILED,
    SKR_P0_WITNESS_RUN_REFUSED,
    SKR_P0_WITNESS_MISMATCH,
    SKR_P0_WITNESS_NO_WORKSPACE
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

/* Borrowed, caller-owned storage for one synchronous launch. Allocate it in a
 * separately reserved, aligned writable region, disjoint from receipt and
 * runner context. The caller must hold it exclusively through return. It may
 * contain arbitrary prior bytes and may be reused; contents after return are
 * unspecified. This type is not a wire layout or an ownership token. */
typedef struct SkrP0WitnessWorkspace {
    UsirInstruction instructions[48];
    UsirType types[48];
    uint64_t scratch[49];
    _Alignas(16) uint8_t staging[1024];
    UsirMachine live, reference;
    uint8_t ram[4], reference_ram[4];
} SkrP0WitnessWorkspace;

/* V2 uses caller-owned workspace; deliberately not the V1 link symbol. */
SkrP0WitnessStatus skr_exoboot_p0_witness_v2(SkrP0WitnessRunner runner, void *context,
                                            SkrP0WitnessWorkspace *workspace,
                                            SkrP0WitnessReceipt *receipt);
#endif
