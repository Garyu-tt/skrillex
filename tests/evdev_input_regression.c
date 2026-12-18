/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "../tools/linux/evdev_input.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <libevdev/libevdev.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The real library creates capability/state objects. Only the fd initializer
 * and event-read boundary are wrapped; no physical input or uinput is accessed. */
typedef struct Step {
    unsigned flags;
    int result;
    uint16_t type, code;
    int32_t value;
} Step;
typedef struct Fixture {
    struct libevdev *native;
    SkrEvdevInput backend;
    SkrVirtioInput input;
    int pipefd[2];
    Step steps[600];
    unsigned count, next, calls, factories;
} Fixture;
static Fixture *active;
int __real_libevdev_new_from_fd(int fd, struct libevdev **native);
int __wrap_libevdev_new_from_fd(int fd, struct libevdev **native) {
    if (!active) return __real_libevdev_new_from_fd(fd, native);
    assert(fd == active->pipefd[0]); ++active->factories;
    *native = active->native;
    return 0;
}
int __wrap_libevdev_next_event(struct libevdev *native, unsigned flags, struct input_event *event) {
    assert(active && native == active->native); ++active->calls;
    if (active->next == active->count) {
        assert(flags == LIBEVDEV_READ_FLAG_NORMAL); return -EAGAIN;
    }
    Step step = active->steps[active->next++]; assert(flags == step.flags);
    if (step.result < 0 || flags == LIBEVDEV_READ_FLAG_FORCE_SYNC) return step.result;
    *event = (struct input_event){.type = step.type, .code = step.code, .value = step.value};
    if (step.type == EV_KEY || step.type == EV_SW || step.type == EV_ABS) {
        if (step.type == EV_ABS && step.code > ABS_MT_SLOT)
            assert(!libevdev_set_slot_value(native, (unsigned)libevdev_get_current_slot(native), step.code, step.value));
        else assert(!libevdev_set_event_value(native, step.type, step.code, step.value));
    }
    return step.result;
}
static void step(Fixture *f, unsigned flags, int result, unsigned type, unsigned code, int value) {
    assert(f->count < sizeof f->steps / sizeof f->steps[0]);
    f->steps[f->count++] = (Step){flags, result, (uint16_t)type, (uint16_t)code, value};
}
static void script(Fixture *f) { f->count = f->next = f->calls = 0; }
static void enable(struct libevdev *native, unsigned type, unsigned code) {
    assert(!libevdev_enable_event_code(native, type, code, NULL));
}
static void axis(struct libevdev *native, unsigned code, int value, int maximum) {
    struct input_absinfo info = {.value = value, .minimum = 0, .maximum = maximum,
                                 .fuzz = 1, .flat = 2, .resolution = 3};
    assert(!libevdev_enable_event_code(native, EV_ABS, code, &info));
}
static void prepare(Fixture *f) {
    memset(f, 0, sizeof *f); active = f;
    assert(!pipe(f->pipefd));
    assert(!fcntl(f->pipefd[0], F_SETFL, O_NONBLOCK));
    f->native = libevdev_new(); assert(f->native);
    libevdev_set_name(f->native, "native touchscreen fixture");
    libevdev_set_uniq(f->native, "native-123");
    libevdev_set_id_bustype(f->native, BUS_I2C);
    libevdev_set_id_vendor(f->native, 0x1234);
    libevdev_set_id_product(f->native, 0x5678);
    libevdev_set_id_version(f->native, 9);
    assert(!libevdev_enable_property(f->native, INPUT_PROP_DIRECT));
    enable(f->native, EV_KEY, KEY_A); enable(f->native, EV_KEY, BTN_TOUCH);
    enable(f->native, EV_REL, REL_X); enable(f->native, EV_SW, SW_LID);
    enable(f->native, EV_MSC, MSC_TIMESTAMP); enable(f->native, EV_LED, LED_NUML);
    assert(!libevdev_enable_event_type(f->native, EV_REP));
    axis(f->native, ABS_X, 10, 1280); axis(f->native, ABS_Y, 20, 720);
    axis(f->native, ABS_MT_SLOT, 0, 1);
    axis(f->native, ABS_MT_TRACKING_ID, -1, 65535);
    axis(f->native, ABS_MT_POSITION_X, 0, 1280); axis(f->native, ABS_MT_POSITION_Y, 0, 720);
    assert(!libevdev_set_slot_value(f->native, 0, ABS_MT_TRACKING_ID, 42));
    assert(!libevdev_set_slot_value(f->native, 1, ABS_MT_TRACKING_ID, -1));
    assert(!libevdev_set_slot_value(f->native, 0, ABS_MT_POSITION_X, 100));
    assert(!libevdev_set_slot_value(f->native, 0, ABS_MT_POSITION_Y, 200));
    assert(!libevdev_set_slot_value(f->native, 1, ABS_MT_POSITION_X, 300));
    assert(!libevdev_set_slot_value(f->native, 1, ABS_MT_POSITION_Y, 400));
    assert(!libevdev_set_event_value(f->native, EV_ABS, ABS_MT_SLOT, 1));
    assert(!libevdev_set_event_value(f->native, EV_KEY, BTN_TOUCH, 1));
}
static void init(Fixture *f) {
    prepare(f);
    assert(!skr_evdev_input_init(&f->backend, &f->input, f->pipefd[0]));
    assert(f->factories == 1 && f->backend.native == f->native);
}
static void close_fixture(Fixture *f) {
    skr_evdev_input_close(&f->backend);
    assert(fcntl(f->pipefd[0], F_GETFL) >= 0); /* Borrowed descriptor remains open. */
    assert(!close(f->pipefd[0]) && !close(f->pipefd[1]));
    active = NULL;
}

typedef struct Guest {
    int key_a, touch, lid, relative_x, slot, tracking[2], x[2], y[2];
    unsigned frames, empty_contacts;
} Guest;
static void consume(Fixture *f, Guest *guest) {
    /* The portable endpoint's separate tests verify split-ring delivery. Here
     * consume the FIFO as an evdev client, including frame and slot semantics. */
    while (f->input.pending_count) {
        SkrVirtioInputEvent e = f->input.pending[f->input.pending_head];
        f->input.pending_head = (f->input.pending_head + 1) % SKR_VIRTIO_INPUT_PENDING_EVENTS;
        --f->input.pending_count;
        if (e.type == EV_KEY && e.code == KEY_A) guest->key_a = e.value;
        if (e.type == EV_KEY && e.code == BTN_TOUCH) guest->touch = e.value;
        if (e.type == EV_SW && e.code == SW_LID) guest->lid = e.value;
        if (e.type == EV_REL && e.code == REL_X) guest->relative_x += e.value;
        if (e.type == EV_ABS && e.code == ABS_MT_SLOT) { assert(e.value >= 0 && e.value < 2); guest->slot = e.value; }
        if (e.type == EV_ABS && e.code == ABS_MT_TRACKING_ID) guest->tracking[guest->slot] = e.value;
        if (e.type == EV_ABS && e.code == ABS_MT_POSITION_X) guest->x[guest->slot] = e.value;
        if (e.type == EV_ABS && e.code == ABS_MT_POSITION_Y) guest->y[guest->slot] = e.value;
        if (e.type == EV_SYN && e.code == SYN_REPORT) {
            ++guest->frames;
            if (guest->tracking[0] == -1 && guest->tracking[1] == -1) ++guest->empty_contacts;
        }
        assert(e.type != EV_LED && e.type != EV_REP && !(e.type == EV_SYN && e.code == SYN_DROPPED));
    }
}
static void snapshot_and_capabilities(void) {
    Fixture f; init(&f);
    assert(f.input.info.name_size == 26 && !memcmp(f.input.info.name, "native touchscreen fixture", 26));
    assert(f.input.info.serial_size == 10 && !memcmp(f.input.info.serial, "native-123", 10));
    assert(f.input.info.bustype == BUS_I2C && f.input.info.vendor == 0x1234 && f.input.info.product == 0x5678);
    assert(f.input.info.version == 9 && f.input.info.properties.bytes[0] == (1u << INPUT_PROP_DIRECT));
    assert(f.input.info.events[EV_LED].size == 0 && f.input.info.events[EV_REP].size == 0);
    assert(f.input.info.events[EV_KEY].bytes[BTN_TOUCH / 8] & (1u << (BTN_TOUCH % 8)));
    assert(f.input.info.abs[ABS_X].maximum == 1280 && f.input.info.abs[ABS_Y].maximum == 720);
    assert(f.input.info.abs[ABS_X].fuzz == 1 && f.input.info.abs[ABS_X].flat == 2 && f.input.info.abs[ABS_X].resolution == 3);
    assert(skr_evdev_input_pump(&f.backend, 32) == 2 && f.input.reports_queued == 2);
    Guest guest = {.tracking = {-1, -1}}; consume(&f, &guest);
    assert(guest.frames == 2 && guest.empty_contacts == 1 && guest.key_a == 0 && guest.touch == 1);
    assert(guest.tracking[0] == 42 && guest.tracking[1] == -1 && guest.slot == 1);
    assert(guest.x[0] == 100 && guest.y[0] == 200 && guest.x[1] == 300 && guest.y[1] == 400);
    close_fixture(&f);
}
static void framing_drop_and_reset(void) {
    Fixture f; init(&f); assert(skr_evdev_input_pump(&f.backend, 32) == 2);
    Guest guest = {.tracking = {-1, -1}}; consume(&f, &guest); script(&f);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_KEY, KEY_A, 1);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_REL, REL_X, 7);
    assert(skr_evdev_input_pump(&f.backend, 32) == 0 && !f.input.pending_count);
    script(&f); step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_SYN, SYN_REPORT, 0);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_LED, LED_NUML, 1);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_SYN, SYN_REPORT, 0);
    assert(skr_evdev_input_pump(&f.backend, 32) == 2); consume(&f, &guest);
    assert(guest.key_a == 1 && guest.relative_x == 7 && guest.frames == 4);
    script(&f);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_KEY, KEY_A, 0);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_REL, REL_X, 999);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, LIBEVDEV_READ_STATUS_SYNC, EV_SYN, SYN_DROPPED, 0);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_ABS, ABS_MT_SLOT, 0);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_ABS, ABS_MT_TRACKING_ID, -1);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_SYN, SYN_REPORT, 0);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_ABS, ABS_MT_TRACKING_ID, 77);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_ABS, ABS_MT_POSITION_X, 150);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_ABS, ABS_MT_POSITION_Y, 250);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_SYN, SYN_REPORT, 0);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, -EAGAIN, 0, 0, 0);
    /* The key-up was consumed before SYN_DROPPED, so the libevdev delta need
     * not repeat it. The snapshot must release the guest's old key state. */
    assert(skr_evdev_input_pump(&f.backend, 4) == 0 && !f.input.pending_count);
    assert(skr_evdev_input_pump(&f.backend, 32) == 2 && f.backend.syncs == 1);
    consume(&f, &guest);
    assert(guest.key_a == 0 && guest.relative_x == 7 && guest.frames == 6 && guest.empty_contacts == 2);
    assert(guest.tracking[0] == 77 && guest.x[0] == 150 && guest.y[0] == 250);
    SkrMachine machine = {0}; SkrVirtioMmio transport = {0};
    assert(skr_virtio_input_map(&transport, &machine, UINT64_C(0xf0004000), &f.input) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(&machine, UINT64_C(0xf0004070), 4, 0) == SKR_MACHINE_OK);
    assert(f.input.reset_generation == 1);
    script(&f);
    step(&f, LIBEVDEV_READ_FLAG_FORCE_SYNC, LIBEVDEV_READ_STATUS_SYNC, 0, 0, 0);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_KEY, KEY_A, 1);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, LIBEVDEV_READ_STATUS_SYNC, EV_SW, SW_LID, 1);
    step(&f, LIBEVDEV_READ_FLAG_SYNC, -EAGAIN, 0, 0, 0);
    assert(skr_evdev_input_pump(&f.backend, 32) == 2 && f.backend.syncs == 2);
    consume(&f, &guest); assert(guest.key_a == 1 && guest.lid == 1 && guest.frames == 8);
    assert(f.backend.reset_generation == 1);
    close_fixture(&f);
}
static void backpressure_and_failure_bounds(void) {
    Fixture f; init(&f); assert(skr_evdev_input_pump(&f.backend, 32) == 2);
    Guest guest = {.tracking = {-1, -1}}; consume(&f, &guest); script(&f);
    const SkrVirtioInputEvent empty_report = {EV_SYN, SYN_REPORT, 0};
    for (unsigned index = 0; index < SKR_VIRTIO_INPUT_PENDING_EVENTS; ++index)
        assert(skr_virtio_input_enqueue_report(&f.input, &empty_report, 1) == SKR_VIRTIO_INPUT_QUEUED);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_KEY, KEY_A, 1);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_REL, REL_X, 3);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_SYN, SYN_REPORT, 0);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_KEY, KEY_A, 0);
    assert(skr_evdev_input_pump(&f.backend, 32) == 0 && f.calls == 3 && f.next == 3);
    assert(f.backend.ready == 1 && f.backend.counts[0] == 3);
    assert(skr_evdev_input_pump(&f.backend, 32) == 0 && f.calls == 3);
    consume(&f, &guest);
    assert(skr_evdev_input_pump(&f.backend, 1) == 1 && f.calls == 4 && f.next == 4);
    consume(&f, &guest); assert(guest.key_a == 1 && guest.relative_x == 3);
    assert(f.backend.counts[0] == 1 && !f.input.pending_count);
    script(&f);
    for (unsigned index = 0; index < SKR_VIRTIO_INPUT_REPORT_EVENTS; ++index)
        step(&f, LIBEVDEV_READ_FLAG_NORMAL, 0, EV_KEY, KEY_A, (int)(index & 1u));
    assert(skr_evdev_input_pump(&f.backend, 512) == -EOVERFLOW && !f.input.pending_count);
    unsigned calls = f.calls;
    assert(skr_evdev_input_pump(&f.backend, 1) == -EOVERFLOW && f.calls == calls);
    close_fixture(&f);
    init(&f); assert(skr_evdev_input_pump(&f.backend, 32) == 2); script(&f);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, -EINTR, 0, 0, 0);
    step(&f, LIBEVDEV_READ_FLAG_NORMAL, -ENODEV, 0, 0, 0);
    assert(skr_evdev_input_pump(&f.backend, 1) == 0 && !f.backend.error);
    assert(skr_evdev_input_pump(&f.backend, 1) == -ENODEV);
    assert(skr_evdev_input_pump(&f.backend, 1) == -ENODEV && f.calls == 2);
    close_fixture(&f);
}
static void initialization_failures_and_strings(void) {
    Fixture f; prepare(&f);
    SkrEvdevInput before = f.backend; SkrVirtioInput input_before = f.input;
    assert(!fcntl(f.pipefd[0], F_SETFL, 0));
    assert(skr_evdev_input_init(&f.backend, &f.input, f.pipefd[0]) == -EINVAL && !f.factories);
    assert(!fcntl(f.pipefd[1], F_SETFL, O_NONBLOCK));
    assert(skr_evdev_input_init(&f.backend, &f.input, f.pipefd[1]) == -EINVAL && !f.factories);
    assert(skr_evdev_input_init(&f.backend, &f.input, -1) == -EBADF && !f.factories);
    assert(!memcmp(&before, &f.backend, sizeof before) && !memcmp(&input_before, &f.input, sizeof input_before));
    assert(!fcntl(f.pipefd[0], F_SETFL, O_NONBLOCK));
    char name[140]; memset(name, 'A', 127); memcpy(name + 127, "\xf0\x9f\x8e\xae-suffix", 12); name[139] = 0;
    libevdev_set_name(f.native, name);
    assert(!skr_evdev_input_init(&f.backend, &f.input, f.pipefd[0]));
    assert(f.input.info.name_size == 127 && f.input.info.name[126] == 'A' && f.input.info.name[127] == 0);
    assert(skr_evdev_input_init(&f.backend, &f.input, f.pipefd[0]) == -EBUSY);
    assert(skr_evdev_input_pump(&f.backend, 0) == -EINVAL && skr_evdev_input_pump(&f.backend, 4097) == -EINVAL);
    close_fixture(&f);
    prepare(&f);
    for (unsigned code = 0; code < 256; ++code) enable(f.native, EV_KEY, code);
    before = f.backend; input_before = f.input;
    assert(skr_evdev_input_init(&f.backend, &f.input, f.pipefd[0]) == -EOVERFLOW);
    assert(!memcmp(&before, &f.backend, sizeof before) && !memcmp(&input_before, &f.input, sizeof input_before));
    close_fixture(&f); /* Failed initializer already freed the native context. */
    prepare(&f); assert(!libevdev_disable_event_code(f.native, EV_ABS, ABS_MT_SLOT));
    assert(skr_evdev_input_init(&f.backend, &f.input, f.pipefd[0]) == -ENOTSUP);
    close_fixture(&f);
    memset(&f, 0, sizeof f); assert(!pipe(f.pipefd)); assert(!fcntl(f.pipefd[0], F_SETFL, O_NONBLOCK));
    active = NULL; /* Actual libevdev ioctl initialization on a non-input fd. */
    assert(skr_evdev_input_init(&f.backend, &f.input, f.pipefd[0]) < 0 && !f.backend.native && !f.input.initialized);
    assert(fcntl(f.pipefd[0], F_GETFL) >= 0); close_fixture(&f);
}
int main(void) {
    snapshot_and_capabilities();
    framing_drop_and_reset();
    backpressure_and_failure_bounds();
    initialization_failures_and_strings();
    puts("Linux libevdev adapter capabilities, state snapshots, MT resync, backpressure and fd ownership: PASS");
    return 0;
}
