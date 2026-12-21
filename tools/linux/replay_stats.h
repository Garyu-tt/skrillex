/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_STATS_H
#define SKR_LINUX_REPLAY_STATS_H

#include "skrillex/x64_run.h"
#include <stdint.h>

/* Adapter observations only. These counters never drive execution, guest time,
 * cache policy or a retry. Keep raw result sums even when a slice stops early. */
typedef struct ReplayStatistics {
    uint64_t results, native_blocks, cache_hits;
    uint64_t retired, calls, rip;
    SkrX64RunStatus status;
    unsigned overflow, final, accounting_fault;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    SkrX64FixedCacheStats fixed_cache;
#endif
} ReplayStatistics;

static inline void replay_stats_add(uint64_t *total, uint64_t value,
                                   unsigned *overflow) {
    if (value > UINT64_MAX - *total) {
        *total = UINT64_MAX;
        *overflow = 1;
    } else {
        *total += value;
    }
}

static inline void replay_stats_accumulate(ReplayStatistics *stats,
                                           const SkrX64RunResult *result) {
    _Static_assert(sizeof(size_t) <= sizeof(uint64_t), "result counter width");
    replay_stats_add(&stats->results, 1, &stats->overflow);
    replay_stats_add(&stats->native_blocks, (uint64_t)result->native_blocks,
                     &stats->overflow);
    replay_stats_add(&stats->cache_hits, (uint64_t)result->cache_hits,
                     &stats->overflow);
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    skr_x64_fixed_stats_accumulate(&stats->fixed_cache, &result->fixed_cache);
#endif
}

static inline void replay_stats_snapshot(ReplayStatistics *stats,
    uint64_t retired, uint64_t calls, uint64_t rip, SkrX64RunStatus status,
    unsigned final, unsigned accounting_fault) {
    stats->retired = retired;
    stats->calls = calls;
    stats->rip = rip;
    stats->status = status;
    stats->final = final;
    stats->accounting_fault = accounting_fault;
}

/* Convert a checked monotonic difference without signed subtraction or a
 * nanosecond multiplication that can wrap. Failure does not invent elapsed time. */
static inline int replay_stats_elapsed(uint64_t start_seconds, uint32_t start_ns,
    uint64_t end_seconds, uint32_t end_ns, uint64_t *elapsed_ns) {
    const uint64_t billion = UINT64_C(1000000000);
    if (start_ns >= billion || end_ns >= billion || end_seconds < start_seconds ||
        (end_seconds == start_seconds && end_ns < start_ns)) return 0;
    uint64_t seconds = end_seconds - start_seconds;
    uint64_t fraction;
    if (end_ns < start_ns) {
        --seconds;
        fraction = billion - start_ns + end_ns;
    } else {
        fraction = end_ns - start_ns;
    }
    if (seconds > (UINT64_MAX - fraction) / billion) return 0;
    *elapsed_ns = seconds * billion + fraction;
    return 1;
}

#endif
