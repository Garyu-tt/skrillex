/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    SGDT_OFFSET = 3,
    FAULT_OFFSET = 6,
    HANDLER_OFFSET = 10,
    IRET_OFFSET = 19,
    KERNEL_CS = 0x108,
    KERNEL_SS = 0x118,
    GDT_LIMIT = KERNEL_SS + 7,
    GDT_OFFSET = 0x100,
    INPUT_OFFSET = 0x140,
    GDTR_SIZE = 10,
    STACK_OFFSET = 0xffb,
    FRAME_SIZE = 6 * 8,
    FRAME_OFFSET = (STACK_OFFSET & ~15u) - FRAME_SIZE,
    TARGET_OFFSET = 0x38,
    PF_VECTOR = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR,
    IDT_LIMIT = PF_VECTOR * 16 + 15
};

#define CODE_VA UINT64_C(0x0000306600000000)
#define STACK_VA (CODE_VA + PAGE_SIZE)
#define TARGET_VA (CODE_VA + 2 * PAGE_SIZE)
#define OPERAND_VA0 (CODE_VA + 3 * PAGE_SIZE)
#define OPERAND_VA1 (CODE_VA + 4 * PAGE_SIZE)
#define GDT_VA (CODE_VA + 5 * PAGE_SIZE)
#define IDT_VA (CODE_VA + 6 * PAGE_SIZE)
#define GDT_BASE (GDT_VA + GDT_OFFSET)

#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x210000000)
#define STACK_PA UINT64_C(0x310000000)
#define TARGET_PA UINT64_C(0x420000000)
#define OPERAND_PA0 UINT64_C(0x530000000)
#define OPERAND_PA1 UINT64_C(0x640000000)
#define GDT_PA UINT64_C(0x750000000)
#define IDT_PA UINT64_C(0x860000000)
#define CS_PA (GDT_PA + GDT_OFFSET + KERNEL_CS)
#define SS_PA (GDT_PA + GDT_OFFSET + KERNEL_SS)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define DESCRIPTOR_ACCESSED (UINT64_C(1) << 40)
#define DESCRIPTOR_PRESENT (UINT64_C(1) << 47)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define TARGET_VALUE UINT64_C(0x4c18e2b960f37da5)
#define HANDLER_MARK UINT64_C(0x2def8d17)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0x451))

static const uint8_t guest_code[] = {
    0x0f, 0x01, 0x13,                    /* lgdt [rbx] */
    0x0f, 0x01, 0x07,                    /* sgdt [rdi] */
    0x4c, 0x8b, 0x12,                    /* mov r10,[rdx] */
    0xf4,                                /* hlt */
    0x41, 0xbc, 0x17, 0x8d, 0xef, 0x2d, /* mov r12d,HANDLER_MARK */
    0x48, 0x01, 0xcc,                    /* add rsp,rcx */
    0x48, 0xcf                           /* iretq */
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t code[sizeof guest_code];
    uint8_t stack[PAGE_SIZE];
    uint8_t target[PAGE_SIZE];
    uint8_t operands[2][PAGE_SIZE];
    uint8_t gdt[PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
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

static void init_fixture(Fixture *fixture, unsigned split) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    memset(fixture->stack + FRAME_OFFSET - 1, 0xa5, FRAME_SIZE + 2);
    fixture->stack[FRAME_OFFSET + FRAME_SIZE] = 0x5a;

    uint8_t *input = fixture->operands[0] + INPUT_OFFSET;
    input[0] = (uint8_t)GDT_LIMIT;
    input[1] = (uint8_t)(GDT_LIMIT >> 8);
    for (unsigned byte = 0; byte < 8; ++byte)
        input[2 + byte] = (uint8_t)(GDT_BASE >> (byte * 8));
    memset(fixture->operands[0] + PAGE_SIZE - split - 1, 0xa5, split + 1);
    memset(fixture->operands[1], 0x5a, GDTR_SIZE - split + 1);

    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {STACK_PA, TARGET_PA, OPERAND_PA0, OPERAND_PA1, GDT_PA, IDT_PA};
    uint8_t *buffers[] = {fixture->stack, fixture->target, fixture->operands[0],
                          fixture->operands[1], fixture->gdt, fixture->idt};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        uint64_t next = table + PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                next | PTE_PRESENT | PTE_WRITE);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT);
    write64(machine, leaf_address(STACK_VA), STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(OPERAND_VA0), OPERAND_PA0 | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(OPERAND_VA1), OPERAND_PA1 | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, TARGET_PA + TARGET_OFFSET, TARGET_VALUE);
    write64(machine, CS_PA, CODE_DESCRIPTOR & ~DESCRIPTOR_PRESENT);
    write64(machine, SS_PA, STACK_DESCRIPTOR & ~DESCRIPTOR_PRESENT);

    const uint64_t gate = IDT_PA + PF_VECTOR * 16;
    const uint64_t handler = CODE_VA + HANDLER_OFFSET;
    uint64_t low = (handler & UINT64_C(0xffff)) | ((uint64_t)KERNEL_CS << 16) |
                   (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, gate, low);
    write64(machine, gate + 8, handler >> 32);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig system = {
        .idt = {
            .idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_BASE + 0x200, .gdtr_limit = 5, .gdtr_loaded = 1
        },
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &system, CODE_VA, sizeof guest_code,
                              state, budget, mode, result);
}

static void verify_frame(const Fixture *fixture) {
    const uint64_t expected[] = {
        0, CODE_VA + FAULT_OFFSET, KERNEL_CS, INITIAL_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF,
        STACK_VA + STACK_OFFSET, KERNEL_SS
    };
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read64(&fixture->machine, STACK_PA + FRAME_OFFSET + slot * 8) == expected[slot]);
    assert(fixture->stack[FRAME_OFFSET - 1] == 0xa5);
    assert(fixture->stack[FRAME_OFFSET + FRAME_SIZE] == 0x5a);
}

static void verify_descriptor_fault(const SkrX64RunResult *result, uint64_t address) {
    assert(!result->instructions && !result->exception_entries && !result->interrupt_returns);
    assert(result->interrupt_status == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result->interrupt.linear_address == address);
}

static int same_descriptor_registers(const SkrX64SystemState *state,
                                     const SkrX64SystemState *before) {
    return !memcmp(state->registers, before->registers, sizeof state->registers) &&
           state->rflags == before->rflags && state->defined_flags == before->defined_flags;
}

static void verify_gdt(SkrX64RunMode mode, int sidt, unsigned split, int present) {
    Fixture fixture;
    init_fixture(&fixture, split);
    if (!present) write64(&fixture.machine, leaf_address(OPERAND_VA1), 0);
    if (sidt) fixture.code[SGDT_OFFSET + 2] = 0x0f; /* SIDT [rdi] */
    const uint64_t fault_address = TARGET_VA + TARGET_OFFSET;
    const uint64_t stack_top = STACK_VA + STACK_OFFSET;
    SkrX64SystemState state = {
        .registers = {
            [1] = 8, [2] = fault_address, [3] = OPERAND_VA0 + INPUT_OFFSET,
            [4] = stack_top, [7] = OPERAND_VA1 - split, [10] = UINT64_MAX
        },
        .rip = CODE_VA,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    SkrX64RunResult result;
    for (unsigned reg = 0; reg < sizeof state.registers / sizeof state.registers[0]; ++reg)
        if (!state.registers[reg]) state.registers[reg] = UINT64_C(0x123456789abcdef0) + reg;

    const SkrX64SystemState legacy_before = state;
    const uint64_t legacy_entries[] = {CODE_VA, CODE_VA + SGDT_OFFSET};
    for (size_t index = 0; index < sizeof legacy_entries / sizeof legacy_entries[0]; ++index) {
        assert(skr_x64_run_machine_paged(&fixture.machine, &paging, 0, CODE_VA, sizeof guest_code,
                                        legacy_entries[index], state.registers, 8, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == legacy_entries[index]);
        assert(same_descriptor_registers(&state, &legacy_before));
        assert(!memcmp(result.machine.registers, legacy_before.registers, sizeof legacy_before.registers));
    }

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + SGDT_OFFSET);
    assert(state.gdtr_loaded && state.gdtr_base == GDT_BASE && state.gdtr_limit == GDT_LIMIT);
    assert(state.rflags == INITIAL_RFLAGS);
    assert(same_descriptor_registers(&state, &legacy_before));

    const SkrX64SystemState registers_before = state;
    uint8_t before[2][PAGE_SIZE];
    uint8_t stack_before[PAGE_SIZE];
    memcpy(before, fixture.operands, sizeof before);
    memcpy(stack_before, fixture.stack, sizeof stack_before);
    uint64_t first_leaf = read64(&fixture.machine, leaf_address(OPERAND_VA0));
    uint64_t second_leaf = read64(&fixture.machine, leaf_address(OPERAND_VA1));
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_descriptor_fault(&result, GDT_BASE + KERNEL_CS);
    assert(state.rip == CODE_VA + SGDT_OFFSET && state.cr2 == OPERAND_VA1);
    assert(same_descriptor_registers(&state, &registers_before));
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == OPERAND_VA1);
    assert(result.mmu.page_fault_error == ((present ? SKR_X64_MMU_PF_PRESENT : 0) | SKR_X64_MMU_PF_WRITE));
    assert(!memcmp(before, fixture.operands, sizeof before));
    assert(!memcmp(stack_before, fixture.stack, sizeof stack_before));
    assert(read64(&fixture.machine, leaf_address(OPERAND_VA0)) == first_leaf);
    assert(read64(&fixture.machine, leaf_address(OPERAND_VA1)) == second_leaf);

    write64(&fixture.machine, leaf_address(OPERAND_VA1), OPERAND_PA1 | PTE_NX | PTE_PRESENT | PTE_WRITE);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + FAULT_OFFSET);
    assert(same_descriptor_registers(&state, &registers_before));
    assert(state.gdtr_loaded && state.gdtr_base == GDT_BASE && state.gdtr_limit == GDT_LIMIT);
    uint8_t idtr[GDTR_SIZE] = {(uint8_t)IDT_LIMIT, (uint8_t)(IDT_LIMIT >> 8)};
    for (unsigned i = 0; i < 8; ++i) idtr[2 + i] = (uint8_t)(IDT_VA >> (8 * i));
    const uint8_t *input = sidt ? idtr : before[0] + INPUT_OFFSET;
    memcpy(before[0] + PAGE_SIZE - split, input, split);
    memcpy(before[1], input + split, GDTR_SIZE - split);
    assert(!memcmp(before, fixture.operands, sizeof before));
    assert(!memcmp(stack_before, fixture.stack, sizeof stack_before));
    assert(read64(&fixture.machine, leaf_address(OPERAND_VA0)) == (first_leaf | PTE_DIRTY));
    assert(read64(&fixture.machine, leaf_address(OPERAND_VA1)) ==
           (OPERAND_PA1 | PTE_NX | PTE_PRESENT | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    assert(run(&fixture, &state, 8, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_descriptor_fault(&result, GDT_BASE + KERNEL_CS);
    assert(state.rip == CODE_VA + FAULT_OFFSET && state.cr2 == fault_address);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == fault_address);
    assert(!result.mmu.page_fault_error && !state.page_fault_active);
    assert(state.registers[4] == stack_top && state.registers[10] == UINT64_MAX);
    assert(!memcmp(stack_before, fixture.stack, sizeof stack_before));
    assert(read64(&fixture.machine, CS_PA) == (CODE_DESCRIPTOR & ~DESCRIPTOR_PRESENT));
    assert(read64(&fixture.machine, SS_PA) == (STACK_DESCRIPTOR & ~DESCRIPTOR_PRESENT));

    write64(&fixture.machine, CS_PA, CODE_DESCRIPTOR);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + IRET_OFFSET && state.page_fault_active);
    assert(state.registers[4] == STACK_VA + FRAME_OFFSET + 8 && state.registers[12] == HANDLER_MARK);
    assert(read64(&fixture.machine, CS_PA) == (CODE_DESCRIPTOR | DESCRIPTOR_ACCESSED));
    assert(read64(&fixture.machine, SS_PA) == (STACK_DESCRIPTOR & ~DESCRIPTOR_PRESENT));
    verify_frame(&fixture);

    /* A rejected return must leave the staged CS access-bit update unpublished. */
    write64(&fixture.machine, CS_PA, CODE_DESCRIPTOR);
    const uint64_t handler_flags = state.rflags;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_descriptor_fault(&result, GDT_BASE + KERNEL_SS);
    assert(state.rip == CODE_VA + IRET_OFFSET && state.page_fault_active);
    assert(state.registers[4] == STACK_VA + FRAME_OFFSET + 8 && state.rflags == handler_flags);
    assert(read64(&fixture.machine, CS_PA) == CODE_DESCRIPTOR);
    assert(read64(&fixture.machine, SS_PA) == (STACK_DESCRIPTOR & ~DESCRIPTOR_PRESENT));
    verify_frame(&fixture);

    write64(&fixture.machine, SS_PA, STACK_DESCRIPTOR);
    write64(&fixture.machine, leaf_address(TARGET_VA), TARGET_PA | PTE_PRESENT | PTE_NX);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1 && !state.page_fault_active);
    assert(state.rip == CODE_VA + FAULT_OFFSET && state.registers[4] == stack_top);
    assert(state.rflags == (INITIAL_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(read64(&fixture.machine, CS_PA) == (CODE_DESCRIPTOR | DESCRIPTOR_ACCESSED));
    assert(read64(&fixture.machine, SS_PA) == (STACK_DESCRIPTOR | DESCRIPTOR_ACCESSED));

    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.exception_entries && state.halted);
    assert(state.rip == CODE_VA + HANDLER_OFFSET && state.gdtr_base == GDT_BASE);
    assert(state.rflags == INITIAL_RFLAGS && state.registers[10] == TARGET_VALUE);
    verify_frame(&fixture);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_store_boundaries(SkrX64RunMode mode) {
    for (int sidt = 0; sidt <= 1; ++sidt) {
        for (unsigned split = 1; split < GDTR_SIZE; ++split) {
            for (int present = 0; present <= 1; ++present)
                verify_gdt(mode, sidt, split, present);
        }
    }
}

int main(void) {
    verify_store_boundaries(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest LGDT, SGDT/SIDT, #PF and IRETQ: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_store_boundaries(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest LGDT, SGDT/SIDT, #PF and IRETQ: PASS");
    }
    return 0;
}
