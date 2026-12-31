/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_MMU_INTERNAL_H
#define SKRILLEX_X64_MMU_INTERNAL_H

#include "skrillex/x64_mmu.h"

/* An instruction window or data operand can span at most two base pages. */
enum { SKR_X64_MMU_MAX_AD_UPDATES = 2 * 4 };

typedef struct SkrX64MmuAdUpdate {
    uint8_t *target;
    uint8_t mask;
} SkrX64MmuAdUpdate;

typedef struct SkrX64MmuAdUpdates {
    SkrX64MmuAdUpdate entries[SKR_X64_MMU_MAX_AD_UPDATES];
    size_t count;
} SkrX64MmuAdUpdates;

/* Stage one serialized walk's A/D effects without publishing them.
 * On a present protection fault, the staged list contains Accessed updates
 * for every paging-structure entry reached before the fault and no Dirty
 * updates. The execution fault path must publish that list with
 * skr_x64_mmu_apply_fault_ad(); it must not use skr_x64_mmu_apply_ad().
 * For a successful walk, apply_ad() publishes both Accessed and the leaf
 * Dirty update for writes. Discard the list after table-access or update
 * preparation failures; keep the Machine serialized through publication. */
SkrX64MmuStatus skr_x64_mmu_stage_ad(const SkrMachine *machine,
                                     const SkrX64MmuConfig *config,
                                     uint64_t linear, SkrX64MmuAccess access,
                                     unsigned cpl, SkrX64MmuResult *result,
                                     SkrX64MmuAdUpdates *updates);
void skr_x64_mmu_apply_ad(const SkrX64MmuAdUpdates *updates);
/* On a page fault, publish Accessed effects but never staged Dirty effects. */
void skr_x64_mmu_apply_fault_ad(const SkrX64MmuAdUpdates *updates);
/* Apply any pending updates that alias this copied RAM span. */
void skr_x64_mmu_overlay_ad(const SkrX64MmuAdUpdates *updates, const uint8_t *source,
                            uint8_t *copy, size_t size);

#endif
