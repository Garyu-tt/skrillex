/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A block that opens with CALL or JMP through memory must leave the guest as the
 * one-instruction interpreter does, faults included. The oracle steps the
 * reference mode with a budget of one. */
#include "skrillex/usir.h"
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"

static SkrX64FixedCacheSession session;
static SkrX64Lapic lapic;

typedef struct Outcome {
    SkrX64RunStatus status;
    SkrX64SystemState state;
    size_t instructions, native_blocks;
    uint8_t data[2 * PAGE];
} Outcome;

enum { FUNCTION = 0x80, SECOND = 0xa0 };

static Outcome execute(Fixture *fixture, size_t budget, uint64_t rbx, uint64_t rsp,
                       uint64_t first, int step) {
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    Outcome out = {.state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                             .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS}};
    out.state.registers[3] = rbx;
    out.state.registers[4] = rsp;
    memset(fixture->data, 0, 2 * PAGE);
    const uint64_t second = CODE_VA + SECOND;
    memcpy((uint8_t *)fixture->data + 0x100, &first, 8);
    memcpy((uint8_t *)fixture->data + 0x108, &second, 8);
    SkrX64RunResult result;
    if (!step) {
        out.status = skr_x64_fixed_session_run(&session, &fixture->machine, &fixture->config,
                                               &system, CODE_VA, 2 * PAGE, &out.state, budget,
                                               &result);
        out.instructions = result.instructions;
        out.native_blocks = result.native_blocks;
    } else {
        for (size_t i = 0; i < budget; ++i) {
            out.status = skr_x64_run_system(&fixture->machine, &fixture->config, &system, CODE_VA,
                                            2 * PAGE, &out.state, 1, SKR_X64_RUN_REFERENCE,
                                            &result);
            out.instructions += result.instructions;
            if (out.status != SKR_X64_RUN_BUDGET_EXHAUSTED) break;
        }
    }
    memcpy(out.data, fixture->data, sizeof out.data);
    return out;
}

static void compare(Fixture *fixture, size_t budget, uint64_t rbx, uint64_t rsp, uint64_t first) {
    const Outcome oracle = execute(fixture, budget, rbx, rsp, first, 1);
    for (int pass = 0; pass < 2; ++pass) {
        const Outcome native = execute(fixture, budget, rbx, rsp, first, 0);
        if (native.status != oracle.status || native.instructions != oracle.instructions ||
            native.state.rip != oracle.state.rip ||
            memcmp(native.state.registers, oracle.state.registers, sizeof native.state.registers) ||
            native.state.rflags != oracle.state.rflags ||
            native.state.defined_flags != oracle.state.defined_flags ||
            memcmp(native.data, oracle.data, sizeof native.data)) {
            printf("budget %zu rbx %llx rsp %llx pass %d: status %d/%d n %zu/%zu rip %llx/%llx\n",
                   budget, (unsigned long long)rbx, (unsigned long long)rsp, pass, native.status,
                   oracle.status, native.instructions, oracle.instructions,
                   (unsigned long long)native.state.rip, (unsigned long long)oracle.state.rip);
            assert(0);
        }
    }
}

int main(void) {
    Fixture fixture;
    init_fixture(&fixture);
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_fixed_session_begin(&session));
    static const struct { unsigned at; uint8_t bytes[8]; unsigned size; } parts[] = {
        {0x00, {0xb9, 0x0c, 0x00, 0x00, 0x00}, 5},       /* mov ecx,12 */
        {0x05, {0xeb, 0x39}, 2},                         /* jmp 40 */
        {0x40, {0xff, 0x13}, 2},                         /* call [rbx] */
        {0x42, {0x48, 0x83, 0xc0, 0x01}, 4},             /* add rax,1 */
        {0x46, {0xeb, 0x18}, 2},                         /* jmp 60 */
        {0x60, {0xff, 0x63, 0x08}, 3},                   /* jmp [rbx+8] */
        {FUNCTION, {0x48, 0x01, 0xc2, 0xc3}, 4},         /* add rdx,rax; ret */
        {SECOND, {0xff, 0x33}, 2},                       /* push [rbx] */
        {0xa2, {0xeb, 0x1c}, 2},                         /* jmp c0 */
        {0xc0, {0xff, 0x14, 0x24}, 3},                   /* call [rsp] */
        {0xc3, {0x5e}, 1},                               /* pop rsi */
        {0xc4, {0xff, 0xc9}, 2},                         /* dec ecx */
        {0xc6, {0x0f, 0x85, 0x74, 0xff, 0xff, 0xff}, 6}, /* jnz 40 */
        {0xcc, {0xeb, 0xfe}, 2},                         /* jmp $ */
    };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; ++i)
        memcpy((uint8_t *)fixture.code + parts[i].at, parts[i].bytes, parts[i].size);
    const uint64_t rbx = DATA_VA + 0x100, rsp = DATA_VA + 0x1800, function = CODE_VA + FUNCTION;
    for (size_t budget = 1; budget <= 40; ++budget) compare(&fixture, budget, rbx, rsp, function);
    compare(&fixture, 400, rbx, rsp, function);
    /* Unmapped pointer, unmapped stack, non-canonical target. */
    compare(&fixture, 40, DATA_VA + 8 * PAGE, rsp, function);
    compare(&fixture, 40, rbx, DATA_VA + 8 * PAGE, function);
    compare(&fixture, 40, rbx, rsp, UINT64_C(0x0000900000000000));
    const Outcome warm = execute(&fixture, 150, rbx, rsp, function, 0);
    printf("indirect open: status %d rip %llx %zu instructions in %zu native blocks\n",
           warm.status, (unsigned long long)warm.state.rip, warm.instructions,
           warm.native_blocks);
    fflush(stdout);
    /* 54 when the indirect transfers are interpreted, 86 when they open blocks. */
    assert(warm.native_blocks >= 70);
    assert(skr_x64_fixed_session_end(&session));
    puts("x64 indirect transfer block opening differential: PASS");
    return 0;
}
