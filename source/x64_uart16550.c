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
    UART_IER_RX = 0x01,
    UART_IER_THRE = 0x02,
    UART_IER_LINE = 0x04,
    UART_IER_MODEM = 0x08,
    UART_FCR_ENABLE = 0x01,
    UART_FCR_CLEAR_RX = 0x02,
    UART_LCR_DLAB = 0x80,
    UART_MCR_OUT2 = 0x08,
    UART_LSR_DR = 0x01,
    UART_LSR_OE = 0x02,
    UART_LSR_THRE = 0x20,
    UART_LSR_TEMT = 0x40,
    UART_IIR_NO_INTERRUPT = 0x01,
    UART_IIR_THRE = 0x02,
    UART_IIR_RX = 0x04,
    UART_IIR_LINE = 0x06,
    UART_IIR_MODEM = 0x00,
    UART_IIR_TIMEOUT = 0x0c,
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

static unsigned rx_trigger(const SkrX64Uart16550 *uart) {
    static const uint8_t levels[] = {1, 4, 8, 14};
    return (uart->fcr & UART_FCR_ENABLE) ? levels[uart->fcr >> 6] : 1;
}

static uint32_t rx_timeout(const SkrX64Uart16550 *uart) {
    /* Four complete character times. Count half bits to retain 1.5 stops
     * with a five-bit word. The input oscillator is 1.8432 MHz / 16. */
    const unsigned divisor = uart->dll | ((unsigned)uart->dlm << 8);
    if (!divisor) return 0;
    const unsigned bits = 5u + (uart->lcr & 3u);
    const unsigned stops = (uart->lcr & 4u) ? (bits == 5 ? 3u : 4u) : 2u;
    const unsigned halves = 2u * (1u + bits + ((uart->lcr >> 3) & 1u)) + stops;
    const uint64_t ticks = (uint64_t)halves * 2u * divisor * SKR_X64_UART16550_TICK_HZ;
    return (uint32_t)((ticks + 115199u) / 115200u);
}

static uint8_t modem_inputs(const SkrX64Uart16550 *uart) {
    const uint8_t mcr = uart->mcr;
    if (!(mcr & SKR_X64_UART16550_LOOP)) return uart->msr & 0xf0u;
    /* RTS -> CTS, DTR -> DSR, OUT1 -> RI, OUT2 -> DCD. */
    return (uint8_t)(((mcr & 2u) << 3) | ((mcr & 1u) << 5) | ((mcr & 12u) << 4));
}

static uint8_t interrupt_id(const SkrX64Uart16550 *uart) {
    if (!uart->set_irq) return UART_IIR_NO_INTERRUPT;
    if (uart->rx_overrun && (uart->ier & UART_IER_LINE)) return UART_IIR_LINE;
    if (uart->rx_ready && (uart->ier & UART_IER_RX)) {
        if (uart->rx_ready >= rx_trigger(uart)) return UART_IIR_RX;
        const uint32_t limit = rx_timeout(uart);
        if (limit && uart->rx_idle >= limit) return UART_IIR_TIMEOUT;
    }
    if (uart->thre_pending && (uart->ier & UART_IER_THRE)) return UART_IIR_THRE;
    if (uart->msr_delta && (uart->ier & UART_IER_MODEM)) return UART_IIR_MODEM;
    return UART_IIR_NO_INTERRUPT;
}

static unsigned interrupt_level(const SkrX64Uart16550 *uart) {
    return (uart->mcr & UART_MCR_OUT2) && interrupt_id(uart) != UART_IIR_NO_INTERRUPT;
}

static void update_irq(SkrX64Uart16550 *uart) {
    unsigned level = interrupt_level(uart);
    if (level == uart->irq_level) return;
    uart->irq_level = (uint8_t)level;
    if (uart->set_irq) uart->set_irq(uart->irq_context, level);
}

void skr_x64_uart16550_connect_irq(SkrX64Uart16550 *uart,
                                  void (*set_irq)(void *context, unsigned level),
                                  void *context) {
    if (!uart || (uart->set_irq == set_irq && uart->irq_context == context)) return;
    if (uart->set_irq && uart->irq_level) uart->set_irq(uart->irq_context, 0);
    uart->set_irq = set_irq;
    uart->irq_context = context;
    uart->irq_level = (uint8_t)interrupt_level(uart);
    if (set_irq) set_irq(context, uart->irq_level);
}

uint64_t skr_x64_uart16550_deadline(const SkrX64Uart16550 *uart) {
    if (!uart || !uart->set_irq || uart->irq_level || !(uart->mcr & UART_MCR_OUT2) ||
        !(uart->ier & UART_IER_RX) || !uart->rx_ready || uart->rx_ready >= rx_trigger(uart))
        return 0;
    const uint32_t limit = rx_timeout(uart);
    return limit > uart->rx_idle ? limit - uart->rx_idle : 0;
}

void skr_x64_uart16550_advance(SkrX64Uart16550 *uart, uint64_t ticks) {
    if (!uart || !uart->rx_ready || !(uart->fcr & UART_FCR_ENABLE) || !ticks) return;
    uart->rx_idle = ticks >= UINT32_MAX - uart->rx_idle ?
        UINT32_MAX : uart->rx_idle + (uint32_t)ticks;
    update_irq(uart);
}

static int receive_byte(SkrX64Uart16550 *uart, uint8_t byte) {
    const unsigned capacity = (uart->fcr & UART_FCR_ENABLE) ? SKR_X64_UART16550_FIFO_SIZE : 1;
    if (uart->rx_ready >= capacity) {
        uart->rx_overrun = 1;
        return 0;
    }
    uart->rx_fifo[(uart->rx_head + uart->rx_ready) % SKR_X64_UART16550_FIFO_SIZE] = byte;
    ++uart->rx_ready;
    uart->rx_idle = 0;
    return 1;
}

int skr_x64_uart16550_receive(SkrX64Uart16550 *uart, uint8_t byte) {
    if (!uart || (uart->mcr & SKR_X64_UART16550_LOOP)) return 0;
    const int accepted = receive_byte(uart, byte);
    update_irq(uart);
    return accepted;
}

static uint8_t read_register(SkrX64Uart16550 *uart, unsigned reg) {
    const int dlab = (uart->lcr & UART_LCR_DLAB) != 0;
    switch (reg) {
        case UART_RBR_THR_DLL:
            if (dlab) return uart->dll;
            if (!uart->rx_ready) return 0;
            --uart->rx_ready;
            uart->rx_idle = 0;
            const uint8_t byte = uart->rx_fifo[uart->rx_head];
            uart->rx_head = (uint8_t)((uart->rx_head + 1u) % SKR_X64_UART16550_FIFO_SIZE);
            return byte;
        case UART_IER_DLM:
            return dlab ? uart->dlm : uart->ier;
        case UART_IIR_FCR: {
            uint8_t id = interrupt_id(uart);
            if (id == UART_IIR_THRE) uart->thre_pending = 0;
            return (uint8_t)(id |
                ((uart->fcr & UART_FCR_ENABLE) ? UART_IIR_FIFO_ENABLED : 0));
        }
        case UART_LCR:
            return uart->lcr;
        case UART_MCR:
            return uart->mcr;
        case UART_LSR: {
            uint8_t status = UART_LSR_THRE | UART_LSR_TEMT;
            if (uart->rx_ready) status |= UART_LSR_DR;
            if (uart->rx_overrun) status |= UART_LSR_OE;
            uart->rx_overrun = 0;
            return status;
        }
        case UART_MSR: {
            const uint8_t status = modem_inputs(uart) | uart->msr_delta;
            uart->msr_delta = 0;
            return status;
        }
        case UART_SCR:
            return uart->scr;
        default:
            return 0;
    }
}

static void transmit(SkrX64Uart16550 *uart, uint8_t byte) {
    /* THR becomes busy, then drains synchronously. An edge-triggered PIC
     * must see both levels unless a higher-priority source holds IRQ high. */
    uart->thre_pending = 0;
    update_irq(uart);
    increment_saturated(&uart->tx_total);
    if (uart->mcr & SKR_X64_UART16550_LOOP) {
        (void)receive_byte(uart, byte);
    } else if (uart->tx_length < uart->tx_capacity) {
        uart->tx_data[uart->tx_length++] = byte;
    } else {
        increment_saturated(&uart->tx_dropped);
    }
    uart->thre_pending = (uart->ier & UART_IER_THRE) != 0;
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
            else {
                if ((uart->ier ^ value) & UART_IER_THRE)
                    uart->thre_pending = (value & UART_IER_THRE) != 0;
                uart->ier = (uint8_t)(value & 0x0fu);
            }
            return 1;
        case UART_IIR_FCR:
            if ((value & UART_FCR_CLEAR_RX) || ((uart->fcr ^ value) & UART_FCR_ENABLE)) {
                uart->rx_head = uart->rx_ready = 0;
                uart->rx_idle = 0;
            }
            uart->fcr = (uint8_t)(value & 0xc9u);
            return 1;
        case UART_LCR:
            uart->lcr = value;
            return 1;
        case UART_MCR: {
            const uint8_t before = modem_inputs(uart);
            uart->mcr = (uint8_t)(value & 0x1fu);
            const uint8_t after = modem_inputs(uart);
            /* RI only records a trailing edge. Delta bits latch until MSR. */
            uart->msr_delta |= (uint8_t)(((before ^ after) & 0xb0u) >> 4);
            if ((before & 0x40u) && !(after & 0x40u)) uart->msr_delta |= 4;
            return 1;
        }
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
    } else if (!write_register(uart, reg, (uint8_t)*value)) {
        return SKR_MACHINE_DEVICE_FAULT;
    }
    update_irq(uart);
    return SKR_MACHINE_OK;
}
