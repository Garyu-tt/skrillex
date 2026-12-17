/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_PIT8254_H
#define SKRILLEX_X64_PIT8254_H

#include "skrillex/x64_pic8259.h"

#ifdef __cplusplus
extern "C" {
#endif
#define SKR_X64_PIT8254_CHANNEL0 UINT16_C(0x40)
#define SKR_X64_PIT8254_CHANNEL2 UINT16_C(0x42)
#define SKR_X64_PIT8254_COMMAND UINT16_C(0x43)
#define SKR_X64_PIT8254_SPEAKER UINT16_C(0x61)

typedef struct SkrX64Pit8254Channel {
    uint32_t reload;
    uint32_t counter;
    uint16_t write_latch;
    uint16_t read_latch;
    uint8_t access_mode;
    uint8_t mode;
    uint8_t write_phase;
    uint8_t read_phase;
    uint8_t latch_phase;
    uint8_t latch_valid;
    uint8_t status_latch;
    uint8_t status_valid;
    uint8_t null_count;
    uint8_t armed;
    uint8_t gate;
    uint8_t output;
} SkrX64Pit8254Channel;

typedef struct SkrX64Pit8254 {
    /* Channel 0 remains flat for source compatibility with the R227 API. */
    uint32_t reload;
    uint32_t counter;
    uint16_t write_latch;
    uint16_t read_latch;
    uint8_t access_mode;
    uint8_t mode;
    uint8_t write_phase;
    uint8_t read_phase;
    uint8_t latch_valid;
    uint8_t armed;
    uint64_t expirations;
    uint8_t latch_phase;
    uint8_t status_latch;
    uint8_t status_valid;
    uint8_t null_count;
    uint8_t output;
    SkrX64Pit8254Channel channel2;
    uint8_t speaker;
} SkrX64Pit8254;

void skr_x64_pit8254_init(SkrX64Pit8254 *pit);

/* Advance channels 0 and 2 by an explicit deterministic input-tick count.
 * Channel 0 implements modes 0, 2, 3 and 4. Channel 2 implements modes
 * 0, 2 and 4 and is controlled by port 0x61 gate bit 0.
 * The return value and expirations field describe channel 0 only. Each
 * channel-0 expiry emits one IRQ0 edge into pic; multiple expiries in one call
 * coalesce in the PIC while remaining counted here. Channel 2 never emits an
 * interrupt; its output is observable as port 0x61 bit 5. */
uint64_t skr_x64_pit8254_advance(SkrX64Pit8254 *pit, SkrX64Pic8259 *pic,
                                uint64_t ticks);

/* Ticks to the next rising edge on channel 0, or zero if not armed.
 * In mode 4 the visible count alone omits the load and strobe clocks. */
uint32_t skr_x64_pit8254_deadline(const SkrX64Pit8254 *pit);

/* Exact byte-wide channel-0/channel-2/command/speaker port bus, including
 * count/status read-back. Channel 1, channel-2 mode 3 and BCD operation are
 * intentionally not claimed. Unsupported owned-port transactions fault
 * atomically without changing device state or the caller's read value. */
SkrMachineStatus skr_x64_pit8254_port_io(void *context, uint16_t port,
                                        unsigned width, unsigned write,
                                        uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
