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
#define SKR_X64_UART16550_PORT_COUNT 8u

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
} SkrX64Uart16550;

/*
 * Initialize a polling-only COM1 device. The caller owns the optional
 * transcript buffer for the complete device lifetime and serializes all
 * accesses. A nonzero capacity requires a non-NULL buffer. No allocation,
 * host I/O or implicit NUL terminator is used.
 */
int skr_x64_uart16550_init(SkrX64Uart16550 *uart, uint8_t *tx_data,
                          size_t tx_capacity);

/*
 * Exact byte-wide COM1 port bus. THR writes append to the bounded transcript;
 * LSR always advertises THR empty and transmitter empty. The receive side and
 * UART interrupts are intentionally inactive, so IIR reports no pending IRQ.
 * Invalid owned-port transactions fault without changing device or buffer.
 */
SkrMachineStatus skr_x64_uart16550_port_io(void *context, uint16_t port,
                                          unsigned width, unsigned write,
                                          uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
