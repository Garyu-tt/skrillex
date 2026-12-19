/* SPDX-License-Identifier: GPL-2.0-or-later */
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

/* Discard the transaction after any failure. The Machine must stay serialized. */
SkrX64MmuStatus skr_x64_mmu_stage_ad(const SkrMachine *machine,
                                     const SkrX64MmuConfig *config,
                                     uint64_t linear, SkrX64MmuAccess access,
                                     unsigned cpl, SkrX64MmuResult *result,
                                     SkrX64MmuAdUpdates *updates);
void skr_x64_mmu_apply_ad(const SkrX64MmuAdUpdates *updates);
/* Apply any pending updates that alias this copied RAM span. */
void skr_x64_mmu_overlay_ad(const SkrX64MmuAdUpdates *updates, const uint8_t *source,
                            uint8_t *copy, size_t size);

/* A conservative RAM-alias certificate for a serialized operation. Includes
 * every paging entry read, even when its A/D bits require no update. No side
 * effects; zero also covers a failed walk or inaccessible table backing. */
int skr_x64_mmu_tables_disjoint(const SkrMachine *machine,
                                const SkrX64MmuConfig *config,
                                uint64_t linear, SkrX64MmuAccess access,
                                unsigned cpl, const uint8_t *ram, size_t size);

#endif
