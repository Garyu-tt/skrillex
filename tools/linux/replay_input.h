/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_INPUT_H
#define SKR_LINUX_REPLAY_INPUT_H

#include "evdev_input.h"
#include "skrillex/x64_pic8259.h"
#include <stdio.h>

#define REPLAY_INPUT_MAX_DEVICES 2u
#define REPLAY_INPUT_BASE(index) (UINT64_C(0xf0004000) + (uint64_t)(index) * 4096u)
#define REPLAY_INPUT_IRQ(index) (10u + (unsigned)(index))
#define REPLAY_INPUT0_CMDLINE " virtio_mmio.device=4K@0xf0004000:10"
#define REPLAY_INPUT1_CMDLINE " virtio_mmio.device=4K@0xf0005000:11"

typedef struct ReplayInput {
    SkrVirtioInput device;
    SkrVirtioMmio transport;
    SkrEvdevInput evdev;
    SkrX64Pic8259 *pic;
    FILE *log;
    uint64_t polls;
    unsigned index;
    int fd, opened;
} ReplayInput;

/* Optional Linux runner wiring. The caller names each native path explicitly;
 * this layer opens it read-only/nonblocking/close-on-exec and owns that fd.
 * No device discovery, grab, event injection, native feedback or input driver
 * configuration occurs. Capabilities and resync state come from libevdev.
 * Zero-initialize and serialize attach/service/guest execution/close. After
 * close, the machine mapping must not be used; guest RAM/PIC outlive close. */
int replay_input_attach(ReplayInput *, SkrMachine *, SkrX64Pic8259 *,
                        unsigned index, const char *path, FILE *log);
/* Pump both devices fairly, at most 256 native events each per call. Optional
 * idle poll is bounded to 10ms and is skipped for queued/interrupting input. */
int replay_input_service(ReplayInput *, unsigned count, unsigned maximum_wait_ms);
int replay_input_irq_pending(const ReplayInput *, unsigned count);
int replay_input_close(ReplayInput *);

#endif
