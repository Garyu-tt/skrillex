/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_INPUT_H
#define SKRILLEX_VIRTIO_INPUT_H

#include "skrillex/virtio_mmio.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_INPUT_CONFIG_BYTES 136u
#define SKR_VIRTIO_INPUT_DATA_BYTES 128u
#define SKR_VIRTIO_INPUT_EVENT_TYPES 32u
#define SKR_VIRTIO_INPUT_ABS_AXES 64u
#define SKR_VIRTIO_INPUT_EVENT_BYTES 8u
#define SKR_VIRTIO_INPUT_REPORT_EVENTS 256u
#define SKR_VIRTIO_INPUT_PENDING_EVENTS 1024u

typedef enum SkrVirtioInputSelect {
    SKR_VIRTIO_INPUT_CFG_UNSET = 0x00,
    SKR_VIRTIO_INPUT_CFG_ID_NAME = 0x01,
    SKR_VIRTIO_INPUT_CFG_ID_SERIAL = 0x02,
    SKR_VIRTIO_INPUT_CFG_ID_DEVIDS = 0x03,
    SKR_VIRTIO_INPUT_CFG_PROP_BITS = 0x10,
    SKR_VIRTIO_INPUT_CFG_EV_BITS = 0x11,
    SKR_VIRTIO_INPUT_CFG_ABS_INFO = 0x12
} SkrVirtioInputSelect;

typedef struct SkrVirtioInputBitmap {
    uint8_t bytes[SKR_VIRTIO_INPUT_DATA_BYTES];
    uint8_t size;
} SkrVirtioInputBitmap;

typedef struct SkrVirtioInputAbsInfo {
    int32_t minimum, maximum, fuzz, flat, resolution;
} SkrVirtioInputAbsInfo;

/* A snapshot supplied by a replaceable host backend. Strings are UTF-8 bytes
 * without a NUL in their declared length. Bitmap bit n is bytes[n/8] bit n%8,
 * independent of host integer byte order. No host paths or OS handles live here. */
typedef struct SkrVirtioInputInfo {
    uint8_t name[SKR_VIRTIO_INPUT_DATA_BYTES], serial[SKR_VIRTIO_INPUT_DATA_BYTES];
    uint8_t name_size, serial_size;
    uint16_t bustype, vendor, product, version;
    SkrVirtioInputBitmap properties;
    SkrVirtioInputBitmap events[SKR_VIRTIO_INPUT_EVENT_TYPES];
    uint64_t abs_valid;
    SkrVirtioInputAbsInfo abs[SKR_VIRTIO_INPUT_ABS_AXES];
} SkrVirtioInputInfo;

typedef struct SkrVirtioInputEvent {
    uint16_t type, code;
    int32_t value;
} SkrVirtioInputEvent;

typedef enum SkrVirtioInputStatusResult {
    SKR_VIRTIO_INPUT_STATUS_ACCEPTED = 0,
    SKR_VIRTIO_INPUT_STATUS_RETRY,
    SKR_VIRTIO_INPUT_STATUS_ERROR
} SkrVirtioInputStatusResult;

/* Optional feedback (for example keyboard LEDs). ACCEPTED commits one event;
 * RETRY/ERROR commit nothing. The callback must not reenter queue service or
 * retain the event pointer. Without a callback, feedback is consumed and ignored. */
typedef struct SkrVirtioInputIo {
    void *context;
    SkrVirtioInputStatusResult (*status)(void *context, const SkrVirtioInputEvent *event);
} SkrVirtioInputIo;

typedef struct SkrVirtioInput {
    SkrVirtioInputInfo info;
    SkrVirtioInputIo io;
    SkrVirtioInputEvent pending[SKR_VIRTIO_INPUT_PENDING_EVENTS];
    unsigned pending_head, pending_count;
    uint64_t reports_queued, events_delivered, status_events;
    uint64_t reset_generation; /* Host backends can reseed state after guest reset. */
    uint8_t select, subsel;
    int initialized;
} SkrVirtioInput;

typedef enum SkrVirtioInputEnqueueResult {
    SKR_VIRTIO_INPUT_QUEUED = 0,
    SKR_VIRTIO_INPUT_FULL,
    SKR_VIRTIO_INPUT_INVALID
} SkrVirtioInputEnqueueResult;

/* Copy immutable discovery information. Caller owns device; no allocation,
 * threads, file descriptors, host OS or guest OS dependency. */
int skr_virtio_input_init(SkrVirtioInput *device, const SkrVirtioInputInfo *info,
                          SkrVirtioInputIo io);

/* Copy one complete evdev update ending in EV_SYN/SYN_REPORT (type/code 0/0).
 * No earlier SYN_REPORT is allowed. FULL and INVALID leave the device intact.
 * Report bytes may not alias device. Backpressure retains all queued events,
 * including the remainder of an update while guest buffers are replenished.
 * Serialize enqueue, MMIO access and queue service on the caller's event loop. */
SkrVirtioInputEnqueueResult skr_virtio_input_enqueue_report(
    SkrVirtioInput *device, const SkrVirtioInputEvent *events, size_t count);

/* Standard device ID 18, queue 0 eventq / queue 1 statusq, no device-specific
 * feature bits. The shared transport supplies VERSION_1 and direct split rings. */
SkrMachineStatus skr_virtio_input_map(SkrVirtioMmio *transport, SkrMachine *machine,
                                     uint64_t base, SkrVirtioInput *device);

#ifdef __cplusplus
}
#endif

#endif
