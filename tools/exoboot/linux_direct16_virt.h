/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_VIRT_H
#define SKR_LD16_VIRT_H

#include "skrillex/linux_direct16.h"
#include "linux_direct_cache_mmu.h"

/* Only the virt test launcher owns these ranges. A board integration must
 * supply its own approved reservations before it can use the common runner.
 * Never discover physical RAM by probing or trust a guest-supplied pointer. */
enum { LD16_VIRT_BANKS = 3, LD16_VIRT_SPANS = 4 + LD16_VIRT_BANKS };
static inline int ld16_virt_spans(uintptr_t runtime, const SkrLinuxDirect16Inputs *in,
                                SkrLinuxDirectCacheMmuSpan spans[LD16_VIRT_SPANS]) {
    static const uint64_t banks[] = {
        UINT64_C(0x80000000), UINT64_C(0xc0000000), UINT64_C(0xe0000000)
    };
    if (!in || !spans || !in->ram || in->ram_count != LD16_VIRT_BANKS ||
        in->flags || in->storage_service || in->storage_service_reservation_size ||
        in->storage_generation || runtime != SKR_LD_CACHE_MMU_PROFILE14_RUNTIME ||
        (uintptr_t)in->kernel != UINT64_C(0xb4000000) ||
        (uintptr_t)in->initramfs != UINT64_C(0xb6000000) ||
        in->kernel_reservation_size != 0x2000000 ||
        in->initramfs_reservation_size != 0x200000 ||
        !in->kernel_size || in->kernel_size > in->kernel_reservation_size ||
        !in->initramfs_size || in->initramfs_size > in->initramfs_reservation_size)
        return 0;
    for (size_t i = 0; i < LD16_VIRT_BANKS; ++i)
        if (in->ram[i].flags || in->ram[i].reserved ||
            in->ram[i].backing_physical != banks[i] ||
            in->ram[i].bytes != UINT64_C(0x20000000) ||
            in->ram[i].guest_base != UINT64_C(0x20200000) * i) return 0;

    spans[0] = (SkrLinuxDirectCacheMmuSpan){runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES, 1};
    spans[1] = (SkrLinuxDirectCacheMmuSpan){SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA,
                                           SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES, 1};
    spans[2] = (SkrLinuxDirectCacheMmuSpan){(uintptr_t)in->kernel, in->kernel_reservation_size, 0};
    spans[3] = (SkrLinuxDirectCacheMmuSpan){(uintptr_t)in->initramfs, in->initramfs_reservation_size, 0};
    for (size_t i = 0; i < LD16_VIRT_BANKS; ++i)
        spans[i + 4] = (SkrLinuxDirectCacheMmuSpan){banks[i], in->ram[i].bytes, 0};
    return 1;
}
#endif
