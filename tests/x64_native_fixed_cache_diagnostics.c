/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small real-MMU/native/reference controls for the optional observations.
 * Off/on builds run identical synthetic guests. Only the two explicitly named
 * host-failure controls inject an emitter or native invocation failure. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#undef SKR_X64_PREFIX_FIXTURE_ONLY
#include "skrillex/aarch64_emit.h"

static int fail_emission, fail_invocation;

SkrAarch64EmitStatus __real_skr_aarch64_emit_machine(const UsirProgram *program,
    uint8_t *output, size_t capacity, SkrAarch64EmitResult *result);
SkrAarch64EmitStatus __wrap_skr_aarch64_emit_machine(const UsirProgram *program,
    uint8_t *output, size_t capacity, SkrAarch64EmitResult *result)
{
    if (fail_emission) {
        *result = (SkrAarch64EmitResult){.status = SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL};
        return result->status;
    }
    return __real_skr_aarch64_emit_machine(program, output, capacity, result);
}
SkrNativeCodeStatus __real_skr_native_code_execute_machine(const uint8_t *code,
    size_t size, UsirMachine *machine, SkrNativeCodeResult *result);
SkrNativeCodeStatus __wrap_skr_native_code_execute_machine(const uint8_t *code,
    size_t size, UsirMachine *machine, SkrNativeCodeResult *result)
{
    if (fail_invocation) {
        *result = (SkrNativeCodeResult){.status = SKR_NATIVE_CODE_PROTECTION_FAILED,
            .machine_status = USIR_STATUS_INVALID_PROGRAM};
        return result->status;
    }
    return __real_skr_native_code_execute_machine(code, size, machine, result);
}

#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
#define COUNT(result, field, expected) assert((result)->fixed_cache.field == (expected))
#else
#define COUNT(result, field, expected) ((void)0)
#endif

static void check_partitions(const SkrX64RunResult *result)
{
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    const SkrX64FixedCacheStats *s = &result->fixed_cache;
    assert(!s->overflow);
    assert(s->lookups == s->hit_prefix + s->hit_full + s->misses);
    assert(s->misses == s->miss_empty + s->miss_pc + s->miss_span +
           s->miss_budget + s->miss_system + s->miss_bytes);
    assert(s->prefix_probes == s->prefix_matches + s->prefix_short + s->prefix_changed);
    assert(s->emit_attempts == s->emit_success + s->emit_failures);
    assert(s->lift_failures <= s->lift_attempts);
    assert(s->fetch_ad_retries <= s->fetch_ad_commits);
    assert(s->full_fetch_short <= s->full_fetches);
#else
    (void)result;
#endif
}

static SkrX64RunStatus observe(Pair *pair, SkrX64SystemState initial,
    size_t budget, size_t code_size, const char *name)
{
    /* run_pair checks native/reference registers, flags, RIP, shadow, TSC,
     * retirement, faults and every fixture RAM/page-table byte. */
    SkrX64RunStatus status = run_pair(pair, initial, budget, code_size);
    check_partitions(&pair->result);
    printf("case=%s status=%u retired=%zu native=%zu reused=%zu execute_bytes=%" PRIu64 " parity=PASS\n",
        name, (unsigned)status, pair->result.instructions, pair->result.native_blocks,
        pair->result.cache_hits, pair->fetched);
    return status;
}

static void cold_warm_changed(void)
{
    Pair pair; init_pair(&pair);
    const uint8_t load[] = {0x8b, 0x03};
    put_code(&pair, 0, 0, load, sizeof load);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(observe(&pair, initial, 1, 2 * PAGE, "cold") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, lookups, 1); COUNT(&pair.result, miss_empty, 1);
    COUNT(&pair.result, lift_attempts, 1); COUNT(&pair.result, emit_success, 1);
    assert(observe(&pair, initial, 1, 2 * PAGE, "warm") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, hit_prefix, 1); COUNT(&pair.result, prefix_probes, 1);
    COUNT(&pair.result, emit_attempts, 0); COUNT(&pair.result, full_fetches, 0);

    const uint8_t tail[] = {0xff, 0xc1};
    put_code(&pair, 0, 32, tail, sizeof tail);
    assert(observe(&pair, initial, 1, 2 * PAGE, "unused-tail") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, hit_prefix, 1); COUNT(&pair.result, prefix_changed, 0);

    const uint8_t changed[] = {0x8b, 0x0b};
    put_code(&pair, 0, 0, changed, sizeof changed);
    assert(observe(&pair, initial, 1, 2 * PAGE, "changed-prefix") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, prefix_changed, 1); COUNT(&pair.result, misses, 1);
    COUNT(&pair.result, emit_success, 1);
#ifndef SKR_X64_FIXED_CACHE_2WAY
    COUNT(&pair.result, miss_bytes, 1);
#else
    COUNT(&pair.result, miss_empty, 1); /* old PC/version may remain in other way */
#endif
    assert(!pair.result.cache_hits && pair.state.registers[1] == UINT64_C(0x5a5a5a5a));
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void colliding_pcs(void)
{
    Pair pair; init_pair(&pair);
    size_t offsets[3] = {0};
    unsigned found = 1;
    for (size_t offset = 32; offset < 2 * PAGE - 960 && found < 3; offset += 2)
        if (skr_x64_fixed_cache_index(CODE_VA + offset) == skr_x64_fixed_cache_index(CODE_VA))
            offsets[found++] = offset;
    assert(found == 3);
    for (unsigned i = 0; i < 3; ++i) {
        const uint8_t load[] = {0x8b, 0x03};
        put_code(&pair, (unsigned)(offsets[i] / PAGE), offsets[i] % PAGE, load, sizeof load);
        assert(observe(&pair, initial_state(CODE_VA + offsets[i]), 1, 2 * PAGE,
            i ? "colliding-pc" : "collision-cold") == SKR_X64_RUN_BUDGET_EXHAUSTED);
        COUNT(&pair.result, lookups, 1); COUNT(&pair.result, misses, 1);
        COUNT(&pair.result, emit_success, 1);
#ifdef SKR_X64_FIXED_CACHE_2WAY
        if (i < 2) { COUNT(&pair.result, miss_empty, 1); }
        else { COUNT(&pair.result, miss_pc, 1); }
#else
        if (!i) { COUNT(&pair.result, miss_empty, 1); }
        else { COUNT(&pair.result, miss_pc, 1); }
#endif
    }
    assert(observe(&pair, initial_state(CODE_VA), 1, 2 * PAGE,
        "evicted-pc-return") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, miss_pc, 1);
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void tail_dependent_and_budget(void)
{
    Pair pair; init_pair(&pair);
    const uint8_t code[] = {0xff, 0xc0, 0xf4};
    put_code(&pair, 0, 0, code, sizeof code);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(observe(&pair, initial, 2, 2 * PAGE, "tail-cold") == SKR_X64_RUN_HALTED);
    assert(observe(&pair, initial, 2, 2 * PAGE, "tail-full-hit") == SKR_X64_RUN_HALTED);
    COUNT(&pair.result, prefix_skip_tail, 1); COUNT(&pair.result, hit_full, 1);
    COUNT(&pair.result, misses, 0); COUNT(&pair.result, emit_attempts, 0);
    assert(skr_x64_fixed_session_end(&pair.session));

    init_pair(&pair);
    const uint8_t loop[] = {0xff, 0xc0, 0xff, 0xc1, 0xeb, 0xfa};
    put_code(&pair, 0, 0, loop, sizeof loop);
    assert(observe(&pair, initial, 3, 2 * PAGE, "budget-cold") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(observe(&pair, initial, 2, 2 * PAGE, "budget-reduced") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, misses, 1); COUNT(&pair.result, prefix_probes, 0);
#ifndef SKR_X64_FIXED_CACHE_2WAY
    COUNT(&pair.result, miss_budget, 1);
#endif
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void warm_alias_retry(void)
{
    Pair pair; init_pair(&pair);
    const uint64_t executable_table = TABLE_PA + sizeof pair.native.tables;
    const uint64_t entry = executable_table | PTE_PRESENT | PTE_USER;
    uint8_t before[5];
    for (unsigned byte = 0; byte < sizeof before; ++byte)
        before[byte] = (uint8_t)(entry >> (byte * 8));
    assert(before[0] == 0x05 && (before[0] | PTE_ACCESSED) == 0x25);
    put_code(&pair, 0, 0, before, sizeof before);
    SkrX64SystemState initial = initial_state(CODE_VA);
    initial.registers[0] = UINT32_C(0x11223344);
    assert(observe(&pair, initial, 1, 2 * PAGE, "alias-cold-add") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(observe(&pair, initial, 1, 2 * PAGE, "alias-warm-add") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(skr_machine_map_ram(&pair.native.machine, executable_table,
        pair.native.tables + 3 * PAGE, PAGE, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&pair.reference.machine, executable_table,
        pair.reference.tables + 3 * PAGE, PAGE, SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    put_leaf(&pair, CODE_VA, entry);
    assert(observe(&pair, initial, 1, 2 * PAGE, "alias-A-commit-retry") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, lookups, 2); COUNT(&pair.result, hit_prefix, 1);
    COUNT(&pair.result, misses, 1); COUNT(&pair.result, fetch_ad_retries, 1);
    COUNT(&pair.result, emit_success, 1);
    assert(!pair.result.cache_hits && pair.result.native_blocks == 1);
    assert(pair.state.registers[0] == ((uint32_t)initial.registers[0] & (uint32_t)(entry >> 8)));
    assert(observe(&pair, initial, 1, 2 * PAGE, "alias-warm-and") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, hit_prefix, 1); COUNT(&pair.result, fetch_ad_retries, 0);
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void rejected_fetch_and_data(void)
{
    Pair pair; init_pair(&pair);
    const uint8_t load[] = {0x8b, 0x03};
    put_code(&pair, 0, 0, load, sizeof load);
    SkrX64SystemState initial = initial_state(CODE_VA);
    assert(observe(&pair, initial, 1, 2 * PAGE, "fault-control-warmup") == SKR_X64_RUN_BUDGET_EXHAUSTED);
    put_leaf(&pair, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER | PTE_NX);
    assert(observe(&pair, initial, 1, 2 * PAGE, "NX-rejected-prefix") != SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, prefix_short, 1); COUNT(&pair.result, full_fetch_short, 1);
    COUNT(&pair.result, lookups, 0); COUNT(&pair.result, emit_attempts, 0);
    assert(!pair.result.instructions && pair.result.mmu_status == SKR_X64_MMU_PAGE_FAULT);

    put_leaf(&pair, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER);
    put_leaf(&pair, DATA_VA, 0);
    assert(observe(&pair, initial, 1, 2 * PAGE, "data-fault-after-lookup") != SKR_X64_RUN_BUDGET_EXHAUSTED);
    COUNT(&pair.result, hit_prefix, 1); COUNT(&pair.result, emit_attempts, 0);
    assert(!pair.result.cache_hits && !pair.result.native_blocks && !pair.result.instructions);
    assert(skr_x64_fixed_session_end(&pair.session));

    init_pair(&pair);
    const uint8_t unsupported[] = {0x0f, 0x0b};
    put_code(&pair, 0, 0, unsupported, sizeof unsupported);
    assert(observe(&pair, initial, 1, 2 * PAGE, "unsupported-lift") == SKR_X64_RUN_UNSUPPORTED_GUEST);
    COUNT(&pair.result, misses, 1); COUNT(&pair.result, lift_attempts, 1);
    COUNT(&pair.result, lift_failures, 1); COUNT(&pair.result, emit_attempts, 0);
    assert(skr_x64_fixed_session_end(&pair.session));
}

static void injected_host_failures(void)
{
    for (unsigned kind = 0; kind < 2; ++kind) {
        Pair pair; init_pair(&pair);
        const uint8_t load[] = {0x8b, 0x03};
        put_code(&pair, 0, 0, load, sizeof load);
        SkrX64SystemState initial = initial_state(CODE_VA);
        pair.state = initial;
        fail_emission = kind == 0; fail_invocation = kind == 1;
        SkrX64RunStatus status = skr_x64_fixed_session_run(&pair.session,
            &pair.native.machine, &pair.native.config, &pair.native_system,
            CODE_VA, 2 * PAGE, &pair.state, 1, &pair.result);
        fail_emission = fail_invocation = 0;
        assert(status == (kind ? SKR_X64_RUN_EXECUTION_FAILED : SKR_X64_RUN_TRANSLATION_FAILED));
        assert(!pair.result.instructions && !pair.result.native_blocks && !pair.result.cache_hits);
        assert(pair.state.rip == initial.rip && pair.state.rflags == initial.rflags);
        assert(!memcmp(pair.state.registers, initial.registers, sizeof initial.registers));
        assert(!memcmp(pair.native.code, pair.reference.code, sizeof pair.native.code));
        assert(!memcmp(pair.native.data, pair.reference.data, sizeof pair.native.data));
        check_partitions(&pair.result);
        COUNT(&pair.result, misses, 1); COUNT(&pair.result, emit_attempts, 1);
        COUNT(&pair.result, emit_success, kind); COUNT(&pair.result, emit_failures, !kind);
        printf("case=host-%s-failure status=%u retired=0 parity=PASS\n",
            kind ? "invocation" : "emitter", (unsigned)status);
        assert(observe(&pair, initial, 1, 2 * PAGE, "host-failure-recovery") == SKR_X64_RUN_BUDGET_EXHAUSTED);
        COUNT(&pair.result, miss_empty, 1); COUNT(&pair.result, emit_success, 1);
        assert(!pair.result.cache_hits);
        assert(skr_x64_fixed_session_end(&pair.session));
    }
}

int main(void)
{
    cold_warm_changed();
    colliding_pcs();
    tail_dependent_and_budget();
    warm_alias_retry();
    rejected_fetch_and_data();
    injected_host_failures();
    puts("Fixed-cache observations: native/reference state, faults and memory parity PASS");
    return 0;
}
