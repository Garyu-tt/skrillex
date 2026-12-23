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

static void setup(Fixture *fixture) {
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
                               sizeof fixture->used, SKR_MACHINE_WRITE) ==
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

static void check_invalid_used_length_after_completion(void) {
    Fixture fixture;
    setup(&fixture);
    memcpy(fixture.input + 2, "bus", 3);
    descriptor(&fixture, 3, INPUT_ADDRESS + 2, 3, NEXT, 0);
    descriptor(&fixture, 0, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 1);
    descriptor(&fixture, 1, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
    offer(&fixture, 3);
    HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
    int interrupt = 0;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 1 && interrupt && fixture.queue.completed == 1);

    memcpy(fixture.input + 2, "new", 3);
    offer(&fixture, 3);
    uint8_t used_before[sizeof fixture.used], output_before[sizeof fixture.output];
    uint8_t avail_before[sizeof fixture.available];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(output_before, fixture.output, sizeof output_before);
    memcpy(avail_before, fixture.available, sizeof avail_before);
    state.reported = UINT32_MAX;
    interrupt = 1;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(state.calls == 2 && !interrupt && fixture.queue.completed == 1);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    assert(!memcmp(output_before, fixture.output, sizeof output_before));
    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));

    state.reported = 0;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 3 && interrupt && fixture.queue.completed == 2);
    assert(get(fixture.used + 2, 2) == 2 && get(fixture.used + 12, 4) == 3 &&
           get(fixture.used + 16, 4) == 3);
    assert(!memcmp(used_before + 4, fixture.used + 4, 8));
    assert(!memcmp(used_before + 20, fixture.used + 20, sizeof fixture.used - 20));
    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
    assert(fixture.output[1] == 'n' && !memcmp(fixture.output + 6, "ew", 2));
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && state.calls == 3 && !interrupt);
}

static void check_overrun_repair(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int interrupt = 0;
    descriptor(&fixture, 0, UINT64_MAX, 0, 0, 0);
    descriptor(&fixture, 1, UINT64_MAX, 0, 0, 0);
    offer(&fixture, 0);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && interrupt && fixture.queue.completed == 1);
    offer(&fixture, 1);
    uint8_t used_before[sizeof fixture.used];
    memcpy(used_before, fixture.used, sizeof used_before);
    put(fixture.available + 2, 2, 1 + SIZE + 1);
    for (unsigned retry = 0; retry < 2; ++retry) {
        interrupt = 1;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !interrupt && fixture.queue.completed == 1);
        assert(!memcmp(used_before, fixture.used, sizeof used_before));
    }
    put(fixture.available + 2, 2, 2);
    put(fixture.available, 2, 1);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && !interrupt && fixture.queue.completed == 2);
    assert(get(fixture.used + 2, 2) == 2 && get(fixture.used + 12, 4) == 1);
    assert(!memcmp(used_before + 4, fixture.used + 4, 8));
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == 2 && !interrupt);
}

static SkrVirtioSplitDisposition blocked_empty_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == 1 && !segments[0].length &&
           !segments[0].readable && !segments[0].writable);
    *used_length = 0;
    return SKR_VIRTIO_SPLIT_BLOCKED;
}

static void check_full_ring(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int interrupt = 0;
    for (unsigned i = 0; i < SIZE; ++i) {
        descriptor(&fixture, i, UINT64_MAX, 0, 0, 0);
        offer(&fixture, (uint16_t)(SIZE - 1 - i));
    }
    uint8_t used_before[sizeof fixture.used], available_before[sizeof fixture.available];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(available_before, fixture.available, sizeof available_before);
    unsigned blocked_calls = 0;
    for (unsigned retry = 0; retry < 2; ++retry) {
        interrupt = 1;
        assert(skr_virtio_split_service(&fixture.queue, blocked_empty_request,
                                       &blocked_calls, &interrupt) == SKR_VIRTIO_SPLIT_RETRY);
        assert(blocked_calls == retry + 1 && !interrupt && !fixture.queue.completed);
        assert(!memcmp(used_before, fixture.used, sizeof used_before));
        assert(!memcmp(available_before, fixture.available, sizeof available_before));
    }
    for (unsigned i = 0; i < SIZE; ++i) {
        const unsigned suppress = i % 2;
        if (i == 1) {
            uint8_t mid_used[sizeof fixture.used];
            memcpy(mid_used, fixture.used, sizeof mid_used);
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, blocked_empty_request,
                                               &blocked_calls, &interrupt) == SKR_VIRTIO_SPLIT_RETRY);
                assert(blocked_calls == retry + 3 && !interrupt && calls == 1 &&
                       fixture.queue.completed == 1);
                assert(!memcmp(mid_used, fixture.used, sizeof mid_used));
                assert(!memcmp(available_before, fixture.available, sizeof available_before));
            }
        }
        if (i == 2) {
            uint8_t mid_used[sizeof fixture.used], bad_available[sizeof fixture.available];
            memcpy(mid_used, fixture.used, sizeof mid_used);
            put(fixture.available + 4 + i * 2, 2, SIZE);
            memcpy(bad_available, fixture.available, sizeof bad_available);
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls,
                                               &interrupt) == SKR_VIRTIO_SPLIT_MALFORMED);
                assert(calls == i && !interrupt && fixture.queue.completed == i);
                assert(!memcmp(mid_used, fixture.used, sizeof mid_used));
                assert(!memcmp(bad_available, fixture.available, sizeof bad_available));
            }
            put(fixture.available + 4 + i * 2, 2, SIZE - 1 - i);
            assert(!memcmp(available_before, fixture.available, sizeof available_before));
        }
        if (i == 3) {
            uint8_t mid_used[sizeof fixture.used], bad_desc[sizeof fixture.descriptors];
            memcpy(mid_used, fixture.used, sizeof mid_used);
            descriptor(&fixture, 0, UINT64_MAX, 0, NEXT, 0);
            memcpy(bad_desc, fixture.descriptors, sizeof bad_desc);
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls,
                                               &interrupt) == SKR_VIRTIO_SPLIT_MALFORMED);
                assert(calls == i && !interrupt && fixture.queue.completed == i);
                assert(!memcmp(mid_used, fixture.used, sizeof mid_used));
                assert(!memcmp(available_before, fixture.available, sizeof available_before));
                assert(!memcmp(bad_desc, fixture.descriptors, sizeof bad_desc));
            }
            descriptor(&fixture, 0, UINT64_MAX, 0, 0, 0);
        }
        put(fixture.available, 2, suppress);
        put(available_before, 2, suppress);
        interrupt = (int)suppress;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == i + 1 && interrupt == !suppress && fixture.queue.completed == i + 1);
        assert(!memcmp(available_before, fixture.available, sizeof available_before));
        assert(get(fixture.used + 2, 2) == i + 1);
        for (unsigned j = 0; j <= i; ++j) {
            assert(get(fixture.used + 4 + j * 8, 4) == SIZE - 1 - j);
            assert(get(fixture.used + 8 + j * 8, 4) == 0);
        }
    }
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == SIZE && !interrupt);
    /* Refill a drained ring, overwriting only the next used slot. */
    memcpy(used_before, fixture.used, sizeof used_before);
    offer(&fixture, 1);
    put(fixture.available, 2, 0);
    memcpy(available_before, fixture.available, sizeof available_before);
    interrupt = 0;
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == SIZE + 1 && interrupt && fixture.queue.completed == SIZE + 1);
    assert(get(fixture.used + 2, 2) == SIZE + 1);
    assert(get(fixture.used + 4, 4) == 1 && get(fixture.used + 8, 4) == 0);
    assert(!memcmp(used_before + 12, fixture.used + 12, sizeof fixture.used - 12));
    assert(!memcmp(available_before, fixture.available, sizeof available_before));
    memcpy(used_before, fixture.used, sizeof used_before);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == SIZE + 1 && !interrupt);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    /* Two new heads wrap to distinct slots, including a blocked first attempt. */
    offer(&fixture, 2);
    offer(&fixture, 3);
    put(fixture.available, 2, 1);
    memcpy(available_before, fixture.available, sizeof available_before);
    interrupt = 1;
    const unsigned previous_blocked = blocked_calls;
    assert(skr_virtio_split_service(&fixture.queue, blocked_empty_request,
                                   &blocked_calls, &interrupt) == SKR_VIRTIO_SPLIT_RETRY);
    assert(blocked_calls == previous_blocked + 1 && !interrupt &&
           calls == SIZE + 1 && fixture.queue.completed == SIZE + 1);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    assert(!memcmp(available_before, fixture.available, sizeof available_before));
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned slot = 1 + i;
        memcpy(used_before, fixture.used, sizeof used_before);
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == SIZE + 2 + i && !interrupt && fixture.queue.completed == SIZE + 2 + i);
        assert(get(fixture.used + 2, 2) == SIZE + 2 + i);
        assert(get(fixture.used + 4 + slot * 8, 4) == 2 + i &&
               get(fixture.used + 8 + slot * 8, 4) == 0);
        assert(!memcmp(used_before + 4, fixture.used + 4, slot * 8));
        assert(!memcmp(used_before + 12 + slot * 8, fixture.used + 12 + slot * 8,
                       sizeof fixture.used - (12 + slot * 8)));
        assert(!memcmp(available_before, fixture.available, sizeof available_before));
    }
    memcpy(used_before, fixture.used, sizeof used_before);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == SIZE + 3 && !interrupt);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    /* Re-enable interrupts on the next refill, crossing the physical ring end. */
    offer(&fixture, 0);
    offer(&fixture, 1);
    put(fixture.available, 2, 0);
    memcpy(available_before, fixture.available, sizeof available_before);
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned slot = (SIZE - 1 + i) % SIZE;
        memcpy(used_before, fixture.used, sizeof used_before);
        if (i == 1) {
            /* Reject invalid flags after the first completion crossed the ring end. */
            uint8_t malformed_available[sizeof fixture.available];
            put(fixture.available, 2, 2);
            memcpy(malformed_available, fixture.available, sizeof malformed_available);
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
                       SKR_VIRTIO_SPLIT_MALFORMED);
                assert(calls == SIZE + 4 && !interrupt && fixture.queue.completed == SIZE + 4);
                assert(!memcmp(used_before, fixture.used, sizeof used_before));
                assert(!memcmp(malformed_available, fixture.available, sizeof malformed_available));
            }
            put(fixture.available, 2, 0);
            assert(!memcmp(available_before, fixture.available, sizeof available_before));
        }
        interrupt = 0;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == SIZE + 4 + i && interrupt && fixture.queue.completed == SIZE + 4 + i);
        assert(get(fixture.used + 2, 2) == SIZE + 4 + i);
        assert(get(fixture.used + 4 + slot * 8, 4) == i &&
               get(fixture.used + 8 + slot * 8, 4) == 0);
        for (unsigned j = 0; j < SIZE; ++j)
            if (j != slot)
                assert(!memcmp(used_before + 4 + j * 8, fixture.used + 4 + j * 8, 8));
        assert(!memcmp(available_before, fixture.available, sizeof available_before));
    }
    memcpy(used_before, fixture.used, sizeof used_before);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == SIZE + 5 && !interrupt);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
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

static void check_host_alias_retry(void) {
    Fixture fixture;
    setup(&fixture);
    assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, fixture.available,
                               sizeof fixture.available, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    offer(&fixture, 0);
    descriptor(&fixture, 0, ALIAS_ADDRESS + 4, 2, 0, 0);
    uint8_t used_before[sizeof fixture.used], avail_before[sizeof fixture.available];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(avail_before, fixture.available, sizeof avail_before);
    unsigned calls = 0;
    for (unsigned retry = 0; retry < 2; ++retry) {
        int interrupt = 1;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(!calls && !interrupt && !fixture.queue.completed);
        assert(!memcmp(used_before, fixture.used, sizeof used_before));
        assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
    }
    descriptor(&fixture, 0, UINT64_MAX, 0, 0, 0);
    int interrupt = 0;
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && interrupt && fixture.queue.completed == 1);
    assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 4, 4) == 0 &&
           get(fixture.used + 8, 4) == 0);
    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == 1 && !interrupt);
}

static void check_failed_reinit_preserves_progress(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int interrupt = 0;
    descriptor(&fixture, 2, UINT64_MAX, 0, 0, 0);
    descriptor(&fixture, 1, UINT64_MAX, 0, 0, 0);
    offer(&fixture, 2);
    offer(&fixture, 1);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && interrupt && fixture.queue.completed == 1);
    uint8_t used_before[sizeof fixture.used], avail_before[sizeof fixture.available];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(avail_before, fixture.available, sizeof avail_before);
    const SkrVirtioSplitLayout good = fixture.queue.layout;
    SkrVirtioSplitLayout bad = good;
    bad.available = DEVICE_ADDRESS;
    assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, bad) ==
           SKR_VIRTIO_SPLIT_MEMORY_FAULT);
    bad = good;
    bad.descriptors++;
    assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, bad) ==
           SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
    assert(fixture.queue.machine == &fixture.machine && fixture.queue.completed == 1);
    assert(fixture.queue.layout.descriptors == good.descriptors &&
           fixture.queue.layout.available == good.available &&
           fixture.queue.layout.used == good.used && fixture.queue.layout.size == good.size);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
    assert(!fixture.mmio_calls && calls == 1);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && interrupt && fixture.queue.completed == 2);
    assert(get(fixture.used + 2, 2) == 2 &&
           get(fixture.used + 4, 4) == 2 && get(fixture.used + 12, 4) == 1);
    assert(!memcmp(used_before + 4, fixture.used + 4, 8));
    assert(!memcmp(used_before + 20, fixture.used + 20, sizeof fixture.used - 20));
    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY && calls == 2 && !interrupt);
}

static SkrVirtioSplitDisposition invalid_empty_length(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == 1 && !segments[0].length && !segments[0].readable && !segments[0].writable);
    *used_length = 1;
    return SKR_VIRTIO_SPLIT_COMPLETE;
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
            if (calls == UINT16_MAX) {
                uint8_t used_before[sizeof fixture.used];
                memcpy(used_before, fixture.used, sizeof used_before);
                descriptor(&fixture, head, INPUT_ADDRESS, 1, NEXT, (uint16_t)head);
                for (unsigned retry = 0; retry < 2; ++retry) {
                    int interrupt = 1;
                    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(!interrupt && calls == UINT16_MAX && fixture.queue.completed == UINT16_MAX);
                    assert(!memcmp(used_before, fixture.used, sizeof used_before));
                }
                descriptor(&fixture, head, UINT64_MAX, 0, 0, 0);
                uint8_t avail_before[sizeof fixture.available];
                memcpy(avail_before, fixture.available, sizeof avail_before);
                uint8_t desc_before[sizeof fixture.descriptors];
                memcpy(desc_before, fixture.descriptors, sizeof desc_before);
                unsigned blocked_calls = 0;
                for (unsigned retry = 0; retry < 2; ++retry) {
                    int interrupt = 1;
                    assert(skr_virtio_split_service(&fixture.queue, blocked_empty_request, &blocked_calls, &interrupt) ==
                           SKR_VIRTIO_SPLIT_RETRY);
                    assert(blocked_calls == retry + 1 && !interrupt && fixture.queue.completed == UINT16_MAX);
                    assert(!memcmp(used_before, fixture.used, sizeof used_before));
                    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                    assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                }
                unsigned invalid_calls = 0;
                for (unsigned retry = 0; retry < 2; ++retry) {
                    int interrupt = 1;
                    assert(skr_virtio_split_service(&fixture.queue, invalid_empty_length, &invalid_calls, &interrupt) ==
                           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
                    assert(invalid_calls == retry + 1 && !interrupt && fixture.queue.completed == UINT16_MAX);
                    assert(!memcmp(used_before, fixture.used, sizeof used_before));
                    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                    assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                }
            }
            /* Suppress exactly the completion that wraps the used index; the
             * next completion must notify again when the driver clears the flag. */
            const int wrap = calls == UINT16_MAX;
            put(fixture.available, 2, (unsigned)wrap);
            if (calls == UINT32_C(65536)) {
                /* The driver's wrapped index must still obey the queue bound.
                 * Repair only the offered index; the pending batch must survive. */
                uint8_t wrapped_avail[sizeof fixture.available];
                uint8_t wrapped_used[sizeof fixture.used];
                uint8_t wrapped_desc[sizeof fixture.descriptors];
                memcpy(wrapped_avail, fixture.available, sizeof wrapped_avail);
                memcpy(wrapped_used, fixture.used, sizeof wrapped_used);
                memcpy(wrapped_desc, fixture.descriptors, sizeof wrapped_desc);
                const uint32_t offered = get(fixture.available + 2, 2);
                assert(offered == SIZE);
                put(fixture.available + 2, 2, SIZE + 1);
                uint8_t malformed_avail[sizeof fixture.available];
                memcpy(malformed_avail, fixture.available, sizeof malformed_avail);
                for (unsigned retry = 0; retry < 2; ++retry) {
                    int overrun_irq = 1;
                    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &overrun_irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(!overrun_irq && calls == UINT32_C(65536) && fixture.queue.completed == 0);
                    assert(!memcmp(wrapped_used, fixture.used, sizeof wrapped_used));
                    assert(!memcmp(malformed_avail, fixture.available, sizeof malformed_avail));
                    assert(!memcmp(wrapped_desc, fixture.descriptors, sizeof wrapped_desc));
                }
                put(fixture.available + 2, 2, offered);
                assert(!memcmp(wrapped_avail, fixture.available, sizeof wrapped_avail));
                assert(get(fixture.available, 2) == 0);
                assert(get(fixture.available + 4, 2) == 0);
                const size_t offsets[] = {0, 4};
                const unsigned invalid[] = {2, SIZE};
                for (size_t field = 0; field < 2; ++field) {
                    put(fixture.available + offsets[field], 2, invalid[field]);
                    memcpy(malformed_avail, fixture.available, sizeof malformed_avail);
                    for (unsigned retry = 0; retry < 2; ++retry) {
                        int malformed_irq = 1;
                        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &malformed_irq) ==
                               SKR_VIRTIO_SPLIT_MALFORMED);
                        assert(!malformed_irq && calls == UINT32_C(65536) && fixture.queue.completed == 0);
                        assert(!memcmp(wrapped_used, fixture.used, sizeof wrapped_used));
                        assert(!memcmp(malformed_avail, fixture.available, sizeof malformed_avail));
                        assert(!memcmp(wrapped_desc, fixture.descriptors, sizeof wrapped_desc));
                    }
                    put(fixture.available + offsets[field], 2, 0);
                    assert(!memcmp(wrapped_avail, fixture.available, sizeof wrapped_avail));
                }
                uint8_t used_before[sizeof fixture.used];
                uint8_t avail_before[sizeof fixture.available];
                uint8_t desc_before[sizeof fixture.descriptors];
                memcpy(used_before, fixture.used, sizeof used_before);
                memcpy(avail_before, fixture.available, sizeof avail_before);
                memcpy(desc_before, fixture.descriptors, sizeof desc_before);
                unsigned blocked_calls = 0;
                int retry_irq = 1;
                assert(skr_virtio_split_service(&fixture.queue, blocked_empty_request, &blocked_calls, &retry_irq) ==
                       SKR_VIRTIO_SPLIT_RETRY);
                assert(blocked_calls == 1 && !retry_irq && fixture.queue.completed == 0);
                assert(!memcmp(used_before, fixture.used, sizeof used_before));
                assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                unsigned invalid_calls = 0;
                for (unsigned retry = 0; retry < 2; ++retry) {
                    retry_irq = 1;
                    assert(skr_virtio_split_service(&fixture.queue, invalid_empty_length, &invalid_calls, &retry_irq) ==
                           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
                    assert(invalid_calls == retry + 1 && !retry_irq && fixture.queue.completed == 0);
                    assert(!memcmp(used_before, fixture.used, sizeof used_before));
                    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                    assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                }
            }
            if (calls == UINT32_C(65537)) {
                /* A malformed second chain cannot undo the first completion. */
                uint8_t used_before[sizeof fixture.used];
                uint8_t avail_before[sizeof fixture.available];
                uint8_t desc_before[sizeof fixture.descriptors];
                memcpy(used_before, fixture.used, sizeof used_before);
                memcpy(avail_before, fixture.available, sizeof avail_before);
                descriptor(&fixture, head, UINT64_MAX, 0, NEXT, (uint16_t)head);
                memcpy(desc_before, fixture.descriptors, sizeof desc_before);
                for (unsigned retry = 0; retry < 2; ++retry) {
                    int invalid_irq = 1;
                    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &invalid_irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(!invalid_irq && calls == UINT32_C(65537) && fixture.queue.completed == 1);
                    assert(get(fixture.used + 2, 2) == 1);
                    assert(!memcmp(used_before, fixture.used, sizeof used_before));
                    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                    assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                }
                descriptor(&fixture, head, UINT64_MAX, 0, 0, 0);
                memcpy(desc_before, fixture.descriptors, sizeof desc_before);
                unsigned blocked_calls = 0;
                int retry_irq = 1;
                assert(skr_virtio_split_service(&fixture.queue, blocked_empty_request, &blocked_calls, &retry_irq) ==
                       SKR_VIRTIO_SPLIT_RETRY);
                assert(blocked_calls == 1 && !retry_irq && fixture.queue.completed == 1);
                assert(!memcmp(used_before, fixture.used, sizeof used_before));
                assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                unsigned invalid_calls = 0;
                for (unsigned retry = 0; retry < 2; ++retry) {
                    retry_irq = 1;
                    assert(skr_virtio_split_service(&fixture.queue, invalid_empty_length, &invalid_calls, &retry_irq) ==
                           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
                    assert(invalid_calls == retry + 1 && !retry_irq && fixture.queue.completed == 1);
                    assert(get(fixture.used + 2, 2) == 1);
                    assert(!memcmp(used_before, fixture.used, sizeof used_before));
                    assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                    assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
                }
            }
            int interrupt = wrap;
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(interrupt == !wrap);
            if (calls == UINT32_C(65536)) {
                assert(fixture.queue.completed == 0 && get(fixture.used + 2, 2) == 0);
            } else if (calls == UINT32_C(65537)) {
                assert(fixture.queue.completed == 1 && get(fixture.used + 2, 2) == 1);
            }
            assert(get(fixture.used + 4 + head * 8, 4) == head &&
                   get(fixture.used + 8 + head * 8, 4) == 0);
        }
        uint8_t drained_used[sizeof fixture.used];
        memcpy(drained_used, fixture.used, sizeof drained_used);
        unsigned completed_calls = calls;
        for (unsigned retry = 0; retry < 2; ++retry) {
            int interrupt = 1;
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(!interrupt && calls == completed_calls);
            assert(!memcmp(drained_used, fixture.used, sizeof drained_used));
        }
        assert(get(fixture.used + 2, 2) == ((uint32_t)calls & UINT16_MAX));
    }
    assert(calls == UINT32_C(65536) + SIZE);
}

static SkrVirtioSplitDisposition write_one_byte(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == 1 && segments[0].device_writable && segments[0].writable &&
           !segments[0].readable && segments[0].length == 1);
    segments[0].writable[0] = (uint8_t)*calls;
    *used_length = 1;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static SkrVirtioSplitDisposition oversized_writable_completion(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *attempts = context;
    ++*attempts;
    assert(count == 1 && segments[0].device_writable && segments[0].writable &&
           !segments[0].readable && segments[0].length == 1);
    *used_length = 2;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static SkrVirtioSplitDisposition block_writable_byte(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *attempts = context;
    ++*attempts;
    assert(count == 1 && segments[0].device_writable && segments[0].writable &&
           !segments[0].readable && segments[0].length == 1);
    *used_length = 0;
    return SKR_VIRTIO_SPLIT_BLOCKED;
}

static void check_writable_completion_rollover(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    for (unsigned slot = 0; slot < SIZE; ++slot)
        descriptor(&fixture, slot, OUTPUT_ADDRESS + slot, 1, WRITE, 0);
    for (uint32_t i = 0; i < UINT32_C(65538); ++i) {
        const unsigned head = (i + 1) % SIZE;
        const unsigned used_slot = i % SIZE;
        offer(&fixture, (uint16_t)head);
        uint8_t expected[sizeof fixture.used];
        memcpy(expected, fixture.used, sizeof expected);
        put(expected + 2, 2, i + 1);
        put(expected + 4 + used_slot * 8, 4, head);
        put(expected + 8 + used_slot * 8, 4, 1);
        uint8_t output[sizeof fixture.output];
        memcpy(output, fixture.output, sizeof output);
        output[head] = (uint8_t)(i + 1);
        /* Suppress only the writable completion that wraps the index. */
        const int wrap = i == UINT32_C(65535);
        put(fixture.available, 2, wrap ? 1 : 0);
        int interrupt = wrap;
        if (wrap || i == UINT32_C(65536)) {
            uint8_t used_before[sizeof fixture.used], output_before[sizeof fixture.output];
            uint8_t avail_before[sizeof fixture.available], desc_before[sizeof fixture.descriptors];
            memcpy(used_before, fixture.used, sizeof used_before);
            memcpy(output_before, fixture.output, sizeof output_before);
            memcpy(avail_before, fixture.available, sizeof avail_before);
            memcpy(desc_before, fixture.descriptors, sizeof desc_before);
            unsigned attempts = 0;
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, oversized_writable_completion,
                                                &attempts, &interrupt) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
                assert(!interrupt && attempts == retry + 1 && calls == i &&
                       fixture.queue.completed == (uint16_t)i);
                assert(!memcmp(used_before, fixture.used, sizeof used_before));
                assert(!memcmp(output_before, fixture.output, sizeof output_before));
                assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
            }
            assert(skr_virtio_split_service(&fixture.queue, oversized_writable_completion,
                                            &attempts, NULL) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
            assert(attempts == 3 && calls == i && fixture.queue.completed == (uint16_t)i);
            assert(!memcmp(used_before, fixture.used, sizeof used_before));
            assert(!memcmp(output_before, fixture.output, sizeof output_before));
            assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
            assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
            attempts = 0;
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, block_writable_byte,
                                                &attempts, &interrupt) == SKR_VIRTIO_SPLIT_RETRY);
                assert(!interrupt && attempts == retry + 1 && calls == i &&
                       fixture.queue.completed == (uint16_t)i);
                assert(!memcmp(used_before, fixture.used, sizeof used_before));
                assert(!memcmp(output_before, fixture.output, sizeof output_before));
                assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
            }
            assert(skr_virtio_split_service(&fixture.queue, block_writable_byte,
                                            &attempts, NULL) == SKR_VIRTIO_SPLIT_RETRY);
            assert(attempts == 3 && calls == i && fixture.queue.completed == (uint16_t)i);
            assert(!memcmp(used_before, fixture.used, sizeof used_before));
            assert(!memcmp(output_before, fixture.output, sizeof output_before));
            assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
            assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
            interrupt = wrap;
        }
        const int ignore_irq = i == UINT32_C(65537);
        assert(skr_virtio_split_service(&fixture.queue, write_one_byte, &calls,
                                        ignore_irq ? NULL : &interrupt) == SKR_VIRTIO_SPLIT_OK);
        assert((ignore_irq || interrupt == !wrap) && calls == i + 1 &&
               fixture.queue.completed == (uint16_t)(i + 1));
        assert(!memcmp(expected, fixture.used, sizeof expected));
        assert(!memcmp(output, fixture.output, sizeof output));
        if (wrap || i == UINT32_C(65536)) {
            uint8_t avail_before[sizeof fixture.available];
            uint8_t desc_before[sizeof fixture.descriptors];
            memcpy(avail_before, fixture.available, sizeof avail_before);
            memcpy(desc_before, fixture.descriptors, sizeof desc_before);
            for (unsigned retry = 0; retry < 2; ++retry) {
                interrupt = 1;
                assert(skr_virtio_split_service(&fixture.queue, write_one_byte, &calls, &interrupt) ==
                       SKR_VIRTIO_SPLIT_EMPTY);
                assert(!interrupt && calls == i + 1 && fixture.queue.completed == (uint16_t)(i + 1));
                assert(!memcmp(expected, fixture.used, sizeof expected));
                assert(!memcmp(output, fixture.output, sizeof output));
                assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
                assert(!memcmp(desc_before, fixture.descriptors, sizeof desc_before));
            }
        }
    }
    uint8_t used_after[sizeof fixture.used], output_after[sizeof fixture.output];
    uint8_t avail_after[sizeof fixture.available], desc_after[sizeof fixture.descriptors];
    memcpy(used_after, fixture.used, sizeof used_after);
    memcpy(output_after, fixture.output, sizeof output_after);
    memcpy(avail_after, fixture.available, sizeof avail_after);
    memcpy(desc_after, fixture.descriptors, sizeof desc_after);
    assert(skr_virtio_split_service(&fixture.queue, write_one_byte, &calls, NULL) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == UINT32_C(65538) && fixture.queue.completed == 2);
    assert(!memcmp(used_after, fixture.used, sizeof used_after));
    assert(!memcmp(output_after, fixture.output, sizeof output_after));
    assert(!memcmp(avail_after, fixture.available, sizeof avail_after));
    assert(!memcmp(desc_after, fixture.descriptors, sizeof desc_after));
}

/* Exercise the aggregate writable length of a chained request, not just a
 * single segment, on both sides of the 16-bit index boundary. */
static void check_chained_completion_rollover(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned empty_calls = 0;
    descriptor(&fixture, 3, UINT64_MAX, 0, 0, 0);
    for (uint32_t i = 0; i < UINT32_C(65535); ++i) {
        offer(&fixture, 3);
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &empty_calls, NULL) ==
               SKR_VIRTIO_SPLIT_OK);
    }
    assert(empty_calls == UINT32_C(65535) && fixture.queue.completed == UINT16_MAX);
    descriptor(&fixture, 0, INPUT_ADDRESS, 3, NEXT, 1);
    descriptor(&fixture, 1, OUTPUT_ADDRESS, 1, NEXT | WRITE, 2);
    descriptor(&fixture, 2, OUTPUT_ADDRESS + 4, 2, WRITE, 0);
    HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 4};
    for (unsigned i = 0; i < 2; ++i) {
        fixture.input[0] = (uint8_t)(0x81 + i);
        fixture.input[1] = (uint8_t)(0x91 + i);
        fixture.input[2] = (uint8_t)(0xa1 + i);
        offer(&fixture, 0);
        uint8_t expected[sizeof fixture.used], output[sizeof fixture.output];
        uint8_t avail[sizeof fixture.available], desc[sizeof fixture.descriptors];
        memcpy(expected, fixture.used, sizeof expected);
        memcpy(output, fixture.output, sizeof output);
        memcpy(avail, fixture.available, sizeof avail);
        memcpy(desc, fixture.descriptors, sizeof desc);
        state.reported = 4;
        int irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(!irq && state.calls == 2 * i + 1 &&
               fixture.queue.completed == (uint16_t)(UINT32_C(65535) + i));
        assert(!memcmp(expected, fixture.used, sizeof expected));
        assert(!memcmp(output, fixture.output, sizeof output));
        assert(!memcmp(avail, fixture.available, sizeof avail));
        assert(!memcmp(desc, fixture.descriptors, sizeof desc));
        const unsigned slot = (UINT32_C(65535) + i) % SIZE;
        put(expected + 2, 2, i);
        put(expected + 4 + slot * 8, 4, 0);
        put(expected + 8 + slot * 8, 4, 3);
        output[0] = fixture.input[0];
        memcpy(output + 4, fixture.input + 1, 2);
        state.reported = 0;
        assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(irq && state.calls == 2 * i + 2 && fixture.queue.completed == i);
        assert(!memcmp(expected, fixture.used, sizeof expected));
        assert(!memcmp(output, fixture.output, sizeof output));
        assert(!memcmp(avail, fixture.available, sizeof avail));
        assert(!memcmp(desc, fixture.descriptors, sizeof desc));
    }
}

int main(void) {
    check_chained_completion_rollover();
    check_writable_completion_rollover();
    check_normal_and_backpressure();
    check_invalid_used_length_after_completion();
    check_overrun_repair();
    check_full_ring();
    check_layout();
    check_malformed_chain();
    check_host_alias_retry();
    check_failed_reinit_preserves_progress();
    check_index_rollover();
    puts("VirtIO split ring bounds, permissions, backpressure and rollover: PASS");
    return 0;
}
