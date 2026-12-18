/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "replay_input.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

static void set_irq(void *context, unsigned level) {
    ReplayInput *input = context;
    (void)skr_x64_pic8259_set_irq(input->pic, REPLAY_INPUT_IRQ(input->index), level);
}
static void hex(FILE *log, const uint8_t *bytes, size_t count) {
    fputc('"', log);
    for (size_t i = 0; i < count; ++i) fprintf(log, "%02x", (unsigned)bytes[i]);
    fputc('"', log);
}
/* Byte-exact strings/bitmaps avoid lossy escaping and log control characters. */
static int snapshot(FILE *log, const char *path, unsigned index,
                    const SkrVirtioInputInfo *info) {
    fprintf(log, "{\"event\":\"input_native_capabilities\",\"index\":%u,\"path_hex\":", index);
    hex(log, (const uint8_t *)path, strlen(path));
    fputs(",\"name_hex\":", log); hex(log, info->name, info->name_size);
    fputs(",\"serial_hex\":", log); hex(log, info->serial, info->serial_size);
    fprintf(log, ",\"bustype\":%u,\"vendor\":%u,\"product\":%u,\"version\":%u,\"properties\":",
            info->bustype, info->vendor, info->product, info->version);
    hex(log, info->properties.bytes, info->properties.size);
    fputs(",\"events\":{", log);
    unsigned wrote = 0;
    for (unsigned type = 0; type < SKR_VIRTIO_INPUT_EVENT_TYPES; ++type) {
        if (!info->events[type].size) continue;
        fprintf(log, "%s\"%u\":", wrote++ ? "," : "", type);
        hex(log, info->events[type].bytes, info->events[type].size);
    }
    fputs("},\"abs\":[", log); wrote = 0;
    for (unsigned axis = 0; axis < SKR_VIRTIO_INPUT_ABS_AXES; ++axis) {
        if (!(info->abs_valid & (UINT64_C(1) << axis))) continue;
        const SkrVirtioInputAbsInfo *a = &info->abs[axis];
        fprintf(log, "%s{\"code\":%u,\"min\":%" PRId32 ",\"max\":%" PRId32
                ",\"fuzz\":%" PRId32 ",\"flat\":%" PRId32 ",\"resolution\":%" PRId32 "}",
                wrote++ ? "," : "", axis, a->minimum, a->maximum, a->fuzz, a->flat, a->resolution);
    }
    fputs("]}\n", log);
    return !ferror(log);
}
int replay_input_attach(ReplayInput *input, SkrMachine *machine, SkrX64Pic8259 *pic,
                        unsigned index, const char *path, FILE *log) {
    if (!input || !machine || !pic || !log || !path || !*path ||
        index >= REPLAY_INPUT_MAX_DEVICES || input->opened || input->evdev.native ||
        input->transport.machine || input->device.initialized || input->pic) {
        errno = EINVAL; return 0;
    }
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    input->fd = fd; input->opened = 1; input->index = index; input->log = log;
    int rc = skr_evdev_input_init(&input->evdev, &input->device, fd);
    if (rc < 0) { errno = -rc; goto failed; }
    if (!snapshot(log, path, index, &input->device.info)) { errno = EIO; goto failed; }
    if (skr_virtio_input_map(&input->transport, machine, REPLAY_INPUT_BASE(index),
                             &input->device) != SKR_MACHINE_OK) { errno = EINVAL; goto failed; }
    input->pic = pic;
    skr_virtio_mmio_connect_irq(&input->transport, set_irq, input);
    fprintf(log, "input-evdev index=%u device-id=18 mmio=%" PRIx64 " irq=%u\n",
            index, REPLAY_INPUT_BASE(index), REPLAY_INPUT_IRQ(index));
    return 1;
failed: {
    const int error = errno;
    (void)replay_input_close(input);
    *input = (ReplayInput){0};
    errno = error; return 0;
}}
int replay_input_irq_pending(const ReplayInput *inputs, unsigned count) {
    if (!inputs || count > REPLAY_INPUT_MAX_DEVICES) return 0;
    for (unsigned i = 0; i < count; ++i)
        if (inputs[i].pic && skr_virtio_mmio_irq_pending(&inputs[i].transport)) return 1;
    return 0;
}
int replay_input_service(ReplayInput *inputs, unsigned count, unsigned maximum_wait_ms) {
    if (!inputs || !count || count > REPLAY_INPUT_MAX_DEVICES || maximum_wait_ms > 10) {
        errno = EINVAL; return 0;
    }
    struct pollfd fds[REPLAY_INPUT_MAX_DEVICES] = {{0}};
    for (unsigned i = 0; i < count; ++i) {
        ReplayInput *input = &inputs[i];
        if (!input->opened || !input->evdev.native || !input->pic) { errno = EINVAL; return 0; }
        if (skr_virtio_mmio_poll(&input->transport) < 0) { errno = EIO; return 0; }
        if (input->device.pending_count || input->evdev.ready ||
            input->device.reset_generation != input->evdev.reset_generation ||
            skr_virtio_mmio_irq_pending(&input->transport)) maximum_wait_ms = 0;
        fds[i] = (struct pollfd){.fd = input->fd, .events = POLLIN};
    }
    if (maximum_wait_ms) {
        const int ready = poll(fds, count, (int)maximum_wait_ms);
        if (ready < 0 && errno != EINTR) return 0;
        if (ready >= 0) for (unsigned i = 0; i < count; ++i)
            if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) { errno = ENODEV; return 0; }
    }
    for (unsigned i = 0; i < count; ++i) {
        ReplayInput *input = &inputs[i]; ++input->polls;
        const int rc = skr_evdev_input_pump(&input->evdev, 256);
        if (rc < 0) { errno = -rc; return 0; }
        if (skr_virtio_mmio_poll(&input->transport) < 0) { errno = EIO; return 0; }
    }
    return 1;
}
int replay_input_close(ReplayInput *input) {
    if (!input) { errno = EINVAL; return 0; }
    if (!input->opened) return 1;
    if (input->pic) {
        skr_virtio_mmio_connect_irq(&input->transport, NULL, NULL);
        set_irq(input, 0); input->pic = NULL;
    }
    if (input->log)
        fprintf(input->log, "input-evdev index=%u polls=%" PRIu64 " reports=%" PRIu64
                " delivered=%" PRIu64 " pending=%u resyncs=%" PRIu64 "\n", input->index,
                input->polls, input->device.reports_queued, input->device.events_delivered,
                input->device.pending_count, input->evdev.syncs);
    skr_evdev_input_close(&input->evdev);
    const int rc = close(input->fd);
    input->fd = -1; input->opened = 0;
    return rc == 0;
}
