/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_PIC8259_H
#define SKRILLEX_X64_PIC8259_H

#include "skrillex/x64_interrupt.h"

#ifdef __cplusplus
extern "C" {
#endif
#define SKR_X64_PIC8259_MASTER_COMMAND UINT16_C(0x20)
#define SKR_X64_PIC8259_MASTER_DATA UINT16_C(0x21)
#define SKR_X64_PIC8259_SLAVE_COMMAND UINT16_C(0xa0)
#define SKR_X64_PIC8259_SLAVE_DATA UINT16_C(0xa1)
#define SKR_X64_PIC8259_MASTER_ELCR UINT16_C(0x4d0)
#define SKR_X64_PIC8259_SLAVE_ELCR UINT16_C(0x4d1)

typedef struct SkrX64Pic8259Chip {
    uint8_t irr;
    uint8_t isr;
    uint8_t imr;
    uint8_t vector_base;
    uint8_t lowest_priority;
    uint8_t init_step;
    uint8_t expect_icw4;
    uint8_t single;
    uint8_t auto_eoi;
    uint8_t read_isr;
} SkrX64Pic8259Chip;

typedef struct SkrX64Pic8259 {
    SkrX64Pic8259Chip master;
    SkrX64Pic8259Chip slave;
    uint16_t line_level;
    uint16_t elcr;
    uint64_t accepted;
} SkrX64Pic8259;

/*
 * Initialize the legacy reset profile: vectors 0x08/0x70, all IRQs masked,
 * fixed priority and edge-triggered inputs. IRQ2 is the internal cascade and
 * cannot be driven through set_irq(). The caller serializes all operations.
 */
void skr_x64_pic8259_init(SkrX64Pic8259 *pic);

/* Drive one ISA IRQ level. Edge inputs latch low-to-high transitions; level
 * inputs remain eligible after EOI while asserted. Returns zero for invalid
 * arguments or the reserved cascade input, without modifying the device. */
int skr_x64_pic8259_set_irq(SkrX64Pic8259 *pic, unsigned irq, unsigned level);

/* Observational priority resolution and transactional acknowledgement. */
int skr_x64_pic8259_peek(const SkrX64Pic8259 *pic, uint8_t *vector);
int skr_x64_pic8259_accept(SkrX64Pic8259 *pic, unsigned vector);

/* Adapter for SkrX64SystemConfig.interrupt_source. */
SkrX64InterruptSource skr_x64_pic8259_source(SkrX64Pic8259 *pic);

/* Exact byte-wide PIC/ELCR port bus. Unowned ports return UNMAPPED. Invalid
 * transactions on an owned port return DEVICE_FAULT without side effects. */
SkrMachineStatus skr_x64_pic8259_port_io(void *context, uint16_t port,
                                        unsigned width, unsigned write,
                                        uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
