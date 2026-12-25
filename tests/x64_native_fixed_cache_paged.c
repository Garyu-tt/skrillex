/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the production paging regression fixtures without changing the
 * owning-cache suite's entry point or expectations. */
#include "skrillex/usir.h"
/* The instruction fixtures also lift directly outside the runner. Provide
 * the same borrowed capacities for those calls in this no-heap build. */
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"

static void verify_fixed_session(void)
{
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t code[] = {0xb8,42,0,0,0,0xc3};
    memcpy(fixture.code[0], code, sizeof code);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs=8,.ss=16},.lapic=&lapic};
    const SkrX64SystemState initial = {.rip=CODE_VA,
        .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    SkrX64FixedCacheSession session = {0}, stranger = {0};
    assert(skr_x64_fixed_session_begin(&session));
    assert(!skr_x64_fixed_session_begin(&stranger));
    assert(!skr_x64_fixed_session_end(&stranger));
    assert(skr_x64_run_code(code,sizeof code,CODE_VA,CODE_VA,8,SKR_X64_RUN_NATIVE,&result)
           == SKR_X64_RUN_EXECUTION_FAILED);
    assert(!result.instructions);
    assert(skr_x64_fixed_session_run(&stranger,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_EXECUTION_FAILED);
    assert(!result.instructions && state.rip==CODE_VA);
    for(unsigned i=0;i<128;++i){
        state=initial;
        assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
            &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.registers[0]==42);
        assert(result.cache_hits==(i!=0));
    }
    /* Same virtual PC, changed immediate: stale native code must not run. */
    fixture.code[0][1]=77;
    state=initial;
    assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.registers[0]==77 && !result.cache_hits);
    state=initial;
    assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.registers[0]==77 && result.cache_hits==1);
    assert(skr_x64_fixed_session_end(&session));
    assert(!skr_x64_fixed_session_end(&session));
    state=initial;
    assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_EXECUTION_FAILED);
    assert(!result.instructions);
    assert(skr_x64_fixed_session_begin(&stranger));
    state=initial;
    assert(skr_x64_fixed_session_run(&stranger,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.registers[0]==77 && !result.cache_hits);
    assert(skr_x64_fixed_session_end(&stranger));
    puts("Session: 127 cross-call hits, code mutation miss, stale owner refused, new session cold PASS");
}

/* Fill every slot with a distinct guest PC. In particular, the last
 * 64 KiB slot reaches the exclusive end of the 8 MiB arena. */
static void verify_full_fixed_cache(void)
{
    Fixture fixture;
    init_fixture(&fixture);
    uint64_t pcs[SKR_X64_FIXED_CACHE_SLOTS] = {0};
    unsigned count = 0;
    for (unsigned offset = 0; offset < 2 * PAGE - 8; ++offset) {
        const uint64_t pc = CODE_VA + offset;
        const size_t slot = skr_x64_fixed_cache_index(pc);
        if (pcs[slot] || offset % PAGE > PAGE - 8) continue;
        pcs[slot] = pc;
        uint8_t *code = fixture.code[offset / PAGE] + offset % PAGE;
        code[0] = 0xb8; /* mov eax,slot+1; ret */
        code[1] = (uint8_t)(slot + 1);
        code[2] = code[3] = code[4] = 0;
        code[5] = 0xc3;
        ++count;
        offset += 7;
    }
    assert(count == SKR_X64_FIXED_CACHE_SLOTS);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs=8,.ss=16},.lapic=&lapic};
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    for (unsigned pass=0; pass<3; ++pass) {
        for (unsigned slot=0; slot<SKR_X64_FIXED_CACHE_SLOTS; ++slot) {
            SkrX64SystemState state = {.rip=pcs[slot],
                .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
            SkrX64RunResult result;
            assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
                &system,CODE_VA,2*PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions==1 && state.registers[0]==slot+1);
            assert(result.cache_hits==(pass!=0));
        }
    }
    assert(skr_x64_fixed_session_end(&session));
    printf("All %u fixed slots: %u cold fills, %u cross-call hits PASS\n",
        count,count,2*count);
}

/* Three distinct PCs sharing the old direct index. Two-way must retain
 * both hot blocks, then evict the least recently used on a third fill. */
static void verify_fixed_conflicts(void)
{
    Fixture fixture;
    init_fixture(&fixture);
    uint64_t pcs[3] = {0};
    unsigned count = 0;
    const size_t target = skr_x64_fixed_cache_index(CODE_VA);
    for (unsigned offset = 0; offset < 2 * PAGE - 8 && count < 3; ++offset) {
        const uint64_t pc = CODE_VA + offset;
        if (skr_x64_fixed_cache_index(pc) != target ||
            offset % PAGE > PAGE - 8 || (count && pc - pcs[count - 1] < 8))
            continue;
        pcs[count] = pc;
        uint8_t *code = fixture.code[offset / PAGE] + offset % PAGE;
        code[0] = 0xb8;
        code[1] = (uint8_t)(count + 11);
        code[2] = code[3] = code[4] = 0;
        code[5] = 0xc3;
        ++count;
    }
    assert(count == 3);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs=8,.ss=16},.lapic=&lapic};
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    const unsigned order[] = {0,1,0,1,0,2,0,2,1};
#ifdef SKR_X64_FIXED_CACHE_2WAY
    const unsigned hits[] = {0,0,1,1,1,0,1,1,0};
#else
    const unsigned hits[] = {0,0,0,0,0,0,0,0,0};
#endif
    for (unsigned i = 0; i < sizeof order / sizeof order[0]; ++i) {
        unsigned n = order[i];
        SkrX64SystemState state = {.rip=pcs[n],
            .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
        SkrX64RunResult result;
        assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
            &system,CODE_VA,2*PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1 && state.registers[0]==n+11);
        assert(result.cache_hits==hits[i]);
    }
    assert(skr_x64_fixed_session_end(&session));
    puts("Fixed cache conflict/LRU trace PASS");
}

int main(void)
{
    verify_fixed_conflicts();
    verify_full_fixed_cache();
    verify_fixed_session();
    verify_budget_after_cached_block(SKR_X64_RUN_NATIVE);
    verify_cross_page_instruction(SKR_X64_RUN_NATIVE);
    verify_ram_store_preserves_cache(SKR_X64_RUN_NATIVE);
    verify_code_write_alias_refetch(SKR_X64_RUN_NATIVE);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_REPLACE_FRAME);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_RESET_ACCESSED);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_DISABLE_EXECUTE);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_DROP_DIRECTORY);
    verify_executable_leaf_alias(SKR_X64_RUN_NATIVE);
    puts("Fixed native cache: eight paging regression groups PASS");
    verify_system_register_shr_byte_immediate(SKR_X64_RUN_NATIVE);
    verify_system_gs_byte_cmpxchg(SKR_X64_RUN_NATIVE);
    verify_system_word_memory_sar_one(SKR_X64_RUN_NATIVE);
    for (unsigned prefix = 0; prefix < 4; ++prefix)
        verify_system_btr_immediate_failures(SKR_X64_RUN_NATIVE, prefix);
    verify_system_memory_bit_immediate(SKR_X64_RUN_NATIVE, 1);
    verify_system_memory_bit_register(SKR_X64_RUN_NATIVE, 0x64);
    verify_system_memory_bit_register(SKR_X64_RUN_NATIVE, 0x65);
    puts("Fixed native cache LOCK bit operations, DS, FS/GS and split faults PASS");
    verify_system_single_shifts(SKR_X64_RUN_NATIVE);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    verify_paged_fence_profile(SKR_X64_RUN_NATIVE, 0xe8);
    verify_diagnostic_group_coexistence();
    verify_paged_verw_memory(SKR_X64_RUN_NATIVE);
    verify_paged_fxrstor64(SKR_X64_RUN_NATIVE);
    verify_x87_legacy_context(SKR_X64_RUN_NATIVE);
    puts("Fixed native cache: shifts, GS, LFENCE, VERW, FXRSTOR64 and x87 PASS");
#endif
    return 0;
}
