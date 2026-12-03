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
#define TSS_PA UINT64_C(0x120022000)
#define TSS_HIGH_PA UINT64_C(0x120027000)
#define IST_STACK_LOW_PA UINT64_C(0x120029000)
#define IST_STACK_HIGH_PA UINT64_C(0x12002b000)
#define GATE UINT64_C(0x400ff8)
#define GDT UINT64_C(0x410000)
#define TSS UINT64_C(0x414000)
#define IST_STACK_LOW UINT64_C(0x408000)
#define IST_STACK_HIGH UINT64_C(0x409000)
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
    USER_CS = HANDLER_CS | 3,
    USER_SS = HANDLER_SS | 3,
    TSS_SELECTOR = 40,
    RSP0_OFFSET = 4,
    IST1_OFFSET = 36,
    IST7_OFFSET = 84,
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
    uint8_t tss[PAGE_SIZE], tss_high[PAGE_SIZE];
    uint8_t ist_low[PAGE_SIZE], ist_high[PAGE_SIZE];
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

static void set_tss_descriptor(uint8_t bytes[16], uint64_t base, uint32_t limit,
                               uint8_t access, uint8_t flags) {
    memset(bytes, 0, 16);
    put(bytes, limit, 2);
    put(bytes + 2, base, 3);
    bytes[5] = access;
    bytes[6] = flags | (uint8_t)(limit >> 16);
    bytes[7] = (uint8_t)(base >> 24);
    put(bytes + 8, base >> 32, 4);
}

static SkrX64InterruptStatus load_tr(Fixture *fixture, uint16_t selector,
                                      SkrX64InterruptResult *result) {
    return skr_x64_interrupt_load_tr(&fixture->machine, &fixture->paging, &fixture->config,
                                      selector, &fixture->config.tr, result);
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

static SkrX64InterruptStatus enter_divide_error(Fixture *fixture, SkrX64InterruptState *state,
                                                 SkrX64InterruptResult *result) {
    return skr_x64_interrupt_enter_divide_error(&fixture->machine, &fixture->paging,
                                                 &fixture->config, state, result);
}

static void select_divide_error_gate(Fixture *fixture) {
    fixture->config.idtr_base = GATE;
    fixture->config.limit = 15;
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

    const uint8_t bad_attributes[] = {0x0e, 0x0f, 0x9e, 0x9f, 0x86};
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
    set_gate(&fixture, HANDLER, fixture.config.cs, 0x8f, 0);
    fixture.idt_high[4] = 1;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_GATE);
    fixture.idt_high[4] = 0;
    fixture.config.idtr_base = UINT64_MAX - 8;
    assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_GATE);
    equal_state(state, initial());
    check_unwritten(&fixture);
}

static void check_faults_and_pending(uint8_t gate_attributes) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    set_gate(&fixture, HANDLER, fixture.config.cs, gate_attributes, 0);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) ==
           SKR_MACHINE_OK);
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR,
                                4, 0x1ff) == SKR_MACHINE_OK);
    const SkrX64InterruptState before = initial();
    SkrX64InterruptState state = before;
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
    fixture.gdt[13] = 0x92;  /* A data segment cannot receive an interrupt. */
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result.linear_address == GDT + KERNEL_CS && fixture.gdt[13] == 0x92);
    check_unwritten(&fixture);
    equal_state(state, before);
    assert(skr_x64_lapic_peek(&lapic, &pending) && pending == VECTOR);

    fixture.gdt[13] = 0x9a;
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_OK);
    const uint64_t live_if = gate_attributes == 0x8f ? SKR_X64_INTERRUPT_RFLAGS_IF : 0;
    assert(state.rip == HANDLER && state.rsp == FRAME);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | CF | DF | AC | live_if));
    assert(qword(fixture.stack_low + PAGE_SIZE - 8) == before.rflags);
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

static void check_page_fault_roundtrip(uint8_t gate_attributes) {
    Fixture fixture;
    const uint32_t codes[] = {0, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE};
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; ++i) {
        init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
        install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
        select_page_fault_gate(&fixture);
        set_gate(&fixture, HANDLER, fixture.config.cs, gate_attributes, 0);
        SkrX64InterruptState before = initial();
        before.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        if (i != 0) before.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
        SkrX64InterruptState state = before;
        assert(enter_page_fault(&fixture, codes[i], &state, NULL) == SKR_X64_INTERRUPT_OK);
        assert(state.rip == HANDLER && state.rsp == PAGE_FAULT_FRAME);
        assert(fixture.gdt[13] == 0x9b && fixture.gdt[21] == 0x92);
        const uint64_t live_if = gate_attributes == 0x8f
            ? before.rflags & SKR_X64_INTERRUPT_RFLAGS_IF : 0;
        assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | CF | DF | AC | live_if));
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
    assert(result.linear_address == GDT + KERNEL_CS && result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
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
    assert(result.linear_address == GDT + KERNEL_CS && result.machine_status == SKR_MACHINE_PERMISSION);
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
    const uint64_t upper_pa = GDT_PA + 2 * PAGE_SIZE;
    const unsigned ram_permissions = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    for (size_t first = 4; first <= 6; first += 2) {
        Fixture fixture;
        uint8_t upper[PAGE_SIZE] = {0};
        const uint64_t address = GDT + PAGE_SIZE - first;
        /* Accessed is in the writable page in both layouts. */
        const uint64_t lower_flags = first == 4 ? PRESENT : PRESENT | WRITE;
        const uint64_t upper_flags = first == 4 ? PRESENT | WRITE : PRESENT;
        init(&fixture, ram_permissions);
        install_gdt(&fixture, ram_permissions, 0);
        assert(skr_machine_map_ram(&fixture.machine, upper_pa, upper, PAGE_SIZE,
                                   ram_permissions) == SKR_MACHINE_OK);
        put(pte(&fixture, GDT), GDT_PA | lower_flags, 8);
        put(pte(&fixture, GDT + PAGE_SIZE), upper_pa | upper_flags, 8);
        fixture.config.gdtr_base = address - KERNEL_CS;
        uint8_t bytes[8];
        uint8_t *lower = fixture.gdt + PAGE_SIZE - first;
        memcpy(bytes, fixture.gdt + KERNEL_CS, sizeof bytes);
        memcpy(lower, bytes, first);
        memcpy(upper, bytes + first, sizeof bytes - first);
        uint8_t *accessed = first == 4 ? upper + 1 : lower + 5;

        SkrX64InterruptState state = initial();
        SkrX64InterruptResult result;
        assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
        const uint64_t fault_address = first == 4 ? address : GDT + PAGE_SIZE;
        assert(result.linear_address == fault_address && result.mmu.linear_address == fault_address);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
        equal_state(state, initial());
        check_unwritten(&fixture);
        assert(!(*pte(&fixture, GDT + PAGE_SIZE) & (ACCESSED | DIRTY)));
        assert(memcmp(lower, bytes, first) == 0);
        assert(memcmp(upper, bytes + first, sizeof bytes - first) == 0);

        *accessed |= 1;
        assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == ACCESSED);
        assert((*pte(&fixture, GDT + PAGE_SIZE) & (ACCESSED | DIRTY)) == ACCESSED);

        *accessed &= (uint8_t)~1u;
        put(pte(&fixture, GDT), GDT_PA | PRESENT | WRITE, 8);
        put(pte(&fixture, GDT + PAGE_SIZE), upper_pa | PRESENT | WRITE, 8);
        state = initial();
        assert(enter(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        bytes[5] |= 1;
        assert(memcmp(lower, bytes, first) == 0);
        assert(memcmp(upper, bytes + first, sizeof bytes - first) == 0);
        assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
        assert((*pte(&fixture, GDT + PAGE_SIZE) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
    }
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
    assert(result.linear_address == GDT + KERNEL_SS);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    assert(load_cs(&fixture, KERNEL_CS, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == GDT + KERNEL_CS);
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
        put(fixture.stack_low + PAGE_SIZE - 16, KERNEL_CS | 2, 8);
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

static void check_tss_descriptor(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    SkrX64InterruptResult result;
    assert(load_tr(&fixture, TSS_SELECTOR, NULL) == SKR_X64_INTERRUPT_INVALID_ARGUMENT);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    uint8_t *const descriptor = fixture.gdt + TSS_SELECTOR;
    const uint64_t base = UINT64_C(0xffff800012345678);
    set_tss_descriptor(descriptor, base, 0x12345, 0xe9, 0x80);
    fixture.config.gdtr_limit = TSS_SELECTOR + 14;
    assert(load_tr(&fixture, TSS_SELECTOR, &result) == SKR_X64_INTERRUPT_GDT_LIMIT);
    assert(result.linear_address == GDT + TSS_SELECTOR);
    ++fixture.config.gdtr_limit;
    assert(load_tr(&fixture, 3, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(load_tr(&fixture, TSS_SELECTOR | 4, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);

    const uint8_t invalid_access[] = {0x09, 0x89 | 2, 0x99, 0x81};
    for (size_t i = 0; i < sizeof invalid_access; ++i) {
        descriptor[5] = invalid_access[i];
        assert(load_tr(&fixture, TSS_SELECTOR, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
        assert(result.linear_address == GDT + TSS_SELECTOR && descriptor[5] == invalid_access[i]);
    }
    descriptor[5] = 0xe9;
    descriptor[13] = 1;
    assert(load_tr(&fixture, TSS_SELECTOR, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    set_tss_descriptor(descriptor, UINT64_C(0x0000800012345678), 0x12345, 0xe9, 0x80);
    assert(load_tr(&fixture, TSS_SELECTOR, NULL) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(!fixture.config.tr.selector && !fixture.config.tr.base && !fixture.config.tr.limit);
    check_unwritten(&fixture);

    set_tss_descriptor(descriptor, base, 0x12345, 0xe9, 0x80);
    assert(load_tr(&fixture, TSS_SELECTOR | 3, NULL) == SKR_X64_INTERRUPT_OK);
    assert(fixture.config.tr.selector == (TSS_SELECTOR | 3));
    assert(fixture.config.tr.base == base && fixture.config.tr.limit == 0x12345fff);
    assert(descriptor[5] == 0xeb);
    assert(load_tr(&fixture, TSS_SELECTOR, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result.linear_address == GDT + TSS_SELECTOR);
    assert(fixture.config.tr.selector == (TSS_SELECTOR | 3) && fixture.config.tr.base == base);
}

static void check_split_tss_write(void) {
    const unsigned splits[] = {4, 8};
    for (size_t i = 0; i < sizeof splits / sizeof splits[0]; ++i) {
        Fixture fixture;
        init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
        install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
        uint8_t upper[PAGE_SIZE] = {0};
        const uint64_t upper_pa = GDT_PA + 2 * PAGE_SIZE;
        assert(skr_machine_map_ram(&fixture.machine, upper_pa, upper, PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        put(pte(&fixture, GDT + PAGE_SIZE), upper_pa | PRESENT, 8);
        const unsigned split = splits[i];
        fixture.config.gdtr_base = GDT + PAGE_SIZE - split - TSS_SELECTOR;
        fixture.config.gdtr_limit = TSS_SELECTOR + 15;
        uint8_t descriptor[16];
        set_tss_descriptor(descriptor, TSS, 103, 0x89, 0);
        uint8_t *const lower = fixture.gdt + PAGE_SIZE - split;
        memcpy(lower, descriptor, split);
        memcpy(upper, descriptor + split, 16 - split);

        SkrX64InterruptResult result;
        assert(load_tr(&fixture, TSS_SELECTOR, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
        assert(result.linear_address == GDT + PAGE_SIZE);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
        assert(!fixture.config.tr.selector);
        assert(!(*pte(&fixture, GDT + PAGE_SIZE) & (ACCESSED | DIRTY)));
        check_unwritten(&fixture);
        assert(memcmp(lower, descriptor, split) == 0);
        assert(memcmp(upper, descriptor + split, 16 - split) == 0);

        put(pte(&fixture, GDT + PAGE_SIZE), upper_pa | PRESENT | WRITE, 8);
        assert(load_tr(&fixture, TSS_SELECTOR, NULL) == SKR_X64_INTERRUPT_OK);
        assert(fixture.config.tr.base == TSS && fixture.config.tr.limit == 103);
        descriptor[5] |= 2;
        assert(memcmp(lower, descriptor, split) == 0);
        assert(memcmp(upper, descriptor + split, 16 - split) == 0);
        assert((*pte(&fixture, GDT) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
        assert((*pte(&fixture, GDT + PAGE_SIZE) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
    }
}

static void install_ist_storage(Fixture *fixture) {
    const unsigned ram_permissions = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    assert(skr_machine_map_ram(&fixture->machine, TSS_PA, fixture->tss,
                               PAGE_SIZE, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, TSS_HIGH_PA, fixture->tss_high,
                               PAGE_SIZE, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, IST_STACK_LOW_PA, fixture->ist_low,
                               PAGE_SIZE, ram_permissions) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, IST_STACK_HIGH_PA, fixture->ist_high,
                               PAGE_SIZE, ram_permissions) == SKR_MACHINE_OK);
    put(pte(fixture, TSS), TSS_PA | PRESENT, 8);
    put(pte(fixture, TSS + PAGE_SIZE), TSS_HIGH_PA | PRESENT, 8);
    put(pte(fixture, IST_STACK_LOW), IST_STACK_LOW_PA | PRESENT | WRITE, 8);
    put(pte(fixture, IST_STACK_HIGH), IST_STACK_HIGH_PA | PRESENT | WRITE, 8);
    memset(fixture->ist_low, 0x42, PAGE_SIZE);
    memset(fixture->ist_high, 0x42, PAGE_SIZE);
}

static void check_ist_stack_switch_and_rollback(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    install_ist_storage(&fixture);
    fixture.config.gdtr_limit = TSS_SELECTOR + 15;
    const uint64_t base = TSS + PAGE_SIZE - 4 - IST1_OFFSET;
    set_tss_descriptor(fixture.gdt + TSS_SELECTOR, base, 103, 0x89, 0);
    assert(load_tr(&fixture, TSS_SELECTOR | 1, NULL) == SKR_X64_INTERRUPT_OK);

    /* A cached TR still selects its original TSS after the backing GDT edit. */
    set_tss_descriptor(fixture.gdt + TSS_SELECTOR, TSS, 0, 0x8b, 0);
    fixture.tables[0][0] &= (uint8_t)~ACCESSED;
    fixture.tables[1][0] &= (uint8_t)~ACCESSED;
    fixture.tables[2][16] &= (uint8_t)~ACCESSED;
    *pte(&fixture, GDT) &= (uint8_t)~(ACCESSED | DIRTY);
    uint8_t bytes[8];
    put(bytes, IST_STACK_HIGH + 0x17, sizeof bytes);
    memcpy(fixture.tss + PAGE_SIZE - 4, bytes, 4);
    memcpy(fixture.tss_high, bytes + 4, 4);
    set_gate(&fixture, HANDLER, fixture.config.cs, 0x8e, 1);

    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR,
                                4, 0x1ff) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_raise(&lapic, VECTOR));
    SkrX64InterruptState state = initial();
    SkrX64InterruptResult result;

    fixture.config.tr.limit = IST1_OFFSET + 6;
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_TSS_LIMIT);
    assert(result.linear_address == base + IST1_OFFSET);
    fixture.config.tr.limit = 103;
    put(pte(&fixture, TSS + PAGE_SIZE), 0, 8);
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == TSS + PAGE_SIZE && result.mmu.page_fault_error == 0);
    put(pte(&fixture, TSS + PAGE_SIZE), TSS_HIGH_PA | PRESENT, 8);
    put(pte(&fixture, IST_STACK_HIGH), IST_STACK_HIGH_PA | PRESENT, 8);
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == IST_STACK_HIGH);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    equal_state(state, initial());
    check_unwritten(&fixture);
    assert(fixture.gdt[KERNEL_CS + 5] == 0x9a);
    assert(!(*pte(&fixture, TSS) & (ACCESSED | DIRTY)));
    assert(!(*pte(&fixture, TSS + PAGE_SIZE) & (ACCESSED | DIRTY)));
    assert(!(*pte(&fixture, IST_STACK_LOW) & (ACCESSED | DIRTY)));
    for (size_t i = 0; i < PAGE_SIZE; ++i)
        assert(fixture.ist_low[i] == 0x42 && fixture.ist_high[i] == 0x42);
    uint8_t pending = 0;
    assert(skr_x64_lapic_peek(&lapic, &pending) && pending == VECTOR);

    put(pte(&fixture, IST_STACK_HIGH), IST_STACK_HIGH_PA | PRESENT | WRITE, 8);
    assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                            &lapic, VECTOR, &state, &result) ==
           SKR_X64_INTERRUPT_OK);
    assert(!skr_x64_lapic_peek(&lapic, &pending));
    assert(state.rip == HANDLER && state.rsp == IST_STACK_HIGH - 24 && state.ss == KERNEL_SS);
    assert(qword(fixture.ist_low + PAGE_SIZE - 24) == ORIGINAL_RIP);
    assert(qword(fixture.ist_high) == ORIGINAL_RSP && qword(fixture.ist_high + 8) == KERNEL_SS);
    assert(!(*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)));
    assert(!(*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)));
    assert((*pte(&fixture, TSS) & (ACCESSED | DIRTY)) == ACCESSED);
    assert((*pte(&fixture, TSS + PAGE_SIZE) & (ACCESSED | DIRTY)) == ACCESSED);
    assert((*pte(&fixture, IST_STACK_LOW) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
    assert((*pte(&fixture, IST_STACK_HIGH) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    equal_state(state, initial());
}

static void check_page_fault_with_ist7(void) {
    Fixture fixture;
    init(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    install_gdt(&fixture, SKR_MACHINE_READ | SKR_MACHINE_WRITE, WRITE);
    install_ist_storage(&fixture);
    fixture.config.gdtr_limit = TSS_SELECTOR + 15;
    set_tss_descriptor(fixture.gdt + TSS_SELECTOR, TSS, IST7_OFFSET + 7, 0x89, 0);
    assert(load_tr(&fixture, TSS_SELECTOR, NULL) == SKR_X64_INTERRUPT_OK);
    select_page_fault_gate(&fixture);
    set_gate(&fixture, HANDLER, fixture.config.cs, 0x8e, 7);

    SkrX64InterruptState before = initial();
    before.rsp = UINT64_C(0x0000800000000003);
    before.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
    SkrX64InterruptState state = before;
    SkrX64InterruptResult result;
    put(fixture.tss + IST7_OFFSET, before.rsp, 8);
    assert(enter_page_fault(&fixture, 0, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.linear_address == before.rsp);
    equal_state(state, before);
    assert(!(*pte(&fixture, TSS) & (ACCESSED | DIRTY)));
    put(fixture.tss + IST7_OFFSET, IST_STACK_HIGH + 0x17, 8);
    const uint32_t code = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE;
    assert(enter_page_fault(&fixture, code, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(state.rsp == IST_STACK_HIGH - 32 && state.ss == KERNEL_SS);
    assert(qword(fixture.ist_low + PAGE_SIZE - 32) == code);
    assert(qword(fixture.ist_low + PAGE_SIZE - 8) == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(qword(fixture.ist_high) == before.rsp && qword(fixture.ist_high + 8) == KERNEL_SS);
    state.rsp += 8;
    assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.linear_address == before.rsp);
    put(fixture.ist_high, ORIGINAL_RSP, 8);
    assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    equal_state(state, initial());
}

static void check_user_interrupt_roundtrip(void) {
    const unsigned ram_permissions = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    for (unsigned page_fault = 0; page_fault < 2; ++page_fault) {
        Fixture fixture;
        init(&fixture, ram_permissions);
        install_gdt(&fixture, ram_permissions, WRITE);
        install_ist_storage(&fixture);
        fixture.config.gdtr_limit = TSS_SELECTOR + 15;
        put(fixture.gdt + HANDLER_CS, UINT64_C(0x00affa000000ffff), 8);
        put(fixture.gdt + HANDLER_SS, UINT64_C(0x00cff2000000ffff), 8);
        const uint64_t base = page_fault ? TSS : TSS + PAGE_SIZE - 4 - RSP0_OFFSET;
        set_tss_descriptor(fixture.gdt + TSS_SELECTOR, base, 103, 0x89, 0);
        assert(load_tr(&fixture, TSS_SELECTOR, NULL) == SKR_X64_INTERRUPT_OK);
        fixture.tables[0][0] &= (uint8_t)~ACCESSED;
        fixture.tables[1][0] &= (uint8_t)~ACCESSED;
        fixture.tables[2][16] &= (uint8_t)~ACCESSED;
        *pte(&fixture, GDT) &= (uint8_t)~(ACCESSED | DIRTY);

        fixture.config.cs = USER_CS;
        fixture.config.ss = USER_SS;
        SkrX64InterruptState before = initial();
        before.cs = USER_CS;
        before.ss = USER_SS;
        before.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        SkrX64InterruptState state = before;
        SkrX64InterruptResult result;
        set_gate(&fixture, HANDLER, KERNEL_CS | 3, 0x8e, page_fault ? 7 : 0);
        if (page_fault) {
            /* IST7 takes precedence over the zero RSP0 in this TSS. */
            put(fixture.tss + IST7_OFFSET, IST_STACK_HIGH + 0x17, 8);
            select_page_fault_gate(&fixture);
            const uint32_t code = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE |
                                  SKR_X64_MMU_PF_USER;
            assert(enter_page_fault(&fixture, code, &state, NULL) == SKR_X64_INTERRUPT_OK);
            assert(state.rsp == IST_STACK_HIGH - 32);
            assert(qword(fixture.ist_low + PAGE_SIZE - 32) == code);
            state.rsp += 8;
            before.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
        } else {
            /* RSP0 spans two supervisor pages backed by separate RAM regions. */
            uint8_t bytes[8];
            put(bytes, IST_STACK_HIGH + 0x17, sizeof bytes);
            memcpy(fixture.tss + PAGE_SIZE - 4, bytes, 4);
            memcpy(fixture.tss_high, bytes + 4, 4);
            fixture.config.tr.limit = RSP0_OFFSET + 6;
            assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_TSS_LIMIT);
            assert(result.linear_address == base + RSP0_OFFSET);
            fixture.config.tr.limit = 103;
            put(pte(&fixture, TSS + PAGE_SIZE), 0, 8);
            assert(enter(&fixture, &state, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
            assert(result.linear_address == TSS + PAGE_SIZE && result.mmu.page_fault_error == 0);
            put(pte(&fixture, TSS + PAGE_SIZE), TSS_HIGH_PA | PRESENT, 8);

            SkrX64Lapic lapic = {0};
            assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
            assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR,
                                        4, 0x1ff) == SKR_MACHINE_OK);
            assert(skr_x64_lapic_raise(&lapic, VECTOR));
            put(pte(&fixture, IST_STACK_HIGH), IST_STACK_HIGH_PA | PRESENT, 8);
            assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                                    &lapic, VECTOR, &state, &result) ==
                   SKR_X64_INTERRUPT_PAGE_FAULT);
            assert(result.linear_address == IST_STACK_HIGH);
            assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
            equal_state(state, before);
            check_unwritten(&fixture);
            assert(fixture.gdt[KERNEL_CS + 5] == 0x9a);
            assert(!(*pte(&fixture, TSS) & (ACCESSED | DIRTY)));
            assert(!(*pte(&fixture, TSS + PAGE_SIZE) & (ACCESSED | DIRTY)));
            assert(!(*pte(&fixture, IST_STACK_LOW) & (ACCESSED | DIRTY)));
            for (size_t i = 0; i < PAGE_SIZE; ++i)
                assert(fixture.ist_low[i] == 0x42 && fixture.ist_high[i] == 0x42);
            uint8_t pending = 0;
            assert(skr_x64_lapic_peek(&lapic, &pending) && pending == VECTOR);
            put(pte(&fixture, IST_STACK_HIGH), IST_STACK_HIGH_PA | PRESENT | WRITE, 8);
            assert(skr_x64_interrupt_enter_pending(&fixture.machine, &fixture.paging, &fixture.config,
                                                    &lapic, VECTOR, &state, NULL) ==
                   SKR_X64_INTERRUPT_OK);
            assert(!skr_x64_lapic_peek(&lapic, &pending));
            assert((*pte(&fixture, TSS + PAGE_SIZE) & (ACCESSED | DIRTY)) == ACCESSED);
        }

        assert(state.rip == HANDLER && state.rsp == IST_STACK_HIGH - 24);
        assert(state.cs == KERNEL_CS && state.ss == 0 && state.rflags ==
               (before.rflags & ~(SKR_X64_INTERRUPT_RFLAGS_IF | TF | NT | RF)));
        assert(qword(fixture.ist_low + PAGE_SIZE - 24) == before.rip);
        assert(qword(fixture.ist_low + PAGE_SIZE - 16) == USER_CS);
        assert(qword(fixture.ist_low + PAGE_SIZE - 8) == before.rflags);
        assert(qword(fixture.ist_high) == before.rsp && qword(fixture.ist_high + 8) == USER_SS);
        assert(!(*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)));
        assert(!(*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)));
        assert((*pte(&fixture, TSS) & (ACCESSED | DIRTY)) == ACCESSED);
        const SkrX64InterruptState handler = state;
        assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_INVALID_ARGUMENT);
        equal_state(state, handler);

        fixture.config.cs = state.cs;
        fixture.config.ss = state.ss;
        put(fixture.ist_high + 8, 0, 8);
        assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_FRAME);
        assert(result.linear_address == handler.rsp + 32);
        equal_state(state, handler);
        put(fixture.ist_high + 8, USER_SS, 8);
        fixture.gdt[HANDLER_SS + 5] = 0x92;
        *pte(&fixture, GDT) &= (uint8_t)~(ACCESSED | DIRTY);
        *pte(&fixture, IST_STACK_LOW) &= (uint8_t)~(ACCESSED | DIRTY);
        *pte(&fixture, IST_STACK_HIGH) &= (uint8_t)~(ACCESSED | DIRTY);
        assert(iretq(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
        assert(result.linear_address == GDT + HANDLER_SS);
        assert(fixture.gdt[HANDLER_CS + 5] == 0xfa);
        assert(!(*pte(&fixture, GDT) & (ACCESSED | DIRTY)));
        assert(!(*pte(&fixture, IST_STACK_LOW) & (ACCESSED | DIRTY)));
        assert(!(*pte(&fixture, IST_STACK_HIGH) & (ACCESSED | DIRTY)));
        equal_state(state, handler);

        fixture.gdt[HANDLER_SS + 5] = 0xf2;
        assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        equal_state(state, before);
        assert(fixture.gdt[HANDLER_CS + 5] == 0xfb && fixture.gdt[HANDLER_SS + 5] == 0xf3);
    }
}

static void check_divide_error_roundtrip(void) {
    const unsigned ram_permissions = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    for (unsigned user = 0; user <= 1; ++user) {
        Fixture fixture;
        init(&fixture, ram_permissions);
        install_gdt(&fixture, ram_permissions, WRITE);
        select_divide_error_gate(&fixture);
        SkrX64InterruptState before = initial();
        before.rflags &= ~SKR_X64_INTERRUPT_RFLAGS_RF;
        if (user) {
            install_ist_storage(&fixture);
            fixture.config.gdtr_limit = TSS_SELECTOR + 15;
            put(fixture.gdt + HANDLER_CS, UINT64_C(0x00affa000000ffff), 8);
            put(fixture.gdt + HANDLER_SS, UINT64_C(0x00cff2000000ffff), 8);
            fixture.config.tr = (SkrX64TaskRegister){.base = TSS, .limit = 103, .selector = TSS_SELECTOR};
            put(fixture.tss + RSP0_OFFSET, IST_STACK_HIGH + 0x17, 8);
            fixture.config.cs = before.cs = USER_CS;
            fixture.config.ss = before.ss = USER_SS;
        }
        set_gate(&fixture, HANDLER, KERNEL_CS, user ? 0x8f : 0x8e, 0);

        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR,
                                    4, 0x1ff) == SKR_MACHINE_OK);
        assert(skr_x64_lapic_raise(&lapic, VECTOR));
        SkrX64InterruptState state = before;
        assert(enter_divide_error(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);

        const uint64_t frame_high = user ? IST_STACK_HIGH : STACK_HIGH;
        const uint8_t *low = user ? fixture.ist_low : fixture.stack_low;
        const uint8_t *high = user ? fixture.ist_high : fixture.stack_high;
        const uint8_t sentinel = user ? 0x42 : 0x5a;
        uint64_t cleared = TF | NT | RF;
        if (!user) cleared |= SKR_X64_INTERRUPT_RFLAGS_IF;
        assert(state.rip == HANDLER && state.rsp == frame_high - 24);
        assert(state.cs == KERNEL_CS && state.ss == (user ? 0 : KERNEL_SS));
        assert(state.rflags == (before.rflags & ~cleared));
        assert(qword(low + PAGE_SIZE - 24) == before.rip);
        assert(qword(low + PAGE_SIZE - 16) == before.cs);
        assert(qword(low + PAGE_SIZE - 8) == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(qword(high) == before.rsp && qword(high + 8) == before.ss);
        assert(low[PAGE_SIZE - 25] == sentinel && high[16] == sentinel);
        assert((*pte(&fixture, GATE) & (ACCESSED | DIRTY)) == ACCESSED);
        assert((*pte(&fixture, GATE + 8) & (ACCESSED | DIRTY)) == ACCESSED);
        assert((*pte(&fixture, frame_high - 24) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
        assert((*pte(&fixture, frame_high) & (ACCESSED | DIRTY)) == (ACCESSED | DIRTY));
        if (user) {
            assert(!(*pte(&fixture, STACK_LOW) & (ACCESSED | DIRTY)));
            assert(!(*pte(&fixture, STACK_HIGH) & (ACCESSED | DIRTY)));
            assert((*pte(&fixture, TSS) & (ACCESSED | DIRTY)) == ACCESSED);
        }
        uint8_t pending = 0;
        assert(skr_x64_lapic_peek(&lapic, &pending) && pending == VECTOR);

        fixture.config.cs = state.cs;
        fixture.config.ss = state.ss;
        assert(iretq(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
        before.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
        equal_state(state, before);
    }
}

static void check_divide_error_entry_failure(void) {
    Fixture fixture;
    const unsigned ram_permissions = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    init(&fixture, ram_permissions);
    install_gdt(&fixture, ram_permissions, WRITE);
    select_divide_error_gate(&fixture);
    SkrX64InterruptState state = initial();
    state.rflags &= ~(SKR_X64_INTERRUPT_RFLAGS_RF | SKR_X64_INTERRUPT_RFLAGS_IF);
    const SkrX64InterruptState before = state;
    SkrX64InterruptResult result;

    --fixture.config.limit;
    assert(enter_divide_error(&fixture, &state, &result) == SKR_X64_INTERRUPT_IDT_LIMIT);
    assert(result.linear_address == GATE);
    equal_state(state, before);
    ++fixture.config.limit;
    set_gate(&fixture, HANDLER, KERNEL_CS, 0x0e, 0);
    assert(enter_divide_error(&fixture, &state, &result) == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(result.linear_address == GATE);
    equal_state(state, before);

    set_gate(&fixture, HANDLER, KERNEL_CS, 0x8e, 0);
    put(pte(&fixture, GATE + 8), 0, 8);
    assert(enter_divide_error(&fixture, &state, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == GATE + 8 && result.mmu.page_fault_error == 0);
    equal_state(state, before);
    put(pte(&fixture, GATE + 8), IDT_HIGH_PA | PRESENT, 8);
    put(pte(&fixture, STACK_HIGH), STACK_HIGH_PA | PRESENT, 8);
    assert(enter_divide_error(&fixture, &state, &result) == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(result.linear_address == STACK_HIGH);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE));
    equal_state(state, before);
    check_unwritten(&fixture);
    assert(fixture.gdt[KERNEL_CS + 5] == 0x9a);

    put(pte(&fixture, STACK_HIGH), STACK_HIGH_PA | PRESENT | WRITE, 8);
    assert(enter_divide_error(&fixture, &state, NULL) == SKR_X64_INTERRUPT_OK);
    assert(state.rip == HANDLER && state.rsp == FRAME);
    assert(!(state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
}

int main(void) {
    check_roundtrip();
    check_bad_gates();
    check_faults_and_pending(0x8e);
    check_faults_and_pending(0x8f);
    check_iret_failures();
    check_paging_alias();
    check_page_fault_roundtrip(0x8e);
    check_page_fault_roundtrip(0x8f);
    check_page_fault_entry_failure();
    check_code_descriptors();
    check_descriptor_write_protect();
    check_return_descriptors();
    check_split_descriptor();
    check_descriptor_stack_alias();
    check_segment_loads();
    check_same_ring_selector_changes();
    check_tss_descriptor();
    check_split_tss_write();
    check_ist_stack_switch_and_rollback();
    check_page_fault_with_ist7();
    check_user_interrupt_roundtrip();
    check_divide_error_roundtrip();
    check_divide_error_entry_failure();
    puts("AMD64 IDT interrupt entry, atomic LAPIC acceptance and IRETQ: PASS");
    puts("AMD64 #PF error frame, saved RF and atomic entry: PASS");
    puts("AMD64 trap-gate live and saved IF, #PF and pending LAPIC delivery: PASS");
    puts("AMD64 guest GDT descriptors, Accessed bit and rollback: PASS");
    puts("AMD64 same-ring segment loads, IRQ/#PF and IRETQ selectors: PASS");
    puts("AMD64 LTR Busy transaction and IST stacks for IRQ and #PF: PASS");
    puts("AMD64 CPL3 IRQ/#PF stack switching and IRETQ: PASS");
    puts("AMD64 #DE no-error frame, saved RF, ring transition and rollback: PASS");
    return 0;
}
