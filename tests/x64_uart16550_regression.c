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

static void test_saturated_transcript_counters(void) {
    for (size_t capacity = 0; capacity <= 2; ++capacity) {
        uint8_t bytes[4] = {0x5a, 0xcc, 0xcc, 0xa5};
        SkrX64Uart16550 uart;
        assert(skr_x64_uart16550_init(&uart, bytes + 1, capacity));
        /* Seed the observable counter boundary rather than emit 2^64 bytes. */
        uart.tx_total = UINT64_MAX - 1;
        uart.tx_dropped = UINT64_MAX - 2;
        for (unsigned i = 0; i < 5; ++i) {
            write_port(&uart, 0, (uint8_t)('A' + i));
            const size_t count = i + 1;
            const size_t kept = count < capacity ? count : capacity;
            const size_t dropped = count - kept;
            assert(uart.tx_total == UINT64_MAX);
            assert(uart.tx_dropped == UINT64_MAX - 2 + (dropped < 2 ? dropped : 2));
            assert(uart.tx_length == kept);
            assert(bytes[0] == 0x5a && bytes[3] == 0xa5);
            for (size_t j = 0; j < 2; ++j)
                assert(bytes[j + 1] == (j < kept ? (uint8_t)('A' + j) : 0xcc));
        }
        write_port(&uart, 3, 0x80);
        write_port(&uart, 0, 0x34);
        write_port(&uart, 1, 0x12);
        assert(uart.dll == 0x34 && uart.dlm == 0x12);
        assert(uart.tx_total == UINT64_MAX && uart.tx_dropped == UINT64_MAX);
        assert(uart.tx_length == capacity);
        assert(skr_x64_uart16550_init(&uart, bytes + 1, capacity));
        assert(!uart.tx_total && !uart.tx_dropped && !uart.tx_length);
        write_port(&uart, 0, 'Z');
        assert(uart.tx_total == 1 && uart.tx_length == (capacity != 0));
        assert(uart.tx_dropped == (capacity == 0));
        assert(bytes[0] == 0x5a && bytes[3] == 0xa5);
        if (capacity) assert(bytes[1] == 'Z');
    }
}

int main(void) {
    test_saturated_transcript_counters();
    test_polling_console();
    test_divisor_and_atomic_faults();
    test_initialization_contract();
    puts("x86 COM1 16550 polling console and bounded transcript: PASS");
    return 0;
}
