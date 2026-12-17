/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_MAP_H
#define SKR_LD16_MAP_H

#include "skrillex/linux_direct16.h"
#include "linux_direct_cache_mmu.h"

enum { LD16_FIXED_SPANS = 4 };
_Static_assert(SKR_LD16_MMU_MAX_SPANS == LD16_FIXED_SPANS + SKR_LINUX_DIRECT16_MAX_DESCRIPTORS,
               "one map span per LD16 descriptor");

/* Project a private snapshot returned by skr_linux_direct16_decode_inputs.
 * Use full reservations even for a short payload. No physical access here.
 * The caller must check platform ownership separately before installing any
 * tables. An optional storage service needs a separate mapping contract. */
static inline size_t ld16_decoded_spans(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
    SkrLinuxDirectCacheMmuSpan *spans, size_t capacity) {
    if (!in || !spans || !in->ram || !in->ram_count ||
        in->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS ||
        capacity < LD16_FIXED_SPANS + in->ram_count ||
        in->flags || in->storage_service || in->storage_service_reservation_size ||
        in->storage_generation || runtime != SKR_LD_CACHE_MMU_PROFILE14_RUNTIME)
        return 0;

    spans[0] = (SkrLinuxDirectCacheMmuSpan){runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES, 1};
    spans[1] = (SkrLinuxDirectCacheMmuSpan){SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA,
                                           SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES, 1};
    spans[2] = (SkrLinuxDirectCacheMmuSpan){(uintptr_t)in->kernel, in->kernel_reservation_size, 0};
    spans[3] = (SkrLinuxDirectCacheMmuSpan){(uintptr_t)in->initramfs, in->initramfs_reservation_size, 0};
    for (size_t i = 0; i < in->ram_count; ++i)
        spans[LD16_FIXED_SPANS + i] = (SkrLinuxDirectCacheMmuSpan){
            in->ram[i].backing_physical, in->ram[i].bytes, 0};
    return LD16_FIXED_SPANS + in->ram_count;
}
#endif
