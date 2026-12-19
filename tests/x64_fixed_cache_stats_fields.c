/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone regression, preserving the original sealed qualification inputs.
 * cc -Iinclude -std=c11 -Wall -Wextra -Werror -Wpedantic
 *    -DSKR_DIAGNOSTIC_FIXED_CACHE tests/x64_fixed_cache_stats_fields.c -o fields
 * Run ./fields; or cross-compile statically and run with qemu-aarch64.
 */
#include "../tools/linux/replay_stats.h"
#include <stdio.h>
#include <stdlib.h>

#ifndef SKR_DIAGNOSTIC_FIXED_CACHE
#error This test requires opt-in diagnostics
#endif

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "FAIL at line %d: %s\n", __LINE__, #condition); \
    exit(1); \
} } while (0)

static void check_fields(const SkrX64FixedCacheStats *actual,
                         const SkrX64FixedCacheStats *expected)
{
#define MATCH(name) CHECK(actual->name == expected->name);
    SKR_X64_FIXED_STATS_FIELDS(MATCH)
#undef MATCH
    CHECK(actual->overflow == expected->overflow);
}

int main(void)
{
    unsigned cases = 0;
#define CHECK_FIELD(name) do { \
    ReplayStatistics total = {0}; \
    SkrX64RunResult part = {0}; \
    SkrX64FixedCacheStats expected = {0}; \
    total.fixed_cache.name = UINT64_MAX - 2; \
    part.fixed_cache.name = 2; \
    expected.name = UINT64_MAX; \
    replay_stats_accumulate(&total, &part); \
    check_fields(&total.fixed_cache, &expected); \
    CHECK(!total.overflow); \
    replay_stats_accumulate(&total, &part); \
    expected.overflow = 1; \
    check_fields(&total.fixed_cache, &expected); \
    CHECK(!total.overflow); \
    part.fixed_cache.name = 0; \
    replay_stats_accumulate(&total, &part); \
    check_fields(&total.fixed_cache, &expected); \
    CHECK(total.results == 3 && !total.native_blocks && !total.cache_hits); \
    ++cases; \
} while (0);
    SKR_X64_FIXED_STATS_FIELDS(CHECK_FIELD)
#undef CHECK_FIELD

    /* An overflow in the old counter group cannot contaminate diagnostics. */
    ReplayStatistics total = {0};
    SkrX64RunResult part = {0};
    SkrX64FixedCacheStats expected = {0};
    total.results = UINT64_MAX;
    part.fixed_cache.lookups = expected.lookups = 1;
    replay_stats_accumulate(&total, &part);
    CHECK(total.overflow);
    check_fields(&total.fixed_cache, &expected);
    CHECK(cases == 25);
    printf("Fixed-cache field isolation: %u fields and old-counter overflow PASS\n", cases);
    return 0;
}
