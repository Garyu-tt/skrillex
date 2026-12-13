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

static void assert_rejected_io(SkrX64Uart16550 *uart, uint16_t port,
                               unsigned width, unsigned write,
                               SkrMachineStatus expected) {
    unsigned char before[sizeof *uart];
    uint8_t transcript_before[4];
    memcpy(before, uart, sizeof before);
    memcpy(transcript_before, uart->tx_data, sizeof transcript_before);
    uint32_t value = UINT32_C(0x123456a5);
    assert(skr_x64_uart16550_port_io(uart, port, width, write, &value) == expected);
    assert(value == UINT32_C(0x123456a5));
    assert(!memcmp(before, uart, sizeof before));
    assert(!memcmp(transcript_before, uart->tx_data, sizeof transcript_before));
}

static void test_port_decode_and_fault_matrix(void) {
    uint8_t transcript[4] = {0xcc, 0xcc, 0xcc, 0xcc};
    SkrX64Uart16550 uart;
    assert(skr_x64_uart16550_init(&uart, transcript, sizeof transcript));
    write_port(&uart, 1, 0x0f);
    write_port(&uart, 2, 0xc9);
    write_port(&uart, 4, 0x1f);
    write_port(&uart, 7, 0xa5);
    write_port(&uart, 0, 0x7e);
    write_port(&uart, 3, 0x83);
    write_port(&uart, 0, 0x34);
    write_port(&uart, 1, 0x12);
    static const unsigned invalid_widths[] = {0, 2, 4, 8, (unsigned)-1};
    static const unsigned invalid_directions[] = {2, (unsigned)-1};
    for (unsigned dlab = 0; dlab <= 1; ++dlab) {
        write_port(&uart, 3, (uint8_t)(0x03 | (dlab << 7)));
        for (uint32_t port = 0; port <= UINT16_MAX; ++port) {
            if (port >= SKR_X64_UART16550_COM1_BASE &&
                port < SKR_X64_UART16550_COM1_BASE + SKR_X64_UART16550_PORT_COUNT)
                continue;
            for (unsigned write = 0; write <= 1; ++write)
                assert_rejected_io(&uart, (uint16_t)port, 1, write, SKR_MACHINE_UNMAPPED);
        }
        for (unsigned offset = 0; offset < SKR_X64_UART16550_PORT_COUNT; ++offset) {
            uint16_t port = (uint16_t)(SKR_X64_UART16550_COM1_BASE + offset);
            for (size_t i = 0; i < sizeof invalid_widths / sizeof invalid_widths[0]; ++i)
                for (unsigned write = 0; write <= 1; ++write)
                    assert_rejected_io(&uart, port, invalid_widths[i], write, SKR_MACHINE_DEVICE_FAULT);
            for (size_t i = 0; i < sizeof invalid_directions / sizeof invalid_directions[0]; ++i)
                assert_rejected_io(&uart, port, 1, invalid_directions[i], SKR_MACHINE_DEVICE_FAULT);
        }
        assert_rejected_io(&uart, SKR_X64_UART16550_COM1_BASE + 5, 1, 1, SKR_MACHINE_DEVICE_FAULT);
        assert_rejected_io(&uart, SKR_X64_UART16550_COM1_BASE + 6, 1, 1, SKR_MACHINE_DEVICE_FAULT);
    }
    assert(read_port(&uart, 0) == 0x34 && read_port(&uart, 1) == 0x12);
    write_port(&uart, 3, 0x03);
    assert(read_port(&uart, 1) == 0x0f && read_port(&uart, 7) == 0xa5);
    assert(uart.tx_total == 1 && uart.tx_length == 1 && uart.tx_dropped == 0);
    write_port(&uart, 0, 0x81);
    assert(uart.tx_total == 2 && uart.tx_length == 2 && uart.tx_dropped == 0);
    assert(transcript[0] == 0x7e && transcript[1] == 0x81 && transcript[2] == 0xcc && transcript[3] == 0xcc);
}

int main(void) {
    test_polling_console();
    test_divisor_and_atomic_faults();
    test_initialization_contract();
    test_port_decode_and_fault_matrix();
    puts("x86 COM1 16550 polling console and bounded transcript: PASS");
    return 0;
}
