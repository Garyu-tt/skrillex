/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_lapic.h"

enum {
    VECTOR_WORDS = 8,
    BITS_PER_WORD = 32,
    MIN_VECTOR = 16,
    MAX_VECTOR = 255,
    PRIORITY_CLASS_MASK = 0xf0,
    VECTOR_MASK = 0xff
};

static unsigned highest_vector(const uint32_t bitmap[VECTOR_WORDS]) {
    for (unsigned index = VECTOR_WORDS; index > 0; --index) {
        uint32_t word = bitmap[index - 1];
        if (!word) continue;
        unsigned vector = (index - 1) * BITS_PER_WORD;
        while (word > 1) {
            word >>= 1;
            ++vector;
        }
        return vector;
    }
    return 0;
}

static uint32_t vector_bit(unsigned vector) {
    return UINT32_C(1) << (vector % BITS_PER_WORD);
}

static uint32_t processor_priority(const SkrX64Lapic *lapic) {
    const unsigned in_service_class = highest_vector(lapic->isr) & PRIORITY_CLASS_MASK;
    /* With equal classes, this model reports the TPR subclass. */
    return (lapic->tpr & PRIORITY_CLASS_MASK) >= in_service_class
               ? lapic->tpr : in_service_class;
}

static int lapic_global_enabled(const SkrX64Lapic *lapic) {
    return lapic && lapic->mapped && (lapic->base_msr & SKR_X64_APIC_BASE_GLOBAL_ENABLE);
}

static int lapic_enabled(const SkrX64Lapic *lapic) {
    return lapic_global_enabled(lapic) && (lapic->svr & SKR_X64_LAPIC_SOFTWARE_ENABLE);
}

int skr_x64_lapic_read_base_msr(const SkrX64Lapic *lapic, uint64_t *value) {
    if (!lapic || !lapic->mapped || !value) return 0;
    *value = lapic->base_msr;
    return 1;
}

int skr_x64_lapic_write_base_msr(SkrX64Lapic *lapic, uint64_t value) {
    if (!lapic || !lapic->mapped ||
        (value & ~SKR_X64_APIC_BASE_GLOBAL_ENABLE) !=
            (lapic->base_msr & ~SKR_X64_APIC_BASE_GLOBAL_ENABLE) ||
        ((value & SKR_X64_APIC_BASE_GLOBAL_ENABLE) && !lapic_global_enabled(lapic)))
        return 0;
    lapic->base_msr = value;
    return 1;
}

int skr_x64_lapic_raise(SkrX64Lapic *lapic, unsigned vector) {
    if (!lapic_enabled(lapic) || vector < MIN_VECTOR || vector > MAX_VECTOR)
        return 0;
    lapic->irr[vector / BITS_PER_WORD] |= vector_bit(vector);
    return 1;
}

int skr_x64_lapic_peek(const SkrX64Lapic *lapic, uint8_t *vector) {
    if (!vector || !lapic_enabled(lapic)) return 0;
    const unsigned pending = highest_vector(lapic->irr);
    const unsigned threshold = processor_priority(lapic) & PRIORITY_CLASS_MASK;
    if ((pending & PRIORITY_CLASS_MASK) <= threshold)
        return 0;
    *vector = (uint8_t)pending;
    return 1;
}

int skr_x64_lapic_accept(SkrX64Lapic *lapic, unsigned vector) {
    uint8_t pending;
    if (!skr_x64_lapic_peek(lapic, &pending) || pending != vector) return 0;
    const unsigned index = vector / BITS_PER_WORD;
    const uint32_t bit = vector_bit(vector);
    lapic->irr[index] &= ~bit;
    lapic->isr[index] |= bit;
    return 1;
}

static int valid_mmio_access(uint64_t offset, size_t size) {
    return size == sizeof(uint32_t) && offset % SKR_X64_LAPIC_REGISTER_STRIDE == 0;
}

static int lapic_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    const SkrX64Lapic *lapic = context;
    if (!lapic_global_enabled(lapic) || !valid_mmio_access(offset, size)) return 0;

    uint32_t value;
    switch (offset) {
        case SKR_X64_LAPIC_ID: value = 0; break;
        case SKR_X64_LAPIC_TPR: value = lapic->tpr; break;
        case SKR_X64_LAPIC_PPR: value = processor_priority(lapic); break;
        case SKR_X64_LAPIC_SVR: value = lapic->svr; break;
        default:
            if (offset >= SKR_X64_LAPIC_ISR && offset < SKR_X64_LAPIC_TMR)
                value = lapic->isr[(offset - SKR_X64_LAPIC_ISR) / SKR_X64_LAPIC_REGISTER_STRIDE];
            else if (offset >= SKR_X64_LAPIC_TMR && offset < SKR_X64_LAPIC_IRR)
                value = 0;
            else if (offset >= SKR_X64_LAPIC_IRR &&
                     offset < SKR_X64_LAPIC_IRR + VECTOR_WORDS * SKR_X64_LAPIC_REGISTER_STRIDE)
                value = lapic->irr[(offset - SKR_X64_LAPIC_IRR) / SKR_X64_LAPIC_REGISTER_STRIDE];
            else
                return 0;
    }

    for (unsigned i = 0; i < sizeof(value); ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
    return 1;
}

static int lapic_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    SkrX64Lapic *lapic = context;
    if (!lapic_global_enabled(lapic) || !valid_mmio_access(offset, size)) return 0;
    uint32_t value = 0;
    for (unsigned i = 0; i < sizeof(value); ++i)
        value |= (uint32_t)bytes[i] << (8 * i);

    switch (offset) {
        case SKR_X64_LAPIC_TPR:
            if (value > VECTOR_MASK) return 0;
            lapic->tpr = value;
            return 1;
        case SKR_X64_LAPIC_SVR:
            if (value > (SKR_X64_LAPIC_SOFTWARE_ENABLE | VECTOR_MASK)) return 0;
            lapic->svr = value;
            return 1;
        case SKR_X64_LAPIC_EOI: {
            if (value) return 0;
            const unsigned active = highest_vector(lapic->isr);
            if (active) lapic->isr[active / BITS_PER_WORD] &= ~vector_bit(active);
            return 1;
        }
        default:
            return 0;
    }
}

SkrMachineStatus skr_x64_lapic_map(SkrX64Lapic *lapic, SkrMachine *machine,
                                   uint64_t base) {
    if (!lapic || lapic->mapped || (base & ~SKR_X64_APIC_BASE_ADDRESS_MASK))
        return SKR_MACHINE_INVALID_ARGUMENT;
    const SkrMachineStatus status = skr_machine_map_mmio(
        machine, base, SKR_X64_LAPIC_BYTES, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
        lapic, lapic_mmio_read, lapic_mmio_write);
    if (status == SKR_MACHINE_OK) {
        *lapic = (SkrX64Lapic){.svr = VECTOR_MASK, .mapped = 1,
            .base_msr = base | SKR_X64_APIC_BASE_BSP | SKR_X64_APIC_BASE_GLOBAL_ENABLE};
    }
    return status;
}
