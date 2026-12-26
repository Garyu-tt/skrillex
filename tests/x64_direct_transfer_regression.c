/* SPDX-License-Identifier: GPL-3.0-or-later */
/* RET, JMP rel and CALL rel that the dispatcher completes without translated
 * code must leave the guest exactly as the reference interpreter does. */
#include "skrillex/usir.h"
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"

enum { STACK_AT = 0x800 };
static SkrX64FixedCacheSession session;
static SkrX64Lapic lapic;

typedef struct Outcome {
    SkrX64RunStatus status;
    SkrX64SystemState state;
    size_t instructions, cache_hits, native_blocks;
    uint8_t stack[2 * PAGE];
} Outcome;

static Outcome execute(Fixture *fixture, uint64_t rsp, size_t budget, SkrX64RunMode mode) {
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    Outcome out = {.state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                             .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS}};
    out.state.registers[4] = rsp;
    memset(fixture->data, 0, sizeof fixture->data);
    SkrX64RunResult result;
    out.status = mode == SKR_X64_RUN_NATIVE
        ? skr_x64_fixed_session_run(&session, &fixture->machine, &fixture->config, &system,
                                    CODE_VA, 2 * PAGE, &out.state, budget, &result)
        : skr_x64_run_system(&fixture->machine, &fixture->config, &system, CODE_VA, 2 * PAGE,
                             &out.state, budget, mode, &result);
    out.instructions = result.instructions;
    out.cache_hits = result.cache_hits;
    out.native_blocks = result.native_blocks;
    memcpy(out.stack, fixture->data, sizeof out.stack);
    return out;
}

static void same(const Outcome *native, const Outcome *reference) {
    assert(native->status == reference->status);
    assert(native->instructions == reference->instructions);
    assert(native->state.rip == reference->state.rip);
    assert(!memcmp(native->state.registers, reference->state.registers,
                   sizeof native->state.registers));
    assert(native->state.rflags == reference->state.rflags);
    assert(!memcmp(native->stack, reference->stack, sizeof native->stack));
}

int main(void) {
    Fixture fixture;
    init_fixture(&fixture);
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_fixed_session_begin(&session));
    /* mov ecx,100; L: call F; jmp short N; int3; N: dec ecx; jnz L; jmp $
     * F: add rax,1; jmp near T      T (second page): ret */
    const uint8_t code[] = {
        0xb9, 100, 0, 0, 0,          /* 0 */
        0xe8, 0x0b, 0, 0, 0,         /* 5: call 0x15 */
        0xeb, 0x01, 0xcc,            /* 10 */
        0xff, 0xc9,                  /* 13 */
        0x75, 0xf4,                  /* 15: jnz 5 */
        0xeb, 0xfe,                  /* 17 */
        0x90, 0x90,
        0x48, 0x83, 0xc0, 0x01,      /* 21 */
        0xe9, 0, 0, 0, 0             /* 25: patched */
    };
    memcpy(fixture.code[0], code, sizeof code);
    const uint32_t to_thunk = PAGE - sizeof code;
    memcpy(fixture.code[0] + 26, &to_thunk, sizeof to_thunk);
    fixture.code[1][0] = 0xc3;

    const uint64_t rsp = DATA_VA + STACK_AT;
    for (size_t budget = 1; budget <= 720; ++budget) {
        const Outcome reference = execute(&fixture, rsp, budget, SKR_X64_RUN_REFERENCE);
        const Outcome native = execute(&fixture, rsp, budget, SKR_X64_RUN_NATIVE);
        same(&native, &reference);
    }
    const Outcome warm = execute(&fixture, rsp, 720, SKR_X64_RUN_NATIVE);
    assert(warm.state.registers[0] == 100 && warm.state.registers[4] == rsp);
    printf("direct transfers: %zu blocks, %zu translated hits\n", warm.native_blocks,
           warm.cache_hits);
#if SKR_X64_INLINE_MEMORY && !defined(SKR_X64_NO_DIRECT_EXPECTATION)
    /* RET, JMP and CALL bypass the cache, so hits stay well below blocks. */
    assert(warm.cache_hits * 2 < warm.native_blocks);
#endif

    /* Unaligned stack: the translated block still has to agree. */
    for (size_t budget = 1; budget <= 40; ++budget) {
        const Outcome reference = execute(&fixture, rsp + 3, budget, SKR_X64_RUN_REFERENCE);
        const Outcome native = execute(&fixture, rsp + 3, budget, SKR_X64_RUN_NATIVE);
        same(&native, &reference);
    }
    /* Stack in an unmapped page: the fault is reported by the ordinary path. */
    for (size_t budget = 1; budget <= 8; ++budget) {
        const Outcome reference = execute(&fixture, DATA_VA + 8 * PAGE, budget, SKR_X64_RUN_REFERENCE);
        const Outcome native = execute(&fixture, DATA_VA + 8 * PAGE, budget, SKR_X64_RUN_NATIVE);
        same(&native, &reference);
    }
    /* F returns through a non-canonical address written over its return slot:
     * mov rax,0x0000800000000000; mov [rsp],rax; ret */
    const uint8_t bad[] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0x80, 0, 0, 0x48, 0x89, 0x04, 0x24, 0xc3};
    memcpy(fixture.code[0] + 0x100, bad, sizeof bad);
    fixture.code[0][6] = 0xf6; /* call 0x100 */
    for (size_t budget = 1; budget <= 8; ++budget) {
        const Outcome reference = execute(&fixture, rsp, budget, SKR_X64_RUN_REFERENCE);
        const Outcome native = execute(&fixture, rsp, budget, SKR_X64_RUN_NATIVE);
        same(&native, &reference);
    }
    assert(skr_x64_fixed_session_end(&session));
    puts("x64 direct transfer differential: PASS");
    return 0;
}
