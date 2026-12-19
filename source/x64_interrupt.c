/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/x64_interrupt.h"

#include "x64_mmu_internal.h"

#include <string.h>

enum {
    GATE_SIZE = 16,
    GATE_IST = 7u,
    GATE_TYPE_MASK = 0x9fu,
    GATE_PRESENT_INTERRUPT = 0x8eu,
    GATE_PRESENT_TRAP = 0x8fu,
    DESCRIPTOR_SIZE = 8,
    TSS_DESCRIPTOR_SIZE = 16,
    DESCRIPTOR_ACCESS = 5,
    DESCRIPTOR_FLAGS = 6,
    TSS_RSP0_OFFSET = 4,
    TSS_IST1_OFFSET = 36,
    TSS_AVAILABLE = 9u,
    TSS_BUSY = 1u << 1,
    SEG_TYPE = 15u,
    SEG_ACCESSED = 1u << 0,
    SEG_WRITABLE = 1u << 1,
    SEG_CONFORMING = 1u << 2,
    SEG_EXECUTABLE = 1u << 3,
    SEG_CODE_DATA = 1u << 4,
    SEG_DPL_SHIFT = 5,
    SEG_DPL = 3u << SEG_DPL_SHIFT,
    SEG_PRESENT = 1u << 7,
    SEG_LONG = 1u << 5,
    SEG_DEFAULT_BIG = 1u << 6,
    SEG_GRANULARITY = 1u << 7,
    SELECTOR_RPL = 3u,
    SELECTOR_TI = 4u,
    FRAME_RIP = 0,
    FRAME_CS = 8,
    FRAME_RFLAGS = 16,
    FRAME_RSP = 24,
    FRAME_SS = 32,
    FRAME_SIZE = 40,
    FRAME_ERROR_SIZE = 8,
    STACK_ALIGNMENT = 16,
    RFLAGS_TF = 1u << 8,
    RFLAGS_NT = 1u << 14
};

typedef struct RamSpan {
    const uint8_t *source;
    uint8_t *destination;
    size_t size;
} RamSpan;

typedef struct StagedRange {
    RamSpan spans[2]; /* These fields and frames touch at most two base pages. */
    size_t count;
    SkrX64MmuAdUpdates updates;
} StagedRange;

typedef struct StagedDescriptor {
    SkrX64MmuAdUpdates read_updates;
    SkrX64MmuAdUpdates write_updates;
    uint8_t *accessed;
    SkrX64DataDescriptor data;
} StagedDescriptor;

typedef enum SegmentKind {
    SEGMENT_CODE,
    SEGMENT_STACK,
    SEGMENT_DATA
} SegmentKind;

static int canonical_span(uint64_t address, size_t size) {
    if (!size || size - 1 > UINT64_MAX - address) return 0;
    const uint64_t last = address + (size - 1);
    return last <= UINT64_C(0x00007fffffffffff) ||
           address >= UINT64_C(0xffff800000000000);
}

static int valid_rflags(uint64_t rflags, const SkrX64InterruptConfig *config) {
    const uint64_t mask = config->rflags_mask ? config->rflags_mask
                                             : SKR_X64_INTERRUPT_RFLAGS_MASK;
    return (rflags & mask & SKR_X64_INTERRUPT_RFLAGS_FIXED) &&
           !(mask & ~SKR_X64_INTERRUPT_RFLAGS_MASK) && !(rflags & ~mask);
}

static int gdt_selector_at_cpl(uint16_t selector, unsigned cpl, int allow_null) {
    return !(selector & SELECTOR_TI) && (selector & SELECTOR_RPL) == cpl &&
           ((selector & (uint16_t)~SELECTOR_RPL) || (!cpl && allow_null));
}

static int task_gdt_selector(uint16_t selector) {
    return (selector & (uint16_t)~SELECTOR_RPL) && !(selector & SELECTOR_TI);
}

static int valid_selectors(const SkrX64InterruptConfig *config) {
    const unsigned cpl = config->cs & SELECTOR_RPL;
    return (cpl == 0 || (cpl == 3 && config->gdtr_loaded)) &&
           (config->gdtr_loaded || config->cs != config->ss) &&
           gdt_selector_at_cpl(config->cs, cpl, 0) &&
           gdt_selector_at_cpl(config->ss, cpl, 1);
}

static uint64_t load_le(const uint8_t *bytes, unsigned size) {
    uint64_t value = 0;
    for (unsigned i = 0; i < size; ++i)
        value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

static void store_qword(uint8_t *bytes, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
}

static SkrX64InterruptStatus fault_at(SkrX64InterruptResult *result, uint64_t address,
                                     SkrX64InterruptStatus status) {
    result->linear_address = address;
    return status;
}

static SkrX64InterruptStatus stage_range(const SkrMachine *machine,
                                         const SkrX64MmuConfig *paging,
                                         uint64_t address, size_t size, int write,
                                         StagedRange *stage, SkrX64InterruptResult *result) {
    for (size_t offset = 0; offset < size;) {
        const uint64_t linear = address + offset;
        SkrX64MmuResult walk;
        const SkrX64MmuStatus status = skr_x64_mmu_stage_ad(
            machine, paging, linear, write ? SKR_X64_MMU_WRITE : SKR_X64_MMU_READ,
            0, &walk, &stage->updates);
        if (status != SKR_X64_MMU_OK) {
            result->mmu_status = status;
            result->mmu = walk;
            result->machine_status = walk.machine_status;
            if (status == SKR_X64_MMU_PAGE_FAULT)
                return fault_at(result, linear, SKR_X64_INTERRUPT_PAGE_FAULT);
            if (status == SKR_X64_MMU_TABLE_ACCESS || status == SKR_X64_MMU_AD_UPDATE_FAILED)
                return fault_at(result, linear, SKR_X64_INTERRUPT_MACHINE_FAULT);
            return fault_at(result, linear, SKR_X64_INTERRUPT_INVALID_ARGUMENT);
        }

        const uint64_t left = walk.page_size - (linear & (walk.page_size - 1));
        RamSpan span = {.size = left < size - offset ? (size_t)left : size - offset};
        const SkrMachineStatus backing = write
            ? skr_machine_ram_write_span(machine, walk.physical_address,
                                         span.size, &span.destination)
            : skr_machine_ram_span(machine, walk.physical_address, span.size,
                                   SKR_MACHINE_READ, &span.source);
        if (backing != SKR_MACHINE_OK) {
            result->mmu = walk;
            result->machine_status = backing;
            return fault_at(result, linear, SKR_X64_INTERRUPT_MACHINE_FAULT);
        }
        stage->spans[stage->count++] = span;
        offset += span.size;
    }
    return SKR_X64_INTERRUPT_OK;
}

static void overlay_byte(const StagedRange *stage, uint8_t *bytes,
                         const uint8_t *target, uint8_t mask) {
    for (size_t part = 0; part < stage->count; ++part) {
        const RamSpan *span = &stage->spans[part];
        for (size_t offset = 0; offset < span->size; ++offset) {
            if (span->source + offset == target) bytes[offset] |= mask;
        }
        bytes += span->size;
    }
}

static void overlay_walk(const StagedRange *stage, uint8_t *bytes,
                         const SkrX64MmuAdUpdates *updates) {
    for (size_t part = 0; part < stage->count; ++part) {
        const RamSpan *span = &stage->spans[part];
        skr_x64_mmu_overlay_ad(updates, span->source, bytes, span->size);
        bytes += span->size;
    }
}

static void read_staged(const StagedRange *stage, uint8_t *bytes) {
    size_t offset = 0;
    for (size_t part = 0; part < stage->count; ++part) {
        const RamSpan *span = &stage->spans[part];
        memcpy(bytes + offset, span->source, span->size);
        offset += span->size;
    }
    /* A data span may alias a paging entry updated by its own walk. */
    overlay_walk(stage, bytes, &stage->updates);
}

static int valid_descriptor(const uint8_t *bytes, uint16_t selector, SegmentKind kind,
                            unsigned cpl) {
    const unsigned access = bytes[DESCRIPTOR_ACCESS];
    const unsigned flags = bytes[DESCRIPTOR_FLAGS];
    if ((access & (SEG_PRESENT | SEG_CODE_DATA)) != (SEG_PRESENT | SEG_CODE_DATA))
        return 0;
    const unsigned dpl = (access & SEG_DPL) >> SEG_DPL_SHIFT;
    const unsigned rpl = selector & SELECTOR_RPL;
    if (kind == SEGMENT_DATA) {
        /* In a code descriptor, bit 1 enables reads and bit 2 selects conforming code. */
        if (access & SEG_EXECUTABLE) {
            if (!(access & SEG_WRITABLE)) return 0;
            if (access & SEG_CONFORMING) return 1;
        }
        return cpl <= dpl && rpl <= dpl;
    }
    if (dpl != rpl) return 0;
    if (kind == SEGMENT_STACK)
        return (access & (SEG_EXECUTABLE | SEG_WRITABLE)) == SEG_WRITABLE && !(flags & SEG_LONG);
    return (access & (SEG_EXECUTABLE | SEG_CONFORMING)) == SEG_EXECUTABLE &&
           (flags & (SEG_LONG | SEG_DEFAULT_BIG)) == SEG_LONG;
}

static SkrX64InterruptStatus descriptor_address(const SkrX64InterruptConfig *config,
                                                 unsigned offset, size_t size,
                                                 uint64_t *address,
                                                 SkrX64InterruptResult *result) {
    if (!canonical_span(config->gdtr_base, 1) || offset > UINT64_MAX - config->gdtr_base)
        return fault_at(result, config->gdtr_base, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    *address = config->gdtr_base + offset;
    if (offset + size - 1 > config->gdtr_limit)
        return fault_at(result, *address, SKR_X64_INTERRUPT_GDT_LIMIT);
    if (!canonical_span(*address, size))
        return fault_at(result, *address, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    return SKR_X64_INTERRUPT_OK;
}

static SkrX64InterruptStatus stage_descriptor(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              uint16_t selector, SegmentKind kind,
                                              const SkrX64MmuAdUpdates *prior_walk,
                                              const StagedDescriptor *prior_descriptor,
                                              StagedDescriptor *descriptor,
                                              SkrX64InterruptResult *result) {
    const unsigned offset = selector & ~SELECTOR_RPL;
    if (!config->gdtr_loaded || !offset) return SKR_X64_INTERRUPT_OK;
    uint64_t address;
    SkrX64InterruptStatus status = descriptor_address(config, offset, DESCRIPTOR_SIZE,
                                                       &address, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;

    StagedRange read = {0};
    status = stage_range(machine, paging, address, DESCRIPTOR_SIZE, 0, &read, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    uint8_t bytes[DESCRIPTOR_SIZE];
    read_staged(&read, bytes);
    if (prior_walk) overlay_walk(&read, bytes, prior_walk);
    if (prior_descriptor) {
        overlay_walk(&read, bytes, &prior_descriptor->read_updates);
        overlay_walk(&read, bytes, &prior_descriptor->write_updates);
        if (prior_descriptor->accessed)
            overlay_byte(&read, bytes, prior_descriptor->accessed, SEG_ACCESSED);
    }
    if (!valid_descriptor(bytes, selector, kind, config->cs & SELECTOR_RPL))
        return fault_at(result, address, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);

    if (kind == SEGMENT_DATA) {
        const unsigned access = bytes[DESCRIPTOR_ACCESS];
        descriptor->data.base = (uint32_t)load_le(bytes + 2, 3) | ((uint32_t)bytes[7] << 24);
        descriptor->data.supervisor_only = (access & SEG_DPL) != SEG_DPL &&
            (access & (SEG_EXECUTABLE | SEG_CONFORMING)) != (SEG_EXECUTABLE | SEG_CONFORMING);
    }
    descriptor->read_updates = read.updates;
    if (bytes[DESCRIPTOR_ACCESS] & SEG_ACCESSED) return SKR_X64_INTERRUPT_OK;
    /* The implicit Accessed update checks write access to the full descriptor. */
    StagedRange write = {0};
    status = stage_range(machine, paging, address, DESCRIPTOR_SIZE, 1, &write, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    const RamSpan *first = &write.spans[0];
    descriptor->write_updates = write.updates;
    descriptor->accessed = first->size > DESCRIPTOR_ACCESS
                               ? first->destination + DESCRIPTOR_ACCESS
                               : write.spans[1].destination + (DESCRIPTOR_ACCESS - first->size);
    return SKR_X64_INTERRUPT_OK;
}

static void apply_descriptor_accessed(const StagedDescriptor *descriptor) {
    skr_x64_mmu_apply_ad(&descriptor->write_updates);
    if (descriptor->accessed) *descriptor->accessed |= SEG_ACCESSED;
}

static SkrX64InterruptStatus load_segment(const SkrMachine *machine,
                                          const SkrX64MmuConfig *paging,
                                          const SkrX64InterruptConfig *config,
                                          uint16_t selector, SegmentKind kind,
                                          SkrX64DataDescriptor *data,
                                          SkrX64InterruptResult *result) {
    SkrX64InterruptResult local;
    if (!result) result = &local;
    *result = (SkrX64InterruptResult){0};
    if (!machine || !paging || !config || (kind != SEGMENT_DATA && (config->cs & SELECTOR_RPL)))
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    if (kind == SEGMENT_DATA ? (selector & SELECTOR_TI)
                             : !gdt_selector_at_cpl(selector, 0, kind == SEGMENT_STACK))
        return SKR_X64_INTERRUPT_INVALID_DESCRIPTOR;
    StagedDescriptor descriptor = {0};
    if (selector & ~SELECTOR_RPL) {
        if (!config->gdtr_loaded) return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
        const SkrX64InterruptStatus status = stage_descriptor(
            machine, paging, config, selector, kind, NULL, NULL, &descriptor, result);
        if (status != SKR_X64_INTERRUPT_OK) return status;
        skr_x64_mmu_apply_ad(&descriptor.read_updates);
        apply_descriptor_accessed(&descriptor);
    }
    if (data) *data = descriptor.data;
    return SKR_X64_INTERRUPT_OK;
}

SkrX64InterruptStatus skr_x64_interrupt_load_ss(const SkrMachine *machine,
                                                const SkrX64MmuConfig *paging,
                                                const SkrX64InterruptConfig *config,
                                                uint16_t selector,
                                                SkrX64InterruptResult *result) {
    return load_segment(machine, paging, config, selector, SEGMENT_STACK, NULL, result);
}

SkrX64InterruptStatus skr_x64_interrupt_load_cs(const SkrMachine *machine,
                                                const SkrX64MmuConfig *paging,
                                                const SkrX64InterruptConfig *config,
                                                uint16_t selector,
                                                SkrX64InterruptResult *result) {
    return load_segment(machine, paging, config, selector, SEGMENT_CODE, NULL, result);
}

SkrX64InterruptStatus skr_x64_interrupt_load_data_segment(const SkrMachine *machine,
                                                          const SkrX64MmuConfig *paging,
                                                          const SkrX64InterruptConfig *config,
                                                          uint16_t selector,
                                                          SkrX64DataDescriptor *descriptor,
                                                          SkrX64InterruptResult *result) {
    return load_segment(machine, paging, config, selector, SEGMENT_DATA, descriptor, result);
}

SkrX64InterruptStatus skr_x64_interrupt_load_tr(const SkrMachine *machine,
                                                const SkrX64MmuConfig *paging,
                                                const SkrX64InterruptConfig *config,
                                                uint16_t selector,
                                                SkrX64TaskRegister *tr,
                                                SkrX64InterruptResult *result) {
    SkrX64InterruptResult local;
    if (!result) result = &local;
    *result = (SkrX64InterruptResult){0};
    if (!machine || !paging || !config || !tr || !config->gdtr_loaded ||
        (config->cs & SELECTOR_RPL))
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    if (!task_gdt_selector(selector)) return SKR_X64_INTERRUPT_INVALID_DESCRIPTOR;

    uint64_t address;
    SkrX64InterruptStatus status = descriptor_address(config, selector & ~SELECTOR_RPL,
                                                       TSS_DESCRIPTOR_SIZE, &address, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    StagedRange read = {0};
    status = stage_range(machine, paging, address, TSS_DESCRIPTOR_SIZE, 0, &read, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    uint8_t bytes[TSS_DESCRIPTOR_SIZE];
    read_staged(&read, bytes);
    const unsigned access = bytes[DESCRIPTOR_ACCESS];
    const unsigned flags = bytes[DESCRIPTOR_FLAGS];
    if ((access & (SEG_PRESENT | SEG_CODE_DATA | SEG_TYPE)) != (SEG_PRESENT | TSS_AVAILABLE) ||
        (flags & (SEG_LONG | SEG_DEFAULT_BIG)) || load_le(bytes + 12, 4))
        return fault_at(result, address, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);

    const uint64_t base = load_le(bytes + 2, 3) | ((uint64_t)bytes[7] << 24) |
                          (load_le(bytes + 8, 4) << 32);
    if (!canonical_span(base, 1))
        return fault_at(result, address, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    uint32_t limit = (uint32_t)load_le(bytes, 2) | ((flags & 15u) << 16);
    if (flags & SEG_GRANULARITY) limit = (limit << 12) | 0xfffu;

    /* LTR uses a locked read-modify-write on the entire descriptor. */
    StagedRange write = {0};
    status = stage_range(machine, paging, address, TSS_DESCRIPTOR_SIZE, 1, &write, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    const RamSpan *first = &write.spans[0];
    uint8_t *busy = first->size > DESCRIPTOR_ACCESS
                        ? first->destination + DESCRIPTOR_ACCESS
                        : write.spans[1].destination + (DESCRIPTOR_ACCESS - first->size);
    skr_x64_mmu_apply_ad(&read.updates);
    skr_x64_mmu_apply_ad(&write.updates);
    *busy |= TSS_BUSY;
    *tr = (SkrX64TaskRegister){.base = base, .limit = limit, .selector = selector};
    return SKR_X64_INTERRUPT_OK;
}

static SkrX64InterruptStatus stage_tss_stack(const SkrMachine *machine,
                                            const SkrX64MmuConfig *paging,
                                            const SkrX64TaskRegister *tr, unsigned ist,
                                            StagedRange *tss, SkrX64InterruptResult *result) {
    const unsigned offset = ist ? TSS_IST1_OFFSET + (ist - 1) * 8 : TSS_RSP0_OFFSET;
    if (!canonical_span(tr->base, 1) || offset > UINT64_MAX - tr->base)
        return fault_at(result, tr->base, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    const uint64_t address = tr->base + offset;
    if (offset + 7 > tr->limit)
        return fault_at(result, address, SKR_X64_INTERRUPT_TSS_LIMIT);
    if (!canonical_span(address, 8))
        return fault_at(result, address, SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    return stage_range(machine, paging, address, 8, 0, tss, result);
}

enum { ENTRY_FAULT = 1, ENTRY_SOFTWARE = 2 };

static SkrX64InterruptStatus enter_interrupt(const SkrMachine *machine,
                                             const SkrX64MmuConfig *paging,
                                             const SkrX64InterruptConfig *config,
                                             SkrX64InterruptAccept accept,
                                             void *accept_context, unsigned vector,
                                             int entry_flags,
                                             const uint32_t *error_code,
                                             SkrX64InterruptState *state,
                                             SkrX64InterruptResult *result) {
    SkrX64InterruptResult local;
    if (!result) result = &local;
    *result = (SkrX64InterruptResult){0};
    if (!machine || !paging || !config || !state || vector > 255 ||
        !valid_selectors(config) || !canonical_span(state->rip, 1))
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    const int fault_class = entry_flags & ENTRY_FAULT;
#else
    /* Baseline entry only distinguishes faults from external interrupts. */
    const int fault_class = entry_flags;
#endif
    const uint64_t saved_flags = state->rflags | (fault_class ? SKR_X64_INTERRUPT_RFLAGS_RF : 0);
    if (!valid_rflags(saved_flags, config))
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;

    const unsigned gate_offset = vector * GATE_SIZE;
    if (!canonical_span(config->idtr_base, 1) || gate_offset > UINT64_MAX - config->idtr_base)
        return fault_at(result, config->idtr_base, SKR_X64_INTERRUPT_INVALID_GATE);
    const uint64_t gate_address = config->idtr_base + gate_offset;
    if (gate_offset + GATE_SIZE - 1 > config->limit)
        return fault_at(result, gate_address, SKR_X64_INTERRUPT_IDT_LIMIT);
    if (!canonical_span(gate_address, GATE_SIZE))
        return fault_at(result, gate_address, SKR_X64_INTERRUPT_INVALID_GATE);

    StagedRange idt = {0};
    SkrX64InterruptStatus status = stage_range(machine, paging, gate_address, GATE_SIZE,
                                                0, &idt, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    uint8_t gate[GATE_SIZE];
    read_staged(&idt, gate);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    if ((entry_flags & ENTRY_SOFTWARE) &&
        (config->cs & SELECTOR_RPL) > ((gate[5] >> 5) & 3u))
        return fault_at(result, gate_address, SKR_X64_INTERRUPT_INVALID_GATE);
#endif
    const unsigned gate_type = gate[5] & GATE_TYPE_MASK;
    const unsigned ist = gate[4] & GATE_IST;
    const int cpl_change = (config->cs & SELECTOR_RPL) != 0;
    const int switch_stack = cpl_change || ist;
    if ((gate[4] & ~GATE_IST) ||
        (gate_type != GATE_PRESENT_INTERRUPT && gate_type != GATE_PRESENT_TRAP) ||
        load_le(gate + 12, 4) ||
        (switch_stack && (!config->gdtr_loaded || !task_gdt_selector(config->tr.selector))))
        return fault_at(result, gate_address, SKR_X64_INTERRUPT_INVALID_GATE);
    uint16_t target_cs = (uint16_t)load_le(gate + 2, 2);
    if (config->gdtr_loaded) {
        /* In this profile the gate installs CPL0 regardless of its RPL. */
        target_cs &= (uint16_t)~SELECTOR_RPL;
        if (!gdt_selector_at_cpl(target_cs, 0, 0))
            return fault_at(result, gate_address, SKR_X64_INTERRUPT_INVALID_GATE);
    } else if (target_cs != config->cs) {
        return fault_at(result, gate_address, SKR_X64_INTERRUPT_INVALID_GATE);
    }
    const uint64_t target = load_le(gate, 2) | (load_le(gate + 6, 2) << 16) |
                            (load_le(gate + 8, 4) << 32);
    if (!canonical_span(target, 1))
        return fault_at(result, target, SKR_X64_INTERRUPT_INVALID_GATE);

    StagedDescriptor cs = {0};
    status = stage_descriptor(machine, paging, config, target_cs, SEGMENT_CODE,
                              &idt.updates, NULL, &cs, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;

    StagedRange tss = {0};
    uint64_t stack_pointer = state->rsp;
    if (switch_stack) {
        status = stage_tss_stack(machine, paging, &config->tr, ist, &tss, result);
        if (status != SKR_X64_INTERRUPT_OK) return status;
        uint8_t pointer[8];
        read_staged(&tss, pointer);
        overlay_walk(&tss, pointer, &idt.updates);
        overlay_walk(&tss, pointer, &cs.read_updates);
        stack_pointer = load_le(pointer, sizeof(pointer));
    }

    const size_t error_size = error_code ? FRAME_ERROR_SIZE : 0;
    const size_t frame_size = FRAME_SIZE + error_size;
    const uint64_t aligned = stack_pointer & ~(uint64_t)(STACK_ALIGNMENT - 1);
    if (!canonical_span(stack_pointer, 1) || aligned < frame_size)
        return fault_at(result, stack_pointer, SKR_X64_INTERRUPT_INVALID_FRAME);
    const uint64_t frame_address = aligned - frame_size;
    if (!canonical_span(frame_address, frame_size))
        return fault_at(result, frame_address, SKR_X64_INTERRUPT_INVALID_FRAME);
    StagedRange stack = {0};
    status = stage_range(machine, paging, frame_address, frame_size, 1, &stack, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;

    uint8_t frame[FRAME_SIZE + FRAME_ERROR_SIZE];
    if (error_code) store_qword(frame, *error_code);
    uint8_t *saved = frame + error_size;
    store_qword(saved + FRAME_RIP, state->rip);
    store_qword(saved + FRAME_CS, config->cs);
    store_qword(saved + FRAME_RFLAGS, saved_flags);
    store_qword(saved + FRAME_RSP, state->rsp);
    store_qword(saved + FRAME_SS, config->ss);
    if (accept && !accept(accept_context, vector))
        return SKR_X64_INTERRUPT_NOT_PENDING;

    skr_x64_mmu_apply_ad(&idt.updates);
    skr_x64_mmu_apply_ad(&cs.read_updates);
    skr_x64_mmu_apply_ad(&tss.updates);
    skr_x64_mmu_apply_ad(&stack.updates);
    size_t end = frame_size;
    for (size_t i = stack.count; i > 0; --i) {
        const RamSpan *span = &stack.spans[i - 1];
        end -= span->size;
        memcpy(span->destination, frame + end, span->size);
    }
    /* Entry pushes the frame before loading the new CS descriptor. */
    apply_descriptor_accessed(&cs);
    state->rip = target;
    state->rsp = frame_address;
    state->cs = target_cs;
    state->ss = cpl_change ? 0 : config->ss;
    state->rflags &= ~(RFLAGS_TF | RFLAGS_NT | SKR_X64_INTERRUPT_RFLAGS_RF);
    if (gate_type == GATE_PRESENT_INTERRUPT)
        state->rflags &= ~SKR_X64_INTERRUPT_RFLAGS_IF;
    return SKR_X64_INTERRUPT_OK;
}

static int accept_lapic_vector(void *context, unsigned vector) {
    return skr_x64_lapic_accept(context, vector);
}

SkrX64InterruptStatus skr_x64_interrupt_enter(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              unsigned vector,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result) {
    return enter_interrupt(machine, paging, config, NULL, NULL, vector, 0, NULL, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_enter_source(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, const SkrX64InterruptSource *source,
    unsigned vector, SkrX64InterruptState *state, SkrX64InterruptResult *result) {
    if (!source || !source->peek || !source->accept) {
        if (result) *result = (SkrX64InterruptResult){0};
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    }
    return enter_interrupt(machine, paging, config, source->accept, source->context,
                           vector, 0, NULL, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_enter_pending(const SkrMachine *machine,
                                                      const SkrX64MmuConfig *paging,
                                                      const SkrX64InterruptConfig *config,
                                                      SkrX64Lapic *lapic, unsigned vector,
                                                      SkrX64InterruptState *state,
                                                      SkrX64InterruptResult *result) {
    if (!lapic) {
        if (result) *result = (SkrX64InterruptResult){0};
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    }
    return enter_interrupt(machine, paging, config, accept_lapic_vector, lapic,
                           vector, 0, NULL, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_enter_divide_error(const SkrMachine *machine,
                                                           const SkrX64MmuConfig *paging,
                                                           const SkrX64InterruptConfig *config,
                                                           SkrX64InterruptState *state,
                                                           SkrX64InterruptResult *result) {
    return enter_interrupt(machine, paging, config, NULL, NULL,
                           SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR, ENTRY_FAULT, NULL, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_enter_general_protection(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, SkrX64InterruptState *state,
    SkrX64InterruptResult *result) {
    const uint32_t zero = 0;
    return enter_interrupt(machine, paging, config, NULL, NULL, 13u,
                           ENTRY_FAULT, &zero, state, result);
}

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
SkrX64InterruptStatus skr_x64_interrupt_enter_breakpoint(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, SkrX64InterruptState *state,
    SkrX64InterruptResult *result) {
    return enter_interrupt(machine, paging, config, NULL, NULL, 3u,
                           ENTRY_SOFTWARE, NULL, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_enter_x87_fault(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, unsigned vector, SkrX64InterruptState *state,
    SkrX64InterruptResult *result) {
    if (vector != 7u && vector != 12u && vector != 13u && vector != 16u)
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    const uint32_t zero = 0;
    return enter_interrupt(machine, paging, config, NULL, NULL, vector, ENTRY_FAULT,
                           vector == 12u || vector == 13u ? &zero : NULL, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_enter_simd_fault(
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *config, unsigned vector, SkrX64InterruptState *state,
    SkrX64InterruptResult *result) {
    if (vector != 6u && vector != 7u && vector != 13u && vector != 19u)
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    const uint32_t zero = 0;
    return enter_interrupt(machine, paging, config, NULL, NULL, vector, ENTRY_FAULT,
                           vector == 13u ? &zero : NULL, state, result);
}
#endif

SkrX64InterruptStatus skr_x64_interrupt_enter_page_fault(const SkrMachine *machine,
                                                         const SkrX64MmuConfig *paging,
                                                         const SkrX64InterruptConfig *config,
                                                         uint32_t error_code,
                                                         SkrX64InterruptState *state,
                                                         SkrX64InterruptResult *result) {
    const uint32_t supported = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE |
                               SKR_X64_MMU_PF_RESERVED | SKR_X64_MMU_PF_INSTRUCTION |
                               SKR_X64_MMU_PF_USER;
    if ((error_code & ~supported) || ((error_code & SKR_X64_MMU_PF_USER) &&
                                     (!config || (config->cs & SELECTOR_RPL) != 3))) {
        if (result) *result = (SkrX64InterruptResult){0};
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    }
    return enter_interrupt(machine, paging, config, NULL, NULL,
                           SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR,
                           ENTRY_FAULT, &error_code, state, result);
}

SkrX64InterruptStatus skr_x64_interrupt_retfq(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result) {
    SkrX64InterruptResult local;
    if (!result) result = &local;
    *result = (SkrX64InterruptResult){0};
    if (!machine || !paging || !config || !state || !valid_selectors(config) ||
        (config->cs & SELECTOR_RPL) || !config->gdtr_loaded)
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;

    enum { FAR_FRAME_SIZE = 16 };
    if (!canonical_span(state->rsp, FAR_FRAME_SIZE))
        return fault_at(result, state->rsp, SKR_X64_INTERRUPT_INVALID_FRAME);
    StagedRange stack = {0};
    SkrX64InterruptStatus status = stage_range(machine, paging, state->rsp, FAR_FRAME_SIZE,
                                                0, &stack, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    uint8_t frame[FAR_FRAME_SIZE];
    read_staged(&stack, frame);
    const uint16_t selector = (uint16_t)load_le(frame + FRAME_CS, 2);
    if (!gdt_selector_at_cpl(selector, 0, 0))
        return fault_at(result, state->rsp + FRAME_CS, SKR_X64_INTERRUPT_INVALID_FRAME);
    const uint64_t target = load_le(frame + FRAME_RIP, 8);
    if (!canonical_span(target, 1))
        return fault_at(result, target, SKR_X64_INTERRUPT_INVALID_FRAME);

    StagedDescriptor cs = {0};
    status = stage_descriptor(machine, paging, config, selector, SEGMENT_CODE,
                              &stack.updates, NULL, &cs, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    skr_x64_mmu_apply_ad(&stack.updates);
    skr_x64_mmu_apply_ad(&cs.read_updates);
    apply_descriptor_accessed(&cs);
    state->rip = target;
    state->cs = selector;
    state->rsp += FAR_FRAME_SIZE;
    return SKR_X64_INTERRUPT_OK;
}

SkrX64InterruptStatus skr_x64_interrupt_iretq(const SkrMachine *machine,
                                              const SkrX64MmuConfig *paging,
                                              const SkrX64InterruptConfig *config,
                                              SkrX64InterruptState *state,
                                              SkrX64InterruptResult *result) {
    SkrX64InterruptResult local;
    if (!result) result = &local;
    *result = (SkrX64InterruptResult){0};
    if (!machine || !paging || !config || !state || !valid_selectors(config) ||
        (config->cs & SELECTOR_RPL) ||
        !valid_rflags(state->rflags, config))
        return SKR_X64_INTERRUPT_INVALID_ARGUMENT;
    if ((state->rflags & RFLAGS_NT) || !canonical_span(state->rsp, FRAME_SIZE))
        return fault_at(result, state->rsp, SKR_X64_INTERRUPT_INVALID_FRAME);

    StagedRange stack = {0};
    SkrX64InterruptStatus status = stage_range(machine, paging, state->rsp, FRAME_SIZE,
                                                0, &stack, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    uint8_t frame[FRAME_SIZE];
    read_staged(&stack, frame);
    const SkrX64InterruptState restored = {
        .rip = load_le(frame + FRAME_RIP, 8),
        .rsp = load_le(frame + FRAME_RSP, 8),
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        .rflags = load_le(frame + FRAME_RFLAGS, 8) | SKR_X64_INTERRUPT_RFLAGS_FIXED,
#else
        .rflags = load_le(frame + FRAME_RFLAGS, 8),
#endif
        /* The selector loads discard the high 48 bits of their qwords. */
        .cs = (uint16_t)load_le(frame + FRAME_CS, 2),
        .ss = (uint16_t)load_le(frame + FRAME_SS, 2)
    };
    const unsigned return_cpl = restored.cs & SELECTOR_RPL;
    if ((return_cpl != 0 && (return_cpl != 3 || !config->gdtr_loaded)) ||
        !gdt_selector_at_cpl(restored.cs, return_cpl, 0) ||
        (!config->gdtr_loaded && restored.cs != config->cs))
        return fault_at(result, state->rsp + FRAME_CS, SKR_X64_INTERRUPT_INVALID_FRAME);
    if (!gdt_selector_at_cpl(restored.ss, return_cpl, 1) ||
        (!config->gdtr_loaded && restored.ss != config->ss))
        return fault_at(result, state->rsp + FRAME_SS, SKR_X64_INTERRUPT_INVALID_FRAME);
    if (!valid_rflags(restored.rflags, config))
        return fault_at(result, state->rsp + FRAME_RFLAGS, SKR_X64_INTERRUPT_INVALID_FRAME);
    if (!canonical_span(restored.rip, 1))
        return fault_at(result, restored.rip, SKR_X64_INTERRUPT_INVALID_FRAME);
    if (!canonical_span(restored.rsp, 1))
        return fault_at(result, restored.rsp, SKR_X64_INTERRUPT_INVALID_FRAME);

    StagedDescriptor cs = {0}, ss = {0};
    status = stage_descriptor(machine, paging, config, restored.cs, SEGMENT_CODE,
                              &stack.updates, NULL, &cs, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;
    status = stage_descriptor(machine, paging, config, restored.ss, SEGMENT_STACK,
                              &stack.updates, &cs, &ss, result);
    if (status != SKR_X64_INTERRUPT_OK) return status;

    skr_x64_mmu_apply_ad(&stack.updates);
    skr_x64_mmu_apply_ad(&cs.read_updates);
    apply_descriptor_accessed(&cs);
    skr_x64_mmu_apply_ad(&ss.read_updates);
    apply_descriptor_accessed(&ss);
    *state = restored;
    return SKR_X64_INTERRUPT_OK;
}
