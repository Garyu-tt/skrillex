/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_split.h"

#include <assert.h>
#include <stddef.h>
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

/* The full 256-entry direct chain must fit the visited bitmap and segment
 * array, including index 255. A cycle at that index must never call a device. */
static SkrVirtioSplitDisposition maximum_chain_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == SKR_VIRTIO_SPLIT_MAX_SIZE);
    for (size_t i = 0; i + 1 < count; ++i)
        assert(!segments[i].length && !segments[i].device_writable &&
               !segments[i].readable && !segments[i].writable);
    assert(segments[count - 1].device_writable && segments[count - 1].length == 1 &&
           segments[count - 1].writable && !segments[count - 1].readable);
    segments[count - 1].writable[0] = 0xa5;
    *used_length = 1;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_maximum_direct_chain(uint16_t initial) {
    enum { N = SKR_VIRTIO_SPLIT_MAX_SIZE };
    SkrMachine machine = {0};
    SkrVirtioSplit queue;
    uint8_t desc[N * 16] = {0}, avail[4 + N * 2] = {0}, used[4 + N * 8];
    uint8_t output = 0x5a;
    memset(used, 0x7d, sizeof used);
    assert(skr_machine_map_ram(&machine, DESC_ADDRESS, desc, sizeof desc, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, AVAIL_ADDRESS, avail, sizeof avail, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, USED_ADDRESS, used, sizeof used, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, OUTPUT_ADDRESS, &output, 1, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_virtio_split_init(&queue, &machine,
           (SkrVirtioSplitLayout){DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, N}) == SKR_VIRTIO_SPLIT_OK);
    for (unsigned i = 0; i < N; ++i) {
        uint8_t *d = desc + i * 16;
        put(d, 8, UINT64_MAX);
        put(d + 12, 2, NEXT);
        put(d + 14, 2, (i + 1) % N);
    }
    queue.completed = initial;
    const uint16_t next = (uint16_t)(initial + 1u);
    const unsigned slot = initial & (N - 1u);
    put(used + 2, 2, initial);
    put(avail + 2, 2, next);
    uint8_t before[sizeof used];
    memcpy(before, used, sizeof before);
    unsigned calls = 0;
    int irq = 1;
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !irq && queue.completed == initial &&
           !memcmp(before, used, sizeof before) && output == 0x5a);
    put(desc + (N - 1) * 16 + 14, 2, N);
    irq = 1;
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !irq && queue.completed == initial &&
           !memcmp(before, used, sizeof before) && output == 0x5a);
    uint8_t *last = desc + (N - 1) * 16;
    put(last, 8, OUTPUT_ADDRESS);
    put(last + 8, 4, 1);
    put(last + 12, 2, WRITE);
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    put(before + 2, 2, next);
    put(before + 4 + slot * 8, 4, 0);
    put(before + 8 + slot * 8, 4, 1);
    assert(calls == 1 && irq && queue.completed == next &&
           !memcmp(before, used, sizeof before) && output == 0xa5);
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq);
}

/* A full pending batch can straddle the 16-bit index wrap. A malformed
 * later head must not roll back the completed prefix or consume its slot. */
static void check_wrapped_batch_fault_repair(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int interrupt = 1;
    for (unsigned head = 0; head < SIZE; ++head)
        descriptor(&fixture, head, UINT64_MAX, 0, 0, 0);
    fixture.queue.completed = UINT16_MAX - 1;
    put(fixture.used + 2, 2, UINT16_MAX - 1);
    put(fixture.available + 2, 2, UINT16_MAX - 1);
    for (unsigned head = 0; head < SIZE; ++head)
        offer(&fixture, (uint16_t)head);
    descriptor(&fixture, 1, UINT64_MAX, 0, NEXT, SIZE);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && interrupt && fixture.queue.completed == UINT16_MAX);
    assert(get(fixture.used + 2, 2) == UINT16_MAX);
    assert(get(fixture.used + 4 + 2 * 8, 4) == 0);
    assert(get(fixture.used + 8 + 2 * 8, 4) == 0);
    uint8_t before[sizeof fixture.used];
    memcpy(before, fixture.used, sizeof before);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        interrupt = 1;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !interrupt && fixture.queue.completed == UINT16_MAX);
        assert(!memcmp(before, fixture.used, sizeof before));
    }
    descriptor(&fixture, 1, UINT64_MAX, 0, 0, 0);
    put(fixture.available, 2, 1);
    for (unsigned head = 1; head < SIZE; ++head) {
        unsigned slot = (head + 2) % SIZE;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == head + 1 && !interrupt);
        assert(get(fixture.used + 4 + slot * 8, 4) == head);
        assert(get(fixture.used + 8 + slot * 8, 4) == 0);
        assert(get(fixture.used + 2, 2) == head - 1);
    }
    assert(fixture.queue.completed == 2);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &interrupt) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == SIZE && !interrupt && !fixture.mmio_calls);
}

/* A fault in the last segment must prevent the entire chain from reaching
 * the device, even after an earlier chain already wrote guest RAM. */
static SkrVirtioSplitDisposition write_batch_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    if (count == 1) {
        assert(segments[0].device_writable && segments[0].length == 1);
        segments[0].writable[0] = 0xa1;
        *used_length = 1;
    } else {
        assert(count == 3 && !segments[0].device_writable &&
               segments[0].length == 2 && segments[0].readable);
        assert(segments[1].device_writable && segments[1].length == 1 &&
               segments[2].device_writable && segments[2].length == 1);
        segments[1].writable[0] = segments[0].readable[0];
        segments[2].writable[0] = segments[0].readable[1];
        *used_length = 2;
    }
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_late_segment_fault_after_write(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int irq = 0;
    fixture.input[0] = 0xb2;
    fixture.input[1] = 0xc3;
    descriptor(&fixture, 0, OUTPUT_ADDRESS, 1, WRITE, 0);
    descriptor(&fixture, 1, INPUT_ADDRESS, 2, NEXT, 2);
    descriptor(&fixture, 2, OUTPUT_ADDRESS + 3, 1, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DEVICE_ADDRESS, 1, WRITE, 0);
    offer(&fixture, 0);
    offer(&fixture, 1);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && fixture.queue.completed == 1);
    assert(fixture.output[0] == 0xa1 && get(fixture.used + 4, 4) == 0 &&
           get(fixture.used + 8, 4) == 1);
    uint8_t before[sizeof fixture.used], output_before[sizeof fixture.output];
    memcpy(before, fixture.used, sizeof before);
    memcpy(output_before, fixture.output, sizeof output_before);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(calls == 1 && !irq && !fixture.mmio_calls &&
               fixture.queue.completed == 1);
        assert(!memcmp(before, fixture.used, sizeof before));
        assert(!memcmp(output_before, fixture.output, sizeof output_before));
    }
    descriptor(&fixture, 3, OUTPUT_ADDRESS + 7, 1, WRITE, 0);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    output_before[3] = 0xb2;
    output_before[7] = 0xc3;
    assert(!memcmp(output_before, fixture.output, sizeof output_before));
    put(before + 2, 2, 2);
    put(before + 12, 4, 1);
    put(before + 16, 4, 2);
    assert(!memcmp(before, fixture.used, sizeof before));
    assert(calls == 2 && irq && fixture.queue.completed == 2);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 2 && !irq && !fixture.mmio_calls);
}


/* A late segment can alias the used ring via a different GPA. A valid
 * earlier segment and already completed head must not hide that fault. */
static void check_late_alias_after_write(void) {
    Fixture fixture;
    setup(&fixture);
    assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, fixture.used,
                               sizeof fixture.used, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    unsigned calls = 0;
    int irq = 0;
    fixture.input[0] = 0xb2;
    fixture.input[1] = 0xc3;
    descriptor(&fixture, 0, OUTPUT_ADDRESS, 1, WRITE, 0);
    descriptor(&fixture, 1, INPUT_ADDRESS, 2, NEXT, 2);
    descriptor(&fixture, 2, OUTPUT_ADDRESS + 3, 1, WRITE | NEXT, 3);
    descriptor(&fixture, 3, ALIAS_ADDRESS + 2, 1, WRITE, 0);
    offer(&fixture, 0);
    offer(&fixture, 1);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && fixture.queue.completed == 1);
    assert(fixture.output[0] == 0xa1 && get(fixture.used + 2, 2) == 1);
    uint8_t used_before[sizeof fixture.used], output_before[sizeof fixture.output];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(output_before, fixture.output, sizeof output_before);
    const uint64_t bad[] = {ALIAS_ADDRESS + 2, USED_ADDRESS + 12, ALIAS_ADDRESS + 31};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        descriptor(&fixture, 3, bad[i], 1, WRITE, 0);
        irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !irq && !fixture.mmio_calls && fixture.queue.completed == 1);
        assert(!memcmp(used_before, fixture.used, sizeof used_before));
        assert(!memcmp(output_before, fixture.output, sizeof output_before));
    }
    descriptor(&fixture, 3, OUTPUT_ADDRESS + 7, 1, WRITE, 0);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    output_before[3] = 0xb2;
    output_before[7] = 0xc3;
    put(used_before + 2, 2, 2);
    put(used_before + 12, 4, 1);
    put(used_before + 16, 4, 2);
    assert(!memcmp(output_before, fixture.output, sizeof output_before));
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    assert(calls == 2 && irq && fixture.queue.completed == 2);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 2 && !irq && !fixture.mmio_calls);
}

/* Read-only aliases of queue metadata are rejected as well as writable
 * aliases. Zero-length descriptors do not access their nominal address. */
static void check_read_alias_and_empty_boundary(void) {
    Fixture fixture;
    setup(&fixture);
    assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, fixture.descriptors,
                               sizeof fixture.descriptors, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS, fixture.available,
                               sizeof fixture.available, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS + 0x100,
                               fixture.used, sizeof fixture.used,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    unsigned calls = 0;
    int irq = 0;
    offer(&fixture, 0);
    const uint64_t bad[] = {
        ALIAS_ADDRESS, ALIAS_ADDRESS + sizeof fixture.descriptors - 1,
        SPLIT_ADDRESS, SPLIT_ADDRESS + sizeof fixture.available - 1,
        SPLIT_ADDRESS + 0x100, SPLIT_ADDRESS + 0x100 + sizeof fixture.used - 1
    };
    uint8_t used_before[sizeof fixture.used], output_before[sizeof fixture.output];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(output_before, fixture.output, sizeof output_before);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        descriptor(&fixture, 0, bad[i], 1, 0, 0);
        irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(!calls && !irq && !fixture.queue.completed && !fixture.mmio_calls);
        assert(!memcmp(used_before, fixture.used, sizeof used_before));
        assert(!memcmp(output_before, fixture.output, sizeof output_before));
    }
    descriptor(&fixture, 0, bad[5], 0, 0, 0);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    put(used_before + 2, 2, 1);
    put(used_before + 4, 4, 0);
    put(used_before + 8, 4, 0);
    assert(!memcmp(used_before, fixture.used, sizeof used_before));
    assert(!memcmp(output_before, fixture.output, sizeof output_before));
    assert(calls == 1 && irq && fixture.queue.completed == 1);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq && !fixture.mmio_calls);
}

/* Failed initialization must not clobber an existing queue or either
 * backing span, even when different guest addresses alias host ring metadata. */
static void check_init_alias_atomicity(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
    for (unsigned first = 0; first < 3; ++first) {
        for (unsigned second = first + 1; second < 3; ++second) {
            /* Both host-pointer orderings must reject a one-byte overlap. */
            for (unsigned reverse = 0; reverse < 2; ++reverse) {
                size_t first_offset = reverse ? sizes[second] - 1 : 0;
                size_t second_offset = reverse ? 0 : sizes[first] - 1;
                Fixture fixture;
                setup(&fixture);
                unsigned calls = 0;
                int irq = 0;
                descriptor(&fixture, 0, INPUT_ADDRESS, 0, 0, 0);
                offer(&fixture, 0);
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                       SKR_VIRTIO_SPLIT_OK);
                assert(calls == 1 && irq && fixture.queue.completed == 1);

                uint8_t backing[128], before[128], used_before[sizeof fixture.used];
                memset(backing, 0x93, sizeof backing);
                memcpy(before, backing, sizeof before);
                memcpy(used_before, fixture.used, sizeof used_before);
                assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, backing + first_offset,
                                           sizes[first], permissions[first]) == SKR_MACHINE_OK);
                assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS,
                                           backing + second_offset,
                                           sizes[second], permissions[second]) == SKR_MACHINE_OK);
                SkrVirtioSplitLayout layout = fixture.queue.layout;
                uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
                *addresses[first] = ALIAS_ADDRESS;
                *addresses[second] = SPLIT_ADDRESS;
                assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, layout) ==
                       SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
                assert(fixture.queue.machine == &fixture.machine &&
                       fixture.queue.layout.descriptors == DESC_ADDRESS &&
                       fixture.queue.layout.available == AVAIL_ADDRESS &&
                       fixture.queue.layout.used == USED_ADDRESS &&
                       fixture.queue.layout.size == SIZE && fixture.queue.completed == 1);
                assert(!memcmp(backing, before, sizeof backing));
                assert(!memcmp(fixture.used, used_before, sizeof used_before));
                assert(!fixture.mmio_calls);
                offer(&fixture, 0);
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                       SKR_VIRTIO_SPLIT_OK);
                assert(calls == 2 && irq && fixture.queue.completed == 2);
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                       SKR_VIRTIO_SPLIT_EMPTY);
                assert(calls == 2 && !irq);
            }
        }
    }
}

/* Half-open guest and host spans may both touch without aliasing.
 * Reverse the guest address order relative to host backing for every pair. */
static void check_init_adjacent_spans(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
    for (unsigned first = 0; first < 3; ++first) {
        for (unsigned second = 0; second < 3; ++second) {
            if (first == second) continue;
            Fixture fixture;
            setup(&fixture);
            uint8_t backing[128], expected[128];
            memset(backing, 0x93, sizeof backing);
            memset(backing + 1, 0, sizes[first] + sizes[second]);
            memcpy(expected, backing, sizeof expected);
            const uint64_t second_guest = ALIAS_ADDRESS + (16 - sizes[second] % 16) % 16;
            const uint64_t first_guest = second_guest + sizes[second];
            assert(skr_machine_map_ram(&fixture.machine, first_guest, backing + 1,
                                       sizes[first], permissions[first]) == SKR_MACHINE_OK);
            assert(skr_machine_map_ram(&fixture.machine, second_guest,
                                       backing + 1 + sizes[first], sizes[second],
                                       permissions[second]) == SKR_MACHINE_OK);
            SkrVirtioSplitLayout layout = fixture.queue.layout;
            uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
            *addresses[first] = first_guest;
            *addresses[second] = second_guest;
            assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, layout) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(fixture.queue.completed == 0 && !memcmp(backing, expected, sizeof backing));
            uint8_t *desc = first == 0 ? backing + 1 : second == 0 ? backing + 1 + sizes[first] : fixture.descriptors;
            uint8_t *avail = first == 1 ? backing + 1 : second == 1 ? backing + 1 + sizes[first] : fixture.available;
            uint8_t *used = first == 2 ? backing + 1 : second == 2 ? backing + 1 + sizes[first] : fixture.used;
            put(desc, 8, INPUT_ADDRESS);
            put(avail + 2, 2, 1);
            unsigned calls = 0;
            int irq = 0;
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(calls == 1 && irq && fixture.queue.completed == 1 && get(used + 2, 2) == 1);
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(calls == 1 && !irq && !fixture.mmio_calls);
            assert(backing[0] == 0x93 && backing[1 + sizes[first] + sizes[second]] == 0x93);
        }
    }
}

/* Reject invalid ring mappings without resetting a live queue. */
static void check_init_mapping_fault_atomicity(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned denied[] = {SKR_MACHINE_WRITE, SKR_MACHINE_WRITE, SKR_MACHINE_READ};
    for (unsigned role = 0; role < 3; ++role) {
        Fixture fixture;
        setup(&fixture);
        unsigned calls = 0;
        int irq = 0;
        descriptor(&fixture, 0, INPUT_ADDRESS, 0, 0, 0);
        offer(&fixture, 0);
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq && fixture.queue.completed == 1);
        uint8_t backing[128], before[128], used_before[sizeof fixture.used];
        memset(backing, 0x93, sizeof backing);
        memcpy(before, backing, sizeof before);
        memcpy(used_before, fixture.used, sizeof used_before);
        assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, backing,
                                   sizes[role], denied[role]) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS, backing + 64,
                                   sizes[role] - 1,
                                   role == 2 ? SKR_MACHINE_WRITE : SKR_MACHINE_READ) ==
               SKR_MACHINE_OK);
        /* Keep an offered request pending throughout all rejected layouts. */
        offer(&fixture, 0);
        uint8_t available_before[sizeof fixture.available];
        uint8_t descriptors_before[sizeof fixture.descriptors];
        memcpy(available_before, fixture.available, sizeof available_before);
        memcpy(descriptors_before, fixture.descriptors, sizeof descriptors_before);
        const uint64_t faults[] = {ALIAS_ADDRESS, SPLIT_ADDRESS, DEVICE_ADDRESS,
                                   SPLIT_ADDRESS + 0x1000};
        for (unsigned i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
            SkrVirtioSplitLayout layout = fixture.queue.layout;
            uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
            *addresses[role] = faults[i];
            assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, layout) ==
                   SKR_VIRTIO_SPLIT_MEMORY_FAULT);
            assert(fixture.queue.machine == &fixture.machine &&
                   fixture.queue.layout.descriptors == DESC_ADDRESS &&
                   fixture.queue.layout.available == AVAIL_ADDRESS &&
                   fixture.queue.layout.used == USED_ADDRESS &&
                   fixture.queue.layout.size == SIZE && fixture.queue.completed == 1);
            assert(!memcmp(backing, before, sizeof backing));
            assert(!memcmp(fixture.used, used_before, sizeof used_before));
            assert(!memcmp(available_before, fixture.available, sizeof available_before));
            assert(!memcmp(descriptors_before, fixture.descriptors, sizeof descriptors_before));
            assert(calls == 1 && !fixture.mmio_calls);
        }
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 2 && irq && fixture.queue.completed == 2);
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 2 && !irq && !fixture.mmio_calls);
    }
}

/* Reject malformed layout parameters without consuming an offered request. */
static void check_pending_invalid_layout(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int irq = 0;
    descriptor(&fixture, 0, INPUT_ADDRESS, 0, 0, 0);
    offer(&fixture, 0);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    offer(&fixture, 0);
    uint8_t desc[sizeof fixture.descriptors], avail[sizeof fixture.available];
    uint8_t used[sizeof fixture.used];
    memcpy(desc, fixture.descriptors, sizeof desc);
    memcpy(avail, fixture.available, sizeof avail);
    memcpy(used, fixture.used, sizeof used);
    const SkrVirtioSplitLayout invalid[] = {
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 0},
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 3},
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 512},
        {DESC_ADDRESS + 1, AVAIL_ADDRESS, USED_ADDRESS, SIZE},
        {DESC_ADDRESS, AVAIL_ADDRESS + 1, USED_ADDRESS, SIZE},
        {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS + 2, SIZE}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, invalid[i]) ==
               SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
        assert(fixture.queue.machine == &fixture.machine &&
               fixture.queue.layout.descriptors == DESC_ADDRESS &&
               fixture.queue.layout.available == AVAIL_ADDRESS &&
               fixture.queue.layout.used == USED_ADDRESS &&
               fixture.queue.layout.size == SIZE && fixture.queue.completed == 1);
        assert(!memcmp(desc, fixture.descriptors, sizeof desc));
        assert(!memcmp(avail, fixture.available, sizeof avail));
        assert(!memcmp(used, fixture.used, sizeof used));
        assert(calls == 1 && !fixture.mmio_calls);
    }
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && irq && fixture.queue.completed == 2);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 2 && !irq && !fixture.mmio_calls);
}

/* Failed reinitialization must preserve a full queue across index wrap. */
static void check_pending_wrapped_reinit(void) {
    Fixture fixture;
    setup(&fixture);
    fixture.queue.completed = UINT16_MAX;
    put(fixture.used + 2, 2, UINT16_MAX);
    put(fixture.available + 2, 2, UINT16_MAX);
    for (unsigned i = 0; i < SIZE; ++i) {
        descriptor(&fixture, (uint16_t)i, UINT64_MAX, 0, 0, 0);
        offer(&fixture, (uint16_t)i);
    }
    uint8_t desc[sizeof fixture.descriptors], avail[sizeof fixture.available];
    uint8_t used[sizeof fixture.used];
    memcpy(desc, fixture.descriptors, sizeof desc);
    memcpy(avail, fixture.available, sizeof avail);
    memcpy(used, fixture.used, sizeof used);
    SkrVirtioSplitLayout bad = fixture.queue.layout;
    bad.used = DEVICE_ADDRESS;
    assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, bad) ==
           SKR_VIRTIO_SPLIT_MEMORY_FAULT);
    bad = fixture.queue.layout;
    bad.size = 3;
    assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, bad) ==
           SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
    assert(skr_virtio_split_init(&fixture.queue, NULL, fixture.queue.layout) ==
           SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
    assert(fixture.queue.machine == &fixture.machine &&
           fixture.queue.layout.descriptors == DESC_ADDRESS &&
           fixture.queue.layout.available == AVAIL_ADDRESS &&
           fixture.queue.layout.used == USED_ADDRESS &&
           fixture.queue.layout.size == SIZE && fixture.queue.completed == UINT16_MAX);
    assert(!memcmp(desc, fixture.descriptors, sizeof desc));
    assert(!memcmp(avail, fixture.available, sizeof avail));
    assert(!memcmp(used, fixture.used, sizeof used));
    unsigned calls = 0;
    int irq = 0;
    for (unsigned i = 0; i < SIZE; ++i) {
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        unsigned slot = (UINT16_MAX + i) % SIZE;
        assert(calls == i + 1 && irq && fixture.queue.completed == i);
        assert(get(fixture.used + 2, 2) == i);
        assert(get(fixture.used + 4 + slot * 8, 4) == i);
        assert(get(fixture.used + 8 + slot * 8, 4) == 0);
    }
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == SIZE && !irq && !fixture.mmio_calls);
    assert(!memcmp(desc, fixture.descriptors, sizeof desc));
    assert(!memcmp(avail, fixture.available, sizeof avail));
}

/* Retry and device refusal at rollover must preserve the entire used ring. */
static void check_wrapped_handler_retry(void) {
    Fixture fixture;
    setup(&fixture);
    memcpy(fixture.input + 2, "bus", 3);
    descriptor(&fixture, 3, INPUT_ADDRESS + 2, 3, NEXT, 0);
    descriptor(&fixture, 0, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 1);
    descriptor(&fixture, 1, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
    fixture.queue.completed = UINT16_MAX;
    put(fixture.used + 2, 2, UINT16_MAX);
    put(fixture.available + 2, 2, UINT16_MAX);
    descriptor(&fixture, 2, UINT64_MAX, 0, 0, 0);
    offer(&fixture, 3);
    offer(&fixture, 2);
    uint8_t used[sizeof fixture.used], output[sizeof fixture.output];
    uint8_t desc[sizeof fixture.descriptors], avail[sizeof fixture.available];
    memcpy(used, fixture.used, sizeof used);
    memcpy(output, fixture.output, sizeof output);
    memcpy(desc, fixture.descriptors, sizeof desc);
    memcpy(avail, fixture.available, sizeof avail);
    HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
    const SkrVirtioSplitDisposition dispositions[] = {
        SKR_VIRTIO_SPLIT_BLOCKED, SKR_VIRTIO_SPLIT_DEVICE_FAILED, SKR_VIRTIO_SPLIT_COMPLETE
    };
    const SkrVirtioSplitStatus statuses[] = {
        SKR_VIRTIO_SPLIT_RETRY, SKR_VIRTIO_SPLIT_DEVICE_ERROR, SKR_VIRTIO_SPLIT_DEVICE_ERROR
    };
    int irq = 1;
    for (unsigned i = 0; i < 3; ++i) {
        state.disposition = dispositions[i];
        state.reported = i == 2 ? 4 : 0;
        irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
               statuses[i]);
        assert(state.calls == i + 1 && !irq && fixture.queue.completed == UINT16_MAX);
        assert(!memcmp(used, fixture.used, sizeof used));
        assert(!memcmp(output, fixture.output, sizeof output));
        assert(!memcmp(desc, fixture.descriptors, sizeof desc));
        assert(!memcmp(avail, fixture.available, sizeof avail));
    }
    state.reported = 0;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 4 && irq && fixture.queue.completed == 0);
    assert(get(fixture.used + 2, 2) == 0);
    assert(get(fixture.used + 4 + 3 * 8, 4) == 3);
    assert(get(fixture.used + 8 + 3 * 8, 4) == 3);
    assert(!memcmp(used + 4, fixture.used + 4, 3 * 8));
    unsigned second_calls = 0;
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &second_calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 4 && second_calls == 1 && irq && fixture.queue.completed == 1);
    assert(get(fixture.used + 2, 2) == 1);
    assert(get(fixture.used + 4, 4) == 2 && get(fixture.used + 8, 4) == 0);
    assert(!memcmp(used + 12, fixture.used + 12, 2 * 8));
    assert(fixture.output[1] == 'b' && !memcmp(fixture.output + 6, "us", 2));
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(state.calls == 4 && second_calls == 1 && !irq && !fixture.mmio_calls);
    assert(!memcmp(desc, fixture.descriptors, sizeof desc));
    assert(!memcmp(avail, fixture.available, sizeof avail));
}

/* Refuse reserved flags after a completed prefix crosses rollover. */
static void check_wrapped_available_flag_repair(void) {
    for (unsigned suppress = 0; suppress <= 1; ++suppress) {
        Fixture f;
        setup(&f);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        descriptor(&f, 3, UINT64_MAX, 0, 0, 0);
        descriptor(&f, 1, UINT64_MAX, 0, 0, 0);
        offer(&f, 3);
        offer(&f, 1);
        put(f.available, 2, suppress);
        unsigned calls = 0;
        int irq = -1;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq == !suppress && f.queue.completed == 0);
        assert(get(f.used + 4 + 3 * 8, 4) == 3);
        uint8_t used[sizeof f.used], desc[sizeof f.descriptors], avail[sizeof f.available];
        memcpy(used, f.used, sizeof used);
        memcpy(desc, f.descriptors, sizeof desc);
        for (unsigned bit = 1; bit < 16; ++bit) {
            put(f.available, 2, suppress | (1u << bit));
            memcpy(avail, f.available, sizeof avail);
            irq = -1;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(calls == 1 && !irq && f.queue.completed == 0);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
        }
        put(f.available, 2, suppress);
        memcpy(avail, f.available, sizeof avail);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 2 && irq == !suppress && f.queue.completed == 1);
        assert(get(f.used + 2, 2) == 1);
        assert(get(f.used + 4, 4) == 1 && get(f.used + 8, 4) == 0);
        assert(!memcmp(used + 12, f.used + 12, sizeof used - 12));
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 2 && !irq && !f.mmio_calls);
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
    }
}

/* Invalid producer indices after rollover must leave a completed prefix intact. */
static void check_wrapped_producer_index_repair(void) {
    Fixture f;
    setup(&f);
    f.queue.completed = UINT16_MAX;
    put(f.used + 2, 2, UINT16_MAX);
    put(f.available + 2, 2, UINT16_MAX);
    descriptor(&f, 3, UINT64_MAX, 0, 0, 0);
    descriptor(&f, 1, UINT64_MAX, 0, 0, 0);
    offer(&f, 3);
    offer(&f, 1);
    unsigned calls = 0;
    int irq = -1;
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && f.queue.completed == 0);
    uint8_t used[sizeof f.used], desc[sizeof f.descriptors], avail[sizeof f.available];
    memcpy(used, f.used, sizeof used);
    memcpy(desc, f.descriptors, sizeof desc);
    const unsigned invalid[] = {SIZE + 1, UINT16_MAX, UINT16_MAX - 1};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        put(f.available + 2, 2, invalid[i]);
        memcpy(avail, f.available, sizeof avail);
        irq = -1;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !irq && f.queue.completed == 0);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
    }
    put(f.available + 2, 2, 1);
    memcpy(avail, f.available, sizeof avail);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && irq && f.queue.completed == 1);
    assert(get(f.used + 2, 2) == 1);
    assert(get(f.used + 4, 4) == 1 && get(f.used + 8, 4) == 0);
    assert(!memcmp(used + 12, f.used + 12, sizeof used - 12));
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 2 && !irq && !f.mmio_calls);
    assert(!memcmp(desc, f.descriptors, sizeof desc));
    assert(!memcmp(avail, f.available, sizeof avail));
}

/* An invalid available head after rollover cannot consume a valid suffix. */
static void check_wrapped_invalid_head_repair(void) {
    Fixture f;
    setup(&f);
    f.queue.completed = UINT16_MAX;
    put(f.used + 2, 2, UINT16_MAX);
    put(f.available + 2, 2, UINT16_MAX);
    descriptor(&f, 3, UINT64_MAX, 0, 0, 0);
    descriptor(&f, 1, UINT64_MAX, 0, 0, 0);
    descriptor(&f, 2, UINT64_MAX, 0, 0, 0);
    offer(&f, 3);
    offer(&f, 1);
    offer(&f, 2);
    unsigned calls = 0;
    int irq = -1;
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && f.queue.completed == 0);
    uint8_t used[sizeof f.used], desc[sizeof f.descriptors], avail[sizeof f.available];
    uint8_t output[sizeof f.output];
    memcpy(used, f.used, sizeof used);
    memcpy(desc, f.descriptors, sizeof desc);
    memcpy(output, f.output, sizeof output);
    const unsigned invalid[] = {SIZE, SIZE + 1, 0x8000, UINT16_MAX};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        put(f.available + 4, 2, invalid[i]);
        memcpy(avail, f.available, sizeof avail);
        irq = -1;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !irq && f.queue.completed == 0);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(output, f.output, sizeof output));
    }
    put(f.available + 4, 2, 1);
    memcpy(avail, f.available, sizeof avail);
    for (unsigned head = 1; head <= 2; ++head) {
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == head + 1 && irq && f.queue.completed == head);
        assert(get(f.used + 2, 2) == head);
        assert(get(f.used + 4 + (head - 1) * 8, 4) == head);
        assert(get(f.used + 8 + (head - 1) * 8, 4) == 0);
    }
    assert(!memcmp(used + 20, f.used + 20, sizeof used - 20));
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 3 && !irq && !f.mmio_calls);
    assert(!memcmp(desc, f.descriptors, sizeof desc));
    assert(!memcmp(avail, f.available, sizeof avail));
    assert(!memcmp(output, f.output, sizeof output));
}

/* A valid prefix followed by an unsupported indirect or reserved descriptor
 * must remain committed across rollover, without consuming the bad head. */
static void check_wrapped_descriptor_flags_repair(void) {
    const uint16_t flags[] = {INDIRECT, 8, WRITE | 0x8000};
    const SkrVirtioSplitStatus expected[] = {SKR_VIRTIO_SPLIT_UNSUPPORTED,
        SKR_VIRTIO_SPLIT_MALFORMED, SKR_VIRTIO_SPLIT_MALFORMED};
    for (unsigned i = 0; i < sizeof flags / sizeof flags[0]; ++i) {
        Fixture f;
        setup(&f);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        descriptor(&f, 0, INPUT_ADDRESS, 0, 0, 0);
        descriptor(&f, 1, INPUT_ADDRESS, 0, flags[i], 0);
        offer(&f, 0);
        offer(&f, 1);
        unsigned calls = 0;
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq && f.queue.completed == 0);
        uint8_t before[sizeof f.used];
        memcpy(before, f.used, sizeof before);
        for (unsigned retry = 0; retry < 2; ++retry) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   expected[i]);
            assert(calls == 1 && !irq && f.queue.completed == 0);
            assert(!memcmp(before, f.used, sizeof before) && !f.mmio_calls);
        }
        descriptor(&f, 1, INPUT_ADDRESS, 0, 0, 0);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        put(before + 2, 2, 1);
        put(before + 4, 4, 1);
        put(before + 8, 4, 0);
        assert(calls == 2 && irq && f.queue.completed == 1);
        assert(!memcmp(before, f.used, sizeof before));
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 2 && !irq);
    }
}

/* Zero-length descriptors still obey the read-before-write chain rule. */
static SkrVirtioSplitDisposition empty_pair(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    if (!*calls)
        return empty_request(context, segments, count, used_length);
    assert(count == 2 && !segments[0].device_writable &&
           segments[1].device_writable);
    assert(!segments[0].length && !segments[1].length);
    assert(!segments[0].readable && !segments[0].writable &&
           !segments[1].readable && !segments[1].writable);
    ++*calls;
    *used_length = 0;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_wrapped_zero_length_order(void) {
    for (unsigned variant = 0; variant < 3; ++variant) {
        Fixture f;
        setup(&f);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        descriptor(&f, 0, UINT64_MAX, 0, 0, 0);
        descriptor(&f, 1, OUTPUT_ADDRESS, variant == 1, WRITE | NEXT, 2);
        descriptor(&f, 2, INPUT_ADDRESS, variant == 2, 0, 0);
        offer(&f, 0);
        offer(&f, 1);
        unsigned calls = 0;
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, empty_pair, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq && f.queue.completed == 0);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, empty_pair, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(calls == 1 && !irq && f.queue.completed == 0);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
        }
        descriptor(&f, 1, UINT64_MAX, 0, NEXT, 2);
        descriptor(&f, 2, UINT64_MAX, 0, WRITE, 0);
        assert(skr_virtio_split_service(&f.queue, empty_pair, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        put(used + 2, 2, 1);
        put(used + 4, 4, 1);
        put(used + 8, 4, 0);
        assert(calls == 2 && irq && f.queue.completed == 1);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, empty_pair, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A late DMA mapping fault must not consume the pending head across rollover. */
static void check_wrapped_dma_fault_repair(void) {
    const uint64_t faults[] = {DEVICE_ADDRESS, INPUT_ADDRESS,
                              OUTPUT_ADDRESS + 15, UINT64_MAX};
    for (size_t i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
        Fixture f;
        setup(&f);
        memcpy(f.input + 2, "bus", 3);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        descriptor(&f, 0, UINT64_MAX, 0, 0, 0);
        descriptor(&f, 1, INPUT_ADDRESS + 2, 3, NEXT, 2);
        descriptor(&f, 2, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 3);
        descriptor(&f, 3, faults[i], 2, WRITE, 0);
        offer(&f, 0);
        offer(&f, 1);
        unsigned calls = 0;
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq && f.queue.completed == 0);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_MEMORY_FAULT);
            assert(!state.calls && !irq && f.queue.completed == 0);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!f.mmio_calls);
        }
        descriptor(&f, 3, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        put(used + 2, 2, 1);
        put(used + 4, 4, 1);
        put(used + 8, 4, 3);
        output[1] = 'b';
        memcpy(output + 6, "us", 2);
        assert(state.calls == 1 && irq && f.queue.completed == 1);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 1 && !irq && !f.mmio_calls);
    }
}

/* A late writable host alias into any ring must be rejected even after rollover. */
static void check_wrapped_ring_alias_repair(void) {
    for (unsigned ring = 0; ring < 3; ++ring) {
        for (unsigned edge = 0; edge < 3; ++edge) {
            Fixture f;
            setup(&f);
            const size_t offsets[] = {offsetof(Fixture, descriptors),
                                      offsetof(Fixture, available), offsetof(Fixture, used)};
            const size_t sizes[] = {sizeof f.descriptors, sizeof f.available, sizeof f.used};
            /* Two-byte writable span: entirely inside, or straddling either
             * edge. Neighboring members can also be covered; none may change. */
            size_t offset = offsets[ring] + sizes[ring] - 2;
            if (edge == 1) offset = offsets[ring] - 1;
            if (edge == 2) offset = offsets[ring] + sizes[ring] - 1;
            assert(offset + 2 <= sizeof f);
            assert(skr_machine_map_ram(&f.machine, ALIAS_ADDRESS, (uint8_t *)&f + offset,
                                       2, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            memcpy(f.input + 2, "bus", 3);
            f.queue.completed = UINT16_MAX;
            put(f.used + 2, 2, UINT16_MAX);
            put(f.available + 2, 2, UINT16_MAX);
            descriptor(&f, 0, UINT64_MAX, 0, 0, 0);
            descriptor(&f, 1, INPUT_ADDRESS + 2, 3, NEXT, 2);
            descriptor(&f, 2, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 3);
            descriptor(&f, 3, ALIAS_ADDRESS, 2, WRITE, 0);
            offer(&f, 0);
            offer(&f, 1);
            unsigned calls = 0;
            int irq = 0;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(calls == 1 && irq && f.queue.completed == 0);
            uint8_t used[sizeof f.used], output[sizeof f.output];
            uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
            uint8_t alias[2];
            memcpy(alias, (uint8_t *)&f + offset, sizeof alias);
            memcpy(used, f.used, sizeof used);
            memcpy(output, f.output, sizeof output);
            memcpy(desc, f.descriptors, sizeof desc);
            memcpy(avail, f.available, sizeof avail);
            HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
            for (unsigned attempt = 0; attempt < 2; ++attempt) {
                irq = 1;
                assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                       SKR_VIRTIO_SPLIT_MALFORMED);
                assert(!state.calls && !irq && f.queue.completed == 0 && !f.mmio_calls);
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(output, f.output, sizeof output));
                assert(!memcmp(desc, f.descriptors, sizeof desc));
                assert(!memcmp(avail, f.available, sizeof avail));
                assert(!memcmp(alias, (uint8_t *)&f + offset, sizeof alias));
            }
            descriptor(&f, 3, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, 1);
            put(used + 4, 4, 1);
            put(used + 8, 4, 3);
            output[1] = 'b';
            memcpy(output + 6, "us", 2);
            assert(state.calls == 1 && irq && f.queue.completed == 1);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(state.calls == 1 && !irq && !f.mmio_calls);
        }
    }
}

/* A readable guest alias into ring backing must not leak metadata to a
 * handler after the producer and consumer indices wrap. */
static void check_wrapped_read_ring_alias_repair(void) {
    for (unsigned ring = 0; ring < 3; ++ring) {
        for (unsigned edge = 0; edge < 3; ++edge) {
            Fixture f;
            setup(&f);
            const size_t offsets[] = {offsetof(Fixture, descriptors),
                                      offsetof(Fixture, available), offsetof(Fixture, used)};
            const size_t sizes[] = {sizeof f.descriptors, sizeof f.available, sizeof f.used};
            /* Test full overlap and one-byte overlap at either edge. Use
             * the enclosing object's byte representation, not out-of-bounds
             * arithmetic on any of the member arrays. */
            size_t offset = offsets[ring] + sizes[ring] - 3;
            if (edge == 1) offset = offsets[ring] - 2;
            if (edge == 2) offset = offsets[ring] + sizes[ring] - 1;
            assert(offset + 3 <= sizeof f);
            assert(skr_machine_map_ram(&f.machine, ALIAS_ADDRESS, (uint8_t *)&f + offset,
                                       3, SKR_MACHINE_READ) == SKR_MACHINE_OK);
            memcpy(f.input + 2, "bus", 3);
            f.queue.completed = UINT16_MAX;
            put(f.used + 2, 2, UINT16_MAX);
            put(f.available + 2, 2, UINT16_MAX);
            descriptor(&f, 0, UINT64_MAX, 0, 0, 0);
            descriptor(&f, 1, ALIAS_ADDRESS, 3, NEXT, 2);
            descriptor(&f, 2, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 3);
            descriptor(&f, 3, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
            offer(&f, 0);
            offer(&f, 1);
            unsigned calls = 0;
            int irq = 0;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(calls == 1 && irq && f.queue.completed == 0);
            uint8_t used[sizeof f.used], output[sizeof f.output];
            uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
            memcpy(used, f.used, sizeof used);
            memcpy(output, f.output, sizeof output);
            memcpy(desc, f.descriptors, sizeof desc);
            memcpy(avail, f.available, sizeof avail);
            HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
            for (unsigned attempt = 0; attempt < 2; ++attempt) {
                irq = 1;
                assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                       SKR_VIRTIO_SPLIT_MALFORMED);
                assert(!state.calls && !irq && f.queue.completed == 0 && !f.mmio_calls);
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(output, f.output, sizeof output));
                assert(!memcmp(desc, f.descriptors, sizeof desc));
                assert(!memcmp(avail, f.available, sizeof avail));
            }
            descriptor(&f, 1, INPUT_ADDRESS + 2, 3, NEXT, 2);
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, 1);
            put(used + 4, 4, 1);
            put(used + 8, 4, 3);
            output[1] = 'b';
            memcpy(output + 6, "us", 2);
            assert(state.calls == 1 && irq && f.queue.completed == 1);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(state.calls == 1 && !irq && !f.mmio_calls);
        }
    }
}

/* A zero-length descriptor must not access an otherwise forbidden
 * alias, even at index wrap, regardless of descriptor direction. */
static void check_wrapped_empty_ring_alias(void) {
    for (unsigned ring = 0; ring < 3; ++ring) {
        for (unsigned writable = 0; writable < 2; ++writable) {
            Fixture f;
            setup(&f);
            uint8_t *backing[] = {f.descriptors, f.available, f.used};
            const size_t sizes[] = {sizeof f.descriptors, sizeof f.available, sizeof f.used};
            assert(skr_machine_map_ram(&f.machine, ALIAS_ADDRESS, backing[ring],
                       sizes[ring], writable ? SKR_MACHINE_WRITE : SKR_MACHINE_READ) == SKR_MACHINE_OK);
            f.queue.completed = UINT16_MAX;
            put(f.used + 2, 2, UINT16_MAX);
            put(f.available + 2, 2, UINT16_MAX);
            descriptor(&f, 0, ALIAS_ADDRESS + sizes[ring] - 1, 0,
                       writable ? WRITE : 0, 0);
            offer(&f, 0);
            uint8_t used[sizeof f.used], desc[sizeof f.descriptors];
            uint8_t avail[sizeof f.available], output[sizeof f.output];
            memcpy(used, f.used, sizeof used);
            memcpy(desc, f.descriptors, sizeof desc);
            memcpy(avail, f.available, sizeof avail);
            memcpy(output, f.output, sizeof output);
            unsigned calls = 0;
            int irq = 0;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, 0);
            put(used + 4 + (SIZE - 1) * 8, 4, 0);
            put(used + 8 + (SIZE - 1) * 8, 4, 0);
            assert(calls == 1 && irq && f.queue.completed == 0 && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(output, f.output, sizeof output));
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(calls == 1 && !irq && !f.mmio_calls);
        }
    }
}

static SkrVirtioSplitDisposition copy_with_empty_segments(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == 4);
    assert(!segments[0].device_writable && !segments[0].length &&
           !segments[0].readable && !segments[0].writable);
    assert(!segments[1].device_writable && segments[1].length == 3 &&
           segments[1].readable && !segments[1].writable);
    assert(segments[2].device_writable && !segments[2].length &&
           !segments[2].readable && !segments[2].writable);
    assert(segments[3].device_writable && segments[3].length == 3 &&
           !segments[3].readable && segments[3].writable);
    memcpy(segments[3].writable, segments[1].readable, 3);
    *used_length = 3;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_wrapped_mixed_empty_segments(void) {
    const uint64_t addresses[] = {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS,
                                  DEVICE_ADDRESS, UINT64_MAX};
    for (size_t i = 0; i < sizeof addresses / sizeof addresses[0]; ++i) {
        Fixture f;
        setup(&f);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        memcpy(f.input + 2, "bus", 3);
        descriptor(&f, 3, addresses[i], 0, NEXT, 0);
        descriptor(&f, 0, INPUT_ADDRESS + 2, 3, NEXT, 1);
        descriptor(&f, 1, addresses[i], 0, WRITE | NEXT, 2);
        descriptor(&f, 2, OUTPUT_ADDRESS + 1, 3, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], desc[sizeof f.descriptors];
        uint8_t avail[sizeof f.available], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        memcpy(output, f.output, sizeof output);
        unsigned calls = 0;
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, copy_with_empty_segments, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        put(used + 2, 2, 0);
        put(used + 4 + (SIZE - 1) * 8, 4, 3);
        put(used + 8 + (SIZE - 1) * 8, 4, 3);
        memcpy(output + 1, "bus", 3);
        assert(calls == 1 && irq && f.queue.completed == 0 && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, copy_with_empty_segments, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 1 && !irq && !f.mmio_calls);
    }
}

/* Suppressing notification must not suppress completion or persist
 * after the driver re-enables interrupts across a wrapped used index. */
static void check_wrapped_notification_toggle(void) {
    for (unsigned first = 0; first <= 1; ++first) {
        Fixture f;
        setup(&f);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        descriptor(&f, 3, UINT64_MAX, 0, 0, 0);
        descriptor(&f, 1, UINT64_MAX, 0, 0, 0);
        offer(&f, 3);
        offer(&f, 1);
        uint8_t used[sizeof f.used], avail[sizeof f.available];
        uint8_t desc[sizeof f.descriptors], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(output, f.output, sizeof output);
        unsigned calls = 0;
        int irq = -1;
        for (unsigned i = 0; i < 2; ++i) {
            unsigned suppress = first ^ i;
            unsigned slot = (UINT16_MAX + i) % SIZE;
            put(f.available, 2, suppress);
            put(avail, 2, suppress);
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, i);
            put(used + 4 + slot * 8, 4, i ? 1 : 3);
            put(used + 8 + slot * 8, 4, 0);
            assert(calls == i + 1 && irq == !suppress && f.queue.completed == i);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(output, f.output, sizeof output));
        }
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A completely full queue may straddle the 16-bit rollover even
 * when the consumer starts in a nonzero ring slot. */
static void check_wrapped_full_queue(void) {
    const uint16_t heads[SIZE] = {2, 0, 3, 1};
    for (unsigned offset = 0; offset < SIZE; ++offset) {
        Fixture f;
        setup(&f);
        uint16_t initial = (uint16_t)(UINT16_MAX - offset);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        for (unsigned i = 0; i < SIZE; ++i) {
            descriptor(&f, i, UINT64_MAX, 0, 0, 0);
            offer(&f, heads[i]);
        }
        uint8_t used[sizeof f.used], avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        unsigned calls = 0;
        for (unsigned i = 0; i < SIZE; ++i) {
            unsigned slot = (initial + i) % SIZE;
            uint16_t completed = (uint16_t)(initial + i + 1);
            int irq = -1;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, completed);
            put(used + 4 + slot * 8, 4, heads[i]);
            put(used + 8 + slot * 8, 4, 0);
            assert(calls == i + 1 && irq && f.queue.completed == completed);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        int irq = -1;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == SIZE && !irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
    }
}

/* Refill each consumed descriptor while the queue remains at capacity.
 * The producer can wrap before the consumer without losing FIFO ordering. */
static void check_wrapped_full_queue_refill(void) {
    const uint16_t heads[SIZE] = {2, 0, 3, 1};
    for (unsigned offset = 0; offset < SIZE; ++offset) {
        Fixture f;
        setup(&f);
        uint16_t initial = (uint16_t)(UINT16_MAX - offset);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        for (unsigned i = 0; i < SIZE; ++i) {
            descriptor(&f, i, UINT64_MAX, 0, 0, 0);
            offer(&f, heads[i]);
        }
        uint8_t used[sizeof f.used], avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        unsigned calls = 0;
        int irq = -1;
        for (unsigned i = 0; i < 3 * SIZE; ++i) {
            uint16_t current = (uint16_t)(initial + i);
            uint16_t head = heads[i % SIZE];
            unsigned slot = current % SIZE;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, (uint16_t)(current + 1));
            put(used + 4 + slot * 8, 4, head);
            put(used + 8 + slot * 8, 4, 0);
            assert(calls == i + 1 && irq && f.queue.completed == (uint16_t)(current + 1));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(avail, f.available, sizeof avail));
            if (i < 2 * SIZE) {
                uint16_t producer = (uint16_t)(initial + SIZE + i);
                offer(&f, head);
                put(avail + 4 + (producer % SIZE) * 2, 2, head);
                put(avail + 2, 2, (uint16_t)(producer + 1));
                assert(!memcmp(avail, f.available, sizeof avail));
            }
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 3 * SIZE && !irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
    }
}

/* Refuse a producer overrun at capacity across rollover, then drain the
 * original ring in FIFO order without losing or duplicating any head. */
static void check_wrapped_full_queue_overrun(void) {
    const uint16_t heads[SIZE] = {2, 0, 3, 1};
    for (unsigned offset = 0; offset < SIZE; ++offset) {
        Fixture f;
        setup(&f);
        uint16_t initial = (uint16_t)(UINT16_MAX - offset);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        for (unsigned i = 0; i < SIZE; ++i) {
            descriptor(&f, i, UINT64_MAX, 0, 0, 0);
            offer(&f, heads[i]);
        }
        uint8_t used[sizeof f.used], avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        unsigned calls = 0;
        int irq = -1;
        const unsigned overruns[] = {SIZE + 1, SIZE + 2, UINT16_MAX};
        for (unsigned i = 0; i < sizeof overruns / sizeof overruns[0]; ++i) {
            uint16_t invalid = (uint16_t)(initial + overruns[i]);
            put(f.available + 2, 2, invalid);
            irq = -1;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(calls == 0 && !irq && f.queue.completed == initial);
            assert(get(f.available + 2, 2) == invalid);
            assert(!memcmp(avail + 4, f.available + 4, sizeof avail - 4));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        put(f.available + 2, 2, (uint16_t)(initial + SIZE));
        assert(!memcmp(avail, f.available, sizeof avail));
        for (unsigned i = 0; i < SIZE; ++i) {
            unsigned slot = (uint16_t)(initial + i) % SIZE;
            uint16_t completed = (uint16_t)(initial + i + 1);
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, completed);
            put(used + 4 + slot * 8, 4, heads[i]);
            put(used + 8 + slot * 8, 4, 0);
            assert(calls == i + 1 && irq && f.queue.completed == completed);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == SIZE && !irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
    }
}

/* A device may defer a request or return an invalid used length.
 * Keep a full ring intact and retry the exact descriptor at every slot. */
typedef struct FullRetryState {
    unsigned calls;
    uint8_t expected;
    SkrVirtioSplitDisposition disposition;
    uint32_t length;
} FullRetryState;

static SkrVirtioSplitDisposition full_retry_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    FullRetryState *state = context;
    ++state->calls;
    assert(count == 1 && segments[0].length == 1 &&
           !segments[0].device_writable && segments[0].readable &&
           !segments[0].writable && segments[0].readable[0] == state->expected);
    *used_length = state->length;
    return state->disposition;
}

static void check_wrapped_full_queue_retry(void) {
    const uint16_t heads[SIZE] = {2, 0, 3, 1};
    for (unsigned offset = 0; offset < SIZE; ++offset) {
        Fixture f;
        setup(&f);
        uint16_t initial = (uint16_t)(UINT16_MAX - offset);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        for (unsigned i = 0; i < SIZE; ++i) {
            f.input[i] = (uint8_t)(0x40 + i);
            descriptor(&f, i, INPUT_ADDRESS + i, 1, 0, 0);
            offer(&f, heads[i]);
        }
        uint8_t used[sizeof f.used], avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        FullRetryState state = {0, 0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq;
        for (unsigned i = 0; i < SIZE; ++i) {
            uint16_t current = (uint16_t)(initial + i);
            unsigned slot = current % SIZE;
            state.expected = f.input[heads[i]];
            const SkrVirtioSplitDisposition dispositions[] = {
                SKR_VIRTIO_SPLIT_BLOCKED, SKR_VIRTIO_SPLIT_DEVICE_FAILED,
                SKR_VIRTIO_SPLIT_COMPLETE
            };
            const SkrVirtioSplitStatus statuses[] = {
                SKR_VIRTIO_SPLIT_RETRY, SKR_VIRTIO_SPLIT_DEVICE_ERROR,
                SKR_VIRTIO_SPLIT_DEVICE_ERROR
            };
            for (unsigned j = 0; j < 3; ++j) {
                state.disposition = dispositions[j];
                state.length = j == 2; /* Read-only buffer cannot report a written byte. */
                irq = -1;
                assert(skr_virtio_split_service(&f.queue, full_retry_request, &state, &irq) ==
                       statuses[j]);
                assert(state.calls == 4 * i + j + 1 && !irq && f.queue.completed == current);
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(avail, f.available, sizeof avail));
                assert(!memcmp(desc, f.descriptors, sizeof desc));
            }
            state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
            state.length = 0;
            assert(skr_virtio_split_service(&f.queue, full_retry_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, (uint16_t)(current + 1));
            put(used + 4 + slot * 8, 4, heads[i]);
            put(used + 8 + slot * 8, 4, 0);
            assert(state.calls == 4 * (i + 1) && irq &&
                   f.queue.completed == (uint16_t)(current + 1));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        assert(skr_virtio_split_service(&f.queue, full_retry_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 4 * SIZE && !irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
    }
}

/* A short successful write reports only its actual prefix, including zero. */
typedef struct ShortWriteState {
    unsigned calls;
    uint32_t length;
} ShortWriteState;

static SkrVirtioSplitDisposition short_write_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    ShortWriteState *state = context;
    ++state->calls;
    assert(count == 2 && segments[0].device_writable &&
           segments[1].device_writable && segments[0].length == 1 &&
           segments[1].length == 2);
    if (state->length > 0)
        segments[0].writable[0] = 0x31;
    if (state->length > 1)
        segments[1].writable[0] = 0x32;
    if (state->length > 2)
        segments[1].writable[1] = 0x33;
    *used_length = state->length;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_wrapped_short_writes(void) {
    for (unsigned offset = 0; offset < SIZE; ++offset) {
        Fixture f;
        setup(&f);
        uint16_t initial = (uint16_t)(UINT16_MAX - offset);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        descriptor(&f, 3, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
        uint8_t used[sizeof f.used], desc[sizeof f.descriptors], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(desc, f.descriptors, sizeof desc);
        ShortWriteState state = {0, 0};
        int irq = -1;
        for (unsigned length = 0; length <= 3; ++length) {
            memset(f.output, 0x5a, sizeof f.output);
            memcpy(output, f.output, sizeof output);
            offer(&f, 3);
            state.length = length;
            unsigned slot = (uint16_t)(initial + length) % SIZE;
            uint16_t completed = (uint16_t)(initial + length + 1);
            assert(skr_virtio_split_service(&f.queue, short_write_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(used + 2, 2, completed);
            put(used + 4 + slot * 8, 4, 3);
            put(used + 8 + slot * 8, 4, length);
            if (length > 0) output[1] = 0x31;
            if (length > 1) output[6] = 0x32;
            if (length > 2) output[7] = 0x33;
            assert(state.calls == length + 1 && irq && f.queue.completed == completed);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(output, f.output, sizeof output));
            assert(skr_virtio_split_service(&f.queue, short_write_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(state.calls == length + 1 && !irq && !f.mmio_calls);
        }
    }
}

/* Short writes must commit identically with notifications suppressed or
 * with no interrupt output pointer supplied by the transport. */
static void check_wrapped_short_write_interrupt_modes(void) {
    for (unsigned offset = 0; offset < SIZE; ++offset) {
        for (unsigned flags = 0; flags <= 1; ++flags) {
            for (unsigned optional = 0; optional <= 1; ++optional) {
                Fixture f;
                setup(&f);
                uint16_t initial = (uint16_t)(UINT16_MAX - offset);
                f.queue.completed = initial;
                put(f.used + 2, 2, initial);
                put(f.available + 2, 2, initial);
                put(f.available, 2, flags);
                descriptor(&f, 3, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 0);
                descriptor(&f, 0, OUTPUT_ADDRESS + 6, 2, WRITE, 0);
                offer(&f, 3);
                uint8_t used[sizeof f.used], avail[sizeof f.available];
                uint8_t desc[sizeof f.descriptors], output[sizeof f.output];
                memcpy(used, f.used, sizeof used);
                memcpy(avail, f.available, sizeof avail);
                memcpy(desc, f.descriptors, sizeof desc);
                memcpy(output, f.output, sizeof output);
                ShortWriteState state = {0, 2};
                int irq = -1;
                int *irq_ptr = optional ? NULL : &irq;
                assert(skr_virtio_split_service(&f.queue, short_write_request, &state, irq_ptr) ==
                       SKR_VIRTIO_SPLIT_OK);
                unsigned slot = initial % SIZE;
                uint16_t completed = (uint16_t)(initial + 1);
                put(used + 2, 2, completed);
                put(used + 4 + slot * 8, 4, 3);
                put(used + 8 + slot * 8, 4, 2);
                output[1] = 0x31;
                output[6] = 0x32;
                assert(state.calls == 1 && f.queue.completed == completed);
                assert(irq == (optional ? -1 : !flags));
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(avail, f.available, sizeof avail));
                assert(!memcmp(desc, f.descriptors, sizeof desc));
                assert(!memcmp(output, f.output, sizeof output));
                assert(skr_virtio_split_service(&f.queue, short_write_request, &state, irq_ptr) ==
                       SKR_VIRTIO_SPLIT_EMPTY);
                assert(state.calls == 1 && irq == (optional ? -1 : 0) && !f.mmio_calls);
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(output, f.output, sizeof output));
            }
        }
    }
}

int main(void) {
    check_wrapped_short_write_interrupt_modes();
    check_wrapped_short_writes();
    check_wrapped_full_queue_retry();
    check_wrapped_full_queue_overrun();
    check_wrapped_full_queue_refill();
    check_wrapped_full_queue();
    check_wrapped_notification_toggle();
    check_wrapped_mixed_empty_segments();
    check_wrapped_empty_ring_alias();
    check_wrapped_read_ring_alias_repair();
    check_wrapped_ring_alias_repair();
    check_wrapped_dma_fault_repair();
    check_wrapped_zero_length_order();
    check_wrapped_descriptor_flags_repair();
    check_wrapped_invalid_head_repair();
    check_wrapped_producer_index_repair();
    check_wrapped_available_flag_repair();
    check_wrapped_handler_retry();
    check_pending_wrapped_reinit();
    check_pending_invalid_layout();
    check_init_mapping_fault_atomicity();
    check_init_adjacent_spans();
    check_init_alias_atomicity();
    check_read_alias_and_empty_boundary();
    check_late_alias_after_write();
    check_late_segment_fault_after_write();
    check_wrapped_batch_fault_repair();
    check_maximum_direct_chain(0);
    check_maximum_direct_chain(UINT16_MAX);
    check_normal_and_backpressure();
    check_layout();
    check_malformed_chain();
    check_index_rollover();
    puts("VirtIO split ring bounds, permissions, backpressure and rollover: PASS");
    return 0;
}
