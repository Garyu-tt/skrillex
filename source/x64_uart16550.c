/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_uart16550.h"

#include <limits.h>

enum {
    UART_RBR_THR_DLL = 0,
    UART_IER_DLM = 1,
    UART_IIR_FCR = 2,
    UART_LCR = 3,
    UART_MCR = 4,
    UART_LSR = 5,
    UART_MSR = 6,
    UART_SCR = 7,
    UART_LCR_DLAB = 0x80,
    UART_LSR_THRE = 0x20,
    UART_LSR_TEMT = 0x40,
    UART_IIR_NO_INTERRUPT = 0x01,
    UART_IIR_FIFO_ENABLED = 0xc0
};

static void increment_saturated(uint64_t *value) {
    if (*value != UINT64_MAX) ++*value;
}

int skr_x64_uart16550_init(SkrX64Uart16550 *uart, uint8_t *tx_data,
                          size_t tx_capacity) {
    if (!uart || (tx_capacity && !tx_data)) return 0;
    const uintptr_t uart_begin = (uintptr_t)uart;
    const uintptr_t tx_begin = (uintptr_t)tx_data;
    if (uart_begin > UINTPTR_MAX - sizeof *uart ||
        (tx_capacity && tx_capacity > (size_t)(UINTPTR_MAX - tx_begin)))
        return 0;
    const uintptr_t uart_end = uart_begin + sizeof *uart;
    const uintptr_t tx_end = tx_begin + tx_capacity;
    if (tx_capacity && uart_begin < tx_end && tx_begin < uart_end) return 0;
    *uart = (SkrX64Uart16550){
        .dll = 1,
        .tx_data = tx_data,
        .tx_capacity = tx_capacity
    };
    return 1;
}

static int owned_port(uint16_t port) {
    return port >= SKR_X64_UART16550_COM1_BASE &&
           (unsigned)(port - SKR_X64_UART16550_COM1_BASE) <
               SKR_X64_UART16550_PORT_COUNT;
}

static uint8_t read_register(const SkrX64Uart16550 *uart, unsigned reg) {
    const int dlab = (uart->lcr & UART_LCR_DLAB) != 0;
    switch (reg) {
        case UART_RBR_THR_DLL:
            return dlab ? uart->dll : 0;
        case UART_IER_DLM:
            return dlab ? uart->dlm : uart->ier;
        case UART_IIR_FCR:
            return (uint8_t)(UART_IIR_NO_INTERRUPT |
                ((uart->fcr & 1u) ? UART_IIR_FIFO_ENABLED : 0));
        case UART_LCR:
            return uart->lcr;
        case UART_MCR:
            return uart->mcr;
        case UART_LSR:
            return UART_LSR_THRE | UART_LSR_TEMT;
        case UART_MSR:
            return 0;
        case UART_SCR:
            return uart->scr;
        default:
            return 0;
    }
}

static void transmit(SkrX64Uart16550 *uart, uint8_t byte) {
    increment_saturated(&uart->tx_total);
    if (uart->tx_length < uart->tx_capacity) {
        uart->tx_data[uart->tx_length++] = byte;
    } else {
        increment_saturated(&uart->tx_dropped);
    }
}

static int write_register(SkrX64Uart16550 *uart, unsigned reg, uint8_t value) {
    const int dlab = (uart->lcr & UART_LCR_DLAB) != 0;
    switch (reg) {
        case UART_RBR_THR_DLL:
            if (dlab) uart->dll = value;
            else transmit(uart, value);
            return 1;
        case UART_IER_DLM:
            if (dlab) uart->dlm = value;
            else uart->ier = (uint8_t)(value & 0x0fu);
            return 1;
        case UART_IIR_FCR:
            uart->fcr = (uint8_t)(value & 0xc9u);
            return 1;
        case UART_LCR:
            uart->lcr = value;
            return 1;
        case UART_MCR:
            uart->mcr = (uint8_t)(value & 0x1fu);
            return 1;
        case UART_SCR:
            uart->scr = value;
            return 1;
        case UART_LSR:
        case UART_MSR:
        default:
            return 0;
    }
}

SkrMachineStatus skr_x64_uart16550_port_io(void *context, uint16_t port,
                                          unsigned width, unsigned write,
                                          uint32_t *value) {
    if (!owned_port(port)) return SKR_MACHINE_UNMAPPED;
    SkrX64Uart16550 *uart = context;
    if (!uart || !value) return SKR_MACHINE_INVALID_ARGUMENT;
    if (width != 1 || write > 1) return SKR_MACHINE_DEVICE_FAULT;

    const unsigned reg = (unsigned)(port - SKR_X64_UART16550_COM1_BASE);
    if (!write) {
        *value = read_register(uart, reg);
        return SKR_MACHINE_OK;
    }

    if (!write_register(uart, reg, (uint8_t)*value))
        return SKR_MACHINE_DEVICE_FAULT;
    return SKR_MACHINE_OK;
}
