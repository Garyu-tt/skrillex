/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the three added dense units through real replay aggregation. */
#include "../tools/linux/replay_stats.h"
#include <assert.h>
#include <stdio.h>
#ifndef SKR_DIAGNOSTIC_FIXED_CACHE
#error dense counter numeric control requires diagnostics
#endif
int main(void)
{
    ReplayStatistics total = {0};
    SkrX64RunResult part = {0};
    part.fixed_cache.emitter_calls = 3;
    part.fixed_cache.overflow_retries = 1;
    part.fixed_cache.overflow_executions = 2;
    replay_stats_accumulate(&total, &part);
    replay_stats_accumulate(&total, &part);
    assert(total.results == 2 && total.fixed_cache.emitter_calls == 6);
    assert(total.fixed_cache.overflow_retries == 2 && total.fixed_cache.overflow_executions == 4);
    assert(!total.fixed_cache.overflow && !total.overflow && !total.native_blocks && !total.cache_hits);
    for (unsigned field = 0; field < 3; ++field) {
        total = (ReplayStatistics){0}; part = (SkrX64RunResult){0};
        uint64_t *totals[] = {&total.fixed_cache.emitter_calls,
            &total.fixed_cache.overflow_retries, &total.fixed_cache.overflow_executions};
        uint64_t *parts[] = {&part.fixed_cache.emitter_calls,
            &part.fixed_cache.overflow_retries, &part.fixed_cache.overflow_executions};
        *totals[field] = UINT64_MAX - 1; *parts[field] = 1;
        replay_stats_accumulate(&total, &part);
        assert(*totals[field] == UINT64_MAX && !total.fixed_cache.overflow);
        replay_stats_accumulate(&total, &part);
        assert(*totals[field] == UINT64_MAX && total.fixed_cache.overflow && !total.overflow);
        *parts[field] = 0;
        replay_stats_accumulate(&total, &part);
        assert(*totals[field] == UINT64_MAX && total.fixed_cache.overflow);
        for (unsigned other = 0; other < 3; ++other)
            if (other != field) assert(!*totals[other]);
    }
    total = (ReplayStatistics){0}; part = (SkrX64RunResult){0};
    part.fixed_cache.overflow = 1;
    replay_stats_accumulate(&total, &part);
    assert(total.fixed_cache.overflow && !total.fixed_cache.emitter_calls && !total.overflow);
    puts("Dense statistics: 3 independent units, aggregate, UINT64 saturation and sticky overflow PASS");
    return 0;
}
