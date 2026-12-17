/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_RECEIVER_H
#define SKR_LD16_RECEIVER_H

#include "linux_direct16_map.h"
#include "linux_direct16_session.h"

/* Private A57-side snapshot, never part of the ABI2 mailbox. The platform
 * must supply this from its own live grant, without access to the request
 * via the callback. Keep reservations exclusive, assets immutable and DMA
 * excluded through STOP and CPU retirement. A matching record cannot by
 * itself prove that those conditions hold. */
typedef struct {
    uint64_t generation;
    uint32_t digest[8];
    size_t kernel_size, initramfs_size;
    Ld16InputManifest manifest;
    size_t span_count;
    /* Runtime, Fixed128 arena, kernel, initramfs, then banks in ABI order. */
    SkrLinuxDirectCacheMmuSpan spans[SKR_LD16_MMU_MAX_SPANS];
    uint64_t guest_base[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
} Ld16BoardLease;

/* No default, weak fallback, or synthetic provider. Return exactly one
 * only for a fully populated and currently held grant. */
int skr_linux_direct16_platform_owns(Ld16BoardLease *lease);

/* Compare against the decoded private inputs and their exact table plan.
 * No access to supplied addresses. This function checks binding only. */
static inline int ld16_lease_matches(const Ld16BoardLease *lease,
                                    const SkrLinuxDirect16Inputs *in,
                                    const SkrLinuxDirectCacheMmuSpan *spans, size_t count) {
    if (!lease || !in || !in->ram || !spans || !in->ram_count ||
        in->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS ||
        count != LD16_FIXED_SPANS + in->ram_count || lease->span_count != count ||
        !lease->generation || lease->generation != in->lease_generation ||
        lease->kernel_size != in->kernel_size || lease->initramfs_size != in->initramfs_size)
        return 0;
    uint32_t digest = 0, kernel = 0, initramfs = 0;
    for (size_t i = 0; i < 8; ++i) {
        if (lease->digest[i] != in->lease_digest[i]) return 0;
        digest |= lease->digest[i];
    }
    for (size_t i = 0; i < 32; ++i) {
        kernel |= lease->manifest.kernel[i];
        initramfs |= lease->manifest.initramfs[i];
    }
    if (!digest || !kernel || !initramfs) return 0;
    for (size_t i = 0; i < count; ++i) {
        if (lease->spans[i].address != spans[i].address ||
            lease->spans[i].size != spans[i].size ||
            lease->spans[i].executable != spans[i].executable) return 0;
    }
    for (size_t i = 0; i < in->ram_count; ++i)
        if (lease->guest_base[i] != in->ram[i].guest_base) return 0;
    return 1;
}

#endif
