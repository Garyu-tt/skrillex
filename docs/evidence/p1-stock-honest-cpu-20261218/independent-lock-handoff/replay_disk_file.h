/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_DISK_FILE_H
#define SKRILLEX_REPLAY_DISK_FILE_H

#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

/* Preserve the RAW backend's regular-file and kernel-control-filesystem gate.
 * O_PATH pins an inode without invoking a device's open method. */
static inline int replay_disk_file_safe(int fd, struct stat *st) {
    struct statfs fs;
    if (fstat(fd, st) || !S_ISREG(st->st_mode) || fstatfs(fd, &fs) ||
        fs.f_type == SYSFS_MAGIC || fs.f_type == PROC_SUPER_MAGIC ||
        fs.f_type == DEBUGFS_MAGIC || fs.f_type == TRACEFS_MAGIC ||
        fs.f_type == EFIVARFS_MAGIC || fs.f_type == SECURITYFS_MAGIC ||
        fs.f_type == CGROUP_SUPER_MAGIC || fs.f_type == CGROUP2_SUPER_MAGIC) {
        errno = EINVAL;
        return 0;
    }
    return 1;
}

static inline int replay_disk_file_open(const char *path, int writable,
                                        unsigned alignment, uint64_t *size) {
    int pin = open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (pin < 0) return -1;
    struct stat pinned;
    if (!replay_disk_file_safe(pin, &pinned)) {
        close(pin);
        errno = EINVAL;
        return -1;
    }
    char proc_path[64];
    snprintf(proc_path, sizeof proc_path, "/proc/self/fd/%d", pin);
    int fd = open(proc_path, (writable ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    int err = errno;
    close(pin);
    if (fd < 0) { errno = err; return -1; }
    struct stat st;
    if (flock(fd, (writable ? LOCK_EX : LOCK_SH) | LOCK_NB) || fstat(fd, &st)) {
        err = errno;
    } else if (!S_ISREG(st.st_mode) || st.st_dev != pinned.st_dev ||
               st.st_ino != pinned.st_ino || st.st_size <= 0 || !alignment ||
               (uint64_t)st.st_size % alignment) {
        err = EINVAL;
    } else {
        *size = (uint64_t)st.st_size;
        return fd;
    }
    close(fd);
    errno = err;
    return -1;
}

static inline int replay_disk_file_create(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (replay_disk_file_safe(fd, &st) && !flock(fd, LOCK_EX | LOCK_NB)) return fd;
    int err = errno;
    close(fd);
    errno = err;
    return -1;
}

#endif
