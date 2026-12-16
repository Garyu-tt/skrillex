/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/diagnostic_com1_tx_irq.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { IRQ4_BIT = 0x10, IRQ4_VECTOR = 0x0c };

static void pic_write(SkrX64Pic8259 *pic, uint16_t port, uint8_t byte) {
    uint32_t value = byte;
    assert(skr_x64_pic8259_port_io(pic, port, 1, 1, &value) == SKR_MACHINE_OK);
}

static void begin_irq4(SkrX64Pic8259 *pic) {
    uint8_t vector = 0;
    assert(skr_x64_pic8259_peek(pic, &vector) && vector == IRQ4_VECTOR);
    assert(skr_x64_pic8259_accept(pic, vector));
    assert(!(pic->master.irr & IRQ4_BIT) && (pic->master.isr & IRQ4_BIT));
}

static void end_irq4(SkrX64Pic8259 *pic) {
    pic_write(pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(!(pic->master.isr & IRQ4_BIT));
}

static void accept_irq4(SkrX64Pic8259 *pic) {
    begin_irq4(pic);
    end_irq4(pic);
}

static void acknowledge_uart(SkrDiagnosticCom1TxIrq *uart,
                             SkrX64Pic8259 *pic) {
    uint8_t iir = 0xff;
    assert(skr_diagnostic_com1_tx_irq_read_iir(uart, pic, &iir));
    assert(iir == 0x02 && !uart->pending);
    assert(!skr_diagnostic_com1_tx_irq_level(uart));
    /* IIR lowers the device line; the edge already latched in the PIC stays. */
    assert((pic->master.irr & IRQ4_BIT) && !(pic->line_level & IRQ4_BIT));
}

static void test_witness_sequence(void) {
    SkrX64Pic8259 pic;
    SkrDiagnosticCom1TxIrq uart;
    skr_x64_pic8259_init(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xef); /* Unmask IRQ4 only. */
    assert(skr_diagnostic_com1_tx_irq_init(&uart, &pic));

    /* Saved trace: old IER 0x05, MCR 0x0b, then IER becomes 0x07. */
    assert(skr_diagnostic_com1_tx_irq_write_mcr(&uart, &pic, 0x0b));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x05));
    assert(!uart.pending && !(pic.master.irr & IRQ4_BIT));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x07));
    assert(uart.pending && skr_diagnostic_com1_tx_irq_level(&uart));
    assert((pic.master.irr & IRQ4_BIT) && (pic.line_level & IRQ4_BIT));
    acknowledge_uart(&uart, &pic);
    accept_irq4(&pic);

    static const uint8_t marker[] = "SKRILLEX_INIT_OK\r\n";
    for (size_t i = 0; i < sizeof marker - 1; ++i) {
        assert(skr_diagnostic_com1_tx_irq_transmit(&uart, &pic));
        assert(uart.pending && skr_diagnostic_com1_tx_irq_level(&uart));
        assert((pic.master.irr & IRQ4_BIT) && (pic.line_level & IRQ4_BIT));
        acknowledge_uart(&uart, &pic);
        accept_irq4(&pic);
    }
    assert(pic.accepted == 1 + (sizeof marker - 1));

    /* Disabling IER clears the latch; re-enabling it creates a fresh edge. */
    assert(skr_diagnostic_com1_tx_irq_transmit(&uart, &pic));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x05));
    assert(!uart.pending && !skr_diagnostic_com1_tx_irq_level(&uart));
    assert(!(pic.line_level & IRQ4_BIT));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x07));
    assert(uart.pending && (pic.master.irr & IRQ4_BIT));
    acknowledge_uart(&uart, &pic);
    accept_irq4(&pic);
}

static void test_transmit_reedges_asserted_line(void) {
    SkrX64Pic8259 pic;
    SkrDiagnosticCom1TxIrq uart;
    skr_x64_pic8259_init(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xef);
    assert(skr_diagnostic_com1_tx_irq_init(&uart, &pic));
    assert(skr_diagnostic_com1_tx_irq_write_mcr(&uart, &pic, 0x08));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x02));

    /* Accept the PIC edge without acknowledging the still-pending UART. */
    accept_irq4(&pic);
    assert(uart.pending && skr_diagnostic_com1_tx_irq_level(&uart));
    assert(!(pic.master.irr & IRQ4_BIT) && (pic.line_level & IRQ4_BIT));

    /* A synchronous THR write must force low then high to create a new edge. */
    assert(skr_diagnostic_com1_tx_irq_transmit(&uart, &pic));
    assert(pic.master.irr & IRQ4_BIT);
    acknowledge_uart(&uart, &pic);
    accept_irq4(&pic);
}

static void test_out2_gate_and_iir(void) {
    SkrX64Pic8259 pic;
    SkrDiagnosticCom1TxIrq uart;
    skr_x64_pic8259_init(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xef);
    assert(skr_diagnostic_com1_tx_irq_init(&uart, &pic));

    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x02));
    assert(uart.pending && !skr_diagnostic_com1_tx_irq_level(&uart));
    assert(!(pic.master.irr & IRQ4_BIT));

    /* OUT2 gates only IRQ4; IIR still reports and clears the UART source. */
    uint8_t iir = 0xff;
    assert(skr_diagnostic_com1_tx_irq_read_iir(&uart, &pic, &iir));
    assert(iir == 0x02 && !uart.pending);
    assert(!(pic.master.irr & IRQ4_BIT) && !(pic.line_level & IRQ4_BIT));
    assert(skr_diagnostic_com1_tx_irq_read_iir(&uart, &pic, &iir));
    assert(iir == 0x01);

    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x00));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x02));
    assert(skr_diagnostic_com1_tx_irq_write_mcr(&uart, &pic, 0x08));
    assert(skr_diagnostic_com1_tx_irq_level(&uart));
    assert(pic.master.irr & IRQ4_BIT);
    acknowledge_uart(&uart, &pic);
    accept_irq4(&pic);

    assert(skr_diagnostic_com1_tx_irq_read_iir(&uart, &pic, &iir));
    assert(iir == 0x01);

    assert(skr_diagnostic_com1_tx_irq_transmit(&uart, &pic));
    accept_irq4(&pic);
    assert(uart.pending && (pic.line_level & IRQ4_BIT));
    assert(!(pic.master.irr & IRQ4_BIT));
    assert(skr_diagnostic_com1_tx_irq_write_mcr(&uart, &pic, 0x00));
    assert(uart.pending && !skr_diagnostic_com1_tx_irq_level(&uart));
    assert(!(pic.master.irr & IRQ4_BIT) && !(pic.line_level & IRQ4_BIT));
    assert(skr_diagnostic_com1_tx_irq_write_mcr(&uart, &pic, 0x08));
    assert(pic.master.irr & IRQ4_BIT);
    acknowledge_uart(&uart, &pic);
    accept_irq4(&pic);
}

static void test_invalid_arguments_are_inert(void) {
    SkrX64Pic8259 pic;
    SkrDiagnosticCom1TxIrq uart = {.ier = 3, .mcr = 4, .pending = 1};
    skr_x64_pic8259_init(&pic);
    const SkrX64Pic8259 before_pic = pic;
    const SkrDiagnosticCom1TxIrq before_uart = uart;
    uint8_t iir = 0;
    assert(!skr_diagnostic_com1_tx_irq_init(NULL, &pic));
    assert(!skr_diagnostic_com1_tx_irq_init(&uart, NULL));
    assert(!skr_diagnostic_com1_tx_irq_read_iir(&uart, &pic, NULL));
    assert(!skr_diagnostic_com1_tx_irq_read_iir(NULL, &pic, &iir));
    assert(!skr_diagnostic_com1_tx_irq_level(NULL));
    assert(!memcmp(&pic, &before_pic, sizeof pic));
    assert(!memcmp(&uart, &before_uart, sizeof uart));
}

static void test_masked_and_in_service_edges(void) {
    SkrX64Pic8259 pic;
    SkrDiagnosticCom1TxIrq uart;
    uint8_t vector = 0xff;
    skr_x64_pic8259_init(&pic); /* All IRQs masked. */
    assert(skr_diagnostic_com1_tx_irq_init(&uart, &pic));
    assert(skr_diagnostic_com1_tx_irq_write_mcr(&uart, &pic, 0x08));
    assert(skr_diagnostic_com1_tx_irq_write_ier(&uart, &pic, 0x02));
    assert(pic.master.irr & IRQ4_BIT);
    assert(!skr_x64_pic8259_peek(&pic, &vector) && vector == 0xff);
    assert(!skr_x64_pic8259_accept(&pic, IRQ4_VECTOR) && pic.accepted == 0);
    acknowledge_uart(&uart, &pic);
    /* Unmask after IIR cleared the line: the edge must still be delivered. */
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xef);
    begin_irq4(&pic);
    assert(pic.accepted == 1);

    /* Another byte drains while IRQ4 is in service. The new edge waits for EOI. */
    assert(skr_diagnostic_com1_tx_irq_transmit(&uart, &pic));
    acknowledge_uart(&uart, &pic);
    assert((pic.master.irr & IRQ4_BIT) && (pic.master.isr & IRQ4_BIT));
    vector = 0xff;
    assert(!skr_x64_pic8259_peek(&pic, &vector) && vector == 0xff);
    assert(!skr_x64_pic8259_accept(&pic, IRQ4_VECTOR) && pic.accepted == 1);
    end_irq4(&pic);
    begin_irq4(&pic);
    end_irq4(&pic);
    assert(pic.accepted == 2);
    assert(!(pic.master.irr & IRQ4_BIT) && !(pic.line_level & IRQ4_BIT));
    assert(!skr_x64_pic8259_peek(&pic, &vector));
}

int main(void) {
    test_witness_sequence();
    test_transmit_reedges_asserted_line();
    test_out2_gate_and_iir();
    test_invalid_arguments_are_inert();
    test_masked_and_in_service_edges();
    puts("Diagnostic COM1 TX-empty IRQ4 witness contract: PASS");
    return 0;
}
