/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_EVDEV_INPUT_H
#define SKR_LINUX_EVDEV_INPUT_H

#include "skrillex/virtio_input.h"

struct libevdev;

/* Optional Linux host adapter. It owns a libevdev context, not the supplied fd.
 * It does not open paths, grab devices, change kernel drivers or write feedback.
 * Initialize to zero and serialize init/pump/guest execution/close on one thread.
 * Keep the selected fd open and O_NONBLOCK until close. */
typedef struct SkrEvdevInput {
    struct libevdev *native;
    SkrVirtioInput *device;
    SkrVirtioInputEvent reports[2][SKR_VIRTIO_INPUT_REPORT_EVENTS];
    size_t counts[2];
    unsigned ready, next_report;
    uint64_t reset_generation, syncs;
    int syncing, error;
} SkrEvdevInput;

/* Snapshot native input capabilities and initialize the portable device.
 * Only input event types SYN, KEY, REL, ABS, MSC and SW are exposed. Host repeat
 * events are forwarded; no guest autorepeat/LED/force-feedback is advertised.
 * Type-A/fake multitouch and snapshots larger than one 256-event state report
 * are rejected explicitly. Returns 0 or a negative errno; failure keeps both
 * supplied objects unchanged and never closes the borrowed fd. */
int skr_evdev_input_init(SkrEvdevInput *backend, SkrVirtioInput *device, int fd);

/* At most event_budget native events per call. Returns complete reports queued,
 * zero if idle/backpressured, or a negative errno (persistent until close).
 * The complete staged report is retained when the portable FIFO is full.
 * A SYN_DROPPED resync discards the incomplete report, lets libevdev recover
 * current state, releases previous MT contacts, then seeds a full state report.
 * Guest reset_generation changes trigger the same full-state resynchronization.
 * The caller separately services the VirtIO transport to deliver queued events. */
int skr_evdev_input_pump(SkrEvdevInput *backend, unsigned event_budget);

void skr_evdev_input_close(SkrEvdevInput *backend);

#endif
