/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    PAGE_WALK_LEVELS = 4,
    FAULT_OFFSET = 3,
    HANDLER_OFFSET = 7,
    READ_CR2_BYTES = 4,
    BOOT_OFFSET = 64,
    BOOT_RESUME_OFFSET = BOOT_OFFSET + 3,
    BOOT_CODE_BYTES = BOOT_RESUME_OFFSET + 2,
    PF_VECTOR = 14,
    INTERRUPT_GATE = 0x8e,
    TRAP_GATE = 0x8f,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    STACK_OFFSET = 0xffb,
    FRAME_SIZE = 6 * 8,
    FRAME_OFFSET = (STACK_OFFSET & ~15u) - FRAME_SIZE,
    IDTR_SPLIT = 5,
    IDT_LIMIT = PF_VECTOR * 16 + 15,
    TARGET_OFFSET = 0x38
};

#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x210000000)
#define STACK_PA UINT64_C(0x310000000)
#define TARGET_PA UINT64_C(0x420000000)
#define IDTR_PA0 UINT64_C(0x530000000)
#define IDTR_PA1 UINT64_C(0x640000000)
#define IDT_PA UINT64_C(0x750000000)
#define BOOT_TABLE_PA UINT64_C(0x860000000)
#define BOOT_CODE_PA UINT64_C(0x970000000)

#define CODE_VA UINT64_C(0x5000000000)
#define STACK_VA (CODE_VA + PAGE_SIZE)
#define TABLE_ALIAS_VA (CODE_VA + 2 * PAGE_SIZE)
#define TARGET_VA (CODE_VA + 3 * PAGE_SIZE)
#define IDTR_VA0 (CODE_VA + 4 * PAGE_SIZE)
#define IDTR_VA1 (CODE_VA + 5 * PAGE_SIZE)
#define IDT_VA (CODE_VA + 6 * PAGE_SIZE)
#define NX_HANDLER_VA (CODE_VA + 7 * PAGE_SIZE)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define TARGET_PTE (TARGET_PA | PTE_PRESENT | PTE_WRITE | PTE_NX)
#define TARGET_VALUE UINT64_C(0xc5124a68f0b37e95)
#define INITIAL_CR2 UINT64_C(0x12345678)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x451))

static const uint8_t guest_code[] = {
    0x0f, 0x01, 0x1b,             /* lidt [rbx] */
    0x4c, 0x8b, 0x12,             /* mov r10,[rdx] */
    0xf4,                         /* hlt */
    0x41, 0x0f, 0x20, 0xd4,       /* mov r12,cr2 */
    0x4c, 0x8b, 0x2c, 0x24,       /* mov r13,[rsp] */
    0x4c, 0x8b, 0x74, 0x24, 0x08, /* mov r14,[rsp+8] */
    0x49, 0x89, 0x00,             /* mov [r8],rax */
    0x48, 0x01, 0xcc,             /* add rsp,rcx */
    0x48, 0xcf                    /* iretq */
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[PAGE_WALK_LEVELS * PAGE_SIZE];
    uint8_t code[BOOT_CODE_BYTES];
    uint8_t stack[PAGE_SIZE];
    uint8_t target[PAGE_SIZE];
    uint8_t idtr[2][PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
} Fixture;

static size_t entry_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t linear) {
    return TABLE_PA + 3 * PAGE_SIZE + entry_offset(linear, 12);
}

static void write_leaf(const SkrMachine *machine, uint64_t linear, uint64_t entry) {
    assert(skr_machine_write_le(machine, leaf_address(linear), 8, entry) == SKR_MACHINE_OK);
}

static uint64_t read_physical64(const SkrMachine *machine, uint64_t address) {
    uint64_t value;
    assert(skr_machine_read_le(machine, address, 8, &value) == SKR_MACHINE_OK);
    return value;
}

static void write_idtr(Fixture *fixture) {
    uint8_t descriptor[10] = {(uint8_t)IDT_LIMIT, (uint8_t)(IDT_LIMIT >> 8)};
    for (unsigned byte = 0; byte < 8; ++byte)
        descriptor[2 + byte] = (uint8_t)(IDT_VA >> (byte * 8));
    memcpy(fixture->idtr[0] + PAGE_SIZE - IDTR_SPLIT, descriptor, IDTR_SPLIT);
    memcpy(fixture->idtr[1], descriptor + IDTR_SPLIT, sizeof descriptor - IDTR_SPLIT);
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    write_idtr(fixture);
    memset(fixture->stack + FRAME_OFFSET - 1, 0xa5, FRAME_SIZE + 2);
    fixture->stack[FRAME_OFFSET + FRAME_SIZE] = 0x5a;

    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, STACK_PA, fixture->stack, sizeof fixture->stack,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, TARGET_PA, fixture->target, sizeof fixture->target,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, IDTR_PA0, fixture->idtr[0], PAGE_SIZE,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, IDTR_PA1, fixture->idtr[1], PAGE_SIZE,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, IDT_PA, fixture->idt, sizeof fixture->idt,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        size_t index = entry_offset(CODE_VA, 39 - 9 * level);
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        uint64_t next = table + PAGE_SIZE;
        assert(skr_machine_write_le(machine, table + index, 8, next | PTE_PRESENT | PTE_WRITE) ==
               SKR_MACHINE_OK);
    }
    write_leaf(machine, CODE_VA, CODE_PA | PTE_PRESENT);
    write_leaf(machine, STACK_VA, STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write_leaf(machine, TABLE_ALIAS_VA, (TABLE_PA + 3 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write_leaf(machine, IDTR_VA0, IDTR_PA0 | PTE_PRESENT | PTE_NX);
    write_leaf(machine, IDTR_VA1, IDTR_PA1 | PTE_PRESENT | PTE_NX);
    write_leaf(machine, IDT_VA, IDT_PA | PTE_PRESENT | PTE_NX);
    assert(skr_machine_write_le(machine, TARGET_PA + TARGET_OFFSET, 8, TARGET_VALUE) ==
           SKR_MACHINE_OK);
}

static void install_gate(const SkrMachine *machine, uint64_t rip, uint8_t attributes) {
    const uint64_t gate = IDT_PA + PF_VECTOR * 16;
    uint64_t low = (rip & UINT64_C(0xffff)) | ((uint64_t)KERNEL_CS << 16) |
                   ((uint64_t)attributes << 40) | ((rip & UINT64_C(0xffff0000)) << 32);
    assert(skr_machine_write_le(machine, gate, 8, low) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, gate + 8, 8, rip >> 32) == SKR_MACHINE_OK);
}

static void verify_frame(const Fixture *fixture, uint64_t error_code, uint64_t rflags) {
    const uint64_t expected[] = {
        error_code, CODE_VA + FAULT_OFFSET, KERNEL_CS, rflags | SKR_X64_INTERRUPT_RFLAGS_RF,
        STACK_VA + STACK_OFFSET, KERNEL_SS
    };
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read_physical64(&fixture->machine, STACK_PA + FRAME_OFFSET + slot * 8) == expected[slot]);
    assert(fixture->stack[FRAME_OFFSET - 1] == 0xa5);
    assert(fixture->stack[FRAME_OFFSET + FRAME_SIZE] == 0x5a);
}

static SkrX64SystemState initial_state(void) {
    return (SkrX64SystemState){
        .registers = {
            [0] = TARGET_PTE, [1] = 8, [2] = TARGET_VA + TARGET_OFFSET,
            [3] = IDTR_VA0 + PAGE_SIZE - IDTR_SPLIT, [4] = STACK_VA + STACK_OFFSET,
            [8] = TABLE_ALIAS_VA + entry_offset(TARGET_VA, 12), [10] = UINT64_MAX,
            [13] = UINT64_MAX
        },
        .rip = CODE_VA,
        .cr2 = INITIAL_CR2,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
}

static void verify_fault_recovery(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrX64SystemConfig system = {
        .idt = {.idtr_base = IDT_VA + 0x600, .limit = 0, .cs = KERNEL_CS, .ss = KERNEL_SS},
        .lapic = &fixture.lapic
    };
    const uint64_t stack_top = STACK_VA + STACK_OFFSET;
    const uint64_t fault_address = TARGET_VA + TARGET_OFFSET;
    const uint64_t fault_rip = CODE_VA + FAULT_OFFSET;
    SkrX64SystemState state = initial_state();
    SkrX64RunResult result;

    assert(skr_x64_run_machine_paged(&fixture.machine, &paging, 0, CODE_VA, sizeof guest_code,
                                    CODE_VA, state.registers, 32, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == CODE_VA && result.stop_opcode == 0x0f);
    assert(skr_x64_run_machine_paged(&fixture.machine, &paging, 0, CODE_VA, sizeof guest_code,
                                    CODE_VA + HANDLER_OFFSET, state.registers, 32, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == CODE_VA + HANDLER_OFFSET);
    assert(skr_x64_run_machine_paged(&fixture.machine, &paging, 0, CODE_VA, sizeof guest_code,
                                    fault_rip, state.registers, 32, mode, &result) ==
           SKR_X64_RUN_PAGE_FAULT);
    assert(!result.instructions && !result.exception_entries && result.guest_pc == fault_rip);
    assert(result.mmu.linear_address == fault_address && result.mmu.page_fault_error == 0);

    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries && state.rip == fault_rip);
    assert(state.idtr_loaded && state.idtr_base == IDT_VA && state.idtr_limit == IDT_LIMIT);
    assert(state.cr2 == INITIAL_CR2 && state.rflags == INITIAL_RFLAGS);
    assert(read_physical64(&fixture.machine, leaf_address(IDTR_VA0)) ==
           (IDTR_PA0 | PTE_PRESENT | PTE_NX | PTE_ACCESSED));
    assert(read_physical64(&fixture.machine, leaf_address(IDTR_VA1)) ==
           (IDTR_PA1 | PTE_PRESENT | PTE_NX | PTE_ACCESSED));

    uint8_t before[FRAME_SIZE + 2];
    memcpy(before, fixture.stack + FRAME_OFFSET - 1, sizeof before);
    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 32, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.exception_entries && state.rip == fault_rip);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    assert(result.mmu.linear_address == fault_address && result.mmu.page_fault_error == 0);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(result.interrupt_vector == PF_VECTOR && state.cr2 == fault_address);
    assert(state.registers[4] == stack_top && state.registers[10] == UINT64_MAX);
    assert(state.rflags == INITIAL_RFLAGS);
    assert(memcmp(before, fixture.stack + FRAME_OFFSET - 1, sizeof before) == 0);
    assert(read_physical64(&fixture.machine, leaf_address(TARGET_VA)) == 0);

    install_gate(&fixture.machine, CODE_VA + HANDLER_OFFSET, INTERRUPT_GATE);
    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + HANDLER_OFFSET + READ_CR2_BYTES);
    assert(state.page_fault_active && state.registers[12] == fault_address);
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | (UINT64_C(1) << 10)));
    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 32, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 7 && !result.exception_entries);
    assert(!result.interrupt_entries && result.interrupt_returns == 1);
    assert(state.halted && state.rip == CODE_VA + HANDLER_OFFSET && result.guest_pc == state.rip);
    assert(state.cr2 == fault_address && state.rflags == INITIAL_RFLAGS);
    assert(state.registers[0] == TARGET_PTE && state.registers[4] == stack_top);
    assert(state.registers[10] == TARGET_VALUE && state.registers[12] == fault_address);
    assert(state.registers[13] == 0 && state.registers[14] == fault_rip);
    assert(read_physical64(&fixture.machine, leaf_address(TARGET_VA)) ==
           (TARGET_PTE | PTE_ACCESSED));
    assert(read_physical64(&fixture.machine, leaf_address(TABLE_ALIAS_VA)) ==
           ((TABLE_PA + 3 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_NX | PTE_ACCESSED | PTE_DIRTY));
    verify_frame(&fixture, 0, INITIAL_RFLAGS);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_trap_gate_write_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t store[] = {0x44, 0x88, 0x12}; /* mov [rdx],r10b */
    assert(FAULT_OFFSET + sizeof store == HANDLER_OFFSET - 1);
    memcpy(fixture.code + FAULT_OFFSET, store, sizeof store);
    install_gate(&fixture.machine, CODE_VA + HANDLER_OFFSET, TRAP_GATE);
    const SkrX64SystemConfig system = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS},
        .lapic = &fixture.lapic
    };
    const uint64_t fault_address = TARGET_VA + TARGET_OFFSET;
    const uint64_t fault_rip = CODE_VA + FAULT_OFFSET;
    const uint64_t flags = INITIAL_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_IF;
    const uint64_t store_source = UINT64_C(0x112233445566777b);
    SkrX64SystemState state = initial_state();
    state.rip = fault_rip;
    state.rflags = flags;
    state.registers[10] = store_source;
    SkrX64RunResult result;

    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1 && !result.interrupt_entries);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
    assert(result.mmu.linear_address == fault_address && result.mmu.page_fault_error == SKR_X64_MMU_PF_WRITE);
    assert(state.page_fault_active && state.cr2 == fault_address && state.registers[12] == fault_address);
    assert(state.rip == CODE_VA + HANDLER_OFFSET + READ_CR2_BYTES);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                            (UINT64_C(1) << 10)));
    assert(state.registers[4] == STACK_VA + FRAME_OFFSET && state.registers[10] == store_source);
    assert(read_physical64(&fixture.machine, leaf_address(TARGET_VA)) == 0);
    assert(read_physical64(&fixture.machine, TARGET_PA + TARGET_OFFSET) == TARGET_VALUE);
    verify_frame(&fixture, SKR_X64_MMU_PF_WRITE, flags);

    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 5, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 5 && result.interrupt_returns == 1 && !result.exception_entries);
    assert(!state.page_fault_active && state.rip == fault_rip);
    assert(state.registers[4] == STACK_VA + STACK_OFFSET && state.registers[10] == store_source);
    assert(state.registers[13] == SKR_X64_MMU_PF_WRITE && state.registers[14] == fault_rip);
    assert(state.rflags == (flags | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(read_physical64(&fixture.machine, leaf_address(TARGET_VA)) == TARGET_PTE);
    assert(read_physical64(&fixture.machine, TARGET_PA + TARGET_OFFSET) == TARGET_VALUE);

    assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof guest_code,
                              &state, 2, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.exception_entries && !result.interrupt_returns);
    assert(state.halted && state.rip == CODE_VA + HANDLER_OFFSET && state.rflags == flags);
    assert(state.registers[10] == store_source && state.cr2 == fault_address);
    assert(read_physical64(&fixture.machine, leaf_address(TARGET_VA)) ==
           (TARGET_PTE | PTE_ACCESSED | PTE_DIRTY));
    assert(read_physical64(&fixture.machine, TARGET_PA + TARGET_OFFSET) ==
           ((TARGET_VALUE & ~UINT64_C(0xff)) | (store_source & UINT64_C(0xff))));
    verify_frame(&fixture, SKR_X64_MMU_PF_WRITE, flags);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_fault_in_switched_context(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t tables[PAGE_WALK_LEVELS * PAGE_SIZE] = {0};
    uint8_t code[BOOT_CODE_BYTES] = {[BOOT_OFFSET] = 0x0f, 0x22, 0xdd, 0xf4};
    assert(skr_machine_map_ram(&fixture.machine, BOOT_TABLE_PA, tables, sizeof tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture.machine, BOOT_CODE_PA, code, sizeof code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t at = BOOT_TABLE_PA + level * PAGE_SIZE + entry_offset(CODE_VA, 39 - 9 * level);
        uint64_t next = BOOT_TABLE_PA + (level + 1) * PAGE_SIZE;
        assert(skr_machine_write_le(&fixture.machine, at, 8, next | PTE_PRESENT | PTE_WRITE) ==
               SKR_MACHINE_OK);
    }
    uint64_t leaf = BOOT_TABLE_PA + 3 * PAGE_SIZE + entry_offset(CODE_VA, 12);
    assert(skr_machine_write_le(&fixture.machine, leaf, 8, BOOT_CODE_PA | PTE_PRESENT) ==
           SKR_MACHINE_OK);
    fixture.code[BOOT_RESUME_OFFSET] = 0xeb; /* Short JMP from the new root back to the guest entry. */
    fixture.code[BOOT_RESUME_OFFSET + 1] = (uint8_t)(-BOOT_CODE_BYTES);
    install_gate(&fixture.machine, CODE_VA + HANDLER_OFFSET, INTERRUPT_GATE);

    SkrX64MmuConfig bootstrap = paging;
    bootstrap.cr3 = BOOT_TABLE_PA;
    const SkrX64SystemConfig system = {
        .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS}, .lapic = &fixture.lapic
    };
    SkrX64SystemState state = initial_state();
    state.rip = CODE_VA + BOOT_OFFSET;
    state.registers[5] = TABLE_PA;
    SkrX64RunResult result;
    assert(skr_x64_run_system(&fixture.machine, &bootstrap, &system, CODE_VA, sizeof code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.cr3_writes == 1 && state.cr3 == TABLE_PA);
    assert(bootstrap.cr3 == BOOT_TABLE_PA && state.rip == CODE_VA + BOOT_RESUME_OFFSET);
    assert(skr_x64_run_system(&fixture.machine, &bootstrap, &system, CODE_VA, sizeof code,
                              &state, 32, mode, &result) == SKR_X64_RUN_HALTED);
    assert(!result.cr3_writes && result.exception_entries == 1 && result.interrupt_returns == 1);
    assert(state.cr3 == TABLE_PA && state.idtr_base == IDT_VA && state.halted);
    assert(state.registers[10] == TARGET_VALUE && state.registers[12] == TARGET_VA + TARGET_OFFSET);
}

static void verify_fault_fetching_handler(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t handler = NX_HANDLER_VA + HANDLER_OFFSET;
    const size_t code_size = NX_HANDLER_VA - CODE_VA + sizeof guest_code;
    write_leaf(&fixture.machine, NX_HANDLER_VA, CODE_PA | PTE_PRESENT | PTE_NX);
    install_gate(&fixture.machine, handler, INTERRUPT_GATE);
    const SkrX64SystemConfig system = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS},
        .lapic = &fixture.lapic
    };
    SkrX64SystemState state = {
        .registers = {[2] = TARGET_VA + TARGET_OFFSET, [4] = STACK_VA + STACK_OFFSET,
                      [10] = UINT64_MAX},
        .rip = CODE_VA + FAULT_OFFSET,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    uint8_t second_frame[FRAME_SIZE];
    memset(second_frame, 0xa5, sizeof second_frame);
    memcpy(fixture.stack + FRAME_OFFSET - FRAME_SIZE, second_frame, sizeof second_frame);

    /* A failed handler fetch leaves the first frame in place even across resume. */
    SkrX64RunResult result;
    for (size_t attempt = 0; attempt < 2; ++attempt) {
        assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, code_size,
                                  &state, 1, mode, &result) == SKR_X64_RUN_PAGE_FAULT);
        assert(!result.instructions && result.exception_entries == 1 - attempt);
        assert(!result.interrupt_entries && !result.interrupt_returns);
        assert(state.rip == handler && result.guest_pc == handler && state.cr2 == handler);
        assert(state.registers[4] == STACK_VA + FRAME_OFFSET && state.registers[10] == UINT64_MAX);
        assert(state.rflags == INITIAL_RFLAGS && !state.halted);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == handler);
        assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION));
        assert(!memcmp(fixture.stack + FRAME_OFFSET - FRAME_SIZE, second_frame, sizeof second_frame));
        verify_frame(&fixture, 0, INITIAL_RFLAGS);
    }
}

int main(void) {
    verify_fault_recovery(SKR_X64_RUN_REFERENCE);
    verify_trap_gate_write_fault(SKR_X64_RUN_REFERENCE);
    verify_fault_in_switched_context(SKR_X64_RUN_REFERENCE);
    verify_fault_fetching_handler(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest LIDT, #PF recovery and IRETQ: PASS");
    puts("AMD64 system -> USIR -> trap-gate write #PF and precise retry: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_fault_recovery(SKR_X64_RUN_NATIVE);
        verify_trap_gate_write_fault(SKR_X64_RUN_NATIVE);
        verify_fault_in_switched_context(SKR_X64_RUN_NATIVE);
        verify_fault_fetching_handler(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest LIDT, #PF recovery and IRETQ: PASS");
        puts("AMD64 system -> AArch64 -> trap-gate write #PF and precise retry: PASS");
        puts("AMD64 system -> AArch64 -> #PF recovery after guest CR3 switch: PASS");
    }
    return 0;
}
