/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Actual AArch64 emission/execution counts for controlled guest working sets.
 * These are collision experiments, not a captured Linux boot trace. */
#include "skrillex/usir.h"
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"
#include "skrillex/aarch64_emit.h"
#include <sys/mman.h>

static uint8_t *arena;
static size_t syncs, sync_bytes, largest_emission;
static size_t emission_calls;

SkrAarch64EmitStatus __real_skr_aarch64_emit_machine(const UsirProgram *program,
    uint8_t *code, size_t capacity, SkrAarch64EmitResult *result);
SkrAarch64EmitStatus __wrap_skr_aarch64_emit_machine(const UsirProgram *program,
    uint8_t *code, size_t capacity, SkrAarch64EmitResult *result) {
    ++emission_calls;
    return __real_skr_aarch64_emit_machine(program, code, capacity, result);
}

uint8_t *skr_x64_native_borrowed_test_arena(void) {
    if (!arena) {
        arena = mmap(NULL, SKR_NATIVE_CODE_BARE_METAL_BYTES,
            PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(arena != MAP_FAILED);
    }
    return arena;
}

void skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t size) {
    assert(code >= arena && size && size <= SKR_NATIVE_CODE_BARE_METAL_BYTES &&
        (size_t)(code - arena) <= SKR_NATIVE_CODE_BARE_METAL_BYTES - size);
    __builtin___clear_cache((char *)(uintptr_t)code, (char *)(uintptr_t)(code + size));
    ++syncs; sync_bytes += size;
    if (size > largest_emission) largest_emission = size;
}

static uint64_t find_pc(size_t index, uint64_t after) {
    for (uint64_t pc = after; pc < CODE_VA + 2 * PAGE - 16; ++pc)
        if (skr_x64_fixed_cache_index(pc) == index && pc % PAGE <= PAGE - 16) return pc;
    assert(0);
    return 0;
}

static void put32(uint8_t *out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(value >> (8 * i));
}

static void emit_loop(Fixture *fixture, const uint64_t *pcs, size_t count) {
    memset(fixture->code, 0xcc, sizeof fixture->code);
    for (size_t i = 0; i < count; ++i) {
        size_t offset = (size_t)(pcs[i] - CODE_VA);
        uint8_t *code = fixture->code[offset / PAGE] + offset % PAGE;
        assert(offset % PAGE <= PAGE - 16);
        code[0] = 0x48; code[1] = 0x83;
        if (i + 1 < count) {
            code[2] = 0xc0; code[3] = 1; /* ADD RAX,1; JMP next block. */
            code[4] = 0xe9;
            put32(code + 5, (uint32_t)(pcs[i + 1] - (pcs[i] + 9)));
        } else {
            code[2] = 0xe9; code[3] = 1; /* SUB RCX,1; JNZ first; HLT. */
            code[4] = 0x0f; code[5] = 0x85;
            put32(code + 6, (uint32_t)(pcs[0] - (pcs[i] + 10)));
            code[10] = 0xf4;
        }
    }
}

static void workload(const char *name, const uint64_t *pcs, size_t count,
                       size_t iterations, size_t expected_hits) {
    Fixture reference, native;
    init_fixture(&reference); init_fixture(&native);
    emit_loop(&reference, pcs, count); emit_loop(&native, pcs, count);
    SkrX64Lapic ref_lapic = {0}, native_lapic = {0};
    assert(skr_x64_lapic_map(&ref_lapic, &reference.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&native_lapic, &native.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig ref_system = {.idt = {.cs=8,.ss=16},.lapic=&ref_lapic};
    const SkrX64SystemConfig native_system = {.idt = {.cs=8,.ss=16},.lapic=&native_lapic};
    SkrX64SystemState ref_state = {.rip=pcs[0],.registers={[1]=iterations},
        .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
    SkrX64SystemState native_state = ref_state;
    const size_t budget = 2 * count * iterations + 1;
    SkrX64RunResult ref_result, native_result;
    const SkrX64RunStatus reference_status = skr_x64_run_system(
        &reference.machine, &reference.config, &ref_system, CODE_VA, 2 * PAGE,
        &ref_state, budget, SKR_X64_RUN_REFERENCE, &ref_result);
    if (reference_status != SKR_X64_RUN_HALTED)
        fprintf(stderr, "%s: reference status=%d ir=%d pc=%llx stop=%x retired=%zu count=%llu\n",
            name, reference_status, ref_result.ir_status, (unsigned long long)ref_state.rip,
            ref_result.stop_opcode, ref_result.instructions, (unsigned long long)ref_state.registers[1]);
    assert(reference_status == SKR_X64_RUN_HALTED);
    assert(ref_state.registers[0] == iterations * (count - 1) && !ref_state.registers[1]);
    assert(ref_state.halted && ref_result.instructions == budget);
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    syncs = sync_bytes = largest_emission = emission_calls = 0;
    assert(skr_x64_fixed_session_run(&session, &native.machine, &native.config, &native_system,
        CODE_VA, 2 * PAGE, &native_state, budget, &native_result) == SKR_X64_RUN_HALTED);
    assert(skr_x64_fixed_session_end(&session));
    assert(ref_state.registers[0] == iterations * (count - 1) && !ref_state.registers[1]);
    assert(ref_state.halted && native_state.halted && native_state.rip == ref_state.rip);
    assert(!memcmp(ref_state.registers, native_state.registers, sizeof ref_state.registers));
    assert(ref_state.rflags == native_state.rflags && ref_state.defined_flags == native_state.defined_flags);
    assert(ref_result.instructions == budget && native_result.instructions == budget);
    assert(!memcmp(reference.code, native.code, sizeof reference.code));
    assert(!memcmp(reference.data, native.data, sizeof reference.data));
    assert(!memcmp(reference.tables, native.tables, sizeof reference.tables));
    assert(native_result.native_blocks == count * iterations);
    if (native_result.cache_hits != expected_hits)
        fprintf(stderr, "%s: hits=%zu expected=%zu blocks=%zu syncs=%zu\n",
            name, native_result.cache_hits, expected_hits, native_result.native_blocks, syncs);
    assert(native_result.cache_hits == expected_hits);
    /* Count actual emitter calls. Sync requests are independent because a
     * PE change may also require synchronization on a cache hit. */
    assert(emission_calls == native_result.native_blocks - native_result.cache_hits);
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
    const unsigned ways = SKR_X64_FIXED_CACHE_WAYS;
#else
    const unsigned ways = 1;
#endif
    printf("{\"case\":\"%s\",\"ways\":%u,\"distinct_pcs\":%zu,\"iterations\":%zu,"
        "\"retired\":%zu,\"native_blocks\":%zu,\"hits\":%zu,\"emissions\":%zu,"
        "\"sync_calls\":%zu,\"sync_bytes\":%zu,\"largest_emission\":%zu,\"rax\":%llu}\n",
        name, ways, count, iterations, budget, native_result.native_blocks,
        native_result.cache_hits, emission_calls, syncs, sync_bytes, largest_emission,
        (unsigned long long)native_state.registers[0]);
}

#ifndef SKR_FIXED_CACHE_COLLISIONS_NO_MAIN
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const size_t target = skr_x64_fixed_cache_index(CODE_VA);
    const uint64_t a = find_pc(target, CODE_VA);
    const uint64_t b = find_pc(target, a + 16);
    const uint64_t c = find_pc(target ^ 64u, CODE_VA);
    const uint64_t collision[] = {a,b};
    const uint64_t pair[] = {a,c};
    const uint64_t pressure[] = {a,b,c};
#ifdef SKR_X64_FIXED_CACHE_2WAY
    workload("two-colliding-hot-blocks", collision, 2, 1024, 2046);
    workload("three-block-set-pressure", pressure, 3, 1024, 0);
#else
    workload("two-colliding-hot-blocks", collision, 2, 1024, 0);
    workload("three-block-set-pressure", pressure, 3, 1024, 1023);
#endif
    workload("two-distinct-direct-slots", pair, 2, 1024, 2046);
    uint64_t full[SKR_X64_FIXED_CACHE_SLOTS] = {0};
    unsigned filled = 0;
    for (uint64_t pc = CODE_VA; pc < CODE_VA + 2 * PAGE - 16; ++pc) {
        const size_t slot = skr_x64_fixed_cache_index(pc);
        if (full[slot] || pc % PAGE > PAGE - 16) continue;
        full[slot] = pc; ++filled; pc += 15;
    }
    assert(filled == SKR_X64_FIXED_CACHE_SLOTS);
    workload("full-128-block-working-set", full, SKR_X64_FIXED_CACHE_SLOTS, 64, 8192 - 128);
    puts("Fixed cache native collision counts and reference parity: PASS");
    return 0;
}
#endif
