/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_LAPIC_H
#define SKRILLEX_X64_LAPIC_H

#include "skrillex/machine.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_LAPIC_BASE UINT64_C(0xfee00000)
#define SKR_X64_LAPIC_BYTES 4096u
#define SKR_X64_LAPIC_REGISTER_STRIDE 16u
#define SKR_X64_LAPIC_SOFTWARE_ENABLE (1u << 8)

typedef enum SkrX64LapicRegister {
    SKR_X64_LAPIC_ID = 0x020,
    SKR_X64_LAPIC_TPR = 0x080,
    SKR_X64_LAPIC_PPR = 0x0a0,
    SKR_X64_LAPIC_EOI = 0x0b0,
    SKR_X64_LAPIC_SVR = 0x0f0,
    SKR_X64_LAPIC_ISR = 0x100,
    SKR_X64_LAPIC_TMR = 0x180,
    SKR_X64_LAPIC_IRR = 0x200
} SkrX64LapicRegister;

typedef struct SkrX64Lapic {
    uint32_t irr[8];
    uint32_t isr[8];
    uint32_t tpr;
    uint32_t svr;
    int mapped;
} SkrX64Lapic;

/*
 * Map a single-vCPU xAPIC at a page-aligned physical base. Zero-initialize
 * the device before mapping. A successful map sets ID, TPR, IRR and ISR to
 * zero and SVR to 0xff (software-disabled). A failed map preserves the
 * device. The caller owns its lifetime and serializes access with Machine.
 * Access supported registers with one 32-bit load or store per 16-byte slot.
 * A zero write to EOI clears the highest in-service vector, if any. TMR is
 * zero for fixed edge interrupts. Other registers and delivery modes,
 * including the timer, LVT, IPI, and level-triggered input, are unsupported.
 */
SkrMachineStatus skr_x64_lapic_map(SkrX64Lapic *lapic, SkrMachine *machine,
                                   uint64_t base);

/*
 * Submit one already-routed fixed edge. Returns 1 for an accepted vector
 * (including an edge that coalesced with the same pending vector). Returns
 * 0 for an unmapped or software-disabled device or a vector outside 16..255.
 */
int skr_x64_lapic_raise(SkrX64Lapic *lapic, unsigned vector);

/* Select the highest deliverable vector. Returns 0 and preserves the
 * output when the device has no deliverable vector or arguments are invalid.
 */
int skr_x64_lapic_peek(const SkrX64Lapic *lapic, uint8_t *vector);

/*
 * Move the expected vector from IRR to ISR if it is still deliverable and
 * highest priority. Returns 0 without effects otherwise. The CPU caller is
 * responsible for interruptibility and architectural interrupt entry.
 */
int skr_x64_lapic_accept(SkrX64Lapic *lapic, unsigned vector);

#ifdef __cplusplus
}
#endif

#endif
