/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_APIC_BUS_H
#define SKRILLEX_X64_APIC_BUS_H

/* Local APICs of a multiprocessor guest, their IPI delivery and the MP table
 * that describes them. It is separate from the single-CPU x64_lapic.c profile.
 * The caller serializes every call; a threaded runner needs its own lock. */

#include <stddef.h>
#include <stdint.h>

#include "skrillex/x64_interrupt.h"

#define SKR_X64_APIC_BUS_MAX_CPUS 4u
#define SKR_X64_APIC_BUS_BASE UINT64_C(0xfee00000)

typedef enum SkrX64ApicCpuState {
    SKR_X64_APIC_CPU_RUNNING = 0,
    SKR_X64_APIC_CPU_WAIT_SIPI, /* Reset or after INIT. */
    SKR_X64_APIC_CPU_STARTING   /* SIPI taken; the runner has not consumed it. */
} SkrX64ApicCpuState;

typedef struct SkrX64Apic {
    uint32_t irr[8], isr[8];
    uint32_t tpr, svr, ldr, dfr, esr, icr_low, icr_high;
    uint32_t lvt_timer, lvt_thermal, lvt_perf, lvt_lint0, lvt_lint1, lvt_error;
    uint32_t initial_count, current_count, divide;
    uint32_t divide_remainder;
    unsigned nmi_pending;
    unsigned offered_external; /* The vector last offered came from the PIC. */
    SkrX64ApicCpuState state;
    uint8_t sipi_vector;
} SkrX64Apic;

struct SkrX64ApicBus;

typedef struct SkrX64ApicPort {
    struct SkrX64ApicBus *bus;
    unsigned cpu;
} SkrX64ApicPort;

typedef struct SkrX64ApicBus {
    SkrX64Apic cpu[SKR_X64_APIC_BUS_MAX_CPUS];
    SkrX64ApicPort port[SKR_X64_APIC_BUS_MAX_CPUS];
    unsigned count;
    unsigned current;                    /* CPU whose access MMIO serves. */
    const SkrX64InterruptSource *external; /* The legacy PIC, wired to CPU 0. */
} SkrX64ApicBus;

/* CPU 0 runs; the others wait for INIT and SIPI. Returns 0 for a bad count. */
int skr_x64_apic_bus_init(SkrX64ApicBus *bus, unsigned count,
                          const SkrX64InterruptSource *external);
/* Maps the shared xAPIC page; each access goes to bus->current. */
SkrMachineStatus skr_x64_apic_bus_map(SkrX64ApicBus *bus, SkrMachine *machine);
/* 32-bit register access of one CPU. Returns 0 for an unsupported register. */
int skr_x64_apic_bus_read(const SkrX64ApicBus *bus, unsigned cpu, unsigned offset,
                          uint32_t *value);
int skr_x64_apic_bus_write(SkrX64ApicBus *bus, unsigned cpu, unsigned offset,
                           uint32_t value);
int skr_x64_apic_bus_raise(SkrX64ApicBus *bus, unsigned cpu, unsigned vector);
/* The interrupt source the run loop polls for one CPU. */
SkrX64InterruptSource skr_x64_apic_bus_source(SkrX64ApicBus *bus, unsigned cpu);
/* Whether one CPU has an interrupt to take. Unlike peek it changes nothing. */
int skr_x64_apic_bus_pending(const SkrX64ApicBus *bus, unsigned cpu);
/* Advances every running timer by `cycles` APIC bus cycles. */
void skr_x64_apic_bus_advance(SkrX64ApicBus *bus, uint64_t cycles);
/* Returns 1 once after a SIPI and gives the real-mode start address. */
int skr_x64_apic_bus_take_startup(SkrX64ApicBus *bus, unsigned cpu, uint32_t *address);

/* Intel MultiProcessor 1.4 floating pointer and configuration table, to be
 * written at guest-physical `address` (16-byte aligned, below 1 MiB). No I/O
 * APIC: the PIC stays wired to CPU 0 and the guest keeps `noapic`. Returns the
 * bytes used, or 0 if the arguments or the capacity do not fit. */
size_t skr_x64_mptable_build(uint8_t *out, size_t capacity, uint32_t address,
                             unsigned cpus, uint32_t signature, uint32_t features);

#endif
