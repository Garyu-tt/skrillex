/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_uart16550.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t read_port(SkrX64Uart16550 *uart, unsigned offset) {
    uint32_t value = UINT32_C(0xa5a5a5a5);
    assert(skr_x64_uart16550_port_io(
        uart, (uint16_t)(SKR_X64_UART16550_COM1_BASE + offset),
        1, 0, &value) == SKR_MACHINE_OK);
    assert(value <= UINT8_MAX);
    return (uint8_t)value;
}

static void write_port(SkrX64Uart16550 *uart, unsigned offset, uint8_t byte) {
    uint32_t value = byte;
    assert(skr_x64_uart16550_port_io(
        uart, (uint16_t)(SKR_X64_UART16550_COM1_BASE + offset),
        1, 1, &value) == SKR_MACHINE_OK);
}

static void test_polling_console(void) {
    uint8_t transcript[4] = {0xcc, 0xcc, 0xcc, 0xcc};
    SkrX64Uart16550 uart;
    assert(skr_x64_uart16550_init(&uart, transcript, sizeof transcript));
    assert(read_port(&uart, 5) == 0x60);
    assert(read_port(&uart, 2) == 0x01);

    write_port(&uart, 3, 0x03);
    write_port(&uart, 2, 0x07);
    assert(read_port(&uart, 2) == 0xc1);
    write_port(&uart, 1, 0x0f);
    write_port(&uart, 4, 0x0b);
    write_port(&uart, 7, 0x5a);
    assert(read_port(&uart, 1) == 0x0f);
    assert(read_port(&uart, 3) == 0x03);
    assert(read_port(&uart, 4) == 0x0b);
    assert(read_port(&uart, 7) == 0x5a);

    static const uint8_t text[] = {'O', 'K', '\r', '\n', '!'};
    for (size_t i = 0; i < sizeof text; ++i) write_port(&uart, 0, text[i]);
    assert(uart.tx_total == 5 && uart.tx_length == 4 && uart.tx_dropped == 1);
    assert(!memcmp(transcript, "OK\r\n", 4));
    assert(read_port(&uart, 0) == 0);
    assert(read_port(&uart, 6) == 0);
}

static void test_divisor_and_atomic_faults(void) {
    uint8_t transcript[2] = {0x11, 0x22};
    SkrX64Uart16550 uart;
    assert(skr_x64_uart16550_init(&uart, transcript, sizeof transcript));
    write_port(&uart, 3, 0x83);
    write_port(&uart, 0, 0x34);
    write_port(&uart, 1, 0x12);
    assert(read_port(&uart, 0) == 0x34 && read_port(&uart, 1) == 0x12);
    assert(!uart.tx_total && !uart.tx_length);
    write_port(&uart, 3, 0x03);
    write_port(&uart, 0, 'A');
    assert(uart.tx_total == 1 && uart.tx_length == 1 && transcript[0] == 'A');

    SkrX64Uart16550 before = uart;
    uint8_t bytes_before[sizeof transcript];
    memcpy(bytes_before, transcript, sizeof transcript);
    uint32_t value = 0x99;
    assert(skr_x64_uart16550_port_io(&uart,
        SKR_X64_UART16550_COM1_BASE + 5, 1, 1, &value) ==
        SKR_MACHINE_DEVICE_FAULT);
    assert(!memcmp(&uart, &before, sizeof uart));
    assert(!memcmp(transcript, bytes_before, sizeof transcript));
    assert(skr_x64_uart16550_port_io(&uart,
        SKR_X64_UART16550_COM1_BASE, 2, 1, &value) ==
        SKR_MACHINE_DEVICE_FAULT);
    assert(!memcmp(&uart, &before, sizeof uart));
    assert(!memcmp(transcript, bytes_before, sizeof transcript));
    assert(skr_x64_uart16550_port_io(&uart, 0x2f8, 1, 0, &value) ==
        SKR_MACHINE_UNMAPPED);
}

static void test_initialization_contract(void) {
    SkrX64Uart16550 uart;
    memset(&uart, 0xa5, sizeof uart);
    SkrX64Uart16550 before = uart;
    assert(!skr_x64_uart16550_init(NULL, NULL, 0));
    assert(!skr_x64_uart16550_init(&uart, NULL, 1));
    assert(!memcmp(&uart, &before, sizeof uart));
    assert(!skr_x64_uart16550_init(
        &uart, (uint8_t *)&uart + 1, sizeof uart - 1));
    assert(!memcmp(&uart, &before, sizeof uart));
    assert(!skr_x64_uart16550_init(
        &uart, (uint8_t *)(uintptr_t)(UINTPTR_MAX - 1u), 3));
    assert(!memcmp(&uart, &before, sizeof uart));
    assert(skr_x64_uart16550_init(&uart, NULL, 0));
    uint32_t value = 'X';
    assert(skr_x64_uart16550_port_io(
        &uart, SKR_X64_UART16550_COM1_BASE, 1, 1, &value) == SKR_MACHINE_OK);
    assert(uart.tx_total == 1 && uart.tx_dropped == 1 && !uart.tx_length);
}

typedef struct IrqTrace {
    unsigned calls, rising, level;
} IrqTrace;

static void observe_irq(void *context, unsigned level) {
    IrqTrace *trace = context;
    assert(level <= 1 && (!trace->calls || level != trace->level));
    ++trace->calls;
    trace->level = level;
    trace->rising += level;
}

static void test_tx_edges(void) {
    IrqTrace line = {0};
    uint8_t transcript[2] = {0};
    SkrX64Uart16550 uart;
    assert(skr_x64_uart16550_init(&uart, transcript, sizeof transcript));
    skr_x64_uart16550_connect_irq(&uart, observe_irq, &line);
    assert(line.calls == 1 && !line.level);

    /* OUT2 only gates the wire. Rewriting IER must not rearm an acknowledged THRE. */
    write_port(&uart, 1, 0x02);
    assert(!line.level && read_port(&uart, 2) == 0x02);
    write_port(&uart, 1, 0x02);
    assert(read_port(&uart, 2) == 0x01);
    write_port(&uart, 4, 0x0b);
    write_port(&uart, 1, 0x05);
    write_port(&uart, 1, 0x07);
    assert(line.level && line.rising == 1);
    skr_x64_uart16550_connect_irq(&uart, observe_irq, &line);
    assert(line.level && line.rising == 1);
    assert(read_port(&uart, 5) == 0x60 && line.level);
    write_port(&uart, 0, 'A'); /* low/high even before IIR acknowledgement */
    assert(line.rising == 2 && line.level);
    write_port(&uart, 4, 0x03);
    assert(!line.level);
    write_port(&uart, 4, 0x0b);
    assert(line.level && line.rising == 3);
    assert(read_port(&uart, 2) == 0x02 && !line.level);
    assert(read_port(&uart, 2) == 0x01);
    write_port(&uart, 3, 0x80);
    write_port(&uart, 0, 0x42);
    write_port(&uart, 1, 0x02);
    assert(!line.level && uart.tx_total == 1);
    write_port(&uart, 3, 0x03);
    write_port(&uart, 0, 'B');
    assert(line.level && line.rising == 4);
    write_port(&uart, 1, 0x05);
    assert(!line.level && read_port(&uart, 2) == 1);
    write_port(&uart, 1, 0x07);
    assert(line.level && line.rising == 5);
    write_port(&uart, 0, 'C');
    assert(line.level && line.rising == 6);
    assert(!memcmp(transcript, "AB", 2) && uart.tx_total == 3 && uart.tx_dropped == 1);
    skr_x64_uart16550_connect_irq(&uart, NULL, NULL);
    assert(!line.level && read_port(&uart, 2) == 1);
    write_port(&uart, 0, 'D');
    assert(line.rising == 6 && read_port(&uart, 2) == 1);
}

static void test_receiver_and_priority(void) {
    SkrX64Uart16550 uart;
    IrqTrace line = {0};
    assert(skr_x64_uart16550_init(&uart, NULL, 0));
    assert(!skr_x64_uart16550_receive(NULL, 0));
    assert(skr_x64_uart16550_receive(&uart, 0));
    assert(read_port(&uart, 5) == 0x61 && read_port(&uart, 2) == 1);
    assert(read_port(&uart, 0) == 0 && read_port(&uart, 5) == 0x60);
    uart.msr = 0xb0;
    assert(read_port(&uart, 6) == 0xb0);
    skr_x64_uart16550_connect_irq(&uart, observe_irq, &line);
    write_port(&uart, 4, 8);
    write_port(&uart, 2, 1);
    assert(skr_x64_uart16550_receive(&uart, 0xf1));
    assert(!line.level && read_port(&uart, 2) == 0xc1);
    write_port(&uart, 1, 7);
    assert(line.level && line.rising == 1);
    assert(read_port(&uart, 2) == 0xc4 && read_port(&uart, 2) == 0xc4);
    write_port(&uart, 0, 'X'); /* RX keeps the wire high throughout a THR write. */
    assert(!skr_x64_uart16550_receive(&uart, 'Y'));
    assert(read_port(&uart, 2) == 0xc6 && read_port(&uart, 2) == 0xc6);
    assert(read_port(&uart, 5) == 0x63 && read_port(&uart, 5) == 0x61);
    assert(read_port(&uart, 2) == 0xc4);
    write_port(&uart, 3, 0x83);
    assert(read_port(&uart, 0) == 1 && read_port(&uart, 5) == 0x61);
    write_port(&uart, 3, 0x03);
    assert(read_port(&uart, 0) == 0xf1 && read_port(&uart, 5) == 0x60);
    assert(line.level && line.rising == 1);
    assert(read_port(&uart, 2) == 0xc2 && !line.level);
    assert(read_port(&uart, 2) == 0xc1);

    write_port(&uart, 1, 1);
    assert(skr_x64_uart16550_receive(&uart, 'Z') && line.level);
    SkrX64Uart16550 before = uart;
    const unsigned calls = line.calls;
    uint32_t value = 0x55;
    assert(skr_x64_uart16550_port_io(&uart, SKR_X64_UART16550_COM1_BASE,
                                     2, 0, &value) == SKR_MACHINE_DEVICE_FAULT);
    assert(value == 0x55 && !memcmp(&uart, &before, sizeof uart) && line.calls == calls);
    write_port(&uart, 2, 0x03);
    assert(!line.level && read_port(&uart, 5) == 0x60);
    assert(skr_x64_uart16550_receive(&uart, 'Q') && line.level);
    write_port(&uart, 1, 0);
    assert(!line.level && read_port(&uart, 5) == 0x61);
    write_port(&uart, 1, 1);
    assert(line.level && read_port(&uart, 0) == 'Q' && !line.level);
}

int main(void) {
    test_polling_console();
    test_divisor_and_atomic_faults();
    test_initialization_contract();
    puts("x86 COM1 16550 polling console and bounded transcript: PASS");
    test_tx_edges();
    test_receiver_and_priority();
    puts("x86 COM1 16550 THRE edges, OUT2, RX, overrun and IIR priority: PASS");
    return 0;
}
