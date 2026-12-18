/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "evdev_input.h"

#include <errno.h>
#include <fcntl.h>
#include <libevdev/libevdev.h>
#include <string.h>

_Static_assert(EV_MAX < SKR_VIRTIO_INPUT_EVENT_TYPES, "evdev event types fit discovery");
_Static_assert(ABS_MAX < SKR_VIRTIO_INPUT_ABS_AXES, "evdev axes fit discovery");
_Static_assert(KEY_MAX < 8 * SKR_VIRTIO_INPUT_DATA_BYTES, "evdev keys fit discovery");

static void bit(SkrVirtioInputBitmap *bitmap, unsigned code) {
    unsigned byte = code / 8;
    bitmap->bytes[byte] |= (uint8_t)(1u << (code % 8));
    if (bitmap->size < byte + 1) bitmap->size = (uint8_t)(byte + 1);
}

static uint8_t string_bytes(uint8_t *destination, const char *source) {
    if (!source) return 0;
    size_t size = strlen(source);
    if (size > SKR_VIRTIO_INPUT_DATA_BYTES) {
        size = SKR_VIRTIO_INPUT_DATA_BYTES;
        /* Do not cut a UTF-8 code point when a valid long name is truncated. */
        while (size && ((unsigned char)source[size] & 0xc0) == 0x80) --size;
    }
    memcpy(destination, source, size);
    return (uint8_t)size;
}

static int capabilities(struct libevdev *native, SkrVirtioInputInfo *info) {
    *info = (SkrVirtioInputInfo){0};
    info->name_size = string_bytes(info->name, libevdev_get_name(native));
    info->serial_size = string_bytes(info->serial, libevdev_get_uniq(native));
    info->bustype = (uint16_t)libevdev_get_id_bustype(native);
    info->vendor = (uint16_t)libevdev_get_id_vendor(native);
    info->product = (uint16_t)libevdev_get_id_product(native);
    info->version = (uint16_t)libevdev_get_id_version(native);
    for (unsigned property = 0; property <= INPUT_PROP_MAX; ++property)
        if (libevdev_has_property(native, property)) bit(&info->properties, property);
    const unsigned input_types[] = {EV_KEY, EV_REL, EV_ABS, EV_MSC, EV_SW};
    bit(&info->events[EV_SYN], SYN_REPORT);
    for (unsigned index = 0; index < sizeof input_types / sizeof input_types[0]; ++index) {
        unsigned type = input_types[index];
        int maximum = libevdev_event_type_get_max(type);
        if (maximum < 0 || maximum >= 8 * (int)SKR_VIRTIO_INPUT_DATA_BYTES) return -EOVERFLOW;
        for (unsigned code = 0; code <= (unsigned)maximum; ++code)
            if (libevdev_has_event_code(native, type, code)) bit(&info->events[type], code);
    }
    int slots = libevdev_get_num_slots(native);
    for (unsigned axis = 0; axis <= ABS_MAX; ++axis) {
        if (!libevdev_has_event_code(native, EV_ABS, axis)) continue;
        /* Protocol A and fake MT cannot be reliably reconstructed by libevdev. */
        if (axis >= ABS_MT_SLOT && slots < 1) return -ENOTSUP;
        const struct input_absinfo *abs = libevdev_get_abs_info(native, axis);
        if (!abs) return -EINVAL;
        info->abs_valid |= UINT64_C(1) << axis;
        info->abs[axis] = (SkrVirtioInputAbsInfo){abs->minimum, abs->maximum,
            abs->fuzz, abs->flat, abs->resolution};
    }
    if (slots > 0 && !libevdev_has_event_code(native, EV_ABS, ABS_MT_TRACKING_ID)) return -ENOTSUP;
    return 0;
}

static int append(SkrEvdevInput *backend, unsigned report, unsigned type, unsigned code, int value) {
    if (backend->counts[report] == SKR_VIRTIO_INPUT_REPORT_EVENTS) return -EOVERFLOW;
    backend->reports[report][backend->counts[report]++] =
        (SkrVirtioInputEvent){(uint16_t)type, (uint16_t)code, (int32_t)value};
    return 0;
}

static int snapshot(SkrEvdevInput *backend) {
    struct libevdev *native = backend->native;
    backend->counts[0] = backend->counts[1] = 0;
    backend->ready = backend->next_report = 0;
    int slots = libevdev_get_num_slots(native);
    unsigned state = slots > 0 ? 1u : 0u;
    if (slots > 0) {
        /* Release all previous guest contacts in a separate frame. This makes
         * recovery independent of changes discarded from an incomplete frame. */
        for (int slot = 0; slot < slots; ++slot)
            if (append(backend, 0, EV_ABS, ABS_MT_SLOT, slot) ||
                append(backend, 0, EV_ABS, ABS_MT_TRACKING_ID, -1)) return -EOVERFLOW;
        if (append(backend, 0, EV_SYN, SYN_REPORT, 0)) return -EOVERFLOW;
    }
    const unsigned types[] = {EV_KEY, EV_SW};
    for (unsigned index = 0; index < sizeof types / sizeof types[0]; ++index) {
        unsigned type = types[index];
        int maximum = libevdev_event_type_get_max(type);
        for (int code = 0; code <= maximum; ++code)
            if (libevdev_has_event_code(native, type, (unsigned)code) &&
                append(backend, state, type, (unsigned)code,
                       libevdev_get_event_value(native, type, (unsigned)code))) return -EOVERFLOW;
    }
    for (unsigned axis = 0; axis < ABS_MT_SLOT; ++axis)
        if (libevdev_has_event_code(native, EV_ABS, axis) &&
            append(backend, state, EV_ABS, axis, libevdev_get_event_value(native, EV_ABS, axis)))
            return -EOVERFLOW;
    for (int slot = 0; slot < slots; ++slot) {
        if (append(backend, state, EV_ABS, ABS_MT_SLOT, slot) ||
            append(backend, state, EV_ABS, ABS_MT_TRACKING_ID,
                   libevdev_get_slot_value(native, (unsigned)slot, ABS_MT_TRACKING_ID))) return -EOVERFLOW;
        for (unsigned axis = ABS_MT_SLOT + 1; axis <= ABS_MAX; ++axis)
            if (axis != ABS_MT_TRACKING_ID && libevdev_has_event_code(native, EV_ABS, axis) &&
                append(backend, state, EV_ABS, axis,
                       libevdev_get_slot_value(native, (unsigned)slot, axis))) return -EOVERFLOW;
    }
    if (slots > 0 && append(backend, state, EV_ABS, ABS_MT_SLOT, libevdev_get_current_slot(native)))
        return -EOVERFLOW;
    if (append(backend, state, EV_SYN, SYN_REPORT, 0)) return -EOVERFLOW;
    backend->ready = state + 1;
    return 0;
}

int skr_evdev_input_init(SkrEvdevInput *backend, SkrVirtioInput *device, int fd) {
    if (!backend || !device) return -EINVAL;
    if (backend->native || device->initialized) return -EBUSY;
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) return -errno;
    if (!(flags & O_NONBLOCK) || (flags & O_ACCMODE) == O_WRONLY) return -EINVAL;
    struct libevdev *native = NULL;
    int status = libevdev_new_from_fd(fd, &native);
    if (status < 0) return status;
    SkrVirtioInputInfo info;
    status = capabilities(native, &info);
    SkrEvdevInput candidate = {.native = native, .device = device};
    if (!status) status = snapshot(&candidate);
    if (status) { libevdev_free(native); return status; }
    if (!skr_virtio_input_init(device, &info, (SkrVirtioInputIo){0})) {
        libevdev_free(native); return -EINVAL;
    }
    *backend = candidate;
    return 0;
}

static int flush_reports(SkrEvdevInput *backend, int *blocked) {
    int queued = 0;
    *blocked = 0;
    while (backend->next_report < backend->ready) {
        unsigned report = backend->next_report;
        SkrVirtioInputEnqueueResult result = skr_virtio_input_enqueue_report(
            backend->device, backend->reports[report], backend->counts[report]);
        if (result == SKR_VIRTIO_INPUT_FULL) { *blocked = 1; return queued; }
        if (result != SKR_VIRTIO_INPUT_QUEUED) return -EINVAL;
        ++backend->next_report; ++queued;
    }
    if (backend->ready) {
        backend->counts[0] = backend->counts[1] = 0;
        backend->ready = backend->next_report = 0;
    }
    return queued;
}

static int fail(SkrEvdevInput *backend, int status) {
    backend->error = status;
    return status;
}

int skr_evdev_input_pump(SkrEvdevInput *backend, unsigned event_budget) {
    if (!backend || !backend->native || !backend->device || !event_budget || event_budget > 4096)
        return -EINVAL;
    if (backend->error) return backend->error;
    if (backend->reset_generation != backend->device->reset_generation) {
        struct input_event ignored;
        backend->reset_generation = backend->device->reset_generation;
        backend->ready = backend->next_report = 0;
        backend->counts[0] = backend->counts[1] = 0;
        int result = libevdev_next_event(backend->native, LIBEVDEV_READ_FLAG_FORCE_SYNC, &ignored);
        if (result != LIBEVDEV_READ_STATUS_SYNC) return fail(backend, result < 0 ? result : -EPROTO);
        backend->syncing = 1; ++backend->syncs;
    }
    int blocked = 0, queued = flush_reports(backend, &blocked);
    if (queued < 0) return fail(backend, queued);
    if (blocked) return queued;
    for (unsigned index = 0; index < event_budget; ++index) {
        struct input_event event;
        int result = libevdev_next_event(backend->native,
            backend->syncing ? LIBEVDEV_READ_FLAG_SYNC : LIBEVDEV_READ_FLAG_NORMAL, &event);
        if (result == -EINTR) continue;
        if (result == -EAGAIN) {
            if (!backend->syncing) return queued;
            backend->syncing = 0;
            result = snapshot(backend);
            if (result < 0) return fail(backend, result);
        } else if (result < 0) {
            return fail(backend, result);
        } else if (backend->syncing) {
            if (result != LIBEVDEV_READ_STATUS_SYNC) return fail(backend, -EPROTO);
            /* Consume the entire libevdev delta. Its state may already include
             * events from an uncommitted frame, so seed the full state at end. */
            continue;
        } else if (result == LIBEVDEV_READ_STATUS_SYNC) {
            backend->counts[0] = 0;
            backend->syncing = 1; ++backend->syncs;
            continue;
        } else if (result == LIBEVDEV_READ_STATUS_SUCCESS) {
            if (event.type >= SKR_VIRTIO_INPUT_EVENT_TYPES ||
                event.code >= 8 * SKR_VIRTIO_INPUT_DATA_BYTES) continue;
            const SkrVirtioInputBitmap *bitmap = &backend->device->info.events[event.type];
            if (!(bitmap->bytes[event.code / 8] & (1u << (event.code % 8)))) continue;
            result = append(backend, 0, event.type, event.code, event.value);
            if (result < 0) return fail(backend, result);
            if (event.type == EV_SYN && event.code == SYN_REPORT) backend->ready = 1;
        } else {
            return fail(backend, -EPROTO);
        }
        result = flush_reports(backend, &blocked);
        if (result < 0) return fail(backend, result);
        queued += result;
        if (blocked) return queued;
    }
    return queued;
}

void skr_evdev_input_close(SkrEvdevInput *backend) {
    if (!backend) return;
    if (backend->native) libevdev_free(backend->native);
    *backend = (SkrEvdevInput){0};
}
