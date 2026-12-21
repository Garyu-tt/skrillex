/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic metadata traces. Real prefix, select, publish and accumulator.
 * Fetch availability and A-bit staging are inputs. Guest bytes never execute. */
#include "x64_native_fixed_cache.h"
#include "replay_stats.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#ifdef NDEBUG
#error assertions required
#endif

enum { W = SKR_X64_FIXED_CACHE_WINDOW, WAYS = SKR_X64_FIXED_CACHE_WAYS };
static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
static uint8_t victim[SKR_X64_FIXED_CACHE_SETS];
static ReplayStatistics total;
static const uint64_t pc = 0x4123;

enum variant { CLEAN, NEED, OFFSET, LIMIT, OTHER, EARLY_CHANGED, EARLY_MATCH,
               EARLY_SHORT, BEYOND, DIFFERENT, FAIL_STAGE, SELF };
static void run(const char *label, size_t copied, size_t requested, int ad, enum variant v)
{
    assert(copied <= requested && requested <= W);
    const size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
    SkrX64FixedCacheEntry *base = slots + set * WAYS;
    memset(base, 0, sizeof(*base)*WAYS);
    victim[set] = 0;
    uint8_t bytes[W] = {0xff,0xc0,0x8b,0x0b};
    SkrX64LiftResult lift = {.end = SKR_X64_LIFT_MEMORY_BOUNDARY,
        .instruction_count = 1, .bytes_consumed = 2, .stop_offset = 2};
    const size_t limit = v == LIMIT ? 1 : 2;
    if (v == NEED) lift.needs_more = 1;
    if (v == OFFSET) lift.stop_offset = 1;
    if (v == OTHER) lift.end = SKR_X64_LIFT_INPUT_END;
    if (v == SELF) lift.end = SKR_X64_LIFT_DIRECT_BRANCH;
    if (v == EARLY_CHANGED || v == EARLY_MATCH || v == EARLY_SHORT) {
        SkrX64LiftResult old = lift;
        if (v == EARLY_SHORT) old.bytes_consumed = old.stop_offset = 12;
        skr_x64_fixed_cache_publish(base, pc, bytes, W, 2, 1, &old, 64);
        base->bytes[v == EARLY_CHANGED ? 3 : 32] ^= 1;
    }
    SkrX64FixedCacheEntry *last = base + WAYS-1;
    skr_x64_fixed_cache_publish(last, pc, bytes, copied, limit, 1, &lift, 64);
    if (v == BEYOND || v == DIFFERENT) bytes[v == BEYOND ? 17 : 3] ^= 1;

    SkrX64RunResult result = {0};
    SkrX64FixedCacheStats *s = &result.fixed_cache;
    SkrX64FixedCacheEntry *hit = NULL;
    size_t read = 0, width = 0;
    for (unsigned i = 0; i < WAYS; ++i) {
        size_t n = skr_x64_fixed_cache_prefix_size(base+i, pc, requested, limit, 1);
        if (!n) continue;
        read += n > copied ? copied : n;
        if (n <= copied && !memcmp(base[i].bytes, bytes, n)) {
            hit = base+i;
            width = n;
            s->hit_prefix++;
            break;
        }
    }
    if (!hit) {
        read += copied;
        int found = 0;
        hit = skr_x64_fixed_cache_select(slots, victim, pc, bytes, copied, limit, 1, &found);
        if (!found) {
            hit = NULL;
            s->misses++;
        } else {
            s->hit_full++;
#ifdef SKR_DIAGNOSTIC_MEMORY_CANDIDATES
            const size_t probe = skr_x64_memory_full_hit(s, slots, hit, pc, requested, limit, 1);
            if (probe && v != FAIL_STAGE)
                skr_x64_memory_staged(s, probe, copied, copied < requested, ad);
#endif
        }
    }
    if (hit && ad) {
        if (width && hit->lift.end == SKR_X64_LIFT_MEMORY_BOUNDARY && requested > width)
            read += copied;
        read += width && hit->lift.end != SKR_X64_LIFT_MEMORY_BOUNDARY ? width : copied;
    }
    assert(s->hit_prefix + s->hit_full + s->misses == 1);
    replay_stats_accumulate(&total, &result);
    printf("%s %zu %d %" PRIu64 " %" PRIu64 " %" PRIu64, label, read,
           hit ? (int)(hit-base) : -1, s->hit_prefix, s->hit_full, s->misses);
#ifdef SKR_DIAGNOSTIC_MEMORY_CANDIDATES
#define PRINT(name) printf(" %" PRIu64, s->name);
    SKR_X64_MEMORY_STATS_FIELDS(PRINT)
#undef PRINT
#endif
    puts("");
}

int main(void)
{
    run("warm", W, W, 0, CLEAN);
    run("restore", W, W, 1, CLEAN);
    run("short", 16, W, 0, CLEAN);
    run("exact", 17, 17, 1, CLEAN);
    run("exact_short", 17, W, 1, CLEAN);
    run("partial", 40, W, 0, CLEAN);
    run("needs", W, W, 0, NEED);
    run("offset", W, W, 0, OFFSET);
    run("limit", W, W, 0, LIMIT);
    run("other", W, W, 0, OTHER);
    run("early_changed", W, W, 0, EARLY_CHANGED);
    run("early_match", W, W, 0, EARLY_MATCH);
    run("early_short", 17, W, 0, EARLY_SHORT);
    run("beyond", W, W, 0, BEYOND);
    run("different", W, W, 0, DIFFERENT);
    run("fault", W, W, 0, FAIL_STAGE);
    run("self", W, W, 0, SELF);
    printf("size %zu\n", sizeof(SkrX64FixedCacheStats));
#ifdef SKR_DIAGNOSTIC_MEMORY_CANDIDATES
    const SkrX64FixedCacheStats *s = &total.fixed_cache;
    assert(!s->overflow && !s->memory_overflow);
    printf("total");
#define TOTAL(name) printf(" %" PRIu64, s->name);
    SKR_X64_MEMORY_STATS_FIELDS(TOTAL)
#undef TOTAL
    puts("");
#define SAT(name) do { \
    SkrX64FixedCacheStats full = {.name = UINT64_MAX}, part = {.name = 1}, out = {0}; \
    skr_x64_fixed_stats_accumulate(&full, &part); \
    assert(full.name == UINT64_MAX && full.memory_overflow && !full.overflow); \
    skr_x64_fixed_stats_accumulate(&out, &full); \
    assert(out.memory_overflow && !out.overflow); \
} while (0);
    SKR_X64_MEMORY_STATS_FIELDS(SAT)
#undef SAT
#endif
    return 0;
}
