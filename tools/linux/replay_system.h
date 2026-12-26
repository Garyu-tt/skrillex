/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_SYSTEM_H
#define SKR_LINUX_REPLAY_SYSTEM_H
#include "replay_clock.h"
#include "replay_host_clock.h"
#include "replay_stats.h"
#include "skrillex/x64_pci_config.h"
#include "skrillex/x64_uart16550.h"
#include "skrillex/x64_apic_bus.h"
#include "skrillex/linux_direct16.h"

typedef struct ReplayDevices {
    SkrX64Uart16550 uart;
    SkrX64Lapic lapic;
    int (*transmit)(void *, uint8_t);
    void *opaque;
    uint8_t tx;
    SkrX64EmptyPciConfig pci;
    SkrX64Pic8259 pic;
    SkrX64Pit8254 pit;
    SkrX64Rtc rtc;
    SkrX64ApicBus apic; /* Used with ReplayConfig.apic. */
} ReplayDevices;

typedef struct ReplayExecution {
    SkrX64SystemState state;
    SkrX64RunResult result;
    SkrLinuxReplayIdle idle;
    SkrX64RunStatus status;
    uint64_t retired, calls;
    int accounting_fault;
    ReplayStatistics statistics; /* Zero unless the optional callback is set. */
    SkrLinuxReplayClockError clock_error;
    uint64_t host_clock_waits, host_clock_wait_ns;
} ReplayExecution;

typedef struct ReplayConfig {
    uint64_t entry, budget, max_calls, interval;
    int profile16;
    SkrX64RunMode mode;
    int (*receive)(SkrX64Uart16550 *, void *);
    void (*progress)(void *, uint64_t, uint64_t, uint64_t);
    void *context;
    /* Optional serialized host event service. may_wait=0 before a CPU slice,
     * may_wait=1 while an interruptible HLT waits for external I/O. The callback
     * must bound its own wait and return nonzero on success. A NULL callback
     * preserves deterministic replay behavior. No guest pointers are passed. */
    int (*service)(void *, int may_wait);
    void *service_context;
    /* Optional aggregate observations at existing progress boundaries and once
     * at the end. No timing measurements or per-block statistics callbacks. */
    void (*statistics)(void *, const ReplayStatistics *);
    void *statistics_context;
    /* Explicit opt-in; NULL keeps deterministic time and HLT fast-forward. */
    const SkrLinuxReplayHostTimeSource *host_clock;
    /* Retired instructions per device tick with the divided clock; 0 = 8.
     * Deterministic clock only. */
    unsigned cycles_per_tick;
    /* Local APIC of one CPU with its timer, the PIC on LINT0. */
    int apic;
    /* One thread per vCPU (SKR_X64_VCPU_THREADS builds). 0 or 1: one CPU.
     * More needs apic and host_clock. */
    unsigned cpus;
} ReplayConfig;

int replay_devices_init(ReplayDevices *serial,
                        int (*transmit)(void *, uint8_t), void *opaque);
SkrX64MmuConfig replay_paging(int profile16);
int replay_execute(SkrMachine *machine, ReplayDevices *serial,
                   const ReplayConfig *config, ReplayExecution *out);
#endif
