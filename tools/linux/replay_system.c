/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared by the hosted Linux replay and the freestanding A57 runtime. */
#include "replay_system.h"
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#include "x64_native_fixed_cache.h"
#endif
#ifdef SKR_X64_DISK_CACHE
#include "skrillex/x64_disk_cache.h"
#include <stdio.h>
#include <stdlib.h>

/* SKRILLEX_DBT_CACHE names the file; SKRILLEX_DBT_CACHE_MB bounds it. */
static void dbt_cache_open(void) {
    const char *path = getenv("SKRILLEX_DBT_CACHE"), *megabytes = getenv("SKRILLEX_DBT_CACHE_MB");
    if (!path || !*path) return;
    const unsigned long limit = megabytes ? strtoul(megabytes, NULL, 10) : 0;
    const size_t bytes = limit && limit < 4096 ? (size_t)limit << 20
                                               : SKR_X64_DISK_CACHE_DEFAULT_BYTES;
    if (!skr_x64_disk_cache_open(path, bytes))
        fprintf(stderr, "dbt-cache disabled: cannot use %s\n", path);
}

static void dbt_cache_close(void) {
    SkrX64DiskCacheStats stats;
    skr_x64_disk_cache_close();
    skr_x64_disk_cache_stats(&stats);
    if (getenv("SKRILLEX_DBT_CACHE"))
        fprintf(stderr, "dbt-cache loaded=%llu hits=%llu misses=%llu stored=%llu rejected=%llu "
                "full=%llu bytes=%llu\n", (unsigned long long)stats.loaded,
                (unsigned long long)stats.hits, (unsigned long long)stats.misses,
                (unsigned long long)stats.stored, (unsigned long long)stats.rejected,
                (unsigned long long)stats.full, (unsigned long long)stats.bytes);
}
#endif

enum { TABLE = 0x1000, GDT = 0x7000, STACK = 0x8f000, BOOT = 0x90000 };

static void com1_irq(void *context, unsigned level) {
    (void)skr_x64_pic8259_set_irq(context, SKR_X64_UART16550_COM1_IRQ, level);
}

static SkrMachineStatus port_devices(ReplayDevices *s, uint16_t port, unsigned width,
                                     unsigned write, uint32_t *value);

typedef struct ReplayBus {
    ReplayDevices *devices;
    const SkrX64RunResult *result;
    SkrLinuxReplayClock clock;
    SkrLinuxReplayHostClock host_clock;
    uint64_t slice;
} ReplayBus;

static SkrMachineStatus ports(void *opaque, uint16_t port, unsigned width,
                              unsigned write, uint32_t *value) {
    ReplayBus *bus = opaque;
    ReplayDevices *s = bus->devices;
    /* System calls the bus synchronously before retiring IN/OUT. Charge the
     * preceding instructions to the old device state, including on a fault. */
    const uint64_t retired = bus->result->instructions;
    if (retired < bus->clock.elapsed || retired >= bus->slice)
        return SKR_MACHINE_DEVICE_FAULT;
    if (bus->host_clock.source) {
        uint64_t sampled;
        bus->clock.elapsed = retired;
        if (!skr_linux_replay_host_tsc_read(&bus->host_clock, &sampled))
            return SKR_MACHINE_DEVICE_FAULT;
    } else skr_linux_replay_sync(&bus->clock, retired);
    return port_devices(s, port, width, write, value);
}

/* The port map itself, without time accounting. */
static SkrMachineStatus port_devices(ReplayDevices *s, uint16_t port, unsigned width,
                                     unsigned write, uint32_t *value) {
    SkrMachineStatus device = skr_x64_pic8259_port_io(&s->pic, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_pit8254_port_io(&s->pit, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    device = skr_x64_rtc_port_io(&s->rtc, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    /* The type-1 controller owns the dword latch and enabled data lanes.
     * Legacy byte strobes do not alias that latch. Type 2 is absent. */
    device = skr_x64_empty_pci_config_access(&s->pci, port, width, write, value);
    if (device != SKR_MACHINE_UNMAPPED) return device;
    if (width == 1 && port == 0xcfb && write && *value <= 1)
        return SKR_MACHINE_OK;
    if (width == 1 && (port == 0xcf8 || port == 0xcfa)) {
        if (write && *value) return SKR_MACHINE_DEVICE_FAULT;
        if (!write) *value = 0xff;
        return SKR_MACHINE_OK;
    }
    /* Absent Super I/O index/data pairs and COM2-4 float on byte reads. */
    if (width == 1 && (port == 0x2e || port == 0x2f ||
                       port == 0x4e || port == 0x4f ||
                       (port >= 0x2f8 && port <= 0x2ff) ||
                       (port >= 0x3e8 && port <= 0x3ef) ||
                       (port >= 0x2e8 && port <= 0x2ef))) {
        if (!write) *value = 0xff;
        return SKR_MACHINE_OK;
    }
    /* Absent i8042: bounded legacy probes see open bus, no device or IRQ. */
    if (width == 1 && !write && (port == 0x60 || port == 0x64)) {
        *value = 0xff;
        return SKR_MACHINE_OK;
    }
    /* The absent ISA DMA page register reads as open bus. */
    if (port == 0x87 && width == 1 && !write) {
        *value = 0xff;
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

/* The APIC timer's input clock, in cycles per device tick: about 19 MHz. A
 * guest rejects a timer it calibrates below a few MHz. */
enum { APIC_PER_TICK = 16 };

static void apic_advance(void *context, uint64_t ticks) {
    skr_x64_apic_bus_advance(context, ticks * APIC_PER_TICK);
}
static uint64_t apic_deadline(void *context) {
    const SkrX64Apic *a = &((const SkrX64ApicBus *)context)->cpu[0];
    if (!a->current_count || (a->lvt_timer & (1u << 16))) return 0;
    const unsigned code = (a->divide & 3u) | ((a->divide >> 1) & 4u);
    const uint64_t cycles = (uint64_t)a->current_count * (code == 7 ? 1u : 2u << code) -
                            a->divide_remainder;
    return (cycles + APIC_PER_TICK - 1) / APIC_PER_TICK;
}
static int apic_peek(void *context, SkrX64Pic8259 *pic, uint64_t ticks, uint8_t *vector) {
    SkrX64ApicBus copy = *(const SkrX64ApicBus *)context;
    const SkrX64InterruptSource external = skr_x64_pic8259_source(pic);
    copy.external = &external;
    const SkrX64InterruptSource source = skr_x64_apic_bus_source(&copy, 0);
    copy.port[0].bus = &copy;
    skr_x64_apic_bus_advance(&copy, ticks * APIC_PER_TICK);
    return source.peek(source.context, vector);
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

#ifdef SKR_X64_VCPU_THREADS
#include "replay_smp.h"
#endif

int replay_execute(SkrMachine *machine, ReplayDevices *serial,
                   const ReplayConfig *config, ReplayExecution *out) {
    if (!machine || !serial || !config || !out || !config->budget ||
        !config->max_calls || !serial->transmit ||
        (config->host_clock && (!config->host_clock->now_ns || !config->host_clock->wait_ns))) return 0;
    if (config->cpus > 1) {
#ifdef SKR_X64_VCPU_THREADS
        return smp_execute(machine, serial, config, out);
#else
        return 0;
#endif
    }
    const int profile16 = config->profile16;
    const SkrX64InterruptSource pic_source = skr_x64_pic8259_source(&serial->pic);
    SkrX64InterruptSource interrupt_source = pic_source;
    const SkrX64MmuConfig paging = replay_paging(profile16);
    if (config->apic) {
        if (!skr_x64_apic_bus_init(&serial->apic, 1, &pic_source) ||
            skr_x64_apic_bus_map(&serial->apic, machine) != SKR_MACHINE_OK)
            return 0;
        interrupt_source = skr_x64_apic_bus_source(&serial->apic, 0);
        /* The bus owns the MMIO page; this only answers IA32_APIC_BASE. */
        serial->lapic = (SkrX64Lapic){.mapped = 1,
            .base_msr = SKR_X64_LAPIC_BASE | SKR_X64_APIC_BASE_BSP |
                        SKR_X64_APIC_BASE_GLOBAL_ENABLE};
    } else if (skr_x64_lapic_map(&serial->lapic, machine, SKR_X64_LAPIC_BASE) !=
               SKR_MACHINE_OK) {
        return 0;
    }
    const SkrLinuxReplayApic apic_clock = {.advance = apic_advance,
        .deadline = apic_deadline, .peek = apic_peek, .context = &serial->apic};
    SkrX64RunResult result = {0};
    ReplayBus bus = {.devices = serial, .result = &result,
        .clock = {.pit = &serial->pit, .pic = &serial->pic,
                  .rtc = &serial->rtc, .uart = &serial->uart, .divided = profile16 || config->cycles_per_tick,
                  .cycles_per_tick = config->cycles_per_tick,
                  .apic = config->apic ? &apic_clock : NULL}};
    bus.host_clock = (SkrLinuxReplayHostClock){.source = config->host_clock, .devices = &bus.clock};
    const SkrX64TscClock tsc_clock = {.read = skr_linux_replay_host_tsc_read,
        .write = skr_linux_replay_host_tsc_write, .context = &bus.host_clock};
    const SkrX64SystemConfig system = {
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
        .canonical_pair = !!profile16,
#endif
        .idt = {.cs = 16, .ss = 24, .gdtr_base = profile16 ? SKR_LINUX_DIRECT16_GDT : GDT,
                .gdtr_limit = 31, .gdtr_loaded = 1},
        .lapic = &serial->lapic, .port_io = ports, .port_io_context = &bus,
        .interrupt_source = &interrupt_source,
        .advertise_apic = !!config->apic,
        .tsc_clock = config->host_clock ? &tsc_clock : NULL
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
#ifdef SKR_X64_DISK_CACHE
    dbt_cache_open();
#endif
    uint64_t total = 0;
    SkrX64RunStatus status = SKR_X64_RUN_INVALID_PC;
    /* Long REP operations yield after an internal iteration quantum, possibly
       without retiring an instruction. Resume their committed restart state.
       Independently bound runner calls and canonical-half transitions. */
    uint64_t calls = 0, previous_progress = 0;
    SkrLinuxReplayIdle idle = {0};
    unsigned transitions = 0;
    int accounting_fault = 0;
    ReplayStatistics statistics = {0};
    for (; calls < max_calls && total < budget;) {
        const uint64_t old_rip = state.rip, old_count = state.registers[1];
        const uint64_t start = old_rip >> 63 ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(old_rip)) break;
        if (config->service && !config->service(config->service_context, 0)) {
            ok = 0;
            break;
        }
        if (config->receive && !config->receive(&serial->uart, config->context)) {
            ok = 0;
            break;
        }
        ++calls;
        const uint64_t slice = budget - total < SKR_LINUX_REPLAY_SLICE ?
                               budget - total : SKR_LINUX_REPLAY_SLICE;
        bus.slice = slice;
        bus.clock.elapsed = 0;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        status = skr_x64_fixed_session_run(&session, machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, &result);
#else
        status = skr_x64_run_system(machine, &paging, &system, start,
                    (size_t)(UINT64_C(1) << 47), &state, (size_t)slice, config->mode, &result);
#endif
        if (config->statistics) replay_stats_accumulate(&statistics, &result);
        const int accounted = config->host_clock ?
            result.instructions >= bus.clock.elapsed && result.instructions <= slice &&
                skr_linux_replay_account(&total, budget, result.instructions) :
            skr_linux_replay_commit_slice(&bus.clock, &total, budget, slice, &result);
        if (!accounted) {
            accounting_fault = 1;
            break;
        }
        if (skr_linux_replay_progress_due(previous_progress, total,
                                          progress_interval)) {
            if (config->progress)
                config->progress(config->context, total, calls, state.rip);
            if (config->statistics) {
                replay_stats_snapshot(&statistics, total, calls, state.rip, status, 0, 0);
                config->statistics(config->statistics_context, &statistics);
            }
            previous_progress = total;
        }
        if (status == SKR_X64_RUN_HALTED) {
            const int room = calls < max_calls && total < budget;
            if (config->host_clock) {
                if (!state.halted || state.interrupt_shadow ||
                    !(state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF)) break;
                if (!room) { status = SKR_X64_RUN_BUDGET_EXHAUSTED; break; }
                const int wake = skr_linux_replay_host_wait(&bus.host_clock, &state, &idle);
                if (wake < 0) { status = SKR_X64_RUN_CLOCK_FAULT; break; }
                if (wake) continue;
                break;
            }
            const int external_wait = config->service && state.halted &&
                !state.interrupt_shadow && (state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF);
            if (room && external_wait && !config->service(config->service_context, 1)) {
                ok = 0;
                break;
            }
            if (!skr_linux_replay_clock_wake(&bus.clock, &state, room ? &idle : NULL)) {
                /* External sockets can become ready without a virtual timer.
                 * Retry only an interruptible HLT, bounded by the existing
                 * call ceiling. Do not invent retired instructions or ticks. */
                if (external_wait && room) continue;
                if (external_wait && !room) status = SKR_X64_RUN_BUDGET_EXHAUSTED;
                break;
            }
            if (room) continue;
            /* The CPU is halted, but only the replay cap prevented wakeup.
             * Preserve the architectural state and raw result for inspection. */
            status = SKR_X64_RUN_BUDGET_EXHAUSTED;
            break;
        }
        if (status == SKR_X64_RUN_BUDGET_EXHAUSTED && total < budget) {
            if (result.instructions ||
                (state.rip == old_rip && state.registers[1] < old_count))
                continue;
            break; /* No demonstrated progress; do not spin. */
        }
        /* A paired system never needs to retry an invalid fetch. Only
         * the original single-window runner may signal a window exit. */
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
        if (system.canonical_pair && status == SKR_X64_RUN_INVALID_PC) break;
#endif
        if (status == SKR_X64_RUN_INVALID_PC && canonical(state.rip) &&
            ((state.rip >> 63) != (start >> 63)) &&
            /* A guest that reaches userspace crosses halves on every system
             * call, and a user instruction that faults leaves with nothing
             * retired. With --apic it is booted that far; max_calls bounds it. */
            (config->apic || (result.instructions && ++transitions <= 64))) continue;
        break;
    }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    if (!skr_x64_fixed_session_end(&session)) ok = 0;
#endif
#ifdef SKR_X64_DISK_CACHE
    dbt_cache_close();
#endif
    if (config->statistics) {
        replay_stats_snapshot(&statistics, total, calls, state.rip, status, 1,
                              (unsigned)accounting_fault);
        config->statistics(config->statistics_context, &statistics);
    }
    *out = (ReplayExecution){.state = state, .result = result, .idle = idle,
        .status = status, .retired = total, .calls = calls,
        .accounting_fault = accounting_fault, .statistics = statistics,
        .clock_error = bus.host_clock.error, .host_clock_waits = bus.host_clock.waits,
        .host_clock_wait_ns = bus.host_clock.wait_ns};
    return ok;
}
