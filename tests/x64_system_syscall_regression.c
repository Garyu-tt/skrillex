/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    KERNEL_HANDLER = 0x180,
    KERNEL_SYSRET = KERNEL_HANDLER + 12,
    KERNEL_WRMSR = 0x1e0,
    KERNEL_RDMSR = KERNEL_WRMSR + 2,
    KERNEL_SIZE = KERNEL_RDMSR + 2,
    USER_RESUME = 2,
    USER_RDMSR = 14,
    USER_WRMSR = 16,
    USER_SYSRET = 18,
    BOOT_CS = 8,
    BOOT_SS = 16,
    STAR_USER = 24,
    RETURN_SS = (STAR_USER + 8) | 3,
    RETURN_CS = (STAR_USER + 16) | 3,
    INITIAL_USER_CS = 56 | 3,
    INITIAL_USER_SS = 64 | 3,
    SYSCALL_CS = 72,
    SYSCALL_SS = SYSCALL_CS + 8,
    GDT_LIMIT = SYSCALL_SS + 7,
    BOOT_FRAME_OFFSET = 0xbe0,
    USER_STACK_OFFSET = 0xfcb
};

#define KERNEL_VA UINT64_C(0x0000306600000000)
#define USER_VA (KERNEL_VA + PAGE_SIZE)
#define GDT_VA (KERNEL_VA + 2 * PAGE_SIZE)
#define BOOT_STACK_VA (KERNEL_VA + 3 * PAGE_SIZE)
#define USER_STACK_VA (KERNEL_VA + 4 * PAGE_SIZE)
#define IDT_VA (KERNEL_VA + 5 * PAGE_SIZE)
#define TSS_VA (KERNEL_VA + 6 * PAGE_SIZE)
#define TABLE_PA UINT64_C(0x110000000)
#define KERNEL_PA UINT64_C(0x210000000)
#define USER_PA UINT64_C(0x330000000)
#define GDT_PA UINT64_C(0x420000000)
#define BOOT_STACK_PA UINT64_C(0x530000000)
#define USER_STACK_PA UINT64_C(0x640000000)
#define IDT_PA UINT64_C(0x750000000)
#define TSS_PA UINT64_C(0x860000000)

#define MSR_EFER UINT32_C(0xc0000080)
#define MSR_STAR UINT32_C(0xc0000081)
#define MSR_LSTAR UINT32_C(0xc0000082)
#define MSR_FMASK UINT32_C(0xc0000084)
#define EFER_FIXED UINT64_C(0xd00)
#define EFER_SCE UINT64_C(1)
#define STAR_VALUE (((uint64_t)STAR_USER << 48) | ((uint64_t)SYSCALL_CS << 32))
#define LSTAR_VALUE (KERNEL_VA + KERNEL_HANDLER)
#define FMASK_VALUE (SKR_X64_INTERRUPT_RFLAGS_IF | SKR_X64_INTERRUPT_RFLAGS_RF | UINT64_C(0x401))
#define USER_FLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | \
                    SKR_X64_INTERRUPT_RFLAGS_RF | UINT64_C(0xcd5))
#define NONCANONICAL UINT64_C(0x0000800000000123)
#define KERNEL_MARK UINT64_C(0x845d13e6)
#define USER_MARK UINT64_C(0x5ca7ed13)
#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_NX (UINT64_C(1) << 63)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)

static const uint8_t user_code[] = {
    0x0f, 0x05,                        /* syscall */
    [USER_RESUME] = 0x49, 0x8c, 0xcc,   /* mov r12,cs */
    0x41, 0x8c, 0xd5,                  /* mov r13d,ss */
    0x41, 0xbf, 0x13, 0xed, 0xa7, 0x5c, /* mov r15d,USER_MARK */
    [USER_RDMSR] = 0x0f, 0x32,
    [USER_WRMSR] = 0x0f, 0x30,
    [USER_SYSRET] = 0x48, 0x0f, 0x07
};

static const uint8_t handler_code[] = {
    0x49, 0x8c, 0xcc,                  /* mov r12,cs */
    0x41, 0x8c, 0xd5,                  /* mov r13d,ss */
    0x41, 0xbf, 0xe6, 0x13, 0x5d, 0x84, /* mov r15d,KERNEL_MARK */
    0x48, 0x0f, 0x07                   /* sysretq */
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
    uint8_t idt[PAGE_SIZE];
    uint8_t tss[PAGE_SIZE];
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

static void mov_imm32(Program *program, unsigned reg, uint32_t value) {
    emit(program, 0xb8u + reg, 1);
    emit(program, value, 4);
    ++program->instructions;
}

static void mov_imm64(Program *program, unsigned reg, uint64_t value) {
    emit(program, 0x48, 1);
    emit(program, 0xb8u + reg, 1);
    emit(program, value, 8);
    ++program->instructions;
}

static void save_msr_readback(Program *program, unsigned destination) {
    mov_imm64(program, 0, UINT64_MAX);
    mov_imm64(program, 2, UINT64_MAX);
    emit_instruction(program, 0x320f, 2); /* rdmsr */
    emit_instruction(program, 0x8949u | ((0xc0u + destination) << 16), 3); /* mov r64,rax */
    emit_instruction(program, 0x8949u | ((0xd1u + destination) << 16), 3); /* mov r64,rdx */
}

static void set_msr(Program *program, uint32_t index, uint64_t value, unsigned destination) {
    mov_imm32(program, 1, index);
    mov_imm64(program, 0, (uint32_t)value | UINT64_C(0xfedcba9800000000));
    mov_imm64(program, 2, (value >> 32) | UINT64_C(0x7654321000000000));
    emit_instruction(program, 0x300f, 2); /* wrmsr */
    save_msr_readback(program, destination);
}

static void build_kernel(Program *program) {
    mov_imm32(program, 1, MSR_EFER);
    emit_instruction(program, 0x320f, 2); /* rdmsr */
    mov_imm32(program, 3, EFER_SCE);
    emit_instruction(program, 0xd809, 2); /* or eax,ebx */
    emit_instruction(program, 0x300f, 2); /* wrmsr */
    save_msr_readback(program, 0);
    set_msr(program, MSR_STAR, STAR_VALUE, 2);
    set_msr(program, MSR_LSTAR, LSTAR_VALUE, 4);
    set_msr(program, MSR_FMASK, FMASK_VALUE, 6);
    program->boot_iret = program->size;
    program->setup_instructions = program->instructions;
    emit_instruction(program, 0xcf48, 2); /* iretq */
    assert(program->size < KERNEL_HANDLER);
    memcpy(program->code + KERNEL_HANDLER, handler_code, sizeof handler_code);
    program->code[KERNEL_WRMSR] = 0x0f;
    program->code[KERNEL_WRMSR + 1] = 0x30;
    program->code[KERNEL_RDMSR] = 0x0f;
    program->code[KERNEL_RDMSR + 1] = 0x32;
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
    const uint64_t pages[] = {GDT_PA, BOOT_STACK_PA, USER_STACK_PA};
    uint8_t *buffers[] = {fixture->gdt, fixture->boot_stack, fixture->user_stack};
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

    write64(machine, GDT_PA + BOOT_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + BOOT_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + (INITIAL_USER_CS & ~3u), CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + (INITIAL_USER_SS & ~3u), STACK_DESCRIPTOR | DESC_DPL3);
    /* STAR-derived selectors deliberately lack descriptors in the active GDT. */
    const uint64_t boot_frame[] = {
        USER_VA, INITIAL_USER_CS, USER_FLAGS, USER_STACK_VA + USER_STACK_OFFSET, INITIAL_USER_SS
    };
    for (size_t slot = 0; slot < sizeof boot_frame / sizeof boot_frame[0]; ++slot)
        write64(machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + slot * 8, boot_frame[slot]);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {
            .cs = BOOT_CS, .ss = BOOT_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1
        },
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, KERNEL_VA,
                              PAGE_SIZE + sizeof user_code, state, budget, mode, result);
}

static SkrX64SystemState initial_state(void) {
    return (SkrX64SystemState){
        .registers = {[0] = UINT64_MAX, [2] = UINT64_MAX, [4] = BOOT_STACK_VA + BOOT_FRAME_OFFSET},
        .rip = KERNEL_VA,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
}

static void verify_microcode_sequence(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t sequence[] = {
        0xb9,0x8b,0,0,0, 0x31,0xc0, 0x31,0xd2, 0x0f,0x30,
        0xb8,1,0,0,0, 0x0f,0xa2, 0xb9,0x8b,0,0,0, 0x0f,0x32
    };
    memcpy(fixture.kernel.code, sequence, sizeof sequence);
    uint8_t stack[sizeof fixture.boot_stack];
    memcpy(stack, fixture.boot_stack, sizeof stack);
    SkrX64SystemState state = initial_state();
    state.cr2 = UINT64_C(0x1234567890);
    SkrX64RunResult result;
    assert(run(&fixture, &state, 8, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 8 && state.rip == KERNEL_VA + sizeof sequence);
    assert(state.registers[0] == 0 && state.registers[2] == 0 && state.registers[1] == 0x8b);
    assert(state.cr2 == UINT64_C(0x1234567890) && !result.exception_entries);
    assert(!memcmp(stack, fixture.boot_stack, sizeof stack));
}

static void verify_msrs(const SkrX64SystemState *state) {
    assert(state->syscall.sce && state->syscall.star == STAR_VALUE);
    assert(state->syscall.lstar == LSTAR_VALUE && state->syscall.fmask == FMASK_VALUE);
}

static void verify_unchanged(const SkrX64SystemState *before, const SkrX64SystemState *after) {
    assert(after->rip == before->rip && after->rflags == before->rflags);
    assert(after->cs == before->cs && after->ss == before->ss);
    assert(after->defined_flags == before->defined_flags);
    assert(after->cr2 == before->cr2);
    assert(!memcmp(before->registers, after->registers, sizeof before->registers));
    assert(after->syscall.sce == before->syscall.sce && after->syscall.star == before->syscall.star);
    assert(after->syscall.lstar == before->syscall.lstar && after->syscall.fmask == before->syscall.fmask);
    assert(after->syscall.cstar == before->syscall.cstar);
}

static void verify_user_privileged(Fixture *fixture, SkrX64SystemState *state,
                                    SkrX64RunMode mode) {
    const size_t offsets[] = {USER_RDMSR, USER_WRMSR, USER_SYSRET};
    state->registers[0] = 0x1234;
    state->registers[1] = MSR_LSTAR;
    state->registers[2] = 0;
    for (size_t index = 0; index < sizeof offsets / sizeof offsets[0]; ++index) {
        state->rip = USER_VA + offsets[index];
        SkrX64SystemState before = *state;
        SkrX64RunResult result;
        assert(run(fixture, state, 1, mode, &result) ==
               (index < 2 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_PRIVILEGE_FAULT));
        if (index < 2) assert(result.interrupt_vector == 13);
        assert(!result.instructions && !result.syscall_entries && !result.syscall_returns);
        verify_unchanged(&before, state);
    }
}

static void verify_round_trip(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state();
    SkrX64RunResult result;
    const uint64_t user_rsp = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t saved_flags = USER_FLAGS & ~SKR_X64_INTERRUPT_RFLAGS_RF;
    const uint64_t kernel_flags = (saved_flags & ~FMASK_VALUE) | SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t resume = USER_VA + USER_RESUME;
    const SkrMachine *machine = &fixture.machine;
    const uint64_t user_stack_leaf = read64(machine, leaf_address(USER_STACK_VA));
    uint8_t boot_before[PAGE_SIZE], user_before[PAGE_SIZE];
    memcpy(boot_before, fixture.boot_stack, sizeof boot_before);
    memcpy(user_before, fixture.user_stack, sizeof user_before);

    assert(run(&fixture, &state, fixture.kernel.setup_instructions, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == fixture.kernel.setup_instructions);
    assert(state.rip == KERNEL_VA + fixture.kernel.boot_iret && state.cs == BOOT_CS && state.ss == BOOT_SS);
    verify_msrs(&state);
    const uint64_t msrs[] = {EFER_FIXED | EFER_SCE, STAR_VALUE, LSTAR_VALUE, FMASK_VALUE};
    for (size_t index = 0; index < sizeof msrs / sizeof msrs[0]; ++index) {
        assert(state.registers[8 + 2 * index] == (uint32_t)msrs[index]);
        assert(state.registers[9 + 2 * index] == msrs[index] >> 32);
    }

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1);
    assert(state.rip == USER_VA && state.cs == INITIAL_USER_CS && state.ss == INITIAL_USER_SS);
    assert(state.registers[4] == user_rsp && state.rflags == USER_FLAGS);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.syscall_entries == 1 && !result.syscall_returns);
    assert(!result.interrupt_entries && !result.exception_entries && !result.interrupt_returns);
    assert(state.rip == LSTAR_VALUE && state.cs == SYSCALL_CS && state.ss == SYSCALL_SS);
    assert(state.registers[1] == resume && state.registers[11] == saved_flags);
    assert(state.registers[4] == user_rsp && state.rflags == kernel_flags);
    assert(read64(machine, leaf_address(USER_STACK_VA)) == user_stack_leaf);
    assert(!memcmp(user_before, fixture.user_stack, sizeof user_before));
    verify_msrs(&state);

    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state.rip == KERNEL_VA + KERNEL_SYSRET);
    assert(state.registers[12] == SYSCALL_CS && state.registers[13] == SYSCALL_SS);
    assert(state.registers[15] == KERNEL_MARK && state.registers[4] == user_rsp);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

    state.registers[1] = NONCANONICAL;
    SkrX64SystemState before = state;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
    assert(result.syscall_status == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(!result.instructions && !result.syscall_entries && !result.syscall_returns);
    verify_unchanged(&before, &state);

    state.registers[1] = resume;
    state.registers[11] = USER_FLAGS; /* SYSRETQ clears RF even if software places it in R11. */
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.syscall_returns == 1 && !result.syscall_entries);
    assert(state.rip == resume && state.cs == RETURN_CS && state.ss == RETURN_SS);
    assert(state.registers[4] == user_rsp && state.rflags == saved_flags);
    assert(state.registers[1] == resume && state.registers[11] == USER_FLAGS);
    const unsigned star_slots[] = {SYSCALL_CS, SYSCALL_SS, RETURN_CS & ~3u, RETURN_SS & ~3u};
    for (size_t index = 0; index < sizeof star_slots / sizeof star_slots[0]; ++index)
        assert(!read64(machine, GDT_PA + star_slots[index]));

    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state.rip == USER_VA + USER_RDMSR);
    assert(state.registers[12] == RETURN_CS && state.registers[13] == RETURN_SS);
    assert(state.registers[15] == USER_MARK && state.rflags == saved_flags);
    verify_user_privileged(&fixture, &state, mode);
    assert(read64(machine, leaf_address(USER_STACK_VA)) == user_stack_leaf);
    assert(!memcmp(boot_before, fixture.boot_stack, sizeof boot_before));
    assert(!memcmp(user_before, fixture.user_stack, sizeof user_before));
}

static void verify_syscall_stop(Fixture *fixture, SkrX64SystemState *state,
                                 SkrX64SyscallStatus expected, SkrX64RunMode mode) {
    SkrX64SystemState before = *state;
    SkrX64RunResult result;
    const int msr = state->rip == KERNEL_VA + KERNEL_RDMSR ||
                    state->rip == KERNEL_VA + KERNEL_WRMSR;
    assert(run(fixture, state, 1, mode, &result) ==
           (msr ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_SYSCALL_FAULT));
    if (msr) assert(result.interrupt_vector == 13);
    assert(result.syscall_status == expected);
    assert(!result.instructions && !result.syscall_entries && !result.syscall_returns);
    verify_unchanged(&before, state);
}

static void verify_invalid_syscalls_and_msrs(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state();
    state.rip = USER_VA;
    state.cs = INITIAL_USER_CS;
    state.ss = INITIAL_USER_SS;
    state.segments_loaded = 1;
    state.registers[4] = USER_STACK_VA + USER_STACK_OFFSET;
    state.rflags = USER_FLAGS;
    state.syscall.star = STAR_VALUE;
    state.syscall.lstar = LSTAR_VALUE;
    state.syscall.fmask = FMASK_VALUE;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_DISABLED, mode);
    state.syscall.sce = 1;
    state.syscall.star = 0;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_INVALID_SELECTORS, mode);

    state.cs = BOOT_CS;
    state.ss = BOOT_SS;
    state.rip = KERNEL_VA + KERNEL_RDMSR;
    state.registers[0] = UINT64_MAX;
    state.registers[1] = UINT32_C(0x2badca11);
    state.registers[2] = UINT64_MAX;
    state.syscall.star = STAR_VALUE;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_UNKNOWN_MSR, mode);
    state.rip = KERNEL_VA + KERNEL_WRMSR;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_UNKNOWN_MSR, mode);

    state.registers[0] = (uint32_t)NONCANONICAL;
    state.registers[1] = MSR_LSTAR;
    state.registers[2] = NONCANONICAL >> 32;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_INVALID_TARGET, mode);
    state.registers[1] = SKR_X64_MSR_CSTAR;
    state.syscall.cstar = LSTAR_VALUE;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_INVALID_TARGET, mode);
    assert(state.syscall.cstar == LSTAR_VALUE);
    state.registers[0] = 0;
    state.registers[1] = MSR_FMASK;
    state.registers[2] = 1;
    verify_syscall_stop(&fixture, &state, SKR_X64_SYSCALL_INVALID_VALUE, mode);
    verify_msrs(&state);
}

enum { GP_SITE = 0x140, GP_HANDLER = 0x100, GP_TSS_SELECTOR = 88 };

static SkrX64SystemState msr_probe(Fixture *fixture, unsigned cpl, int write,
                                    uint32_t index, uint64_t value) {
    SkrX64SystemState state = initial_state();
    for (unsigned reg = 0; reg < 16; ++reg)
        state.registers[reg] = UINT64_C(0xa5123456789abc00) + reg;
    state.cs = cpl ? INITIAL_USER_CS : BOOT_CS;
    state.ss = cpl ? INITIAL_USER_SS : BOOT_SS;
    state.segments_loaded = 1;
    state.registers[4] = cpl ? USER_STACK_VA + USER_STACK_OFFSET :
                              BOOT_STACK_VA + BOOT_FRAME_OFFSET;
    state.registers[0] = UINT64_C(0xfacecafe00000000) | (uint32_t)value;
    state.registers[2] = UINT64_C(0x1234fedc00000000) | (value >> 32);
    state.registers[1] = UINT64_C(0xbadc0ffe00000000) | index;
    state.cr2 = UINT64_C(0x123456789abc);
    state.rip = cpl ? USER_VA + USER_RDMSR : KERNEL_VA + GP_SITE;
    uint8_t *code = cpl ? fixture->user + USER_RDMSR : fixture->kernel.code + GP_SITE;
    code[0] = 0x0f; code[1] = write ? 0x30 : 0x32; code[2] = 0x90;
    return state;
}

static void verify_msr_refusal(unsigned cpl, int write, uint32_t index,
                               uint64_t value, SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = msr_probe(&fixture, cpl, write, index, value);
    /* Warm only fetch A bits before taking the full RAM snapshot. A fault
     * must not modify the operand registers, MSRs, CR2 or ordinary memory. */
    uint8_t *code = cpl ? fixture.user + USER_RDMSR : fixture.kernel.code + GP_SITE;
    code[0] = code[1] = 0x90;
    SkrX64SystemState warm = state;
    SkrX64RunResult result;
    assert(run(&fixture, &warm, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    code[0] = 0x0f; code[1] = write ? 0x30 : 0x32;
    const Fixture memory_before = fixture;
    const SkrX64SystemState before = state;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_vector == 13 && result.interrupt_status == SKR_X64_INTERRUPT_IDT_LIMIT);
    assert(!result.instructions && !result.exception_entries && !result.interrupt_entries);
    assert(!result.syscall_entries && !result.syscall_returns);
    verify_unchanged(&before, &state);
    assert(!memcmp(&fixture, &memory_before, sizeof fixture));
}

static void install_gp_handler(Fixture *fixture, SkrX64SystemState *state) {
    const uint8_t handler[] = {
        0x90,                         /* stop after entry to inspect the frame */
        0x48,0x83,0x44,0x24,0x08,0x02, /* addq $2,8(%rsp): extable-like skip */
        0x48,0x83,0xc4,0x08,           /* discard #GP error code */
        0x48,0xcf                      /* iretq */
    };
    memcpy(fixture->kernel.code + GP_HANDLER, handler, sizeof handler);
    assert(skr_machine_map_ram(&fixture->machine, IDT_PA, fixture->idt, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, TSS_PA, fixture->tss, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(&fixture->machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(&fixture->machine, leaf_address(TSS_VA), TSS_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    const uint64_t target = KERNEL_VA + GP_HANDLER;
    const uint64_t gate = (target & 0xffff) | ((uint64_t)BOOT_CS << 16) |
                          (UINT64_C(0x8e) << 40) | (((target >> 16) & 0xffff) << 48);
    write64(&fixture->machine, IDT_PA + 13 * 16, gate);
    write64(&fixture->machine, IDT_PA + 13 * 16 + 8, target >> 32);
    state->idtr_base = IDT_VA;
    state->idtr_limit = 13 * 16 + 15;
    state->idtr_loaded = 1;
    /* Cached busy TSS supplies RSP0 for the CPL3 fault. */
    write64(&fixture->machine, TSS_PA + 4, BOOT_STACK_VA + 0xc0b);
    const uint64_t tss_desc = UINT64_C(0x67) | ((TSS_VA & 0xffffff) << 16) |
                              (UINT64_C(0x8b) << 40) | (((TSS_VA >> 24) & 0xff) << 56);
    write64(&fixture->machine, GDT_PA + GP_TSS_SELECTOR, tss_desc);
    write64(&fixture->machine, GDT_PA + GP_TSS_SELECTOR + 8, TSS_VA >> 32);
    state->gdtr_base = GDT_VA;
    state->gdtr_limit = GP_TSS_SELECTOR + 15;
    state->gdtr_loaded = 1;
    state->tr = (SkrX64TaskRegister){.base = TSS_VA, .limit = 0x67, .selector = GP_TSS_SELECTOR};
}

static void verify_msr_recovery(unsigned cpl, int write, uint32_t index,
                                 uint64_t value, SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = msr_probe(&fixture, cpl, write, index, value);
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0x451);
    install_gp_handler(&fixture, &state);
    const SkrX64SystemState before = state;
    uint8_t user_stack[PAGE_SIZE];
    memcpy(user_stack, fixture.user_stack, sizeof user_stack);
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1 && !result.interrupt_entries);
    assert(result.interrupt_vector == 13 && result.interrupt_status == SKR_X64_INTERRUPT_OK);
    assert(state.rip == KERNEL_VA + GP_HANDLER + 1 && state.cs == BOOT_CS);
    assert(state.ss == (cpl ? 0 : BOOT_SS) && state.cr2 == before.cr2);
    const uint64_t stack_top = cpl ? BOOT_STACK_VA + 0xc0b : before.registers[4];
    const uint64_t frame = (stack_top & ~UINT64_C(15)) - 48;
    assert(state.registers[4] == frame);
    const uint64_t expected[] = {0, before.rip, before.cs,
        before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF, before.registers[4], before.ss};
    for (unsigned slot = 0; slot < 6; ++slot)
        assert(read64(&fixture.machine, BOOT_STACK_PA + frame - BOOT_STACK_VA + slot * 8) == expected[slot]);
    for (unsigned reg = 0; reg < 16; ++reg)
        if (reg != 4) assert(state.registers[reg] == before.registers[reg]);
    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && result.interrupt_returns == 1 && !result.exception_entries);
    assert(state.rip == before.rip + 2 && state.cs == before.cs && state.ss == before.ss);
    assert(state.rflags == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.cr2 == before.cr2 && !memcmp(user_stack, fixture.user_stack, sizeof user_stack));
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == before.rip + 3 && !result.exception_entries);
    assert(state.rflags == before.rflags && state.cr2 == before.cr2);
}

static void verify_msr_fault_contract(SkrX64RunMode mode) {
    /* These include the Intel feature-control and miscellaneous-feature
     * rdmsrl_safe probes made by unmodified Linux 6.8. */
    const uint32_t unknown[] = {0x3a, 0x140, 0xce, 0x2badca11};
    for (unsigned cpl = 0; cpl <= 3; cpl += 3)
        for (unsigned write = 0; write <= 1; ++write)
            for (size_t i = 0; i < sizeof unknown / sizeof unknown[0]; ++i)
                verify_msr_refusal(cpl, write, unknown[i], UINT64_C(0x123456789abcdef0), mode);
    for (unsigned bit = 0; bit < 64; ++bit)
        verify_msr_refusal(0, 1, SKR_X64_MSR_BIOS_SIGN_ID, UINT64_C(1) << bit, mode);
    for (unsigned write = 0; write <= 1; ++write) {
        verify_msr_refusal(3, write, SKR_X64_MSR_BIOS_SIGN_ID, 0, mode);
        verify_msr_refusal(3, write, SKR_X64_MSR_TSC, 0, mode);
        verify_msr_recovery(0, write, unknown[write], 0, mode);
        verify_msr_recovery(3, write, SKR_X64_MSR_BIOS_SIGN_ID, 0, mode);
        verify_msr_recovery(3, write, SKR_X64_MSR_TSC, 0, mode);
    }
    verify_msr_recovery(0, 1, SKR_X64_MSR_BIOS_SIGN_ID, UINT64_C(1) << 63, mode);

    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = msr_probe(&fixture, 0, 1, SKR_X64_MSR_BIOS_SIGN_ID, 0);
    SkrX64RunResult result;
    /* Only ECX and EDX:EAX participate; nonzero high GPR halves are ignored. */
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries);
    state = msr_probe(&fixture, 0, 0, SKR_X64_MSR_BIOS_SIGN_ID, UINT64_MAX);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !state.registers[0] && !state.registers[2]);

    state = msr_probe(&fixture, 0, 0, 0x3a, 0);
    install_gp_handler(&fixture, &state);
    fixture.kernel.code[GP_HANDLER] = 0x0f;
    fixture.kernel.code[GP_HANDLER + 1] = 0x32; /* bounded faulting handler */
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && result.exception_entries == 1 && result.interrupt_vector == 13);
    assert(state.rip == KERNEL_VA + GP_HANDLER && state.cr2 == UINT64_C(0x123456789abc));
    puts("MSR #GP(0): 84 atomic refusals, 7 CPL0/CPL3 frame/IRET recoveries, widths and bounded nesting: PASS");
}

#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
static void verify_paired_syscalls(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state();
    SkrX64RunResult result;
    const size_t half = (size_t)(UINT64_C(1) << 47);
    const uint64_t alias = UINT64_C(0xffffff8000000000) |
                           (LSTAR_VALUE & ((UINT64_C(1) << 39) - 1));
    /* Install a supervisor-only alias for the existing handler. The
     * original user mapping and the SYSRETQ address stay in low memory. */
    write64(&fixture.machine, TABLE_PA + index_offset(alias, 39),
            (TABLE_PA + PAGE_SIZE) | PTE_PRESENT);
    fixture.user[USER_RESUME] = 0xeb;
    fixture.user[USER_RESUME + 1] = 0xfc; /* JMP back to SYSCALL */
    assert(run(&fixture, &state, fixture.kernel.setup_instructions + 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.rip == USER_VA && (state.cs & 3) == 3);
    state.syscall.lstar = alias;
    SkrX64SystemConfig config = {.lapic = &fixture.lapic, .canonical_pair = 1};
    const SkrX64SystemState before = state;
    assert(skr_x64_run_system(&fixture.machine, &paging, &config, 0, PAGE_SIZE,
                              &state, 4, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
    verify_unchanged(&before, &state);
    config.canonical_pair = 0;
    assert(skr_x64_run_system(&fixture.machine, &paging, &config, 0, half,
                              &state, 4, mode, &result) == SKR_X64_RUN_INVALID_PC);
    assert(state.rip == alias && result.instructions == 1);
    config.canonical_pair = 1;
    state = before;
    const size_t cycles = 128;
    assert(skr_x64_run_system(&fixture.machine, &paging, &config, 0, half,
                              &state, cycles * 6, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == cycles * 6 && result.syscall_entries == cycles &&
           result.syscall_returns == cycles && state.rip == USER_VA &&
           state.cs == RETURN_CS && state.ss == RETURN_SS && state.registers[15] == KERNEL_MARK);
    write64(&fixture.machine, leaf_address(KERNEL_VA), KERNEL_PA | PTE_PRESENT | PTE_NX);
    SkrX64RunStatus status = skr_x64_run_system(&fixture.machine, &paging, &config, 0,
                                              half, &state, 6, mode, &result);
    assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 &&
           result.syscall_entries == 1 && !result.syscall_returns && state.rip == alias &&
           result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    puts("128 paired user/kernel SYSCALL and SYSRETQ round trips, budget and NX: PASS");
}
#endif

int main(void) {
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
    verify_paired_syscalls(SKR_X64_RUN_REFERENCE);
#endif
    verify_round_trip(SKR_X64_RUN_REFERENCE);
    verify_microcode_sequence(SKR_X64_RUN_REFERENCE);
    verify_invalid_syscalls_and_msrs(SKR_X64_RUN_REFERENCE);
    verify_msr_fault_contract(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest WRMSR, SYSCALL and SYSRETQ: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
        verify_paired_syscalls(SKR_X64_RUN_NATIVE);
#endif
        verify_round_trip(SKR_X64_RUN_NATIVE);
        verify_microcode_sequence(SKR_X64_RUN_NATIVE);
        verify_invalid_syscalls_and_msrs(SKR_X64_RUN_NATIVE);
        verify_msr_fault_contract(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest WRMSR, SYSCALL and SYSRETQ: PASS");
    }
    return 0;
}
