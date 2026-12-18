/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_REPLAY_DISK_H
#define SKRILLEX_LINUX_REPLAY_DISK_H

#include "skrillex/virtio_mmio.h"
#include "skrillex/x64_pic8259.h"
#include "replay_compressed_disk.h"

#define REPLAY_DISK_BASE UINT64_C(0xf0000000)
#define REPLAY_DISK_IRQ 5u
#define REPLAY_DISK_CMDLINE " virtio_mmio.device=512@0xf0000000:5"
#define REPLAY_MEDIA_BASE UINT64_C(0xf0001000)
#define REPLAY_MEDIA_IRQ 6u
#define REPLAY_MEDIA_CMDLINE " virtio_mmio.device=512@0xf0001000:6"

typedef struct ReplayDisk {
    SkrVirtioBlock block;
    SkrVirtioMmio transport;
    SkrX64Pic8259 *pic;
    unsigned irq;
    int fd;
    int writable;
    uint64_t read_bytes, written_bytes, flushes;
    ReplayCompressedDisk *compressed;
} ReplayDisk;

/*
 * Zero-initialize and keep alive for the lifetime of the machine. The image
 * must already exist, be a regular file of whole sectors, and be dedicated
 * to this VM. writable=0 is read-only. Returns nonzero on success.
 */
int replay_disk_attach(ReplayDisk *disk, SkrMachine *machine, SkrX64Pic8259 *pic,
                       const char *path, int writable);

/* Available in hosted native-Zstd builds. The base is immutable; an optional
 * separate COW path and explicit total file cap enable guest writes. */
int replay_disk_attach_compressed(ReplayDisk *disk, SkrMachine *machine,
    SkrX64Pic8259 *pic, const char *base, const char *cow, uint64_t cow_limit);

/* Second block device for immutable media. Always opened read-only. */
int replay_media_attach(ReplayDisk *media, SkrMachine *machine,
                        SkrX64Pic8259 *pic, const char *path);

/* After the last guest access, sync writable media and close. Also safe
 * for an unattached disk. Returns zero on a sync or close failure. */
int replay_disk_close(ReplayDisk *disk);

#endif
