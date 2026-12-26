/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A cached block whose bytes cross a guest page must be matched against both
 * pages. The guest rewrites the part on the second page on every turn, and the
 * test rewrites it between runs of one session, so a block matched against the
 * first page alone would retire stale instructions. */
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

static void fill(Fixture *fixture) {
    for (size_t i = 0; i < 2 * PAGE; ++i)
        ((uint8_t *)fixture->data)[i] = (uint8_t)(i * 37 + (i >> 8) + 1);
}

static uint8_t pristine[2 * PAGE];

static Outcome execute(Fixture *fixture, size_t budget, uint64_t rbx, int step) {
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    Outcome out = {.state = {.rip = CODE_VA, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
                             .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS}};
    out.state.segment_bases.gs = 0x400; /* linear = base + rbx */
    out.state.segment_bases.fs = 0x800;
    out.state.registers[1] = 0x0102030405060708u;
    out.state.registers[2] = 0x8000000000000013u;
    out.state.registers[3] = rbx;
    out.state.registers[4] = DATA_VA + 0x1800;
    fill(fixture);
    memcpy(fixture->code, pristine, sizeof pristine);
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

static void compare(Fixture *fixture, size_t budget, uint64_t rbx) {
    const Outcome oracle = execute(fixture, budget, rbx, 1);
    for (int pass = 0; pass < 2; ++pass) {
        const Outcome native = execute(fixture, budget, rbx, 0);
        if (native.status != oracle.status || native.instructions != oracle.instructions ||
            native.state.rip != oracle.state.rip ||
            memcmp(native.state.registers, oracle.state.registers, sizeof native.state.registers) ||
            native.state.rflags != oracle.state.rflags ||
            native.state.defined_flags != oracle.state.defined_flags ||
            memcmp(native.data, oracle.data, sizeof native.data)) {
            printf("budget %zu rbx %llx pass %d: status %d/%d n %zu/%zu rip %llx/%llx "
                   "rflags %llx/%llx data %d\n",
                   budget, (unsigned long long)rbx, pass, native.status, oracle.status,
                   native.instructions, oracle.instructions, (unsigned long long)native.state.rip,
                   (unsigned long long)oracle.state.rip, (unsigned long long)native.state.rflags,
                   (unsigned long long)oracle.state.rflags,
                   memcmp(native.data, oracle.data, sizeof native.data));
            assert(0);
        }
    }
}

int main(void) {
    Fixture fixture;
    init_fixture(&fixture);
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_x64_fixed_session_begin(&session));
    static const uint8_t entry[] = {0xe9, 0xf5, 0x0f, 0x00, 0x00}; /* jmp 0xffa */
    static const uint8_t loop[] = {
        0xb8, 0x11, 0x00, 0x00, 0x00,       /* ffa  mov eax,0x11 */
        0x48, 0x01, 0xc6,                   /* fff  add rsi,rax */
        0x48, 0x83, 0xc7, 0x05,             /* 1002 add rdi,5 */
        0x88, 0x0d, 0xf9, 0xff, 0xff, 0xff, /* 1006 mov [1005],cl */
        0xff, 0xc9,                         /* 100c dec ecx */
        0x75, 0xea,                         /* 100e jnz ffa */
        0xeb, 0xfe                          /* 1010 jmp $ */
    };
    memcpy(pristine, fixture.code, sizeof pristine);
    memcpy(pristine, entry, sizeof entry);
    memcpy(pristine + PAGE - 6, loop, sizeof loop);
    const uint64_t plain = DATA_VA + 0x100;
    for (size_t budget = 1; budget <= 40; ++budget) compare(&fixture, budget, plain);
    compare(&fixture, 600, plain);
    /* The same session, other bytes on the second page only. */
    for (unsigned value = 1; value < 8; ++value) {
        pristine[PAGE + 5] = (uint8_t)(value * 17); /* add rdi,imm8 */
        compare(&fixture, 40, plain);
    }
    /* And on the first page only. */
    pristine[PAGE - 5] = 0x22; /* mov eax,imm32 */
    compare(&fixture, 40, plain);
    assert(skr_x64_fixed_session_end(&session));
    puts("x64 page-crossing block differential: PASS");
    return 0;
}
