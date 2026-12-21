/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Production selector controls and branch-connected AMD64 guest workloads.
 * The optional PC input is metadata only. No supplied PC is executed. */
#include "x64_native_fixed_cache_dense.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#ifdef NDEBUG
#error assertions required
#endif

#ifdef SKR_TEST_DENSE_EXECUTE
#ifndef __aarch64__
#error executable dense controls require AArch64
#endif
#define SKR_FIXED_CACHE_COLLISIONS_NO_MAIN 1
#include "x64_native_fixed_cache_collisions.c"
#endif

enum { WAYS = SKR_X64_FIXED_CACHE_WAYS, SETS = SKR_X64_FIXED_CACHE_SETS };
static SkrX64FixedCacheEntry entries[SKR_X64_FIXED_CACHE_SLOTS];
static uint8_t victims[SETS];
static const uint8_t code_bytes[] = {0xeb, 0};

static SkrX64FixedCacheEntry *select_pc(uint64_t pc, int *hit)
{
    return skr_x64_fixed_cache_select(entries, victims, pc, code_bytes,
        sizeof code_bytes, 64, 1, hit);
}

static void insert(SkrX64FixedCacheEntry *entry, uint64_t pc)
{
    const SkrX64LiftResult lift = {.bytes_consumed = 2, .instruction_count = 1,
        .end = SKR_X64_LIFT_DIRECT_BRANCH};
    skr_x64_fixed_cache_publish(entry, pc, code_bytes, sizeof code_bytes, 64, 1, &lift, 4);
    assert(entry->code_size == 4);
}

/* Exercise every recency permutation and every next touch. Compare with
 * the oldest remaining ID in the explicit order, independent of encoding. */
static void permutations(unsigned *order, unsigned n, unsigned mask, unsigned *checks)
{
    if (n < WAYS) {
        for (unsigned w = 0; w < WAYS; ++w) {
            if (mask & (1u << w)) continue;
            order[n] = w;
            permutations(order, n + 1, mask | (1u << w), checks);
        }
        return;
    }
    const uint64_t pc = UINT64_C(0xffff800000001234);
    const size_t set = skr_x64_fixed_cache_index(pc) % SETS;
    SkrX64FixedCacheEntry *base = entries + set * WAYS;
    for (unsigned w = 0; w < WAYS; ++w) insert(base + w, pc + w + 1);
    for (unsigned touch = 0; touch < WAYS; ++touch) {
        int hit;
        victims[set] = 0;
        for (unsigned i = 0; i < WAYS; ++i)
            skr_x64_fixed_cache_touch(entries, victims, base + order[i]);
        skr_x64_fixed_cache_touch(entries, victims, base + touch);
        unsigned oldest = order[0] == touch ? order[1] : order[0];
        assert(select_pc(pc, &hit) == base + oldest && !hit);
        /* An empty slot wins over the populated LRU. A valid version
         * elsewhere in the set must still win over the empty slot. */
        base[touch].code_size = 0;
        assert(select_pc(pc, &hit) == base + touch && !hit);
        insert(base + oldest, pc);
        assert(select_pc(pc, &hit) == base + oldest && hit);
        base[oldest].bytes[1] ^= 1;
        assert(select_pc(pc, &hit) == base + touch && !hit);
        insert(base + oldest, pc + oldest + 1);
        insert(base + touch, pc + touch + 1);
        ++*checks;
    }
}

static void replay(void)
{
    uint64_t pc;
    size_t misses = 0, count = 0;
    while (scanf("%" SCNx64, &pc) == 1) {
        int hit;
        SkrX64FixedCacheEntry *entry = select_pc(pc, &hit);
        if (!hit) {
            insert(entry, pc);
            ++misses;
        }
        skr_x64_fixed_cache_touch(entries, victims, entry);
        ++count;
    }
    assert(count && feof(stdin) && !ferror(stdin));
    printf("%zu %zu\n", count, misses);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--pcs")) {
        replay();
        return 0;
    }
    assert(argc == 1);
    unsigned order[WAYS], checks = 0;
    permutations(order, 0, 0, &checks);
    assert(checks == (WAYS == 4 ? 96u : 4u));
    printf("Dense ways=%u sets=%u permutation/touch controls=%u PASS\n",
        WAYS, SETS, checks);
#ifdef SKR_TEST_DENSE_EXECUTE
    (void)find_pc;
    /* A,B,C,D,E share a 768-set index. U,V,W share the other half
     * of the same 384-set index. All guest blocks are disjoint. */
    const uint64_t hot[] = {CODE_VA, CODE_VA + 1560, CODE_VA + 3120,
                           CODE_VA + 4680, CODE_VA + 6240};
    const uint64_t merged[] = {CODE_VA, CODE_VA + 1560, CODE_VA + 780,
                              CODE_VA + 2340, CODE_VA + 3900};
    for (unsigned i = 0; i < 5; ++i) {
        assert(skr_x64_fixed_cache_index(hot[i]) % 768 == 512);
        assert(skr_x64_fixed_cache_index(merged[i]) % 768 == (i < 2 ? 512u : 128u));
    }
    workload("three-hot", hot, 3, 64, WAYS == 4 ? 3 * 63 : 0);
    workload("four-hot", hot, 4, 64, WAYS == 4 ? 4 * 63 : 0);
    workload("five-hot", hot, 5, 64, 0);
    workload("merged-two-plus-three", merged, 5, 64, WAYS == 4 ? 0 : 2 * 63);
#endif
    return 0;
}
