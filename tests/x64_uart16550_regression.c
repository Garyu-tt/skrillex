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
    for (uint8_t i = 1; i < 16; ++i) assert(skr_x64_uart16550_receive(&uart, i));
    assert(!skr_x64_uart16550_receive(&uart, 'Y'));
    assert(read_port(&uart, 2) == 0xc6 && read_port(&uart, 2) == 0xc6);
    assert(read_port(&uart, 5) == 0x63 && read_port(&uart, 5) == 0x61);
    assert(read_port(&uart, 2) == 0xc4);
    write_port(&uart, 3, 0x83);
    assert(read_port(&uart, 0) == 1 && read_port(&uart, 5) == 0x61);
    write_port(&uart, 3, 0x03);
    assert(read_port(&uart, 0) == 0xf1 && read_port(&uart, 5) == 0x61);
    for (uint8_t i = 1; i < 16; ++i) assert(read_port(&uart, 0) == i);
    assert(read_port(&uart, 5) == 0x60);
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

static void test_internal_loop_and_modem(void) {
    SkrX64Uart16550 u;
    uint8_t transcript[2] = {0xaa, 0xbb};
    IrqTrace line = {0};
    assert(skr_x64_uart16550_init(&u, transcript, sizeof transcript));
    u.msr = 0xb0;
    skr_x64_uart16550_connect_irq(&u, observe_irq, &line);
    write_port(&u, 1, 8);
    write_port(&u, 4, 0x18); /* DCD only, external CTS and DSR disappear */
    assert(line.level && read_port(&u, 2) == 0);
    assert(read_port(&u, 6) == 0x83 && !line.level);
    assert(read_port(&u, 6) == 0x80);
    write_port(&u, 4, 0x1c);
    assert(!line.level && read_port(&u, 6) == 0xc0); /* rising RI */
    write_port(&u, 4, 0x19);
    assert(line.level && read_port(&u, 6) == 0xa6);
    write_port(&u, 4, 0x1a);
    assert(read_port(&u, 6) == 0x93 && !line.level);
    write_port(&u, 4, 0x1f);
    assert(read_port(&u, 6) == 0xf2);
    assert(!skr_x64_uart16550_receive(&u, 0x99));
    assert(read_port(&u, 5) == 0x60);
    write_port(&u, 1, 5);
    write_port(&u, 3, 0x83);
    write_port(&u, 0, 7);
    assert(!u.rx_ready && !u.tx_total && read_port(&u, 0) == 7);
    write_port(&u, 3, 3);
    write_port(&u, 0, 0x42);
    write_port(&u, 0, 0x43);
    assert(line.level && read_port(&u, 2) == 6 && read_port(&u, 5) == 0x63);
    assert(read_port(&u, 0) == 0x42 && !line.level);
    write_port(&u, 2, 7);
    for (unsigned i = 0; i <= 255; ++i) write_port(&u, 0, (uint8_t)i);
    assert(u.rx_ready == 16 && read_port(&u, 2) == 0xc6);
    assert(read_port(&u, 5) == 0x63 && read_port(&u, 2) == 0xc4);
    for (unsigned i = 0; i < 16; ++i) assert(read_port(&u, 0) == i);
    assert(!line.level && read_port(&u, 5) == 0x60);
    assert(!u.tx_length && !u.tx_dropped && u.tx_total == 258 && transcript[0] == 0xaa);
    write_port(&u, 4, 8);
    assert(read_port(&u, 6) == 0xb4 && read_port(&u, 6) == 0xb0);
    write_port(&u, 0, 'T');
    assert(u.tx_length == 1 && transcript[0] == 'T' && transcript[1] == 0xbb);
}

static void test_fifo_clock(void) {
    static const unsigned trigger[] = {1, 4, 8, 14};
    SkrX64Uart16550 u;
    IrqTrace line = {0};
    assert(skr_x64_uart16550_init(&u, NULL, 0));
    skr_x64_uart16550_connect_irq(&u, observe_irq, &line);
    write_port(&u, 4, 8);
    write_port(&u, 1, 1);
    write_port(&u, 3, 3);
    for (unsigned t = 0; t < 4; ++t) {
        write_port(&u, 2, (uint8_t)(3 | t << 6));
        for (unsigned n = 0; n < trigger[t]; ++n) {
            assert(!line.level && skr_x64_uart16550_receive(&u, (uint8_t)n));
        }
        assert(line.level && read_port(&u, 2) == 0xc4);
        assert(!skr_x64_uart16550_deadline(&u));
        assert(read_port(&u, 0) == 0 && !line.level);
        if (!t) continue;
        assert(skr_x64_uart16550_deadline(&u) == 415);
        skr_x64_uart16550_advance(&u, 414);
        assert(!line.level && skr_x64_uart16550_deadline(&u) == 1);
        skr_x64_uart16550_advance(&u, 1);
        assert(line.level && read_port(&u, 2) == 0xcc && read_port(&u, 2) == 0xcc);
        assert(read_port(&u, 0) == 1 && !line.level);
        assert(skr_x64_uart16550_deadline(&u) == 415);
        skr_x64_uart16550_advance(&u, UINT64_MAX);
        assert(line.level);
        write_port(&u, 2, 3);
        assert(!line.level && !u.rx_ready);
    }
    write_port(&u, 2, 0x41);
    write_port(&u, 3, 0x80);
    write_port(&u, 0, 2);
    write_port(&u, 3, 4); /* 5 data bits and 1.5 stops at half rate. */
    assert(skr_x64_uart16550_receive(&u, 7));
    assert(skr_x64_uart16550_deadline(&u) == 622);
    write_port(&u, 2, 0);
    assert(!u.rx_ready && !skr_x64_uart16550_deadline(&u));
}


/* Independent half-bit framing table: no parity, parity, one or extended
 * stop. Exercise both divisor bytes and the largest representable divisor. */
static void test_fifo_timeout_framing_matrix(void) {
    static const unsigned half_bits[16] = {
        14, 16, 18, 20, 15, 18, 20, 22,
        16, 18, 20, 22, 17, 20, 22, 24
    };
    static const unsigned divisors[] = {1, 2, 255, 256, 257, 65535};
    for (unsigned frame = 0; frame < 16; ++frame) {
        for (unsigned d = 0; d < sizeof divisors / sizeof divisors[0]; ++d) {
            SkrX64Uart16550 u;
            IrqTrace line = {0};
            const unsigned divisor = divisors[d];
            const uint64_t numerator = UINT64_C(1193182) * divisor * half_bits[frame];
            const uint64_t limit = numerator / 57600 + (numerator % 57600 != 0);
            assert(skr_x64_uart16550_init(&u, NULL, 0));
            skr_x64_uart16550_connect_irq(&u, observe_irq, &line);
            write_port(&u, 4, 8);
            write_port(&u, 1, 1);
            write_port(&u, 2, 0xc1);
            write_port(&u, 3, 0x80);
            write_port(&u, 0, (uint8_t)divisor);
            write_port(&u, 1, (uint8_t)(divisor >> 8));
            write_port(&u, 3, (uint8_t)frame);
            assert(skr_x64_uart16550_receive(&u, 0x96));
            assert(!line.level && skr_x64_uart16550_deadline(&u) == limit);
            skr_x64_uart16550_advance(&u, limit - 1);
            assert(!line.level && read_port(&u, 2) == 0xc1);
            assert(skr_x64_uart16550_deadline(&u) == 1);
            skr_x64_uart16550_advance(&u, 1);
            assert(line.level && line.rising == 1 && read_port(&u, 2) == 0xcc);
            assert(!skr_x64_uart16550_deadline(&u));
            assert(read_port(&u, 0) == 0x96 && !line.level);
            assert(line.calls == 3 && read_port(&u, 5) == 0x60);
        }
    }
    SkrX64Uart16550 u;
    IrqTrace line = {0};
    assert(skr_x64_uart16550_init(&u, NULL, 0));
    skr_x64_uart16550_connect_irq(&u, observe_irq, &line);
    write_port(&u, 4, 8);
    write_port(&u, 1, 1);
    write_port(&u, 2, 0x41);
    write_port(&u, 3, 0x80);
    write_port(&u, 0, 0);
    write_port(&u, 3, 3);
    assert(skr_x64_uart16550_receive(&u, 0x72));
    skr_x64_uart16550_advance(&u, UINT64_MAX);
    assert(!line.level && !skr_x64_uart16550_deadline(&u));
    assert(read_port(&u, 2) == 0xc1 && read_port(&u, 5) == 0x61);
    assert(read_port(&u, 0) == 0x72 && line.calls == 1);
}

int main(void) {
    test_fifo_timeout_framing_matrix();
    test_internal_loop_and_modem();
    test_fifo_clock();
    puts("16550 loopback, FIFO depth and timing, modem deltas and IRQ: PASS");
    test_polling_console();
    test_divisor_and_atomic_faults();
    test_initialization_contract();
    puts("x86 COM1 16550 polling console and bounded transcript: PASS");
    test_tx_edges();
    test_receiver_and_priority();
    puts("x86 COM1 16550 THRE edges, OUT2, RX, overrun and IIR priority: PASS");
    return 0;
}
