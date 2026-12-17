/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_RTC_H
#define SKRILLEX_X64_RTC_H

#include "skrillex/x64_pic8259.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PC/AT CMOS, using the same deterministic input clock as the PIT.
 * No host clock, physical I/O, battery state or persistent storage. */
#define SKR_X64_RTC_HZ 1193182u
#define SKR_X64_RTC_IRQ 8u
typedef struct SkrX64Rtc {
    uint8_t ram[128];
    uint8_t index, nmi_disabled;
    uint32_t phase;
    SkrX64Pic8259 *pic;
} SkrX64Rtc;

void skr_x64_rtc_init(SkrX64Rtc *rtc);
/* Bind the PIC even on a zero-tick advance. Reads of C release the line. */
void skr_x64_rtc_advance(SkrX64Rtc *rtc, SkrX64Pic8259 *pic, uint64_t ticks);
/* Ticks until an enabled source can assert IRQ8, zero if none or already high. */
uint64_t skr_x64_rtc_deadline(const SkrX64Rtc *rtc);
SkrMachineStatus skr_x64_rtc_port_io(void *context, uint16_t port,
                                    unsigned width, unsigned write, uint32_t *value);

#ifdef __cplusplus
}
#endif
#endif
