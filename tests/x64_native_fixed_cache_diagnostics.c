/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small real-MMU/native/reference controls for the optional observations.
 * Off/on builds run identical synthetic guests. Only the two explicitly named
 * host-failure controls inject an emitter or native invocation failure. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#undef SKR_X64_PREFIX_FIXTURE_ONLY
#include "skrillex/aarch64_emit.h"
#ifdef SKR_X64_FIXED_CACHE_DENSE
#include "x64_native_fixed_cache_dense.h"
#endif

static int fail_emission, fail_invocation;
static size_t emitter_calls;

SkrAarch64EmitStatus __real_skr_aarch64_emit_machine(const UsirProgram *program,
    uint8_t *output, size_t capacity, SkrAarch64EmitResult *result);
SkrAarch64EmitStatus __wrap_skr_aarch64_emit_machine(const UsirProgram *program,
    uint8_t *output, size_t capacity, SkrAarch64EmitResult *result)
{
    ++emitter_calls;
    if (fail_emission == 1 || (fail_emission == 2 && capacity == 65536)) {
        *result = (SkrAarch64EmitResult){.status = SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL,
                                      .code_size = 65540};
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
    assert(s->emitter_calls == s->emit_attempts + s->overflow_retries);
    assert(s->overflow_executions <= s->emit_success);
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
    size_t before = emitter_calls;
    SkrX64RunStatus status = run_pair(pair, initial, budget, code_size);
    COUNT(&pair->result, emitter_calls, emitter_calls - before);
    (void)before;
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
#if !defined(SKR_X64_FIXED_CACHE_2WAY) && !defined(SKR_X64_FIXED_CACHE_4WAY)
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
#ifdef SKR_X64_FIXED_CACHE_4WAY
    enum { count = 5, sets = SKR_X64_FIXED_CACHE_SETS };
#else
    enum { count = 3, sets = SKR_X64_FIXED_CACHE_SLOTS };
#endif
    size_t offsets[count] = {0};
    unsigned found = 1;
    for (size_t offset = 32; offset < 2 * PAGE - 960 && found < count; offset += 2)
        if (skr_x64_fixed_cache_index(CODE_VA + offset) % sets ==
            skr_x64_fixed_cache_index(CODE_VA) % sets)
            offsets[found++] = offset;
    assert(found == count);
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t load[] = {0x8b, 0x03};
        put_code(&pair, (unsigned)(offsets[i] / PAGE), offsets[i] % PAGE, load, sizeof load);
        assert(observe(&pair, initial_state(CODE_VA + offsets[i]), 1, 2 * PAGE,
            i ? "colliding-pc" : "collision-cold") == SKR_X64_RUN_BUDGET_EXHAUSTED);
        COUNT(&pair.result, lookups, 1); COUNT(&pair.result, misses, 1);
        COUNT(&pair.result, emit_success, 1);
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
        if (i < SKR_X64_FIXED_CACHE_WAYS) { COUNT(&pair.result, miss_empty, 1); }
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
#if !defined(SKR_X64_FIXED_CACHE_2WAY) && !defined(SKR_X64_FIXED_CACHE_4WAY)
    COUNT(&pair.result, miss_budget, 1);
#endif
    assert(skr_x64_fixed_session_end(&pair.session));
}

#if defined(SKR_X64_FIXED_CACHE_4WAY) && defined(__aarch64__)
/* All four slots can hold different versions at one PC. Exercise both
 * lookup paths and touch the first slot just before replacing the LRU. */
static void four_versions(void)
{
    const uint8_t values[] = {1, 2, 3, 4, 4, 1, 5, 4, 2};
    const unsigned hits[] = {0, 0, 0, 0, 1, 1, 0, 1, 0};
    for (unsigned full = 0; full < 2; ++full) {
        Pair pair; init_pair(&pair);
        for (size_t i = 0; i < sizeof values; ++i) {
            const uint8_t code[] = {0xb8, values[i], 0, 0, 0, 0xf4};
            put_code(&pair, 0, 0, code, sizeof code);
            assert(observe(&pair, initial_state(CODE_VA), 1 + full, 2 * PAGE,
                full ? "four-version-full" : "four-version-prefix") ==
                (full ? SKR_X64_RUN_HALTED : SKR_X64_RUN_BUDGET_EXHAUSTED));
            assert(pair.state.registers[0] == values[i] && pair.result.cache_hits == hits[i]);
            COUNT(&pair.result, hit_full, full && hits[i]);
            COUNT(&pair.result, hit_prefix, !full && hits[i]);
            if (!full && i == 4) {
                COUNT(&pair.result, prefix_probes, 4);
                COUNT(&pair.result, prefix_changed, 3);
            }
        }
        assert(skr_x64_fixed_session_end(&pair.session));
    }
}
#endif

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

#ifdef SKR_X64_FIXED_CACHE_DENSE
/* A real 32-instruction x86 block emits exactly 4096 bytes in this source.
 * One additional MOV crosses the admission boundary without fake code. */
static size_t exact_guest(uint8_t *code, unsigned extra)
{
    size_t used = 0;
    for (unsigned i = 0; i < 9; ++i) {
        memcpy(code + used, (uint8_t[]){0x48,0x83,0xc0,1}, 4); used += 4;
    }
    for (unsigned i = 0; i < 20; ++i) {
        uint8_t move[] = {0xb9,0,0,0,0};
        if (!i) move[1] = move[3] = 1;
        memcpy(code + used, move, sizeof move); used += sizeof move;
    }
    memcpy(code + used, (uint8_t[]){0x66,0x89,0xc1}, 3); used += 3;
    for (unsigned i = 0; i <= extra; ++i) {
        memcpy(code + used, (uint8_t[]){0x89,0xc1}, 2); used += 2;
    }
    code[used++] = 0xeb; code[used++] = 0;
    return used;
}

static void dense_emit_boundaries(void)
{
    uint8_t *arena = skr_x64_native_borrowed_test_arena();
    uint8_t guest[960], expected[65536];
    UsirProgram program; UsirInstruction ops[1024]; UsirType types[4097];
    SkrX64LiftResult lift; SkrAarch64EmitResult wide, emitted;
    const size_t indices[] = {0, SKR_X64_FIXED_CACHE_SLOTS - 1};
    for (unsigned extra = 0; extra < 2; ++extra) {
        const size_t guest_size = exact_guest(guest, extra);
        assert(usir_program_init_borrowed(&program, ops, 1024, types, 4096) == USIR_STATUS_OK);
        assert(skr_x64_lift_block_limit(guest, guest_size, CODE_VA, 64,
            &program, &lift) == USIR_STATUS_OK);
        assert(__real_skr_aarch64_emit_machine(&program, expected, sizeof expected,
            &wide) == SKR_AARCH64_EMIT_OK);
        assert(wide.code_size == 4096 + 16 * extra);
        for (unsigned i = 0; i < 2; ++i) {
            memset(arena, 0xa5, SKR_NATIVE_CODE_BARE_METAL_BYTES);
            uint8_t *output = NULL;
            size_t before = emitter_calls;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
            SkrX64FixedCacheStats stats = {0};
            assert(skr_x64_dense_emit_observed(&program, arena, indices[i], &output,
                &emitted, &stats) == SKR_AARCH64_EMIT_OK);
            assert(stats.emitter_calls == 1 + extra && stats.overflow_retries == extra);
            assert(!stats.overflow_executions && !stats.emit_attempts && !stats.overflow);
#else
            assert(skr_x64_dense_emit(&program, arena, indices[i], &output,
                &emitted) == SKR_AARCH64_EMIT_OK);
#endif
            assert(emitter_calls - before == 1 + extra);
            size_t offset = extra ? SKR_X64_DENSE_OVERFLOW_OFFSET : indices[i] * 4096;
            assert(output == arena + offset && emitted.code_size == wide.code_size);
            assert(!memcmp(output, expected, emitted.code_size));
            for (size_t j = 0; j < SKR_NATIVE_CODE_BARE_METAL_BYTES; ++j)
                if (j < offset || j >= offset + emitted.code_size) assert(arena[j] == 0xa5);
        }
        printf("dense-boundary bytes=%zu emitter_calls=%u byte-parity=PASS\n", wide.code_size, 1 + extra);
    }
    /* The old admission ceiling still refuses a real valid USIR program.
     * It is not represented as a liftable x86 instruction block. */
    assert(usir_program_init_borrowed(&program, ops, 1024, types, 4096) == USIR_STATUS_OK);
    UsirValue address = usir_emit_value(&program, USIR_OP_CONSTANT,
        usir_type_integer(64), NULL, 0, 0, 0);
    UsirValue value = usir_emit_value(&program, USIR_OP_CONSTANT,
        usir_type_integer(64), NULL, 0, 1, 0);
    assert(address && value);
    const UsirValue inputs[] = {address, value};
    for (unsigned i = 0; i < 500; ++i)
        assert(usir_emit_effect(&program, USIR_OP_STORE, inputs, 2, 0, 0) == USIR_STATUS_OK);
    assert(usir_emit_effect(&program, USIR_OP_DISPATCH, &address, 1, 0, 0) == USIR_STATUS_OK);
    memset(arena, 0xa5, SKR_NATIVE_CODE_BARE_METAL_BYTES);
    uint8_t *output = NULL;
    size_t before = emitter_calls;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    SkrX64FixedCacheStats stats = {0};
    assert(skr_x64_dense_emit_observed(&program, arena, 0, &output, &emitted,
        &stats) == SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    assert(stats.emitter_calls == 1 && !stats.overflow_retries && !stats.overflow_executions);
#else
    assert(skr_x64_dense_emit(&program, arena, 0, &output, &emitted) == SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
#endif
    assert(emitted.code_size > 65536 && emitter_calls == before + 1);
    for (size_t j = 0; j < SKR_NATIVE_CODE_BARE_METAL_BYTES; ++j) assert(arena[j] == 0xa5);
    printf("dense-refusal bytes=%zu emitter_calls=1 unchanged-arena=PASS\n", emitted.code_size);
}

static void dense_native_boundaries(void)
{
    for (unsigned extra = 0; extra < 2; ++extra) {
        Pair pair; init_pair(&pair);
        uint8_t code[960]; size_t used = exact_guest(code, extra); code[used++] = 0xf4;
        put_code(&pair, 0, 0, code, used);
        const size_t budget = 33 + extra;
        SkrX64SystemState initial = initial_state(CODE_VA);
        for (unsigned run = 0; run < 3; ++run) {
            assert(observe(&pair, initial, budget, 2 * PAGE,
                extra ? "overflow-4112-repeated" : "exact-fit-4096-reused") == SKR_X64_RUN_HALTED);
            assert(pair.result.native_blocks == 1 && pair.result.cache_hits == (!extra && run != 0));
            COUNT(&pair.result, emit_attempts, extra || run == 0);
            COUNT(&pair.result, emitter_calls, extra ? 2 : run == 0);
            COUNT(&pair.result, overflow_retries, extra);
            COUNT(&pair.result, overflow_executions, extra);
        }
        assert(skr_x64_fixed_session_end(&pair.session));
    }
    /* Fail only the second actual emitter call, then fail only invocation.
     * Neither failure may publish; the identical guest must regenerate. */
    for (unsigned kind = 0; kind < 2; ++kind) {
        Pair pair; init_pair(&pair);
        uint8_t code[960]; size_t used = exact_guest(code, 1); code[used++] = 0xf4;
        put_code(&pair, 0, 0, code, used);
        SkrX64SystemState initial = initial_state(CODE_VA); pair.state = initial;
        size_t before = emitter_calls;
        fail_emission = kind ? 0 : 2; fail_invocation = kind;
        SkrX64RunStatus status = skr_x64_fixed_session_run(&pair.session,
            &pair.native.machine, &pair.native.config, &pair.native_system,
            CODE_VA, 2 * PAGE, &pair.state, 34, &pair.result);
        fail_emission = fail_invocation = 0;
        assert(status == (kind ? SKR_X64_RUN_EXECUTION_FAILED : SKR_X64_RUN_TRANSLATION_FAILED));
        assert(emitter_calls == before + 2 && !pair.result.instructions && !pair.result.native_blocks);
        assert(pair.state.rip == initial.rip && pair.state.rflags == initial.rflags);
        assert(!memcmp(pair.state.registers, initial.registers, sizeof initial.registers));
        assert(!memcmp(pair.native.code, pair.reference.code, sizeof pair.native.code));
        assert(!memcmp(pair.native.data, pair.reference.data, sizeof pair.native.data));
        COUNT(&pair.result, emit_attempts, 1); COUNT(&pair.result, emit_success, kind);
        COUNT(&pair.result, emit_failures, !kind); COUNT(&pair.result, emitter_calls, 2);
        COUNT(&pair.result, overflow_retries, 1); COUNT(&pair.result, overflow_executions, 0);
        check_partitions(&pair.result);
        printf("case=overflow-%s-refusal retired=0 parity=PASS\n", kind ? "invocation" : "retry");
        assert(observe(&pair, initial, 34, 2 * PAGE, "overflow-regeneration") == SKR_X64_RUN_HALTED);
        assert(!pair.result.cache_hits && pair.result.native_blocks == 1);
        COUNT(&pair.result, emitter_calls, 2); COUNT(&pair.result, overflow_retries, 1);
        COUNT(&pair.result, overflow_executions, 1);
        assert(skr_x64_fixed_session_end(&pair.session));
    }
    puts("Dense observer: exact-fit, uncached overflow, refusal and regeneration parity PASS");
}
#endif

int main(void)
{
#ifdef SKR_X64_FIXED_CACHE_DENSE
    dense_emit_boundaries();
#endif
#ifdef __aarch64__
    cold_warm_changed();
    colliding_pcs();
#ifdef SKR_X64_FIXED_CACHE_4WAY
    four_versions();
#endif
    tail_dependent_and_budget();
    warm_alias_retry();
    rejected_fetch_and_data();
    injected_host_failures();
    puts("Fixed-cache observations: native/reference state, faults and memory parity PASS");
#ifdef SKR_X64_FIXED_CACHE_DENSE
    dense_native_boundaries();
#endif
#else
    (void)cold_warm_changed; (void)colliding_pcs; (void)tail_dependent_and_budget;
    (void)warm_alias_retry; (void)rejected_fetch_and_data; (void)injected_host_failures;
#ifdef SKR_X64_FIXED_CACHE_DENSE
    (void)dense_native_boundaries;
#endif
    puts("Dense observer host emission only; generated execution not claimed");
#endif
    return 0;
}
