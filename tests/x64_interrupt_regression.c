/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_interrupt.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TABLES UINT64_C(0x100000)
#define IDT_LOW_PA UINT64_C(0x120003000)
#define IDT_HIGH_PA UINT64_C(0x120005000)
#define STACK_LOW_PA UINT64_C(0x120012000)
#define STACK_HIGH_PA UINT64_C(0x12000f000)
#define GDT_PA UINT64_C(0x120019000)
#define GATE UINT64_C(0x400ff8)
#define GDT UINT64_C(0x410000)
#define STACK_LOW UINT64_C(0x404000)
#define STACK_HIGH UINT64_C(0x405000)
#define ORIGINAL_RSP (STACK_HIGH + 0x17)
#define FRAME (STACK_HIGH - 24)
#define PAGE_FAULT_FRAME (STACK_HIGH - 32)
#define ORIGINAL_RIP UINT64_C(0x407654)
#define HANDLER UINT64_C(0xffff800000001234)

enum {
    VECTOR = 0x51,
    PAGE_SIZE = 4096,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    HANDLER_CS = 24,
    HANDLER_SS = 32,
    PRESENT = 1,
    WRITE = 2,
    ACCESSED = 32,
    DIRTY = 64,
    CF = 1u << 0,
    TF = 1u << 8,
    DF = 1u << 10,
    NT = 1u << 14,
    RF = 1u << 16,
    AC = 1u << 18
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64MmuConfig paging;
    SkrX64InterruptConfig config;
    uint8_t tables[4][PAGE_SIZE];
    uint8_t idt_low[PAGE_SIZE], idt_high[PAGE_SIZE];
    uint8_t stack_low[PAGE_SIZE], stack_high[PAGE_SIZE];
    uint8_t gdt[PAGE_SIZE];
} Fixture;

static void put(uint8_t *bytes, uint64_t value, unsigned size) {
    for (unsigned i = 0; i < size; ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
}

static uint64_t qword(const uint8_t *bytes) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

static uint8_t *pte(Fixture *fixture, uint64_t linear) {
    return &fixture->tables[3][((linear >> 12) & 511) * 8];
}

static void set_gate(Fixture *fixture, uint64_t address, uint16_t cs,
                     uint8_t attributes, uint8_t ist) {
    uint8_t gate[16] = {0};
    put(gate, address & 0xffff, 2);
    put(gate + 2, cs, 2);
    gate[4] = ist;
    gate[5] = attributes;
    put(gate + 6, (address >> 16) & 0xffff, 2);
    put(gate + 8, address >> 32, 4);
    memcpy(fixture->idt_low + PAGE_SIZE - 8, gate, 8);
    memcpy(fixture->idt_high, gate + 8, 8);
}

static void init(Fixture *fixture, unsigned table_permissions) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->paging = (SkrX64MmuConfig){
        .cr3 = TABLES, .physical_address_bits = 48, .write_protect = 1
    };
    fixture->config = (SkrX64InterruptConfig){
        .idtr_base = GATE - VECTOR * 16, .limit = VECTOR * 16 + 15,
        .cs = KERNEL_CS, .ss = KERNEL_SS
    };
    assert(skr_machine_map_ram(&fixture->machine, TABLES, (uint8_t *)&fixture->tables,
                               sizeof fixture->tables, table_permissions) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, IDT_LOW_PA, fixture->idt_low,
                               PAGE_SIZE, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, IDT_HIGH_PA, fixture->idt_high,
                               PAGE_SIZE, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    const unsigned ram_permissions = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    assert(skr_machine_map_ram(&fixture->machine, STACK_LOW_PA, fixture->stack_low,
                               PAGE_SIZE, ram_permissions) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, STACK_HIGH_PA, fixture->stack_high,
                               PAGE_SIZE, ram_permissions) == SKR_MACHINE_OK);
    put(fixture->tables[0], (TABLES + PAGE_SIZE) | PRESENT | WRITE, 8);
    put(fixture->tables[1], (TABLES + 2 * PAGE_SIZE) | PRESENT | WRITE, 8);
    put(fixture->tables[2] + 16, (TABLES + 3 * PAGE_SIZE) | PRESENT | WRITE, 8);
    put(pte(fixture, GATE), IDT_LOW_PA | PRESENT, 8);
    put(pte(fixture, GATE + 8), IDT_HIGH_PA | PRESENT, 8);
    put(pte(fixture, STACK_LOW), STACK_LOW_PA | PRESENT | WRITE, 8);
    put(pte(fixture, STACK_HIGH), STACK_HIGH_PA | PRESENT | WRITE, 8);
    set_gate(fixture, HANDLER, fixture->config.cs, 0x8e, 0);
    memset(fixture->stack_low, 0x5a, PAGE_SIZE);
    memset(fixture->stack_high, 0x5a, PAGE_SIZE);
}

static void install_gdt(Fixture *fixture, unsigned permissions, unsigned page_bits) {
    fixture->config.gdtr_base = GDT;
    fixture->config.gdtr_limit = 23;
    fixture->config.gdtr_loaded = 1;
    assert(skr_machine_map_ram(&fixture->machine, GDT_PA, fixture->gdt,
                               PAGE_SIZE, permissions) == SKR_MACHINE_OK);
    put(pte(fixture, GDT), GDT_PA | PRESENT | page_bits, 8);
    put(fixture->gdt + 8, UINT64_C(0x00af9a000000ffff), 8);
    put(fixture->gdt + 16, UINT64_C(0x00cf92000000ffff), 8);
}

static SkrX64InterruptState initial(void) {
    return (SkrX64InterruptState){
        .rip = ORIGINAL_RIP, .rsp = ORIGINAL_RSP,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                  CF | TF | DF | NT | RF | AC,
        .cs = KERNEL_CS, .ss = KERNEL_SS
    };
}

static void equal_state(SkrX64InterruptState actual, SkrX64InterruptState expected) {
    assert(actual.rip == expected.rip && actual.rsp == expected.rsp &&
           actual.rflags == expected.rflags && actual.cs == expected.cs && actual.ss == expected.ss);
}

static SkrX64InterruptStatus enter(Fixture *fixture, SkrX64InterruptState *state,
                                    SkrX64InterruptResult *result) {
    return skr_x64_interrupt_enter(&fixture->machine, &fixture->paging, &fixture->config,
                                    VECTOR, state, result);
}

static SkrX64InterruptStatus iretq(Fixture *fixture, SkrX64InterruptState *state,
                                    SkrX64InterruptResult *result) {
    return skr_x64_interrupt_iretq(&fixture->machine, &fixture->paging, &fixture->config,
                                    state, result);
}

static SkrX64InterruptStatus enter_page_fault(Fixture *fixture, uint32_t code,
                                               SkrX64InterruptState *state,
                                               SkrX64InterruptResult *result) {
    return skr_x64_interrupt_enter_page_fault(&fixture->machine, &fixture->paging,
                                               &fixture->config, code, state, result);
}

static void select_page_fault_gate(Fixture *fixture) {
    fixture->config.idtr_base = GATE - SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR * 16;
    fixture->config.limit = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR * 16 + 15;
}

static void check_unwritten(Fixture *fixture) {
    assert(!(fixture->tables[0][0] & ACCESSED));
    assert(!(fixture->tables[1][0] & ACCESSED));
    assert(!(fixture->tables[2][16] & ACCESSED));
    assert(!(*pte(fixture, GATE) & ACCESSED));
    assert(!(*pte(fixture, GATE + 8) & ACCESSED));
    assert(!(*pte(fixture, STACK_LOW) & (ACCESSED | DIRTY)));
    assert(!(*pte(fixture, STACK_HIGH) & (ACCESSED | DIRTY)));
    assert(!(*pte(fixture, GDT) & (ACCESSED | DIRTY)));
    for (unsigned i = 0; i < PAGE_SIZE; ++i) {
        assert(fixture->stack_low[i] == 0x5a);
        assert(fixture->stack_high[i] == 0x5a);
    }
}

static void check_roundtrip(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    /* A hardware interrupt ignores the DPL in its gate. */
    set_gate(&fixture, HANDLER, fixture.config.cs, 0xee, 0);
    const SkrX64InterruptState before = initial();
    SkrX64InterruptState state = before;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(state.rip == HANDLER && state.rsp == FRAME);
    assert(state.cs == KERNEL_CS && state.ss == KERNEL_SS);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | CF | DF | AC));
    assert(qword(fixture.stack_low + PAGE_SIZE - 24) == before.rip);
    assert(qword(fixture.stack_low + PAGE_SIZE - 16) == fixture.config.cs);
    assert(qword(fixture.stack_low + PAGE_SIZE - 8) == before.rflags);
    assert(qword(fixture.stack_high) == before.rsp);
    assert(qword(fixture.stack_high + 8) == fixture.config.ss);
    assert(fixture.stack_low[PAGE_SIZE - 25] == 0x5a && fixture.stack_high[16] == 0x5a);
    assert((*pte(&fixture, GATE) & (ACCESSED | DIRTY)) == ACCESSED);
    assert((*pte(&fixture, GATE + 8) & (ACCESSED | DIRTY)) == ACCESSED);
    assert((*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
    assert((*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));

    /* IRETQ pops selectors from the low 16 bits of their stack slots. */
    fixture.stack_low[PAGE_SIZE - 14] = 0xf1;
    fixture.stack_high[15] = 0xb7;
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    equal_state(state, before);
}

static void check_bad_gates(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;
    --fixture.config.limit;
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_IDT_LIMIT);
    assert(result.linear_address == GATE);
    ++fixture.config.limit;

    const uint8_t bad_attributes[] = {0x0e, 0x8f, 0x9e, 0x86};
    for (size_t i = 0; i < sizeof bad_attributes; ++i) {
        set_gate(&fixture, HANDLER, fixture.config.cs, bad_attributes[i], 0);
        assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_GATE);
        assert(result.linear_address == GATE);
    }
    set_gate(&fixture, HANDLER, fixture.config.cs, 0x8e, 1);
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_GATE);
    set_gate(&fixture, HANDLER, fixture.config.cs + 8, 0x8e, 0);
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_GATE);
    set_gate(&fixture, UINT64_C(0x800000000000), fixture.config.cs, 0x8e, 0);
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(result.linear_address == UINT64_C(0x800000000000));
    set_gate(&fixture, HANDLER, fixture.config.cs, 0x8e, 0);
    fixture.idt_high[4] = 1;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_GATE);
    fixture.idt_high[4] = 0;
    fixture.config.idtr_base = UINT64_MAX - 8;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_GATE);
    equal_state(state, initial());
    check_unwritten(&fixture);
}

static void check_faults_and_pending(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) ==
           SKR_MACHINE_OK);
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR,
                                4, 0x1ff) == SKR_MACHINE_OK);
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_NOT_PENDING);
    equal_state(state, initial());
    check_unwritten(&fixture);

    assert(skr_x64_lapic_raise(&lapic, VECTOR));
    put(pte(&fixture, GATE + 8), 0, 8);
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == GATE + 8 && result.mmu.page_fault_error == 0);
    put(pte(&fixture, GATE + 8), IDT_HIGH_PA | PRESENT, 8);

    put(pte(&fixture, STACK_HIGH), STACK_HIGH_PA | PRESENT, 8);
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == STACK_HIGH && result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    put(pte(&fixture, STACK_HIGH), SKR_X64_LAPIC_BASE | PRESENT | WRITE, 8);
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_MACHINE_FAULT);
    assert(result.linear_address == STACK_HIGH && result.machine_status == SKR_MACHINE_NOT_RAM);
    assert(result.mmu_status == SKR_X64_MMU_OK && result.mmu.physical_address == SKR_X64_LAPIC_BASE);
    check_unwritten(&fixture);
    assert(fixture.gdt[13] == 0x9a);
    equal_state(state, initial());
    uint8_t pending = 0;
    assert(skr_x64_lapic_peek(&lapic, &pending) && pending == VECTOR);

    put(pte(&fixture, STACK_HIGH), STACK_HIGH_PA | PRESENT | WRITE, 8);
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_OK);
    assert(fixture.gdt[13] == 0x9b);
    assert(!skr_x64_lapic_peek(&lapic, &pending));
    uint64_t isr;
    assert(skr_machine_read_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_ISR + 0x20,
                               4, &isr) == SKR_MACHINE_OK);
    assert(isr == (UINT32_C(1) << (VECTOR % 32)));
}

static void check_iret_failures(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ);
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_MACHINE_FAULT);
    assert(result.mmu_status == SKR_X64_MMU_AD_UPDATE_FAILED);
    assert(result.mmu.table_address == TABLES && result.machine_status == SKR_MACHINE_PERMISSION);
    check_unwritten(&fixture);

    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    state.rsp = UINT64_C(0xffff800000000003);
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_FRAME);
    check_unwritten(&fixture);
    state = initial();
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    const SkrX64InterruptState handler = state;
    put(pte(&fixture, STACK_LOW), STACK_LOW_PA | PRESENT | WRITE, 8);
    put(pte(&fixture, STACK_HIGH), 0, 8);
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == STACK_HIGH && result.mmu.page_fault_error == 0);
    assert(!(*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)));
    put(pte(&fixture, STACK_HIGH), STACK_HIGH_PA | PRESENT | WRITE, 8);

    uint8_t *const flags = fixture.stack_low + PAGE_SIZE - 8;
    put(flags, SKR_X64_INTERRUPT_RFLAGS_FIXED | (UINT64_C(1) << 63), 8);
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.linear_address == FRAME + 16);
    put(flags, CF, 8);
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_FRAME);
    fixture.config.rflags_mask = handler.rflags;
    put(flags, handler.rflags | TF, 8);
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.linear_address == FRAME + 16);
    fixture.config.rflags_mask = 0;
    put(flags, initial().rflags, 8);
    put(fixture.stack_high + 8, fixture.config.ss + 4, 8);
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.linear_address == FRAME + 32);
    put(fixture.stack_high + 8, fixture.config.ss, 8);
    put(fixture.stack_high, UINT64_C(0x800000000000), 8);
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.linear_address == UINT64_C(0x800000000000));
    equal_state(state, handler);
    put(fixture.stack_high, ORIGINAL_RSP, 8);
    state.rflags |= NT;
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_FRAME);
    state.rflags &= ~(uint64_t)NT;
    assert(!(*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)));
    assert(!(*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)));
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    equal_state(state, initial());
    assert((*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)) == ACCESSED);
    assert((*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)) == ACCESSED);
}

static void check_paging_alias(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    const uint64_t linear = UINT64_C(0x406000);
    const uint64_t physical = TABLES + 3 * PAGE_SIZE;
    uint8_t *const frame = pte(&fixture, linear);
    put(frame, physical | PRESENT | WRITE, 8);
    put(frame + 8, fixture.config.cs, 8);
    put(frame + 16, SKR_X64_INTERRUPT_RFLAGS_FIXED, 8);
    put(frame + 24, ORIGINAL_RSP, 8);
    put(frame + 32, fixture.config.ss, 8);
    SkrX64InterruptState state = {.rip = HANDLER, .rsp = linear + 48,
                                   .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED};
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(state.rip == (physical | PRESENT | WRITE | ACCESSED));
    assert(qword(frame) == state.rip);
}

static void check_page_fault_roundtrip(void) {
    Fixture fixture;
    SkrX64InterruptState before = initial();
    before.rflags &= ~(SKR_X64_INTERRUPT_RFLAGS_IF | SKR_X64_INTERRUPT_RFLAGS_RF);
    const uint32_t codes[] = {0, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE};
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; ++i) {
        init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
        install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
        select_page_fault_gate(&fixture);
        SkrX64InterruptState state = before;
        assert(enter_page_fault(&fixture, codes[i], &state, NULL) == SKR_X64_INTERRUPT_OK);
        assert(state.rip == HANDLER && state.rsp == PAGE_FAULT_FRAME);
        assert(fixture.gdt[13] == 0x9b && fixture.gdt[21] == 0x92);
        assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | CF | DF | AC));
        assert(qword(fixture.stack_low + PAGE_SIZE - 32) == codes[i]);
        assert(qword(fixture.stack_low + PAGE_SIZE - 24) == before.rip);
        assert(qword(fixture.stack_low + PAGE_SIZE - 16) == fixture.config.cs);
        assert(qword(fixture.stack_low + PAGE_SIZE - 8) ==
               (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(qword(fixture.stack_high) == before.rsp);
        assert(qword(fixture.stack_high + 8) == fixture.config.ss);
        assert(fixture.stack_low[PAGE_SIZE - 33] == 0x5a && fixture.stack_high[16] == 0x5a);
        assert((*pte(&fixture, GATE) & (ACCESSED | DIRTY)) == ACCESSED);
        assert((*pte(&fixture, GATE + 8) & (ACCESSED | DIRTY)) == ACCESSED);
        assert((*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
        assert((*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));

        const SkrX64InterruptState handler = state;
        assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_FRAME);
        equal_state(state, handler);
        state.rsp += 8;
        assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        assert(state.rflags & SKR_X64_INTERRUPT_RFLAGS_RF);
        state.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        equal_state(state, before);
    }
}

static void check_page_fault_entry_failure(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    select_page_fault_gate(&fixture);
    SkrX64InterruptState state = initial();
    state.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
    const SkrX64InterruptState before = state;
    SkrX64InterruptResult result;

    fixture.config.rflags_mask = SKR_X64_INTERRUPT_RFLAGS_MASK & ~SKR_X64_INTERRUPT_RFLAGS_RF;
    assert(enter_page_fault(&fixture, 0, &state, &result) == SKR_X64_INTERRUPT_INVALID_ARGUMENT);
    fixture.config.rflags_mask = 0;
    assert(enter_page_fault(&fixture, SKR_X64_MMU_PF_USER, &state, &result) ==
           SKR_X64_INTERRUPT_INVALID_ARGUMENT);
    assert(enter_page_fault(&fixture, UINT32_C(1) << 31, &state, &result) ==
           SKR_X64_INTERRUPT_INVALID_ARGUMENT);

    put(pte(&fixture, STACK_HIGH), 0, 8);
    assert(enter_page_fault(&fixture, SKR_X64_MMU_PF_INSTRUCTION, &state, &result) ==
           SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == STACK_HIGH && result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    assert(result.mmu.page_fault_error == SKR_X64_MMU_PF_WRITE);
    equal_state(state, before);
    check_unwritten(&fixture);
}

static void check_code_descriptors(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;

    fixture.config.gdtr_limit = 14;
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_GDT_LIMIT);
    assert(result.linear_address == GDT + 8);
    fixture.config.gdtr_limit = 15;  /* Entry does not reload SS. */
    const uint8_t invalid_access[] = {0x1a, 0xba, 0x92, 0x8a, 0x9e};
    for (size_t i = 0; i < sizeof invalid_access; ++i) {
        fixture.gdt[13] = invalid_access[i];
        assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
        assert(result.linear_address == GDT + 8 && fixture.gdt[13] == invalid_access[i]);
    }
    fixture.gdt[13] = 0x9a;
    fixture.gdt[14] = 0x8f;  /* Missing L. */
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    fixture.gdt[14] = 0xef;  /* L and D are both set. */
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    fixture.gdt[14] = 0xaf;
    fixture.config.cs |= 4;  /* LDT selector. */
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_ARGUMENT);
    fixture.config.cs &= (uint16_t)~4u;
    equal_state(state, initial());
    check_unwritten(&fixture);

    fixture.gdt[13] = 0x98;  /* Execute-only 64-bit code is valid. */
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(fixture.gdt[13] == 0x99 && fixture.gdt[21] == 0x92);
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
}

static void check_descriptor_write_protect(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, 0);
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == GDT + 13 && result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    assert(fixture.gdt[13] == 0x9a);
    equal_state(state, initial());
    check_unwritten(&fixture);

    fixture.gdt[13] |= 1;
    fixture.gdt[21] |= 1;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    equal_state(state, initial());
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == ACCESSED);

    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, 0);
    fixture.paging.write_protect = 0;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(fixture.gdt[13] == 0x9b);
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));

    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ, WRITE);
    state = initial();
    assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_MACHINE_FAULT);
    assert(result.linear_address == GDT + 13 && result.machine_status == SKR_MACHINE_PERMISSION);
    assert(fixture.gdt[13] == 0x9a);
    equal_state(state, initial());
    check_unwritten(&fixture);
}

static void check_return_descriptors(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    const SkrX64InterruptState handler = state;
    *pte(&fixture, STACK_LOW) &= (uint8_t)~(ACCESSED | DIRTY);
    *pte(&fixture, STACK_HIGH) &= (uint8_t)~(ACCESSED | DIRTY);
    *pte(&fixture, GDT) &= (uint8_t)~(ACCESSED | DIRTY);
    fixture.gdt[13] &= (uint8_t)~1u;

    const uint8_t invalid_access[] = {0x90, 0x12, 0xb2, 0x9a, 0x82};
    for (size_t i = 0; i < sizeof invalid_access; ++i) {
        fixture.gdt[21] = invalid_access[i];
        assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
        assert(result.linear_address == GDT + 16);
        assert(fixture.gdt[13] == 0x9a && fixture.gdt[21] == invalid_access[i]);
        equal_state(state, handler);
    }
    fixture.gdt[21] = 0x92;
    fixture.config.gdtr_limit = 22;
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_GDT_LIMIT);
    assert(result.linear_address == GDT + 16);
    fixture.config.gdtr_limit = 23;
    fixture.gdt[22] |= 0x20;
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    fixture.gdt[22] &= (uint8_t)~0x20u;
    assert(!(*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)));
    assert(!(*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)));
    assert(!(*pte(&fixture, GDT) & (ACCESSED | DIRTY)) && fixture.gdt[13] == 0x9a);
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    equal_state(state, initial());
    assert(fixture.gdt[13] == 0x9b && fixture.gdt[21] == 0x93);

    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    fixture.config.ss = 0;
    fixture.config.gdtr_limit = 15;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(qword(fixture.stack_high + 8) == 0);
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    SkrX64InterruptState expected = initial();
    expected.ss = 0;
    equal_state(state, expected);
}

static void check_split_descriptor(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, 0);
    uint8_t upper[PAGE_SIZE] = {0};
    const uint64_t upper_pa = GDT_PA + 2 * PAGE_SIZE;
    assert(skr_machine_map_ram(&fixture.machine, upper_pa, upper, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    put(pte(&fixture, GDT + PAGE_SIZE), upper_pa | PRESENT | WRITE, 8);
    fixture.config.gdtr_base = GDT + PAGE_SIZE - 12;
    memcpy(fixture.gdt + PAGE_SIZE - 4, fixture.gdt + 8, 4);
    memcpy(upper, fixture.gdt + 12, 4);
    SkrX64InterruptState state = initial();
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(upper[1] == 0x9b);
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == ACCESSED);
    assert((*pte(&fixture, GDT + PAGE_SIZE) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
}

static void check_descriptor_stack_alias(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    fixture.config.gdtr_base = GDT + PAGE_SIZE - 32;
    fixture.config.gdtr_limit = 15;
    fixture.config.gdtr_loaded = 1;
    put(pte(&fixture, GDT), STACK_LOW_PA | PRESENT | WRITE, 8);
    uint8_t *const saved_rip = fixture.stack_low + PAGE_SIZE - 24;
    put(saved_rip, UINT64_C(0x00af9a000000ffff), 8);

    SkrX64InterruptState state = initial();
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(state.rip == HANDLER && state.rsp == FRAME);
    /* The access byte aliases byte 5 of the newly saved RIP. */
    assert(qword(saved_rip) == (ORIGINAL_RIP | (UINT64_C(1) << 40)));
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
}

static SkrX64InterruptStatus load_ss(Fixture *fixture, uint16_t selector,
                                      SkrX64InterruptResult *result) {
    return skr_x64_interrupt_load_ss(&fixture->machine, &fixture->paging, &fixture->config,
                                      selector, result);
}

static SkrX64InterruptStatus load_cs(Fixture *fixture, uint16_t selector,
                                      SkrX64InterruptResult *result) {
    return skr_x64_interrupt_load_cs(&fixture->machine, &fixture->paging, &fixture->config,
                                      selector, result);
}

static void check_segment_loads(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    SkrX64InterruptResult result;
    assert(load_ss(&fixture, 0, NULL) == SKR_X64_INTERRUPT_OK);
    assert(load_ss(&fixture, KERNEL_SS, NULL) == SKR_X64_INTERRUPT_INVALID_ARGUMENT);
    assert(load_cs(&fixture, KERNEL_CS, NULL) == SKR_X64_INTERRUPT_INVALID_ARGUMENT);

    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, 0);
    assert(load_ss(&fixture, 3, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(load_ss(&fixture, KERNEL_SS | 4, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(load_cs(&fixture, 0, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(load_cs(&fixture, KERNEL_CS | 3, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(load_ss(&fixture, KERNEL_CS, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result.linear_address == GDT + KERNEL_CS);
    assert(load_cs(&fixture, KERNEL_SS, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result.linear_address == GDT + KERNEL_SS);
    assert(load_ss(&fixture, HANDLER_SS, &result) == SKR_X64_INTERRUPT_GDT_LIMIT);
    assert(result.linear_address == GDT + HANDLER_SS);

    assert(load_ss(&fixture, KERNEL_SS, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == GDT + KERNEL_SS + 5);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    assert(load_cs(&fixture, KERNEL_CS, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == GDT + KERNEL_CS + 5);
    check_unwritten(&fixture);
    assert(fixture.gdt[KERNEL_CS + 5] == 0x9a && fixture.gdt[KERNEL_SS + 5] == 0x92);

    fixture.gdt[KERNEL_SS + 5] |= 1;
    assert(load_ss(&fixture, KERNEL_SS, NULL) == SKR_X64_INTERRUPT_OK);
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == ACCESSED);
    put(pte(&fixture, GDT), GDT_PA | PRESENT | WRITE, 8);
    assert(load_cs(&fixture, KERNEL_CS, NULL) == SKR_X64_INTERRUPT_OK);
    assert(fixture.gdt[KERNEL_CS + 5] == 0x9b);
    assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
}

static void check_same_ring_selector_changes(void) {
    for (unsigned page_fault = 0; page_fault < 2; ++page_fault) {
        Fixture fixture;
        init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
        install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
        fixture.config.gdtr_limit = HANDLER_SS + 7;
        put(fixture.gdt + HANDLER_CS, UINT64_C(0x00af9a000000ffff), 8);
        put(fixture.gdt + HANDLER_SS, UINT64_C(0x00cf92000000ffff), 8);

        set_gate(&fixture, HANDLER, HANDLER_CS | 4, 0x8e, 0);
        SkrX64InterruptState before = initial();
        before.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        /* Config carries the input selectors, even when output slots contain stale values. */
        before.cs = 0xbabe;
        before.ss = 0xfeed;
        SkrX64InterruptState state = before;
        SkrX64InterruptResult result;
        assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_GATE);
        assert(result.linear_address == GATE);
        equal_state(state, before);
        check_unwritten(&fixture);

        set_gate(&fixture, HANDLER, HANDLER_CS | 3, 0x8e, 0);
        if (page_fault) {
            select_page_fault_gate(&fixture);
            assert(enter_page_fault(&fixture, 0, &state, NULL) == SKR_X64_INTERRUPT_OK);
            assert(state.rsp == PAGE_FAULT_FRAME);
            state.rsp += 8;
        } else {
            assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        }
        assert(state.rip == HANDLER && state.rsp == FRAME);
        assert(state.cs == HANDLER_CS && state.ss == KERNEL_SS);
        assert(qword(fixture.stack_low + PAGE_SIZE - 16) == KERNEL_CS);
        assert(qword(fixture.stack_high + 8) == KERNEL_SS);
        assert(fixture.gdt[HANDLER_CS + 5] == 0x9b);
        assert(fixture.gdt[KERNEL_CS + 5] == 0x9a && fixture.gdt[KERNEL_SS + 5] == 0x92);

        assert(load_ss(&fixture, HANDLER_SS, NULL) == SKR_X64_INTERRUPT_OK);
        fixture.config.cs = HANDLER_CS;
        fixture.config.ss = HANDLER_SS;
        state.ss = HANDLER_SS;
        const SkrX64InterruptState handler = state;
        put(fixture.stack_low + PAGE_SIZE - 16, KERNEL_CS | 3, 8);
        assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
        assert(result.linear_address == FRAME + 8);
        equal_state(state, handler);
        assert(fixture.gdt[KERNEL_CS + 5] == 0x9a);

        put(fixture.stack_low + PAGE_SIZE - 16, KERNEL_CS, 8);
        if (page_fault) put(fixture.stack_high + 8, 0, 8);
        assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        before.cs = KERNEL_CS;
        before.ss = page_fault ? 0 : KERNEL_SS;
        if (page_fault) before.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
        equal_state(state, before);
        assert(fixture.gdt[KERNEL_CS + 5] == 0x9b);
        assert(fixture.gdt[KERNEL_SS + 5] == (page_fault ? 0x92 : 0x93));
    }
}

int main(void) {
    check_roundtrip();
    check_bad_gates();
    check_faults_and_pending();
    check_iret_failures();
    check_paging_alias();
    check_page_fault_roundtrip();
    check_page_fault_entry_failure();
    check_code_descriptors();
    check_descriptor_write_protect();
    check_return_descriptors();
    check_split_descriptor();
    check_descriptor_stack_alias();
    check_segment_loads();
    check_same_ring_selector_changes();
    puts("AMD64 IDT interrupt entry, atomic LAPIC acceptance and IRETQ: PASS");
    puts("AMD64 #PF error frame, saved RF and atomic entry: PASS");
    puts("AMD64 guest GDT descriptors, Accessed bit and rollback: PASS");
    puts("AMD64 same-ring segment loads, IRQ/#PF and IRETQ selectors: PASS");
    return 0;
}
