/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_cpuid.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    PROBE_OFFSET = 0xa95,
    KERNEL_CS = 8, KERNEL_SS = 16, USER_CS = 27, USER_SS = 35,
    GDT_LIMIT = 39
};

/* Physical sample 09: Linux 6.12.117 check_x2apic+5, 0f 32 / ECX=1b. */
#define CODE_VA UINT64_C(0xffffffff816cc000)
#define GDT_VA (CODE_VA + PAGE_SIZE)
#define TABLE_PA UINT64_C(0x11000000)
#define CODE_PA UINT64_C(0x21000000)
#define GDT_PA UINT64_C(0x33000000)
#define APIC_MSR UINT32_C(0x1b)
#define APIC_BSP UINT64_C(0x100)
#define APIC_ENABLE UINT64_C(0x800)
#define HIGH_REGISTER UINT64_C(0x91fe263500000000)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | UINT64_C(0xcd5))
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define DPL3 (UINT64_C(3) << 45)

static const SkrX64MmuConfig full_paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1,
    .nx_enabled = 1, .allow_1g_pages = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t code[PAGE_SIZE];
    uint8_t gdt[PAGE_SIZE];
} Fixture;

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static void write64(SkrMachine *machine, uint64_t address, uint64_t value) {
    assert(skr_machine_write_le(machine, address, 8, value) == SKR_MACHINE_OK);
}

static void init_fixture(Fixture *fixture, uint64_t lapic_base) {
    memset(fixture, 0, sizeof *fixture);
    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, GDT_PA, fixture->gdt, sizeof fixture->gdt,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, lapic_base) == SKR_MACHINE_OK);
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | 7); /* Present, write, user. */
    }
    write64(machine, TABLE_PA + 3 * PAGE_SIZE + index_offset(CODE_VA, 12), CODE_PA | 5);
    write64(machine, TABLE_PA + 3 * PAGE_SIZE + index_offset(GDT_VA, 12), GDT_PA | 3);
    write64(machine, GDT_PA + KERNEL_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + KERNEL_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + (USER_CS & ~3), CODE_DESCRIPTOR | DPL3);
    write64(machine, GDT_PA + (USER_SS & ~3), STACK_DESCRIPTOR | DPL3);
}

static SkrX64SystemState initial_state(unsigned cpl, uint32_t msr, uint64_t value) {
    SkrX64SystemState state = {
        .rip = CODE_VA + PROBE_OFFSET, .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS : KERNEL_CS, .ss = cpl ? USER_SS : KERNEL_SS,
        .segments_loaded = 1, .cr2 = UINT64_C(0x1234abcde), .tsc = 99
    };
    for (unsigned reg = 0; reg < 16; ++reg)
        state.registers[reg] = HIGH_REGISTER | reg;
    state.registers[0] = HIGH_REGISTER | (uint32_t)value;
    state.registers[2] = HIGH_REGISTER | (value >> 32);
    state.registers[1] = msr;
    return state;
}

static SkrX64RunStatus run_msr(Fixture *fixture, SkrX64Lapic *lapic,
                               const SkrX64InterruptSource *source,
                               const SkrX64MmuConfig *paging,
                               SkrX64SystemState *state, int write,
                               SkrX64RunMode mode, SkrX64RunResult *result) {
    fixture->code[PROBE_OFFSET] = 0x0f;
    fixture->code[PROBE_OFFSET + 1] = write ? 0x30 : 0x32;
    const SkrX64SystemConfig config = {
        .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS, .gdtr_base = GDT_VA,
                .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1},
        .lapic = lapic, .interrupt_source = source
    };
    return skr_x64_run_system(&fixture->machine, paging, &config, CODE_VA,
                              PAGE_SIZE, state, 1, mode, result);
}

static void verify_cpu(const SkrX64SystemState *before, const SkrX64SystemState *after,
                        const SkrX64RunResult *result, int success, int write,
                        uint64_t value) {
    assert(result->instructions == (size_t)success);
    if (!success) assert(result->interrupt_vector == 13);
    assert(after->rip == before->rip + 2 * success && result->guest_pc == after->rip);
    assert(after->tsc == before->tsc + success);
    assert(after->rflags == before->rflags && after->defined_flags == before->defined_flags);
    assert(after->cs == before->cs && after->ss == before->ss && after->cr2 == before->cr2);
    assert(!result->mmio_accesses && !result->interrupt_entries && !result->exception_entries);
    for (unsigned reg = 0; reg < 16; ++reg) {
        const uint64_t expected = success && !write && reg == 0 ? (uint32_t)value :
                                  success && !write && reg == 2 ? value >> 32 :
                                  before->registers[reg];
        assert(after->registers[reg] == expected);
    }
}

static void read_base(Fixture *fixture, uint64_t expected, SkrX64RunMode mode) {
    SkrX64SystemState state = initial_state(0, APIC_MSR, UINT64_MAX);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    /* This first assertion is the old 2b44 decoder/runtime negative control. */
    assert(run_msr(fixture, &fixture->lapic, NULL, &full_paging, &state, 0,
                   mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.syscall_status == SKR_X64_SYSCALL_OK);
    verify_cpu(&before, &state, &result, 1, 0, expected);
}

static void write_base(Fixture *fixture, uint64_t value, int accept, SkrX64RunMode mode) {
    SkrX64SystemState state = initial_state(0, APIC_MSR, value);
    const SkrX64SystemState before = state;
    unsigned char device_before[sizeof fixture->lapic];
    memcpy(device_before, &fixture->lapic, sizeof device_before);
    SkrX64RunResult result;
    assert(run_msr(fixture, &fixture->lapic, NULL, &full_paging, &state, 1, mode,
                   &result) == (accept ? SKR_X64_RUN_BUDGET_EXHAUSTED : SKR_X64_RUN_INTERRUPT_FAULT));
    assert(result.syscall_status == (accept ? SKR_X64_SYSCALL_OK : SKR_X64_SYSCALL_INVALID_VALUE));
    verify_cpu(&before, &state, &result, accept, 1, value);
    if (!accept) assert(!memcmp(device_before, &fixture->lapic, sizeof device_before));
}

static int idle_peek(void *context, uint8_t *vector) {
    unsigned *calls = context;
    ++*calls;
    (void)vector;
    return 0;
}

static int idle_accept(void *context, unsigned vector) {
    (void)context;
    (void)vector;
    assert(0 && "idle interrupt source cannot accept a vector");
    return 0;
}

static void verify_boundaries(SkrX64RunMode mode) {
    const uint64_t base = SKR_X64_LAPIC_BASE;
    Fixture fixture;
    init_fixture(&fixture, base);
    read_base(&fixture, base | APIC_BSP | APIC_ENABLE, mode);
    assert(fixture.code[PROBE_OFFSET] == 0x0f && fixture.code[PROBE_OFFSET + 1] == 0x32);

    /* Changes to BSP, reserved bits, x2APIC or the actual mapping all refuse. */
    const unsigned refused_bits[] = {0, 7, 8, 9, 10, 12, 32, 51, 52, 63};
    for (size_t i = 0; i < sizeof refused_bits / sizeof refused_bits[0]; ++i)
        write_base(&fixture, (base | APIC_BSP | APIC_ENABLE) ^
                    (UINT64_C(1) << refused_bits[i]), 0, mode);
    write_base(&fixture, 0, 0, mode);
    write_base(&fixture, UINT64_MAX, 0, mode);
    write_base(&fixture, base | APIC_BSP | APIC_ENABLE, 1, mode);
    read_base(&fixture, base | APIC_BSP | APIC_ENABLE, mode);

    for (unsigned write = 0; write <= 1; ++write) {
        SkrX64SystemState state = initial_state(3, APIC_MSR, base | APIC_BSP);
        const SkrX64SystemState before = state;
        unsigned char device_before[sizeof fixture.lapic];
        memcpy(device_before, &fixture.lapic, sizeof device_before);
        SkrX64RunResult result;
        assert(run_msr(&fixture, &fixture.lapic, NULL, &full_paging, &state, write,
                       mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        verify_cpu(&before, &state, &result, 0, write, 0);
        assert(!memcmp(device_before, &fixture.lapic, sizeof device_before));
    }

    unsigned source_calls = 0;
    const SkrX64InterruptSource source = {
        .context = &source_calls, .peek = idle_peek, .accept = idle_accept
    };
    SkrX64Lapic unmapped = {0};
    SkrX64Lapic *absent[] = {NULL, &unmapped};
    for (unsigned owner = 0; owner < 2; ++owner) {
        for (unsigned write = 0; write <= 1; ++write) {
            SkrX64SystemState state = initial_state(0, APIC_MSR, base | APIC_BSP);
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run_msr(&fixture, absent[owner], &source, &full_paging, &state,
                           write, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(result.syscall_status == SKR_X64_SYSCALL_UNKNOWN_MSR);
            verify_cpu(&before, &state, &result, 0, write, 0);
            assert(!unmapped.mapped);
        }
    }
    const uint32_t unsupported_msrs[] = {0x1a, 0x1c, 0x800, 0x830, UINT32_MAX};
    for (size_t i = 0; i < sizeof unsupported_msrs / sizeof unsupported_msrs[0]; ++i) {
        for (unsigned write = 0; write <= 1; ++write) {
            SkrX64SystemState state = initial_state(0, unsupported_msrs[i], 0);
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run_msr(&fixture, &fixture.lapic, NULL, &full_paging, &state,
                           write, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(result.syscall_status == SKR_X64_SYSCALL_UNKNOWN_MSR);
            verify_cpu(&before, &state, &result, 0, write, 0);
        }
    }

    /* The read projects the supplied mapping, including EDX, not FEE00000. */
    init_fixture(&fixture, UINT64_C(0x1fee00000));
    read_base(&fixture, UINT64_C(0x1fee00900), mode);
    for (unsigned write = 0; write <= 1; ++write) {
        SkrX64MmuConfig narrow = full_paging;
        narrow.physical_address_bits = 32;
        SkrX64SystemState state = initial_state(0, APIC_MSR, UINT64_C(0x1fee00900));
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run_msr(&fixture, &fixture.lapic, NULL, &narrow, &state, write,
                       mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(result.syscall_status == SKR_X64_SYSCALL_INVALID_VALUE);
        verify_cpu(&before, &state, &result, 0, write, 0);
    }
    SkrMachine machine = {0};
    SkrX64Lapic invalid = {0};
    assert(skr_x64_lapic_map(&invalid, &machine, UINT64_C(1) << 52) == SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_x64_lapic_map(&invalid, &machine, base + 1) == SKR_MACHINE_INVALID_ARGUMENT);
    assert(!invalid.mapped);
}

static void verify_global_disable(SkrX64RunMode mode) {
    Fixture fixture;
    const uint64_t base = SKR_X64_LAPIC_BASE;
    init_fixture(&fixture, base);
    assert(skr_machine_write_le(&fixture.machine, base + SKR_X64_LAPIC_SVR,
                                4, 0x1ff) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x51));
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x51));
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x61));
    uint8_t vector = 0;
    assert(skr_x64_lapic_peek(&fixture.lapic, &vector) && vector == 0x61);
    const SkrX64Lapic before = fixture.lapic;

    write_base(&fixture, base | APIC_BSP, 1, mode);
    read_base(&fixture, base | APIC_BSP, mode);
    assert(fixture.lapic.svr == before.svr && fixture.lapic.tpr == before.tpr);
    assert(!memcmp(fixture.lapic.irr, before.irr, sizeof before.irr));
    assert(!memcmp(fixture.lapic.isr, before.isr, sizeof before.isr));
    unsigned char disabled[sizeof fixture.lapic];
    memcpy(disabled, &fixture.lapic, sizeof disabled);
    vector = 0xa5;
    assert(!skr_x64_lapic_peek(&fixture.lapic, &vector) && vector == 0xa5);
    assert(!skr_x64_lapic_raise(&fixture.lapic, 0x71));
    assert(!skr_x64_lapic_accept(&fixture.lapic, 0x61));
    const unsigned offsets[] = {SKR_X64_LAPIC_ID, SKR_X64_LAPIC_TPR,
        SKR_X64_LAPIC_SVR, SKR_X64_LAPIC_ISR, SKR_X64_LAPIC_IRR};
    for (size_t i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        uint64_t value = UINT64_MAX;
        assert(skr_machine_read_le(&fixture.machine, base + offsets[i], 4,
                                   &value) == SKR_MACHINE_DEVICE_FAULT);
        assert(value == UINT64_MAX);
    }
    assert(skr_machine_write_le(&fixture.machine, base + SKR_X64_LAPIC_SVR,
                                4, 0x1ff) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_write_le(&fixture.machine, base + SKR_X64_LAPIC_EOI,
                                4, 0) == SKR_MACHINE_DEVICE_FAULT);
    assert(!memcmp(disabled, &fixture.lapic, sizeof disabled));
    write_base(&fixture, base | APIC_BSP | APIC_ENABLE, 0, mode); /* Reset not modeled. */
    write_base(&fixture, base | APIC_BSP, 1, mode); /* Idempotent disable. */

    /* The independent interrupt source (PIC in replay) is still polled. */
    unsigned source_calls = 0;
    const SkrX64InterruptSource source = {
        .context = &source_calls, .peek = idle_peek, .accept = idle_accept
    };
    SkrX64SystemState state = initial_state(0, APIC_MSR, UINT64_MAX);
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
    state.registers[1] |= HIGH_REGISTER; /* Only ECX selects the MSR. */
    const SkrX64SystemState cpu_before = state;
    SkrX64RunResult result;
    assert(run_msr(&fixture, &fixture.lapic, &source, &full_paging, &state, 0,
                   mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    verify_cpu(&cpu_before, &state, &result, 1, 0, base | APIC_BSP);
    assert(source_calls > 0);

    /* Partial xAPIC remains underadvertised; no APIC/x2APIC claim is added. */
    const SkrX64CpuidResult identity = skr_x64_cpuid(&full_paging, 1, 0);
    assert(!(identity.edx & (UINT32_C(1) << 9)));
    assert(!(identity.ecx & (UINT32_C(1) << 21)));
}

static void verify_all(SkrX64RunMode mode) {
    verify_boundaries(mode);
    verify_global_disable(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 APIC_BASE: physical RDMSR witness, owner state, disable and refusals (USIR): PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 APIC_BASE: physical RDMSR witness, owner state, disable and refusals (AArch64): PASS");
    }
    return 0;
}
