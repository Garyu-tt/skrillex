/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../source/x64_lift_internal.h"
#include "skrillex/x64_mmu.h"
#include "skrillex/x64_run.h"
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "skrillex/x87_fx64_image.h"
#endif

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { PAGE = 4096 };
#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA0 UINT64_C(0x120004000)
#define CODE_PA1 UINT64_C(0x230008000)
#define DATA_PA0 UINT64_C(0x340010000)
#define DATA_PA1 UINT64_C(0x450020000)
#define MMIO_PA UINT64_C(0x560040000)
#define UNMAPPED_PA UINT64_C(0x670080000)
#define REPLACEMENT_PA UINT64_C(0x780080000)
#define CODE_VA UINT64_C(0x50000000)
#define DATA_VA (CODE_VA + 2 * PAGE)
#define TABLE_ALIAS_VA (CODE_VA + 4 * PAGE)
#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    SkrX64MmuConfig config;
    uint8_t tables[4 * PAGE];
    uint8_t code[2][PAGE];
    uint8_t data[2][PAGE];
} Fixture;

static size_t entry_offset(unsigned level, uint64_t address) {
    size_t index = (size_t)((address >> (39 - 9 * level)) & UINT64_C(0x1ff));
    return level * PAGE + index * 8;
}

static void put_entry(Fixture *fixture, unsigned level, uint64_t address,
                      uint64_t entry) {
    uint8_t *bytes = fixture->tables + entry_offset(level, address);
    for (unsigned byte = 0; byte < 8; ++byte)
        bytes[byte] = (uint8_t)(entry >> (byte * 8));
}

static uint64_t get_entry(const Fixture *fixture, unsigned level, uint64_t address) {
    uint64_t entry;
    assert(skr_machine_read_le(&fixture->machine, TABLE_PA + entry_offset(level, address),
                               8, &entry) == SKR_MACHINE_OK);
    return entry;
}

static uint64_t leaf_ad(const Fixture *fixture, uint64_t address) {
    return get_entry(fixture, 3, address) & (PTE_ACCESSED | PTE_DIRTY);
}

static void init_fixture_with_read_only_table_suffix(Fixture *fixture, size_t offset) {
    memset(fixture, 0, sizeof *fixture);
    memset(fixture->code, 0x90, sizeof fixture->code);
    memset(fixture->data[0], 0x5a, sizeof fixture->data[0]);
    memset(fixture->data[1], 0xa5, sizeof fixture->data[1]);
    fixture->config = (SkrX64MmuConfig){
        .cr3 = TABLE_PA, .physical_address_bits = 48,
        .write_protect = 1, .nx_enabled = 1
    };
    for (unsigned level = 0; level < 3; ++level)
        put_entry(fixture, level, CODE_VA,
                  (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    put_entry(fixture, 3, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_USER);
    put_entry(fixture, 3, CODE_VA + PAGE, CODE_PA1 | PTE_PRESENT | PTE_USER);
    put_entry(fixture, 3, DATA_VA, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    put_entry(fixture, 3, DATA_VA + PAGE,
              DATA_PA1 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);

    assert(skr_machine_map_ram(&fixture->machine, TABLE_PA, fixture->tables,
                               offset, SKR_MACHINE_READ | SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);
    if (offset < sizeof fixture->tables)
        assert(skr_machine_map_ram(&fixture->machine, TABLE_PA + offset,
                                   fixture->tables + offset, sizeof fixture->tables - offset,
                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
    const uint64_t code_frames[] = {CODE_PA0, CODE_PA1};
    const uint64_t data_frames[] = {DATA_PA0, DATA_PA1};
    for (size_t page = 0; page < 2; ++page) {
        assert(skr_machine_map_ram(&fixture->machine, code_frames[page],
                                   fixture->code[page], PAGE,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) ==
               SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&fixture->machine, data_frames[page],
                                   fixture->data[page], PAGE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    }
}

static void init_fixture(Fixture *fixture) {
    init_fixture_with_read_only_table_suffix(fixture, sizeof fixture->tables);
    assert(skr_x64_lapic_map(&fixture->lapic, &fixture->machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
}

static SkrX64RunStatus carry_run(Fixture *f, uint64_t base, SkrX64SystemState *state,
                                 size_t budget, SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {.idt = {.cs = 8, .ss = 16,
        .gdtr_base = DATA_VA, .gdtr_limit = 31, .gdtr_loaded = 1}, .lapic = &f->lapic};
    return skr_x64_run_system(&f->machine, &f->config, &config, base, 2 * PAGE, state, budget, mode, result);
}
static uint64_t carry_rflags(unsigned bits) {
    const uint8_t positions[] = {0, 2, 4, 6, 7, 11, 10};
    uint64_t flags = UINT64_C(0x200202);
    for (unsigned index = 0; index < sizeof positions; ++index)
        flags |= (uint64_t)((bits >> index) & 1u) << positions[index];
    return flags;
}
static void exhaustive_usir_flags(void) {
    const uint8_t code = 0xf8;
    UsirProgram program; SkrX64LiftResult lift;
    usir_program_init(&program);
    assert(skr_x64_lift_block_limit(&code, 1, CODE_VA, 1, &program, &lift) == USIR_STATUS_OK);
    assert(lift.instruction_count == 1 && lift.bytes_consumed == 1);
    for (unsigned flags = 0; flags < 128; ++flags) for (unsigned defined = 0; defined < 128; ++defined) {
        UsirMachine machine = {.flags = flags, .defined_flags = defined, .registers = {[0] = 123, [4] = UINT64_MAX}};
        assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
        assert(machine.flags == (flags & ~UINT64_C(1)) && machine.defined_flags == (defined | 1u));
        assert(machine.registers[0] == 123 && machine.registers[4] == UINT64_MAX && machine.next_pc == CODE_VA + 1);
    }
    usir_program_free(&program);
}
static void system_flags_and_privilege(SkrX64RunMode mode) {
    Fixture f; init_fixture(&f); f.code[0][0] = 0xf8;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) for (unsigned bits = 0; bits < 128; ++bits) {
        SkrX64SystemState state = {.rip = CODE_VA, .rflags = carry_rflags(bits),
            .defined_flags = bits & 1u ? 126 : 127,
            .cs = (uint16_t)(8 | cpl), .ss = (uint16_t)(16 | cpl), .segments_loaded = 1};
        for (unsigned index = 0; index < 16; ++index)
            state.registers[index] = UINT64_C(0xbadc0ffee0000000) + index;
        SkrX64SystemState before = state; SkrX64RunResult result;
        assert(carry_run(&f, CODE_VA, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + 1 && state.tsc == 1);
        assert(state.rflags == (before.rflags & ~UINT64_C(1)) && state.defined_flags == 127);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
    assert(leaf_ad(&f, CODE_VA) == PTE_ACCESSED);
    assert(leaf_ad(&f, DATA_VA) == 0);
}
static void observed_kernel_window(SkrX64RunMode mode) {
    const uint64_t base = UINT64_C(0xffffffff812dd000), rip = base + 0x1d8;
    const uint8_t bytes[] = {0xf8,0x0f,0x1f,0x80,0,0,0,0,0x48,0x8b,0x1f,0x48,0x11,0xd8};
    Fixture f; init_fixture(&f); memcpy(f.code[0] + 0x1d8, bytes, sizeof bytes);
    for (unsigned level = 0; level < 3; ++level)
        put_entry(&f, level, base, (TABLE_PA + (level + 1) * PAGE) | 7);
    put_entry(&f, 3, base, CODE_PA0 | PTE_PRESENT);
    /* Observed network-gate register/flag values. Page tables and unreported
     * registers are scaffolding; CLC reads neither stack nor memory operands. */
    SkrX64SystemState state = {.registers = {
        [0] = UINT64_C(0x12001413c), [1] = 4, [2] = 0x25, [3] = 0x2001413d,
        [4] = UINT64_C(0xffff8880003bfa08), [5] = UINT64_C(0xffff888020369700),
        [6] = UINT64_C(0xffff888000554040), [7] = UINT64_C(0x7f1d2c2c7040)},
        .rip = rip, .rflags = 0x202, .defined_flags = 0x5b};
    SkrX64SystemState before = state; SkrX64RunResult result;
    assert(carry_run(&f, base, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 1);
    assert(state.rflags == 0x202 && state.defined_flags == 0x5b);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    /* Exact original CLC/NOP/MOV/ADC bytes with deliberate arithmetic inputs
     * and fixture memory. Incoming CF=1 is cleared; ADC then sets a new CF. */
    state = before; state.registers[0] = 1; state.registers[7] = DATA_VA + 0x40;
    state.rflags = 0x603; state.defined_flags = 127; before = state;
    memset(f.data[0] + 0x40, 0xff, 8);
    assert(carry_run(&f, base, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state.rip == rip + sizeof bytes);
    assert(state.registers[0] == 0 && state.registers[3] == UINT64_MAX);
    assert(state.rflags == 0x657 && state.defined_flags == 127);
    for (unsigned index = 0; index < 16; ++index)
        if (index != 0 && index != 3) assert(state.registers[index] == before.registers[index]);
    for (unsigned byte = 0; byte < 8; ++byte) assert(f.data[0][0x40 + byte] == 0xff);
}
static void fetch_and_prefix_boundaries(SkrX64RunMode mode) {
    Fixture f; init_fixture(&f); f.code[0][PAGE - 1] = 0xf8;
    put_entry(&f, 3, CODE_VA + PAGE, 0);
    SkrX64SystemState state = {.rip = CODE_VA + PAGE - 1, .rflags = carry_rflags(127), .defined_flags = 127};
    SkrX64RunResult result;
    assert(carry_run(&f, CODE_VA, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + PAGE && state.rflags == carry_rflags(126));
    assert(leaf_ad(&f, CODE_VA + PAGE) == 0);
    const uint8_t prefixes[] = {0xf0, 0xf2, 0xf3, 0x66, 0x67, 0x2e, 0x3e, 0x64, 0x65, 0x40, 0x48};
    for (unsigned index = 0; index < sizeof prefixes; ++index) {
        init_fixture(&f); f.code[0][0] = prefixes[index]; f.code[0][1] = 0xf8;
        state = (SkrX64SystemState){.rip = CODE_VA, .rflags = carry_rflags(127), .defined_flags = 127,
            .registers = {[0] = UINT64_MAX, [4] = DATA_VA}};
        SkrX64SystemState before = state;
        assert(carry_run(&f, CODE_VA, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == before.rip && state.rflags == before.rflags);
        assert(state.defined_flags == before.defined_flags && !memcmp(state.registers, before.registers, sizeof state.registers));
    }
    const uint8_t application[] = {0xf8, 0xc3};
    assert(skr_x64_run_code(application, sizeof application, CODE_VA, CODE_VA, 4, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2 && !(result.machine.flags & 1u) && (result.machine.defined_flags & 1u));
}
static void verify(SkrX64RunMode mode) {
    system_flags_and_privilege(mode);
    observed_kernel_window(mode);
    fetch_and_prefix_boundaries(mode);
}
int main(void) {
    exhaustive_usir_flags();
    verify(SKR_X64_RUN_REFERENCE);
    puts("AMD64 CLC kernel witness, 16384 flag states, CPL0/3, ADC carry and fetch/prefix boundaries: PASS (USIR)");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify(SKR_X64_RUN_NATIVE);
        puts("AMD64 CLC kernel witness, preserved flags, ADC carry and fetch/prefix boundaries: PASS (AArch64)");
    }
    return 0;
}
