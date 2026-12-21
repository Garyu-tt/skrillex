/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_split.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define DESC_ADDRESS UINT64_C(0x1290000000)
#define AVAIL_ADDRESS (DESC_ADDRESS + UINT64_C(0x1000))
#define USED_ADDRESS (DESC_ADDRESS + UINT64_C(0x2000))
#define INPUT_ADDRESS (DESC_ADDRESS + UINT64_C(0x3000))
#define OUTPUT_ADDRESS (DESC_ADDRESS + UINT64_C(0x4000))
#define DEVICE_ADDRESS (DESC_ADDRESS + UINT64_C(0x5000))
#define ALIAS_ADDRESS (DESC_ADDRESS + UINT64_C(0x6000))
#define SPLIT_ADDRESS (DESC_ADDRESS + UINT64_C(0x7000))

enum { SIZE = 4, NEXT = 1, WRITE = 2, INDIRECT = 4 };

typedef struct Fixture {
    SkrMachine machine;
    SkrVirtioSplit queue;
    uint8_t descriptors[SIZE * 16];
    uint8_t available[4 + SIZE * 2];
    uint8_t used[4 + SIZE * 8];
    uint8_t input[16];
    uint8_t output[16];
    unsigned mmio_calls;
} Fixture;

typedef struct HandlerState {
    unsigned calls;
    SkrVirtioSplitDisposition disposition;
    uint32_t reported;
} HandlerState;

static void put(uint8_t *destination, unsigned size, uint64_t value) {
    for (unsigned index = 0; index < size; ++index) {
        destination[index] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t get(const uint8_t *source, unsigned size) {
    uint32_t value = 0;
    for (unsigned index = 0; index < size; ++index)
        value |= (uint32_t)source[index] << (8 * index);
    return value;
}

static void descriptor(Fixture *fixture, unsigned slot, uint64_t address,
                       uint32_t length, uint16_t flags, uint16_t next) {
    assert(slot < SIZE);
    uint8_t *entry = fixture->descriptors + slot * 16;
    put(entry, 8, address);
    put(entry + 8, 4, length);
    put(entry + 12, 2, flags);
    put(entry + 14, 2, next);
}

static void offer(Fixture *fixture, uint16_t head) {
    unsigned current = get(fixture->available + 2, 2);
    put(fixture->available + 4 + (current % SIZE) * 2, 2, head);
    put(fixture->available + 2, 2, current + 1);
}

static int read_mmio(void *context, uint64_t offset, uint8_t *data, size_t size) {
    Fixture *fixture = context;
    (void)offset;
    (void)data;
    (void)size;
    ++fixture->mmio_calls;
    return 0;
}

static void setup_permissions(Fixture *fixture, unsigned used_permissions) {
    memset(fixture, 0, sizeof *fixture);
    memset(fixture->used, 0x7d, sizeof fixture->used);
    memset(fixture->output, 0x5a, sizeof fixture->output);
    assert(skr_machine_map_ram(&fixture->machine, DESC_ADDRESS, fixture->descriptors,
                               sizeof fixture->descriptors, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, AVAIL_ADDRESS, fixture->available,
                               sizeof fixture->available, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, USED_ADDRESS, fixture->used,
                               sizeof fixture->used, used_permissions) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, INPUT_ADDRESS, fixture->input,
                               sizeof fixture->input, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, OUTPUT_ADDRESS, fixture->output,
                               sizeof fixture->output, SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&fixture->machine, DEVICE_ADDRESS, 16,
                                SKR_MACHINE_READ, fixture, read_mmio, NULL) ==
           SKR_MACHINE_OK);
    SkrVirtioSplitLayout layout = {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, SIZE};
    assert(skr_virtio_split_init(&fixture->queue, &fixture->machine, layout) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(get(fixture->used, 4) == 0 && fixture->used[4] == 0x7d);
}

static void setup(Fixture *fixture) {
    setup_permissions(fixture, SKR_MACHINE_WRITE);
}

static SkrVirtioSplitDisposition copy_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 3);
    assert(!segments[0].device_writable && segments[0].length == 3 &&
           segments[0].readable && !segments[0].writable);
    assert(segments[1].device_writable && segments[1].length == 1 &&
           segments[1].writable && !segments[1].readable);
    assert(segments[2].device_writable && segments[2].length == 2 &&
           segments[2].writable && !segments[2].readable);
    if (state->disposition != SKR_VIRTIO_SPLIT_COMPLETE)
        return state->disposition;
    if (!state->reported) {
        segments[1].writable[0] = segments[0].readable[0];
        memcpy(segments[2].writable, segments[0].readable + 1, 2);
    }
    *used_length = state->reported ? state->reported : 3;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static SkrVirtioSplitDisposition empty_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == 1 && !segments[0].length &&
           !segments[0].readable && !segments[0].writable);
    *used_length = 0;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_normal_and_backpressure(void) {
    Fixture fixture;
    setup(&fixture);
    int interrupt = 1;
    HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(!state.calls && !interrupt);

    memcpy(fixture.input + 2, "bus", 3);
    descriptor(&fixture, 3, INPUT_ADDRESS + 2, 3, NEXT, 0);
    descriptor(&fixture, 0, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 1);
    descriptor(&fixture, 1, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
    offer(&fixture, 3);
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_RETRY);
    assert(state.calls == 1 && !interrupt && fixture.used[4] == 0x7d &&
           get(fixture.used + 2, 2) == 0 && fixture.output[1] == 0x5a);
    state.disposition = SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(state.calls == 2 && !interrupt && get(fixture.used + 2, 2) == 0);
    state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
    state.reported = 4;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(state.calls == 3 && !interrupt && get(fixture.used + 2, 2) == 0);
    state.reported = 0;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 4 && interrupt && get(fixture.used, 2) == 0);
    assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 4, 4) == 3 &&
           get(fixture.used + 8, 4) == 3 && fixture.used[12] == 0x7d);
    assert(fixture.output[0] == 0x5a && fixture.output[1] == 'b' &&
           fixture.output[2] == 0x5a && !memcmp(fixture.output + 6, "us", 2) &&
           fixture.output[8] == 0x5a);
    assert(get(fixture.descriptors + 12, 2) == (WRITE | NEXT) &&
           get(fixture.available + 2, 2) == 1 && get(fixture.available + 4, 2) == 3);
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(state.calls == 4 && !interrupt);
    put(fixture.available + 2, 2, 0);
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(state.calls == 4 && !interrupt && get(fixture.used + 2, 2) == 1);
    put(fixture.available, 2, 1);
    put(fixture.available + 2, 2, 1);
    offer(&fixture, 3);
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 5 && !interrupt && get(fixture.used + 2, 2) == 2);
    assert(get(fixture.used + 12, 4) == 3 && get(fixture.used + 16, 4) == 3);
}

static void check_layout(void) {
    Fixture fixture;
    setup(&fixture);
    SkrVirtioSplitLayout good = fixture.queue.layout;
    SkrVirtioSplitLayout invalid[] = {
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 0},
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 3},
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 512},
        {DESC_ADDRESS + 1, AVAIL_ADDRESS, USED_ADDRESS, SIZE},
        {DESC_ADDRESS, AVAIL_ADDRESS + 1, USED_ADDRESS, SIZE},
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS + 2, SIZE},
        {DESC_ADDRESS, DESC_ADDRESS + 16, USED_ADDRESS, SIZE}
    };
    for (size_t index = 0; index < sizeof invalid / sizeof invalid[0]; ++index)
        assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, invalid[index]) ==
               SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
    SkrVirtioSplitLayout inaccessible[] = {
        {DEVICE_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, SIZE},
        {DESC_ADDRESS, DEVICE_ADDRESS, USED_ADDRESS, SIZE},
        {DESC_ADDRESS, AVAIL_ADDRESS, INPUT_ADDRESS, SIZE},
        {DESC_ADDRESS, UINT64_MAX - 1, USED_ADDRESS, SIZE}
    };
    for (size_t index = 0; index < sizeof inaccessible / sizeof inaccessible[0]; ++index)
        assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, inaccessible[index]) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
    assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, fixture.descriptors + 16,
                               12, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    good.available = ALIAS_ADDRESS;
    assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, good) ==
           SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
    assert(fixture.queue.layout.available == AVAIL_ADDRESS && !fixture.mmio_calls);
}

static void check_malformed_chain(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int interrupt = 1;
    struct {
        uint64_t address;
        uint32_t length;
        uint16_t flags;
        uint16_t next;
        SkrVirtioSplitStatus expected;
    } cases[] = {
        {INPUT_ADDRESS, 1, NEXT, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {INPUT_ADDRESS, 1, NEXT, SIZE, SKR_VIRTIO_SPLIT_MALFORMED},
        {INPUT_ADDRESS, 1, 8, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {INPUT_ADDRESS, 1, INDIRECT, 0, SKR_VIRTIO_SPLIT_UNSUPPORTED},
        {INPUT_ADDRESS, 1, WRITE, 0, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
        {OUTPUT_ADDRESS, 1, 0, 0, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
        {DEVICE_ADDRESS, 1, 0, 0, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
        {INPUT_ADDRESS + 15, 2, 0, 0, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
        {DESC_ADDRESS, 1, 0, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {AVAIL_ADDRESS + 5, 1, 0, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {USED_ADDRESS + 8, 1, WRITE, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {ALIAS_ADDRESS + 8, 1, WRITE, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {SPLIT_ADDRESS, 2, 0, 0, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
        {UINT64_MAX, 2, 0, 0, SKR_VIRTIO_SPLIT_MEMORY_FAULT}
    };
    uint8_t first = 0, second = 0;
    assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, fixture.used,
                               sizeof fixture.used, SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS, &first, 1,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS + 1, &second, 1,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    offer(&fixture, 0);
    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; ++index) {
        descriptor(&fixture, 0, cases[index].address, cases[index].length,
                   cases[index].flags, cases[index].next);
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               cases[index].expected);
        assert(!calls && !interrupt && !fixture.mmio_calls &&
               get(fixture.used + 2, 2) == 0 && fixture.used[4] == 0x7d);
    }
    descriptor(&fixture, 0, OUTPUT_ADDRESS, 2, WRITE | NEXT, 1);
    descriptor(&fixture, 1, INPUT_ADDRESS, 2, 0, 0);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    put(fixture.available + 4, 2, SIZE);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    put(fixture.available + 2, 2, SIZE + 1);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    put(fixture.available + 2, 2, 1);
    put(fixture.available, 2, 2);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !interrupt && get(fixture.used + 2, 2) == 0);
}

static void check_idle_rebind(void) {
    Fixture saved, restored;
    setup(&saved);
    setup_permissions(&restored, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    SkrVirtioSplitLayout l = saved.queue.layout;
    unsigned calls = 0;
    int interrupt = 1;
    for (unsigned head = 0; head < SIZE; ++head)
        descriptor(&saved, head, UINT64_MAX, 0, 0, 0);
    /* Finish one request in the old machine and retain both flags. */
    put(saved.available, 2, 1);
    put(saved.used, 2, 1);
    offer(&saved, 3);
    assert(skr_virtio_split_service(&saved.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && !interrupt && saved.queue.completed == 1);
    memcpy(restored.descriptors, saved.descriptors, sizeof saved.descriptors);
    memcpy(restored.available, saved.available, sizeof saved.available);
    memcpy(restored.used, saved.used, sizeof saved.used);
    assert(skr_virtio_split_rebind_idle(&restored.queue, &restored.machine,
                                        l, saved.queue.completed) == SKR_VIRTIO_SPLIT_OK);
    assert(restored.queue.machine == &restored.machine && restored.queue.completed == 1);
    assert(memcmp(restored.used, saved.used, sizeof saved.used) == 0);
    assert(memcmp(restored.available, saved.available, sizeof saved.available) == 0);
    assert(memcmp(restored.descriptors, saved.descriptors, sizeof saved.descriptors) == 0);
    assert(skr_virtio_split_service(&restored.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !interrupt);
    offer(&restored, 2);
    assert(skr_virtio_split_service(&restored.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && !interrupt && get(restored.used, 2) == 1);
    assert(get(restored.used + 2, 2) == 2 && get(restored.used + 4, 4) == 3 &&
           get(restored.used + 12, 4) == 2 && get(saved.used + 2, 2) == 1);

    put(restored.available, 2, 0);
    put(restored.available + 2, 2, UINT16_MAX);
    put(restored.used + 2, 2, UINT16_MAX);
    assert(skr_virtio_split_rebind_idle(&restored.queue, &restored.machine, l,
                                        UINT16_MAX) == SKR_VIRTIO_SPLIT_OK);
    offer(&restored, 1);
    assert(skr_virtio_split_service(&restored.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 3 && interrupt && restored.queue.completed == 0 &&
           get(restored.used + 2, 2) == 0 && get(restored.used + 4 + 8 * (SIZE - 1), 4) == 1);
}

static void check_rebind_rejected(void) {
    Fixture target, prior;
    setup_permissions(&target, SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    setup(&prior);
    SkrVirtioSplitLayout l = target.queue.layout;
    assert(skr_virtio_split_rebind_idle(NULL, &target.machine, l, 0) ==
           SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
    assert(skr_virtio_split_rebind_idle(&prior.queue, NULL, l, 0) ==
           SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
    assert(skr_virtio_split_rebind_idle(&target.queue, &prior.machine, l, 0) ==
           SKR_VIRTIO_SPLIT_MEMORY_FAULT);
    SkrVirtioSplitLayout invalid = l;
    invalid.used++;
    assert(skr_virtio_split_rebind_idle(&prior.queue, &target.machine, invalid, 0) ==
           SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
    invalid = l;
    invalid.available = DEVICE_ADDRESS;
    assert(skr_virtio_split_rebind_idle(&prior.queue, &target.machine, invalid, 0) ==
           SKR_VIRTIO_SPLIT_MEMORY_FAULT);
    assert(target.mmio_calls == 0);
    const struct {
        uint16_t flags, used_flags, available, used, completed;
        SkrVirtioSplitStatus status;
    } cases[] = {
        {0, 0, 3, 3, 2, SKR_VIRTIO_SPLIT_MALFORMED},
        {2, 0, 3, 3, 3, SKR_VIRTIO_SPLIT_MALFORMED},
        {0, 2, 3, 3, 3, SKR_VIRTIO_SPLIT_MALFORMED},
        {0, 0, 3, 4, 4, SKR_VIRTIO_SPLIT_MALFORMED},
        {0, 0, 5, 0, 0, SKR_VIRTIO_SPLIT_MALFORMED},
        {0, 0, 4, 0, 0, SKR_VIRTIO_SPLIT_RETRY},
        {0, 0, 0, UINT16_MAX, UINT16_MAX, SKR_VIRTIO_SPLIT_RETRY}
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        put(target.available, 2, cases[i].flags);
        put(target.available + 2, 2, cases[i].available);
        put(target.used, 2, cases[i].used_flags);
        put(target.used + 2, 2, cases[i].used);
        unsigned char before[sizeof target], old[sizeof prior.queue];
        memcpy(before, &target, sizeof target);
        memcpy(old, &prior.queue, sizeof prior.queue);
        assert(skr_virtio_split_rebind_idle(&prior.queue, &target.machine, l,
                                            cases[i].completed) == cases[i].status);
        assert(memcmp(before, &target, sizeof target) == 0);
        assert(memcmp(old, &prior.queue, sizeof prior.queue) == 0);
    }
}

static void check_index_rollover(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    for (unsigned head = 0; head < SIZE; ++head)
        descriptor(&fixture, head, UINT64_MAX, 0, 0, 0);
    for (uint32_t batch = 0; batch < UINT32_C(65536) / SIZE + 1; ++batch) {
        for (unsigned head = 0; head < SIZE; ++head)
            offer(&fixture, (uint16_t)head);
        for (unsigned head = 0; head < SIZE; ++head) {
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, NULL) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(get(fixture.used + 4 + head * 8, 4) == head &&
                   get(fixture.used + 8 + head * 8, 4) == 0);
        }
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, NULL) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(get(fixture.used + 2, 2) == ((uint32_t)calls & UINT16_MAX));
    }
    assert(calls == UINT32_C(65536) + SIZE);
}

int main(void) {
    check_normal_and_backpressure();
    check_layout();
    check_malformed_chain();
    check_index_rollover();
    check_idle_rebind();
    check_rebind_rejected();
    puts("VirtIO split ring bounds, permissions, backpressure and rollover: PASS");
    return 0;
}
