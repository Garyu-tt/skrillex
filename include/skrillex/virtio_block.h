/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_BLOCK_H
#define SKRILLEX_VIRTIO_BLOCK_H

#include "skrillex/virtio_split.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_BLOCK_SECTOR_SIZE 512u
#define SKR_VIRTIO_BLOCK_F_RO (UINT64_C(1) << 5)
#define SKR_VIRTIO_BLOCK_F_FLUSH (UINT64_C(1) << 9)

/*
 * Synchronous byte ranges within a fixed-size image. A transfer returns
 * the initialized/committed prefix length; a short result signals I/O error.
 * A request can span multiple unaligned ranges. A writable backend supplies
 * both write and flush. Flush returns nonzero only on durable completion.
 * Callbacks may not retain guest pointers or reenter the transport.
 */
typedef struct SkrVirtioBlockIo {
    void *context;
    size_t (*read)(void *context, uint64_t offset, uint8_t *bytes, size_t size);
    size_t (*write)(void *context, uint64_t offset, const uint8_t *bytes, size_t size);
    int (*flush)(void *context);
} SkrVirtioBlockIo;

typedef struct SkrVirtioBlock {
    const uint8_t *image;
    uint64_t size;
    SkrVirtioBlockIo io;
} SkrVirtioBlock;

/* Borrow immutable caller-owned backing bytes containing whole sectors. */
int skr_virtio_block_init(SkrVirtioBlock *device, const uint8_t *image, size_t size);
int skr_virtio_block_init_io(SkrVirtioBlock *device, SkrVirtioBlockIo io, uint64_t size);
uint64_t skr_virtio_block_capacity(const SkrVirtioBlock *device);
uint64_t skr_virtio_block_features(const SkrVirtioBlock *device);

/*
 * Modern VirtIO Block request handler for skr_virtio_split_service.
 * The transport must offer the block features and capacity reported above.
 * Direct calls use write-through semantics. On failed reads, used_length
 * reports only the initialized prefix if untouched data precedes status.
 */
SkrVirtioSplitDisposition skr_virtio_block_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length);

/* Transport adapter for negotiated write-back caching (VIRTIO_BLK_F_FLUSH). */
SkrVirtioSplitDisposition skr_virtio_block_request_writeback(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length);

#ifdef __cplusplus
}
#endif

#endif
