/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_X64_DISK_CACHE_INTERNAL_H
#define SKR_X64_DISK_CACHE_INTERNAL_H

#include "skrillex/x64_disk_cache.h"
#include "skrillex/x64_lift.h"

/* What the run loop knows before translating a block. A translation is a pure
 * function of these and of the binary. */
typedef struct SkrX64DiskKey {
    uint64_t pc;
    const uint8_t *bytes; /* freshly fetched through the guest MMU */
    size_t available, limit;
    int system; /* lifted with the system-mode lifter */
} SkrX64DiskKey;

/* On a hit fills the lift result and points at the AArch64 code, which stays
 * valid until the next store, flush or close. The code is position
 * independent and not executable where it lies: copy it first. */
int skr_x64_disk_cache_lookup(const SkrX64DiskKey *key, SkrX64LiftResult *lift,
                              const uint8_t **code, size_t *code_size);
void skr_x64_disk_cache_store(const SkrX64DiskKey *key, const SkrX64LiftResult *lift,
                              const uint8_t *code, size_t code_size);

#endif
