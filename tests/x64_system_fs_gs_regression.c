/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    USER_SYSCALL = 15,
    USER_RESUME = 17,
    USER_SWAPGS = 28,
    USER_FAULT = 31,
    USER_WRAP = 36,
    KERNEL_HANDLER = 0x180,
    KERNEL_RIP_LOAD = KERNEL_HANDLER + 23,
    KERNEL_LAST_SWAPGS = KERNEL_HANDLER + 31,
    KERNEL_SYSRET = KERNEL_HANDLER + 34,
    KERNEL_CACHE_LOOP = 0x200,
    KERNEL_WRMSR = 0x220,
    PF_HANDLER = 0x240,
    KERNEL_GS_INC = 0x248,
    KERNEL_GS_DEC = KERNEL_GS_INC + 0x0f,
    KERNEL_FS_INC = 0x268,
    KERNEL_FS_DEC = 0x270,
    KERNEL_SIZE = KERNEL_FS_DEC + 6,
    GS_INC_DISPLACEMENT = 0x28fcd1f,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    USER_SS_INDEX = 24,
    USER_CS_INDEX = 32,
    USER_SS = USER_SS_INDEX | 3,
    USER_CS = USER_CS_INDEX | 3,
    TSS_SELECTOR = 40,
    GDT_LIMIT = TSS_SELECTOR + 15,
    TSS_LIMIT = 0x67,
    TSS_RSP0_OFFSET = 4,
    BOOT_FRAME_OFFSET = 0xbe0,
    USER_STACK_OFFSET = 0xfcb,
    PF_STACK_OFFSET = 0xfd3,
    PF_FRAME_SIZE = 6 * 8,
    PF_FRAME_OFFSET = (PF_STACK_OFFSET & ~15u) - PF_FRAME_SIZE,
    SEGMENT_OFFSET = 0x100,
    DATA_OFFSET = 0x40,
    RIP_DATA_OFFSET = 0x58,
    PF_VECTOR = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR,
    IDT_LIMIT = PF_VECTOR * 16 + 15
};

/* A negative canonical RIP permits a disp32 whose effective offset is small. */
#define KERNEL_VA UINT64_C(0xffffffff90000000)
#define USER_VA (KERNEL_VA + PAGE_SIZE)
#define GDT_VA (KERNEL_VA + 2 * PAGE_SIZE)
#define BOOT_STACK_VA (KERNEL_VA + 3 * PAGE_SIZE)
#define USER_STACK_VA (KERNEL_VA + 4 * PAGE_SIZE)
#define FS_VA (KERNEL_VA + 5 * PAGE_SIZE)
#define GS_VA (KERNEL_VA + 6 * PAGE_SIZE)
#define KERNEL_GS_VA (KERNEL_VA + 7 * PAGE_SIZE)
#define IDT_VA (KERNEL_VA + 8 * PAGE_SIZE)
#define TSS_VA (KERNEL_VA + 9 * PAGE_SIZE)
#define PF_STACK_VA (KERNEL_VA + 10 * PAGE_SIZE)
#define FS_BASE (FS_VA + SEGMENT_OFFSET)
#define GS_BASE (GS_VA + SEGMENT_OFFSET)
#define KERNEL_GS_BASE (KERNEL_GS_VA + SEGMENT_OFFSET)

#define TABLE_PA UINT64_C(0x110000000)
#define KERNEL_PA UINT64_C(0x210000000)
#define USER_PA UINT64_C(0x330000000)
#define GDT_PA UINT64_C(0x420000000)
#define BOOT_STACK_PA UINT64_C(0x530000000)
#define USER_STACK_PA UINT64_C(0x640000000)
#define FS_PA UINT64_C(0x750000000)
#define GS_PA UINT64_C(0x860000000)
#define KERNEL_GS_PA UINT64_C(0x970000000)
#define IDT_PA UINT64_C(0xa80000000)
#define TSS_PA UINT64_C(0xb90000000)
#define PF_STACK_PA UINT64_C(0xca0000000)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define USER_FLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0x441))
#define STAR_VALUE (((uint64_t)KERNEL_SS << 48) | ((uint64_t)KERNEL_CS << 32))
#define USER_FS_VALUE UINT64_C(0x815e63a21fc94bab)
#define KERNEL_FS_VALUE UINT64_C(0x1afc4ceba792610d)
#define USER_GS_INITIAL UINT64_C(0xaa55ccdd1793f468)
#define USER_GS_WRITE UINT64_C(0xa1b2c3d4)
#define KERNEL_GS_INITIAL UINT64_C(0x4c18e2b960f37da5)
#define KERNEL_GS_WRITE UINT64_C(0xfedcb5127a0e8693)
#define WRAPPED_VALUE UINT64_C(0x61dbe48f52a3c709)
#define NONCANONICAL UINT64_C(0x0000800000000123)

static const uint8_t user_code[] = {
    0x64, 0x4c, 0x8b, 0x44, 0xb7, 0x24,      /* mov r8,fs:[rdi+rsi*4+0x24] */
    0xb8, 0xd4, 0xc3, 0xb2, 0xa1,            /* mov eax,USER_GS_WRITE */
    0x65, 0x89, 0x43, 0x2c,                  /* mov gs:[rbx+0x2c],eax */
    [USER_SYSCALL] = 0x0f, 0x05,
    [USER_RESUME] = 0x65, 0x44, 0x8b, 0x4b, 0x2c, /* mov r9d,gs:[rbx+0x2c] */
    0x64, 0x4c, 0x8b, 0x54, 0xb7, 0x24,      /* mov r10,fs:[rdi+rsi*4+0x24] */
    [USER_SWAPGS] = 0x0f, 0x01, 0xf8,
    [USER_FAULT] = 0x65, 0x4c, 0x8b, 0x6b, 0x2c, /* mov r13,gs:[rbx+0x2c] */
    [USER_WRAP] = 0x64, 0x4c, 0x8b, 0x2a          /* mov r13,fs:[rdx] */
};

static const uint8_t kernel_handler[] = {
    0x0f, 0x01, 0xf8,                        /* swapgs */
    0x65, 0x4c, 0x8b, 0x63, 0x2c,            /* mov r12,gs:[rbx+0x2c] */
    0x49, 0xbe, 0x93, 0x86, 0x0e, 0x7a, 0x12, 0xb5, 0xdc, 0xfe, /* movabs r14,KERNEL_GS_WRITE */
    0x65, 0x4c, 0x89, 0x73, 0x2c,            /* mov gs:[rbx+0x2c],r14 */
    [KERNEL_RIP_LOAD - KERNEL_HANDLER] = 0x64, 0x4c, 0x8b, 0x2d, 0, 0, 0, 0,
    [KERNEL_LAST_SWAPGS - KERNEL_HANDLER] = 0x0f, 0x01, 0xf8,
    [KERNEL_SYSRET - KERNEL_HANDLER] = 0x48, 0x0f, 0x07
};

static const uint8_t pf_handler[] = {0x41, 0x0f, 0x20, 0xd7}; /* mov r15,cr2 */

/* Exact RIP-relative encodings, separated by the original instruction distance. */
static const uint8_t gs_inc[] = {0x65, 0xff, 0x05, 0x1f, 0xcd, 0x8f, 0x02};
static const uint8_t gs_dec[] = {0x65, 0xff, 0x0d, 0x10, 0xcd, 0x8f, 0x02};
static const uint8_t fs_inc[] = {0x64, 0x48, 0xff, 0x44, 0xb7, 0x24}; /* inc qword fs:[rdi+rsi*4+0x24] */
static const uint8_t fs_dec[] = {0x64, 0x48, 0xff, 0x4c, 0xb7, 0x24}; /* dec qword fs:[rdi+rsi*4+0x24] */

static const uint8_t cache_loop[] = {
    0x65, 0x4c, 0x8b, 0x43, 0x2c, /* mov r8,gs:[rbx+0x2c] */
    0x4d, 0x01, 0xc1,             /* add r9,r8 */
    0x0f, 0x01, 0xf8,             /* swapgs */
    0x29, 0xc8,                   /* sub eax,ecx */
    0x75, 0xf1,                   /* jnz to GS load */
    0xf4
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Program {
    uint8_t code[KERNEL_SIZE];
    size_t size;
    size_t instructions;
    size_t boot_iret;
    size_t setup_instructions;
} Program;

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    Program kernel;
    uint8_t user[sizeof user_code];
    uint8_t gdt[PAGE_SIZE];
    uint8_t boot_stack[PAGE_SIZE];
    uint8_t user_stack[PAGE_SIZE];
    uint8_t fs[PAGE_SIZE];
    uint8_t gs[PAGE_SIZE];
    uint8_t kernel_gs[PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
    uint8_t tss[PAGE_SIZE];
    uint8_t pf_stack[PAGE_SIZE];
} Fixture;

static void emit(Program *program, uint64_t value, unsigned width) {
    assert(width <= sizeof program->code - program->size);
    for (unsigned byte = 0; byte < width; ++byte) {
        program->code[program->size++] = (uint8_t)value;
        value >>= 8;
    }
}

static void emit_instruction(Program *program, uint64_t value, unsigned width) {
    emit(program, value, width);
    ++program->instructions;
}

static void mov_imm64(Program *program, unsigned reg, uint64_t value) {
    emit(program, 0x48, 1);
    emit(program, 0xb8u + reg, 1);
    emit(program, value, 8);
    ++program->instructions;
}

static void set_msr(Program *program, uint32_t index, uint64_t value, unsigned destination) {
    emit(program, 0xb9, 1); /* mov ecx,index */
    emit(program, index, 4);
    ++program->instructions;
    mov_imm64(program, 0, (uint32_t)value | UINT64_C(0xfedcba9800000000));
    mov_imm64(program, 2, (value >> 32) | UINT64_C(0x7654321000000000));
    emit_instruction(program, 0x300f, 2); /* wrmsr */
    mov_imm64(program, 0, UINT64_MAX);
    mov_imm64(program, 2, UINT64_MAX);
    emit_instruction(program, 0x320f, 2); /* rdmsr */
    emit_instruction(program, 0x8949u | ((0xc0u + destination) << 16), 3); /* mov r64,rax */
    emit_instruction(program, 0x8949u | ((0xd1u + destination) << 16), 3); /* mov r64,rdx */
}

static void build_kernel(Program *program) {
    set_msr(program, SKR_X64_MSR_FS_BASE, FS_BASE, 0);
    set_msr(program, SKR_X64_MSR_GS_BASE, GS_BASE, 2);
    set_msr(program, SKR_X64_MSR_KERNEL_GS_BASE, KERNEL_GS_BASE, 4);
    program->boot_iret = program->size;
    program->setup_instructions = program->instructions;
    emit_instruction(program, 0xcf48, 2); /* iretq */
    assert(program->size < KERNEL_HANDLER);
    memcpy(program->code + KERNEL_HANDLER, kernel_handler, sizeof kernel_handler);
    /* FS:[RIP+disp32] selects FS base plus RIP_DATA_OFFSET. */
    uint32_t displacement = (uint32_t)(RIP_DATA_OFFSET - (KERNEL_VA + KERNEL_RIP_LOAD + 8));
    assert(displacement <= INT32_MAX);
    for (unsigned byte = 0; byte < 4; ++byte)
        program->code[KERNEL_RIP_LOAD + 4 + byte] = (uint8_t)(displacement >> (byte * 8));
    memcpy(program->code + KERNEL_CACHE_LOOP, cache_loop, sizeof cache_loop);
    program->code[KERNEL_WRMSR] = 0x0f;
    program->code[KERNEL_WRMSR + 1] = 0x30;
    memcpy(program->code + PF_HANDLER, pf_handler, sizeof pf_handler);
    memcpy(program->code + KERNEL_GS_INC, gs_inc, sizeof gs_inc);
    memcpy(program->code + KERNEL_GS_DEC, gs_dec, sizeof gs_dec);
    memcpy(program->code + KERNEL_FS_INC, fs_inc, sizeof fs_inc);
    memcpy(program->code + KERNEL_FS_DEC, fs_dec, sizeof fs_dec);
}

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t linear) {
    return TABLE_PA + 3 * PAGE_SIZE + index_offset(linear, 12);
}

static void write64(const SkrMachine *machine, uint64_t address, uint64_t value) {
    assert(skr_machine_write_le(machine, address, 8, value) == SKR_MACHINE_OK);
}

static uint64_t read64(const SkrMachine *machine, uint64_t address) {
    uint64_t value;
    assert(skr_machine_read_le(machine, address, 8, &value) == SKR_MACHINE_OK);
    return value;
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    build_kernel(&fixture->kernel);
    memcpy(fixture->user, user_code, sizeof user_code);
    memset(fixture->boot_stack, 0x68, sizeof fixture->boot_stack);
    memset(fixture->user_stack, 0x6a, sizeof fixture->user_stack);

    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, KERNEL_PA, fixture->kernel.code, sizeof fixture->kernel.code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, USER_PA, fixture->user, sizeof fixture->user,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {GDT_PA, BOOT_STACK_PA, USER_STACK_PA, FS_PA, GS_PA, KERNEL_GS_PA,
                              IDT_PA, TSS_PA, PF_STACK_PA};
    uint8_t *buffers[] = {fixture->gdt, fixture->boot_stack, fixture->user_stack,
                          fixture->fs, fixture->gs, fixture->kernel_gs, fixture->idt,
                          fixture->tss, fixture->pf_stack};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(KERNEL_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
    write64(machine, leaf_address(KERNEL_VA), KERNEL_PA | PTE_PRESENT);
    write64(machine, leaf_address(USER_VA), USER_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(BOOT_STACK_VA), BOOT_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(USER_STACK_VA), USER_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    write64(machine, leaf_address(FS_VA), FS_PA | PTE_PRESENT | PTE_USER | PTE_NX);
    write64(machine, leaf_address(GS_VA), GS_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    write64(machine, leaf_address(KERNEL_GS_VA), KERNEL_GS_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(TSS_VA), TSS_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(PF_STACK_VA), PF_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);

    write64(machine, GDT_PA + KERNEL_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + KERNEL_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + USER_CS_INDEX, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + USER_SS_INDEX, STACK_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + TSS_SELECTOR,
            TSS_LIMIT | ((TSS_VA & UINT64_C(0xffffff)) << 16) | (UINT64_C(0x8b) << 40) |
            ((TSS_VA & UINT64_C(0xff000000)) << 32));
    write64(machine, GDT_PA + TSS_SELECTOR + 8, TSS_VA >> 32);
    write64(machine, TSS_PA + TSS_RSP0_OFFSET, PF_STACK_VA + PF_STACK_OFFSET);
    const uint64_t gate = IDT_PA + PF_VECTOR * 16;
    const uint64_t handler = KERNEL_VA + PF_HANDLER;
    uint64_t low = (handler & UINT64_C(0xffff)) | ((uint64_t)KERNEL_CS << 16) |
                   (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, gate, low);
    write64(machine, gate + 8, handler >> 32);

    const uint64_t boot_frame[] = {
        USER_VA, USER_CS, USER_FLAGS, USER_STACK_VA + USER_STACK_OFFSET, USER_SS
    };
    for (size_t slot = 0; slot < sizeof boot_frame / sizeof boot_frame[0]; ++slot)
        write64(machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + slot * 8, boot_frame[slot]);
    write64(machine, FS_PA, WRAPPED_VALUE);
    write64(machine, FS_PA + SEGMENT_OFFSET + DATA_OFFSET, USER_FS_VALUE);
    write64(machine, FS_PA + SEGMENT_OFFSET + RIP_DATA_OFFSET, KERNEL_FS_VALUE);
    write64(machine, GS_PA + SEGMENT_OFFSET + DATA_OFFSET, USER_GS_INITIAL);
    write64(machine, KERNEL_GS_PA + SEGMENT_OFFSET + DATA_OFFSET, KERNEL_GS_INITIAL);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {
            .idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
            .tr = {.base = TSS_VA, .limit = TSS_LIMIT, .selector = TSS_SELECTOR}
        },
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, KERNEL_VA,
                              PAGE_SIZE + sizeof user_code, state, budget, mode, result);
}

static void verify_bases(const SkrX64SystemState *state, uint64_t fs, uint64_t gs,
                         uint64_t kernel_gs) {
    assert(state->segment_bases.fs == fs && state->segment_bases.gs == gs);
    assert(state->segment_bases.kernel_gs == kernel_gs);
}

static void verify_kernel_swapgs(Fixture *fixture, SkrX64SystemState *state, SkrX64RunMode mode) {
    SkrX64RunResult result;
    const SkrMachine *machine = &fixture->machine;
    const uint64_t user_rsp = state->registers[4];
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.syscall_entries == 1);
    assert(state->rip == KERNEL_VA + KERNEL_HANDLER && state->cs == KERNEL_CS && state->ss == KERNEL_SS);
    assert(state->registers[4] == user_rsp);
    verify_bases(state, FS_BASE, GS_BASE, KERNEL_GS_BASE);

    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state->rip == KERNEL_VA + KERNEL_HANDLER + 3);
    verify_bases(state, FS_BASE, KERNEL_GS_BASE, GS_BASE);
    assert(state->rflags == (USER_FLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF));

    assert(run(fixture, state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state->rip == KERNEL_VA + KERNEL_LAST_SWAPGS);
    assert(state->registers[12] == KERNEL_GS_INITIAL && state->registers[13] == KERNEL_FS_VALUE);
    assert(state->registers[4] == user_rsp);
    assert(read64(machine, KERNEL_GS_PA + SEGMENT_OFFSET + DATA_OFFSET) == KERNEL_GS_WRITE);
    assert(read64(machine, leaf_address(KERNEL_GS_VA)) ==
           (KERNEL_GS_PA | PTE_PRESENT | PTE_WRITE | PTE_NX | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state->rip == KERNEL_VA + KERNEL_SYSRET);
    verify_bases(state, FS_BASE, GS_BASE, KERNEL_GS_BASE);
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.syscall_returns == 1);
    assert(state->rip == USER_VA + USER_RESUME && state->cs == USER_CS && state->ss == USER_SS);
    assert(state->rflags == USER_FLAGS && state->registers[4] == user_rsp);
    verify_bases(state, FS_BASE, GS_BASE, KERNEL_GS_BASE);
}

static void verify_round_trip(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t user_rsp = USER_STACK_VA + USER_STACK_OFFSET;
    SkrX64SystemState state = {
        .registers = {[3] = 0x14, [4] = BOOT_STACK_VA + BOOT_FRAME_OFFSET, [6] = 3, [7] = 0x10},
        .rip = KERNEL_VA,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .syscall = {.star = STAR_VALUE, .lstar = KERNEL_VA + KERNEL_HANDLER,
                    .fmask = SKR_X64_INTERRUPT_RFLAGS_IF, .sce = 1}
    };
    SkrX64RunResult result;
    const SkrMachine *machine = &fixture.machine;
    const uint64_t user_store = (USER_GS_INITIAL & ~UINT64_C(0xffffffff)) | USER_GS_WRITE;
    const uint64_t stack_leaf = read64(machine, leaf_address(USER_STACK_VA));

    assert(skr_x64_run_machine_paged(machine, &paging, 3, USER_VA, sizeof user_code,
                                    USER_VA, state.registers, 1, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == USER_VA);

    const size_t setup = fixture.kernel.setup_instructions;
    assert(run(&fixture, &state, setup, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == setup && state.rip == KERNEL_VA + fixture.kernel.boot_iret);
    verify_bases(&state, FS_BASE, GS_BASE, KERNEL_GS_BASE);
    const uint64_t values[] = {FS_BASE, GS_BASE, KERNEL_GS_BASE};
    for (size_t index = 0; index < sizeof values / sizeof values[0]; ++index) {
        assert(state.registers[8 + 2 * index] == (uint32_t)values[index]);
        assert(state.registers[9 + 2 * index] == values[index] >> 32);
    }

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1);
    assert(state.rip == USER_VA && state.registers[4] == user_rsp && state.cs == USER_CS);
    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state.rip == USER_VA + USER_SYSCALL);
    assert(state.registers[8] == USER_FS_VALUE);
    assert(read64(machine, GS_PA + SEGMENT_OFFSET + DATA_OFFSET) == user_store);
    assert(read64(machine, KERNEL_GS_PA + SEGMENT_OFFSET + DATA_OFFSET) == KERNEL_GS_INITIAL);
    assert(read64(machine, leaf_address(FS_VA)) == (FS_PA | PTE_PRESENT | PTE_USER | PTE_NX | PTE_ACCESSED));
    assert(read64(machine, leaf_address(GS_VA)) ==
           (GS_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX | PTE_ACCESSED | PTE_DIRTY));

    verify_kernel_swapgs(&fixture, &state, mode);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == USER_VA + USER_SWAPGS);
    assert(state.registers[9] == USER_GS_WRITE && state.registers[10] == USER_FS_VALUE);
    assert(read64(machine, GS_PA + SEGMENT_OFFSET + DATA_OFFSET) == user_store);
    assert(read64(machine, leaf_address(USER_STACK_VA)) == stack_leaf);

    SkrX64SystemState before = state;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!result.instructions && state.rip == before.rip && state.rflags == before.rflags);
    assert(state.cs == USER_CS && state.ss == USER_SS && !memcmp(before.registers, state.registers, sizeof before.registers));
    verify_bases(&state, FS_BASE, GS_BASE, KERNEL_GS_BASE);
}

static void verify_segment_offset_wrap(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = {
        .registers = {[2] = UINT64_MAX - 3, [4] = USER_STACK_VA + USER_STACK_OFFSET},
        .rip = USER_VA + USER_WRAP,
        .rflags = USER_FLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = USER_CS, .ss = USER_SS, .segments_loaded = 1,
        .segment_bases = {.fs = FS_VA + 4, .gs = GS_BASE, .kernel_gs = KERNEL_GS_BASE}
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == USER_VA + sizeof user_code);
    assert(state.registers[13] == WRAPPED_VALUE && state.registers[2] == UINT64_MAX - 3);
    assert(result.memory_address == FS_VA && result.memory_width == 8);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_segment_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = USER_VA + USER_FAULT;
    const uint64_t rsp = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t linear = KERNEL_GS_BASE + DATA_OFFSET;
    const uint32_t error = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER;
    SkrX64SystemState state = {
        .registers = {[3] = 0x14, [4] = rsp, [13] = UINT64_MAX},
        .rip = rip,
        .rflags = USER_FLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = USER_CS, .ss = USER_SS, .segments_loaded = 1,
        .segment_bases = {.fs = FS_BASE, .gs = KERNEL_GS_BASE, .kernel_gs = GS_BASE}
    };
    const uint64_t leaf = read64(&fixture.machine, leaf_address(KERNEL_GS_VA));
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1 && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == linear);
    assert(result.mmu.page_fault_error == error && result.memory_address == linear);
    assert(state.cr2 == linear && state.registers[15] == linear && state.registers[13] == UINT64_MAX);
    assert(state.rip == KERNEL_VA + PF_HANDLER + sizeof pf_handler && state.page_fault_active);
    assert(state.cs == KERNEL_CS && !state.ss && state.registers[4] == PF_STACK_VA + PF_FRAME_OFFSET);
    verify_bases(&state, FS_BASE, KERNEL_GS_BASE, GS_BASE);
    assert(read64(&fixture.machine, leaf_address(KERNEL_GS_VA)) == leaf);
    const uint64_t frame[] = {error, rip, USER_CS, USER_FLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, USER_SS};
    for (size_t slot = 0; slot < sizeof frame / sizeof frame[0]; ++slot)
        assert(read64(&fixture.machine, PF_STACK_PA + PF_FRAME_OFFSET + slot * 8) == frame[slot]);
}

static SkrX64SystemState segment_inc_dec_state(size_t offset) {
    return (SkrX64SystemState){
        .registers = {[4] = BOOT_STACK_VA + BOOT_FRAME_OFFSET, [6] = 3, [7] = 0x10},
        .rip = KERNEL_VA + offset,
        .rflags = USER_FLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = KERNEL_CS, .ss = KERNEL_SS, .segments_loaded = 1,
        .segment_bases = {.fs = FS_BASE, .gs = GS_BASE, .kernel_gs = KERNEL_GS_BASE}
    };
}

static void verify_segment_memory_inc_dec(SkrX64RunMode mode) {
    const uint64_t gs_pointer = GS_BASE + RIP_DATA_OFFSET;
    const uint64_t gs_offset = KERNEL_VA + KERNEL_GS_INC + sizeof gs_inc + GS_INC_DISPLACEMENT;
    const uint64_t gs_physical = GS_PA + SEGMENT_OFFSET + RIP_DATA_OFFSET;
    const uint64_t fs_physical = FS_PA + SEGMENT_OFFSET + DATA_OFFSET;
    const uint64_t gs_value = UINT64_C(0xff80492a7fffffff);
    const uint64_t fs_value = UINT64_C(0x7fffffffffffffff);
    const uint64_t flags_base = USER_FLAGS & ~UINT64_C(0x41);
    const uint64_t carry = UINT64_C(1) << USIR_FLAG_CARRY;
    const struct { unsigned incoming, defined; } carry_cases[] = {{0, 1}, {1, 1}, {1, 0}};
    const struct {
        size_t offset, length;
        unsigned width;
        uint64_t pointer, physical, stored, flags;
    } instructions[] = {
        {KERNEL_GS_INC, sizeof gs_inc, 4, gs_pointer, gs_physical, UINT64_C(0xff80492a80000000), 0x894},
        {KERNEL_GS_DEC, sizeof gs_dec, 4, gs_pointer, gs_physical, gs_value, 0x814},
        {KERNEL_FS_INC, sizeof fs_inc, 8, FS_BASE + DATA_OFFSET, fs_physical, UINT64_C(0x8000000000000000), 0x894},
        {KERNEL_FS_DEC, sizeof fs_dec, 8, FS_BASE + DATA_OFFSET, fs_physical, fs_value, 0x814}
    };
    for (size_t sample = 0; sample < sizeof carry_cases / sizeof carry_cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint64_t fs_leaf = FS_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
        const uint64_t gs_leaf = GS_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX;
        write64(&fixture.machine, leaf_address(FS_VA), fs_leaf);
        write64(&fixture.machine, fs_physical, fs_value);
        write64(&fixture.machine, gs_physical, gs_value);
        SkrX64SystemState state = segment_inc_dec_state(KERNEL_GS_INC);
        state.segment_bases.gs = gs_pointer - gs_offset;
        assert(state.segment_bases.gs != 0 && state.segment_bases.gs != state.segment_bases.fs);
        state.rflags = flags_base | carry_cases[sample].incoming;
        if (!carry_cases[sample].defined) state.defined_flags &= ~carry;
        const SkrX64SystemState before = state;
        const unsigned visible_carry = carry_cases[sample].incoming & carry_cases[sample].defined;

        for (size_t step = 0; step < sizeof instructions / sizeof instructions[0]; ++step) {
            const uint64_t rip = KERNEL_VA + instructions[step].offset;
            state.rip = rip;
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + instructions[step].length);
            assert(result.memory_address == instructions[step].pointer &&
                   result.memory_width == instructions[step].width);
            assert(state.rflags == (flags_base | visible_carry | instructions[step].flags));
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read64(&fixture.machine, instructions[step].physical) == instructions[step].stored);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
        verify_bases(&state, before.segment_bases.fs, before.segment_bases.gs, KERNEL_GS_BASE);
        assert(read64(&fixture.machine, gs_physical) == gs_value);
        assert(read64(&fixture.machine, leaf_address(FS_VA)) == (fs_leaf | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(&fixture.machine, leaf_address(GS_VA)) == (gs_leaf | PTE_ACCESSED | PTE_DIRTY));
    }

    static const uint8_t rejected[][5] = {
        {0xf0, 0x65, 0xff, 0x00}, /* LOCK with GS override */
        {0x64, 0x48, 0xff, 0xc8}, /* register DEC with FS override */
        {0x66, 0x65, 0xff, 0x00}, /* word INC with GS override */
        {0x65, 0xff, 0x10}        /* memory CALL with GS override */
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.kernel.code + KERNEL_GS_INC, rejected[sample], sizeof rejected[sample]);
        SkrX64SystemState state = segment_inc_dec_state(KERNEL_GS_INC);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == before.rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }
}

static void verify_segment_memory_inc_dec_faults(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first = FS_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t second = GS_PA | PTE_PRESENT | PTE_NX;
    const uint64_t first_end = FS_PA + PAGE_SIZE - 8;
    write64(machine, leaf_address(FS_VA), first);
    assert(skr_machine_write_le(machine, GS_PA, 4, UINT32_C(0x80000000)) == SKR_MACHINE_OK);
    /* Stop at the operand fault before exception delivery changes the CPU state. */
    write64(machine, IDT_PA + PF_VECTOR * 16, 0);
    SkrX64SystemState state = segment_inc_dec_state(KERNEL_FS_DEC);
    state.registers[7] = GS_VA - 4 - FS_BASE - state.registers[6] * 4 - 0x24;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;

    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t pf_error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(GS_VA), denied);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries && result.interrupt_vector == PF_VECTOR);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == GS_VA);
        assert(result.memory_address == GS_VA && result.memory_width == 8);
        assert(result.mmu.page_fault_error == pf_error);
        assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, leaf_address(FS_VA)) == first);
        assert(read64(machine, leaf_address(GS_VA)) == denied);
        assert(read64(machine, first_end) == 0 && read64(machine, GS_PA) == UINT32_C(0x80000000));
    }

    write64(machine, leaf_address(GS_VA), second | PTE_WRITE);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == before.rip + sizeof fs_dec);
    assert(result.memory_address == GS_VA - 4 && result.memory_width == 8);
    assert(state.rflags == ((USER_FLAGS & ~UINT64_C(0x40)) | UINT64_C(0x814)));
    assert(state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_end) == UINT64_C(0xffffffff00000000));
    assert(read64(machine, GS_PA) == UINT32_C(0x7fffffff));
    assert(read64(machine, leaf_address(FS_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(GS_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    const uint64_t lapic_leaf = SKR_X64_LAPIC_BASE | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t lapic_linear = GS_VA + SKR_X64_LAPIC_TPR;
    write64(machine, leaf_address(GS_VA), lapic_leaf);
    fixture.lapic.tpr = 0x20;
    state = segment_inc_dec_state(KERNEL_GS_INC);
    state.segment_bases.gs = lapic_linear - state.rip - sizeof gs_inc - GS_INC_DISPLACEMENT;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !result.mmio_accesses && result.memory_status == SKR_MACHINE_NOT_RAM);
    assert(result.memory_address == lapic_linear && result.memory_width == 4);
    assert(state.rip == KERNEL_VA + KERNEL_GS_INC && state.rflags == USER_FLAGS);
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS && fixture.lapic.tpr == 0x20);
    assert(read64(machine, leaf_address(GS_VA)) == lapic_leaf);
}

static void verify_gs_qword_add(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {0x65, 0x49, 0x01, 0x07}; /* Linux: add qword gs:[r15], rax */
    memcpy(fixture.kernel.code + KERNEL_GS_INC, bytes, sizeof bytes);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first = FS_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t second = GS_PA | PTE_PRESENT | PTE_NX;
    const uint64_t first_end = FS_PA + PAGE_SIZE - 8;
    write64(machine, leaf_address(FS_VA), first);
    write64(machine, leaf_address(GS_VA), second);
    write64(machine, IDT_PA + PF_VECTOR * 16, 0);
    write64(machine, first_end, UINT64_C(0xffffffff76543210));
    write64(machine, GS_PA, UINT64_C(0xaabbccdd7fffffff));
    SkrX64SystemState state = segment_inc_dec_state(KERNEL_GS_INC);
    state.registers[0] = 1;
    state.registers[15] = GS_VA - 4 - GS_BASE;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == GS_VA);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT));
    assert(result.instructions == 0 && state.rip == before.rip && state.rflags == before.rflags);
    assert(state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_end) == UINT64_C(0xffffffff76543210));
    assert(read64(machine, GS_PA) == UINT64_C(0xaabbccdd7fffffff));
    assert(read64(machine, leaf_address(FS_VA)) == first);
    assert(read64(machine, leaf_address(GS_VA)) == second);

    write64(machine, leaf_address(GS_VA), second | PTE_WRITE);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == before.rip + sizeof bytes);
    assert(result.memory_address == GS_VA - 4 && result.memory_width == 8);
    assert(state.rflags == ((USER_FLAGS & ~UINT64_C(0x41)) | UINT64_C(0x894)));
    assert(state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_end) == UINT64_C(0x76543210));
    assert(read64(machine, GS_PA) == UINT64_C(0xaabbccdd80000000));
    assert(read64(machine, leaf_address(FS_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(GS_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    write64(machine, leaf_address(GS_VA), SKR_X64_LAPIC_BASE | PTE_PRESENT | PTE_WRITE);
    state = before;
    state.registers[15] = GS_VA + SKR_X64_LAPIC_TPR - GS_BASE;
    fixture.lapic.tpr = 0x50;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.instructions == 0 && result.mmio_accesses == 0);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && fixture.lapic.tpr == 0x50);
}

static void verify_noncanonical_bases(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint32_t indexes[] = {SKR_X64_MSR_FS_BASE, SKR_X64_MSR_GS_BASE, SKR_X64_MSR_KERNEL_GS_BASE};
    SkrX64SystemState state = {
        .registers = {[0] = (uint32_t)NONCANONICAL, [2] = NONCANONICAL >> 32,
                      [4] = BOOT_STACK_VA + BOOT_FRAME_OFFSET},
        .rip = KERNEL_VA + KERNEL_WRMSR,
        .rflags = USER_FLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = KERNEL_CS, .ss = KERNEL_SS, .segments_loaded = 1,
        .segment_bases = {.fs = FS_BASE, .gs = GS_BASE, .kernel_gs = KERNEL_GS_BASE}
    };
    for (size_t index = 0; index < sizeof indexes / sizeof indexes[0]; ++index) {
        state.registers[1] = indexes[index];
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
        assert(result.syscall_status == SKR_X64_SYSCALL_INVALID_TARGET && !result.instructions);
        assert(state.rip == before.rip && state.rflags == before.rflags);
        assert(state.cs == KERNEL_CS && state.ss == KERNEL_SS);
        assert(!memcmp(before.registers, state.registers, sizeof before.registers));
        verify_bases(&state, FS_BASE, GS_BASE, KERNEL_GS_BASE);
    }
}

static void verify_swapgs_cache_reuse(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = {
        .registers = {[0] = 2, [1] = 1, [3] = 0x14, [4] = BOOT_STACK_VA + BOOT_FRAME_OFFSET},
        .rip = KERNEL_VA + KERNEL_CACHE_LOOP,
        .rflags = USER_FLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = KERNEL_CS, .ss = KERNEL_SS, .segments_loaded = 1,
        .segment_bases = {.fs = FS_BASE, .gs = GS_BASE, .kernel_gs = KERNEL_GS_BASE}
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 11 && state.rip == KERNEL_VA + KERNEL_CACHE_LOOP + sizeof cache_loop);
    assert(state.registers[8] == KERNEL_GS_INITIAL &&
           state.registers[9] == USER_GS_INITIAL + KERNEL_GS_INITIAL);
    verify_bases(&state, FS_BASE, GS_BASE, KERNEL_GS_BASE);
    /* The only reusable blocks are the GS load and the loop's SUB/JNZ pair. */
    if (mode == SKR_X64_RUN_NATIVE) assert(result.cache_hits >= 2);
}

static void verify_absolute_accumulator_mov(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t address=GS_VA+DATA_OFFSET;
    uint8_t bytes[]={0x48,0xa1,0,0,0,0,0,0,0,0};
    for (unsigned i=0;i<8;++i) bytes[i+2]=(uint8_t)(address>>(i*8));
    memcpy(fixture.kernel.code+KERNEL_GS_INC,bytes,sizeof bytes);
    const SkrMachine *machine=&fixture.machine;
    const uint64_t value=UINT64_C(0x9a8b7c6d5e4f3021);
    write64(machine,GS_PA+DATA_OFFSET,value);
    SkrX64SystemState state=segment_inc_dec_state(KERNEL_GS_INC);
    SkrX64RunResult r;
    assert(run(&fixture,&state,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.memory_address==address && r.memory_width==8);
    assert(state.registers[0]==value && state.rflags==USER_FLAGS);
    bytes[1]=0xa3;
    memcpy(fixture.kernel.code+KERNEL_GS_INC,bytes,sizeof bytes);
    state=segment_inc_dec_state(KERNEL_GS_INC);
    state.registers[0]=~value;
    assert(run(&fixture,&state,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.memory_address==address && r.memory_width==8);
    assert(read64(machine,GS_PA+DATA_OFFSET)==~value && state.rflags==USER_FLAGS);
    state=segment_inc_dec_state(KERNEL_GS_INC);
    memcpy(fixture.kernel.code+KERNEL_GS_INC,bytes+1,sizeof bytes-1); /* Store EAX. */
    state.registers[0]=value;
    assert(run(&fixture,&state,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && r.memory_width==4);
    const uint64_t mixed=(~value & UINT64_C(0xffffffff00000000))|(uint32_t)value;
    assert(read64(machine,GS_PA+DATA_OFFSET)==mixed);
    fixture.kernel.code[KERNEL_GS_INC]=0xa1; /* Loading EAX clears RAX[63:32]. */
    state=segment_inc_dec_state(KERNEL_GS_INC);
    state.registers[0]=~value;
    assert(run(&fixture,&state,1,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.registers[0]==(uint32_t)value && state.rflags==USER_FLAGS);
    memcpy(fixture.kernel.code+KERNEL_GS_INC,bytes,sizeof bytes);
    write64(machine,leaf_address(GS_VA),GS_PA|PTE_PRESENT|PTE_NX);
    write64(machine,IDT_PA+PF_VECTOR*16,0);
    state=segment_inc_dec_state(KERNEL_GS_INC);
    state.registers[0]=value;
    assert(run(&fixture,&state,1,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!r.instructions && state.cr2==address);
    assert(read64(machine,GS_PA+DATA_OFFSET)==mixed && state.rflags==USER_FLAGS);
}

static void verify_all(SkrX64RunMode mode) {
    verify_round_trip(mode);
    verify_segment_offset_wrap(mode);
    verify_segment_fault(mode);
    verify_segment_memory_inc_dec(mode);
    verify_segment_memory_inc_dec_faults(mode);
    verify_gs_qword_add(mode);
    verify_absolute_accumulator_mov(mode);
    verify_noncanonical_bases(mode);
    verify_swapgs_cache_reuse(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest FS/GS, SWAPGS and SYSRETQ: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest FS/GS, SWAPGS and SYSRETQ: PASS");
    }
    puts("AMD64 FS/GS memory INC/DEC, carry, split faults and MMIO: PASS");
    return 0;
}
