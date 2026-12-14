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
#ifdef SKR_X64_NATIVE_PROFILE
    assert(!result.native_profile.available && !result.native_profile.occupied_slots);
#endif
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
#ifdef SKR_X64_NATIVE_PROFILE
    assert(result.native_profile.available && result.native_profile.replaced_slots==1);
    assert(result.native_profile.miss_attempts==1 && result.native_profile.full_syncs==1);
    assert(result.native_profile.occupied_slots==1);
#endif
    state=initial;
    assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.registers[0]==77 && result.cache_hits==1);
#ifdef SKR_X64_NATIVE_PROFILE
    uint8_t wire[SKR_PROFILE_WIRE_BYTES+1];
    memset(wire,0xa5,sizeof wire);
    assert(!skr_x64_fixed_session_profile(&stranger,wire,sizeof wire));
    assert(!skr_x64_fixed_session_profile(&session,wire,SKR_PROFILE_WIRE_BYTES-1));
    assert(wire[0]==0xa5);
    assert(skr_x64_fixed_session_profile(&session,wire,sizeof wire)==SKR_PROFILE_WIRE_BYTES);
    assert(wire[0]==0x53 && wire[1]==0x46 && wire[2]==0x50 && wire[3]==0x31);
    assert(wire[4]==1 && wire[8]==136 && wire[136]==0xa5);
    assert(wire[16]==130 && wire[24]==130 && wire[32]==130);
    assert(wire[40]==128 && wire[48]==128 && wire[56]==2);
    assert(wire[64]==2 && wire[80]==1 && wire[88]==2 && wire[96]==128);
    assert(wire[104]==1 && wire[120]==1);
    assert(skr_x64_fixed_cache_acquire(&session.call));
    assert(!skr_x64_fixed_session_profile(&session,wire,sizeof wire));
    skr_x64_fixed_cache_release(&session.call);
#endif
    assert(skr_x64_fixed_session_end(&session));
#ifdef SKR_X64_NATIVE_PROFILE
    assert(!skr_x64_fixed_session_profile(&session,wire,sizeof wire));
#endif
    assert(!skr_x64_fixed_session_end(&session));
    state=initial;
    assert(skr_x64_fixed_session_run(&session,&fixture.machine,&fixture.config,
        &system,CODE_VA,PAGE,&state,1,&result)==SKR_X64_RUN_EXECUTION_FAILED);
    assert(!result.instructions);
    assert(skr_x64_fixed_session_begin(&stranger));
#ifdef SKR_X64_NATIVE_PROFILE
    assert(skr_x64_fixed_session_profile(&stranger,wire,sizeof wire)==SKR_PROFILE_WIRE_BYTES);
    for(unsigned i=12;i<SKR_PROFILE_WIRE_BYTES;i++)assert(wire[i]==0);
#endif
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
#ifdef SKR_X64_NATIVE_PROFILE
            const SkrX64NativeProfile *p = &result.native_profile;
            assert(p->available && p->hit_attempts == (pass != 0));
            assert(p->miss_attempts == (pass == 0));
            assert(p->emitted_blocks == (pass == 0));
            assert(p->full_syncs == (pass == 0) && p->short_syncs == (pass != 0));
            assert(!p->replaced_slots);
            assert(p->occupied_slots == (pass ? SKR_X64_FIXED_CACHE_SLOTS : slot+1));
            assert(p->resident_code_bytes > 0 &&
                   p->resident_code_bytes <= p->occupied_slots * 65536u);
            assert((p->emitted_bytes > 0) == (pass == 0));
#endif
        }
    }
    assert(skr_x64_fixed_session_end(&session));
    printf("All %u fixed slots: %u cold fills, %u cross-call hits PASS\n",
        count,count,2*count);
}

int main(void)
{
    verify_full_fixed_cache();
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
