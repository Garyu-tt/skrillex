/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native / reference parity with the real executable page walk in both modes. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#undef SKR_X64_PREFIX_FIXTURE_ONLY

#ifdef SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD
enum { lookahead = 1 };
#else
enum { lookahead = 0 };
#endif

static const uint8_t prefix_load[] = {0xff, 0xc0, 0x8b, 0x0b}; /* inc eax; mov ecx,[rbx] */

static void exercise_warm(void)
{
    Pair p;
    init_pair(&p);
    put_code(&p, 0, 0, prefix_load, sizeof prefix_load);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(p.result.native_blocks == 2 && !p.result.cache_hits);
    uint64_t bytes = 0;
    for (unsigned i = 0; i < 128; ++i) {
        assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(p.result.cache_hits == 2 && p.result.native_blocks == 2);
        assert(p.state.registers[0] == 18 && p.state.registers[1] == UINT64_C(0x5a5a5a5a));
        assert(p.fetched == (lookahead ? 19 : SKR_X64_FIXED_CACHE_WINDOW + 2));
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
        assert(p.result.fixed_cache.hit_prefix == 1u + lookahead);
        assert(p.result.fixed_cache.hit_full == 1u - lookahead);
        assert(!p.result.fixed_cache.emitter_calls);
#endif
        bytes += p.fetched;
    }
    printf("lookahead=%d ways=%d warm_pairs=128 reused=256 requested_execute_bytes=%" PRIu64 "\n",
           lookahead, SKR_X64_FIXED_CACHE_WAYS, bytes);

    /* A change beyond the 15-byte probe cannot change this boundary. */
    const uint8_t next = 0x91; /* The fixture fills the page with 0x90. */
    put_code(&p, 0, 17, &next, 1);
    assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(p.result.cache_hits == 1u + lookahead);

    /* Only the ModR/M changes. A register move must join the first block. */
    const uint8_t reg = 0xc8; /* mov ecx,eax */
    put_code(&p, 0, 3, &reg, 1);
    assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(p.result.native_blocks == 1 && !p.result.cache_hits);
    assert(p.state.registers[0] == 18 && p.state.registers[1] == 18);
    assert(skr_x64_fixed_session_end(&p.session));
}

static void probe_bounds(void)
{
    for (unsigned bound = 4; bound <= 17; ++bound) {
        Pair p;
        init_pair(&p);
        put_code(&p, 0, 0, prefix_load, sizeof prefix_load);
        SkrX64SystemState initial = initial_state(CODE_VA);
        assert(run_pair(&p, initial, 2, bound) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(run_pair(&p, initial, 2, bound) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(p.result.cache_hits == 2 && p.fetched == bound + 2);
        assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(p.result.cache_hits == 1u + (lookahead && bound == 17));
        /* Tighter execution limit no longer reaches the lookahead instruction. */
        assert(run_pair(&p, initial, 1, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(p.state.rip == CODE_VA + 2 && p.state.registers[1] == 23);
        assert(!p.result.cache_hits);
        assert(skr_x64_fixed_session_end(&p.session));
    }
}

static void page_edges(void)
{
    for (unsigned crossing = 0; crossing <= 1; ++crossing) {
        for (unsigned nx = 0; nx <= 1; ++nx) {
            Pair p;
            init_pair(&p);
            size_t offset = PAGE - sizeof prefix_load + crossing;
            put_code(&p, 0, offset, prefix_load, sizeof prefix_load - crossing);
            if (crossing) put_code(&p, 1, 0, &prefix_load[3], 1);
            SkrX64SystemState initial = initial_state(CODE_VA + offset);
            assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(run_pair(&p, initial, 2, 2 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(p.result.cache_hits == 2);
            assert(leaf_ad(&p.native, CODE_VA + PAGE) == (crossing ? PTE_ACCESSED : 0));
            put_leaf(&p, CODE_VA + PAGE, nx ? CODE_PA1 | PTE_PRESENT | PTE_USER | PTE_NX : 0);
            SkrX64RunStatus s = run_pair(&p, initial, 2, 2 * PAGE);
            assert(p.state.registers[0] == 18);
            if (crossing) {
                assert(s != SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(p.result.instructions == 1 && p.state.registers[1] == 23);
                assert(p.result.mmu.linear_address == CODE_VA + PAGE);
            } else {
                assert(s == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(p.result.instructions == 2 && p.state.registers[1] == UINT64_C(0x5a5a5a5a));
            }
            assert(leaf_ad(&p.native, CODE_VA + PAGE) == 0);
            assert(skr_x64_fixed_session_end(&p.session));
        }
    }
}

static void count_route(void *context, SkrX64Lapic *lapic)
{
    assert(lapic);
    ++*(unsigned *)context;
}

static void verify_alias_tail(void)
{
    Pair pair;
    init_pair(&pair);
    unsigned native = 0, reference = 0;
    pair.native_system.route_interrupts = pair.reference_system.route_interrupts = count_route;
    pair.native_system.route_context = &native;
    pair.reference_system.route_context = &reference;

    /* Entry 6 maps the page table itself. Start at offset 24 (unused leaf 3).
     * The A-bit byte of leaf 6 is at offset 48, 24 bytes after our PC.
     * INC EAX consumes 2 bytes, so 2+15 does not cover that byte.
     * The MOV reads DATA_VA via leaf 2 at offset 16, before this PC. */
    const uint64_t page = CODE_VA + 6 * PAGE;
    const uint64_t executable = TABLE_PA + sizeof pair.native.tables;
    const uint64_t entry = executable | PTE_PRESENT | PTE_USER;
    const uint8_t bytes[] = {0xff, 0xc0, 0x8b, 0x0b};
    const size_t start = 24;
    put_code(&pair, 0, 0, bytes, sizeof bytes);
    assert(entry_offset(3, page) == 3 * PAGE + start + 24);
    Fixture *both[] = {&pair.native, &pair.reference};
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *table = both[i]->tables + 3 * PAGE;
        memcpy(table + start, both[i]->code[0], sizeof bytes);
        assert(skr_machine_map_ram(&both[i]->machine, executable, table, PAGE,
            SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    }
    SkrX64SystemState initial = initial_state(page + start);
    for (unsigned trial = 0; trial < 3; ++trial) {
        /* Cold with A clear, warm with A already set, warm with A cleared. */
        if (trial != 1) put_leaf(&pair, page, entry);
        native = reference = 0;
        assert(run_pair(&pair, initial, 2, 7 * PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(pair.state.registers[0] == 18 && pair.state.registers[1] == 0x5a5a5a5a);
        assert(pair.state.rip == page + start + sizeof bytes);
        assert(leaf_ad(&pair.native, page) == PTE_ACCESSED);
        assert(reference == (trial == 1 ? 2u : 3u));
        printf("trial=%u native_polls=%u reference_polls=%u retired=%zu hits=%zu",
               trial, native, reference, pair.result.instructions, pair.result.cache_hits);
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
        printf(" commits=%" PRIu64 " retries=%" PRIu64,
               pair.result.fixed_cache.fetch_ad_commits, pair.result.fixed_cache.fetch_ad_retries);
        assert(pair.result.fixed_cache.fetch_ad_commits == (trial != 1));
        assert(pair.result.fixed_cache.fetch_ad_retries == (trial != 1));
#endif
        puts("");
        assert(native == reference);
        assert(pair.result.cache_hits == (trial ? 2u : 0u));
    }
    assert(skr_x64_fixed_session_end(&pair.session));
}

int main(void)
{
    exercise_warm();
    probe_bounds();
    page_edges();
    verify_alias_tail();
    puts("Memory boundary, changed ModR/M, exact span, tighter budget and page edges PASS");
    return 0;
}
