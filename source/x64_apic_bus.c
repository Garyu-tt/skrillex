/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_apic_bus.h"

#include <string.h>

enum {
    REG_ID = 0x20, REG_VERSION = 0x30, REG_TPR = 0x80, REG_APR = 0x90, REG_PPR = 0xa0,
    REG_EOI = 0xb0, REG_LDR = 0xd0, REG_DFR = 0xe0, REG_SVR = 0xf0, REG_ISR = 0x100,
    REG_TMR = 0x180, REG_IRR = 0x200, REG_ESR = 0x280, REG_ICR_LOW = 0x300,
    REG_ICR_HIGH = 0x310, REG_LVT_TIMER = 0x320, REG_LVT_THERMAL = 0x330,
    REG_LVT_PERF = 0x340, REG_LVT_LINT0 = 0x350, REG_LVT_LINT1 = 0x360,
    REG_LVT_ERROR = 0x370, REG_INITIAL = 0x380, REG_CURRENT = 0x390, REG_DIVIDE = 0x3e0,

    LVT_MASKED = 1u << 16, LVT_PERIODIC = 1u << 17, LVT_MODE = 7u << 8, LVT_EXTINT = 7u << 8,
    SVR_ENABLE = 1u << 8,
    DELIVER_FIXED = 0, DELIVER_LOWEST = 1, DELIVER_NMI = 4, DELIVER_INIT = 5,
    DELIVER_STARTUP = 6,
    VERSION = 0x00050014 /* Integrated APIC, six LVT entries. */
};

static unsigned highest(const uint32_t bits[8]) {
    for (unsigned i = 8; i > 0; --i)
        if (bits[i - 1]) return (i - 1) * 32 + 31u - (unsigned)__builtin_clz(bits[i - 1]);
    return 0;
}

static uint32_t priority(const SkrX64Apic *a) {
    const unsigned active = highest(a->isr) & 0xf0u;
    return (a->tpr & 0xf0u) >= active ? a->tpr : active;
}

static int enabled(const SkrX64Apic *a) { return (a->svr & SVR_ENABLE) != 0; }

static void reset(SkrX64Apic *a) {
    *a = (SkrX64Apic){.svr = 0xff, .dfr = UINT32_MAX, .lvt_timer = LVT_MASKED,
        .lvt_thermal = LVT_MASKED, .lvt_perf = LVT_MASKED, .lvt_lint0 = LVT_MASKED,
        .lvt_lint1 = LVT_MASKED, .lvt_error = LVT_MASKED, .state = SKR_X64_APIC_CPU_WAIT_SIPI};
}

int skr_x64_apic_bus_init(SkrX64ApicBus *bus, unsigned count,
                          const SkrX64InterruptSource *external) {
    if (!bus || !count || count > SKR_X64_APIC_BUS_MAX_CPUS) return 0;
    *bus = (SkrX64ApicBus){.count = count, .external = external};
    for (unsigned i = 0; i < count; ++i) {
        reset(&bus->cpu[i]);
        bus->port[i] = (SkrX64ApicPort){.bus = bus, .cpu = i};
    }
    /* Firmware leaves the boot CPU in virtual-wire mode. */
    bus->cpu[0].state = SKR_X64_APIC_CPU_RUNNING;
    bus->cpu[0].lvt_lint0 = LVT_EXTINT;
    bus->cpu[0].lvt_lint1 = DELIVER_NMI << 8;
    return 1;
}

int skr_x64_apic_bus_raise(SkrX64ApicBus *bus, unsigned cpu, unsigned vector) {
    if (!bus || cpu >= bus->count || vector < 16 || vector > 255 || !enabled(&bus->cpu[cpu]))
        return 0;
    bus->cpu[cpu].irr[vector / 32] |= UINT32_C(1) << (vector % 32);
    return 1;
}

static int addressed(const SkrX64ApicBus *bus, unsigned target, unsigned source,
                     uint32_t low, uint32_t high) {
    const unsigned shorthand = (low >> 18) & 3u, destination = high >> 24;
    if (shorthand == 1) return target == source;
    if (shorthand == 2) return 1;
    if (shorthand == 3) return target != source;
    if (!(low & (1u << 11))) return destination == 0xff || destination == target;
    const unsigned logical = bus->cpu[target].ldr >> 24;
    if (bus->cpu[target].dfr >> 28 == 0xf) return (logical & destination) != 0; /* flat */
    return (logical >> 4) == (destination >> 4) && (logical & destination & 0xfu) != 0;
}

static void send(SkrX64ApicBus *bus, unsigned source, uint32_t low, uint32_t high) {
    const unsigned mode = (low >> 8) & 7u, vector = low & 0xffu;
    for (unsigned target = 0; target < bus->count; ++target) {
        if (!addressed(bus, target, source, low, high)) continue;
        SkrX64Apic *a = &bus->cpu[target];
        switch (mode) {
        case DELIVER_FIXED:
        case DELIVER_LOWEST:
            (void)skr_x64_apic_bus_raise(bus, target, vector);
            if (mode == DELIVER_LOWEST) return;
            break;
        case DELIVER_NMI:
            a->nmi_pending = 1;
            break;
        case DELIVER_INIT:
            /* The level de-assert that follows INIT changes nothing. */
            if (!(low & (1u << 14)) && (low & (1u << 15))) break;
            if (target != 0) reset(a);
            break;
        case DELIVER_STARTUP:
            /* A second SIPI to a started CPU is ignored, as on hardware. */
            if (a->state == SKR_X64_APIC_CPU_WAIT_SIPI) {
                a->state = SKR_X64_APIC_CPU_STARTING;
                a->sipi_vector = (uint8_t)vector;
            }
            break;
        default:
            break;
        }
    }
}

int skr_x64_apic_bus_read(const SkrX64ApicBus *bus, unsigned cpu, unsigned offset,
                          uint32_t *value) {
    if (!bus || !value || cpu >= bus->count || offset & 15u) return 0;
    const SkrX64Apic *a = &bus->cpu[cpu];
    if (offset >= REG_ISR && offset < REG_TMR) *value = a->isr[(offset - REG_ISR) >> 4];
    else if (offset >= REG_TMR && offset < REG_IRR) *value = 0;
    else if (offset >= REG_IRR && offset < REG_ESR) *value = a->irr[(offset - REG_IRR) >> 4];
    else switch (offset) {
    case REG_ID: *value = cpu << 24; break;
    case REG_VERSION: *value = VERSION; break;
    case REG_TPR: *value = a->tpr; break;
    case REG_APR: *value = 0; break;
    case REG_PPR: *value = priority(a); break;
    case REG_LDR: *value = a->ldr; break;
    case REG_DFR: *value = a->dfr; break;
    case REG_SVR: *value = a->svr; break;
    case REG_ESR: *value = a->esr; break;
    case REG_ICR_LOW: *value = a->icr_low; break; /* Delivery status stays idle. */
    case REG_ICR_HIGH: *value = a->icr_high; break;
    case REG_LVT_TIMER: *value = a->lvt_timer; break;
    case REG_LVT_THERMAL: *value = a->lvt_thermal; break;
    case REG_LVT_PERF: *value = a->lvt_perf; break;
    case REG_LVT_LINT0: *value = a->lvt_lint0; break;
    case REG_LVT_LINT1: *value = a->lvt_lint1; break;
    case REG_LVT_ERROR: *value = a->lvt_error; break;
    case REG_INITIAL: *value = a->initial_count; break;
    case REG_CURRENT: *value = a->current_count; break;
    case REG_DIVIDE: *value = a->divide; break;
    default: return 0;
    }
    return 1;
}

int skr_x64_apic_bus_write(SkrX64ApicBus *bus, unsigned cpu, unsigned offset,
                           uint32_t value) {
    if (!bus || cpu >= bus->count || offset & 15u) return 0;
    SkrX64Apic *a = &bus->cpu[cpu];
    switch (offset) {
    case REG_ID: return value == cpu << 24;
    case REG_TPR: a->tpr = value & 0xffu; break;
    case REG_EOI: {
        const unsigned active = highest(a->isr);
        if (active) a->isr[active / 32] &= ~(UINT32_C(1) << (active % 32));
        break;
    }
    case REG_LDR: a->ldr = value & UINT32_C(0xff000000); break;
    case REG_DFR: a->dfr = value | UINT32_C(0x0fffffff); break;
    case REG_SVR: a->svr = value & 0x3ffu; break;
    case REG_ESR: a->esr = 0; break;
    case REG_ICR_LOW:
        a->icr_low = value & ~(1u << 12);
        send(bus, cpu, value, a->icr_high);
        break;
    case REG_ICR_HIGH: a->icr_high = value & UINT32_C(0xff000000); break;
    case REG_LVT_TIMER: a->lvt_timer = value; break;
    case REG_LVT_THERMAL: a->lvt_thermal = value; break;
    case REG_LVT_PERF: a->lvt_perf = value; break;
    case REG_LVT_LINT0: a->lvt_lint0 = value; break;
    case REG_LVT_LINT1: a->lvt_lint1 = value; break;
    case REG_LVT_ERROR: a->lvt_error = value; break;
    case REG_INITIAL:
        a->initial_count = a->current_count = value;
        a->divide_remainder = 0;
        break;
    case REG_DIVIDE: a->divide = value & 0xbu; break;
    default: return 0;
    }
    return 1;
}

void skr_x64_apic_bus_advance(SkrX64ApicBus *bus, uint64_t cycles) {
    for (unsigned i = 0; bus && i < bus->count; ++i) {
        SkrX64Apic *a = &bus->cpu[i];
        if (!a->current_count) continue;
        const unsigned code = (a->divide & 3u) | ((a->divide >> 1) & 4u);
        const uint32_t divisor = code == 7 ? 1u : 2u << code;
        const uint64_t total = cycles + a->divide_remainder;
        uint64_t steps = total / divisor;
        a->divide_remainder = (uint32_t)(total % divisor);
        if (steps < a->current_count) {
            a->current_count -= (uint32_t)steps;
            continue;
        }
        steps -= a->current_count;
        /* Expiries that pile up between two polls coalesce into one request. */
        if (!(a->lvt_timer & LVT_MASKED))
            (void)skr_x64_apic_bus_raise(bus, i, a->lvt_timer & 0xffu);
        a->current_count = a->lvt_timer & LVT_PERIODIC && a->initial_count
            ? a->initial_count - (uint32_t)(steps % a->initial_count) : 0;
    }
}

int skr_x64_apic_bus_take_startup(SkrX64ApicBus *bus, unsigned cpu, uint32_t *address) {
    if (!bus || !address || cpu >= bus->count ||
        bus->cpu[cpu].state != SKR_X64_APIC_CPU_STARTING) return 0;
    bus->cpu[cpu].state = SKR_X64_APIC_CPU_RUNNING;
    *address = (uint32_t)bus->cpu[cpu].sipi_vector << 12;
    return 1;
}

/* The PIC reaches CPU 0 as ExtINT while LINT0 is unmasked, or always while its
 * APIC is software-disabled. */
static int external_open(const SkrX64ApicBus *bus, unsigned cpu) {
    const SkrX64Apic *a = &bus->cpu[cpu];
    return cpu == 0 && bus->external &&
           (!enabled(a) || (!(a->lvt_lint0 & LVT_MASKED) && (a->lvt_lint0 & LVT_MODE) == LVT_EXTINT));
}

int skr_x64_apic_bus_pending(const SkrX64ApicBus *bus, unsigned cpu) {
    if (!bus || cpu >= bus->count) return 0;
    const SkrX64Apic *a = &bus->cpu[cpu];
    if (enabled(a) && (highest(a->irr) & 0xf0u) > (priority(a) & 0xf0u)) return 1;
    uint8_t vector;
    return external_open(bus, cpu) && bus->external->peek(bus->external->context, &vector);
}

static int source_peek(void *context, uint8_t *vector) {
    const SkrX64ApicPort *port = context;
    SkrX64ApicBus *bus = port->bus;
    SkrX64Apic *a = &bus->cpu[port->cpu];
    const unsigned pending = highest(a->irr);
    if (enabled(a) && (pending & 0xf0u) > (priority(a) & 0xf0u)) {
        a->offered_external = 0;
        *vector = (uint8_t)pending;
        return 1;
    }
    if (!external_open(bus, port->cpu) ||
        !bus->external->peek(bus->external->context, vector)) return 0;
    a->offered_external = 1;
    return 1;
}

static int source_accept(void *context, unsigned vector) {
    const SkrX64ApicPort *port = context;
    SkrX64ApicBus *bus = port->bus;
    SkrX64Apic *a = &bus->cpu[port->cpu];
    if (a->offered_external)
        return external_open(bus, port->cpu) &&
               bus->external->accept(bus->external->context, vector);
#ifdef SKR_X64_VCPU_THREADS
    /* Another processor may raise a higher vector between the offer and the
     * acknowledge. The offered vector is already chosen, as on hardware. */
    if (vector > 255 || !(a->irr[vector / 32] & (UINT32_C(1) << (vector % 32))) ||
        (vector & 0xf0u) <= (priority(a) & 0xf0u)) return 0;
#else
    const unsigned pending = highest(a->irr);
    if (!pending || pending != vector || (pending & 0xf0u) <= (priority(a) & 0xf0u)) return 0;
#endif
    a->irr[vector / 32] &= ~(UINT32_C(1) << (vector % 32));
    a->isr[vector / 32] |= UINT32_C(1) << (vector % 32);
    return 1;
}

SkrX64InterruptSource skr_x64_apic_bus_source(SkrX64ApicBus *bus, unsigned cpu) {
    return (SkrX64InterruptSource){.context = &bus->port[cpu],
                                   .peek = source_peek, .accept = source_accept};
}

static int mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    const SkrX64ApicBus *bus = context;
    uint32_t value;
    if (size != 4 || !skr_x64_apic_bus_read(bus, bus->current, (unsigned)offset, &value)) return 0;
    for (unsigned i = 0; i < 4; ++i) bytes[i] = (uint8_t)(value >> (8 * i));
    return 1;
}

static int mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    SkrX64ApicBus *bus = context;
    uint32_t value = 0;
    if (size != 4) return 0;
    for (unsigned i = 0; i < 4; ++i) value |= (uint32_t)bytes[i] << (8 * i);
    return skr_x64_apic_bus_write(bus, bus->current, (unsigned)offset, value);
}

SkrMachineStatus skr_x64_apic_bus_map(SkrX64ApicBus *bus, SkrMachine *machine) {
    if (!bus) return SKR_MACHINE_INVALID_ARGUMENT;
    return skr_machine_map_mmio(machine, SKR_X64_APIC_BUS_BASE, 4096,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE, bus, mmio_read, mmio_write);
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static uint8_t checksum(const uint8_t *p, size_t n) {
    unsigned sum = 0;
    while (n--) sum += *p++;
    return (uint8_t)(0u - sum);
}

size_t skr_x64_mptable_build(uint8_t *out, size_t capacity, uint32_t address,
                             unsigned cpus, uint32_t signature, uint32_t features) {
    const size_t table = 44 + 20u * cpus + 8 + 2 * 8;
    const size_t total = 16 + table;
    if (!out || !cpus || cpus > SKR_X64_APIC_BUS_MAX_CPUS || capacity < total ||
        address & 15u || address >= 0x100000 - total) return 0;
    memset(out, 0, total);
    memcpy(out, "_MP_", 4);
    put32(out + 4, address + 16);
    out[8] = 1;
    out[9] = 4;
    out[10] = checksum(out, 16);

    uint8_t *h = out + 16, *e = h + 44;
    memcpy(h, "PCMP", 4);
    put16(h + 4, (uint32_t)table);
    h[6] = 4;
    memcpy(h + 8, "SKRILLEXSKR-X64     ", 20);
    put16(h + 34, cpus + 3);
    put32(h + 36, (uint32_t)SKR_X64_APIC_BUS_BASE);
    for (unsigned i = 0; i < cpus; ++i, e += 20) {
        e[0] = 0;
        e[1] = (uint8_t)i;
        e[2] = 0x14;
        e[3] = i ? 1 : 3; /* enabled, and CPU 0 is the boot processor */
        put32(e + 4, signature);
        put32(e + 8, features);
    }
    e[0] = 1;
    e[1] = 0;
    memcpy(e + 2, "ISA   ", 6);
    e += 8;
    for (unsigned lint = 0; lint < 2; ++lint, e += 8) {
        e[0] = 4;                /* local interrupt assignment */
        e[1] = lint ? 1 : 3;     /* NMI on LINT1, ExtINT on LINT0 */
        e[6] = 0xff;             /* every local APIC */
        e[7] = (uint8_t)lint;
    }
    h[7] = checksum(h, table);
    return total;
}
