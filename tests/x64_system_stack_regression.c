/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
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
    [BACKWARD_RETURN] = 0xcc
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
    const struct { unsigned instruction, target; uint64_t value; } cases[] = {
        {PUSH_IMM8, 2, UINT64_C(0xffffffffffffff80)}, {CALL, SUBROUTINE, CODE_VA + CALL_RETURN}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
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

static void verify_application_ret_stays_terminal(SkrX64RunMode mode) {
    const uint8_t near_ret[] = {0xc3};
    SkrX64RunResult result;
    assert(skr_x64_run_code(near_ret, sizeof near_ret, CODE_VA, CODE_VA, 1, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 1 && result.guest_pc == CODE_VA + sizeof near_ret);
    assert(result.machine.registers[4] == 0);
}

static void verify_stack(SkrX64RunMode mode) {
    verify_push_call_and_return(mode, 0);
    verify_push_call_and_return(mode, 3);
    verify_push_call_write_faults(mode);
    verify_backward_call(mode);
    verify_noncanonical_near_targets(mode);
    verify_far_return_stack_read_fault(mode);
    verify_far_return_descriptor_fault(mode);
    verify_application_ret_stays_terminal(mode);
}

int main(void) {
    verify_stack(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> PUSH, CALL, RET, RETFQ and precise stack faults: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_stack(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> PUSH, CALL, RET, RETFQ and precise stack faults: PASS");
    }
    return 0;
}
