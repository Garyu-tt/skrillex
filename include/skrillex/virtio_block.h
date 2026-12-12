/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_BLOCK_H
#define SKRILLEX_VIRTIO_BLOCK_H

#include "skrillex/virtio_split.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_BLOCK_SECTOR_SIZE 512u
#define SKR_VIRTIO_BLOCK_F_RO (UINT64_C(1) << 5)

typedef struct SkrVirtioBlock {
    const uint8_t *image;
    size_t size;
} SkrVirtioBlock;

/* Borrow immutable caller-owned backing bytes containing whole sectors. */
int skr_virtio_block_init(SkrVirtioBlock *device, const uint8_t *image, size_t size);
uint64_t skr_virtio_block_capacity(const SkrVirtioBlock *device);

/*
 * Modern VirtIO Block request handler for skr_virtio_split_service.
 * The transport must offer SKR_VIRTIO_BLOCK_F_RO and use the sector count
 * above for the device capacity field. This handler implements T_IN.
 * On failed reads, only the trailing error status is written. used_length
 * reports the initialized prefix, so it is zero when untouched data
 * precedes that status byte.
 */
SkrVirtioSplitDisposition skr_virtio_block_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length);

#ifdef __cplusplus
}
#endif

#endif
