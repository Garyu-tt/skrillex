/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    BOOT_FRAME_OFFSET = 0xbe0,
    IRQ_HANDLER_OFFSET = 16,
    IRQ_ISR_OFFSET = IRQ_HANDLER_OFFSET + 3,
    PF_HANDLER_OFFSET = 64,
    SOURCE_PROGRAM_OFFSET = 96,
    SOURCE_HANDLER_OFFSET = 112,
    SOURCE_NOP_OFFSET = 128,
    USER_FAULT_OFFSET = 9,
    USER_RESUME_OFFSET = 12,
    USER_RET_OFFSET = 19,
    USER_CLI_OFFSET = 24,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    USER_CS_INDEX = 24,
    USER_SS_INDEX = 32,
    USER_CS = USER_CS_INDEX | 3,
    USER_SS = USER_SS_INDEX | 3,
    TSS_SELECTOR = 40,
    GDT_LIMIT = TSS_SELECTOR + 15,
    TSS_LIMIT = 0x67,
    TSS_OFFSET = 0x100,
    TSS_RSP0_OFFSET = 4,
    KERNEL_STACK_OFFSET = 0xfd3,
    USER_STACK_OFFSET = 0xfcb,
    SOURCE_STACK_OFFSET = 0xb00,
    IRQ_FRAME_SIZE = 5 * 8,
    PF_FRAME_SIZE = IRQ_FRAME_SIZE + 8,
    IRQ_FRAME_OFFSET = (KERNEL_STACK_OFFSET & ~15u) - IRQ_FRAME_SIZE,
    PF_FRAME_OFFSET = (KERNEL_STACK_OFFSET & ~15u) - PF_FRAME_SIZE,
    DATA_OFFSET = 0x38,
    IRQ_VECTOR = 0x51,
    IRQ_BIT = 1u << (IRQ_VECTOR % 32),
    IRQ_ISR = SKR_X64_LAPIC_ISR + (IRQ_VECTOR / 32) * SKR_X64_LAPIC_REGISTER_STRIDE,
    IDT_LIMIT = IRQ_VECTOR * 16 + 15
};

#define KERNEL_CODE_VA UINT64_C(0x0000306600000000)
#define USER_CODE_VA (KERNEL_CODE_VA + PAGE_SIZE)
#define GDT_VA (KERNEL_CODE_VA + 2 * PAGE_SIZE)
#define IDT_VA (KERNEL_CODE_VA + 3 * PAGE_SIZE)
#define TSS_VA (KERNEL_CODE_VA + 4 * PAGE_SIZE)
#define KERNEL_STACK_VA (KERNEL_CODE_VA + 5 * PAGE_SIZE)
#define BOOT_STACK_VA (KERNEL_CODE_VA + 6 * PAGE_SIZE)
#define USER_STACK_VA (KERNEL_CODE_VA + 7 * PAGE_SIZE)
#define USER_DATA_VA (KERNEL_CODE_VA + 8 * PAGE_SIZE)
#define SUPERVISOR_DATA_VA (KERNEL_CODE_VA + 9 * PAGE_SIZE)
#define LAPIC_VA (KERNEL_CODE_VA + 10 * PAGE_SIZE)
#define TSS_BASE (TSS_VA + TSS_OFFSET)

#define TABLE_PA UINT64_C(0x110000000)
#define KERNEL_CODE_PA UINT64_C(0x210000000)
#define USER_CODE_PA UINT64_C(0x330000000)
#define GDT_PA UINT64_C(0x420000000)
#define IDT_PA UINT64_C(0x530000000)
#define TSS_PA UINT64_C(0x640000000)
#define KERNEL_STACK_PA UINT64_C(0x750000000)
#define BOOT_STACK_PA UINT64_C(0x860000000)
#define USER_STACK_PA UINT64_C(0x970000000)
#define USER_DATA_PA UINT64_C(0xa80000000)
#define SUPERVISOR_DATA_PA UINT64_C(0xb90000000)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define DESC_ACCESSED (UINT64_C(1) << 40)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define USER_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | \
                     UINT64_C(0x441))
#define USER_VALUE UINT64_C(0xb3d591f4c2786e54)
#define USER_MARK UINT64_C(0xd91a6f42)
#define RESUME_MARK UINT64_C(0x5ca7ed13)
#define SOURCE_MARK UINT64_C(0xa13c59e7)

static const uint8_t kernel_code[] = {
    0x48, 0xcf,                                    /* iretq to the initial user frame */
    [IRQ_HANDLER_OFFSET] = 0x49, 0x8c, 0xd3,       /* mov r11,ss */
    [IRQ_ISR_OFFSET] = 0x45, 0x8b, 0xb0, (uint8_t)IRQ_ISR, (uint8_t)(IRQ_ISR >> 8), 0, 0,
    0x41, 0x89, 0xb0, SKR_X64_LAPIC_EOI, 0, 0, 0, /* mov [r8+EOI],esi */
    0x48, 0xcf,
    [PF_HANDLER_OFFSET] = 0x41, 0x0f, 0x20, 0xd5, /* mov r13,cr2 */
    0x4c, 0x8b, 0x34, 0x24,                      /* mov r14,[rsp] */
    0x48, 0x89, 0x44, 0x24, 0x08,                /* mov [rsp+8],rax */
    0x48, 0x01, 0xcc,                            /* add rsp,rcx */
    0x48, 0xcf,                                   /* iretq */
    [SOURCE_PROGRAM_OFFSET] = 0xfb,               /* sti */
    0x90,                                         /* interrupt shadow instruction */
    0xf4,                                         /* hlt */
    0x90,                                         /* resume after the first hlt */
    0xf4,                                         /* hlt */
    [SOURCE_HANDLER_OFFSET] = 0x41, 0xbe, 0xe7, 0x59, 0x3c, 0xa1, /* mov r14d,SOURCE_MARK */
    0x48, 0xcf,                                   /* iretq, deliberately no LAPIC EOI */
    [SOURCE_NOP_OFFSET] = 0x90
};

static const uint8_t user_code[] = {
    0x41, 0xbf, 0x42, 0x6f, 0x1a, 0xd9,          /* mov r15d,USER_MARK */
    0x4c, 0x8b, 0x17,                            /* mov r10,[rdi] */
    [USER_FAULT_OFFSET] = 0x4c, 0x8b, 0x22,       /* mov r12,[rdx] */
    [USER_RESUME_OFFSET] = 0x41, 0xb9, 0x13, 0xed, 0xa7, 0x5c, /* mov r9d,RESUME_MARK */
    0x90,                                        /* nop */
    [USER_RET_OFFSET] = 0xc3, 0xcc,               /* ret; unreachable fallthrough */
    [USER_CLI_OFFSET] = 0xfa
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t kernel[sizeof kernel_code];
    uint8_t user[sizeof user_code];
    uint8_t gdt[PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
    uint8_t tss[PAGE_SIZE];
    uint8_t kernel_stack[PAGE_SIZE];
    uint8_t boot_stack[PAGE_SIZE];
    uint8_t user_stack[PAGE_SIZE];
    uint8_t user_data[PAGE_SIZE];
    uint8_t supervisor_data[PAGE_SIZE];
} Fixture;

typedef struct TestInterruptSource {
    uint8_t vector;
    unsigned pending;
    unsigned reject_accept;
    size_t accepted;
} TestInterruptSource;

static int test_interrupt_peek(void *context, uint8_t *vector) {
    const TestInterruptSource *source = context;
    if (!source->pending) return 0;
    *vector = source->vector;
    return 1;
}

static int test_interrupt_accept(void *context, unsigned vector) {
    TestInterruptSource *source = context;
    if (!source->pending || source->reject_accept || vector != source->vector)
        return 0;
    source->pending = 0;
    ++source->accepted;
    return 1;
}

static SkrX64InterruptSource test_interrupt_source(TestInterruptSource *source) {
    return (SkrX64InterruptSource){
        .context = source, .peek = test_interrupt_peek, .accept = test_interrupt_accept
    };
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

static void install_gate(const SkrMachine *machine, unsigned vector, uint64_t handler) {
    const uint64_t gate = IDT_PA + vector * 16;
    uint64_t low = (handler & UINT64_C(0xffff)) | ((uint64_t)KERNEL_CS << 16) |
                   (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, gate, low);
    write64(machine, gate + 8, handler >> 32);
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->kernel, kernel_code, sizeof kernel_code);
    memcpy(fixture->user, user_code, sizeof user_code);
    memset(fixture->boot_stack, 0x68, sizeof fixture->boot_stack);
    memset(fixture->user_stack, 0x6a, sizeof fixture->user_stack);

    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, KERNEL_CODE_PA, fixture->kernel, sizeof fixture->kernel,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, USER_CODE_PA, fixture->user, sizeof fixture->user,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {GDT_PA, IDT_PA, TSS_PA, KERNEL_STACK_PA, BOOT_STACK_PA,
                              USER_STACK_PA, USER_DATA_PA, SUPERVISOR_DATA_PA};
    uint8_t *buffers[] = {fixture->gdt, fixture->idt, fixture->tss, fixture->kernel_stack,
                          fixture->boot_stack, fixture->user_stack, fixture->user_data,
                          fixture->supervisor_data};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR, 4,
                                SKR_X64_LAPIC_SOFTWARE_ENABLE | UINT64_C(0xff)) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(KERNEL_CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
    write64(machine, leaf_address(KERNEL_CODE_VA), KERNEL_CODE_PA | PTE_PRESENT);
    write64(machine, leaf_address(USER_CODE_VA), USER_CODE_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(TSS_VA), TSS_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(KERNEL_STACK_VA), KERNEL_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(BOOT_STACK_VA), BOOT_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(USER_STACK_VA), USER_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    write64(machine, leaf_address(USER_DATA_VA), USER_DATA_PA | PTE_PRESENT | PTE_USER | PTE_NX);
    write64(machine, leaf_address(SUPERVISOR_DATA_VA), SUPERVISOR_DATA_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(LAPIC_VA), SKR_X64_LAPIC_BASE | PTE_PRESENT | PTE_WRITE | PTE_NX);

    write64(machine, GDT_PA + KERNEL_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + KERNEL_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + USER_CS_INDEX, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + USER_SS_INDEX, STACK_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + TSS_SELECTOR,
            TSS_LIMIT | ((TSS_BASE & UINT64_C(0xffffff)) << 16) | (UINT64_C(0x8b) << 40) |
            ((TSS_BASE & UINT64_C(0xff000000)) << 32));
    write64(machine, GDT_PA + TSS_SELECTOR + 8, TSS_BASE >> 32);
    write64(machine, TSS_PA + TSS_OFFSET + TSS_RSP0_OFFSET, KERNEL_STACK_VA + KERNEL_STACK_OFFSET);
    install_gate(machine, IRQ_VECTOR, KERNEL_CODE_VA + IRQ_HANDLER_OFFSET);
    install_gate(machine, SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR, KERNEL_CODE_VA + PF_HANDLER_OFFSET);

    const uint64_t boot_frame[] = {
        USER_CODE_VA, USER_CS, USER_RFLAGS, USER_STACK_VA + USER_STACK_OFFSET, USER_SS
    };
    for (size_t slot = 0; slot < sizeof boot_frame / sizeof boot_frame[0]; ++slot)
        write64(machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + slot * 8, boot_frame[slot]);
    write64(machine, USER_STACK_PA + USER_STACK_OFFSET, USER_CODE_VA + USER_CLI_OFFSET);
    write64(machine, USER_DATA_PA + DATA_OFFSET, USER_VALUE);
    write64(machine, SUPERVISOR_DATA_PA + DATA_OFFSET, UINT64_C(0x815e63a21fc94bab));
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {
            .idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
            .tr = {.base = TSS_BASE, .limit = TSS_LIMIT, .selector = TSS_SELECTOR}
        },
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, KERNEL_CODE_VA,
                              PAGE_SIZE + sizeof user_code, state, budget, mode, result);
}

static SkrX64RunStatus run_source(Fixture *fixture, const SkrX64InterruptSource *source,
                                  SkrX64SystemState *state, size_t budget,
                                  SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {
            .idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
            .tr = {.base = TSS_BASE, .limit = TSS_LIMIT, .selector = TSS_SELECTOR}
        },
        .interrupt_source = source
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, KERNEL_CODE_VA,
                              PAGE_SIZE + sizeof user_code, state, budget, mode, result);
}

static SkrX64SystemState initialize_source_state(Fixture *fixture,
                                                  const SkrX64InterruptSource *source,
                                                  SkrX64RunMode mode) {
    SkrX64SystemState state = {
        .registers = {[4] = BOOT_STACK_VA + SOURCE_STACK_OFFSET},
        .rip = KERNEL_CODE_VA + SOURCE_NOP_OFFSET,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    SkrX64RunResult result;
    assert(run_source(fixture, source, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.interrupt_entries);
    return state;
}

static void set_stack_guards(Fixture *fixture, size_t offset, size_t size) {
    memset(fixture->kernel_stack + offset - 1, 0xa5, size + 2);
    fixture->kernel_stack[offset + size] = 0x5a;
}

static void verify_frame(const Fixture *fixture, size_t offset, const uint64_t *words, size_t count) {
    for (size_t slot = 0; slot < count; ++slot)
        assert(read64(&fixture->machine, KERNEL_STACK_PA + offset + slot * 8) == words[slot]);
    assert(fixture->kernel_stack[offset - 1] == 0xa5);
    assert(fixture->kernel_stack[offset + count * 8] == 0x5a);
}

static void verify_user_entry_and_irq(Fixture *fixture, SkrX64SystemState *state,
                                      SkrX64RunMode mode) {
    SkrX64RunResult result;
    const SkrMachine *machine = &fixture->machine;
    const uint64_t user_rsp = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t interrupted_rip = USER_CODE_VA + USER_FAULT_OFFSET;
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1);
    assert(state->rip == USER_CODE_VA && state->cs == USER_CS && state->ss == USER_SS);
    assert(state->registers[4] == user_rsp && state->rflags == USER_RFLAGS);
    assert(state->tr.selector == TSS_SELECTOR && state->tr.base == TSS_BASE);
    assert(read64(machine, GDT_PA + USER_CS_INDEX) == (CODE_DESCRIPTOR | DESC_DPL3 | DESC_ACCESSED));
    assert(read64(machine, GDT_PA + USER_SS_INDEX) == (STACK_DESCRIPTOR | DESC_DPL3 | DESC_ACCESSED));

    assert(run(fixture, state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state->rip == interrupted_rip);
    assert(state->registers[15] == USER_MARK && state->registers[10] == USER_VALUE);
    assert(read64(machine, leaf_address(USER_CODE_VA)) ==
           (USER_CODE_PA | PTE_PRESENT | PTE_USER | PTE_ACCESSED));
    assert(read64(machine, leaf_address(USER_DATA_VA)) ==
           (USER_DATA_PA | PTE_PRESENT | PTE_USER | PTE_NX | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

    set_stack_guards(fixture, IRQ_FRAME_OFFSET, IRQ_FRAME_SIZE);
    assert(skr_x64_lapic_raise(&fixture->lapic, IRQ_VECTOR));
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_entries == 1 && result.interrupt_vector == IRQ_VECTOR);
    assert(!result.exception_entries && state->rip == KERNEL_CODE_VA + IRQ_ISR_OFFSET);
    assert(state->cs == KERNEL_CS && !state->ss && !state->registers[11]);
    assert(state->registers[4] == KERNEL_STACK_VA + IRQ_FRAME_OFFSET);
    assert(state->rflags == (USER_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF));
    const uint64_t frame[] = {interrupted_rip, USER_CS, USER_RFLAGS, user_rsp, USER_SS};
    verify_frame(fixture, IRQ_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
    assert(read64(machine, leaf_address(TSS_VA)) == (TSS_PA | PTE_PRESENT | PTE_NX | PTE_ACCESSED));
    assert(read64(machine, leaf_address(KERNEL_STACK_VA)) ==
           (KERNEL_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX | PTE_ACCESSED | PTE_DIRTY));

    assert(run(fixture, state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && result.mmio_accesses == 2 && result.interrupt_returns == 1);
    assert(state->registers[14] == IRQ_BIT && state->rip == interrupted_rip);
    assert(state->cs == USER_CS && state->ss == USER_SS && state->registers[4] == user_rsp);
    assert(state->rflags == USER_RFLAGS);
    uint64_t isr;
    assert(skr_machine_read_le(machine, SKR_X64_LAPIC_BASE + IRQ_ISR, 4, &isr) == SKR_MACHINE_OK);
    assert(!isr);
    verify_frame(fixture, IRQ_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
}

static void verify_user_page_fault(Fixture *fixture, SkrX64SystemState *state, uint64_t address,
                                   uint32_t expected_error, SkrX64RunMode mode) {
    const uint64_t fault_rip = state->rip;
    const uint64_t user_rsp = state->registers[4];
    const uint16_t user_cs = state->cs, user_ss = state->ss;
    const uint64_t saved_flags = state->rflags | SKR_X64_INTERRUPT_RFLAGS_RF;
    SkrX64RunResult result;
    set_stack_guards(fixture, PF_FRAME_OFFSET, PF_FRAME_SIZE);
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1 && !result.interrupt_entries);
    assert(result.interrupt_vector == SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_OK);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == address);
    assert(result.mmu.page_fault_error == expected_error);
    assert(state->rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4);
    assert(state->page_fault_active && state->cr2 == address && state->registers[13] == address);
    assert(state->cs == KERNEL_CS && !state->ss && state->registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET);
    assert(!(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
    const uint64_t frame[] = {expected_error, fault_rip, user_cs, saved_flags, user_rsp, user_ss};
    verify_frame(fixture, PF_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
}

static void verify_user_data_and_return(Fixture *fixture, SkrX64SystemState *state,
                                        SkrX64RunMode mode) {
    const uint32_t error = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER;
    const uint64_t user_rsp = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t resume = USER_CODE_VA + USER_RESUME_OFFSET;
    const SkrMachine *machine = &fixture->machine;
    verify_user_page_fault(fixture, state, SUPERVISOR_DATA_VA + DATA_OFFSET, error, mode);
    assert(state->registers[12] == UINT64_MAX);
    assert(read64(machine, leaf_address(SUPERVISOR_DATA_VA)) ==
           (SUPERVISOR_DATA_PA | PTE_PRESENT | PTE_NX));

    SkrX64RunResult result;
    assert(run(fixture, state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && result.interrupt_returns == 1 && !result.exception_entries);
    assert(state->registers[14] == error && state->registers[12] == UINT64_MAX);
    assert(read64(machine, KERNEL_STACK_PA + PF_FRAME_OFFSET + 8) == resume);
    assert(state->rip == resume && state->cs == USER_CS && state->ss == USER_SS);
    assert(state->rflags == (USER_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(state->registers[4] == user_rsp && !state->page_fault_active);

    /* A near RET at CPL3 reads the guest stack and reaches the target. */
    assert(run(fixture, state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && !result.exception_entries);
    assert(state->rip == USER_CODE_VA + USER_CLI_OFFSET && state->registers[4] == user_rsp + 8);
    assert(state->registers[9] == RESUME_MARK && state->rflags == USER_RFLAGS);
    assert(read64(machine, leaf_address(USER_STACK_VA)) ==
           (USER_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX | PTE_USER | PTE_ACCESSED));
}

static void verify_denied_cli(Fixture *fixture, SkrX64SystemState *state, SkrX64RunMode mode) {
    const uint64_t cli = USER_CODE_VA + USER_CLI_OFFSET;
    uint64_t registers[16];
    memcpy(registers, state->registers, sizeof registers);
    SkrX64RunResult result;
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!result.instructions && !result.exception_entries && !result.mmio_accesses);
    assert(state->rip == cli && result.guest_pc == cli);
    assert(state->cs == USER_CS && state->ss == USER_SS && state->rflags == USER_RFLAGS);
    assert(state->defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS && !state->interrupt_shadow && !state->halted);
    assert(!memcmp(registers, state->registers, sizeof registers));
}

static void verify_supervisor_fetch_denied(Fixture *fixture, SkrX64SystemState *state,
                                          SkrX64RunMode mode) {
    const uint64_t address = KERNEL_CODE_VA + IRQ_HANDLER_OFFSET;
    state->rip = address;
    verify_user_page_fault(fixture, state, address,
                           SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION,
                           mode);
}

static void verify_user_return_stack_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t stack_pointer = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t denied_leaf = USER_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    write64(&fixture.machine, leaf_address(USER_STACK_VA), denied_leaf);
    SkrX64SystemState state = {
        .registers = {[4] = stack_pointer},
        .rip = USER_CODE_VA + USER_RET_OFFSET,
        .rflags = USER_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = USER_CS, .ss = USER_SS, .segments_loaded = 1
    };
    /* A failed pop saves the RET instruction and the original user stack pointer. */
    verify_user_page_fault(&fixture, &state, stack_pointer,
                           SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER, mode);
    assert(read64(&fixture.machine, leaf_address(USER_STACK_VA)) == denied_leaf);
    assert(read64(&fixture.machine, USER_STACK_PA + USER_STACK_OFFSET) ==
           USER_CODE_VA + USER_CLI_OFFSET);
}

static void verify_external_source_validation(void) {
    Fixture fixture;
    init_fixture(&fixture);
    TestInterruptSource pending = {.vector = IRQ_VECTOR};
    const SkrX64InterruptSource malformed[] = {
        {.context = &pending, .peek = test_interrupt_peek},
        {.context = &pending, .accept = test_interrupt_accept}
    };
    for (size_t index = 0; index < sizeof malformed / sizeof malformed[0]; ++index) {
        const SkrX64SystemConfig config = {
            .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS},
            .interrupt_source = &malformed[index]
        };
        SkrX64SystemState state = {
            .registers = {[4] = BOOT_STACK_VA + SOURCE_STACK_OFFSET},
            .rip = KERNEL_CODE_VA + SOURCE_NOP_OFFSET,
            .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
        };
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(skr_x64_run_system(&fixture.machine, &paging, &config, KERNEL_CODE_VA,
                                  PAGE_SIZE + sizeof user_code, &state, 1,
                                  SKR_X64_RUN_REFERENCE, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
        assert(result.guest_pc == before.rip && !memcmp(&state, &before, sizeof state));
    }

    uint8_t preserved = 0xa5;
    assert(!test_interrupt_peek(&pending, &preserved) && preserved == 0xa5);
    assert(!test_interrupt_accept(&pending, IRQ_VECTOR + 1));
    assert(!pending.pending && !pending.accepted);
}

static void verify_external_source_rollback(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    TestInterruptSource pending = {.vector = IRQ_VECTOR};
    SkrX64InterruptSource source = test_interrupt_source(&pending);
    SkrX64SystemState state = initialize_source_state(&fixture, &source, mode);
    state.rip = KERNEL_CODE_VA + SOURCE_NOP_OFFSET;
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
    state.registers[4] = BOOT_STACK_VA + SOURCE_STACK_OFFSET;

    /* A malformed gate is rejected before the source is accepted. */
    write64(&fixture.machine, IDT_PA + IRQ_VECTOR * 16, 0);
    write64(&fixture.machine, IDT_PA + IRQ_VECTOR * 16 + 8, 0);
    pending.pending = 1;
    SkrX64SystemState before = state;
    uint8_t tables_before[sizeof fixture.tables], stack_before[sizeof fixture.boot_stack];
    memcpy(tables_before, fixture.tables, sizeof tables_before);
    memcpy(stack_before, fixture.boot_stack, sizeof stack_before);
    SkrX64RunResult result;
    assert(run_source(&fixture, &source, &state, 1, mode, &result) ==
           SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.interrupt_entries);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(pending.pending && !pending.accepted && !memcmp(&state, &before, sizeof state));
    assert(!memcmp(fixture.tables, tables_before, sizeof tables_before));
    assert(!memcmp(fixture.boot_stack, stack_before, sizeof stack_before));

    install_gate(&fixture.machine, IRQ_VECTOR, KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET);

    /* A checked frame write failure likewise leaves the vector pending. */
    state.registers[4] = USER_DATA_VA + 0x100;
    before = state;
    uint8_t user_before[sizeof fixture.user_data];
    memcpy(tables_before, fixture.tables, sizeof tables_before);
    memcpy(user_before, fixture.user_data, sizeof user_before);
    assert(run_source(&fixture, &source, &state, 1, mode, &result) ==
           SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.interrupt_entries);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(pending.pending && !pending.accepted && !memcmp(&state, &before, sizeof state));
    assert(!memcmp(fixture.tables, tables_before, sizeof tables_before));
    assert(!memcmp(fixture.user_data, user_before, sizeof user_before));

    /* The source can disappear at the final claim without publishing staging. */
    state.registers[4] = BOOT_STACK_VA + SOURCE_STACK_OFFSET;
    pending.reject_accept = 1;
    before = state;
    memcpy(tables_before, fixture.tables, sizeof tables_before);
    memcpy(stack_before, fixture.boot_stack, sizeof stack_before);
    assert(run_source(&fixture, &source, &state, 1, mode, &result) ==
           SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.interrupt_entries);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_NOT_PENDING);
    assert(pending.pending && !pending.accepted && !memcmp(&state, &before, sizeof state));
    assert(!memcmp(fixture.tables, tables_before, sizeof tables_before));
    assert(!memcmp(fixture.boot_stack, stack_before, sizeof stack_before));

    pending.reject_accept = 0;
    assert(run_source(&fixture, &source, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_entries == 1);
    assert(!pending.pending && pending.accepted == 1);
    assert(state.rip == KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET + 6);
    assert(state.registers[14] == SOURCE_MARK);
}

static void verify_external_source_halt(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    install_gate(&fixture.machine, IRQ_VECTOR, KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET);
    TestInterruptSource pending = {.vector = IRQ_VECTOR, .pending = 1};
    SkrX64InterruptSource source = test_interrupt_source(&pending);
    SkrX64SystemState state = initialize_source_state(&fixture, &source, mode);
    state.rip = KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET;
    state.rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    state.registers[4] = BOOT_STACK_VA + SOURCE_STACK_OFFSET;
    SkrX64RunResult result;

    assert(run_source(&fixture, &source, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.interrupt_entries);
    assert(state.rip == KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET + 1);
    assert((state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF) && state.interrupt_shadow == 1);
    assert(pending.pending && !pending.accepted);

    assert(run_source(&fixture, &source, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.interrupt_entries);
    assert(state.rip == KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET + 2);
    assert(!state.interrupt_shadow && pending.pending && !pending.accepted);

    assert(run_source(&fixture, &source, &state, 3, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 3 && result.interrupt_entries == 1 &&
           result.interrupt_returns == 1 && !result.mmio_accesses);
    assert(state.halted && state.rip == KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET + 3);
    assert(state.registers[14] == SOURCE_MARK && !pending.pending && pending.accepted == 1);

    pending.pending = 1;
    assert(run_source(&fixture, &source, &state, 4, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 4 && result.interrupt_entries == 1 &&
           result.interrupt_returns == 1 && !result.mmio_accesses);
    assert(state.halted && state.rip == KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET + 5);
    assert(!pending.pending && pending.accepted == 2);
    uint64_t isr;
    assert(skr_machine_read_le(&fixture.machine, SKR_X64_LAPIC_BASE + IRQ_ISR, 4, &isr) ==
           SKR_MACHINE_OK);
    assert(!isr);
}

static void verify_privilege_transitions(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = {
        .registers = {
            [0] = USER_CODE_VA + USER_RESUME_OFFSET, [1] = 8, [2] = SUPERVISOR_DATA_VA + DATA_OFFSET,
            [4] = BOOT_STACK_VA + BOOT_FRAME_OFFSET, [7] = USER_DATA_VA + DATA_OFFSET,
            [8] = LAPIC_VA, [11] = UINT64_MAX, [12] = UINT64_MAX, [13] = UINT64_MAX
        },
        .rip = KERNEL_CODE_VA,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    uint8_t boot_before[PAGE_SIZE], user_before[PAGE_SIZE];
    memcpy(boot_before, fixture.boot_stack, sizeof boot_before);
    memcpy(user_before, fixture.user_stack, sizeof user_before);

    verify_user_entry_and_irq(&fixture, &state, mode);
    verify_user_data_and_return(&fixture, &state, mode);
    verify_denied_cli(&fixture, &state, mode);
    verify_supervisor_fetch_denied(&fixture, &state, mode);
    assert(!memcmp(boot_before, fixture.boot_stack, sizeof boot_before));
    assert(!memcmp(user_before, fixture.user_stack, sizeof user_before));
}

/* Linux copies an entry-stack pt_regs frame to the task stack before IRET.
 * Model that copy after a real CPL3 #PF entry; the runner still validates and
 * executes the actual IRET. No data-page permissions are relaxed. */
static void verify_relocated_page_fault_return(unsigned scenario, SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t address = SUPERVISOR_DATA_VA + DATA_OFFSET;
    const uint64_t user_rsp = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t fault_rip = USER_CODE_VA + USER_FAULT_OFFSET;
    const uint64_t relocated_rsp = BOOT_STACK_VA + BOOT_FRAME_OFFSET;
    const uint32_t error = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER;
    SkrX64SystemState state = {
        .registers = {[2] = address, [4] = user_rsp, [12] = UINT64_MAX},
        .rip = fault_rip, .rflags = USER_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = USER_CS, .ss = USER_SS, .segments_loaded = 1
    };
    verify_user_page_fault(&fixture, &state, address, error, mode);
    const uint64_t saved_frame = state.page_fault_return_rsp;
    assert(saved_frame == KERNEL_STACK_VA + PF_FRAME_OFFSET + 8);
    assert(saved_frame != relocated_rsp);
    for (unsigned slot = 0; slot < 5; ++slot)
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + slot * 8,
                read64(&fixture.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET + 8 + slot * 8));
    uint8_t original_stack[PAGE_SIZE];
    memcpy(original_stack, fixture.kernel_stack, sizeof original_stack);
    const uint64_t denied_leaf = read64(&fixture.machine, leaf_address(SUPERVISOR_DATA_VA));
    state.rip = KERNEL_CODE_VA; /* The fixture's IRETQ instruction. */
    state.registers[4] = relocated_rsp;

    if (scenario == 1) {
        /* A different-frame supervisor return is still inside the outer PF. */
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET, KERNEL_CODE_VA);
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + 8, KERNEL_CS);
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + 16,
                SKR_X64_INTERRUPT_RFLAGS_FIXED);
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + 24, saved_frame);
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + 32, KERNEL_SS);
    } else if (scenario == 2) {
        write64(&fixture.machine, BOOT_STACK_PA + BOOT_FRAME_OFFSET + 8, 3); /* Null CS. */
    } else if (scenario == 3) {
        write64(&fixture.machine, leaf_address(BOOT_STACK_VA), 0);
    }

    SkrX64RunResult result;
    if (scenario >= 2) {
        const uint64_t flags = state.rflags;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.interrupt_returns && !result.exception_entries);
        assert(state.page_fault_active && state.page_fault_return_rsp == saved_frame);
        assert(state.rip == KERNEL_CODE_VA && state.registers[4] == relocated_rsp);
        assert(state.cs == KERNEL_CS && !state.ss && state.rflags == flags);
    } else {
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && result.interrupt_returns == 1 && !result.exception_entries);
        if (scenario == 1) {
            assert(state.cs == KERNEL_CS && state.ss == KERNEL_SS);
            assert(state.rip == KERNEL_CODE_VA && state.registers[4] == saved_frame);
            assert(state.page_fault_active && state.page_fault_return_rsp == saved_frame);
        } else {
            assert(state.cs == USER_CS && state.ss == USER_SS);
            assert(state.rip == fault_rip && state.registers[4] == user_rsp);
            assert(state.rflags == (USER_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF));
            assert(!state.page_fault_active && !state.page_fault_return_rsp);
        }
    }
    assert(!memcmp(original_stack, fixture.kernel_stack, sizeof original_stack));
    assert(read64(&fixture.machine, leaf_address(SUPERVISOR_DATA_VA)) == denied_leaf);
    assert(state.registers[12] == UINT64_MAX);
    if (scenario == 0) {
        /* The same denied access must enter a fresh handler after the return. */
        verify_user_page_fault(&fixture, &state, address, error, mode);
        assert(state.page_fault_active && state.page_fault_return_rsp == saved_frame);
        assert(read64(&fixture.machine, leaf_address(SUPERVISOR_DATA_VA)) == denied_leaf);
        assert(state.registers[12] == UINT64_MAX);
    }
}

/* A scheduler may leave a supervisor fault context through a user SYSRETQ.
 * Execute a real #PF entry and a small guest epilogue that restores RCX, R11
 * and RSP from its frame. SYSRETQ itself does not read or consume that frame. */
static void verify_page_fault_sysret_return(unsigned scenario, SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t epilogue[] = {
        0x48, 0x8b, 0x4c, 0x24, 0x08, /* mov rcx,[rsp+8] */
        0x4c, 0x8b, 0x5c, 0x24, 0x18, /* mov r11,[rsp+24] */
        0x48, 0x8b, 0x64, 0x24, 0x20, /* mov rsp,[rsp+32] */
        0x48, 0x0f, 0x07              /* sysretq */
    };
    const unsigned epilogue_offset = PF_HANDLER_OFFSET + 4;
    assert(epilogue_offset + sizeof epilogue <= sizeof fixture.kernel);
    memcpy(fixture.kernel + epilogue_offset, epilogue, sizeof epilogue);
    /* SYSRETQ expects data then code descriptors in adjacent GDT slots. */
    const uint16_t sysret_cs = USER_SS_INDEX | 3, sysret_ss = USER_CS_INDEX | 3;
    write64(&fixture.machine, GDT_PA + USER_SS_INDEX, CODE_DESCRIPTOR | DESC_DPL3);
    write64(&fixture.machine, GDT_PA + USER_CS_INDEX, STACK_DESCRIPTOR | DESC_DPL3);
    const uint64_t address = SUPERVISOR_DATA_VA + DATA_OFFSET;
    const uint64_t user_rsp = USER_STACK_VA + USER_STACK_OFFSET;
    const uint64_t fault_rip = USER_CODE_VA + USER_FAULT_OFFSET;
    const uint64_t sysret_rip = KERNEL_CODE_VA + epilogue_offset + sizeof epilogue - 3;
    const uint32_t error = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER;
    SkrX64SystemState state = {
        .registers = {[2] = address, [4] = user_rsp, [12] = UINT64_MAX},
        .rip = fault_rip, .rflags = USER_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = sysret_cs, .ss = sysret_ss, .segments_loaded = 1,
        .syscall = {.sce = 1, .star = (uint64_t)(USER_CS_INDEX - 8) << 48}
    };
    verify_user_page_fault(&fixture, &state, address, error, mode);
    const uint64_t saved_frame = state.page_fault_return_rsp;
    uint8_t stack_before[PAGE_SIZE], user_before[PAGE_SIZE];
    memcpy(stack_before, fixture.kernel_stack, sizeof stack_before);
    memcpy(user_before, fixture.user_stack, sizeof user_before);
    const uint64_t denied_leaf = read64(&fixture.machine, leaf_address(SUPERVISOR_DATA_VA));
    SkrX64RunResult result;
    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && !result.syscall_returns && !result.exception_entries);
    assert(state.rip == sysret_rip && state.registers[4] == user_rsp);
    assert(state.registers[1] == fault_rip);
    assert(state.registers[11] == (USER_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(state.page_fault_active && state.page_fault_return_rsp == saved_frame);

    if (scenario == 1) state.registers[1] = UINT64_C(0x0000800000000123);
    else if (scenario == 2) state.syscall.sce = 0;
    else if (scenario == 3) state.syscall.star = UINT64_C(0xffff) << 48;
    else if (scenario == 4) state.gdtr_loaded = 0;
    const SkrX64SystemState before = state;
    if (scenario) {
        const SkrX64SyscallStatus expected[] = {
            SKR_X64_SYSCALL_OK, SKR_X64_SYSCALL_INVALID_TARGET,
            SKR_X64_SYSCALL_DISABLED, SKR_X64_SYSCALL_INVALID_SELECTORS,
            SKR_X64_SYSCALL_INVALID_SELECTORS
        };
        if (scenario == 4) {
            /* Exercise the runner's additional GDTR check after the MSR helper succeeds. */
            const SkrX64SystemConfig no_gdt = {
                .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS}, .lapic = &fixture.lapic
            };
            assert(skr_x64_run_system(&fixture.machine, &paging, &no_gdt, KERNEL_CODE_VA,
                                      PAGE_SIZE + sizeof user_code, &state, 1, mode,
                                      &result) == SKR_X64_RUN_SYSCALL_FAULT);
        } else {
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
        }
        assert(result.syscall_status == expected[scenario]);
        assert(!result.instructions && !result.syscall_returns && !result.exception_entries);
        assert(state.page_fault_active && state.page_fault_return_rsp == saved_frame);
        assert(state.rip == before.rip && state.cs == before.cs && state.ss == before.ss);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    } else {
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && result.syscall_returns == 1);
        assert(!result.exception_entries && !result.interrupt_returns);
        assert(state.rip == fault_rip && state.cs == sysret_cs && state.ss == sysret_ss);
        assert(state.registers[4] == user_rsp && state.rflags == USER_RFLAGS);
        assert(!state.page_fault_active && !state.page_fault_return_rsp);
    }
    assert(!memcmp(stack_before, fixture.kernel_stack, sizeof stack_before));
    assert(!memcmp(user_before, fixture.user_stack, sizeof user_before));
    assert(read64(&fixture.machine, leaf_address(SUPERVISOR_DATA_VA)) == denied_leaf);
    assert(state.registers[12] == UINT64_MAX);
    if (!scenario) {
        /* No page rights were relaxed: the next user access must enter #PF. */
        verify_user_page_fault(&fixture, &state, address, error, mode);
        assert(state.page_fault_active && state.page_fault_return_rsp == saved_frame);
        assert(read64(&fixture.machine, leaf_address(SUPERVISOR_DATA_VA)) == denied_leaf);
        assert(state.registers[12] == UINT64_MAX);
    }
}

int main(void) {
    verify_external_source_validation();
    verify_privilege_transitions(SKR_X64_RUN_REFERENCE);
    verify_user_return_stack_fault(SKR_X64_RUN_REFERENCE);
    verify_external_source_rollback(SKR_X64_RUN_REFERENCE);
    verify_external_source_halt(SKR_X64_RUN_REFERENCE);
    for (unsigned scenario = 0; scenario < 4; ++scenario)
        verify_relocated_page_fault_return(scenario, SKR_X64_RUN_REFERENCE);
    for (unsigned scenario = 0; scenario < 5; ++scenario)
        verify_page_fault_sysret_return(scenario, SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> CPL3, RSP0 IRQ, #PF and IRETQ: PASS");
    puts("AMD64 system -> USIR -> relocated outer IRET and preserved PF guards: PASS");
    puts("AMD64 system -> USIR -> user SYSRETQ clears PF guard only on success: PASS");
    puts("AMD64 system -> USIR -> transactional external IRQ and HLT wake: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_privilege_transitions(SKR_X64_RUN_NATIVE);
        verify_user_return_stack_fault(SKR_X64_RUN_NATIVE);
        verify_external_source_rollback(SKR_X64_RUN_NATIVE);
        verify_external_source_halt(SKR_X64_RUN_NATIVE);
        for (unsigned scenario = 0; scenario < 4; ++scenario)
            verify_relocated_page_fault_return(scenario, SKR_X64_RUN_NATIVE);
        for (unsigned scenario = 0; scenario < 5; ++scenario)
            verify_page_fault_sysret_return(scenario, SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> CPL3, RSP0 IRQ, #PF and IRETQ: PASS");
        puts("AMD64 system -> AArch64 -> relocated outer IRET and preserved PF guards: PASS");
        puts("AMD64 system -> AArch64 -> user SYSRETQ clears PF guard only on success: PASS");
        puts("AMD64 system -> AArch64 -> transactional external IRQ and HLT wake: PASS");
    }
    return 0;
}
