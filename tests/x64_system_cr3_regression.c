/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    WALK_LEVELS = 4,
    ROOT_A = 0,
    ROOT_B = 1,
    SAME_CR3_OFFSET = 10,
    WRITE_B_OFFSET = 13,
    AFTER_WRITE_B = 17,
    AFTER_WRITE_A = 33,
    CODE_SIZE = 46,
    DATA_OFFSET = 0x38
};

#define CODE_VA UINT64_C(0x0000105500000000)
#define DATA_VA (CODE_VA + PAGE_SIZE)
#define TABLE_PA_A UINT64_C(0x110000000)
#define TABLE_PA_B UINT64_C(0x220000000)
#define CODE_PA_A UINT64_C(0x330000000)
#define CODE_PA_B UINT64_C(0x440000000)
#define DATA_PA_A UINT64_C(0x550000000)
#define DATA_PA_B UINT64_C(0x660000000)
#define UNBACKED_PA UINT64_C(0x770000000)

#define CR3_SEED (TABLE_PA_A | UINT64_C(0x05d))
#define CR3_A (TABLE_PA_A | UINT64_C(0x018))
#define CR3_B_RAW (TABLE_PA_B | UINT64_C(0xfed))
#define CR3_B (TABLE_PA_B | UINT64_C(0x008))
#define CR3_UNBACKED_RAW (UNBACKED_PA | UINT64_C(0x217))
#define CR3_UNBACKED (UNBACKED_PA | UINT64_C(0x010))

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_NX (UINT64_C(1) << 63)
#define A_VALUE UINT64_C(0x31517395b7d9fb1d)
#define B_VALUE UINT64_C(0xfdd8b38e69441ffa)
#define A_CODE_TAG UINT64_C(0x4b3210a5)
#define B_CODE_TAG UINT64_C(0x6d9870b6)
#define INITIAL_RFLAGS (SKR_X64_SYSTEM_RFLAGS_MASK & ~SKR_X64_INTERRUPT_RFLAGS_RF)
#define PRESERVED_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | \
                          (UINT64_C(1) << 10))
#define USIR_DIRECTION (UINT64_C(1) << USIR_FLAG_DIRECTION)

static const uint8_t guest_code[2][CODE_SIZE] = {
    [ROOT_A] = {
        0x41, 0x0f, 0x20, 0xd9, /* mov r9,cr3 */
        0x4c, 0x8b, 0x17,       /* mov r10,[rdi] */
        0xeb, 0x01, 0xcc,       /* jmp past the unsupported opcode */
        [SAME_CR3_OFFSET] = 0x0f, 0x22, 0xd8, /* mov cr3,rax */
        [WRITE_B_OFFSET] = 0x41, 0x0f, 0x22, 0xd8, /* mov cr3,r8 */
        [AFTER_WRITE_B] = 0xcc,
        [AFTER_WRITE_A] = 0x41, 0x0f, 0x20, 0xde, /* mov r14,cr3 */
        0x4c, 0x8b, 0x3f,                         /* mov r15,[rdi] */
        0xba, 0xa5, 0x10, 0x32, 0x4b,             /* mov edx,A_CODE_TAG */
        0xf4                                       /* hlt */
    },
    [ROOT_B] = {
        [AFTER_WRITE_B] = 0x41, 0x0f, 0x20, 0xdb, /* mov r11,cr3 */
        0x4c, 0x8b, 0x27,                         /* mov r12,[rdi] */
        0x41, 0xbd, 0xb6, 0x70, 0x98, 0x6d,       /* mov r13d,B_CODE_TAG */
        0x0f, 0x22, 0xd8,                         /* mov cr3,rax */
        [AFTER_WRITE_A] = 0xcc
    }
};

static const SkrX64MmuConfig paging = {
    .cr3 = CR3_SEED, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[2][WALK_LEVELS * PAGE_SIZE];
    uint8_t code[2][CODE_SIZE];
    uint8_t data[2][PAGE_SIZE];
} Fixture;

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t root, uint64_t linear) {
    return root + (WALK_LEVELS - 1) * PAGE_SIZE + index_offset(linear, 12);
}

static uint64_t read_physical64(const SkrMachine *machine, uint64_t address) {
    uint64_t value;
    assert(skr_machine_read_le(machine, address, 8, &value) == SKR_MACHINE_OK);
    return value;
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    const uint64_t roots[] = {TABLE_PA_A, TABLE_PA_B};
    const uint64_t code[] = {CODE_PA_A, CODE_PA_B};
    const uint64_t data[] = {DATA_PA_A, DATA_PA_B};
    const uint64_t values[] = {A_VALUE, B_VALUE};
    SkrMachine *machine = &fixture->machine;
    for (size_t space = 0; space < sizeof roots / sizeof roots[0]; ++space) {
        const uint64_t root = roots[space];
        assert(skr_machine_map_ram(machine, root, fixture->tables[space],
                                   sizeof fixture->tables[space],
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(machine, code[space], fixture->code[space], CODE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(machine, data[space], fixture->data[space], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        for (unsigned level = 0; level < WALK_LEVELS - 1; ++level) {
            uint64_t table = root + level * PAGE_SIZE;
            uint64_t next = table + PAGE_SIZE;
            size_t index = index_offset(CODE_VA, 39 - 9 * level);
            assert(skr_machine_write_le(machine, table + index, 8,
                                        next | PTE_PRESENT | PTE_WRITE) == SKR_MACHINE_OK);
        }
        assert(skr_machine_write_le(machine, leaf_address(root, CODE_VA), 8,
                                    code[space] | PTE_PRESENT) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, leaf_address(root, DATA_VA), 8,
                                    data[space] | PTE_PRESENT | PTE_NX) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, data[space] + DATA_OFFSET, 8, values[space]) ==
               SKR_MACHINE_OK);
    }
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
}

static SkrX64SystemState initial_state(size_t offset) {
    return (SkrX64SystemState){
        .registers = {[0] = CR3_A, [7] = DATA_VA + DATA_OFFSET, [8] = CR3_B_RAW},
        .rip = CODE_VA + offset,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &fixture->lapic};
    return skr_x64_run_system(&fixture->machine, &paging, &system, CODE_VA, CODE_SIZE,
                              state, budget, mode, result);
}

static void verify_switches(SkrX64RunMode mode, int pause_after_writes) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state(0);
    SkrX64RunResult result;

    if (pause_after_writes) {
        /* Warm the native translation cache, then retire only the same-value write. */
        assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 4 && result.cr3_writes == 1);
        assert(state.cr3_loaded && state.cr3 == CR3_A && state.rip == CODE_VA + WRITE_B_OFFSET);
        assert(state.registers[9] == CR3_A && state.registers[10] == A_VALUE);
        assert(state.defined_flags == USIR_DIRECTION);
        if (mode == SKR_X64_RUN_NATIVE)
            assert(result.native_blocks > 0 && result.invalidated_blocks > 0);

        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && result.cr3_writes == 1);
        assert(state.cr3_loaded && state.cr3 == CR3_B && state.rip == CODE_VA + AFTER_WRITE_B);
    }

    assert(run(&fixture, &state, 32, mode, &result) == SKR_X64_RUN_HALTED);
    assert(state.halted && state.rip == CODE_VA + CODE_SIZE && result.guest_pc == state.rip);
    assert(state.cr3_loaded && state.cr3 == CR3_A);
    assert(result.cr3_writes == (pause_after_writes ? 1u : 3u));
    assert(!result.interrupt_entries && !result.exception_entries && !result.mmio_accesses);
    assert(state.registers[9] == CR3_A && state.registers[10] == A_VALUE);
    assert(state.registers[11] == CR3_B && state.registers[12] == B_VALUE);
    assert(state.registers[13] == B_CODE_TAG);
    assert(state.registers[14] == CR3_A && state.registers[15] == A_VALUE);
    assert(state.registers[2] == A_CODE_TAG);
    assert(state.defined_flags == USIR_DIRECTION);
    assert((state.rflags & PRESERVED_RFLAGS) == PRESERVED_RFLAGS);
    assert(read_physical64(&fixture.machine, leaf_address(TABLE_PA_A, DATA_VA)) ==
           (DATA_PA_A | PTE_PRESENT | PTE_NX | PTE_ACCESSED));
    assert(read_physical64(&fixture.machine, leaf_address(TABLE_PA_B, DATA_VA)) ==
           (DATA_PA_B | PTE_PRESENT | PTE_NX | PTE_ACCESSED));
}

static void verify_rejected_cr3(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state(WRITE_B_OFFSET);
    SkrX64RunResult result;
    const uint64_t disallowed[] = {UINT64_C(1) << 48, UINT64_C(1) << 63};
    for (size_t index = 0; index < sizeof disallowed / sizeof disallowed[0]; ++index) {
        state.registers[8] = CR3_B_RAW | disallowed[index];
        uint64_t before[16];
        memcpy(before, state.registers, sizeof before);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(state.cr3_loaded && state.cr3 == CR3_A);
        assert(state.rip == CODE_VA + WRITE_B_OFFSET && result.guest_pc == state.rip);
        assert(!result.instructions && !result.cr3_writes && !result.invalidated_blocks);
        assert(result.mmu_status == SKR_X64_MMU_INVALID_CONFIG);
        assert(!memcmp(before, state.registers, sizeof before));
        assert(state.rflags == INITIAL_RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    }

    state.registers[8] = CR3_B_RAW;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.cr3_loaded && state.cr3 == CR3_B && state.rip == CODE_VA + AFTER_WRITE_B);
    assert(result.instructions == 1 && result.cr3_writes == 1);
}

static void verify_unbacked_cr3(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state(WRITE_B_OFFSET);
    state.registers[8] = CR3_UNBACKED_RAW;
    SkrX64RunResult result;
    const uint64_t next_rip = CODE_VA + AFTER_WRITE_B;

    for (size_t attempt = 0; attempt < 2; ++attempt) {
        assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_INVALID_PC);
        assert(result.instructions == 1 - attempt && result.cr3_writes == 1 - attempt);
        assert(state.cr3_loaded && state.cr3 == CR3_UNBACKED && state.rip == next_rip);
        assert(result.mmu_status == SKR_X64_MMU_TABLE_ACCESS);
        assert(result.memory_status == SKR_MACHINE_UNMAPPED);
        assert(result.memory_address == next_rip && result.mmu.linear_address == next_rip);
        assert(result.mmu.table_address == UNBACKED_PA + index_offset(next_rip, 39));
        assert(!result.exception_entries);
    }
}

static void verify_legacy_rejection(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrX64SystemState state = initial_state(0);
    SkrX64RunResult result;
    const uint64_t entries[] = {CODE_VA, CODE_VA + WRITE_B_OFFSET};
    for (size_t index = 0; index < sizeof entries / sizeof entries[0]; ++index) {
        assert(skr_x64_run_machine_paged(&fixture.machine, &paging, 0, CODE_VA, CODE_SIZE,
                                        entries[index], state.registers, 4, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.cr3_writes && result.guest_pc == entries[index]);
    }
}

static void verify_all(SkrX64RunMode mode) {
    verify_switches(mode, 0);
    verify_switches(mode, 1);
    verify_rejected_cr3(mode);
    verify_unbacked_cr3(mode);
    verify_legacy_rejection(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest CR3 switches and resumed address spaces: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest CR3 switches and resumed address spaces: PASS");
    }
    return 0;
}
