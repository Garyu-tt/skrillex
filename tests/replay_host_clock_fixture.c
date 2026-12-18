/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only POSIX boundary: no guest registers or device results are seeded. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned reads, waits;
static uint64_t elapsed, requested;
static int is_mode(const char *expected) {
    const char *mode = getenv("REPLAY_HOST_CLOCK_MODE");
    return mode && !strcmp(mode, expected);
}
int replay_host_clock_test_gettime(clockid_t clock, struct timespec *value) {
    assert(clock == CLOCK_MONOTONIC); ++reads;
    if (is_mode("read-fail")) { errno = EIO; return -1; }
    value->tv_sec = (time_t)(100 + elapsed / 1000000000);
    value->tv_nsec = (long)(elapsed % 1000000000);
    if (is_mode("backward") && reads > 1) value->tv_sec = 99;
    if (is_mode("negative")) value->tv_sec = -1;
    if (is_mode("bad-nsec")) value->tv_nsec = 1000000000;
    if (is_mode("overflow")) value->tv_sec = (time_t)(UINT64_MAX / 1000000000 + 1);
    return 0;
}
int replay_host_clock_test_nanosleep(const struct timespec *duration,
                                   struct timespec *remaining) {
    (void)remaining;
    assert(!duration->tv_sec && duration->tv_nsec > 0 && duration->tv_nsec <= 10000000);
    ++waits;
    if (is_mode("wait-fail")) { errno = EIO; return -1; }
    requested += (uint64_t)duration->tv_nsec;
    elapsed += (uint64_t)duration->tv_nsec / (is_mode("interrupted") ? 2 : 1);
    if (is_mode("interrupted")) { errno = EINTR; return -1; }
    return 0;
}
__attribute__((destructor)) static void report(void) {
    fprintf(stderr, "host-clock-fixture reads=%u waits=%u requested=%" PRIu64 "\n", reads, waits, requested);
}
