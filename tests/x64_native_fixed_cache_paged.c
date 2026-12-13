/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the production paging regression fixtures without changing the
 * owning-cache suite's entry point or expectations. */
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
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

int main(void)
{
    verify_fixed_session();
    verify_budget_after_cached_block(SKR_X64_RUN_NATIVE);
    verify_cross_page_instruction(SKR_X64_RUN_NATIVE);
    verify_ram_store_preserves_cache(SKR_X64_RUN_NATIVE);
    verify_code_write_alias_refetch(SKR_X64_RUN_NATIVE);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_REPLACE_FRAME);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_RESET_ACCESSED);
    verify_pte_remap(SKR_X64_RUN_NATIVE, PTE_DISABLE_EXECUTE);
    verify_executable_leaf_alias(SKR_X64_RUN_NATIVE);
    puts("Fixed native cache: eight paging regression groups PASS");
    return 0;
}
