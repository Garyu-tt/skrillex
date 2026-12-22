/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The include is the pinned diagnostics fixture up to (excluding) main.
 * It supplies the real MMU, reference comparisons and emitter wrappers. */
#include "diagnostics.inc"
#include "x64_native_fixed_cache_arena.c"

#if !defined(__aarch64__) || !defined(SKR_DIAGNOSTIC_FIXED_CACHE) || defined(NDEBUG)
#error use the AArch64 dense diagnostic profile with assertions
#endif
enum { ROUNDS = 32 };
typedef struct Input { unsigned offset, variant; } Input;

static void sequence(const char *name, const Input *cases, size_t n, int full)
{
    Pair pair;
    init_pair(&pair);
    size_t before = emitter_calls, first_sync = count;
    uint64_t fetch_bytes = 0, hits = 0;
    SkrX64FixedCacheStats sum = {0};
    for (unsigned r = 0; r < ROUNDS; ++r) {
        for (size_t j = 0; j < n; ++j) {
            unsigned off = cases[j].offset, b = cases[j].variant;
            /* Either MOV EAX/ECX,[RBX] or INC EAX/ECX followed by HLT.
             * The second ending is ineligible for a prefix hit. */
            uint8_t op[3] = {full ? 0xff : 0x8b,
                             full ? (uint8_t)(0xc0 + b) : (uint8_t)(3 + 8*b), 0xf4};
            put_code(&pair,off/PAGE,off%PAGE,op,sizeof op);
            const size_t old_emits = emitter_calls;
            const SkrX64RunStatus status = run_pair(&pair,initial_state(CODE_VA+off),
                                                    full ? 2 : 1, 2 * PAGE);
            assert(status == (full ? SKR_X64_RUN_HALTED : SKR_X64_RUN_BUDGET_EXHAUSTED));
            assert(pair.state.registers[b] == (full ? (b ? 24u : 18u) : UINT64_C(0x5a5a5a5a)));
            assert(pair.result.native_blocks == 1 && pair.result.instructions == (full ? 2u : 1u));
            check_partitions(&pair.result);
            COUNT(&pair.result,emitter_calls,emitter_calls-old_emits);
            COUNT(&pair.result,lookups,1);
            skr_x64_fixed_stats_accumulate(&sum,&pair.result.fixed_cache);
            hits += pair.result.cache_hits;
            fetch_bytes += pair.fetched;
        }
    }
    const size_t emitted = emitter_calls - before;
    assert(!sum.overflow && sum.lookups == n*ROUNDS);
    assert(hits == (full ? sum.hit_full : sum.hit_prefix));
    assert(emitted == sum.misses && sum.emitter_calls == emitted);
    assert(sum.lookups == hits + emitted && count-first_sync == emitted);
    assert(skr_x64_fixed_session_end(&pair.session));
    printf("{\"case\":\"%s\",\"path\":\"%s\",\"calls\":%" PRIu64
           ",\"hits\":%" PRIu64 ",\"misses\":%" PRIu64 ",\"emissions\":%zu,"
           "\"syncs\":%zu,\"prefix_candidates\":%" PRIu64 ",\"prefix_changed\":%" PRIu64
           ",\"execute_bytes\":%" PRIu64 "}\n",name,full ? "full" : "prefix",
           sum.lookups,hits,sum.misses,emitted,(size_t)count-first_sync,
           sum.prefix_skip_key+sum.prefix_skip_tail+sum.prefix_probes,
           sum.prefix_changed,fetch_bytes);
}

static void lease_and_sync(void)
{
    Pair pair; init_pair(&pair);
    SkrX64FixedCacheSession other = {0};
    assert(!skr_x64_fixed_session_begin(&other) && !skr_x64_fixed_session_end(&other));
    assert(skr_x64_fixed_cache_acquire(&pair.session.call));
    assert(!skr_x64_fixed_session_end(&pair.session));
    skr_x64_fixed_cache_release(&pair.session.call);
    const uint8_t load[] = {0x8b, 0x03};
    put_code(&pair,0,0,load,sizeof load);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(run_pair(&pair,initial,1,2*PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result,miss_empty,1);
    SkrX64FixedCacheEntry *slots = skr_x64_dense_entries(arena);
    size_t index = 0;
    while (index < SKR_X64_FIXED_CACHE_SLOTS && !slots[index].code_size) ++index;
    assert(index < SKR_X64_FIXED_CACHE_SLOTS && slots[index].pc == CODE_VA);
    /* Model a different publication context in the leased test mapping. */
    slots[index].published_pe = UINT64_MAX;
#ifdef SKR_X64_FIXED_CACHE_SKEW_REVERSE
    SkrX64FixedCacheVictim *v = skr_x64_dense_victims(arena);
    v->clock = v->last[index] = UINT64_MAX;
#endif
    const size_t old_emit = emitter_calls;
    const unsigned long old_sync = count;
    assert(run_pair(&pair,initial,1,2*PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result,hit_prefix,1);
    assert(emitter_calls == old_emit && count == old_sync+1);
#ifdef SKR_X64_FIXED_CACHE_SKEW_REVERSE
    assert(v->clock == 2 && v->last[index] == 2);
#endif
    assert(skr_x64_fixed_session_end(&pair.session));
    assert(skr_x64_fixed_session_begin(&other));
    for (size_t i = SKR_X64_DENSE_METADATA_OFFSET; i < SKR_X64_DENSE_TOTAL_BYTES; ++i)
        assert(!arena[i]);
    assert(skr_x64_fixed_session_end(&other));
    puts("lease, replacement reset and forced publication context mismatch PASS");
}

int main(void)
{
    /* The original colliding_pcs assumes both ways have the same set index.
     * Keep it on stock and use the explicit two-profile controls below. */
#ifndef SKR_X64_FIXED_CACHE_SKEW_REVERSE
    colliding_pcs();
#else
    (void)colliding_pcs;
#endif
    cold_warm_changed();
    tail_dependent_and_budget();
    warm_alias_retry();
    rejected_fetch_and_data();
    injected_host_failures();
    dense_emit_boundaries();
    dense_native_boundaries();
    lease_and_sync();
    const Input hot[] = {{0,0},{1560,0},{3120,0},{4680,0},{6240,0}};
    const Input versions[] = {{0,0},{0,1},{0,0},{0,1}};
    const Input shared[] = {{0,0},{0,1},{1040,0},{1040,1}};
    const Input control[] = {{0,0},{1040,0},{2400,0},{4000,0}};
    for (int full = 0; full <= 1; ++full) {
        sequence("stock_conflict",hot,5,full);
        sequence("same_pc_versions",versions,4,full);
        sequence("mixed_conflict",shared,4,full);
        sequence("control",control,4,full);
    }
    return 0;
}
