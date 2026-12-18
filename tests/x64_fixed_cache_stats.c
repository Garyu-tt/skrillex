/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_stats.h"
#include <assert.h>
#include <stdio.h>

#ifndef SKR_DIAGNOSTIC_FIXED_CACHE
#error This small numeric control requires the opt-in diagnostic configuration
#endif

int main(void)
{
    ReplayStatistics total = {0};
    SkrX64RunResult part = {0};
    part.fixed_cache.lookups = 2;
    part.fixed_cache.hit_prefix = 1;
    part.fixed_cache.misses = part.fixed_cache.miss_bytes = 1;
    part.fixed_cache.emit_attempts = part.fixed_cache.emit_success = 1;
    replay_stats_accumulate(&total, &part);
    replay_stats_accumulate(&total, &part);
    assert(total.results == 2 && total.fixed_cache.lookups == 4);
    assert(total.fixed_cache.hit_prefix == 2 && total.fixed_cache.miss_bytes == 2);
    assert(total.fixed_cache.emit_success == 2 && !total.fixed_cache.overflow);
    assert(!total.native_blocks && !total.cache_hits); /* independent units */

    uint64_t value = UINT64_MAX - 1;
    unsigned overflow = 0;
    skr_x64_fixed_stats_add(&value, 1, &overflow);
    assert(value == UINT64_MAX && !overflow);
    skr_x64_fixed_stats_add(&value, 1, &overflow);
    assert(value == UINT64_MAX && overflow);
    skr_x64_fixed_stats_add(&value, 0, &overflow);
    assert(value == UINT64_MAX && overflow);
    total.fixed_cache.lookups = UINT64_MAX - 1;
    replay_stats_accumulate(&total, &part);
    assert(total.fixed_cache.lookups == UINT64_MAX && total.fixed_cache.overflow);
    assert(!total.overflow); /* diagnostic overflow is reported separately */
    total = (ReplayStatistics){0};
    part = (SkrX64RunResult){0}; part.fixed_cache.overflow = 1;
    replay_stats_accumulate(&total, &part);
    assert(total.fixed_cache.overflow && !total.fixed_cache.lookups);
    puts("Fixed-cache statistics: separate aggregate, exact UINT64 boundary and sticky overflow PASS");
    return 0;
}
