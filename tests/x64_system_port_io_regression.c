/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
#include "skrillex/x64_pci_config.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    USER_CS_INDEX = 24,
    USER_SS_INDEX = 32,
    USER_CS = USER_CS_INDEX | 3,
    USER_SS = USER_SS_INDEX | 3,
    GDT_LIMIT = USER_SS_INDEX + 7,
    DX_PORT = 0xcf8,
    IMM_PORT = 0xa5,
    PCI_ADDRESS_PORT = 0xcf8,
    PCI_DATA_PORT = 0xcfc
};

#define CODE_VA UINT64_C(0x0000306600000000)
#define GDT_VA (CODE_VA + PAGE_SIZE)
#define TABLE_PA UINT64_C(0x11000000)
#define CODE_PA UINT64_C(0x21000000)
#define GDT_PA UINT64_C(0x33000000)
#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define INITIAL_RFLAGS \
    (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0xcd5))
#define HIGH_REGISTER UINT64_C(0x91fe263500000000)
#define INITIAL_RAX UINT64_C(0x1122334455667788)
#define READ_VALUE UINT32_C(0xa1b2c3d4)

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t code[PAGE_SIZE];
    uint8_t gdt[PAGE_SIZE];
} Fixture;

typedef struct PortTrace {
    SkrMachineStatus status;
    uint32_t read_value;
    size_t calls;
    uint16_t port;
    unsigned width;
    unsigned write;
    uint32_t incoming_value;
} PortTrace;

typedef struct IoCase {
    uint8_t code[3];
    uint8_t length;
    uint16_t port;
    uint8_t width;
    uint8_t write;
} IoCase;

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1,
    .nx_enabled = 1, .allow_1g_pages = 1
};

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t linear) {
    return TABLE_PA + 3 * PAGE_SIZE + index_offset(linear, 12);
}

static void write64(const SkrMachine *machine, uint64_t address, uint64_t value) {
    assert(skr_machine_write_le(machine, address, 8, value) == SKR_MACHINE_OK);
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, GDT_PA, fixture->gdt, sizeof fixture->gdt,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) ==
           SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE);
    write64(machine, GDT_PA + KERNEL_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + KERNEL_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + USER_CS_INDEX, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + USER_SS_INDEX, STACK_DESCRIPTOR | DESC_DPL3);
}

static void set_code(Fixture *fixture, const uint8_t *code, size_t size) {
    assert(size <= sizeof fixture->code);
    memset(fixture->code, 0, sizeof fixture->code);
    memcpy(fixture->code, code, size);
}

static SkrX64SystemState initial_state(unsigned cpl) {
    SkrX64SystemState state = {
        .rip = CODE_VA,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS : KERNEL_CS,
        .ss = cpl ? USER_SS : KERNEL_SS,
        .segments_loaded = 1,
        .cr2 = UINT64_C(0x1234abcde),
        .segment_bases = {.fs = CODE_VA, .gs = GDT_VA, .kernel_gs = CODE_VA}
    };
    for (size_t reg = 0; reg < sizeof state.registers / sizeof state.registers[0]; ++reg)
        state.registers[reg] = HIGH_REGISTER | reg;
    state.registers[0] = INITIAL_RAX;
    state.registers[2] = HIGH_REGISTER | DX_PORT;
    return state;
}

static void verify_control_state(const SkrX64SystemState *before,
                                 const SkrX64SystemState *after) {
    assert(after->rflags == before->rflags && after->defined_flags == before->defined_flags);
    assert(after->cs == before->cs && after->ss == before->ss && after->cr2 == before->cr2);
    assert(after->segment_bases.fs == before->segment_bases.fs);
    assert(after->segment_bases.gs == before->segment_bases.gs);
    assert(after->segment_bases.kernel_gs == before->segment_bases.kernel_gs);
    assert(after->interrupt_shadow == before->interrupt_shadow);
    assert(after->halted == before->halted);
}

static SkrMachineStatus observe_port(void *context, uint16_t port, unsigned width,
                                     unsigned write, uint32_t *value) {
    PortTrace *trace = context;
    ++trace->calls;
    trace->port = port;
    trace->width = width;
    trace->write = write;
    trace->incoming_value = *value;
    if (!write) *value = trace->read_value;
    return trace->status;
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64PortIo callback, void *context,
                           SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {
            .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1
        },
        .lapic = &fixture->lapic,
        .port_io = callback,
        .port_io_context = context
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, CODE_VA,
                              sizeof fixture->code, state, budget, mode, result);
}

static uint64_t merged_input(uint64_t before, unsigned width, uint32_t value) {
    if (width == 4) return value;
    const uint64_t mask = (UINT64_C(1) << (width * 8u)) - 1;
    return (before & ~mask) | (value & mask);
}

static uint32_t truncated_output(uint64_t value, unsigned width) {
    if (width == 4) return (uint32_t)value;
    return (uint32_t)(value & ((UINT64_C(1) << (width * 8u)) - 1));
}

static void verify_scalar_forms(SkrX64RunMode mode) {
    static const IoCase cases[] = {
        {{0xec}, 1, DX_PORT, 1, 0},
        {{0x66, 0xed}, 2, DX_PORT, 2, 0},
        {{0xed}, 1, DX_PORT, 4, 0},
        {{0xee}, 1, DX_PORT, 1, 1},
        {{0x66, 0xef}, 2, DX_PORT, 2, 1},
        {{0xef}, 1, DX_PORT, 4, 1},
        {{0xe4, IMM_PORT}, 2, IMM_PORT, 1, 0},
        {{0x66, 0xe5, IMM_PORT}, 3, IMM_PORT, 2, 0},
        {{0xe5, IMM_PORT}, 2, IMM_PORT, 4, 0},
        {{0xe6, IMM_PORT}, 2, IMM_PORT, 1, 1},
        {{0x66, 0xe7, IMM_PORT}, 3, IMM_PORT, 2, 1},
        {{0xe7, IMM_PORT}, 2, IMM_PORT, 4, 1}
    };
    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; ++index) {
        Fixture fixture;
        init_fixture(&fixture);
        set_code(&fixture, cases[index].code, cases[index].length);
        PortTrace trace = {.status = SKR_MACHINE_OK, .read_value = READ_VALUE};
        SkrX64SystemState state = initial_state(0);
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, observe_port, &trace, &result) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && result.port_io_accesses == 1);
        assert(result.port_io_status == SKR_MACHINE_OK);
        assert(result.port_io_port == cases[index].port);
        assert(result.port_io_width == cases[index].width);
        assert(!result.mmio_accesses && !result.interrupt_entries && !result.exception_entries);
        assert(state.rip == CODE_VA + cases[index].length && result.guest_pc == state.rip);
        assert(trace.calls == 1 && trace.port == cases[index].port);
        assert(trace.width == cases[index].width && trace.write == cases[index].write);
        uint64_t expected[16];
        memcpy(expected, before.registers, sizeof expected);
        if (cases[index].write)
            assert(trace.incoming_value == truncated_output(before.registers[0],
                                                            cases[index].width));
        else
            expected[0] = merged_input(before.registers[0], cases[index].width,
                                       trace.read_value);
        assert(!memcmp(expected, state.registers, sizeof expected));
        verify_control_state(&before, &state);
    }
}

static void verify_callback_failures(SkrX64RunMode mode) {
    static const IoCase cases[] = {
        {{0x66, 0xed}, 2, DX_PORT, 2, 0},
        {{0xef}, 1, DX_PORT, 4, 1}
    };
    static const SkrMachineStatus failures[] = {
        SKR_MACHINE_UNMAPPED, SKR_MACHINE_DEVICE_FAULT
    };
    for (size_t sample = 0; sample < sizeof failures / sizeof failures[0]; ++sample) {
        for (size_t index = 0; index < sizeof cases / sizeof cases[0]; ++index) {
            Fixture fixture;
            init_fixture(&fixture);
            set_code(&fixture, cases[index].code, cases[index].length);
            PortTrace trace = {.status = failures[sample], .read_value = READ_VALUE};
            SkrX64SystemState state = initial_state(0);
            SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, observe_port, &trace, &result) ==
                   SKR_X64_RUN_PORT_IO_FAULT);
            assert(!result.instructions && !result.port_io_accesses);
            assert(result.port_io_status == failures[sample]);
            assert(result.port_io_port == cases[index].port);
            assert(result.port_io_width == cases[index].width);
            assert(result.guest_pc == before.rip && state.rip == before.rip);
            assert(trace.calls == 1 && trace.port == cases[index].port);
            assert(trace.width == cases[index].width && trace.write == cases[index].write);
            if (cases[index].write)
                assert(trace.incoming_value == truncated_output(before.registers[0],
                                                                cases[index].width));
            assert(!memcmp(before.registers, state.registers, sizeof state.registers));
            verify_control_state(&before, &state);
        }
    }
}

static void verify_missing_bus(SkrX64RunMode mode) {
    static const uint8_t code[] = {0xef};
    Fixture fixture;
    init_fixture(&fixture);
    set_code(&fixture, code, sizeof code);
    SkrX64SystemState state = initial_state(0);
    SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, NULL, NULL, &result) ==
           SKR_X64_RUN_PORT_IO_FAULT);
    assert(!result.instructions && !result.port_io_accesses);
    assert(result.port_io_status == SKR_MACHINE_UNMAPPED);
    assert(result.port_io_port == DX_PORT && result.port_io_width == 4);
    assert(result.guest_pc == before.rip && state.rip == before.rip);
    assert(!memcmp(before.registers, state.registers, sizeof state.registers));
    verify_control_state(&before, &state);
}

static void verify_user_denied(SkrX64RunMode mode) {
    static const uint8_t code[] = {0x66, 0xed};
    Fixture fixture;
    init_fixture(&fixture);
    set_code(&fixture, code, sizeof code);
    PortTrace trace = {.status = SKR_MACHINE_OK, .read_value = READ_VALUE};
    SkrX64SystemState state = initial_state(3);
    SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, observe_port, &trace, &result) ==
           SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!result.instructions && !result.port_io_accesses && !trace.calls);
    assert(result.guest_pc == before.rip && state.rip == before.rip);
    assert(!memcmp(before.registers, state.registers, sizeof state.registers));
    verify_control_state(&before, &state);
}

static void verify_linux_absent_pci_probe(SkrX64RunMode mode) {
    static const uint8_t code[] = {
        0xef,                               /* out dx,eax: CF8 <- 80001000 */
        0x83, 0xe1, 0x02,                   /* and ecx,2 */
        0x8d, 0x91, 0xfc, 0x0c, 0x00, 0x00, /* lea edx,[rcx+0xcfc] */
        0x66, 0xed                          /* in ax,dx: absent vendor/device word */
    };
    Fixture fixture;
    init_fixture(&fixture);
    set_code(&fixture, code, sizeof code);
    SkrX64EmptyPciConfig pci = {0};
    SkrX64SystemState state = initial_state(0);
    state.registers[0] = HIGH_REGISTER | UINT32_C(0x80001000);
    state.registers[1] = HIGH_REGISTER | UINT32_C(3);
    state.registers[2] = HIGH_REGISTER | PCI_ADDRESS_PORT;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 4, mode, skr_x64_empty_pci_config_access,
               &pci, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && result.port_io_accesses == 2);
    assert(result.port_io_status == SKR_MACHINE_OK);
    assert(result.port_io_port == PCI_DATA_PORT + 2 && result.port_io_width == 2);
    assert(pci.address == UINT32_C(0x80001000));
    assert(state.rip == CODE_VA + sizeof code && result.guest_pc == state.rip);
    assert(state.registers[0] == (HIGH_REGISTER | UINT32_C(0x8000ffff)));
    assert(state.registers[1] == 2 && state.registers[2] == PCI_DATA_PORT + 2);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_all(SkrX64RunMode mode) {
    verify_scalar_forms(mode);
    verify_callback_failures(mode);
    verify_missing_bus(mode);
    verify_user_denied(mode);
    verify_linux_absent_pci_probe(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system scalar IN/OUT, precise port faults and absent PCI config: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 system/AArch64 scalar IN/OUT and absent PCI config: PASS");
    }
    return 0;
}
