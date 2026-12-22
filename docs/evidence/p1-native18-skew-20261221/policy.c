/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host metadata controls only. Never invoke generated code here. */
#include "x64_native_fixed_cache_dense.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef NDEBUG
#error assertions are required
#endif
int main(void)
{
    const size_t n = SKR_X64_FIXED_CACHE_SLOTS;
    const size_t end = SKR_X64_DENSE_TOTAL_BYTES;
    const size_t bytes = SKR_NATIVE_CODE_BARE_METAL_BYTES;
    assert(end <= bytes);
    uint8_t *raw = aligned_alloc(4096, bytes);
    assert(raw);
    memset(raw, 0x5a, bytes);
    skr_x64_dense_reset(raw);
    for (size_t i = 0; i < bytes; ++i)
        assert(raw[i] == ((i < SKR_X64_DENSE_METADATA_OFFSET || i >= end) ? 0x5a : 0));
    SkrX64FixedCacheEntry *e = skr_x64_dense_entries(raw);
#ifdef SKR_X64_FIXED_CACHE_SKEW_REVERSE
    SkrX64FixedCacheVictim *v = skr_x64_dense_victims(raw);
#else
    uint8_t *v = skr_x64_dense_victims(raw);
#endif
    const uint64_t pc = UINT64_C(0x50000000);
    const uint8_t a[] = {0xeb,0}, b[] = {0xeb,1}, c[] = {0xeb,2};
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_DIRECT_BRANCH,
                                   .bytes_consumed = 2, .instruction_count = 1};
    int hit;
#define SELECT(data) skr_x64_fixed_cache_select(e,v,pc,data,2,1,1,&hit)
    SkrX64FixedCacheEntry *first = SELECT(a);
    assert(!hit);
    skr_x64_fixed_cache_publish(first,pc,a,2,1,1,&lift,4);
    skr_x64_fixed_cache_touch(e,v,first);
    SkrX64FixedCacheEntry *second = SELECT(b);
    assert(!hit && second != first);
    skr_x64_fixed_cache_publish(second,pc,b,2,1,1,&lift,4);
    skr_x64_fixed_cache_touch(e,v,second);
    assert(SELECT(c) == first && !hit);
    assert(SELECT(a) == first && hit);
    skr_x64_fixed_cache_touch(e,v,first);
    assert(SELECT(c) == second && !hit);
    second->code_size = 0;
    assert(SELECT(c) == second && !hit);
    first->code_size = 0;
    assert(SELECT(c) == first && !hit);
#ifdef SKR_X64_FIXED_CACHE_SKEW_REVERSE
    assert(first == e+418 && second == e+768+512);
    assert(skr_x64_fixed_cache_skew(pc+1040,0) == 418);
    assert(skr_x64_fixed_cache_skew(pc+1040,1) == 768+256);
    /* Sparse, descending timestamps across all slots; global rank, not
     * independent clock reset per bank. Force one actual wrap guard. */
    for (size_t i = 0; i < n; ++i) {
        e[i].pc = pc+i;
        e[i].code_size = 4;
        v->last[i] = UINT64_MAX - i*UINT64_C(65537);
    }
    v->clock = UINT64_MAX;
    skr_x64_fixed_cache_touch(e,v,e+n-1);
    assert(v->clock == n+1 && v->last[n-1] == n+1);
    for (size_t i = 0; i < n-1; ++i) {
        assert(v->last[i] == n-i);
        assert(e[i].pc == pc+i && e[i].code_size == 4);
    }
    /* A failed publication can leave stale age on an invalid slot. */
    e[42].code_size = 0;
    v->clock = UINT64_MAX;
    skr_x64_fixed_cache_touch(e,v,e+999);
    assert(v->last[42] == 0 && v->clock == n && v->last[999] == n);
    assert(v->last[41] > v->last[43] && v->last[n-1] > v->last[0]);
    assert(v->last[999] > v->last[n-1]);
#endif
    for (size_t i = end; i < bytes; ++i) assert(raw[i] == 0x5a);
    printf("{\"slots\":%zu,\"slot_bytes\":%u,\"entries_bytes\":%u,\"replacement_bytes\":%u,"
           "\"arena_used\":%zu,\"arena_free\":%zu}\n", n, SKR_X64_FIXED_CACHE_SLOT_BYTES,
           SKR_X64_DENSE_METADATA_BYTES, (unsigned)(end - SKR_X64_DENSE_VICTIM_OFFSET),
           end,bytes-end);
    free(raw);
    return 0;
}
