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
    /* Exercise every public counter independently of the production field macro.
     * One saturated field must not suppress accumulation of the remaining fields. */
    total = (ReplayStatistics){0};
    part = (SkrX64RunResult){0};
    part.fixed_cache.lookups = 1;
    part.fixed_cache.hit_prefix = 2;
    part.fixed_cache.hit_full = 3;
    part.fixed_cache.misses = 4;
    part.fixed_cache.miss_empty = 5;
    part.fixed_cache.miss_pc = 6;
    part.fixed_cache.miss_span = 7;
    part.fixed_cache.miss_budget = 8;
    part.fixed_cache.miss_system = 9;
    part.fixed_cache.miss_bytes = 10;
    part.fixed_cache.prefix_skip_key = 11;
    part.fixed_cache.prefix_skip_tail = 12;
    part.fixed_cache.prefix_probes = 13;
    part.fixed_cache.prefix_matches = 14;
    part.fixed_cache.prefix_short = 15;
    part.fixed_cache.prefix_changed = 16;
    part.fixed_cache.full_fetches = 17;
    part.fixed_cache.full_fetch_short = 18;
    part.fixed_cache.fetch_ad_commits = 19;
    part.fixed_cache.fetch_ad_retries = 20;
    part.fixed_cache.lift_attempts = 21;
    part.fixed_cache.lift_failures = 22;
    part.fixed_cache.emit_attempts = 23;
    part.fixed_cache.emit_success = 24;
    part.fixed_cache.emit_failures = 25;
    total.fixed_cache.prefix_short = UINT64_MAX - 1;
    replay_stats_accumulate(&total, &part);
    replay_stats_accumulate(&total, &part);
    assert(total.fixed_cache.lookups == 2);
    assert(total.fixed_cache.hit_prefix == 4);
    assert(total.fixed_cache.hit_full == 6);
    assert(total.fixed_cache.misses == 8);
    assert(total.fixed_cache.miss_empty == 10);
    assert(total.fixed_cache.miss_pc == 12);
    assert(total.fixed_cache.miss_span == 14);
    assert(total.fixed_cache.miss_budget == 16);
    assert(total.fixed_cache.miss_system == 18);
    assert(total.fixed_cache.miss_bytes == 20);
    assert(total.fixed_cache.prefix_skip_key == 22);
    assert(total.fixed_cache.prefix_skip_tail == 24);
    assert(total.fixed_cache.prefix_probes == 26);
    assert(total.fixed_cache.prefix_matches == 28);
    assert(total.fixed_cache.prefix_short == UINT64_MAX);
    assert(total.fixed_cache.prefix_changed == 32);
    assert(total.fixed_cache.full_fetches == 34);
    assert(total.fixed_cache.full_fetch_short == 36);
    assert(total.fixed_cache.fetch_ad_commits == 38);
    assert(total.fixed_cache.fetch_ad_retries == 40);
    assert(total.fixed_cache.lift_attempts == 42);
    assert(total.fixed_cache.lift_failures == 44);
    assert(total.fixed_cache.emit_attempts == 46);
    assert(total.fixed_cache.emit_success == 48);
    assert(total.fixed_cache.emit_failures == 50);
    assert(total.fixed_cache.overflow && !total.overflow && total.results == 2);
    puts("Fixed-cache statistics: separate aggregate, exact UINT64 boundary and sticky overflow PASS");
    return 0;
}
