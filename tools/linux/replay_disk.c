/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _FILE_OFFSET_BITS 64
#include "replay_disk.h"
#include "replay_disk_file.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/vfs.h>
#include <sys/stat.h>
#include <unistd.h>

static void set_irq(void *context, unsigned level) {
    ReplayDisk *disk = context;
    (void)skr_x64_pic8259_set_irq(disk->pic, disk->irq, level);
}

static size_t read_bytes(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    ReplayDisk *disk = context;
#ifdef SKR_REPLAY_KERNEL_ZSTD
    if (disk->compressed) {
        size_t done = replay_compressed_disk_read(disk->compressed, offset, bytes, size);
        disk->read_bytes += done;
        return done;
    }
#endif
    size_t done = 0;
    while (done < size) {
        ssize_t n = pread(disk->fd, bytes + done, size - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    disk->read_bytes += done;
    return done;
}

static size_t write_bytes(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    ReplayDisk *disk = context;
#ifdef SKR_REPLAY_KERNEL_ZSTD
    if (disk->compressed) {
        size_t done = replay_compressed_disk_write(disk->compressed, offset, bytes, size);
        disk->written_bytes += done;
        return done;
    }
#endif
    struct stat st;
    if (fstat(disk->fd, &st) || (uint64_t)st.st_size != disk->block.size) return 0;
    size_t done = 0;
    while (done < size) {
        ssize_t n = pwrite(disk->fd, bytes + done, size - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    disk->written_bytes += done;
    return done;
}

static int flush(void *context) {
    ReplayDisk *disk = context;
#ifdef SKR_REPLAY_KERNEL_ZSTD
    if (disk->compressed) {
        if (!replay_compressed_disk_flush(disk->compressed)) return 0;
        ++disk->flushes;
        return 1;
    }
#endif
    while (fdatasync(disk->fd)) {
        if (errno != EINTR) return 0;
    }
    ++disk->flushes;
    return 1;
}

static int attach_opened(ReplayDisk *disk, SkrMachine *machine, SkrX64Pic8259 *pic,
    int fd, uint64_t size, int writable, ReplayCompressedDisk *compressed,
    uint64_t base, unsigned irq) {
    *disk = (ReplayDisk){.fd = fd, .writable = writable, .pic = pic, .irq = irq,
                         .compressed = compressed};
    SkrVirtioBlockIo io = {
        .context = disk, .read = read_bytes,
        .write = writable ? write_bytes : NULL, .flush = writable ? flush : NULL
    };
    if (!skr_virtio_block_init_io(&disk->block, io, size) ||
        skr_virtio_mmio_map(&disk->transport, machine, base, &disk->block)
            != SKR_MACHINE_OK) {
#ifdef SKR_REPLAY_KERNEL_ZSTD
        if (compressed) replay_compressed_disk_close(compressed);
        else
#endif
            close(fd);
        *disk = (ReplayDisk){0};
        errno = EINVAL;
        return 0;
    }
    skr_virtio_mmio_connect_irq(&disk->transport, set_irq, disk);
    return 1;
}

static int attach(ReplayDisk *disk, SkrMachine *machine, SkrX64Pic8259 *pic,
                  const char *path, int writable, uint64_t base, unsigned irq) {
    if (!disk || disk->pic || !machine || !pic || !path || !*path ||
        (writable != 0 && writable != 1)) { errno = EINVAL; return 0; }
    uint64_t size;
    int fd = replay_disk_file_open(path, writable, SKR_VIRTIO_BLOCK_SECTOR_SIZE, &size);
    if (fd < 0) return 0;
    return attach_opened(disk, machine, pic, fd, size, writable, NULL, base, irq);
}

#ifdef SKR_REPLAY_KERNEL_ZSTD
int replay_disk_attach_compressed(ReplayDisk *disk, SkrMachine *machine,
    SkrX64Pic8259 *pic, const char *base, const char *cow, uint64_t cow_limit) {
    if (!disk || disk->pic || !machine || !pic) { errno = EINVAL; return 0; }
    uint64_t size;
    int fd;
    ReplayCompressedDisk *compressed = replay_compressed_disk_open(base, cow, cow_limit, &size, &fd);
    if (!compressed) return 0;
    return attach_opened(disk, machine, pic, fd, size, cow != NULL, compressed,
                         REPLAY_DISK_BASE, REPLAY_DISK_IRQ);
}
#endif

int replay_disk_attach(ReplayDisk *disk, SkrMachine *machine, SkrX64Pic8259 *pic,
                       const char *path, int writable) {
    return attach(disk, machine, pic, path, writable, REPLAY_DISK_BASE, REPLAY_DISK_IRQ);
}

int replay_media_attach(ReplayDisk *media, SkrMachine *machine,
                        SkrX64Pic8259 *pic, const char *path) {
    return attach(media, machine, pic, path, 0, REPLAY_MEDIA_BASE, REPLAY_MEDIA_IRQ);
}

int replay_disk_close(ReplayDisk *disk) {
    if (!disk || !disk->pic) return 1;
    int ok = !disk->writable || flush(disk);
#ifdef SKR_REPLAY_KERNEL_ZSTD
    if (disk->compressed) {
        if (!replay_compressed_disk_close(disk->compressed)) ok = 0;
        disk->compressed = NULL;
    } else
#endif
        if (close(disk->fd)) ok = 0;
    set_irq(disk, 0);
    disk->pic = NULL;
    disk->fd = -1;
    return ok;
}
