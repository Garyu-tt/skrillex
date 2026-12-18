/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_input.h"

#include <string.h>

static int overlaps(const void *first, size_t first_size,
                    const void *second, size_t second_size) {
    uintptr_t left = (uintptr_t)first, right = (uintptr_t)second;
    return left < right ? right - left < first_size : left - right < second_size;
}

static void put_le(uint8_t *bytes, uint32_t value, unsigned width) {
    for (unsigned index = 0; index < width; ++index)
        bytes[index] = (uint8_t)(value >> (index * 8));
}

static uint32_t get_le(const uint8_t *bytes, unsigned width) {
    uint32_t value = 0;
    for (unsigned index = 0; index < width; ++index)
        value |= (uint32_t)bytes[index] << (index * 8);
    return value;
}

/* Strict UTF-8 scalar values, with no embedded NUL. Length zero is valid. */
static int valid_string(const uint8_t *bytes, size_t size) {
    for (size_t i = 0; i < size;) {
        uint8_t first = bytes[i++];
        if (!first) return 0;
        if (first < 0x80) continue;
        unsigned remaining;
        uint8_t low = 0x80, high = 0xbf;
        if (first >= 0xc2 && first <= 0xdf) remaining = 1;
        else if (first >= 0xe0 && first <= 0xef) {
            remaining = 2;
            if (first == 0xe0) low = 0xa0;
            if (first == 0xed) high = 0x9f;
        } else if (first >= 0xf0 && first <= 0xf4) {
            remaining = 3;
            if (first == 0xf0) low = 0x90;
            if (first == 0xf4) high = 0x8f;
        } else return 0;
        if (remaining > size - i || bytes[i] < low || bytes[i] > high) return 0;
        ++i;
        while (--remaining) {
            if (bytes[i] < 0x80 || bytes[i] > 0xbf) return 0;
            ++i;
        }
    }
    return 1;
}

int skr_virtio_input_init(SkrVirtioInput *device, const SkrVirtioInputInfo *info,
                          SkrVirtioInputIo io) {
    if (!device || !info || info->name_size > SKR_VIRTIO_INPUT_DATA_BYTES ||
        info->serial_size > SKR_VIRTIO_INPUT_DATA_BYTES ||
        info->properties.size > SKR_VIRTIO_INPUT_DATA_BYTES ||
        !valid_string(info->name, info->name_size) ||
        !valid_string(info->serial, info->serial_size))
        return 0;
    for (unsigned type = 0; type < SKR_VIRTIO_INPUT_EVENT_TYPES; ++type)
        if (info->events[type].size > SKR_VIRTIO_INPUT_DATA_BYTES) return 0;
    /* Evaluate the snapshot before replacing device, permitting &device->info. */
    const SkrVirtioInputInfo snapshot = *info;
    *device = (SkrVirtioInput){.info = snapshot, .io = io, .initialized = 1};
    return 1;
}

SkrVirtioInputEnqueueResult skr_virtio_input_enqueue_report(
    SkrVirtioInput *device, const SkrVirtioInputEvent *events, size_t count) {
    if (!device || !device->initialized || !events || !count ||
        count > SKR_VIRTIO_INPUT_REPORT_EVENTS ||
        overlaps(events, count * sizeof *events, device, sizeof *device) ||
        events[count - 1].type != 0 || events[count - 1].code != 0)
        return SKR_VIRTIO_INPUT_INVALID;
    for (size_t index = 0; index + 1 < count; ++index)
        if (!events[index].type && !events[index].code) return SKR_VIRTIO_INPUT_INVALID;
    if (device->pending_count > SKR_VIRTIO_INPUT_PENDING_EVENTS ||
        count > SKR_VIRTIO_INPUT_PENDING_EVENTS - device->pending_count)
        return SKR_VIRTIO_INPUT_FULL;
    for (size_t index = 0; index < count; ++index) {
        unsigned tail = (device->pending_head + device->pending_count) % SKR_VIRTIO_INPUT_PENDING_EVENTS;
        device->pending[tail] = events[index];
        ++device->pending_count;
    }
    ++device->reports_queued;
    return SKR_VIRTIO_INPUT_QUEUED;
}

static int config_read(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    const SkrVirtioInput *device = context;
    uint8_t config[SKR_VIRTIO_INPUT_CONFIG_BYTES] = {0};
    if (offset >= sizeof config || width > sizeof config - offset) return 0;
    config[0] = device->select;
    config[1] = device->subsel;
    const SkrVirtioInputInfo *info = &device->info;
    const SkrVirtioInputBitmap *bitmap = NULL;
    switch (device->select) {
    case SKR_VIRTIO_INPUT_CFG_ID_NAME:
    case SKR_VIRTIO_INPUT_CFG_ID_SERIAL:
        if (!device->subsel) {
            int name = device->select == SKR_VIRTIO_INPUT_CFG_ID_NAME;
            config[2] = name ? info->name_size : info->serial_size;
            memcpy(config + 8, name ? info->name : info->serial, config[2]);
        }
        break;
    case SKR_VIRTIO_INPUT_CFG_ID_DEVIDS:
        if (!device->subsel) {
            config[2] = 8;
            put_le(config + 8, info->bustype, 2);
            put_le(config + 10, info->vendor, 2);
            put_le(config + 12, info->product, 2);
            put_le(config + 14, info->version, 2);
        }
        break;
    case SKR_VIRTIO_INPUT_CFG_PROP_BITS:
        if (!device->subsel) bitmap = &info->properties;
        break;
    case SKR_VIRTIO_INPUT_CFG_EV_BITS:
        if (device->subsel < SKR_VIRTIO_INPUT_EVENT_TYPES)
            bitmap = &info->events[device->subsel];
        break;
    case SKR_VIRTIO_INPUT_CFG_ABS_INFO:
        if (device->subsel < SKR_VIRTIO_INPUT_ABS_AXES &&
            (info->abs_valid & (UINT64_C(1) << device->subsel))) {
            const SkrVirtioInputAbsInfo *axis = &info->abs[device->subsel];
            config[2] = 20;
            put_le(config + 8, (uint32_t)axis->minimum, 4);
            put_le(config + 12, (uint32_t)axis->maximum, 4);
            put_le(config + 16, (uint32_t)axis->fuzz, 4);
            put_le(config + 20, (uint32_t)axis->flat, 4);
            put_le(config + 24, (uint32_t)axis->resolution, 4);
        }
        break;
    default:
        break;
    }
    if (bitmap) {
        config[2] = bitmap->size;
        memcpy(config + 8, bitmap->bytes, bitmap->size);
    }
    memcpy(bytes, config + offset, width);
    return 1;
}

static int config_write(void *context, uint64_t offset, const uint8_t *bytes, size_t width) {
    SkrVirtioInput *device = context;
    /* Only the two selectors are writable; reject spanning writes atomically. */
    if (offset > 1 || !width || width > 2 - offset) return 0;
    if (!offset) device->select = bytes[0];
    if (offset || width == 2) device->subsel = bytes[width - 1];
    return 1;
}

static void reset(void *context) {
    SkrVirtioInput *device = context;
    device->select = device->subsel = 0;
    device->pending_head = device->pending_count = 0;
    ++device->reset_generation;
}

static SkrVirtioSplitDisposition event_request(
    SkrVirtioInput *device, const SkrVirtioSplitSegment *segments,
    size_t count, uint32_t *used_length) {
    if (!device->pending_count) return SKR_VIRTIO_SPLIT_BLOCKED;
    if (device->pending_count > SKR_VIRTIO_INPUT_PENDING_EVENTS ||
        device->pending_head >= SKR_VIRTIO_INPUT_PENDING_EVENTS)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    uint64_t capacity = 0;
    for (size_t index = 0; index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (!segment->device_writable || (segment->length && !segment->writable))
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        if (segment->length) {
            if (overlaps(segment->writable, segment->length, device, sizeof *device))
                return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            for (size_t other = 0; other < index; ++other)
                if (segments[other].length && overlaps(segment->writable, segment->length,
                      segments[other].writable, segments[other].length))
                    return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        }
        capacity += segment->length;
    }
    /* A driver buffer must hold one complete event. Do not truncate or drop
     * part of an already buffered report on a malformed receive chain. */
    if (capacity < SKR_VIRTIO_INPUT_EVENT_BYTES) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    uint8_t event[SKR_VIRTIO_INPUT_EVENT_BYTES];
    const SkrVirtioInputEvent *pending = &device->pending[device->pending_head];
    put_le(event, pending->type, 2);
    put_le(event + 2, pending->code, 2);
    put_le(event + 4, (uint32_t)pending->value, 4);
    size_t copied = 0;
    for (size_t index = 0; index < count && copied < sizeof event; ++index) {
        size_t chunk = segments[index].length;
        if (chunk > sizeof event - copied) chunk = sizeof event - copied;
        if (chunk) memcpy(segments[index].writable, event + copied, chunk);
        copied += chunk;
    }
    device->pending_head = (device->pending_head + 1u) % SKR_VIRTIO_INPUT_PENDING_EVENTS;
    --device->pending_count;
    ++device->events_delivered;
    *used_length = sizeof event;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static SkrVirtioSplitDisposition status_request(
    SkrVirtioInput *device, const SkrVirtioSplitSegment *segments,
    size_t count, uint32_t *used_length) {
    uint8_t event[SKR_VIRTIO_INPUT_EVENT_BYTES];
    size_t copied = 0;
    for (size_t index = 0; index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (segment->device_writable || (segment->length && !segment->readable))
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        size_t chunk = segment->length;
        if (chunk > sizeof event - copied) chunk = sizeof event - copied;
        if (chunk) memcpy(event + copied, segment->readable, chunk);
        copied += chunk;
    }
    if (copied != sizeof event) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    uint32_t value = get_le(event + 4, 4);
    SkrVirtioInputEvent feedback = {(uint16_t)get_le(event, 2), (uint16_t)get_le(event + 2, 2),
        value <= INT32_MAX ? (int32_t)value : -(int32_t)(~value) - 1};
    if (device->io.status) {
        SkrVirtioInputStatusResult status = device->io.status(device->io.context, &feedback);
        if (status == SKR_VIRTIO_INPUT_STATUS_RETRY) return SKR_VIRTIO_SPLIT_BLOCKED;
        if (status != SKR_VIRTIO_INPUT_STATUS_ACCEPTED) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    }
    ++device->status_events;
    *used_length = 0;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static SkrVirtioSplitDisposition request(
    void *context, unsigned queue, uint64_t features,
    const SkrVirtioSplitSegment *segments, size_t count, uint32_t *used_length) {
    SkrVirtioInput *device = context;
    (void)features;
    if (!device || !device->initialized || !segments || !count ||
        count > SKR_VIRTIO_SPLIT_MAX_SIZE || !used_length)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    if (queue == 0) return event_request(device, segments, count, used_length);
    if (queue == 1) return status_request(device, segments, count, used_length);
    return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
}

SkrMachineStatus skr_virtio_input_map(SkrVirtioMmio *transport, SkrMachine *machine,
                                     uint64_t base, SkrVirtioInput *device) {
    if (!device || !device->initialized) return SKR_MACHINE_INVALID_ARGUMENT;
    SkrVirtioMmioEndpoint endpoint = {
        .context = device, .device_id = 18, .queue_count = 2,
        .config_bytes = SKR_VIRTIO_INPUT_CONFIG_BYTES,
        .read_config = config_read, .write_config = config_write,
        .request = request, .reset = reset
    };
    return skr_virtio_mmio_map_device(transport, machine, base, endpoint);
}
