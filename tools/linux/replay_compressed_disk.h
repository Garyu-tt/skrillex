/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_COMPRESSED_DISK_H
#define SKRILLEX_REPLAY_COMPRESSED_DISK_H

#include <stddef.h>
#include <stdint.h>

#define REPLAY_COMPRESSED_CHUNK 65536u
#define REPLAY_COMPRESSED_MAX_IMAGE (UINT64_C(8) * 1024 * 1024 * 1024)
#define REPLAY_COW_MAX_BYTES (UINT64_C(1024) * 1024 * 1024)

typedef struct ReplayCompressedDisk ReplayCompressedDisk;
typedef struct ReplayCompressedDiskInfo {
    uint64_t logical_bytes, compressed_bytes, overlay_bytes, overlay_limit;
    uint64_t dirty_chunks, slot_count, generation;
    size_t memory_bytes;
    uint8_t original_sha256[32], base_header_sha256[32];
} ReplayCompressedDiskInfo;

/* Host-only immutable base plus optional independent bounded COW file.
 * A COW limit includes headers, both map snapshots and data slots. It is an
 * explicit whole-MiB value. Existing files are never resized or initialized.
 * The returned primary fd is borrowed (COW if writable, otherwise the base).
 * Callbacks follow SkrVirtioBlockIo's initialized/committed-prefix contract.
 * close releases ownership; its caller must flush writable media first. */
ReplayCompressedDisk *replay_compressed_disk_open(const char *base,
    const char *cow, uint64_t limit, uint64_t *logical_size, int *primary_fd);
size_t replay_compressed_disk_read(ReplayCompressedDisk *disk, uint64_t offset,
                                   uint8_t *bytes, size_t size);
size_t replay_compressed_disk_write(ReplayCompressedDisk *disk, uint64_t offset,
                                    const uint8_t *bytes, size_t size);
int replay_compressed_disk_flush(ReplayCompressedDisk *disk);
int replay_compressed_disk_close(ReplayCompressedDisk *disk);
void replay_compressed_disk_info(const ReplayCompressedDisk *disk,
                                 ReplayCompressedDiskInfo *info);

#endif
