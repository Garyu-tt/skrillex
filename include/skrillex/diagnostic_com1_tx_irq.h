/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_DIAGNOSTIC_COM1_TX_IRQ_H
#define SKRILLEX_DIAGNOSTIC_COM1_TX_IRQ_H

#include "skrillex/x64_pic8259.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Narrow COM1 transmit-empty interrupt contract used by the preserved
 * Ubuntu /init reference replay. The byte sink drains synchronously, so a
 * THR write lowers and then reasserts the pending latch. IER bit 1 enables
 * the source and MCR OUT2 gates the external PIC IRQ4 line. Reading IIR
 * acknowledges the UART latch, not the already edge-latched PIC request.
 *
 * This is diagnostic replay support, not a complete 16550 device and not
 * evidence that the production polling UART supports interrupts. State is
 * pointer-free so a trusted same-ABI diagnostic snapshot can serialize it.
 */
typedef struct SkrDiagnosticCom1TxIrq {
    uint8_t ier;
    uint8_t mcr;
    uint8_t pending;
} SkrDiagnosticCom1TxIrq;

int skr_diagnostic_com1_tx_irq_init(SkrDiagnosticCom1TxIrq *state,
                                    SkrX64Pic8259 *pic);
int skr_diagnostic_com1_tx_irq_write_ier(SkrDiagnosticCom1TxIrq *state,
                                         SkrX64Pic8259 *pic, uint8_t value);
int skr_diagnostic_com1_tx_irq_write_mcr(SkrDiagnosticCom1TxIrq *state,
                                         SkrX64Pic8259 *pic, uint8_t value);
int skr_diagnostic_com1_tx_irq_transmit(SkrDiagnosticCom1TxIrq *state,
                                        SkrX64Pic8259 *pic);
int skr_diagnostic_com1_tx_irq_read_iir(SkrDiagnosticCom1TxIrq *state,
                                        SkrX64Pic8259 *pic, uint8_t *value);
int skr_diagnostic_com1_tx_irq_level(const SkrDiagnosticCom1TxIrq *state);

#ifdef __cplusplus
}
#endif

#endif
