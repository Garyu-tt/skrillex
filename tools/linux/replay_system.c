/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared by the hosted Linux replay and the freestanding A57 runtime. */
#include "replay_system.h"
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#include "x64_native_fixed_cache.h"
#endif

enum { TABLE = 0x1000, GDT = 0x7000, STACK = 0x8f000, BOOT = 0x90000 };

static void com1_irq(void *context, unsigned level) {
    (void)skr_x64_pic8259_set_irq(context, SKR_X64_UART16550_COM1_IRQ, level);
}

static SkrMachineStatus ports(void *opaque, uint16_t port, unsigned width,
                              unsigned write, uint32_t *value) {
    ReplayDevices *s = opaque;
    SkrMachineStatus device = skr_x64_pic8259_port_io(&s->pic, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_pit8254_port_io(&s->pit, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_rtc_port_io(&s->rtc, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    /* PCI configuration mechanism #1: an empty bus, no fabricated devices.
       The address latch is readable; absent functions return all ones.
       Only aligned, architecturally sized accesses to this window work. */
    if (port == 0xcf8 && width == 4) {
        if (write) s->pci_address = *value & UINT32_C(0x80fffffc);
        else *value = s->pci_address;
        return SKR_MACHINE_OK;
    }
    if ((s->pci_address & UINT32_C(0x80000000)) && port >= 0xcfc && port <= 0xcff &&
        (width == 1 || width == 2 || width == 4) &&
        !(port & (width - 1)) && (unsigned)port + width <= 0xd00) {
        if (!write) *value = UINT32_MAX >> (32 - width * 8);
        return SKR_MACHINE_OK;
    }
    if (width != 1) return SKR_MACHINE_DEVICE_FAULT;
    /* The legacy byte output delay is ordered by the synchronous bus. */
    if (port == 0xed && write) return SKR_MACHINE_OK;
    if (port == 0x80) {
        if (!write) *value = 0;
        return SKR_MACHINE_OK;
    }
    device = skr_x64_uart16550_port_io(&s->uart, port, width, write, value);
    if (device == SKR_MACHINE_UNMAPPED) return SKR_MACHINE_DEVICE_FAULT;
    if (device == SKR_MACHINE_OK && s->uart.tx_length) {
        s->uart.tx_length = 0;
        if (!s->transmit(s->opaque, s->tx)) return SKR_MACHINE_DEVICE_FAULT;
    }
    return device;
}
static int canonical(uint64_t address) {
    return address <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

int replay_devices_init(ReplayDevices *serial,
                        int (*transmit)(void *, uint8_t), void *opaque) {
    if (!serial || !transmit) return 0;
    *serial = (ReplayDevices){.transmit = transmit, .opaque = opaque};
    skr_x64_pic8259_init(&serial->pic);
    if (!skr_x64_uart16550_init(&serial->uart, &serial->tx, 1)) return 0;
    serial->uart.msr = 0xb0;
    skr_x64_uart16550_connect_irq(&serial->uart, com1_irq, &serial->pic);
    skr_x64_pit8254_init(&serial->pit);
    skr_x64_rtc_init(&serial->rtc);
    skr_x64_rtc_advance(&serial->rtc, &serial->pic, 0);
    return 1;
}

SkrX64MmuConfig replay_paging(int profile16) {
    return (SkrX64MmuConfig){
        .cr3 = profile16 ? SKR_LINUX_DIRECT16_PML4 : TABLE,
        .physical_address_bits = 36, .write_protect = 1,
        .nx_enabled = 1, .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE
    };
}

int replay_execute(SkrMachine *machine, ReplayDevices *serial,
                   const ReplayConfig *config, ReplayExecution *out) {
    if (!machine || !serial || !config || !out || !config->budget ||
        !config->max_calls || !serial->transmit) return 0;
    const int profile16 = config->profile16;
    const SkrX64InterruptSource interrupt_source = skr_x64_pic8259_source(&serial->pic);
    const SkrX64MmuConfig paging = replay_paging(profile16);
    if (skr_x64_lapic_map(&serial->lapic, machine, SKR_X64_LAPIC_BASE) != SKR_MACHINE_OK)
        return 0;
    const SkrX64SystemConfig system = {
        .idt = {.cs = 16, .ss = 24, .gdtr_base = profile16 ? SKR_LINUX_DIRECT16_GDT : GDT,
                .gdtr_limit = 31, .gdtr_loaded = 1},
        .lapic = &serial->lapic, .port_io = ports, .port_io_context = serial,
        .interrupt_source = &interrupt_source
    };
    SkrX64SystemState state = {
        .registers = {[4] = profile16 ? SKR_LINUX_DIRECT16_STACK : STACK,
                      [6] = profile16 ? SKR_LINUX_DIRECT16_BOOT_PARAMS : BOOT},
        .rip = config->entry,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    const uint64_t budget = config->budget, max_calls = config->max_calls;
    const uint64_t progress_interval = config->interval;
    int ok = 1;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheSession session = {0};
    if (config->mode != SKR_X64_RUN_NATIVE || !skr_x64_fixed_session_begin(&session))
        return 0;
#endif
    uint64_t total = 0;
    SkrX64RunStatus status = SKR_X64_RUN_INVALID_PC;
    SkrX64RunResult result = {0};
    /* Long REP operations yield after an internal iteration quantum, possibly
       without retiring an instruction. Resume their committed restart state.
       Independently bound runner calls and canonical-half transitions. */
    uint64_t calls = 0, previous_progress = 0;
    SkrLinuxReplayIdle idle = {0};
    unsigned transitions = 0;
    int accounting_fault = 0;
    for (; calls < max_calls && total < budget;) {
        const uint64_t old_rip = state.rip, old_count = state.registers[1];
        const uint64_t start = old_rip >> 63 ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(old_rip)) break;
        if (config->receive && !config->receive(&serial->uart, config->context)) {
            ok = 0;
            break;
        }
        ++calls;
        const uint64_t slice = budget - total < SKR_LINUX_REPLAY_SLICE ?
                               budget - total : SKR_LINUX_REPLAY_SLICE;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        status = skr_x64_fixed_session_run(&session, machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, &result);
#else
        status = skr_x64_run_system(machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, config->mode, &result);
#endif
        if (!skr_linux_replay_commit_slice(&serial->pit, &serial->pic, &total,
                                           budget, slice, &result)) {
            accounting_fault = 1;
            break;
        }
        skr_x64_rtc_advance(&serial->rtc, &serial->pic, result.instructions);
        if (skr_linux_replay_progress_due(previous_progress, total,
                                          progress_interval)) {
            if (config->progress)
                config->progress(config->context, total, calls, state.rip);
            previous_progress = total;
        }
        if (status == SKR_X64_RUN_HALTED && calls < max_calls && total < budget &&
            skr_linux_replay_wake(&serial->pit, &serial->pic, &state, &idle, &serial->rtc))
            continue;
        if (status == SKR_X64_RUN_BUDGET_EXHAUSTED && total < budget) {
            if (result.instructions ||
                (state.rip == old_rip && state.registers[1] < old_count))
                continue;
            break; /* No demonstrated progress; do not spin. */
        }
        if (status == SKR_X64_RUN_INVALID_PC && canonical(state.rip) &&
            ((state.rip >> 63) != (start >> 63)) && result.instructions &&
            ++transitions <= 64) continue;
        break;
    }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    if (!skr_x64_fixed_session_end(&session)) ok = 0;
#endif
    *out = (ReplayExecution){.state = state, .result = result, .idle = idle,
        .status = status, .retired = total, .calls = calls,
        .accounting_fault = accounting_fault};
    return ok;
}
