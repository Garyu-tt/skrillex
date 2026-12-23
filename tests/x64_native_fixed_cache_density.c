/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the real paged guest, emission wrapper and reference comparison. */
#define SKR_FIXED_CACHE_COLLISIONS_NO_MAIN 1
#include "x64_native_fixed_cache_collisions.c"
#ifdef SKR_X64_FIXED_CACHE_DENSE
#include "x64_native_fixed_cache_dense.h"
#define GEOMETRY "dense"
#else
#define GEOMETRY "wide"
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS == 128, "default geometry invariant");
#endif

static void session_controls(void)
{
    uint8_t *owned = skr_x64_native_borrowed_test_arena();
    SkrX64FixedCacheSession first = {0}, second = {0};
    assert(!skr_x64_fixed_session_begin(NULL));
    arena = owned + 1;
    assert(!skr_x64_fixed_session_begin(&first));
    arena = (uint8_t *)(UINTPTR_MAX & ~(uintptr_t)4095);
    assert(!skr_x64_fixed_session_begin(&first));
    arena = owned;
    memset(owned, 0xa5, SKR_NATIVE_CODE_BARE_METAL_BYTES);
    assert(skr_x64_fixed_session_begin(&first));
    assert(!skr_x64_fixed_session_begin(&second));
    assert(!skr_x64_fixed_session_end(&second));
    assert(owned[0] == 0xa5);
#ifdef SKR_X64_FIXED_CACHE_DENSE
    SkrX64FixedCacheEntry *entries = skr_x64_dense_entries(owned);
    for (size_t i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i)
        assert(!entries[i].code_size);
    entries[0].code_size = 4;
    entries[SKR_X64_FIXED_CACHE_SLOTS - 1].code_size = 4;
#endif
    first.call.busy = 1;
    assert(!skr_x64_fixed_session_end(&first));
    first.call.busy = 0;
    /* A caller-owned field must not redirect mapped-metadata cleanup. */
    first.arena = 0;
#ifdef __aarch64__
    Fixture f; init_fixture(&f);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &f.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    SkrX64SystemState state = {.rip=CODE_VA,
        .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
    SkrX64SystemState before = state;
    SkrX64SystemConfig system = {.idt={.cs=8,.ss=16},.lapic=&lapic};
    SkrX64RunResult result;
    assert(skr_x64_fixed_session_run(&first, &f.machine, &f.config, &system,
        CODE_VA, 2 * PAGE, &state, 1, &result) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(result.native_status == SKR_NATIVE_CODE_PROTECTION_FAILED && !result.instructions);
    assert(!memcmp(&state, &before, sizeof state));
#endif
    assert(skr_x64_fixed_session_end(&first));
    assert(!skr_x64_fixed_session_end(&first));
    assert(!first.arena && owned[0] == 0xa5);
#ifdef SKR_X64_FIXED_CACHE_DENSE
    for (size_t i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i)
        assert(!entries[i].code_size);
#endif
    assert(skr_x64_fixed_session_begin(&second));
    assert(skr_x64_fixed_session_end(&second));
    printf("Fixed cache density session %s: ownership, invalid bases, reset, caller field mutation: PASS\n", GEOMETRY);
}

#ifdef __aarch64__
static void all_slots_guest(void)
{
    /* Reuse two real backing pages through ordinary guest PTE aliases. The
     * larger virtual span supplies enough distinct PCs to exercise every
     * native slot, including the one immediately before the overflow area. */
    enum { VIRTUAL_PAGES = 128, STRIDE = 8, PASSES = 3 };
    Fixture reference, native; init_fixture(&reference); init_fixture(&native);
    for (unsigned page = 0; page < 2; ++page) {
        for (unsigned offset = 0; offset < PAGE; offset += STRIDE) {
            const uint8_t code[] = {0xb8,42,0,0,0,0xc3,0xcc,0xcc};
            memcpy(reference.code[page] + offset, code, sizeof code);
        }
    }
    memcpy(native.code, reference.code, sizeof native.code);
    for (unsigned page = 0; page < VIRTUAL_PAGES; ++page) {
        const uint64_t pte = (page & 1 ? CODE_PA1 : CODE_PA0) |
                             PTE_PRESENT | PTE_USER;
        put_entry(&reference, 3, CODE_VA + page * PAGE, pte);
        put_entry(&native, 3, CODE_VA + page * PAGE, pte);
    }
    uint64_t pcs[SKR_X64_FIXED_CACHE_SLOTS] = {0};
    unsigned found = 0;
    for (unsigned offset = 0; offset < VIRTUAL_PAGES * PAGE; offset += STRIDE) {
        const uint64_t pc = CODE_VA + offset;
        const size_t index = skr_x64_fixed_cache_index(pc);
        if (!pcs[index]) { pcs[index] = pc; ++found; }
    }
    assert(found == SKR_X64_FIXED_CACHE_SLOTS);
    SkrX64Lapic rl = {0}, nl = {0};
    assert(skr_x64_lapic_map(&rl, &reference.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&nl, &native.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig rs = {.idt={.cs=8,.ss=16},.lapic=&rl};
    const SkrX64SystemConfig ns = {.idt={.cs=8,.ss=16},.lapic=&nl};
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    emission_calls = syncs = sync_bytes = largest_emission = 0;
    size_t hits = 0;
    for (unsigned pass = 0; pass < PASSES; ++pass) {
        for (unsigned i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i) {
            SkrX64SystemState r = {.rip=pcs[i],
                .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
                .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
            SkrX64SystemState n = r;
            SkrX64RunResult rr, nr;
            assert(skr_x64_run_system(&reference.machine, &reference.config, &rs,
                CODE_VA, VIRTUAL_PAGES * PAGE, &r, 1, SKR_X64_RUN_REFERENCE, &rr) ==
                SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(skr_x64_fixed_session_run(&session, &native.machine, &native.config,
                &ns, CODE_VA, VIRTUAL_PAGES * PAGE, &n, 1, &nr) ==
                SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(r.registers[0] == 42 && n.rip == pcs[i] + 5 && r.rip == n.rip);
            assert(!memcmp(r.registers, n.registers, sizeof r.registers));
            assert(r.rflags == n.rflags && r.defined_flags == n.defined_flags);
            assert(rr.instructions == 1 && nr.instructions == 1);
            assert(nr.cache_hits == (pass != 0));
            hits += nr.cache_hits;
        }
    }
    assert(!memcmp(reference.code, native.code, sizeof native.code));
    assert(!memcmp(reference.data, native.data, sizeof native.data));
    assert(!memcmp(reference.tables, native.tables, sizeof native.tables));
    assert(emission_calls == SKR_X64_FIXED_CACHE_SLOTS);
    assert(hits == (PASSES - 1) * SKR_X64_FIXED_CACHE_SLOTS);
#ifdef SKR_X64_FIXED_CACHE_DENSE
    SkrX64FixedCacheEntry *entries = skr_x64_dense_entries(arena);
    for (unsigned i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i)
        assert(entries[i].code_size && entries[i].code_size <= SKR_X64_FIXED_CACHE_SLOT_BYTES);
#endif
    assert(skr_x64_fixed_session_end(&session));
    printf("{\"native_all_slots\":\"%s\",\"slots\":%u,\"hits\":%zu,\"emitter_calls\":%zu,\"syncs\":%zu}\n",
        GEOMETRY, SKR_X64_FIXED_CACHE_SLOTS, hits, emission_calls, syncs);
}

static void overflow_guest(void)
{
    /* ADC reads the carry, so every link of the chain keeps a flag write. */
    enum { ADDS = 24, ITERATIONS = 8 };
    Fixture reference, native; init_fixture(&reference); init_fixture(&native);
    uint8_t *code = reference.code[0];
    for (unsigned i = 0; i < ADDS; ++i)
        memcpy(code + 4 * i, (uint8_t[]){0x48,0x83,0xd0,1}, 4);
    size_t offset = 4 * ADDS;
    memcpy(code + offset, (uint8_t[]){0x48,0x83,0xe9,1,0x0f,0x85}, 6);
    put32(code + offset + 6, (uint32_t)(0u - (uint32_t)(offset + 10)));
    code[offset + 10] = 0xf4;
    memcpy(native.code, reference.code, sizeof native.code);
    SkrX64Lapic ref_lapic = {0}, native_lapic = {0};
    assert(skr_x64_lapic_map(&ref_lapic, &reference.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&native_lapic, &native.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig rs = {.idt={.cs=8,.ss=16},.lapic=&ref_lapic};
    const SkrX64SystemConfig ns = {.idt={.cs=8,.ss=16},.lapic=&native_lapic};
    SkrX64SystemState r = {.rip=CODE_VA,.registers={[1]=ITERATIONS},
        .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
    SkrX64SystemState n = r;
    SkrX64RunResult rr, nr;
    const size_t budget = (ADDS + 2) * ITERATIONS + 1;
    assert(skr_x64_run_system(&reference.machine, &reference.config, &rs,
        CODE_VA, 2 * PAGE, &r, budget, SKR_X64_RUN_REFERENCE, &rr) == SKR_X64_RUN_HALTED);
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    emission_calls = syncs = sync_bytes = largest_emission = 0;
    assert(skr_x64_fixed_session_run(&session, &native.machine, &native.config,
        &ns, CODE_VA, 2 * PAGE, &n, budget, &nr) == SKR_X64_RUN_HALTED);
    assert(r.registers[0] == ADDS * ITERATIONS && !r.registers[1]);
    assert(r.halted && n.halted && r.rip == n.rip);
    assert(!memcmp(r.registers, n.registers, sizeof r.registers));
    assert(r.rflags == n.rflags && r.defined_flags == n.defined_flags);
    assert(rr.instructions == budget && nr.instructions == budget);
    assert(!memcmp(reference.code, native.code, sizeof reference.code));
    assert(!memcmp(reference.data, native.data, sizeof reference.data));
    assert(!memcmp(reference.tables, native.tables, sizeof reference.tables));
    assert(nr.native_blocks == ITERATIONS && largest_emission > 4096 && largest_emission <= 65536);
#ifdef SKR_X64_FIXED_CACHE_DENSE
    assert(nr.cache_hits == 0 && emission_calls == 2 * ITERATIONS && syncs == ITERATIONS);
    SkrX64FixedCacheEntry *entries = skr_x64_dense_entries(arena);
    for (size_t i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i)
        assert(!entries[i].code_size);
#else
    assert(nr.cache_hits == ITERATIONS - 1 && emission_calls == 1 && syncs == 1);
#endif
    assert(skr_x64_fixed_session_end(&session));
    printf("{\"native_overflow\":\"%s\",\"retired\":%zu,\"blocks\":%zu,\"hits\":%zu,\"emitter_calls\":%zu,\"syncs\":%zu,\"code_bytes\":%zu}\n",
        GEOMETRY, nr.instructions, nr.native_blocks, nr.cache_hits, emission_calls, syncs, largest_emission);
}
#endif

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    (void)find_pc; (void)workload;
    session_controls();
#ifdef __aarch64__
    all_slots_guest();
    uint64_t pcs[384];
    for (size_t i = 0; i < 384; ++i) pcs[i] = CODE_VA + 16 * i;
#ifdef SKR_X64_FIXED_CACHE_DENSE
    const size_t hits = 384 * 63;
#else
    const size_t hits = 0;
#endif
    workload("384-block-capacity-" GEOMETRY, pcs, 384, 64, hits);
    overflow_guest();
    printf("Fixed cache density native %s: capacity, overflow, sessions, reference equivalence: PASS\n", GEOMETRY);
#else
    puts("Generated AArch64 execution unavailable on this host; native gate not claimed.");
#endif
    return 0;
}
