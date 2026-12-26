/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Segment-relative and read-modify-write operands lifted into blocks must leave
 * the guest as the one-instruction interpreter does. The oracle steps the
 * reference mode with a budget of one, so every access opens its own block and
 * takes the staged memory path. */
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
    static const uint8_t code[] = {
        0x65, 0x48, 0x8b, 0x03,                         /* mov rax,gs:[rbx] */
        0x65, 0x48, 0x2b, 0x43, 0x08,                   /* sub rax,gs:[rbx+8] */
        0x65, 0xff, 0x43, 0x10,                         /* inc dword gs:[rbx+16] */
        0x65, 0xff, 0x4b, 0x14,                         /* dec dword gs:[rbx+20] */
        0x48, 0x83, 0x43, 0x18, 0x05,                   /* add qword [rbx+24],5 */
        0x0f, 0x92, 0xc1,                               /* setc cl */
        0x48, 0x83, 0x6b, 0x20, 0x07,                   /* sub qword [rbx+32],7 */
        0x48, 0x83, 0x4b, 0x28, 0x21,                   /* or qword [rbx+40],0x21 */
        0x48, 0x0f, 0xba, 0x73, 0x30, 0x03,             /* btr qword [rbx+48],3 */
        0x0f, 0x92, 0xc6,                               /* setc dh */
        0x48, 0x0f, 0xba, 0x6b, 0x38, 0x3f,             /* bts qword [rbx+56],63 */
        0x0f, 0xba, 0x63, 0x40, 0x02,                   /* bt dword [rbx+64],2 */
        0x64, 0x48, 0x89, 0x4b, 0x48,                   /* mov fs:[rbx+72],rcx */
        0x64, 0x8b, 0x73, 0x48,                         /* mov esi,fs:[rbx+72] */
        0x48, 0x01, 0x53, 0x50,                         /* add [rbx+80],rdx */
        0x65, 0x48, 0x01, 0x43, 0x58,                   /* add gs:[rbx+88],rax */
        0xf7, 0x5b, 0x60,                               /* neg dword [rbx+96] */
        0x48, 0xf7, 0x53, 0x68,                         /* not qword [rbx+104] */
        0x66, 0xd1, 0x63, 0x70,                         /* shl word [rbx+112],1 */
        0x80, 0x73, 0x78, 0x5a,                         /* xor byte [rbx+120],0x5a */
        0x65, 0x0f, 0xb6, 0x43, 0x01,                   /* movzx eax,byte gs:[rbx+1] */
        0x65, 0x48, 0x39, 0x43, 0x08,                   /* cmp gs:[rbx+8],rax */
        0x65, 0x48, 0x0f, 0x42, 0x4b, 0x10,             /* cmovb rcx,gs:[rbx+16] */
        0x65, 0x48, 0x0f, 0xaf, 0x43, 0x18,             /* imul rax,gs:[rbx+24] */
        0x65, 0x48, 0x89, 0x53, 0x20,                   /* mov gs:[rbx+32],rdx */
        0x65, 0x67, 0x48, 0x8b, 0x73, 0x20,             /* mov rsi,gs:[ebx+32] */
        0x48, 0x0f, 0xba, 0x7b, 0x28, 0x07,             /* btc qword [rbx+40],7 */
        0x48, 0xd3, 0x63, 0x30,                         /* shl qword [rbx+48],cl */
        0x48, 0xd1, 0x43, 0x38,                         /* rol qword [rbx+56],1 */
        0x48, 0x31, 0x43, 0x40,                         /* xor [rbx+64],rax */
        0xf0, 0x48, 0x83, 0x43, 0x48, 0x01,             /* lock add qword [rbx+72],1 */
        0x48, 0x0f, 0xc1, 0x43, 0x50,                   /* xadd [rbx+80],rax */
        0x65, 0x48, 0x21, 0x53, 0x58,                   /* and gs:[rbx+88],rdx */
        0xeb, 0xfe                                      /* jmp $ */
    };
    memcpy(fixture.code[0], code, sizeof code);
    const uint64_t plain = DATA_VA + 0x100;
    /* rbx addresses the flat operands and, with small FS/GS bases, the segment
     * operands: all of them stay inside the data pages. */
    compare(&fixture, 64, plain);
    for (size_t budget = 1; budget <= 36; ++budget) compare(&fixture, budget, plain);
    /* Operands that straddle the page boundary leave through the ordinary path. */
    for (uint64_t back = 1; back <= 0x90; back += 7)
        compare(&fixture, 40, DATA_VA + PAGE - back);
    /* Operands in an unmapped page fault the same way. */
    compare(&fixture, 40, DATA_VA + 8 * PAGE);
    /* A read-modify-write of the block's own code page is refused alike. */
    compare(&fixture, 40, CODE_VA + 0x200);
    const Outcome warm = execute(&fixture, 33, plain, 0);
    printf("guest rmw: status %d rip %llx %zu instructions in %zu native blocks\n", warm.status, (unsigned long long)warm.state.rip, warm.instructions,
           warm.native_blocks);
    fflush(stdout);
    assert(warm.native_blocks * 4 < warm.instructions);
    assert(skr_x64_fixed_session_end(&session));
    puts("x64 segment and read-modify-write differential: PASS");
    return 0;
}
