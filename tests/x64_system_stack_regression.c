/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "x64_now_supported.h"
#include "skrillex/x64_run.h"
#include "../source/x64_lift_internal.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE = 4096,
    PUSH_IMM8 = 0,
    CALL = 10,
    CALL_RETURN = 15,
    FAR_RETURN = 20,
    SUBROUTINE = 0x40,
    NEAR_RETURN = SUBROUTINE + 4,
    TARGET = 0x60,
    TARGET_END = TARGET + 10,
    PF_HANDLER = 0x80,
    PF_HANDLER_END = PF_HANDLER + 5,
    BACKWARD_CALL = 0x90,
    BACKWARD_RETURN = BACKWARD_CALL + 5,
    POP_R8 = 0x98,
    POP_RSP = POP_R8 + 2,
    MOVS_BYTE = 0xa0,
    MOVS_WORD = 0xa4,
    MOVS_DWORD = 0xa8,
    MOVS_QWORD = 0xac,
    REP_MOVS_BYTE = 0xb0,
    REP_MOVS_QWORD = 0xb4,
    REP_MOVS_WORD = 0xc0,
    REP_MOVS_DWORD = 0xc4,
    MOVS_FS = 0xb8,
    MOVS_GS = 0xbc,
    POPFQ = 0xc8,
    JMP_RAX = 0xcc,
    JMP_R11 = 0xd0,
    JMP_TARGET = 0xd8,
    STOS_BYTE = 0xdc,
    STOS_WORD = 0xe0,
    STOS_DWORD = 0xe4,
    STOS_QWORD = 0xe8,
    REP_STOS_BYTE = 0xec,
    REP_STOS_WORD = 0xf0,
    REP_STOS_DWORD = 0xf4,
    REP_STOS_QWORD = 0xf8,
    INDIRECT_CALL_REGISTER = 0x100,
    INDIRECT_CALL_STACK = 0x108,
    INDIRECT_CALL_OVERLAP = 0x110,
    INDIRECT_CALL_MEMORY = 0x118,
    INDIRECT_CALL_RIP = 0x120,
    LEAVE_QWORD = 0x128,
    LEAVE_WORD = 0x12c,
    PUSHFQ = 0x130,
    PUSHF = 0x134,
    IDIV_R12D = 0x138,
    IDIV_EAX = 0x13c,
    IDIV_EDX = 0x140,
    DE_HANDLER = 0x144,
    DE_IRETQ = DE_HANDLER + 6,
    INDIRECT_JUMP_RIP = 0x150,
    INDIRECT_JUMP_SIB = 0x158,
    INDIRECT_JUMP_BASE = 0x160,
    DIV_RDI = 0x168,
    DIV_RAX = 0x16c,
    DIV_RDX = 0x170,
    DIV_DE_HANDLER = 0x174,
    DIV_DE_IRETQ = DIV_DE_HANDLER + 5,
    DIV_R12 = 0x17c,
    DIV_R14D = 0x180,
    IMUL_RSI = 0x184,
    IMUL_RAX = 0x188,
    IMUL_RDX = 0x18c,
    IMUL_R14 = 0x190,
    MUL_RDX = 0x194,
    MUL_RAX = 0x198,
    MUL_R14 = 0x19c,
    IDIV_MEMORY = 0x1a0,
    NOTRACK_JMP_RAX = 0x1a8,
    NOTRACK_JMP_R11 = 0x1b0,
    NOTRACK_CALL_RIP = 0x1b8,
    NOTRACK_JMP_RIP = 0x1c0,
    X87_INIT = 0x1d0,
    X87_SW_MEM = 0x1d2,
    X87_CW_MEM = 0x1d6,
    X87_SW_AX = 0x1da,
    X87_CLEAR = 0x1dc,
    STRING_COMPARE = 0x200,
    MEMORY_STACK = 0x220,
    BOOT_CS = 8,
    BOOT_SS = 16,
    TARGET_CS = 24,
    USER_CS = 32,
    USER_SS = 40,
    GDT_LIMIT = USER_SS + 7,
    PF_VECTOR = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR,
    IDT_LIMIT = PF_VECTOR * 16 + 15,
    PF_FRAME_BYTES = 6 * 8
};

#define CODE_VA UINT64_C(0x0000306900000000)
#define STACK_VA0 (CODE_VA + PAGE)
#define STACK_VA1 (CODE_VA + 2 * PAGE)
#define STACK_GUARD (CODE_VA + 3 * PAGE)
#define GDT_VA0 (CODE_VA + 4 * PAGE)
#define GDT_VA1 (CODE_VA + 5 * PAGE)
#define GDT_BASE (GDT_VA1 - TARGET_CS)
#define IDT_VA (CODE_VA + 6 * PAGE)

#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x220000000)
#define STACK_PA0 UINT64_C(0x330000000)
#define STACK_PA1 UINT64_C(0x480000000)
#define GDT_PA0 UINT64_C(0x550000000)
#define GDT_PA1 UINT64_C(0x660000000)
#define IDT_PA UINT64_C(0x770000000)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define STACK_LEAF (PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX)
#define GDT_LEAF (PTE_PRESENT | PTE_WRITE | PTE_NX)
#define CODE_DESC UINT64_C(0x00af9a000000ffff)
#define DATA_DESC UINT64_C(0x00cf92000000ffff)
#define DESC_ACCESSED (UINT64_C(1) << 40)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define SELECTOR_WORD (UINT64_C(0x9ba687e105f40000) | TARGET_CS)
#define PUSHED_REGISTER UINT64_C(0x196be22f45fd007c)
#define SENTINEL UINT64_C(0xa5a5a5a5a5a5a5a5)
#define RFLAGS_DF (UINT64_C(1) << 10)
#define RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0x441))

static const uint8_t guest_code[] = {
    [PUSH_IMM8] = 0x6a, 0x80,                       /* push -128 */
    0x68, 0, 0, 0, 0x80,                            /* push sign-extended 0x80000000 */
    0x41, 0x50,                                     /* push r8 */
    0x54,                                           /* push rsp */
    [CALL] = 0xe8, SUBROUTINE - CALL_RETURN, 0, 0, 0, /* call subroutine */
    [CALL_RETURN] = 0x48, 0x8d, 0x64, 0x24, 0x20,   /* lea rsp,[rsp+32] */
    [FAR_RETURN] = 0x48, 0xcb,                       /* retfq */
    0xcc,
    [SUBROUTINE] = 0x4c, 0x8b, 0x14, 0x24,          /* mov r10,[rsp] */
    [NEAR_RETURN] = 0xc3,                           /* ret */
    0xcc,
    [TARGET] = 0x41, 0x8c, 0xcb,                    /* mov r11d,cs */
    0x41, 0xb9, 0x42, 0x6f, 0x1a, 0xd9,             /* mov r9d,0xd91a6f42 */
    0xf4,                                           /* hlt */
    [TARGET_END] = 0xcc,
    [PF_HANDLER] = 0x4c, 0x8b, 0x24, 0x24,          /* mov r12,[rsp] */
    0xf4,                                           /* hlt */
    [PF_HANDLER_END] = 0xcc,
    [BACKWARD_CALL] = 0xe8, 0xab, 0xff, 0xff, 0xff, /* call subroutine with negative rel32 */
    [BACKWARD_RETURN] = 0xcc,
    [POP_R8] = 0x41, 0x58,
    [POP_RSP] = 0x5c,
    0xcc,
    [MOVS_BYTE] = 0xa4,
    [MOVS_WORD] = 0x66, 0xa5,
    [MOVS_DWORD] = 0xa5,
    [MOVS_QWORD] = 0x48, 0xa5,
    [REP_MOVS_BYTE] = 0xf3, 0xa4,
    [REP_MOVS_QWORD] = 0xf3, 0x48, 0xa5,
    [REP_MOVS_WORD] = 0xf3, 0x66, 0xa5,
    [REP_MOVS_DWORD] = 0xf3, 0xa5,
    [MOVS_FS] = 0x64, 0xa4,
    [MOVS_GS] = 0x65, 0xa4,
    [POPFQ] = 0x9d,
    [JMP_RAX] = 0xff, 0xe0,
    [JMP_R11] = 0x41, 0xff, 0xe3,
    [JMP_TARGET] = 0x90,
    0xcc,
    [STOS_BYTE] = 0xaa,
    [STOS_WORD] = 0x66, 0xab,
    [STOS_DWORD] = 0xab,
    [STOS_QWORD] = 0x48, 0xab,
    [REP_STOS_BYTE] = 0xf3, 0xaa,
    [REP_STOS_WORD] = 0xf3, 0x66, 0xab,
    [REP_STOS_DWORD] = 0xf3, 0xab,
    [REP_STOS_QWORD] = 0xf3, 0x48, 0xab,
    0xcc,
    [INDIRECT_CALL_REGISTER] = 0x41, 0xff, 0xd3,                   /* call r11 */
    0xcc,
    [INDIRECT_CALL_STACK] = 0xff, 0x14, 0x24,                     /* call [rsp] */
    0xcc,
    [INDIRECT_CALL_OVERLAP] = 0xff, 0x54, 0x24, 0xf8,              /* call [rsp-8] */
    0xcc,
    [INDIRECT_CALL_MEMORY] = 0xff, 0x13,                          /* call [rbx] */
    0xcc,
    [INDIRECT_CALL_RIP] = 0xff, 0x15, 0xda, 0x1f, 0, 0,            /* call [STACK_VA1+0x100] */
    0xcc,
    [LEAVE_QWORD] = 0xc9,
    0xcc,
    [LEAVE_WORD] = 0x66, 0xc9,
    0xcc,
    [PUSHFQ] = 0x9c,
    0xcc,
    [PUSHF] = 0x66, 0x9c,
    0xcc,
    [IDIV_R12D] = 0x41, 0xf7, 0xfc,
    0xcc,
    [IDIV_EAX] = 0xf7, 0xf8,
    0xcc,
    [IDIV_EDX] = 0xf7, 0xfa,
    0xcc,
    [DE_HANDLER] = 0x41, 0xbc, 5, 0, 0, 0,         /* mov r12d,5 */
    [DE_IRETQ] = 0x48, 0xcf,
    [INDIRECT_JUMP_RIP] = 0xff, 0x25, 0xaa, 0x1f, 0, 0,            /* jmp [STACK_VA1+0x100] */
    [INDIRECT_JUMP_SIB] = 0x43, 0xff, 0x64, 0xd5, 0x04,            /* jmp [r13+r10*8+4] */
    [INDIRECT_JUMP_BASE] = 0xff, 0x23,                             /* jmp [rbx] */
    [DIV_RDI] = 0x48, 0xf7, 0xf7,                                 /* div rdi */
    0xcc,
    [DIV_RAX] = 0x48, 0xf7, 0xf0,                                 /* div rax */
    0xcc,
    [DIV_RDX] = 0x48, 0xf7, 0xf2,                                 /* div rdx */
    0xcc,
    [DIV_DE_HANDLER] = 0xbf, 5, 0, 0, 0,                          /* mov edi,5 */
    [DIV_DE_IRETQ] = 0x48, 0xcf,
    [DIV_R12] = 0x49, 0xf7, 0xf4,                                 /* div r12 */
    [DIV_R14D] = 0x41, 0xf7, 0xf6,                                /* Linux DIV R14D. */
    [IMUL_RSI] = 0x48, 0xf7, 0xee,                                /* Linux IMUL RSI. */
    [IMUL_RAX] = 0x48, 0xf7, 0xe8,
    [IMUL_RDX] = 0x48, 0xf7, 0xea,
    [IMUL_R14] = 0x49, 0xf7, 0xee,
    [MUL_RDX] = 0x48, 0xf7, 0xe2,                                  /* Linux MUL RDX. */
    [MUL_RAX] = 0x48, 0xf7, 0xe0,
    [MUL_R14] = 0x49, 0xf7, 0xe6,
    [IDIV_MEMORY] = 0xf7, 0x7d, 0xc8,                           /* Linux IDIV [RBP-0x38]. */
    [NOTRACK_JMP_RAX] = 0x3e, 0xff, 0xe0,
    [NOTRACK_JMP_R11] = 0x3e, 0x41, 0xff, 0xe3,
    [NOTRACK_CALL_RIP] = 0x3e, 0xff, 0x15, 0x41, 0x1f, 0, 0, /* [STACK_VA1+0x100] */
    [NOTRACK_JMP_RIP] = 0x3e, 0xff, 0x25, 0x39, 0x1f, 0, 0,
    [X87_INIT] = 0xdb, 0xe3,
    [X87_SW_MEM] = 0xdd, 0x7c, 0x24, 0x0e,
    [X87_CW_MEM] = 0xd9, 0x7c, 0x24, 0x0c,
    [X87_SW_AX] = 0xdf, 0xe0,
    [X87_CLEAR] = 0xdb, 0xe2,
    [STRING_COMPARE+15] = 0xcc,
    [MEMORY_STACK+15] = 0xcc
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t code[sizeof guest_code];
    uint8_t tables[4 * PAGE];
    uint8_t stack[2][PAGE];
    uint8_t gdt[2][PAGE];
    uint8_t idt[PAGE];
} Fixture;

static void write64(const SkrMachine *machine, uint64_t address, uint64_t value) {
    assert(skr_machine_write_le(machine, address, 8, value) == SKR_MACHINE_OK);
}

static uint64_t read_le(const SkrMachine *machine, uint64_t address, size_t width) {
    uint64_t value;
    assert(skr_machine_read_le(machine, address, width, &value) == SKR_MACHINE_OK);
    return value;
}

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t linear) {
    return TABLE_PA + 3 * PAGE + index_offset(linear, 12);
}

static void map_page_table_path(const SkrMachine *machine, uint64_t address) {
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE;
        write64(machine, table + index_offset(address, 39 - 9 * level),
                (table + PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    memset(fixture->stack, 0xa5, sizeof fixture->stack);
    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {STACK_PA0, STACK_PA1, GDT_PA0, GDT_PA1, IDT_PA};
    uint8_t *buffers[] = {fixture->stack[0], fixture->stack[1], fixture->gdt[0], fixture->gdt[1], fixture->idt};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    map_page_table_path(machine, CODE_VA);
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(STACK_VA0), STACK_PA0 | STACK_LEAF);
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    write64(machine, leaf_address(GDT_VA0), GDT_PA0 | GDT_LEAF);
    write64(machine, leaf_address(GDT_VA1), GDT_PA1 | GDT_LEAF);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, GDT_PA0 + PAGE - TARGET_CS + BOOT_CS, CODE_DESC | DESC_ACCESSED);
    write64(machine, GDT_PA0 + PAGE - TARGET_CS + BOOT_SS, DATA_DESC | DESC_ACCESSED);
    write64(machine, GDT_PA1, CODE_DESC);
    write64(machine, GDT_PA1 + USER_CS - TARGET_CS, CODE_DESC | DESC_DPL3 | DESC_ACCESSED);
    write64(machine, GDT_PA1 + USER_SS - TARGET_CS, DATA_DESC | DESC_DPL3 | DESC_ACCESSED);
}

static SkrX64SystemState initial_state(uint64_t rip, uint64_t rsp, unsigned cpl) {
    return (SkrX64SystemState){
        .registers = {[4] = rsp, [8] = PUSHED_REGISTER, [11] = UINT64_MAX, [12] = UINT64_MAX},
        .rip = rip, .rflags = RFLAGS, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS | 3 : BOOT_CS, .ss = cpl ? USER_SS | 3 : BOOT_SS, .segments_loaded = 1
    };
}

static SkrX64RunStatus run_at(Fixture *fixture, uint64_t code_start, SkrX64SystemState *state,
                              size_t budget, SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig system = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = BOOT_CS, .ss = BOOT_SS,
                .gdtr_base = GDT_BASE, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1},
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &system, code_start, sizeof guest_code,
                               state, budget, mode, result);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    return run_at(fixture, CODE_VA, state, budget, mode, result);
}

static void verify_push_call_and_return(SkrX64RunMode mode, unsigned cpl) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t start_rsp = STACK_GUARD - 16;
    const uint64_t stack_frame = STACK_PA1 + PAGE - 16;
    write64(machine, stack_frame, CODE_VA + TARGET);
    write64(machine, stack_frame + 8, SELECTOR_WORD);
    SkrX64SystemState state = initial_state(CODE_VA, start_rsp, cpl);
    SkrX64RunResult result;

    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state.rip == CODE_VA + CALL);
    assert(state.registers[4] == start_rsp - 32 && state.rflags == RFLAGS);
    assert(state.registers[8] == PUSHED_REGISTER);
    assert(read_le(machine, stack_frame - 8, 8) == UINT64_C(0xffffffffffffff80));
    assert(read_le(machine, stack_frame - 16, 8) == UINT64_C(0xffffffff80000000));
    assert(read_le(machine, stack_frame - 24, 8) == PUSHED_REGISTER);
    assert(read_le(machine, stack_frame - 32, 8) == start_rsp - 24);
    assert(read_le(machine, stack_frame - 40, 8) == SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + SUBROUTINE);
    assert(state.registers[4] == start_rsp - 40 && state.rflags == RFLAGS);
    assert(read_le(machine, stack_frame - 40, 8) == CODE_VA + CALL_RETURN);
    assert(read_le(machine, stack_frame - 48, 8) == SENTINEL);

    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CALL_RETURN);
    assert(state.registers[10] == CODE_VA + CALL_RETURN);
    assert(state.registers[4] == start_rsp - 32 && state.rflags == RFLAGS);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    if (cpl) {
        assert(state.cs == (USER_CS | 3) && state.ss == (USER_SS | 3));
        return;
    }

    /* No mapping follows the two far return qwords. The selector's high bits are ignored. */
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == 0);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + TARGET);
    assert(state.cs == TARGET_CS && state.ss == BOOT_SS);
    assert(state.registers[4] == STACK_GUARD && state.rflags == RFLAGS);
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read_le(machine, stack_frame, 8) == CODE_VA + TARGET);
    assert(read_le(machine, stack_frame + 8, 8) == SELECTOR_WORD);
    assert(read_le(machine, GDT_PA1, 8) == (CODE_DESC | DESC_ACCESSED));
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == (GDT_PA1 | GDT_LEAF | PTE_ACCESSED | PTE_DIRTY));

    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 3 && state.rip == CODE_VA + TARGET_END && state.halted);
    assert(state.registers[11] == TARGET_CS && state.registers[9] == UINT64_C(0xd91a6f42));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_unhandled_fault(const SkrX64SystemState *state, const SkrX64RunResult *result,
                                   uint64_t rip, uint64_t rsp, uint64_t address, uint32_t error) {
    assert(!result->instructions && !result->exception_entries && !result->interrupt_entries);
    assert(result->interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result->interrupt_vector == PF_VECTOR);
    assert(result->mmu_status == SKR_X64_MMU_PAGE_FAULT && result->mmu.linear_address == address);
    assert(result->mmu.page_fault_error == error && state->cr2 == address);
    assert(state->rip == rip && state->registers[4] == rsp && state->rflags == RFLAGS);
    assert(state->cs == BOOT_CS && state->ss == BOOT_SS && !state->page_fault_active);
    assert(state->defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
}

static void verify_push_call_write_faults(SkrX64RunMode mode) {
    const struct { unsigned instruction, target; uint64_t value; unsigned prefix; } cases[] = {
        {PUSH_IMM8, 2, UINT64_C(0xffffffffffffff80), 0},
        {CALL, SUBROUTINE, CODE_VA + CALL_RETURN, 0},
        {CALL, SUBROUTINE, CODE_VA + CALL + 6, 0x2e},
        {CALL, SUBROUTINE, CODE_VA + CALL + 6, 0x67}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        if (cases[sample].prefix) {
            const uint8_t code[] = {(uint8_t)cases[sample].prefix, 0xe8, SUBROUTINE - CALL - 6, 0, 0, 0};
            memcpy(fixture.code + CALL, code, sizeof code);
        }
        const SkrMachine *machine = &fixture.machine;
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        const uint64_t rsp = STACK_VA1 + 4;
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        SkrX64RunResult result;
        for (unsigned present = 0; present <= 1; ++present) {
            const uint64_t second_entry = present ? STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) : 0;
            write64(machine, leaf_address(STACK_VA1), second_entry);
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1,
                                   SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0));
            assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) == second_entry);
            assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
            assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
        }

        write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + cases[sample].target);
        assert(state.registers[4] == rsp - 8 && state.rflags == RFLAGS);
        uint64_t value = read_le(machine, STACK_PA0 + PAGE - 4, 4) | (read_le(machine, STACK_PA1, 4) << 32);
        assert(value == cases[sample].value);
        assert(read_le(machine, STACK_PA0 + PAGE - 8, 4) == (uint32_t)SENTINEL);
        assert(read_le(machine, STACK_PA1 + 4, 4) == (uint32_t)SENTINEL);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
               (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
               (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
        if (cases[sample].prefix) {
            assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 2 && state.rip == cases[sample].value);
            assert(state.registers[10] == cases[sample].value && state.registers[4] == rsp);
            assert(state.rflags == RFLAGS);
        }
    }
}

static void verify_noncanonical_near_targets(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t target = UINT64_C(0x0000800000000000);
    const uint64_t edge = target - PAGE;
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t stack_slot = STACK_PA0 + 0x400;
    /* A positive rel32 from the last canonical page reaches the hole. */
    const uint8_t call[] = {0xe8, 0xfb, 0x0f, 0, 0};
    memcpy(fixture.code, call, sizeof call);
    map_page_table_path(machine, edge);
    write64(machine, leaf_address(edge), CODE_PA | PTE_PRESENT);
    write64(machine, stack_slot, target);
    const struct { uint64_t code_start, rip; } cases[] = {{edge, edge}, {CODE_VA, CODE_VA + NEAR_RETURN}};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        SkrX64SystemState state = initial_state(cases[sample].rip, rsp, 0);
        SkrX64RunResult result;
        assert(run_at(&fixture, cases[sample].code_start, &state, 1, mode, &result) ==
               SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && result.memory_status == SKR_MACHINE_RANGE);
        assert(result.memory_address == target && state.rip == cases[sample].rip);
        assert(state.registers[4] == rsp && state.rflags == RFLAGS);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(machine, stack_slot - 8, 8) == SENTINEL);
        assert(read_le(machine, stack_slot, 8) == target);
    }
}

static void verify_backward_call(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rsp = STACK_VA0 + 0x400;
    SkrX64SystemState state = initial_state(CODE_VA + BACKWARD_CALL, rsp, 0);
    SkrX64RunResult result;

    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state.rip == CODE_VA + BACKWARD_RETURN);
    assert(state.registers[4] == rsp && state.rflags == RFLAGS);
    assert(state.registers[10] == CODE_VA + BACKWARD_RETURN);
    assert(read_le(&fixture.machine, STACK_PA0 + 0x400 - 8, 8) == CODE_VA + BACKWARD_RETURN);
}

static void verify_far_return_stack_read_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + FAR_RETURN, rsp = STACK_VA1 - 8;
    write64(machine, STACK_PA0 + PAGE - 8, CODE_VA + TARGET);
    write64(machine, STACK_PA1, SELECTOR_WORD);
    write64(machine, leaf_address(STACK_VA1), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    SkrX64RunResult result;

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1, 0);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == 0);
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == (GDT_PA1 | GDT_LEAF));
    assert(read_le(machine, GDT_PA1, 8) == CODE_DESC);

    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | (STACK_LEAF & ~PTE_WRITE));
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + TARGET && state.cs == TARGET_CS);
    assert(state.registers[4] == rsp + 16 && state.rflags == RFLAGS && state.ss == BOOT_SS);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) | PTE_ACCESSED));
    assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == CODE_VA + TARGET);
    assert(read_le(machine, STACK_PA1, 8) == SELECTOR_WORD);
}

static void verify_far_return_descriptor_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const size_t frame_start = 0x500;
    const uint64_t fault_rip = CODE_VA + FAR_RETURN, rsp = STACK_VA0 + frame_start;
    write64(machine, STACK_PA0 + frame_start, CODE_VA + TARGET);
    write64(machine, STACK_PA0 + frame_start + 8, SELECTOR_WORD);
    write64(machine, leaf_address(GDT_VA1), 0);
    SkrX64SystemState state = initial_state(fault_rip, rsp, 0);
    SkrX64RunResult result;

    /* An invalid gate permits checking the faulting instruction's rollback directly. */
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, fault_rip, rsp, GDT_VA1, 0);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == 0);
    assert(read_le(machine, GDT_PA1, 8) == CODE_DESC);

    const uint64_t read_only = GDT_PA1 | (GDT_LEAF & ~PTE_WRITE);
    write64(machine, leaf_address(GDT_VA1), read_only);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, fault_rip, rsp, GDT_VA1, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == read_only);
    assert(read_le(machine, GDT_PA1, 8) == CODE_DESC);
    write64(machine, leaf_address(GDT_VA1), 0);

    const uint64_t handler = CODE_VA + PF_HANDLER;
    const uint64_t gate_low = (handler & 0xffff) | ((uint64_t)BOOT_CS << 16) |
                              (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, IDT_PA + 16 * PF_VECTOR, gate_low);
    write64(machine, IDT_PA + 16 * PF_VECTOR + 8, handler >> 32);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && result.exception_entries == 1 && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == GDT_VA1);
    assert(result.mmu.page_fault_error == 0 && state.cr2 == GDT_VA1);
    assert(state.halted && state.page_fault_active && state.rip == CODE_VA + PF_HANDLER_END);
    assert(state.cs == BOOT_CS && state.ss == BOOT_SS && state.registers[12] == 0);
    const uint64_t frame = STACK_PA0 + frame_start - PF_FRAME_BYTES;
    const uint64_t expected[] = {0, fault_rip, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    assert(state.registers[4] == rsp - PF_FRAME_BYTES);
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read_le(machine, frame + slot * 8, 8) == expected[slot]);
    assert(read_le(machine, frame - 8, 8) == SENTINEL);
    assert(read_le(machine, STACK_PA0 + frame_start, 8) == CODE_VA + TARGET);
    assert(read_le(machine, STACK_PA0 + frame_start + 8, 8) == SELECTOR_WORD);
}

static void verify_signed_dword_division(SkrX64RunMode mode) {
    static const struct {
        unsigned offset, length;
        uint64_t dividend;
        uint32_t divisor, quotient, remainder;
    } cases[] = {
        {IDIV_R12D, 3, 19, 5, 3, 4},
        {IDIV_R12D, 3, (uint64_t)-19, 5, (uint32_t)-3, (uint32_t)-4},
        {IDIV_R12D, 3, 19, (uint32_t)-5, (uint32_t)-3, 4},
        {IDIV_R12D, 3, (uint64_t)-19, (uint32_t)-5, 3, (uint32_t)-4},
        {IDIV_R12D, 3, 0, UINT32_C(0x80000000), 0, 0},
        {IDIV_R12D, 3, UINT64_C(0x80000000), (uint32_t)-1, UINT32_C(0x80000000), 0},
        {IDIV_R12D, 3, UINT64_C(0x00000000fffffffe), 2, INT32_MAX, 0},
        {IDIV_R12D, 3, UINT64_C(0x4000000000000000), UINT32_C(0x80000000), UINT32_C(0x80000000), 0},
        {IDIV_EAX, 2, 7, 7, 1, 0},
        {IDIV_EDX, 2, UINT64_MAX, (uint32_t)-1, 1, 0}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
            const uint64_t rip = CODE_VA + cases[i].offset;
            SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, cpl);
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.registers[0] = (uint32_t)cases[i].dividend | UINT64_C(0x1234567800000000);
            state.registers[2] = (cases[i].dividend >> 32) | UINT64_C(0x8765432100000000);
            state.registers[12] = cases[i].divisor | UINT64_C(0xdeadbeef00000000);
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = cases[i].quotient;
            expected[2] = cases[i].remainder;

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries);
            assert(state.rip == rip + cases[i].length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == (RFLAGS & (RFLAGS_DF | SKR_X64_INTERRUPT_RFLAGS_IF |
                                             SKR_X64_INTERRUPT_RFLAGS_FIXED)));
            assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
        }
    }
}

static void verify_signed_memory_dword_division(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + IDIV_MEMORY, address = STACK_VA1 - 2;
    const uint64_t first = STACK_PA0 | (STACK_LEAF & ~PTE_WRITE);
    const uint64_t second = STACK_PA1 | (STACK_LEAF & ~PTE_WRITE);
    const uint64_t low_slot = STACK_PA0 + PAGE - 8;
    const uint64_t sentinel = UINT64_C(0x0005a5a5a5a5a5a5);
    const uint64_t high_slot = UINT64_C(0x5a5a5a5a5a5a0000);
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    write64(machine, low_slot, sentinel);
    write64(machine, STACK_PA1, high_slot);
    write64(machine, leaf_address(STACK_VA0), first);
    write64(machine, leaf_address(STACK_VA1), 0);
    SkrX64SystemState initial = initial_state(rip, STACK_VA0 + 0x100, 0);
    initial.registers[0] = UINT64_C(0xaabbccdfffffffed); /* -19 in EDX:EAX. */
    initial.registers[2] = UINT64_MAX;
    initial.registers[5] = address + 0x38;
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_vector == SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR && !result.instructions);
    assert(result.mmu.linear_address == STACK_VA1 && result.mmu.page_fault_error == 0);
    assert(state.rip == rip && state.cr2 == STACK_VA1 && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == first);

    write64(machine, leaf_address(STACK_VA1), second);
    state = initial;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3);
    assert(result.memory_address == address && result.memory_width == 4);
    assert(state.registers[0] == UINT32_C(0xfffffffd) && state.registers[2] == UINT32_C(0xfffffffc));
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (first | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (second | PTE_ACCESSED));
    assert(read_le(machine, low_slot, 8) == sentinel && read_le(machine, STACK_PA1, 8) == high_slot);

    write64(machine, low_slot, sentinel & UINT64_C(0x0000ffffffffffff));
    state = initial;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR && !result.instructions);
    assert(state.rip == rip && state.cr2 == initial.cr2 && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
}

static void verify_unsigned_qword_division(SkrX64RunMode mode) {
    static const uint8_t linux_div_rdi[] = {0x48, 0xf7, 0xf7};
    static const struct {
        unsigned offset, divisor_register;
        uint64_t high, low, divisor, quotient, remainder;
    } cases[] = {
        {DIV_RDI, 7, 0, 100, 9, 11, 1},
        {DIV_RDI, 7, 1, 0, 3, UINT64_C(0x5555555555555555), 1},
        {DIV_RDI, 7, UINT64_C(0x123456789abcdef0), UINT64_C(0xfedcba9876543210),
         UINT64_C(0xf0f0f0f0f0f0f0f0), UINT64_C(0x13579be02468ace0),
         UINT64_C(0x2020202020202010)},
        {DIV_RDI, 7, UINT64_C(0x8000000000000000), UINT64_C(0xfedcba9876543210),
         UINT64_C(0x8000000000000001), UINT64_MAX, UINT64_C(0x7edcba9876543211)},
        {DIV_RAX, 0, 0, UINT64_C(0x9b437611eadda268), UINT64_C(0x9b437611eadda268),
         1, 0},
        {DIV_R12, 12, 0, 123, 10, 12, 3}
    };
    assert(!memcmp(guest_code + DIV_RDI, linux_div_rdi, sizeof linux_div_rdi));
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint64_t rip = CODE_VA + cases[sample].offset;
            SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, cpl);
            if (sample & 1) state.rflags &= ~RFLAGS_DF;
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.registers[0] = cases[sample].low;
            state.registers[2] = cases[sample].high;
            state.registers[cases[sample].divisor_register] = cases[sample].divisor;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = cases[sample].quotient;
            expected[2] = cases[sample].remainder;
            const uint64_t expected_rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED |
                                             SKR_X64_INTERRUPT_RFLAGS_IF |
                                             (state.rflags & RFLAGS_DF);

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries);
            assert(state.rip == rip + 3 && result.guest_pc == state.rip);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == expected_rflags);
            assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
        }
    }
}

static void verify_qword_multiplication(SkrX64RunMode mode) {
    const struct { unsigned offset, reg; uint64_t a, b, low, high; int overflow; } cases[] = {
        {IMUL_RSI, 6, UINT64_C(0x20c49ba5e353f7cf), UINT64_C(0x000000000012355b),
         UINT64_C(0x4bc6a7ef9db4f195), UINT64_C(0x00000000000254a7), 1},
        {IMUL_RSI, 6, UINT64_C(0x0000000000000000), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000000), 0},
        {IMUL_RSI, 6, UINT64_C(0x7fffffffffffffff), UINT64_C(0x0000000000000002),
         UINT64_C(0xfffffffffffffffe), UINT64_C(0x0000000000000000), 1},
        {IMUL_RSI, 6, UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000001),
         UINT64_C(0x8000000000000000), UINT64_C(0xffffffffffffffff), 0},
        {IMUL_RSI, 6, UINT64_C(0x8000000000000000), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000000), 1},
        {IMUL_RAX, 0, UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000),
         UINT64_C(0x0000000000000000), UINT64_C(0x4000000000000000), 1},
        {IMUL_RAX, 0, UINT64_C(0xffffffffffffffff), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000001), UINT64_C(0x0000000000000000), 0},
        {IMUL_RDX, 2, UINT64_C(0xffffffffffffffff), UINT64_C(0x0000000000000003),
         UINT64_C(0xfffffffffffffffd), UINT64_C(0xffffffffffffffff), 0},
        {IMUL_R14, 14, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000001),
         UINT64_C(0xffffffffffffffff), UINT64_C(0xc000000000000000), 1},
        {IMUL_R14, 14, UINT64_C(0x123456789abcdef0), UINT64_C(0xfedcba9876543210),
         UINT64_C(0x236d88fe5618cf00), UINT64_C(0xffeb49923cc09532), 1},
        {MUL_RDX, 2, UINT64_C(0x28f5c28f5c28f5c3), UINT64_C(0x00000000a7db6f80),
         UINT64_C(0x0000000049db6e80), UINT64_C(0x000000001adb6e00), 1},
        {MUL_RDX, 2, UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000001),
         UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000000), 0},
        {MUL_RDX, 2, UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000002),
         UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000001), 1},
        {MUL_RAX, 0, UINT64_C(0xffffffffffffffff), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000001), UINT64_C(0xfffffffffffffffe), 1},
        {MUL_R14, 14, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000001),
         UINT64_C(0xffffffffffffffff), UINT64_C(0x3fffffffffffffff), 1},
        {MUL_R14, 14, UINT64_C(0x0000000000000000), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000000), 0},
    };
    const uint64_t defined = (UINT64_C(1) << USIR_FLAG_CARRY) |
                             (UINT64_C(1) << USIR_FLAG_OVERFLOW) |
                             (UINT64_C(1) << USIR_FLAG_DIRECTION);
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint64_t rip = CODE_VA + cases[sample].offset;
            SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, cpl);
            state.registers[0] = cases[sample].a;
            state.registers[cases[sample].reg] = cases[sample].b;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = cases[sample].low;
            expected[2] = cases[sample].high;
            const uint64_t fixed = state.rflags & (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF);
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == (fixed | (cases[sample].overflow ? UINT64_C(0x801) : 0)));
            assert(state.defined_flags == defined);
        }
    }
}

static void verify_unsigned_dword_division(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + DIV_R14D;
    const uint64_t dirty_high = UINT64_C(0xaabbccdd00000000);
    const struct { uint32_t high, low, divisor, quotient, remainder; int fault; } cases[] = {
        {0, 1, 1, 1, 0, 0}, /* Linux checkpoint. */
        {1, 0, 3, UINT32_C(0x55555555), 1, 0},
        {0, UINT32_MAX, 2, UINT32_C(0x7fffffff), 1, 0},
        {UINT32_MAX - 1, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX - 1, 0},
        {0, 17, 0, 0, 0, 1},
        {1, 0, 1, 0, 0, 1}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, 0);
        state.registers[0] = dirty_high | cases[sample].low;
        state.registers[2] = dirty_high | cases[sample].high;
        state.registers[14] = dirty_high | cases[sample].divisor;
        state.cr2 = UINT64_C(0x1002000);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        if (cases[sample].fault) {
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && !result.exception_entries);
            assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
            assert(state.rip == rip && state.cr2 == before.cr2 && state.rflags == before.rflags);
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        } else {
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
            uint64_t expected[16];
            memcpy(expected, before.registers, sizeof expected);
            expected[0] = cases[sample].quotient;
            expected[2] = cases[sample].remainder;
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
        }
    }
}

static void set_divide_error_gate(Fixture *fixture, uint64_t handler) {
    const uint64_t low = (handler & 0xffff) | ((uint64_t)BOOT_CS << 16) |
                         (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(&fixture->machine, IDT_PA, low);
    write64(&fixture->machine, IDT_PA + 8, handler >> 32);
}

static void verify_divide_error_and_retry(SkrX64RunMode mode) {
    static const struct { uint64_t dividend; uint32_t divisor; } faults[] = {
        {19, 0},
        {UINT64_C(0x80000000), 1},
        {UINT64_C(0xffffffff7fffffff), 1},
        {UINT64_C(0x8000000000000000), (uint32_t)-1}
    };
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = CODE_VA + IDIV_R12D;
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t cr2 = UINT64_C(0x1002000);
    const uint64_t frame = STACK_PA0 + 0x100 - 5 * sizeof(uint64_t);
    SkrX64RunResult result;
    for (size_t i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        state.registers[0] = (uint32_t)faults[i].dividend;
        state.registers[2] = (uint32_t)(faults[i].dividend >> 32);
        state.registers[12] = faults[i].divisor;
        state.cr2 = cr2;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries);
        assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
        assert(state.rip == rip && state.cr2 == cr2 && state.rflags == before.rflags &&
               state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(&fixture.machine, frame, 8) == SENTINEL);
    }

    set_divide_error_gate(&fixture, CODE_VA + DE_HANDLER);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[0] = 19;
    state.registers[12] = 0;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + DE_IRETQ && state.cr2 == cr2 && state.registers[0] == 19 &&
           state.registers[2] == 0 && state.registers[12] == 5 && state.registers[4] == rsp - 40);
    const uint64_t saved[] = {rip, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    for (size_t slot = 0; slot < sizeof saved / sizeof saved[0]; ++slot)
        assert(read_le(&fixture.machine, frame + slot * 8, 8) == saved[slot]);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.interrupt_returns == 1 && state.rip == rip && state.registers[4] == rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
    assert(state.registers[0] == 3 && state.registers[2] == 4 && state.cr2 == cr2);

    set_divide_error_gate(&fixture, rip);
    state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[12] = 0;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_DIVIDE_FAULT);
    assert(!result.instructions && result.exception_entries == 1 && state.rip == rip);
    assert(state.registers[4] == rsp - 40 && state.cr2 == cr2);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);
}

static void verify_unsigned_qword_divide_error_and_retry(SkrX64RunMode mode) {
    static const struct {
        unsigned offset, divisor_register;
        uint64_t high, low, divisor;
    } faults[] = {
        {DIV_RDI, 7, 0, 19, 0},
        {DIV_RDI, 7, 5, UINT64_MAX, 5},
        {DIV_RDI, 7, 6, 0, 5},
        {DIV_RAX, 0, 0, 0, 0},
        {DIV_RDX, 2, 0, UINT64_MAX, 0},
        {DIV_RDX, 2, 1, UINT64_MAX, 1}
    };
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t frame = STACK_PA0 + 0x100 - 5 * sizeof(uint64_t);
    const uint64_t cr2 = UINT64_C(0x1002000);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        for (size_t sample = 0; sample < sizeof faults / sizeof faults[0]; ++sample) {
            const uint64_t rip = CODE_VA + faults[sample].offset;
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
            state.registers[0] = faults[sample].low;
            state.registers[2] = faults[sample].high;
            state.registers[faults[sample].divisor_register] = faults[sample].divisor;
            state.cr2 = cr2;
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && !result.exception_entries);
            assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
            assert(state.rip == rip && state.cr2 == cr2 && state.rflags == before.rflags);
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read_le(&fixture.machine, frame, 8) == SENTINEL);
        }
    }

    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = CODE_VA + DIV_RDI;
    set_divide_error_gate(&fixture, CODE_VA + DIV_DE_HANDLER);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[0] = 19;
    state.registers[2] = 0;
    state.registers[7] = 0;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + DIV_DE_IRETQ && state.cr2 == cr2);
    assert(state.registers[0] == 19 && state.registers[2] == 0 && state.registers[7] == 5);
    assert(state.registers[4] == rsp - 40);
    const uint64_t saved[] = {rip, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    for (size_t slot = 0; slot < sizeof saved / sizeof saved[0]; ++slot)
        assert(read_le(&fixture.machine, frame + slot * 8, 8) == saved[slot]);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.interrupt_returns == 1 && state.rip == rip && state.registers[4] == rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
    assert(state.registers[0] == 3 && state.registers[2] == 4 && state.registers[7] == 5);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                            RFLAGS_DF));
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));

    set_divide_error_gate(&fixture, rip);
    state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[0] = 19;
    state.registers[2] = 0;
    state.registers[7] = 0;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_DIVIDE_FAULT);
    assert(!result.instructions && result.exception_entries == 1 && state.rip == rip);
    assert(state.registers[0] == 19 && state.registers[2] == 0 && state.registers[7] == 0);
    assert(state.registers[4] == rsp - 40 && state.cr2 == cr2);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);
}

static void verify_memory_stack(SkrX64RunMode mode) {
    const uint64_t value = UINT64_C(0x123456789abcdef0);
    for(unsigned cpl=0;cpl<=3;cpl+=3)
    for(unsigned width=2;width<=8;width+=6)
    for(unsigned pop=0;pop<2;pop++){
        Fixture fixture; init_fixture(&fixture);
        uint8_t *code=fixture.code+MEMORY_STACK;
        unsigned n=0;
        if(width==2)code[n++]=0x66;
        code[n++]=pop?0x8f:0xff;
        code[n++]=pop?0x44:0x74;
        code[n++]=0x24; code[n++]=0x48;
        const uint64_t rsp=STACK_VA0+0x180;
        const uint64_t read_pa=STACK_PA0+0x180+(pop?0:0x48);
        const uint64_t write_pa=pop?STACK_PA0+0x180+width+0x48:STACK_PA0+0x180-width;
        write64(&fixture.machine,read_pa,value);
        SkrX64SystemState state=initial_state(CODE_VA+MEMORY_STACK,rsp,cpl);
        SkrX64SystemState before=state;
        SkrX64RunResult result;
        assert(run(&fixture,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1&&state.rip==before.rip+n);
        before.registers[4]=pop?rsp+width:rsp-width;
        assert(!memcmp(state.registers,before.registers,sizeof state.registers));
        assert(state.rflags==before.rflags&&state.defined_flags==before.defined_flags);
        const uint64_t mask=UINT64_MAX>>(64-width*8);
        assert(read_le(&fixture.machine,write_pa,8)==((SENTINEL&~mask)|(value&mask)));
        assert(read_le(&fixture.machine,read_pa,8)==value);
    }
    /* Source or destination crosses an unmapped page; no partially committed push/pop. */
    for(unsigned pop=0;pop<2;pop++)
    for(unsigned bad_source=0;bad_source<2;bad_source++){
        Fixture fixture; init_fixture(&fixture);
        uint8_t *code=fixture.code+MEMORY_STACK;
        code[0]=pop?0x8f:0xff; code[1]=pop?0x03:0x33; /* [RBX] */
        const int bad_stack = (pop && bad_source)||(!pop&&!bad_source);
        const uint64_t rsp=bad_stack?(pop?STACK_VA1-4:STACK_VA1+4):STACK_VA0+0x180;
        const uint64_t operand=bad_stack?STACK_VA0+0x100:STACK_VA1-4;
        write64(&fixture.machine,leaf_address(STACK_VA1),0);
        SkrX64SystemState state=initial_state(CODE_VA+MEMORY_STACK,rsp,0);
        state.registers[3]=operand;
        const SkrX64SystemState before=state;
        uint8_t expected[2][PAGE]; memcpy(expected,fixture.stack,sizeof expected);
        SkrX64RunResult result;
        assert(run(&fixture,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
        verify_unhandled_fault(&state,&result,before.rip,rsp,STACK_VA1,bad_source?0:SKR_X64_MMU_PF_WRITE);
        assert(!memcmp(state.registers,before.registers,sizeof state.registers));
        assert(!memcmp(expected,fixture.stack,sizeof expected));
        write64(&fixture.machine,leaf_address(STACK_VA1),STACK_PA1|STACK_LEAF);
        assert(run(&fixture,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions==1&&state.rip==before.rip+2);
        assert(state.registers[4]==(pop?rsp+8:rsp-8));
    }
}

static void verify_pop_register(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t replacement_rsp = STACK_VA0 + 0x110;
    const uint64_t rsp = STACK_VA1 - 4;
    SkrX64SystemState state = initial_state(CODE_VA + POP_R8, rsp, 0);
    SkrX64RunResult result;
    write64(&fixture.machine, leaf_address(STACK_VA1), 0);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, CODE_VA + POP_R8, rsp, STACK_VA1, 0);
    assert(state.registers[8] == PUSHED_REGISTER && result.memory_width == 8);

    write64(&fixture.machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    write64(&fixture.machine, STACK_PA1 + 4, replacement_rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + POP_RSP);
    assert(state.registers[8] == SENTINEL && state.registers[4] == rsp + 8);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + POP_RSP + 1);
    assert(state.registers[4] == replacement_rsp && state.rflags == RFLAGS);
}

static void verify_popfq_privilege(SkrX64RunMode mode) {
    const uint64_t arithmetic_and_df[] = {UINT64_C(0x894), UINT64_C(0x441)};
    const uint64_t rip = CODE_VA + POPFQ;
    const uint64_t rsp = STACK_VA0 + 0x110;
    const uint64_t slot = STACK_PA0 + 0x110;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof arithmetic_and_df / sizeof arithmetic_and_df[0]; ++sample) {
            Fixture fixture;
            init_fixture(&fixture);
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            const uint64_t requested_if = sample ? SKR_X64_INTERRUPT_RFLAGS_IF : 0;
            const uint64_t initial_if = requested_if ^ SKR_X64_INTERRUPT_RFLAGS_IF;
            state.rflags = (state.rflags & ~SKR_X64_INTERRUPT_RFLAGS_IF) | initial_if |
                           SKR_X64_INTERRUPT_RFLAGS_RF;
            state.defined_flags = 0;
            const uint64_t requested = arithmetic_and_df[sample] | requested_if |
                                       SKR_X64_INTERRUPT_RFLAGS_RF | (cpl ? UINT64_C(0x3000) : 0);
            write64(&fixture.machine, slot, requested);
            uint64_t expected_registers[16];
            memcpy(expected_registers, state.registers, sizeof expected_registers);
            expected_registers[4] += 8;

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + 1);
            assert(state.rflags == (arithmetic_and_df[sample] | SKR_X64_INTERRUPT_RFLAGS_FIXED |
                                    (cpl ? initial_if : requested_if)));
            assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(!memcmp(state.registers, expected_registers, sizeof expected_registers));
            assert(read_le(&fixture.machine, slot, 8) == requested);
            assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
        }
    }
}

static void verify_rflags_id(SkrX64RunMode mode) {
    const uint64_t id = SKR_X64_SYSTEM_RFLAGS_ID;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (unsigned initial = 0; initial < 2; ++initial) {
            for (unsigned requested = 0; requested < 2; ++requested) {
                Fixture fixture;
                init_fixture(&fixture);
                const uint64_t rsp = STACK_VA0 + 0x120;
                const uint64_t slot = STACK_PA0 + 0x120;
                SkrX64SystemState state = initial_state(CODE_VA + POPFQ, rsp, cpl);
                state.rflags = fixed | (initial ? id : 0);
                const uint64_t image = fixed | UINT64_C(0x41) | (requested ? id : 0);
                write64(&fixture.machine, slot, image);
                SkrX64RunResult result;
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rflags == image);
                assert(state.registers[4] == rsp + 8);
                /* PUSHFQ in a separate runner invocation observes the persisted ID. */
                state.rip = CODE_VA + PUSHFQ;
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rflags == image);
                assert(state.registers[4] == rsp && read_le(&fixture.machine, slot, 8) == image);
                /* Word PUSHF truncates ID but does not clear it. */
                state.rip = CODE_VA + PUSHF;
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(state.rflags == image && state.registers[4] == rsp - 2);
                assert(read_le(&fixture.machine, slot - 2, 2) == (uint16_t)image);
            }
        }
    }
}

static void verify_popfq_precise_faults(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + POPFQ;
    const uint64_t rsp = STACK_VA1 - 4;
    const uint64_t requested = UINT64_C(0xc0); /* SF | ZF, with bit 1 absent. */
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    assert(skr_machine_write_le(machine, STACK_PA0 + PAGE - 4, 4, requested) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, STACK_PA1, 4, 0) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_VA1), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1, 0);
    assert(result.memory_width == 8 && result.memory_address == STACK_VA1);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(!read_le(machine, leaf_address(STACK_VA1), 8));

    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 1 && state.registers[4] == rsp + 8);
    assert(state.rflags == (requested | SKR_X64_INTERRUPT_RFLAGS_FIXED));
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == requested && !read_le(machine, STACK_PA1, 4));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED));

    /* Unsupported mode bits fail after reading the complete qword and before making it visible. */
    const unsigned unavailable_bits[] = {8, 14, 18, 12, 13}; /* TF, NT, AC, IOPL */
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        const size_t count = cpl ? 3 : sizeof unavailable_bits / sizeof unavailable_bits[0];
        for (size_t sample = 0; sample < count; ++sample) {
            init_fixture(&fixture);
            const uint64_t slot_offset = 0x120;
            uint64_t value = UINT64_C(1) << unavailable_bits[sample];
            write64(machine, STACK_PA0 + slot_offset, value);
            state = initial_state(rip, STACK_VA0 + slot_offset, cpl);
            const SkrX64SystemState before = state;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
            assert(!result.instructions && result.guest_pc == rip && state.rip == rip);
            assert(result.ir_status == USIR_STATUS_UNSUPPORTED && result.stop_opcode == 0x9d);
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read_le(machine, STACK_PA0 + slot_offset, 8) == value);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        }
    }
}

static void verify_register_jump(SkrX64RunMode mode) {
    const struct { unsigned instruction, reg, cpl; } cases[] = {
        {JMP_RAX, 0, 0}, {JMP_R11, 11, 3},
        {NOTRACK_JMP_RAX, 0, 0}, {NOTRACK_JMP_R11, 11, 3}
    };
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t target = CODE_VA + JMP_TARGET;
    const uint64_t noncanonical = UINT64_C(0x0000800000000000);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        SkrX64SystemState state = initial_state(rip, rsp, cases[sample].cpl);
        state.registers[cases[sample].reg] = target;
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target + 1);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

        state = before;
        state.registers[cases[sample].reg] = noncanonical;
        before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && state.rip == rip);
        assert(result.memory_status == SKR_MACHINE_RANGE && result.memory_address == noncanonical);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(&fixture.machine, STACK_PA0 + 0xf8, 8) == SENTINEL);
    }
}

static void verify_notrack_memory(SkrX64RunMode mode) {
    for (unsigned call = 0; call <= 1; ++call) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint64_t rip = CODE_VA + (call ? NOTRACK_CALL_RIP : NOTRACK_JMP_RIP);
        const uint64_t target = CODE_VA + JMP_TARGET;
        const uint64_t rsp = STACK_VA0 + 0x400;
        write64(&fixture.machine, STACK_PA1 + 0x100, target);
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(state.registers[4] == rsp - (call ? 8 : 0));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(&fixture.machine, STACK_PA0 + 0x3f8, 8) ==
               (call ? rip + 7 : SENTINEL));
    }
}
static void verify_register_jump_deferred_fetch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const size_t jump_length = 3;
    const uint64_t target = CODE_VA + PAGE;
    const uint64_t rip = target - jump_length;
    const uint64_t rsp = STACK_VA1 + 0x100;
    assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - jump_length,
                               fixture.code + JMP_R11, jump_length,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(target), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.registers[11] = target;
    SkrX64RunResult result;
    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && state.registers[4] == rsp);
    assert(state.rflags == RFLAGS && !state.cr2);

    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, target, rsp, target, SKR_X64_MMU_PF_INSTRUCTION);
    assert(state.registers[11] == target);
    assert(read_le(&fixture.machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
}

static void verify_indirect_jump_memory(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + INDIRECT_JUMP_RIP;
    const uint64_t target = CODE_VA + JMP_TARGET;
    const uint64_t rsp = STACK_VA0 + 0x400;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        write64(machine, STACK_PA1 + 0x100, target);
        const uint64_t pointer_leaf = (STACK_PA1 | STACK_LEAF) & ~PTE_WRITE;
        write64(machine, leaf_address(STACK_VA1), pointer_leaf);
        write64(machine, leaf_address(STACK_VA0), 0);

        SkrX64SystemState state = initial_state(rip, rsp, cpl);
        state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(result.memory_address == STACK_VA1 + 0x100 && result.memory_width == 8);
        assert(state.cs == before.cs && state.ss == before.ss);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (pointer_leaf | PTE_ACCESSED));
        assert(!read_le(machine, leaf_address(STACK_VA0), 8));
        assert(read_le(machine, STACK_PA1 + 0x100, 8) == target);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);

        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target + 1);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }

    SkrX64RunResult result;
    assert(skr_x64_run_code(guest_code + INDIRECT_JUMP_RIP, 6, rip, rip, 1, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == rip);
}

static void verify_indirect_jump_precise_faults(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + INDIRECT_JUMP_SIB;
    const uint64_t target = CODE_VA + JMP_TARGET;
    const uint64_t noncanonical = UINT64_C(0x0000800089abcdef);
    const uint64_t pointer = STACK_VA1 - 4;
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t first_slot = STACK_PA0 + PAGE - 4;
    const uint64_t low_leaf = (STACK_PA0 | STACK_LEAF) & ~PTE_WRITE;
    const uint64_t high_leaf = (STACK_PA1 | STACK_LEAF) & ~PTE_WRITE;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t denied = cpl ? high_leaf & ~PTE_USER : 0;
        const uint32_t error = cpl ? SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER : 0;
        write64(machine, leaf_address(STACK_VA0), low_leaf);
        write64(machine, leaf_address(STACK_VA1), denied);
        assert(skr_machine_write_le(machine, first_slot, 4, (uint32_t)noncanonical) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, STACK_PA1, 4, noncanonical >> 32) == SKR_MACHINE_OK);
        SkrX64SystemState state = initial_state(rip, rsp, cpl);
        state.registers[10] = 3;
        state.registers[13] = pointer - 28;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;

        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries && state.rip == rip);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == error);
        assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
        assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == low_leaf);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == denied);

        write64(machine, leaf_address(STACK_VA1), high_leaf);
        state = before;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && state.rip == rip && !state.cr2);
        assert(result.memory_status == SKR_MACHINE_RANGE && result.memory_address == noncanonical);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == low_leaf);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == high_leaf);
        assert(read_le(machine, first_slot, 4) == (uint32_t)noncanonical);
        assert(read_le(machine, STACK_PA1, 4) == noncanonical >> 32);

        assert(skr_machine_write_le(machine, first_slot, 4, (uint32_t)target) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, STACK_PA1, 4, target >> 32) == SKR_MACHINE_OK);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(result.memory_address == pointer && result.memory_width == 8);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (low_leaf | PTE_ACCESSED));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (high_leaf | PTE_ACCESSED));
        assert(read_le(machine, first_slot, 4) == (uint32_t)target);
        assert(read_le(machine, STACK_PA1, 4) == target >> 32);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);
    }
}

static void verify_indirect_jump_deferred_fetch(SkrX64RunMode mode) {
    const size_t jump_length = 2;
    const uint64_t target = STACK_VA0;
    const uint64_t rip = target - jump_length;
    const uint64_t rsp = STACK_GUARD + 0x100;
    const uint64_t target_leaf = STACK_PA0 | STACK_LEAF;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - jump_length,
                                   fixture.code + INDIRECT_JUMP_BASE, jump_length,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        write64(machine, STACK_PA1 + 0x100, target);
        SkrX64SystemState state = initial_state(rip, rsp, cpl);
        state.registers[3] = STACK_VA1 + 0x100;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;

        assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target && !state.cr2);
        assert(read_le(machine, leaf_address(target), 8) == target_leaf);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED));

        assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries && state.rip == target);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == target);
        const uint32_t error = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION |
                               (cpl ? SKR_X64_MMU_PF_USER : 0);
        assert(result.mmu.linear_address == target && result.mmu.page_fault_error == error);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(target), 8) == target_leaf);
        assert(read_le(machine, STACK_PA1 + 0x100, 8) == target);
    }
}

static void verify_indirect_call_round_trip(SkrX64RunMode mode) {
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t return_slot = STACK_PA0 + 0x3f8;
    const uint64_t target = CODE_VA + SUBROUTINE;
    const struct { unsigned instruction, length; uint64_t pointer_slot; } cases[] = {
        {INDIRECT_CALL_REGISTER, 3, 0},
        {INDIRECT_CALL_STACK, 3, STACK_PA0 + 0x400},
        {INDIRECT_CALL_OVERLAP, 4, STACK_PA0 + 0x3f8},
        {INDIRECT_CALL_RIP, 6, STACK_PA1 + 0x100}
    };
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            Fixture fixture;
            init_fixture(&fixture);
            const SkrMachine *machine = &fixture.machine;
            const uint64_t rip = CODE_VA + cases[sample].instruction;
            const uint64_t return_pc = rip + cases[sample].length;
            const uint64_t slot = cases[sample].pointer_slot;
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            if (slot) write64(machine, slot, target);
            else state.registers[11] = target;
            const uint16_t cs = state.cs, ss = state.ss;
            uint64_t registers[16];
            memcpy(registers, state.registers, sizeof registers);
            SkrX64RunResult result;

            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == target && state.cs == cs && state.ss == ss);
            assert(state.rflags == RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            registers[4] = rsp - 8;
            assert(!memcmp(state.registers, registers, sizeof registers));
            assert(read_le(machine, return_slot, 8) == return_pc);
            assert(read_le(machine, return_slot - 8, 8) == SENTINEL);
            if (slot && slot != return_slot) assert(read_le(machine, slot, 8) == target);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
            if (cases[sample].instruction == INDIRECT_CALL_RIP)
                assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED));

            assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 2 && state.rip == return_pc && state.rflags == RFLAGS);
            registers[4] = rsp;
            registers[10] = return_pc; /* The subroutine observed its pushed return address. */
            assert(!memcmp(state.registers, registers, sizeof registers));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
        }
    }
}

static void verify_indirect_call_precise_faults(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + INDIRECT_CALL_MEMORY;
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t target = CODE_VA + SUBROUTINE;
    const uint64_t noncanonical = UINT64_C(0x0000800000000000);
    const uint64_t pointer = GDT_VA0 + 0x100;
    const uint64_t stack0_leaf = STACK_PA0 | STACK_LEAF;
    const uint64_t stack1_leaf = STACK_PA1 | STACK_LEAF;
    const uint64_t source_leaf = GDT_PA0 | GDT_LEAF;
    write64(machine, GDT_PA0 + 0x100, noncanonical);
    SkrX64SystemState state;
    SkrX64RunResult result;

    for (unsigned memory = 0; memory <= 1; ++memory) {
        const uint64_t entry = memory ? rip : CODE_VA + INDIRECT_CALL_REGISTER;
        state = initial_state(entry, rsp, 0);
        state.registers[3] = pointer;
        state.registers[11] = noncanonical;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && state.rip == entry);
        assert(result.memory_status == SKR_MACHINE_RANGE && result.memory_address == noncanonical);
        assert(state.rflags == RFLAGS && !memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(machine, leaf_address(GDT_VA0), 8) == source_leaf);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);
    }

    state = initial_state(rip, rsp, 0);
    state.registers[3] = STACK_VA1 - 4;
    write64(machine, leaf_address(STACK_VA1), 0);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1, 0);
    assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);

    write64(machine, GDT_PA0 + 0x100, target);
    state = initial_state(rip, rsp, 3);
    state.registers[3] = pointer;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && !result.instructions);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == pointer);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER));
    assert(state.rip == rip && state.registers[4] == rsp && state.rflags == RFLAGS);
    assert(read_le(machine, leaf_address(GDT_VA0), 8) == source_leaf);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);

    const uint64_t split_rsp = STACK_VA1 + 4;
    state = initial_state(rip, split_rsp, 0);
    state.registers[3] = pointer;
    write64(machine, leaf_address(STACK_VA1), stack1_leaf & ~PTE_WRITE);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, split_rsp, STACK_VA1, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE);
    assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(read_le(machine, leaf_address(GDT_VA0), 8) == source_leaf);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (stack1_leaf & ~PTE_WRITE));
    assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);

    write64(machine, leaf_address(STACK_VA1), stack1_leaf);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && state.registers[4] == split_rsp - 8);
    assert(read_le(machine, leaf_address(GDT_VA0), 8) == (source_leaf | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (stack0_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (stack1_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)(rip + 2));
    assert(read_le(machine, STACK_PA1, 4) == ((rip + 2) >> 32));
}

static void verify_indirect_call_deferred_fetch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t target = CODE_VA + PAGE;
    const uint64_t rip = target - 16;
    const uint64_t rsp = STACK_VA0 + 0x400;
    assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - 16,
                               fixture.code + INDIRECT_CALL_STACK, 16,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(machine, STACK_PA0 + 0x400, target);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    SkrX64RunResult result;

    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && state.registers[4] == rsp - 8);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == rip + 3);
    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, target, rsp - 8, target,
                           SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == rip + 3);
}

static int observe_stack_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    (void)offset;
    unsigned *calls = context;
    ++*calls;
    memset(bytes, 0, size);
    return 1;
}

static int observe_stack_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    (void)offset;
    (void)bytes;
    (void)size;
    unsigned *calls = context;
    ++*calls;
    return 1;
}

static void verify_indirect_call_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + INDIRECT_CALL_MEMORY;
    const uint64_t physical = UINT64_C(0x870000000);
    const uint64_t mmio = STACK_GUARD + 0x400;
    const uint64_t target = CODE_VA + SUBROUTINE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_stack_mmio_read,
                                observe_stack_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    write64(machine, STACK_PA1 + 0x400, target);
    for (unsigned source_is_mmio = 0; source_is_mmio <= 1; ++source_is_mmio) {
        uint64_t rsp = source_is_mmio ? STACK_VA0 + 0x400 : mmio + 8;
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        state.registers[3] = source_is_mmio ? mmio : STACK_VA1 + 0x400;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == mmio);
        assert(result.memory_width == 8 && !result.instructions && !result.mmio_accesses && !calls);
        assert(state.rip == rip && state.rflags == RFLAGS && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);
        assert(read_le(machine, STACK_PA1 + 0x400, 8) == target);
    }
}

static void verify_indirect_jump_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + INDIRECT_JUMP_BASE;
    const uint64_t physical = UINT64_C(0x870000000);
    const uint64_t mmio = STACK_GUARD + 0x400;
    const uint64_t target = CODE_VA + JMP_TARGET;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_stack_mmio_read, observe_stack_mmio_write) ==
           SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    write64(machine, STACK_PA1 + 0x400, target);
    SkrX64SystemState state = initial_state(rip, mmio + 8, 0);
    state.registers[3] = mmio;
    SkrX64SystemState before = state;
    SkrX64RunResult result;

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == mmio);
    assert(result.memory_width == 8 && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == rip && !memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));

    state.registers[3] = STACK_VA1 + 0x400;
    before = state;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && !result.mmio_accesses && !calls);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
    assert(read_le(machine, STACK_PA1 + 0x400, 8) == target);
}

static void verify_application_indirect_call_boundary(SkrX64RunMode mode) {
    const unsigned entries[] = {INDIRECT_CALL_REGISTER, INDIRECT_CALL_STACK};
    for (size_t sample = 0; sample < sizeof entries / sizeof entries[0]; ++sample) {
        SkrX64RunResult result;
        assert(skr_x64_run_code(guest_code + entries[sample], 3, CODE_VA, CODE_VA, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.machine.registers[4] && result.guest_pc == CODE_VA);
    }
}

static void verify_leave_split_fault_and_retry(SkrX64RunMode mode) {
    const struct { unsigned opcode, length, width; uint64_t value; } cases[] = {
        {LEAVE_QWORD, 1, 8, UINT64_C(0x5bc25fa3cc7e90e4)},
        {LEAVE_WORD, 2, 2, UINT64_C(0xb17e)}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint64_t rip = CODE_VA + cases[sample].opcode;
        const unsigned width = cases[sample].width;
        const unsigned fragment = width / 2;
        const unsigned shift = 8 * fragment;
        const uint64_t first_slot = STACK_PA0 + PAGE - fragment;
        const uint64_t value = cases[sample].value;
        const uint64_t rbp = STACK_VA1 - fragment;
        const uint64_t rsp = STACK_VA0 + 0x830;
        const uint64_t readable = STACK_PA1 | (STACK_LEAF & ~PTE_WRITE);
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            Fixture fixture;
            init_fixture(&fixture);
            const SkrMachine *machine = &fixture.machine;
            const uint64_t denied = cpl ? readable & ~PTE_USER : 0;
            const uint32_t error = cpl ? SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER : 0;
            assert(skr_machine_write_le(machine, first_slot, fragment, value) == SKR_MACHINE_OK);
            assert(skr_machine_write_le(machine, STACK_PA1, fragment, value >> shift) == SKR_MACHINE_OK);
            write64(machine, leaf_address(STACK_VA1), denied);

            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            state.registers[5] = rbp;
            state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && !result.exception_entries && state.rip == rip);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == error);
            assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
            assert(result.memory_address == STACK_VA1 && result.memory_width == width);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) == denied);

            write64(machine, leaf_address(STACK_VA1), readable);
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
            assert(state.registers[4] == rbp + width);
            assert(state.registers[5] == (width == 2 ? (rbp & ~UINT64_C(0xffff)) | value : value));
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(state.cs == before.cs && state.ss == before.ss);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) == (readable | PTE_ACCESSED));
            assert((read_le(machine, first_slot, fragment) | (read_le(machine, STACK_PA1, fragment) << shift)) == value);
            assert(read_le(machine, first_slot - 1, 1) == 0xa5 && read_le(machine, STACK_PA1 + fragment, 1) == 0xa5);
        }

        SkrX64RunResult result;
        const uint8_t *entry = guest_code + cases[sample].opcode;
        assert(skr_x64_run_code(entry, cases[sample].length, rip, rip, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == rip);
    }
}

static void verify_leave_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t physical = UINT64_C(0x890000000);
    const uint64_t mmio = STACK_GUARD + 0x100;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_READ,
                                &calls, observe_stack_mmio_read, NULL) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    const uint64_t rip = CODE_VA + LEAVE_QWORD;
    SkrX64SystemState state = initial_state(rip, STACK_VA0 + 0x180, 0);
    state.registers[5] = mmio;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !result.mmio_accesses && !calls && state.rip == rip);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == mmio && result.memory_width == 8);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
}

static void verify_pushf_split_faults_and_retry(SkrX64RunMode mode) {
    const struct { unsigned opcode, length, width; } cases[] = {{PUSHFQ, 1, 8}, {PUSHF, 2, 2}};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint64_t rip = CODE_VA + cases[sample].opcode;
        const unsigned width = cases[sample].width;
        const unsigned fragment = width / 2;
        const uint64_t rsp = STACK_VA1 + fragment;
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            Fixture fixture;
            init_fixture(&fixture);
            const SkrMachine *machine = &fixture.machine;
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
            const SkrX64SystemState before = state;
            SkrX64RunResult result;

            for (unsigned present = 0; present <= 1; ++present) {
                const uint64_t denied = present ? STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) : 0;
                const uint32_t error = SKR_X64_MMU_PF_WRITE | (cpl ? SKR_X64_MMU_PF_USER : 0) |
                                       (present ? SKR_X64_MMU_PF_PRESENT : 0);
                write64(machine, leaf_address(STACK_VA1), denied);
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
                assert(!result.instructions && !result.exception_entries && state.rip == rip);
                assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
                assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == error);
                assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
                assert(result.memory_address == STACK_VA1 && result.memory_width == width);
                assert(!memcmp(state.registers, before.registers, sizeof state.registers));
                assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
                assert(state.cs == before.cs && state.ss == before.ss && !state.page_fault_active);
                assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
                assert(read_le(machine, leaf_address(STACK_VA1), 8) == denied);
                assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
                assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
            }

            write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
            uint64_t expected_registers[16];
            memcpy(expected_registers, before.registers, sizeof expected_registers);
            expected_registers[4] = rsp - width;
            assert(!memcmp(state.registers, expected_registers, sizeof state.registers));
            assert(state.rflags == RFLAGS && state.defined_flags == before.defined_flags);
            assert(state.cs == before.cs && state.ss == before.ss && state.cr2 == STACK_VA1);
            const uint64_t first_slot = STACK_PA0 + PAGE - fragment;
            const uint64_t saved = read_le(machine, first_slot, fragment) |
                                   (read_le(machine, STACK_PA1, fragment) << (fragment * 8));
            assert(saved == RFLAGS);
            assert(read_le(machine, first_slot - 1, 1) == 0xa5);
            assert(read_le(machine, STACK_PA1 + fragment, 1) == 0xa5);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
                   (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
        }

        SkrX64RunResult result;
        const uint8_t *entry = guest_code + cases[sample].opcode;
        assert(skr_x64_run_code(entry, cases[sample].length, rip, rip, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == rip);
    }
}

static void verify_pushf_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t physical = UINT64_C(0x890000000);
    const uint64_t mmio = STACK_GUARD + 0x180;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_WRITE,
                                &calls, NULL, observe_stack_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    const uint64_t rip = CODE_VA + PUSHFQ;
    SkrX64SystemState state = initial_state(rip, mmio + 8, 0);
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !result.mmio_accesses && !calls && state.rip == rip);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == mmio && result.memory_width == 8);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
}

static void verify_movs_widths_and_segments(SkrX64RunMode mode) {
    const struct { unsigned instruction, length, width; uint64_t base; unsigned count; } cases[] = {
        {MOVS_BYTE, 1, 1, 0, 0}, {MOVS_WORD, 2, 2, 0, 0},
        {MOVS_DWORD, 1, 4, 0, 0}, {MOVS_QWORD, 2, 8, 0, 0},
        {MOVS_FS, 2, 1, GDT_VA0, 0}, {MOVS_GS, 2, 1, GDT_VA1, 0},
        {REP_MOVS_WORD, 3, 2, 0, 2}, {REP_MOVS_DWORD, 2, 4, 0, 2}
    };
    const size_t offset = 0x100;
    const uint64_t source_value = UINT64_C(0x9b437611eadda268);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        write64(&fixture.machine, GDT_PA0 + offset, source_value ^ 0xffu);
        write64(&fixture.machine, GDT_PA1 + offset, source_value);
        uint64_t source = cases[sample].base ? offset : GDT_VA1 + offset;
        uint64_t destination = STACK_VA0 + offset;
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
        state.rflags &= ~RFLAGS_DF;
        state.segment_bases.fs = GDT_VA0;
        state.segment_bases.gs = GDT_VA1;
        state.registers[1] = cases[sample].count;
        state.registers[6] = source;
        state.registers[7] = destination;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        unsigned copied = cases[sample].width * (cases[sample].count ? cases[sample].count : 1);
        assert(state.registers[1] == 0 && state.registers[6] == source + copied);
        assert(state.registers[7] == destination + copied && state.rflags == (RFLAGS & ~RFLAGS_DF));
        uint64_t expected = cases[sample].base == GDT_VA0 ? source_value ^ 0xffu : source_value;
        uint64_t mask = UINT64_MAX >> (64 - 8 * copied);
        assert(read_le(&fixture.machine, STACK_PA0 + offset, 8) == ((expected & mask) | (SENTINEL & ~mask)));
    }
}

static void verify_rep_movs_direction_and_zero_count(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const size_t offset = 0x100;
    const uint64_t buffer = STACK_VA0 + offset;
    const uint64_t rip = CODE_VA + REP_MOVS_BYTE;
    const uint8_t input[] = {0x13, 0x28, 0x37, 0x4b, 0x56};
    const uint8_t copied[] = {0x4b, 0x4b, 0x4b, 0x4b, 0x56};
    memcpy(fixture.stack[0] + offset, input, sizeof input);
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.registers[1] = 3;
    state.registers[6] = buffer + 3;
    state.registers[7] = buffer + 2;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2 && state.rflags == RFLAGS);
    assert(state.registers[1] == 0 && state.registers[6] == buffer && state.registers[7] == buffer - 1);
    assert(!memcmp(fixture.stack[0] + offset, copied, sizeof copied));

    const uint64_t source = UINT64_C(0x0000800000000000);
    const uint64_t destination = UINT64_C(0xffff7fffffffffff);
    state = initial_state(rip, STACK_VA1, 0);
    state.registers[6] = source;
    state.registers[7] = destination;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2 && state.rflags == RFLAGS);
    assert(!state.cr2 && state.registers[1] == 0 && state.registers[6] == source && state.registers[7] == destination);
}

static void verify_rep_movs_split_fault_and_resume(SkrX64RunMode mode) {
    const uint64_t first = UINT64_C(0x1020304050607080);
    const uint64_t second = UINT64_C(0xf1e2d3c4b5a69788);
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t source = GDT_VA1 + 0x100;
    const uint64_t destination = STACK_VA1 - 12;
    const uint64_t rip = CODE_VA + REP_MOVS_QWORD;
    write64(machine, GDT_PA1 + 0x100, first);
    write64(machine, GDT_PA1 + 0x108, second);
    write64(machine, leaf_address(STACK_VA1), 0);

    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[1] = 2;
    state.registers[6] = source;
    state.registers[7] = destination;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.instructions == 0 && state.rip == rip && state.rflags == (RFLAGS & ~RFLAGS_DF));
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu.page_fault_error == SKR_X64_MMU_PF_WRITE && state.cr2 == STACK_VA1);
    assert(result.mmu.linear_address == STACK_VA1 && result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(state.registers[1] == 1 && state.registers[6] == source + 8 && state.registers[7] == destination + 8);
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);

    write64(machine, GDT_PA1 + 0x100, 0);
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3 && state.rflags == (RFLAGS & ~RFLAGS_DF));
    assert(state.registers[1] == 0 && state.registers[6] == source + 16 && state.registers[7] == destination + 16);
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)second);
    assert(read_le(machine, STACK_PA1, 4) == second >> 32);
    assert(read_le(machine, STACK_PA1 + 4, 4) == (uint32_t)SENTINEL);
}

static void verify_rep_movs_work_quantum(SkrX64RunMode mode) {
    enum { QUANTUM = 1024, START = 0x100 };
    Fixture fixture;
    init_fixture(&fixture);
    memset(fixture.gdt[1] + START, 0x3c, QUANTUM + 1);
    const uint64_t rip = CODE_VA + REP_MOVS_BYTE;
    const uint64_t source = GDT_VA1 + START;
    const uint64_t destination = STACK_VA0 + START;
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[1] = QUANTUM + 1;
    state.registers[6] = source;
    state.registers[7] = destination;

    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 0 && state.rip == rip);
    assert(state.registers[1] == 1 && state.registers[6] == source + QUANTUM);
    assert(state.registers[7] == destination + QUANTUM);
    assert(!memcmp(fixture.gdt[1] + START, fixture.stack[0] + START, QUANTUM));
    assert(fixture.stack[0][START + QUANTUM] == 0xa5);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2);
    assert(state.registers[1] == 0 && state.registers[6] == source + QUANTUM + 1);
    assert(state.registers[7] == destination + QUANTUM + 1 && fixture.stack[0][START + QUANTUM] == 0x3c);
}

static void verify_string_compare(SkrX64RunMode mode) {
    const unsigned widths[] = {1,2,4,8};
    for (unsigned scan = 0; scan < 2; ++scan)
    for (unsigned wi = 0; wi < 4; ++wi)
    for (unsigned repeat = 0; repeat < 3; ++repeat)
    for (unsigned backward = 0; backward < 2; ++backward) {
        Fixture fixture;
        init_fixture(&fixture);
        const unsigned width = widths[wi];
        unsigned n = 0;
        uint8_t *code = fixture.code + STRING_COMPARE;
        if (repeat) code[n++] = repeat == 1 ? 0xf3 : 0xf2;
        if (width == 2) code[n++] = 0x66;
        if (width == 8) code[n++] = 0x48;
        code[n++] = (uint8_t)((scan ? 0xae : 0xa6) + (width != 1));
        const unsigned offset = 0x180 + (backward ? width : 0);
        const uint64_t source = GDT_VA1 + offset, dest = STACK_VA0 + offset;
        const int step = backward ? -(int)width : (int)width;
        const uint64_t mask = UINT64_MAX >> (64 - width*8);
        const uint64_t value = (UINT64_C(1) << (8*width-1)) - 1;
        /* REPE: equal, then mismatch; REPNE: mismatch, then equal. */
        for (unsigned i = 0; i < 2; ++i) {
            const unsigned at = (unsigned)((int)offset + (int)i*step);
            const int equal = repeat == 2 ? i == 1 : i == 0 && repeat == 1;
            const uint64_t right = equal ? value : (value+1)&mask;
            for (unsigned j = 0; j < width; ++j) {
                fixture.gdt[1][at+j] = (uint8_t)(value >> (8*j));
                fixture.stack[0][at+j] = (uint8_t)(right >> (8*j));
            }
        }
        SkrX64SystemState state = initial_state(CODE_VA + STRING_COMPARE, STACK_VA1, 0);
        if (!backward) state.rflags &= ~RFLAGS_DF;
        state.registers[0] = value;
        state.registers[1] = 3;
        state.registers[6] = source; state.registers[7] = dest;
        const SkrX64SystemState before = state;
        uint8_t expected[PAGE]; memcpy(expected,fixture.stack[0],PAGE);
        SkrX64RunResult result;
        assert(run(&fixture,&state,1,mode,&result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == before.rip+n);
        const unsigned count = repeat ? 2 : 1;
        assert(state.registers[1] == (repeat ? 1u : 3u));
        assert(state.registers[6] == (scan ? source : source + (uint64_t)((int)count*step)));
        assert(state.registers[7] == dest + (uint64_t)((int)count*step));
        assert(state.registers[0] == value && state.registers[4] == before.registers[4]);
        /* equal: PF|ZF; signed max minus signed min: CF|PF|SF|OF. */
        const uint64_t arithmetic = repeat == 2 ? UINT64_C(0x44) : UINT64_C(0x885);
        assert(state.rflags == ((before.rflags & ~UINT64_C(0x8d5)) | arithmetic));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(expected,fixture.stack[0],PAGE));
        assert(read_le(&fixture.machine,leaf_address(STACK_VA0),8) == (STACK_PA0|STACK_LEAF|PTE_ACCESSED));
        if (repeat) {
            state = before; state.registers[1] = 0;
            state.registers[6] = state.registers[7] = UINT64_C(0x0000800000000000);
            assert(run(&fixture,&state,1,mode,&result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(state.rflags == before.rflags && state.registers[1] == 0 &&
                   state.registers[6] == UINT64_C(0x0000800000000000) &&
                   state.registers[7] == state.registers[6]);
        }
    }
    /* First comparison completes, second faults: original flags survive,
       indices/count restart at the faulting element. */
    Fixture fixture; init_fixture(&fixture);
    fixture.code[STRING_COMPARE] = 0xf3; fixture.code[STRING_COMPARE+1] = 0xa6;
    fixture.gdt[1][0x100] = fixture.stack[0][PAGE-1] = 0x35;
    fixture.gdt[1][0x101] = fixture.stack[1][0] = 0x36;
    write64(&fixture.machine,leaf_address(STACK_VA1),0);
    SkrX64SystemState state = initial_state(CODE_VA+STRING_COMPARE,STACK_VA1,0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[1]=2; state.registers[6]=GDT_VA1+0x100; state.registers[7]=STACK_VA1-1;
    const uint64_t original_flags = state.rflags;
    SkrX64RunResult result;
    assert(run(&fixture,&state,1,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && state.rip==CODE_VA+STRING_COMPARE && state.rflags==original_flags);
    assert(state.registers[1]==1 && state.registers[6]==GDT_VA1+0x101 && state.registers[7]==STACK_VA1);
    assert(result.mmu.page_fault_error==0 && state.cr2==STACK_VA1);
    write64(&fixture.machine,leaf_address(STACK_VA1),STACK_PA1|STACK_LEAF);
    assert(run(&fixture,&state,1,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions==1 && state.registers[1]==0 && state.rip==CODE_VA+STRING_COMPARE+2);
    assert((state.rflags & UINT64_C(0x8d5))==0x44);
}

static void verify_stos_widths_and_direction(SkrX64RunMode mode) {
    const struct { unsigned instruction, length, width, repeat; } cases[] = {
        {STOS_BYTE, 1, 1, 0}, {STOS_WORD, 2, 2, 0}, {STOS_DWORD, 1, 4, 0}, {STOS_QWORD, 2, 8, 0},
        {REP_STOS_BYTE, 2, 1, 1}, {REP_STOS_WORD, 3, 2, 1},
        {REP_STOS_DWORD, 2, 4, 1}, {REP_STOS_QWORD, 3, 8, 1}
    };
    const uint64_t accumulator = UINT64_C(0x1765423bfc9ea86d);
    const uint64_t unused_rsi = UINT64_C(0x0000800000000000);
    const size_t start = 0x100;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        for (unsigned backward = 0; backward <= 1; ++backward) {
            Fixture fixture;
            init_fixture(&fixture);
            unsigned width = cases[sample].width;
            size_t offset = start + (backward ? width : 0);
            const uint64_t rip = CODE_VA + cases[sample].instruction;
            SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
            if (!backward) state.rflags &= ~RFLAGS_DF;
            state.registers[0] = accumulator;
            state.registers[1] = cases[sample].repeat ? 2 : width == 1 ? 0 : UINT64_C(0xff00123456780000);
            state.registers[6] = unused_rsi;
            state.registers[7] = STACK_VA0 + offset;
            SkrX64SystemState expected = state;
            const size_t elements = cases[sample].repeat ? 2 : 1;
            const size_t written = elements * width;
            expected.registers[7] = STACK_VA0 + (backward ? offset - written : offset + written);
            if (cases[sample].repeat) expected.registers[1] = 0;
            uint8_t bytes[2 * 8 + 2];
            memset(bytes, 0xa5, sizeof bytes);
            for (size_t element = 0; element < elements; ++element) {
                size_t index = backward ? offset - element * width : offset + element * width;
                for (unsigned byte = 0; byte < width; ++byte)
                    bytes[index - start + 1 + byte] = (uint8_t)(accumulator >> (byte * 8));
            }

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
            assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
            assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
            assert(!memcmp(fixture.stack[0] + start - 1, bytes, sizeof bytes));
            assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
            assert(read_le(&fixture.machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
        }
    }
}

static void verify_rep_stos_split_fault_and_resume(SkrX64RunMode mode) {
    const uint64_t first = UINT64_C(0x1020304050607080);
    const uint64_t second = UINT64_C(0xf1e2d3c4b5a69788);
    const uint64_t rip = CODE_VA + REP_STOS_QWORD;
    const uint64_t rsp = STACK_VA1 + 0x100;
    const uint64_t destination = STACK_VA1 - 12;
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    write64(machine, leaf_address(STACK_VA1), 0);

    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[0] = first;
    state.registers[1] = 2;
    state.registers[6] = UINT64_C(0x0000800000000000);
    state.registers[7] = destination;
    SkrX64SystemState expected = state;
    expected.registers[1] = 1;
    expected.registers[7] += 8;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.exception_entries && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == SKR_X64_MMU_PF_WRITE);
    assert(result.mmu.linear_address == STACK_VA1 && result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(state.cr2 == STACK_VA1 && state.rip == rip && state.rflags == expected.rflags);
    assert(state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
           (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
    assert(!read_le(machine, leaf_address(STACK_VA1), 8));

    /* A different accumulator distinguishes the resumed element from the committed one. */
    state.registers[0] = second;
    expected.registers[0] = second;
    expected.registers[1] = 0;
    expected.registers[7] += 8;
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3 && state.rflags == expected.rflags);
    assert(state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)second);
    assert(read_le(machine, STACK_PA1, 4) == second >> 32);
    assert(read_le(machine, STACK_PA1 + 4, 4) == (uint32_t)SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
           (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
}

static void verify_rep_stos_zero_count_and_quantum(SkrX64RunMode mode) {
    enum { QUANTUM = 1024, START = 0x100 };
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = CODE_VA + REP_STOS_BYTE;
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.registers[0] = UINT64_C(0x1765423bfc9ea86d);
    state.registers[6] = UINT64_C(0x0000800000000000);
    state.registers[7] = UINT64_C(0xffff7fffffffffff);
    SkrX64SystemState expected = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2 && !state.cr2);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));

    state.rip = rip;
    state.rflags &= ~RFLAGS_DF;
    state.registers[1] = QUANTUM + 1;
    state.registers[7] = STACK_VA0 + START;
    expected = state;
    expected.registers[1] = 1;
    expected.registers[7] += QUANTUM;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!result.instructions && state.rip == rip);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    uint8_t bytes[QUANTUM + 2];
    memset(bytes, 0x6d, QUANTUM);
    bytes[QUANTUM] = bytes[QUANTUM + 1] = 0xa5;
    assert(!memcmp(fixture.stack[0] + START, bytes, sizeof bytes));

    expected.registers[1] = 0;
    ++expected.registers[7];
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    bytes[QUANTUM] = 0x6d;
    assert(!memcmp(fixture.stack[0] + START, bytes, sizeof bytes));
}

static int observe_stos_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    (void)offset;
    (void)bytes;
    (void)size;
    ++*(unsigned *)context;
    return 1;
}

static void verify_stos_ram_only(SkrX64RunMode mode) {
    const uint64_t mmio_pa = UINT64_C(0x880000000);
    Fixture fixture;
    init_fixture(&fixture);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, mmio_pa, PAGE, SKR_MACHINE_WRITE,
                                &calls, NULL, observe_stos_mmio_write) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(STACK_GUARD), mmio_pa | STACK_LEAF);
    const uint64_t rip = CODE_VA + STOS_BYTE;
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.registers[0] = 0x6d;
    state.registers[1] = 7;
    state.registers[6] = UINT64_C(0x0000800000000000);
    state.registers[7] = STACK_GUARD;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == STACK_GUARD);
    assert(result.memory_width == 1 && result.mmu_status == SKR_X64_MMU_OK);
    assert(!calls && !result.mmio_accesses && !result.instructions && state.rip == rip);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(&fixture.machine, leaf_address(STACK_GUARD), 8) == (mmio_pa | STACK_LEAF));
}

static void verify_rep_ret_witness(SkrX64RunMode mode) {
    /* Actual Alpine apk/OpenSSL stop after MOVD was fixed. RIP, RSP, RAX,
     * RCX and flags are captured. Return-slot data was not logged: the return
     * target, other registers, descriptor tables and paging are scaffolding. */
    const uint64_t rip = UINT64_C(0x7f5200ee94c2), rsp = UINT64_C(0x7ffc0783b2b8);
    const uint64_t code_pa = UINT64_C(0x990000000), target = CODE_VA + TARGET;
    uint8_t code[PAGE] = {0}; code[rip & (PAGE - 1)] = 0xf3; code[(rip & (PAGE - 1)) + 1] = 0xc3;
    Fixture fixture; init_fixture(&fixture); SkrMachine *machine = &fixture.machine;
    assert(skr_machine_map_ram(machine, code_pa, code, sizeof code,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    map_page_table_path(machine, rip); map_page_table_path(machine, rsp);
    write64(machine, leaf_address(rip), code_pa | PTE_PRESENT | PTE_USER);
    const uint64_t stack_entry = STACK_PA0 | (STACK_LEAF & ~PTE_WRITE);
    write64(machine, leaf_address(rsp), stack_entry);
    write64(machine, STACK_PA0 + (rsp & (PAGE - 1)), target);
    uint8_t stack[sizeof fixture.stack]; memcpy(stack, fixture.stack, sizeof stack);
    SkrX64SystemState state = initial_state(rip, rsp, 3);
    state.registers[0] = 0xa071; state.registers[1] = 0;
    state.rflags = 0x206; state.defined_flags = 0x7b;
    state.x87 = (SkrX64X87Environment){.control = 0x37f, .tag = 0xffff, .initialized = 1};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    state.fx.initialized = 1; state.fx.mxcsr = 0x1f80;
#endif
    SkrX64SystemState expected = state; expected.registers[4] += 8;
    SkrX64RunResult result;
    const SkrX64RunStatus status = run_at(&fixture, rip, &state, 1, mode, &result);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "Alpine REP RET witness: status=%s retired=%zu rip=%016" PRIx64 "\n",
                skr_x64_run_status_name(status), result.instructions, state.rip);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(state.rip == target && !memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(state.cs == expected.cs && state.ss == expected.ss);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    assert(!memcmp(&state.fx, &expected.fx, sizeof state.fx));
#endif
    assert(!memcmp(&state.x87, &expected.x87, sizeof state.x87));
    assert(result.memory_address == rsp && result.memory_width == 8 && !result.mmio_accesses);
    assert(read_le(machine, leaf_address(rsp), 8) == (stack_entry | PTE_ACCESSED));
    assert(!memcmp(stack, fixture.stack, sizeof stack));
}

static void verify_rep_ret_stack(SkrX64RunMode mode) {
    static const uint64_t counts[] = {0, 1, UINT64_MAX};
    const uint64_t rip = CODE_VA + NEAR_RETURN, rsp = STACK_VA1 - 4, target = CODE_VA + TARGET;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3)
        for (unsigned count = 0; count < sizeof counts/sizeof counts[0]; ++count)
            for (unsigned flags = 0; flags < 4; ++flags) {
                Fixture fixture; init_fixture(&fixture); SkrMachine *machine = &fixture.machine;
                fixture.code[NEAR_RETURN] = 0xf3; fixture.code[NEAR_RETURN + 1] = 0xc3;
                assert(skr_machine_write_le(machine, STACK_PA0 + PAGE - 4, 4, (uint32_t)target) == SKR_MACHINE_OK);
                assert(skr_machine_write_le(machine, STACK_PA1, 4, target >> 32) == SKR_MACHINE_OK);
                write64(machine, leaf_address(STACK_VA0), STACK_PA0 | (STACK_LEAF & ~PTE_WRITE));
                write64(machine, leaf_address(STACK_VA1), STACK_PA1 | (STACK_LEAF & ~PTE_WRITE));
                uint8_t stack[sizeof fixture.stack]; memcpy(stack, fixture.stack, sizeof stack);
                SkrX64SystemState state = initial_state(rip, rsp, cpl);
                state.registers[1] = counts[count];
                state.rflags = 0x206 | (flags & 1 ? 0x40 : 0) | (flags & 2 ? RFLAGS_DF : 0);
                SkrX64SystemState expected = state; expected.registers[4] += 8;
                SkrX64RunResult result;
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == target);
                assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
                assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
                assert(state.cs == expected.cs && state.ss == expected.ss && !result.mmio_accesses);
                assert(result.memory_address == rsp && result.memory_width == 8);
                assert(!memcmp(stack, fixture.stack, sizeof stack));
                assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
                    (STACK_PA0 | (STACK_LEAF & ~PTE_WRITE) | PTE_ACCESSED));
                assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
                    (STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) | PTE_ACCESSED));
            }
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) for (unsigned fault = 1; fault <= 4; ++fault) {
        if (fault == 2 && !cpl) continue; /* supervisor pages are readable at CPL0 */
        Fixture fixture; init_fixture(&fixture); SkrMachine *machine = &fixture.machine;
        fixture.code[NEAR_RETURN] = 0xf3; fixture.code[NEAR_RETURN + 1] = 0xc3;
        const uint64_t value = fault == 4 ? UINT64_C(0x0000800000000000) : target;
        assert(skr_machine_write_le(machine, STACK_PA0 + PAGE - 4, 4, (uint32_t)value) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, STACK_PA1, 4, value >> 32) == SKR_MACHINE_OK);
        uint64_t second_entry = STACK_PA1 | STACK_LEAF;
        unsigned calls = 0;
        if (fault == 1) second_entry = 0;
        if (fault == 2) second_entry &= ~PTE_USER;
        if (fault == 3) {
            const uint64_t mmio_pa = UINT64_C(0x880000000);
            assert(skr_machine_map_mmio(machine, mmio_pa, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                &calls, observe_stack_mmio_read, observe_stack_mmio_write) == SKR_MACHINE_OK);
            second_entry = mmio_pa | STACK_LEAF;
        }
        write64(machine, leaf_address(STACK_VA1), second_entry);
        uint8_t stack[sizeof fixture.stack]; memcpy(stack, fixture.stack, sizeof stack);
        SkrX64SystemState state = initial_state(rip, rsp, cpl), before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == (fault <= 2 ? SKR_X64_RUN_INTERRUPT_FAULT :
            fault == 3 ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_EXECUTION_FAILED));
        assert(!result.instructions && !result.mmio_accesses && !calls && state.rip == rip);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(stack, fixture.stack, sizeof stack));
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == second_entry);
        if (fault <= 2) {
            assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
            assert(result.mmu.page_fault_error == ((cpl ? SKR_X64_MMU_PF_USER : 0) |
                (fault == 2 ? SKR_X64_MMU_PF_PRESENT : 0)));
        } else {
            assert(result.memory_status == (fault == 3 ? SKR_MACHINE_NOT_RAM : SKR_MACHINE_RANGE));
        }
        write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
        assert(skr_machine_write_le(machine, STACK_PA1, 4, target >> 32) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, STACK_PA0 + PAGE - 4, 4, (uint32_t)target) == SKR_MACHINE_OK);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target && state.registers[4] == rsp + 8);
        assert(state.registers[1] == before.registers[1] && state.rflags == before.rflags);
    }
}

static void verify_rep_ret_prefix_boundaries(SkrX64RunMode mode) {
    const uint8_t witness[] = {0xf3, 0xc3};
    const SkrX64SystemInstruction decoded = skr_x64_decode_system(witness, sizeof witness, CODE_VA);
    assert(decoded.opcode == SKR_X64_SYSTEM_RETURN_NEAR && decoded.length == 2);
    assert(!decoded.repeat && !decoded.operand16 && !decoded.address32);
    const SkrX64SystemInstruction short_code = skr_x64_decode_system(witness, 1, CODE_VA);
    assert(short_code.incomplete && short_code.opcode == SKR_X64_SYSTEM_NONE);
    const struct { uint8_t code[8]; size_t length; } refused[] = {
        {{0xf2,0xc3},2}, {{0xf3,0xf3,0xc3},3}, {{0xf2,0xf3,0xc3},3}, {{0xf3,0xf2,0xc3},3},
        {{0xf0,0xf3,0xc3},3}, {{0xf3,0xf0,0xc3},3}, {{0x66,0xf3,0xc3},3}, {{0xf3,0x66,0xc3},3},
        {{0x67,0xf3,0xc3},3}, {{0xf3,0x67,0xc3},3}, {{0xf3,0x48,0xc3},3},
        {{0xf3,0x64,0xc3},3}, {{0xf3,0x65,0xc3},3}, {{0xf3,0x3e,0xc3},3},
        {{0xf3,0xc2,0,0},4}, {{0xf3,0xcb},2}, {{0xf3,0xcf},2}, {{0xf3,0xc9},2},
        {{0xf3,0x50},2}, {{0xf3,0xff,0xd0},3}, {{0xf3,0xe8,0,0,0,0},6}, {{0xf3,0xf4},2}
    };
    for (unsigned i = 0; i < sizeof refused/sizeof refused[0]; ++i) {
        Fixture fixture; init_fixture(&fixture);
        memcpy(fixture.code, refused[i].code, refused[i].length);
        SkrX64SystemState state = initial_state(CODE_VA, STACK_VA0 + 0x100, 3), before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.memory_width && !result.mmio_accesses);
        assert(state.rip == before.rip && !memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(skr_x64_run_code(refused[i].code, refused[i].length, CODE_VA, CODE_VA, 1, mode,
            &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    }
    Fixture fixture; init_fixture(&fixture);
    const uint64_t rip = CODE_VA + PAGE - 1, rsp = STACK_VA1 + 0x100;
    assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - 1, (uint8_t *)witness, 1,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(CODE_VA + PAGE), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0), before = state;
    SkrX64RunResult result;
    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, CODE_VA + PAGE, SKR_X64_MMU_PF_INSTRUCTION);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(&fixture.machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
}

static void verify_application_ret_stays_terminal(SkrX64RunMode mode) {
    const struct { uint8_t code[2]; size_t length; } forms[] = {{{0xc3},1}, {{0xf3,0xc3},2}};
    for (unsigned i = 0; i < sizeof forms/sizeof forms[0]; ++i) {
        SkrX64RunResult result;
        assert(skr_x64_run_code(forms[i].code, forms[i].length, CODE_VA, CODE_VA, 1, mode, &result) == SKR_X64_RUN_OK);
        assert(result.instructions == 1 && result.guest_pc == CODE_VA + forms[i].length);
        assert(result.machine.registers[4] == 0);
    }
}

static void verify_x87_environment(SkrX64RunMode mode) {
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint64_t rsp = STACK_VA1 - 15;
        SkrX64SystemState state = initial_state(CODE_VA + X87_INIT, rsp, cpl);
        state.registers[0] = UINT64_C(0xfedcba9876543210);
        state.x87 = (SkrX64X87Environment){.control = 0x077f, .status = 0xffff,
                                           .tag = 0x1234, .initialized = 1};
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + X87_SW_MEM);
        assert(state.x87.control == 0x037f && !state.x87.status && state.x87.tag == 0xffff);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + X87_CW_MEM);
        assert(fixture.stack[0][PAGE-1] == 0 && fixture.stack[1][0] == 0);
        assert(fixture.stack[1][1] == 0xa5 && fixture.stack[0][PAGE-2] == 0xa5);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + X87_SW_AX);
        assert(read_le(&fixture.machine, STACK_PA0 + PAGE - 3, 2) == 0x037f);
        assert(fixture.stack[0][PAGE-4] == 0xa5);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        state.x87.status = 0xffff;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + X87_CLEAR);
        assert(state.registers[0] == UINT64_C(0xfedcba987654ffff));
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + X87_CLEAR + 2);
        assert(state.x87.status == 0x7f00 && state.x87.control == 0x037f && state.x87.tag == 0xffff);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    }
}

static void verify_x87_environment_prefixes(SkrX64RunMode mode) {
    static const uint8_t forms[][2] = {
        {0xdb, 0xe3}, {0xdb, 0xe2}, {0xdf, 0xe0}, {0xdd, 0x3b}, {0xd9, 0x3b}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned form = 0; form < sizeof forms / sizeof forms[0]; ++form) {
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            for (unsigned operand16 = 0; operand16 < 2; ++operand16) {
                for (unsigned prefix = 0; prefix <= 16; ++prefix) {
                    uint8_t *code = fixture.code + X87_INIT;
                    unsigned len = 0;
                    if (operand16) code[len++] = 0x66;
                    unsigned rex = prefix ? 0x40 + prefix - 1 : 0;
                    if (rex) code[len++] = (uint8_t)rex;
                    memcpy(code + len, forms[form], 2);
                    len += 2;
                    SkrX64SystemState state = initial_state(CODE_VA + X87_INIT, STACK_VA1, cpl);
                    state.registers[0] = UINT64_C(0x9876543212346789);
                    state.registers[3] = STACK_VA1;
                    state.registers[11] = STACK_VA1 + 4;
                    state.x87 = (SkrX64X87Environment){.control = 0x077f, .status = 0xefab,
                                                       .tag = 0x1234, .initialized = 1};
                    SkrX64SystemState expected = state;
                    uint8_t bytes[8];
                    memset(bytes, 0xa5, sizeof bytes);
                    memcpy(fixture.stack[1], bytes, sizeof bytes);
                    if (form == 0) {
                        expected.x87.control = 0x037f;
                        expected.x87.status = 0;
                        expected.x87.tag = 0xffff;
                    } else if (form == 1) {
                        expected.x87.status &= (uint16_t)~0x80ffu;
                    } else if (form == 2) {
                        expected.registers[0] = UINT64_C(0x987654321234efab);
                    } else {
                        uint16_t word = form == 3 ? state.x87.status : state.x87.control;
                        unsigned offset = (rex & 1) ? 4 : 0;
                        bytes[offset] = (uint8_t)word;
                        bytes[offset + 1] = (uint8_t)(word >> 8);
                    }
                    SkrX64RunResult result;
                    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                    assert(result.instructions == 1 && state.rip == expected.rip + len);
                    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
                    assert(state.x87.control == expected.x87.control && state.x87.tag == expected.x87.tag);
                    assert(state.x87.status == expected.x87.status && state.x87.initialized);
                    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
                    assert(!memcmp(fixture.stack[1], bytes, sizeof bytes));
                }
            }
        }
    }
}

/* All three segment-base choices write to distinct offsets within one page. */
static void verify_x87_address32(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    map_page_table_path(&fixture.machine, (uint32_t)STACK_VA1);
    for (unsigned store = 0; store < 2; ++store) {
        for (unsigned segment = 0; segment < 3; ++segment) {
            for (unsigned form = 0; form < 3; ++form) {
                const uint64_t rip = CODE_VA + X87_INIT;
                SkrX64SystemState state = initial_state(rip, STACK_VA1, 3);
                state.x87 = (SkrX64X87Environment){.status = 0x2345, .control = 0x077f,
                                                   .tag = 0xffff, .initialized = 1};
                state.segment_bases.fs = CODE_VA + 4;
                state.segment_bases.gs = CODE_VA + 8;
                uint8_t *code = fixture.code + X87_INIT;
                unsigned n = 0;
                if (segment) code[n++] = segment == 1 ? 0x64 : 0x65;
                code[n++] = 0x67;
                if (form == 0) code[n++] = 0x43; /* REX.XB */
                code[n++] = store ? 0xdd : 0xd9;
                if (form == 0) {
                    code[n++] = 0x7c; code[n++] = 0x88; code[n++] = 8;
                    /* [r8d + r9d*4 + 8] wraps to the target offset. */
                    state.registers[8] = UINT64_C(0x87654321fffffff0);
                    state.registers[9] = UINT64_C(0x1234567800000002) + (uint32_t)STACK_VA1 / 4;
                } else {
                    uint32_t disp = (uint32_t)STACK_VA1;
                    if (form == 1) {
                        code[n++] = 0x3d; /* EIP relative */
                        disp -= (uint32_t)(rip + n + 4);
                    } else {
                        code[n++] = 0x3c; code[n++] = 0x25; /* SIB, no base/index */
                    }
                    for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
                }
                uint8_t expected[12];
                memset(expected, 0xa5, sizeof expected);
                memcpy(fixture.stack[1], expected, sizeof expected);
                expected[segment * 4] = store ? 0x45 : 0x7f;
                expected[segment * 4 + 1] = store ? 0x23 : 0x07;
                SkrX64RunResult result;
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == rip + n);
                assert(!memcmp(fixture.stack[1], expected, sizeof expected));
            }
        }
    }
}

/* Physical sample12 entered the pinned static BusyBox ELF and stopped at
 * entry+0x1b. Its 67 E8 has no address-size-dependent operand. */
static void verify_address_override_relative_call(SkrX64RunMode mode) {
    const uint64_t witness_rip = UINT64_C(0x4a659b);
    const uint8_t witness[] = {0x67, 0xe8, 0xbf, 0x2a, 0, 0};
    const uint64_t rsp = STACK_VA0 + 0x400;
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    uint8_t exact_page[PAGE] = {0};
    const uint64_t exact_pa = UINT64_C(0x880000000);
    memcpy(exact_page + (witness_rip & (PAGE - 1)), witness, sizeof witness);
    assert(skr_machine_map_ram(&fixture.machine, exact_pa, exact_page, PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    map_page_table_path(machine, witness_rip);
    write64(machine, leaf_address(witness_rip), exact_pa | PTE_PRESENT | PTE_USER);
    SkrX64SystemState state = initial_state(witness_rip, rsp, 3);
    SkrX64SystemState before = state;
    SkrX64RunResult result;
    /* Old production fails this first exact-byte/CPL3 admission assertion. */
    assert(run_at(&fixture, witness_rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == UINT64_C(0x4a9060));
    assert(state.registers[4] == rsp - 8 && result.memory_width == 8);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == UINT64_C(0x4a65a1));
    before.registers[4] -= 8;
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);

    /* Nonzero upper RIP/RSP bits survive both positive and negative rel32;
     * CALL/RET use the six-byte return address and an eight-byte stack slot. */
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (unsigned backward = 0; backward <= 1; ++backward) {
            init_fixture(&fixture);
            const unsigned offset = backward ? BACKWARD_CALL : CALL;
            uint8_t *code = fixture.code + offset;
            const int32_t delta = (int32_t)SUBROUTINE - (int32_t)(offset + 6);
            code[0] = 0x67; code[1] = 0xe8;
            for (unsigned i = 0; i < 4; ++i) code[2 + i] = (uint8_t)((uint32_t)delta >> (i * 8));
            state = initial_state(CODE_VA + offset, rsp, cpl);
            before = state;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + SUBROUTINE);
            assert(state.registers[4] == rsp - 8 && state.rflags == before.rflags);
            assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == CODE_VA + offset + 6);
            assert(read_le(machine, STACK_PA0 + 0x3f0, 8) == SENTINEL);
            assert(read_le(machine, STACK_PA0 + 0x400, 8) == SENTINEL);
            assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 2 && state.rip == CODE_VA + offset + 6);
            assert(state.registers[4] == rsp && state.registers[10] == CODE_VA + offset + 6);
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        }
    }

    /* Extreme signed displacements must not become unsigned or truncate RIP. */
    const int32_t displacements[] = {INT32_MIN, -6, 0, INT32_MAX};
    for (size_t sample = 0; sample < sizeof displacements / sizeof displacements[0]; ++sample) {
        init_fixture(&fixture);
        fixture.code[0] = 0x67; fixture.code[1] = 0xe8;
        for (unsigned i = 0; i < 4; ++i)
            fixture.code[2 + i] = (uint8_t)((uint32_t)displacements[sample] >> (i * 8));
        state = initial_state(CODE_VA, rsp, 3);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + 6 + (uint64_t)(int64_t)displacements[sample]);
        assert(state.registers[4] == rsp - 8 && state.rflags == RFLAGS);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == CODE_VA + 6);
    }

    /* Canonical checking still precedes every stack mutation. */
    init_fixture(&fixture);
    const uint64_t target = UINT64_C(0x0000800000000000), edge = target - PAGE;
    const uint8_t noncanonical[] = {0x67, 0xe8, 0xfa, 0x0f, 0, 0};
    memcpy(fixture.code, noncanonical, sizeof noncanonical);
    map_page_table_path(machine, edge);
    write64(machine, leaf_address(edge), CODE_PA | PTE_PRESENT);
    state = initial_state(edge, rsp, 0);
    before = state;
    assert(run_at(&fixture, edge, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(!result.instructions && result.memory_status == SKR_MACHINE_RANGE && result.memory_address == target);
    assert(state.rip == edge && !memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);

    /* The existing checked stack path also refuses MMIO without callbacks. */
    init_fixture(&fixture);
    memcpy(fixture.code, witness, sizeof witness);
    const uint64_t mmio_pa = UINT64_C(0x870000000), mmio = STACK_GUARD + 0x400;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, mmio_pa, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_stack_mmio_read, observe_stack_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), mmio_pa | STACK_LEAF);
    state = initial_state(CODE_VA, mmio + 8, 0);
    before = state;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !result.mmio_accesses && !calls && result.memory_width == 8);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == mmio);
    assert(state.rip == before.rip && !memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (mmio_pa | STACK_LEAF));

    /* No blanket address-size, REX, repeat, segment or operand-size admission. */
    const struct { uint8_t code[9]; unsigned length; } refused[] = {
        {{0x67, 0xc3}, 2}, {{0x67, 0x50}, 2}, {{0x67, 0x6a, 1}, 3},
        {{0x67, 0xff, 0xd0}, 3}, {{0x67, 0xff, 0x10}, 3},
        {{0x67, 0xe9, 0, 0, 0, 0}, 6}, {{0x67, 0x8b, 0x00}, 3}, {{0x67, 0xa4}, 2},
        {{0x66, 0x67, 0xe8, 0, 0, 0, 0}, 7}, {{0x67, 0x66, 0xe8, 0, 0, 0, 0}, 7},
        {{0x67, 0x48, 0xe8, 0, 0, 0, 0}, 7}, {{0x67, 0x67, 0xe8, 0, 0, 0, 0}, 7},
        {{0xf0, 0x67, 0xe8, 0, 0, 0, 0}, 7}, {{0xf2, 0x67, 0xe8, 0, 0, 0, 0}, 7},
        {{0xf3, 0x67, 0xe8, 0, 0, 0, 0}, 7}, {{0x64, 0x67, 0xe8, 0, 0, 0, 0}, 7},
        {{0x65, 0x67, 0xe8, 0, 0, 0, 0}, 7}, {{0x3e, 0x67, 0xe8, 0, 0, 0, 0}, 7}
    };
    init_fixture(&fixture);
    uint8_t unchanged[2][PAGE];
    memcpy(unchanged, fixture.stack, sizeof unchanged);
    for (size_t sample = 0; sample < sizeof refused / sizeof refused[0]; ++sample) {
        if (now_supported(refused[sample].code, refused[sample].length)) continue;
        memcpy(fixture.code, refused[sample].code, refused[sample].length);
        state = initial_state(CODE_VA, rsp, 3);
        before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.memory_width && !result.mmio_accesses);
        assert(state.rip == before.rip && !memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(fixture.stack, unchanged, sizeof unchanged));
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    }
    for (size_t length = 1; length < sizeof witness; ++length) {
        const SkrX64SystemInstruction decoded = skr_x64_decode_system(witness, length, witness_rip);
        assert(decoded.opcode == SKR_X64_SYSTEM_NONE && decoded.incomplete);
    }
    const SkrX64SystemInstruction decoded = skr_x64_decode_system(witness, sizeof witness, witness_rip);
    assert(decoded.opcode == SKR_X64_SYSTEM_CALL_NEAR && decoded.length == 6);
    assert(decoded.immediate == 0x2abf && !decoded.address32 && !decoded.operand16);
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(witness, sizeof witness, witness_rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(!lift.instruction_count && !program.instruction_count && !lift.needs_more);
    usir_program_free(&program);
}

static void verify_tls_call(SkrX64RunMode mode) {
    /* G03 libLLVM.so.20.1+0x48bf65b. Map the real instruction address
     * only. The PLT target must not be fetched on the CALL retirement. */
    const uint64_t pc = UINT64_C(0x7017dc2bf65b), pa = UINT64_C(0x880000000);
    const uint8_t bytes[] = {0x66, 0x66, 0x48, 0xe8, 0xad, 0x10, 0x5a, 0xfc};
    const uint64_t rsp = STACK_VA0 + 0x400;
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    uint8_t page[PAGE] = {0};
    memcpy(page + (pc & (PAGE - 1)), bytes, sizeof bytes);
    assert(skr_machine_map_ram(&fixture.machine, pa, page, PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    map_page_table_path(machine, pc);
    write64(machine, leaf_address(pc), pa | PTE_PRESENT | PTE_USER);
    SkrX64SystemState state = initial_state(pc, rsp, 3), before = state;
    SkrX64RunResult result;
    assert(run_at(&fixture, pc, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == UINT64_C(0x7017d8860710));
    assert(result.memory_width == 8 && result.memory_address == rsp - 8);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == pc + 8);
    before.registers[4] -= 8;
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);

    for (unsigned n = 0; n <= 9; ++n) {
        for (unsigned rex = 0x48; rex <= 0x4f; ++rex) {
            uint8_t code[15];
            memset(code, 0x66, sizeof code);
            code[n] = (uint8_t)rex;
            memcpy(code + n + 1, bytes + 3, 5);
            for (size_t length = 1; length < n + 6u; ++length) {
                SkrX64SystemInstruction partial = skr_x64_decode_system(code, length, pc);
                assert(partial.opcode == SKR_X64_SYSTEM_NONE && partial.incomplete);
            }
            SkrX64SystemInstruction decoded = skr_x64_decode_system(code, sizeof code, pc);
            assert(decoded.opcode == SKR_X64_SYSTEM_CALL_NEAR && decoded.length == n + 6);
            assert(!decoded.operand16 && !decoded.address32);
            assert(decoded.immediate == (uint64_t)(int64_t)-61206355);
        }
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            for (unsigned backward = 0; backward <= 1; ++backward) {
                init_fixture(&fixture);
                unsigned start = backward ? BACKWARD_CALL : CALL;
                uint8_t *code = fixture.code + start;
                memset(code, 0x66, n);
                code[n] = 0x48;
                code[n + 1] = 0xe8;
                unsigned end = start + n + 6;
                uint32_t delta = SUBROUTINE - end;
                for (unsigned j = 0; j < 4; ++j) code[n + 2 + j] = (uint8_t)(delta >> (8 * j));
                state = initial_state(CODE_VA + start, rsp, cpl);
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == CODE_VA + SUBROUTINE);
                assert(state.registers[4] == rsp - 8 && state.rflags == RFLAGS);
                assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == CODE_VA + end);
                assert(read_le(machine, STACK_PA0 + 0x3f0, 8) == SENTINEL);
                assert(read_le(machine, STACK_PA0 + 0x400, 8) == SENTINEL);
                assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 2 && state.rip == CODE_VA + end);
                assert(state.registers[4] == rsp && state.registers[10] == CODE_VA + end);
                assert(state.rflags == RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            }
        }
    }

    /* A missing code page takes priority over an incomplete decode at
     * each prefix and displacement boundary, without touching the stack. */
    for (size_t length = 1; length < sizeof bytes; ++length) {
        init_fixture(&fixture);
        const uint64_t rip = CODE_VA + PAGE - length;
        const uint64_t sp = STACK_VA1 + 0x100;
        memcpy(page, bytes, length);
        assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - length, page, length,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        write64(machine, leaf_address(CODE_VA + PAGE), 0);
        state = initial_state(rip, sp, 0);
        before = state;
        assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        verify_unhandled_fault(&state, &result, rip, sp, CODE_VA + PAGE, SKR_X64_MMU_PF_INSTRUCTION);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
        assert(read_le(machine, STACK_PA1 + 0xf8, 8) == SENTINEL);
    }

    /* A split return-address write must be all-or-nothing on #PF. */
    init_fixture(&fixture);
    const uint8_t split[] = {0x66,0x66,0x48,0xe8,SUBROUTINE - 8,0,0,0};
    memcpy(fixture.code, split, sizeof split);
    state = initial_state(CODE_VA, STACK_VA1 + 4, 0);
    write64(machine, leaf_address(STACK_VA1), 0);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, CODE_VA, STACK_VA1 + 4, STACK_VA1, SKR_X64_MMU_PF_WRITE);
    assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.rip == CODE_VA + SUBROUTINE && state.registers[4] == STACK_VA1 - 4);
    assert((read_le(machine, STACK_PA0 + PAGE - 4, 4) |
           (read_le(machine, STACK_PA1, 4) << 32)) == CODE_VA + 8);

    const uint8_t refused[][16] = {
        {0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x48,0xe8},
        {0x66,0x66,0x48,0x68}, {0x66,0x66,0x48,0xff,0xd0}, {0x66,0x66,0x48,0xe9},
        {0x66,0x66,0x40,0xe8}, {0x48,0x66,0xe8}, {0x66,0xe8}, {0xf0,0x66,0x48,0xe8},
        {0xf3,0x66,0x48,0xe8}, {0x67,0x66,0x48,0xe8}
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
        SkrX64SystemInstruction decoded = skr_x64_decode_system(refused[i], sizeof refused[i], pc);
        assert(decoded.opcode == SKR_X64_SYSTEM_NONE && !decoded.incomplete);
    }
}

static void verify_stack(SkrX64RunMode mode) {
    verify_tls_call(mode);
    verify_rep_ret_witness(mode);
    verify_rep_ret_stack(mode);
    verify_rep_ret_prefix_boundaries(mode);
    verify_address_override_relative_call(mode);
    verify_x87_address32(mode);
    verify_x87_environment(mode);
    verify_x87_environment_prefixes(mode);
    verify_push_call_and_return(mode, 0);
    verify_push_call_and_return(mode, 3);
    verify_push_call_write_faults(mode);
    verify_backward_call(mode);
    verify_noncanonical_near_targets(mode);
    verify_far_return_stack_read_fault(mode);
    verify_far_return_descriptor_fault(mode);
    verify_pop_register(mode);
    verify_memory_stack(mode);
    verify_popfq_privilege(mode);
    verify_rflags_id(mode);
    verify_popfq_precise_faults(mode);
    verify_register_jump(mode);
    verify_notrack_memory(mode);
    verify_register_jump_deferred_fetch(mode);
    verify_indirect_jump_memory(mode);
    verify_indirect_jump_precise_faults(mode);
    verify_indirect_jump_deferred_fetch(mode);
    verify_indirect_jump_ram_only(mode);
    verify_indirect_call_round_trip(mode);
    verify_indirect_call_precise_faults(mode);
    verify_indirect_call_deferred_fetch(mode);
    verify_indirect_call_ram_only(mode);
    verify_application_indirect_call_boundary(mode);
    verify_leave_split_fault_and_retry(mode);
    verify_leave_ram_only(mode);
    verify_pushf_split_faults_and_retry(mode);
    verify_pushf_ram_only(mode);
    verify_signed_dword_division(mode);
    verify_divide_error_and_retry(mode);
    verify_unsigned_qword_division(mode);
    verify_qword_multiplication(mode);
    verify_unsigned_dword_division(mode);
    verify_signed_memory_dword_division(mode);
    verify_unsigned_qword_divide_error_and_retry(mode);
    verify_movs_widths_and_segments(mode);
    verify_rep_movs_direction_and_zero_count(mode);
    verify_rep_movs_split_fault_and_resume(mode);
    verify_rep_movs_work_quantum(mode);
    verify_stos_widths_and_direction(mode);
    verify_string_compare(mode);
    verify_rep_stos_split_fault_and_resume(mode);
    verify_rep_stos_zero_count_and_quantum(mode);
    verify_stos_ram_only(mode);
    verify_application_ret_stays_terminal(mode);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--tls-call")) {
        verify_tls_call(SKR_X64_RUN_REFERENCE);
        puts("AMD64 TLS CALL rel32, 64-bit return, prefix bounds and precise restart: PASS (USIR)");
        if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
            verify_tls_call(SKR_X64_RUN_NATIVE);
            puts("AMD64 TLS CALL rel32, 64-bit return, prefix bounds and precise restart: PASS (AArch64)");
        }
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--addr32-call")) {
        verify_address_override_relative_call(SKR_X64_RUN_REFERENCE);
        verify_push_call_write_faults(SKR_X64_RUN_REFERENCE);
        puts("AMD64 physical 67 E8, 64-bit target/stack, precise faults and prefix boundaries: PASS (USIR)");
        if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
            verify_address_override_relative_call(SKR_X64_RUN_NATIVE);
            verify_push_call_write_faults(SKR_X64_RUN_NATIVE);
            puts("AMD64 physical 67 E8, 64-bit target/stack, precise faults and prefix boundaries: PASS (AArch64)");
        }
        return 0;
    }
    assert(argc == 1);
    verify_stack(SKR_X64_RUN_REFERENCE);
    puts("AMD64 REP RET witness, count/flags preservation and precise stack faults: PASS (USIR)");
    puts("AMD64 system -> USIR -> stack transfers, MOVS and precise faults: PASS");
    puts("AMD64 system -> USIR -> POPFQ privilege and register JMP: PASS");
    puts("AMD64 system -> USIR -> indirect memory JMP and precise faults: PASS");
    puts("AMD64 system -> USIR -> indirect CALL, restart and deferred fetch: PASS");
    puts("AMD64 system -> USIR -> LEAVE widths and precise stack faults: PASS");
    puts("AMD64 system -> USIR -> PUSHFQ/PUSHF flags and precise stack faults: PASS");
    puts("AMD64 system -> USIR -> signed dword division and precise divide error: PASS");
    puts("AMD64 system -> USIR -> unsigned qword division and precise divide error: PASS");
    puts("AMD64 qword MUL/IMUL full products, source aliases and flags: PASS");
    puts("AMD64 system -> USIR -> unsigned dword division and precise divide error: PASS");
    puts("AMD64 signed memory dword IDIV with precise read and divide faults: PASS");
    puts("AMD64 system -> USIR -> STOS widths, restart and work quantum: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_stack(SKR_X64_RUN_NATIVE);
        puts("AMD64 REP RET witness, count/flags preservation and precise stack faults: PASS (AArch64)");
        puts("AMD64 system -> AArch64 -> stack transfers, MOVS and precise faults: PASS");
        puts("AMD64 system -> AArch64 -> POPFQ privilege and register JMP: PASS");
        puts("AMD64 system -> AArch64 -> indirect memory JMP and precise faults: PASS");
        puts("AMD64 system -> AArch64 -> indirect CALL, restart and deferred fetch: PASS");
        puts("AMD64 system -> AArch64 -> LEAVE widths and precise stack faults: PASS");
        puts("AMD64 system -> AArch64 -> PUSHFQ/PUSHF flags and precise stack faults: PASS");
        puts("AMD64 system -> AArch64 -> signed dword division and precise divide error: PASS");
        puts("AMD64 system -> AArch64 -> unsigned qword division and precise divide error: PASS");
        puts("AMD64 system -> AArch64 -> STOS widths, restart and work quantum: PASS");
    }
    return 0;
}
