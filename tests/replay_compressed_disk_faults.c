/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent qualification only: linker wrappers, no production hooks. */
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <unistd.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

static unsigned operation;
static int target_fd = -1;
static uint64_t lower, upper, remaining;
static unsigned interrupts, calls;

void review_fault_set(unsigned op, int fd, uint64_t lo, uint64_t hi,
                      uint64_t prefix, unsigned interrupt_count) {
    operation = op; target_fd = fd; lower = lo; upper = hi;
    remaining = prefix; interrupts = interrupt_count; calls = 0;
}
void review_fault_clear(void) { operation = 0; target_fd = -1; }
unsigned review_fault_calls(void) { return calls; }

static int selected(unsigned op, int fd, uint64_t offset) {
    return operation == op && target_fd == fd && offset >= lower && offset < upper;
}
static int admit(size_t *size) {
    ++calls;
    if (interrupts) { --interrupts; errno = EINTR; return 0; }
    if (!remaining) { errno = EIO; return 0; }
    if (*size > remaining) *size = (size_t)remaining;
    return 1;
}
extern ssize_t __real_pread64(int, void *, size_t, off64_t);
extern ssize_t __real_pwrite64(int, const void *, size_t, off64_t);
extern int __real_fdatasync(int);
ssize_t __wrap_pread64(int fd, void *bytes, size_t size, off64_t offset) {
    int hit = selected(1, fd, (uint64_t)offset);
    if (hit && !admit(&size)) return -1;
    ssize_t n = __real_pread64(fd, bytes, size, offset);
    if (hit && n > 0) remaining -= (uint64_t)n;
    return n;
}
ssize_t __wrap_pwrite64(int fd, const void *bytes, size_t size, off64_t offset) {
    int hit = selected(2, fd, (uint64_t)offset);
    if (hit && !admit(&size)) return -1;
    ssize_t n = __real_pwrite64(fd, bytes, size, offset);
    if (hit && n > 0) remaining -= (uint64_t)n;
    return n;
}
int __wrap_fdatasync(int fd) {
    if (selected(3, fd, 0)) {
        ++calls;
        if (interrupts) { --interrupts; errno = EINTR; return -1; }
        if (!remaining) { errno = EIO; return -1; }
        --remaining;
    }
    return __real_fdatasync(fd);
}
/* Independent decoder metadata control, to establish malformed fixture intent. */
int review_frame_metadata(const void *bytes, size_t size, uint64_t out[5]) {
    ZSTD_frameHeader header;
    size_t result = ZSTD_getFrameHeader(&header, bytes, size);
    if (result) return 0;
    out[0] = header.frameContentSize; out[1] = header.windowSize;
    out[2] = header.dictID; out[3] = header.frameType; out[4] = header.headerSize;
    return 1;
}
