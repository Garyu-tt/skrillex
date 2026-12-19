/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent field inventory: do not derive this from the production macro.
 * Build with -DSKR_DIAGNOSTIC_FIXED_CACHE and -Iinclude, as for the numeric
 * control. This standalone test does not change frozen qualification inputs. */
#include "../tools/linux/replay_stats.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define FIELD(name) offsetof(SkrX64FixedCacheStats, name)
static const size_t fields[] = {
    FIELD(lookups), FIELD(hit_prefix), FIELD(hit_full), FIELD(misses),
    FIELD(miss_empty), FIELD(miss_pc), FIELD(miss_span), FIELD(miss_budget),
    FIELD(miss_system), FIELD(miss_bytes), FIELD(prefix_skip_key),
    FIELD(prefix_skip_tail), FIELD(prefix_probes), FIELD(prefix_matches),
    FIELD(prefix_short), FIELD(prefix_changed), FIELD(full_fetches),
    FIELD(full_fetch_short), FIELD(fetch_ad_commits), FIELD(fetch_ad_retries),
    FIELD(lift_attempts), FIELD(lift_failures), FIELD(emit_attempts),
    FIELD(emit_success), FIELD(emit_failures)
};
#undef FIELD

static uint64_t *field(SkrX64FixedCacheStats *stats, size_t index)
{
    return (uint64_t *)((unsigned char *)stats + fields[index]);
}

static void require(int condition, size_t selected, size_t observed, const char *phase)
{
    if (!condition) {
        fprintf(stderr, "field %zu observed %zu: %s\n", selected, observed, phase);
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    const size_t count = sizeof(fields) / sizeof(fields[0]);
    for (size_t i = 0; i < count; ++i) {
        ReplayStatistics total = {0};
        SkrX64RunResult part = {0};
        *field(&total.fixed_cache, i) = UINT64_MAX - 1;
        *field(&part.fixed_cache, i) = 1;
        for (size_t j = 0; j < count; ++j)
            if (j != i) *field(&part.fixed_cache, j) = j + 1;
        replay_stats_accumulate(&total, &part);
        require(!total.fixed_cache.overflow && !total.overflow, i, i, "exact boundary");
        for (size_t j = 0; j < count; ++j)
            require(*field(&total.fixed_cache, j) == (j == i ? UINT64_MAX : j + 1),
                    i, j, "first accumulation");
        replay_stats_accumulate(&total, &part);
        require(total.fixed_cache.overflow && !total.overflow, i, i, "isolated overflow");
        for (size_t j = 0; j < count; ++j)
            require(*field(&total.fixed_cache, j) == (j == i ? UINT64_MAX : 2 * (j + 1)),
                    i, j, "second accumulation");
        part = (SkrX64RunResult){0};
        replay_stats_accumulate(&total, &part);
        require(total.fixed_cache.overflow && !total.overflow && total.results == 3,
                i, i, "sticky overflow / result count");
        for (size_t j = 0; j < count; ++j)
            require(*field(&total.fixed_cache, j) == (j == i ? UINT64_MAX : 2 * (j + 1)),
                    i, j, "zero accumulation");
    }
    printf("Fixed-cache field isolation and saturation: %zu/%zu PASS\n", count, count);
    return EXIT_SUCCESS;
}
