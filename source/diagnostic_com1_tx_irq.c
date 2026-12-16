/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/diagnostic_com1_tx_irq.h"

enum {
    COM1_TX_EMPTY_ENABLE = 0x02,
    COM1_OUT2 = 0x08,
    COM1_IRQ = 4,
    IIR_TX_EMPTY = 0x02,
    IIR_NO_INTERRUPT = 0x01
};

int skr_diagnostic_com1_tx_irq_level(const SkrDiagnosticCom1TxIrq *state) {
    return state && state->pending &&
           (state->ier & COM1_TX_EMPTY_ENABLE) && (state->mcr & COM1_OUT2);
}

static int commit(SkrDiagnosticCom1TxIrq *state, SkrX64Pic8259 *pic,
                  const SkrDiagnosticCom1TxIrq *next) {
    if (!state || !pic || !next) return 0;
    SkrX64Pic8259 next_pic = *pic;
    if (!skr_x64_pic8259_set_irq(&next_pic, COM1_IRQ,
                                 (unsigned)skr_diagnostic_com1_tx_irq_level(next)))
        return 0;
    *state = *next;
    *pic = next_pic;
    return 1;
}

int skr_diagnostic_com1_tx_irq_init(SkrDiagnosticCom1TxIrq *state,
                                    SkrX64Pic8259 *pic) {
    const SkrDiagnosticCom1TxIrq reset = {0};
    return commit(state, pic, &reset);
}

int skr_diagnostic_com1_tx_irq_write_ier(SkrDiagnosticCom1TxIrq *state,
                                         SkrX64Pic8259 *pic, uint8_t value) {
    if (!state || !pic) return 0;
    SkrDiagnosticCom1TxIrq next = *state;
    if (!(value & COM1_TX_EMPTY_ENABLE))
        next.pending = 0;
    else if (!(next.ier & COM1_TX_EMPTY_ENABLE))
        next.pending = 1;
    next.ier = value;
    return commit(state, pic, &next);
}

int skr_diagnostic_com1_tx_irq_write_mcr(SkrDiagnosticCom1TxIrq *state,
                                         SkrX64Pic8259 *pic, uint8_t value) {
    if (!state || !pic) return 0;
    SkrDiagnosticCom1TxIrq next = *state;
    next.mcr = value;
    return commit(state, pic, &next);
}

int skr_diagnostic_com1_tx_irq_transmit(SkrDiagnosticCom1TxIrq *state,
                                        SkrX64Pic8259 *pic) {
    if (!state || !pic) return 0;
    SkrDiagnosticCom1TxIrq next = *state;
    SkrX64Pic8259 next_pic = *pic;
    next.pending = 0;
    if (!skr_x64_pic8259_set_irq(&next_pic, COM1_IRQ,
                                 (unsigned)skr_diagnostic_com1_tx_irq_level(&next)))
        return 0;
    next.pending = 1;
    if (!skr_x64_pic8259_set_irq(&next_pic, COM1_IRQ,
                                 (unsigned)skr_diagnostic_com1_tx_irq_level(&next)))
        return 0;
    *state = next;
    *pic = next_pic;
    return 1;
}

int skr_diagnostic_com1_tx_irq_read_iir(SkrDiagnosticCom1TxIrq *state,
                                        SkrX64Pic8259 *pic, uint8_t *value) {
    if (!state || !pic || !value) return 0;
    if (state->pending && (state->ier & COM1_TX_EMPTY_ENABLE)) {
        SkrDiagnosticCom1TxIrq next = *state;
        next.pending = 0;
        if (!commit(state, pic, &next)) return 0;
        *value = IIR_TX_EMPTY;
    } else {
        *value = IIR_NO_INTERRUPT;
    }
    return 1;
}
