/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_LEASE_WIRE_H
#define SKR_LD16_LEASE_WIRE_H

#include "linux_direct16_receiver.h"
#include <string.h>

/* L16G v1. This is a description of an independent allocation, never an
 * authorization or a mailbox extension. Offsets and widths are in bytes. */
enum {
    LD16_LEASE_BYTES = 1024, LD16_LEASE_PAIR_BYTES = 2 * LD16_LEASE_BYTES,
    LD16_LEASE_SPANS = 160, LD16_LEASE_STRIDE = 24, LD16_LEASE_GPA = 640,
    LD16_LEASE_CRC = 1020
};
_Static_assert(LD16_LEASE_SPANS + SKR_LD16_MMU_MAX_SPANS * LD16_LEASE_STRIDE ==
               LD16_LEASE_GPA && LD16_LEASE_GPA + 8 * SKR_LINUX_DIRECT16_MAX_DESCRIPTORS == 768,
               "L16G v1 has twenty spans and sixteen guest bases");

static inline int ld16_lease_nonzero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (p[i]) return 1;
    return 0;
}

/* Caller supplies two consecutive immutable private snapshots and the
 * independently pinned identity for this attempt. Matching snapshots and
 * CRC cannot prove freshness, DMA exclusion or continuing platform ownership.
 * Decode only data. The receiver still needs ld16_lease_matches, the MMU
 * checks and staged asset verification. On failure leave *out untouched. */
static inline int ld16_lease_decode_pair(const uint8_t *pair, size_t bytes,
                                        uint64_t generation, const uint32_t digest[8],
                                        Ld16BoardLease *out) {
    if (!pair || bytes != LD16_LEASE_PAIR_BYTES || !out || !generation || !digest ||
        memcmp(pair, pair + LD16_LEASE_BYTES, LD16_LEASE_BYTES) ||
        skr_linux_direct16_load_le32(pair) != UINT32_C(0x4736314c) ||
        skr_linux_direct16_load_le32(pair + 4) != 1 ||
        skr_linux_direct16_load_le32(pair + 8) != LD16_LEASE_BYTES ||
        skr_linux_direct16_load_le32(pair + LD16_LEASE_CRC) !=
            skr_linux_direct16_crc32c(pair, LD16_LEASE_CRC) ||
        skr_linux_direct16_load_le64(pair + 16) != generation ||
        !ld16_lease_nonzero(pair + 24, 32) || !ld16_lease_nonzero(pair + 72, 32) ||
        !ld16_lease_nonzero(pair + 104, 32) || ld16_lease_nonzero(pair + 136, 24))
        return 0;

    const uint32_t count = skr_linux_direct16_load_le32(pair + 12);
    const uint64_t kernel = skr_linux_direct16_load_le64(pair + 56);
    const uint64_t initrd = skr_linux_direct16_load_le64(pair + 64);
    if (count <= LD16_FIXED_SPANS || count > SKR_LD16_MMU_MAX_SPANS ||
        !kernel || kernel > SIZE_MAX || !initrd || initrd > SIZE_MAX)
        return 0;
    const size_t span_end = LD16_LEASE_SPANS + count * LD16_LEASE_STRIDE;
    const size_t guest_end = LD16_LEASE_GPA + (count - LD16_FIXED_SPANS) * 8;
    if (ld16_lease_nonzero(pair + span_end, LD16_LEASE_GPA - span_end) ||
        ld16_lease_nonzero(pair + guest_end, LD16_LEASE_CRC - guest_end))
        return 0;

    Ld16BoardLease lease = {.generation = generation, .span_count = count,
        .kernel_size = (size_t)kernel, .initramfs_size = (size_t)initrd};
    for (size_t i = 0; i < 8; ++i) {
        lease.digest[i] = skr_linux_direct16_load_le32(pair + 24 + i * 4);
        if (lease.digest[i] != digest[i]) return 0;
    }
    memcpy(lease.manifest.kernel, pair + 72, 32);
    memcpy(lease.manifest.initramfs, pair + 104, 32);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *slot = pair + LD16_LEASE_SPANS + i * LD16_LEASE_STRIDE;
        SkrLinuxDirectCacheMmuSpan *s = lease.spans + i;
        s->address = skr_linux_direct16_load_le64(slot);
        s->size = skr_linux_direct16_load_le64(slot + 8);
        s->executable = skr_linux_direct16_load_le32(slot + 16);
        if (skr_linux_direct16_load_le32(slot + 20) || s->executable != (i < 2) ||
            !s->address || !s->size || s->size > UINT64_MAX - s->address)
            return 0;
        if (i >= LD16_FIXED_SPANS) {
            const size_t j = i - LD16_FIXED_SPANS;
            lease.guest_base[j] = skr_linux_direct16_load_le64(pair + LD16_LEASE_GPA + j * 8);
            if ((!j && lease.guest_base[j]) || s->size > UINT64_MAX - lease.guest_base[j])
                return 0;
        }
    }
    if (kernel > lease.spans[2].size || initrd > lease.spans[3].size) return 0;
    *out = lease;
    return 1;
}

#endif
