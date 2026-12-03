/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    STR_UNLOADED_OFFSET = 3,
    LTR_OFFSET = 6,
    STR_OFFSET = 9,
    RESUME_OFFSET = 21,
    AFTER_HLT_OFFSET = 31,
    HANDLER_OFFSET = 64,
    HANDLER_ISR_OFFSET = 67,
    HANDLER_IRET_OFFSET = 83,
    BOOT_CS = 8,
    BOOT_SS = 16,
    IRQ_CS = 24,
    TSS_SELECTOR = 32,
    TR_SELECTOR = TSS_SELECTOR | 3,
    GDT_LIMIT = TSS_SELECTOR + 15,
    TSS_LIMIT = 0x67,
    TSS_OFFSET = 0x180,
    TSS_RSP0_OFFSET = 4,
    TSS_IST1_OFFSET = 36,
    IST_INDEX = 1,
    OLD_STACK_OFFSET = 0xffb,
    IST_STACK_OFFSET = 0xfd3,
    FRAME_SIZE = 5 * 8,
    FRAME_OFFSET = (IST_STACK_OFFSET & ~15u) - FRAME_SIZE,
    IRQ_VECTOR = 0x51,
    IRQ_BIT = 1u << (IRQ_VECTOR % 32),
    IRQ_ISR = SKR_X64_LAPIC_ISR + (IRQ_VECTOR / 32) * SKR_X64_LAPIC_REGISTER_STRIDE,
    IDT_LIMIT = IRQ_VECTOR * 16 + 15
};

#define CODE_VA UINT64_C(0x0000306600000000)
#define GDT_VA0 (CODE_VA + PAGE_SIZE)
#define GDT_VA1 (CODE_VA + 2 * PAGE_SIZE)
#define GDTR_VA (CODE_VA + 3 * PAGE_SIZE)
#define IDT_VA (CODE_VA + 4 * PAGE_SIZE)
#define TSS_VA (CODE_VA + 5 * PAGE_SIZE)
#define OLD_STACK_VA (CODE_VA + 6 * PAGE_SIZE)
#define IST_STACK_VA (CODE_VA + 7 * PAGE_SIZE)
#define LAPIC_VA (CODE_VA + 8 * PAGE_SIZE)
#define GDT_BASE (GDT_VA1 - (TSS_SELECTOR + 8))
#define TSS_BASE (TSS_VA + TSS_OFFSET)

#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x210000000)
#define GDT_PA0 UINT64_C(0x330000000)
#define GDT_PA1 UINT64_C(0x420000000)
#define GDTR_PA UINT64_C(0x530000000)
#define IDT_PA UINT64_C(0x640000000)
#define TSS_PA UINT64_C(0x750000000)
#define OLD_STACK_PA UINT64_C(0x860000000)
#define IST_STACK_PA UINT64_C(0x970000000)
#define GDT_PA_BASE (GDT_PA0 + PAGE_SIZE - (TSS_SELECTOR + 8))
#define TSS_LOW_PA (GDT_PA0 + PAGE_SIZE - 8)
#define TSS_HIGH_PA GDT_PA1

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define TSS_BUSY (UINT64_C(1) << 41)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | \
                        UINT64_C(0x441))
#define HIGH_REGISTER UINT64_C(0x91fe2635bd8c0000)
#define RESUME_MARK UINT64_C(0xd91a6f42)

static const uint8_t guest_code[] = {
    0x0f, 0x01, 0x13,                    /* lgdt [rbx] */
    [STR_UNLOADED_OFFSET] = 0x0f, 0x00, 0xc9, /* str ecx */
    [LTR_OFFSET] = 0x0f, 0x00, 0xd8,     /* ltr ax */
    [STR_OFFSET] = 0x0f, 0x00, 0xca,     /* str edx */
    0x49, 0x0f, 0x00, 0xc9,             /* str r9 */
    0x66, 0x41, 0x0f, 0x00, 0xca,       /* str r10w */
    [RESUME_OFFSET] = 0x41, 0x8c, 0xd5,   /* mov r13d,ss */
    0x41, 0xbf, 0x42, 0x6f, 0x1a, 0xd9, /* mov r15d,RESUME_MARK */
    0xf4,                                /* hlt */
    [HANDLER_OFFSET] = 0x49, 0x8c, 0xd4,  /* mov r12,ss */
    [HANDLER_ISR_OFFSET] = 0x45, 0x8b, 0xb0, (uint8_t)IRQ_ISR, (uint8_t)(IRQ_ISR >> 8), 0, 0,
    0x41, 0x89, 0xb0, SKR_X64_LAPIC_EOI, 0, 0, 0, /* mov [r8+EOI],esi */
    0x8e, 0xd6,                         /* mov ss,si */
    [HANDLER_IRET_OFFSET] = 0x48, 0xcf   /* iretq */
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t code[sizeof guest_code];
    uint8_t gdt[2][PAGE_SIZE];
    uint8_t gdtr[PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
    uint8_t tss[PAGE_SIZE];
    uint8_t old_stack[PAGE_SIZE];
    uint8_t ist_stack[PAGE_SIZE];
} Fixture;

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

static uint64_t tss_descriptor_low(uint64_t base) {
    return TSS_LIMIT | ((base & UINT64_C(0xffffff)) << 16) |
           (UINT64_C(0x89) << 40) | ((base & UINT64_C(0xff000000)) << 32);
}

static void write_tss_descriptor(const SkrMachine *machine, uint64_t base, uint64_t flags) {
    write64(machine, TSS_LOW_PA, tss_descriptor_low(base) | flags);
    write64(machine, TSS_HIGH_PA, base >> 32);
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    memset(fixture->old_stack, 0x6a, sizeof fixture->old_stack);
    memset(fixture->ist_stack + FRAME_OFFSET - 1, 0xa5, FRAME_SIZE + 2);
    fixture->ist_stack[FRAME_OFFSET + FRAME_SIZE] = 0x5a;
    fixture->gdtr[0] = (uint8_t)GDT_LIMIT;
    fixture->gdtr[1] = (uint8_t)(GDT_LIMIT >> 8);
    for (unsigned byte = 0; byte < 8; ++byte)
        fixture->gdtr[2 + byte] = (uint8_t)(GDT_BASE >> (byte * 8));

    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {GDT_PA0, GDT_PA1, GDTR_PA, IDT_PA, TSS_PA, OLD_STACK_PA, IST_STACK_PA};
    uint8_t *buffers[] = {fixture->gdt[0], fixture->gdt[1], fixture->gdtr, fixture->idt,
                          fixture->tss, fixture->old_stack, fixture->ist_stack};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR, 4,
                                SKR_X64_LAPIC_SOFTWARE_ENABLE | UINT64_C(0xff)) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT);
    write64(machine, leaf_address(GDT_VA0), GDT_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(GDT_VA1), GDT_PA1 | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(GDTR_VA), GDTR_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(TSS_VA), TSS_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(OLD_STACK_VA), OLD_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(IST_STACK_VA), IST_STACK_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(LAPIC_VA), SKR_X64_LAPIC_BASE | PTE_PRESENT | PTE_WRITE | PTE_NX);

    write64(machine, GDT_PA_BASE + BOOT_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA_BASE + BOOT_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA_BASE + IRQ_CS, CODE_DESCRIPTOR);
    write_tss_descriptor(machine, TSS_BASE, 0);
    write64(machine, TSS_PA + TSS_OFFSET + TSS_RSP0_OFFSET, OLD_STACK_VA + OLD_STACK_OFFSET);
    write64(machine, TSS_PA + TSS_OFFSET + TSS_IST1_OFFSET, OLD_STACK_VA + 0xc23);

    const uint64_t gate = IDT_PA + IRQ_VECTOR * 16;
    const uint64_t handler = CODE_VA + HANDLER_OFFSET;
    uint64_t low = (handler & UINT64_C(0xffff)) | ((uint64_t)IRQ_CS << 16) |
                   ((uint64_t)IST_INDEX << 32) | (UINT64_C(0x8e) << 40) |
                   ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, gate, low);
    write64(machine, gate + 8, handler >> 32);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = BOOT_CS, .ss = BOOT_SS},
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, CODE_VA, sizeof guest_code,
                              state, budget, mode, result);
}

static void verify_frame(const Fixture *fixture) {
    const uint64_t expected[] = {
        CODE_VA + RESUME_OFFSET, BOOT_CS, INITIAL_RFLAGS, OLD_STACK_VA + OLD_STACK_OFFSET, BOOT_SS
    };
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read64(&fixture->machine, IST_STACK_PA + FRAME_OFFSET + slot * 8) == expected[slot]);
    assert(fixture->ist_stack[FRAME_OFFSET - 1] == 0xa5);
    assert(fixture->ist_stack[FRAME_OFFSET + FRAME_SIZE] == 0x5a);
    for (size_t byte = 0; byte < sizeof fixture->old_stack; ++byte)
        assert(fixture->old_stack[byte] == 0x6a);
}

static void verify_guest_task_register(Fixture *fixture, SkrX64SystemState *state,
                                       SkrX64RunMode mode) {
    SkrX64RunResult result;
    const uint64_t legacy_entries[] = {CODE_VA + LTR_OFFSET, CODE_VA + STR_OFFSET};
    for (size_t index = 0; index < sizeof legacy_entries / sizeof legacy_entries[0]; ++index) {
        assert(skr_x64_run_machine_paged(&fixture->machine, &paging, 0, CODE_VA, sizeof guest_code,
                                        legacy_entries[index], state->registers, 8, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == legacy_entries[index]);
    }

    assert(run(fixture, state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state->rip == CODE_VA + LTR_OFFSET);
    assert(state->gdtr_loaded && state->gdtr_base == GDT_BASE && state->gdtr_limit == GDT_LIMIT);
    assert(!state->tr.selector && !state->registers[1] && state->rflags == INITIAL_RFLAGS);

    /* LTR preflights both pages for the descriptor's read-modify-write. */
    const SkrMachine *machine = &fixture->machine;
    const uint64_t first_leaf = read64(machine, leaf_address(GDT_VA0));
    const uint64_t second_leaf = read64(machine, leaf_address(GDT_VA1));
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.exception_entries && !state->tr.selector);
    assert(state->rip == CODE_VA + LTR_OFFSET && state->cr2 == GDT_VA1);
    assert(result.interrupt_vector == SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == GDT_VA1);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    assert(read64(machine, TSS_LOW_PA) == tss_descriptor_low(TSS_BASE));
    assert(read64(machine, TSS_HIGH_PA) == TSS_BASE >> 32);
    assert(read64(machine, leaf_address(GDT_VA0)) == first_leaf);
    assert(read64(machine, leaf_address(GDT_VA1)) == second_leaf);

    write64(machine, leaf_address(GDT_VA1), second_leaf | PTE_WRITE);
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state->rip == CODE_VA + STR_OFFSET);
    assert(state->tr.selector == TR_SELECTOR && state->tr.base == TSS_BASE && state->tr.limit == TSS_LIMIT);
    assert(state->registers[0] == (HIGH_REGISTER | TR_SELECTOR) && state->rflags == INITIAL_RFLAGS);
    assert(read64(machine, TSS_LOW_PA) == (tss_descriptor_low(TSS_BASE) | TSS_BUSY));
    assert(read64(machine, TSS_HIGH_PA) == TSS_BASE >> 32);
    assert(read64(machine, leaf_address(GDT_VA0)) == (first_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(GDT_VA1)) == (second_leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state->rip = CODE_VA + LTR_OFFSET;
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && result.interrupt_status == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result.interrupt.linear_address == GDT_BASE + TSS_SELECTOR);
    assert(state->rip == CODE_VA + LTR_OFFSET && state->rflags == INITIAL_RFLAGS);
    assert(state->tr.selector == TR_SELECTOR && state->tr.base == TSS_BASE && state->tr.limit == TSS_LIMIT);
    assert(read64(machine, TSS_LOW_PA) == (tss_descriptor_low(TSS_BASE) | TSS_BUSY));
    assert(read64(machine, TSS_HIGH_PA) == TSS_BASE >> 32);

    state->rip = CODE_VA + STR_OFFSET;
    assert(run(fixture, state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state->rip == CODE_VA + RESUME_OFFSET);
    assert(state->registers[2] == TR_SELECTOR && state->registers[9] == TR_SELECTOR);
    assert(state->registers[10] == (HIGH_REGISTER | TR_SELECTOR));
    assert(state->rflags == INITIAL_RFLAGS);
}

static void verify_ist_interrupt(Fixture *fixture, SkrX64SystemState *state, SkrX64RunMode mode) {
    const SkrMachine *machine = &fixture->machine;
    const uint64_t old_top = OLD_STACK_VA + OLD_STACK_OFFSET;
    const uint64_t new_frame = IST_STACK_VA + FRAME_OFFSET;
    const uint64_t decoy_base = TSS_BASE + 0x200;
    /* Hidden TR keeps the original descriptor, while the IST pointer stays live in RAM. */
    write_tss_descriptor(machine, decoy_base, TSS_BUSY);
    write64(machine, TSS_PA + TSS_OFFSET + TSS_IST1_OFFSET, IST_STACK_VA + IST_STACK_OFFSET);
    const uint64_t tss_leaf = read64(machine, leaf_address(TSS_VA));
    const uint64_t ist_leaf = read64(machine, leaf_address(IST_STACK_VA));

    uint8_t before[FRAME_SIZE + 2], vector;
    memcpy(before, fixture->ist_stack + FRAME_OFFSET - 1, sizeof before);
    assert(skr_x64_lapic_raise(&fixture->lapic, IRQ_VECTOR));
    SkrX64RunResult result;
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.interrupt_entries);
    assert(result.interrupt_vector == IRQ_VECTOR && result.interrupt_status == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.interrupt.linear_address == new_frame && result.interrupt.mmu.linear_address == new_frame);
    assert(result.interrupt.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    assert(state->rip == CODE_VA + RESUME_OFFSET && state->registers[4] == old_top);
    assert(state->cs == BOOT_CS && state->ss == BOOT_SS && state->rflags == INITIAL_RFLAGS);
    assert(skr_x64_lapic_peek(&fixture->lapic, &vector) && vector == IRQ_VECTOR);
    assert(!memcmp(before, fixture->ist_stack + FRAME_OFFSET - 1, sizeof before));
    assert(read64(machine, leaf_address(TSS_VA)) == tss_leaf);
    assert(read64(machine, leaf_address(IST_STACK_VA)) == ist_leaf);

    write64(machine, leaf_address(IST_STACK_VA), ist_leaf | PTE_WRITE);
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_entries == 1 && result.interrupt_vector == IRQ_VECTOR);
    assert(state->rip == CODE_VA + HANDLER_ISR_OFFSET && state->cs == IRQ_CS && state->ss == BOOT_SS);
    assert(state->registers[12] == BOOT_SS && state->registers[4] == new_frame);
    assert(state->rflags == (INITIAL_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF));
    assert(state->tr.selector == TR_SELECTOR && state->tr.base == TSS_BASE && state->tr.limit == TSS_LIMIT);
    assert(read64(machine, leaf_address(TSS_VA)) == (tss_leaf | PTE_ACCESSED));
    assert(read64(machine, leaf_address(IST_STACK_VA)) == (ist_leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(OLD_STACK_VA)) == (OLD_STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX));
    verify_frame(fixture);

    assert(run(fixture, state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && result.mmio_accesses == 2 && state->registers[14] == IRQ_BIT);
    assert(state->rip == CODE_VA + HANDLER_IRET_OFFSET && state->cs == IRQ_CS && !state->ss);
    assert(state->interrupt_shadow == 1 && !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
    assert(run(fixture, state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1 && !result.interrupt_entries);
    assert(state->rip == CODE_VA + RESUME_OFFSET && state->cs == BOOT_CS && state->ss == BOOT_SS);
    assert(state->rflags == INITIAL_RFLAGS && state->registers[4] == old_top && !state->interrupt_shadow);
    uint64_t isr;
    assert(skr_machine_read_le(machine, SKR_X64_LAPIC_BASE + IRQ_ISR, 4, &isr) == SKR_MACHINE_OK);
    assert(!isr && !skr_x64_lapic_peek(&fixture->lapic, &vector));
    assert(read64(machine, TSS_LOW_PA) == (tss_descriptor_low(decoy_base) | TSS_BUSY));
    verify_frame(fixture);

    assert(run(fixture, state, 4, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 3 && state->halted && state->rip == CODE_VA + AFTER_HLT_OFFSET);
    assert(state->registers[13] == BOOT_SS && state->registers[15] == RESUME_MARK);
    assert(state->tr.selector == TR_SELECTOR && state->tr.base == TSS_BASE && state->tr.limit == TSS_LIMIT);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_tss(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = {
        .registers = {
            [0] = HIGH_REGISTER | TR_SELECTOR, [1] = UINT64_MAX, [2] = UINT64_MAX,
            [3] = GDTR_VA, [4] = OLD_STACK_VA + OLD_STACK_OFFSET, [8] = LAPIC_VA,
            [9] = UINT64_MAX, [10] = HIGH_REGISTER | UINT64_C(0xe6b5), [12] = UINT64_MAX,
            [13] = UINT64_MAX
        },
        .rip = CODE_VA,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    verify_guest_task_register(&fixture, &state, mode);
    verify_ist_interrupt(&fixture, &state, mode);
}

static void verify_null_lldt(SkrX64RunMode mode) {
    const uint64_t selectors[] = {0, 3, 4, TSS_SELECTOR, 0};
    for (unsigned i = 0; i < sizeof selectors / sizeof selectors[0]; ++i) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint8_t bytes[] = {0x41, 0x0f, 0x00, 0xd6}; /* lldt r14w */
        memcpy(fixture.code, bytes, sizeof bytes);
        const unsigned user = i == 4;
        if (user) {
            for (unsigned level = 0; level < 3; ++level) {
                const uint64_t address = TABLE_PA + level * PAGE_SIZE +
                                         index_offset(CODE_VA, 39 - 9 * level);
                write64(&fixture.machine, address, read64(&fixture.machine, address) | PTE_USER);
            }
            write64(&fixture.machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
        }
        SkrX64SystemState state = {
            .registers = {[14] = HIGH_REGISTER | selectors[i]},
            .rip = CODE_VA, .rflags = INITIAL_RFLAGS,
            .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
            .gdtr_loaded = user, .gdtr_base = GDT_BASE, .gdtr_limit = GDT_LIMIT,
            .cs = user ? 0x23 : BOOT_CS, .ss = user ? 0x1b : BOOT_SS, .segments_loaded = 1
        };
        SkrX64RunResult result;
        const SkrX64RunStatus expected = user ? SKR_X64_RUN_PRIVILEGE_FAULT :
            i < 2 ? SKR_X64_RUN_BUDGET_EXHAUSTED : SKR_X64_RUN_UNSUPPORTED_GUEST;
        SkrX64RunStatus observed = run(&fixture, &state, 1, mode, &result);
        if (observed != expected)
            fprintf(stderr, "null LLDT case %u: status %d, expected %d\n", i, observed, expected);
        assert(observed == expected);
        assert(result.instructions == (unsigned)(i < 2));
        assert(state.rip == CODE_VA + (i < 2 ? sizeof bytes : 0));
        assert(state.rflags == INITIAL_RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(state.registers[14] == (HIGH_REGISTER | selectors[i]) && state.tr.selector == 0);
    }
}

static void verify_inactive_debug_registers(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t bytes[] = {
        0x41, 0x0f, 0x23, 0xc6, /* mov dr0,r14 */
        0x41, 0x0f, 0x21, 0xc7, /* mov r15,dr0 */
        0x0f, 0x21, 0xe0,       /* mov rax,dr4 (aliases dr6) */
        0x0f, 0x23, 0xfe,       /* mov dr7,rsi */
        0x0f, 0x21, 0xe9,       /* mov rcx,dr5 (aliases dr7) */
        0x0f, 0x23, 0xfa        /* mov dr7,rdx (active config rejected) */
    };
    memcpy(fixture.code, bytes, sizeof bytes);
    SkrX64SystemState state = {
        .registers = {[2] = 0x401, [6] = 0x700, [14] = CODE_VA + 7},
        .rip = CODE_VA, .rflags = INITIAL_RFLAGS, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.debug.address[0] == CODE_VA + 7);
    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.registers[15] == CODE_VA + 7 && state.registers[0] == UINT64_C(0xffff0ff0));
    assert(state.registers[1] == 0x700 && state.debug.control == 0x300);
    assert(state.rip == CODE_VA + sizeof bytes - 3);
    const SkrX64DebugState before = state.debug;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(result.instructions == 0 && state.rip == CODE_VA + sizeof bytes - 3);
    assert(!memcmp(&state.debug, &before, sizeof before));
    assert(state.rflags == INITIAL_RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
}

int main(void) {
    verify_tss(SKR_X64_RUN_REFERENCE);
    verify_null_lldt(SKR_X64_RUN_REFERENCE);
    verify_inactive_debug_registers(SKR_X64_RUN_REFERENCE);
    puts("AMD64 inactive virtual debug registers: PASS");
    puts("AMD64 null LLDT and privilege checks: PASS");
    puts("AMD64 system -> USIR -> guest LTR/STR, LAPIC IST and IRETQ: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_tss(SKR_X64_RUN_NATIVE);
        verify_null_lldt(SKR_X64_RUN_NATIVE);
        verify_inactive_debug_registers(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest LTR/STR, LAPIC IST and IRETQ: PASS");
    }
    return 0;
}
