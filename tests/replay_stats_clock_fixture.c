/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only clock substitution. It neither runs a guest nor supplies counters. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned calls;
int replay_stats_test_clock_gettime(clockid_t clock_id, struct timespec *value) {
    assert(clock_id == CLOCK_MONOTONIC);
    ++calls;
    const char *mode = getenv("REPLAY_STATS_CLOCK_MODE");
    if (mode && (!strcmp(mode, "start-fail") ||
                 (!strcmp(mode, "report-fail") && calls > 1))) {
        errno = EIO; return -1;
    }
    uint64_t ns = UINT64_C(900000000) + (uint64_t)(calls - 1) * 100000000;
    value->tv_sec = (time_t)(100 + ns / 1000000000);
    value->tv_nsec = (long)(ns % 1000000000);
    if (mode && !strcmp(mode, "backward") && calls > 1) value->tv_sec = 99;
    return 0;
}
__attribute__((destructor)) static void report_calls(void) {
    fprintf(stderr, "stats-clock-fixture calls=%u\n", calls);
}
