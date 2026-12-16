/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_UART16550_H
#define SKRILLEX_X64_UART16550_H

#include "skrillex/machine.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_UART16550_COM1_BASE UINT16_C(0x3f8)
#define SKR_X64_UART16550_COM1_IRQ 4u
#define SKR_X64_UART16550_PORT_COUNT 8u
#define SKR_X64_UART16550_FIFO_SIZE 16u
#define SKR_X64_UART16550_LOOP 0x10u
#define SKR_X64_UART16550_TICK_HZ 1193182u

typedef struct SkrX64Uart16550 {
    uint8_t ier;
    uint8_t lcr;
    uint8_t mcr;
    uint8_t scr;
    uint8_t dll;
    uint8_t dlm;
    uint8_t fcr;
    uint8_t *tx_data;
    size_t tx_capacity;
    size_t tx_length;
    uint64_t tx_total;
    uint64_t tx_dropped;
    uint8_t msr; /* Caller-supplied static modem inputs in bits 4..7. */
    uint8_t msr_delta;
    uint8_t rx_fifo[SKR_X64_UART16550_FIFO_SIZE];
    uint8_t rx_head;
    uint8_t rx_ready; /* Unread count, zero when empty. */
    uint32_t rx_idle;
    uint8_t rx_overrun;
    uint8_t thre_pending;
    uint8_t irq_level;
    void (*set_irq)(void *context, unsigned level);
    void *irq_context;
} SkrX64Uart16550;

/*
 * Initialize COM1 in polling mode. The caller owns the optional
 * transcript buffer for the complete device lifetime and serializes all
 * accesses. A nonzero capacity requires a non-NULL buffer. No allocation,
 * host I/O or implicit NUL terminator is used.
 */
int skr_x64_uart16550_init(SkrX64Uart16550 *uart, uint8_t *tx_data,
                          size_t tx_capacity);

/*
 * Enable interrupt identification and route the initial level and subsequent
 * transitions to a serialized, non-reentrant callback. OUT2 gates the wire
 * only. Passing NULL lowers an asserted output and restores polling IIR.
 */
void skr_x64_uart16550_connect_irq(SkrX64Uart16550 *uart,
                                  void (*set_irq)(void *context, unsigned level),
                                  void *context);

/*
 * Offer one terminal byte. Loopback disconnects the external input. A full
 * receive buffer preserves unread bytes and latches OE until an LSR read.
 * Capacity is one byte with FIFOs off and 16 with FCR bit 0 set.
 */
int skr_x64_uart16550_receive(SkrX64Uart16550 *uart, uint8_t byte);

/* Same deterministic input clock as the PIT. Zero means no pending wake. */
void skr_x64_uart16550_advance(SkrX64Uart16550 *uart, uint64_t ticks);
uint64_t skr_x64_uart16550_deadline(const SkrX64Uart16550 *uart);

/*
 * Byte-wide COM1 bus. THR drains synchronously to the terminal or loopback.
 * LSR always advertises THR empty and transmitter empty. An IIR read clears
 * THRE only when it is the identified source. Reading RBR consumes one byte.
 * Invalid owned-port transactions fault without changing device or buffer.
 */
SkrMachineStatus skr_x64_uart16550_port_io(void *context, uint16_t port,
                                          unsigned width, unsigned write,
                                          uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
