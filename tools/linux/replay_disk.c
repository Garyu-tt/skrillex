/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _FILE_OFFSET_BITS 64
#include "replay_disk.h"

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
    while (fdatasync(disk->fd)) {
        if (errno != EINTR) return 0;
    }
    ++disk->flushes;
    return 1;
}

/* Pin the inode before opening for I/O. O_PATH never invokes a device's
 * open method, even if another process races a path replacement. */
static int open_image(const char *path, int writable, uint64_t *size) {
    int pin = open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (pin < 0) return -1;
    struct stat pinned;
    struct statfs fs;
    /* Kernel control files can also report S_IFREG. */
    if (fstat(pin, &pinned) || !S_ISREG(pinned.st_mode) || fstatfs(pin, &fs) ||
        fs.f_type == SYSFS_MAGIC || fs.f_type == PROC_SUPER_MAGIC ||
        fs.f_type == DEBUGFS_MAGIC || fs.f_type == TRACEFS_MAGIC ||
        fs.f_type == EFIVARFS_MAGIC || fs.f_type == SECURITYFS_MAGIC ||
        fs.f_type == CGROUP_SUPER_MAGIC || fs.f_type == CGROUP2_SUPER_MAGIC) {
        close(pin);
        errno = EINVAL;
        return -1;
    }
    char proc_path[64];
    snprintf(proc_path, sizeof proc_path, "/proc/self/fd/%d", pin);
    int fd = open(proc_path, (writable ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    int err = errno;
    close(pin);
    if (fd < 0) {
        errno = err;
        return -1;
    }
    struct stat st;
    if (flock(fd, (writable ? LOCK_EX : LOCK_SH) | LOCK_NB) || fstat(fd, &st)) {
        err = errno;
    } else if (!S_ISREG(st.st_mode) || st.st_dev != pinned.st_dev ||
               st.st_ino != pinned.st_ino || st.st_size <= 0 ||
               st.st_size % SKR_VIRTIO_BLOCK_SECTOR_SIZE) {
        err = EINVAL;
    } else {
        *size = (uint64_t)st.st_size;
        return fd;
    }
    close(fd);
    errno = err;
    return -1;
}

static int attach(ReplayDisk *disk, SkrMachine *machine, SkrX64Pic8259 *pic,
                  const char *path, int writable, uint64_t base, unsigned irq) {
    if (!disk || disk->pic || !machine || !pic || !path || !*path ||
        (writable != 0 && writable != 1)) {
        errno = EINVAL;
        return 0;
    }
    uint64_t size;
    int fd = open_image(path, writable, &size);
    if (fd < 0) return 0;
    *disk = (ReplayDisk){.fd = fd, .writable = writable, .pic = pic, .irq = irq};
    SkrVirtioBlockIo io = {
        .context = disk, .read = read_bytes,
        .write = writable ? write_bytes : NULL, .flush = writable ? flush : NULL
    };
    if (!skr_virtio_block_init_io(&disk->block, io, size) ||
        skr_virtio_mmio_map(&disk->transport, machine, base, &disk->block)
            != SKR_MACHINE_OK) {
        close(fd);
        *disk = (ReplayDisk){0};
        errno = EINVAL;
        return 0;
    }
    skr_virtio_mmio_connect_irq(&disk->transport, set_irq, disk);
    return 1;
}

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
    if (close(disk->fd)) ok = 0;
    set_irq(disk, 0);
    disk->pic = NULL;
    disk->fd = -1;
    return ok;
}
