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
    uint8_t saved_used[sizeof fixture.used], saved_output[sizeof fixture.output];
    memcpy(saved_used, fixture.used, sizeof saved_used);
    memcpy(saved_output, fixture.output, sizeof saved_output);
    state.reported = UINT32_MAX;
    interrupt = 1;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(state.calls == 5 && !interrupt && fixture.queue.completed == 1);
    assert(!memcmp(saved_used, fixture.used, sizeof saved_used));
    assert(!memcmp(saved_output, fixture.output, sizeof saved_output));
    state.reported = 0;
    assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &interrupt) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 6 && !interrupt && get(fixture.used + 2, 2) == 2);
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
    HandlerState *state = context;
    ++state->calls;
    assert(count == SKR_VIRTIO_SPLIT_MAX_SIZE);
    for (size_t i = 0; i + 1 < count; ++i)
        assert(!segments[i].length && !segments[i].device_writable &&
               !segments[i].readable && !segments[i].writable);
    assert(segments[count - 1].device_writable && segments[count - 1].length == 1 &&
           segments[count - 1].writable && !segments[count - 1].readable);
    if (state->disposition != SKR_VIRTIO_SPLIT_COMPLETE)
        return state->disposition;
    segments[count - 1].writable[0] = 0xa5;
    *used_length = 1;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_maximum_direct_chain(void) {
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
    put(avail + 2, 2, 1);
    HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
    int irq = 1;
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &state, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!state.calls && !irq && !queue.completed && get(used, 4) == 0 &&
           used[4] == 0x7d && output == 0x5a);
    uint8_t *last = desc + (N - 1) * 16;
    put(last, 8, OUTPUT_ADDRESS);
    put(last + 8, 4, 1);
    put(last + 12, 2, WRITE);
    uint8_t before[sizeof used], original_desc[sizeof desc], original_avail[sizeof avail];
    memcpy(before, used, sizeof used);
    memcpy(original_desc, desc, sizeof desc);
    memcpy(original_avail, avail, sizeof avail);
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &state, &irq) ==
           SKR_VIRTIO_SPLIT_RETRY);
    assert(state.calls == 1 && !irq && !queue.completed && output == 0x5a);
    assert(!memcmp(before, used, sizeof used));
    assert(!memcmp(original_desc, desc, sizeof desc));
    assert(!memcmp(original_avail, avail, sizeof avail));
    state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
    /* A newly introduced cycle or out-of-range link at index 255 must
     * be detected on every retry, not just on the first dispatch. */
    put(last + 12, 2, WRITE | NEXT);
    const uint16_t invalid[] = {0, N - 1, N, UINT16_MAX};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        put(last + 14, 2, invalid[i]);
        uint8_t malformed[sizeof desc];
        memcpy(malformed, desc, sizeof desc);
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&queue, maximum_chain_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(state.calls == 1 && !irq && !queue.completed && output == 0x5a);
            assert(!memcmp(before, used, sizeof used));
            assert(!memcmp(malformed, desc, sizeof desc));
            assert(!memcmp(original_avail, avail, sizeof avail));
        }
    }
    put(last + 12, 2, WRITE);
    put(last + 14, 2, 0);
    assert(!memcmp(original_desc, desc, sizeof desc));
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &state, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 2 && irq && queue.completed == 1 && get(used + 2, 2) == 1 &&
           get(used + 4, 4) == 0 && get(used + 8, 4) == 1 &&
           used[12] == 0x7d && output == 0xa5);
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &state, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(state.calls == 2 && !irq);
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

static void check_late_segment_fault_after_write(uint64_t bad_address) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int irq = 0;
    fixture.input[0] = 0xb2;
    fixture.input[1] = 0xc3;
    descriptor(&fixture, 0, OUTPUT_ADDRESS, 1, WRITE, 0);
    descriptor(&fixture, 1, INPUT_ADDRESS, 2, NEXT, 2);
    descriptor(&fixture, 2, OUTPUT_ADDRESS + 3, 1, WRITE | NEXT, 3);
    descriptor(&fixture, 3, bad_address, 1, WRITE, 0);
    offer(&fixture, 0);
    offer(&fixture, 1);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && fixture.queue.completed == 1);
    assert(fixture.output[0] == 0xa1 && get(fixture.used + 4, 4) == 0 &&
           get(fixture.used + 8, 4) == 1);
    uint8_t before[sizeof fixture.used], output_before[sizeof fixture.output],
            input_before[sizeof fixture.input];
    memcpy(before, fixture.used, sizeof before);
    memcpy(output_before, fixture.output, sizeof output_before);
    memcpy(input_before, fixture.input, sizeof input_before);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(calls == 1 && !irq && !fixture.mmio_calls &&
               fixture.queue.completed == 1);
        assert(!memcmp(before, fixture.used, sizeof before));
        assert(!memcmp(output_before, fixture.output, sizeof output_before));
        assert(!memcmp(input_before, fixture.input, sizeof input_before));
    }
    descriptor(&fixture, 3, OUTPUT_ADDRESS + 7, 1, WRITE, 0);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    output_before[3] = 0xb2;
    output_before[7] = 0xc3;
    assert(!memcmp(output_before, fixture.output, sizeof output_before));
    assert(!memcmp(input_before, fixture.input, sizeof input_before));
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

static SkrVirtioSplitDisposition last_byte_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 1 && segments[0].length == 1);
    if (state->reported) {
        assert(segments[0].device_writable && segments[0].writable &&
               !segments[0].readable);
        segments[0].writable[0] = 0x41;
        *used_length = 1;
    } else {
        assert(!segments[0].device_writable && segments[0].readable &&
               !segments[0].writable && segments[0].readable[0] == 0x93);
        *used_length = 0;
    }
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_last_physical_byte(void) {
    Fixture fixture;
    setup(&fixture);
    uint8_t byte = 0x93;
    assert(skr_machine_map_ram(&fixture.machine, UINT64_MAX, &byte, 1,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);
    HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
    int irq = 1;
    for (unsigned write = 0; write < 2; ++write) {
        uint8_t before[sizeof fixture.used];
        memcpy(before, fixture.used, sizeof before);
        descriptor(&fixture, write, UINT64_MAX, 2, write ? WRITE : 0, 0);
        offer(&fixture, (uint16_t)write);
        state.reported = write;
        assert(skr_virtio_split_service(&fixture.queue, last_byte_request,
                                       &state, &irq) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(state.calls == write && !irq && fixture.queue.completed == write);
        assert(byte == 0x93 && !memcmp(before, fixture.used, sizeof before));
        descriptor(&fixture, write, UINT64_MAX, 1, write ? WRITE : 0, 0);
        assert(skr_virtio_split_service(&fixture.queue, last_byte_request,
                                       &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == write + 1 && irq &&
               fixture.queue.completed == write + 1);
        assert(get(fixture.used + 4 + write * 8, 4) == write &&
               get(fixture.used + 8 + write * 8, 4) == write);
        assert(byte == (write ? 0x41 : 0x93));
    }
    assert(skr_virtio_split_service(&fixture.queue, last_byte_request,
                                   &state, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
    assert(state.calls == 2 && !irq && !fixture.mmio_calls);
}

static void check_reserved_flags_after_prefix(void) {
    Fixture f;
    setup(&f);
    unsigned calls = 0;
    int irq = 1;
    f.queue.completed = UINT16_MAX - 1;
    put(f.used + 2, 2, UINT16_MAX - 1);
    put(f.available + 2, 2, UINT16_MAX - 1);
    descriptor(&f, 0, UINT64_MAX, 0, 0, 0);
    descriptor(&f, 1, UINT64_MAX, 0, 0, 0);
    offer(&f, 0);
    offer(&f, 1);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && f.queue.completed == UINT16_MAX);
    uint8_t before[sizeof f.used];
    memcpy(before, f.used, sizeof before);
    const unsigned invalid[] = {2, 3, 0x8000, 0xffff};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        put(f.available, 2, invalid[i]);
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !irq && f.queue.completed == UINT16_MAX);
        assert(!memcmp(before, f.used, sizeof before));
    }
    put(f.available, 2, 1);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && !irq && f.queue.completed == 0);
    assert(get(f.used + 2, 2) == 0);
    assert(get(f.used + 4 + 2 * 8, 4) == 0);
    assert(get(f.used + 4 + 3 * 8, 4) == 1);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 2 && !irq && !f.mmio_calls);
}

static SkrVirtioSplitDisposition empty_pair_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    unsigned *calls = context;
    ++*calls;
    assert(count == 2);
    for (size_t i = 0; i < count; ++i)
        assert(!segments[i].length && !segments[i].readable && !segments[i].writable);
    *used_length = 0;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_empty_descriptor_direction_order(void) {
    Fixture f;
    setup(&f);
    unsigned calls = 0;
    int irq = 1;
    descriptor(&f, 0, UINT64_MAX, 0, WRITE | NEXT, 1);
    descriptor(&f, 1, UINT64_MAX, 0, 0, 0);
    offer(&f, 0);
    uint8_t before[sizeof f.used];
    memcpy(before, f.used, sizeof before);
    assert(skr_virtio_split_service(&f.queue, empty_pair_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !irq && !f.queue.completed && !f.mmio_calls);
    assert(!memcmp(before, f.used, sizeof before));
    /* A zero-length descriptor still participates in direction ordering. */
    descriptor(&f, 0, UINT64_MAX, 0, NEXT, 1);
    assert(skr_virtio_split_service(&f.queue, empty_pair_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && f.queue.completed == 1);
    put(before + 2, 2, 1);
    put(before + 4, 4, 0);
    put(before + 8, 4, 0);
    assert(!memcmp(before, f.used, sizeof before));
    assert(skr_virtio_split_service(&f.queue, empty_pair_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq && !f.mmio_calls);
}

/* Reject truncated ring mappings without resetting a live queue. */
static void check_short_ring_reinit(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned perms[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
    for (unsigned ring = 0; ring < 3; ++ring) {
        Fixture fixture;
        setup(&fixture);
        unsigned calls = 0;
        int irq = 0;
        descriptor(&fixture, 0, INPUT_ADDRESS, 0, 0, 0);
        offer(&fixture, 0);
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq && fixture.queue.completed == 1);
        uint8_t backing[SIZE * 16], before[sizeof backing], used_before[sizeof fixture.used];
        memset(backing, 0x6d, sizeof backing);
        memcpy(before, backing, sizeof backing);
        memcpy(used_before, fixture.used, sizeof used_before);
        assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, backing,
                                   sizes[ring] - 1, perms[ring]) == SKR_MACHINE_OK);
        SkrVirtioSplitLayout layout = fixture.queue.layout;
        uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
        *addresses[ring] = ALIAS_ADDRESS;
        assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, layout) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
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

/* A cycle after a writable segment must not reach the device or disturb
 * an earlier completed chain. Repair the link and service exactly once. */
static void check_late_writable_cycle(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int irq = 0;
    descriptor(&fixture, 0, OUTPUT_ADDRESS, 1, WRITE, 0);
    offer(&fixture, 0);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && fixture.output[0] == 0xa1);
    memcpy(fixture.input, "xy", 2);
    descriptor(&fixture, 0, INPUT_ADDRESS, 2, NEXT, 1);
    descriptor(&fixture, 1, OUTPUT_ADDRESS + 1, 1, WRITE | NEXT, 2);
    descriptor(&fixture, 2, OUTPUT_ADDRESS + 2, 1, WRITE | NEXT, 1);
    offer(&fixture, 0);
    uint8_t used_before[sizeof fixture.used], output_before[sizeof fixture.output];
    memcpy(used_before, fixture.used, sizeof used_before);
    memcpy(output_before, fixture.output, sizeof output_before);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        irq = 1;
        assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MALFORMED);
        assert(calls == 1 && !irq && fixture.queue.completed == 1 && !fixture.mmio_calls);
        assert(!memcmp(used_before, fixture.used, sizeof used_before));
        assert(!memcmp(output_before, fixture.output, sizeof output_before));
    }
    descriptor(&fixture, 2, OUTPUT_ADDRESS + 2, 1, WRITE, 0);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && irq && fixture.queue.completed == 2);
    assert(fixture.output[0] == 0xa1 && fixture.output[1] == 'x' &&
           fixture.output[2] == 'y' && fixture.output[3] == 0x5a);
    assert(!memcmp(used_before + 4, fixture.used + 4, 8));
    assert(get(fixture.used + 2, 2) == 2 && get(fixture.used + 12, 4) == 0 &&
           get(fixture.used + 16, 4) == 2);
    assert(skr_virtio_split_service(&fixture.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 2 && !irq && !fixture.mmio_calls);
}

/* Adjacent host backing spans are legal even when the guest ring addresses
 * are far apart. Check each ordering and a complete request on the new queue. */
static void check_adjacent_ring_backing(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
    for (unsigned first = 0; first < 3; ++first) {
        for (unsigned second = 0; second < 3; ++second) {
            if (first == second) continue;
            Fixture fixture;
            setup(&fixture);
            uint8_t backing[128] = {0};
            uint8_t *rings[] = {fixture.descriptors, fixture.available, fixture.used};
            rings[first] = backing;
            rings[second] = backing + sizes[first];
            assert(skr_machine_map_ram(&fixture.machine, ALIAS_ADDRESS, rings[first],
                                       sizes[first], permissions[first]) == SKR_MACHINE_OK);
            assert(skr_machine_map_ram(&fixture.machine, SPLIT_ADDRESS, rings[second],
                                       sizes[second], permissions[second]) == SKR_MACHINE_OK);
            SkrVirtioSplitLayout layout = fixture.queue.layout;
            uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
            *addresses[first] = ALIAS_ADDRESS;
            *addresses[second] = SPLIT_ADDRESS;
            assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, layout) ==
                   SKR_VIRTIO_SPLIT_OK);
            put(rings[0], 8, INPUT_ADDRESS);
            put(rings[1] + 2, 2, 1);
            unsigned calls = 0;
            int irq = 0;
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(calls == 1 && irq && fixture.queue.completed == 1);
            assert(get(rings[2] + 2, 2) == 1 && get(rings[2] + 4, 4) == 0 &&
                   get(rings[2] + 8, 4) == 0 && !fixture.mmio_calls);
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(calls == 1 && !irq);
        }
    }
}

static void check_successful_reinit_resets_only_header(void) {
    Fixture fixture;
    setup(&fixture);
    unsigned calls = 0;
    int irq = 0;
    descriptor(&fixture, 0, INPUT_ADDRESS, 0, 0, 0);
    offer(&fixture, 0);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && fixture.queue.completed == 1);
    uint8_t previous[sizeof fixture.used], descriptors[sizeof fixture.descriptors];
    memcpy(previous, fixture.used, sizeof previous);
    memcpy(descriptors, fixture.descriptors, sizeof descriptors);
    /* The driver resets its available ring before reactivating the queue. */
    memset(fixture.available, 0, sizeof fixture.available);
    put(fixture.used, 2, 0x1234);
    assert(skr_virtio_split_init(&fixture.queue, &fixture.machine, fixture.queue.layout) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(fixture.queue.completed == 0 && get(fixture.used, 4) == 0);
    assert(!memcmp(fixture.used + 4, previous + 4, sizeof previous - 4));
    assert(!memcmp(fixture.descriptors, descriptors, sizeof descriptors));
    assert(get(fixture.available, 4) == 0 && !fixture.mmio_calls);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq);
    offer(&fixture, 0);
    assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 2 && irq && fixture.queue.completed == 1);
    assert(get(fixture.used + 2, 2) == 1);
}

static void check_ring_address_limit(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned alignment[] = {16, 2, 4};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
    for (unsigned ring = 0; ring < 3; ++ring) {
        Fixture f;
        setup(&f);
        descriptor(&f, 0, INPUT_ADDRESS, 0, 0, 0);
        offer(&f, 0);
        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available], used[sizeof f.used];
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        memcpy(used, f.used, sizeof used);
        uint8_t storage[SIZE * 16 + 2], expected[sizeof storage];
        memset(storage, 0xa5, sizeof storage);
        const uint8_t *originals[] = {desc, avail, used};
        memcpy(storage + 1, originals[ring], sizes[ring]);
        memcpy(expected, storage, sizeof expected);
        uint64_t base = UINT64_MAX - (sizes[ring] - 1);
        assert(skr_machine_map_ram(&f.machine, base, storage + 1,
                                   sizes[ring], permissions[ring]) == SKR_MACHINE_OK);
        SkrVirtioSplitLayout layout = f.queue.layout;
        uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
        *addresses[ring] = base + alignment[ring];
        assert(skr_virtio_split_init(&f.queue, &f.machine, layout) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(f.queue.machine == &f.machine && f.queue.completed == 0 &&
               f.queue.layout.descriptors == DESC_ADDRESS &&
               f.queue.layout.available == AVAIL_ADDRESS && f.queue.layout.used == USED_ADDRESS);
        assert(!memcmp(storage, expected, sizeof storage));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(used, f.used, sizeof used));
        *addresses[ring] = base;
        assert(skr_virtio_split_init(&f.queue, &f.machine, layout) == SKR_VIRTIO_SPLIT_OK);
        if (ring == 2) memset(expected + 1, 0, 4);
        assert(!memcmp(storage, expected, sizeof storage));
        unsigned calls = 0;
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        uint8_t *expected_used = ring == 2 ? expected + 1 : used;
        put(expected_used + 2, 2, 1);
        memset(expected_used + 4, 0, 8);
        assert(!memcmp(storage, expected, sizeof storage));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(used, f.used, sizeof used));
        assert(calls == 1 && irq && f.queue.completed == 1 && !f.mmio_calls);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 1 && !irq && !f.mmio_calls);
    }
}

/* An overflowing payload must not reach the handler or retire the offer.
 * Repairing just the descriptor must allow one exact-end transfer. */
typedef struct LimitPayload {
    unsigned calls;
    int writable;
    uint8_t *expected;
} LimitPayload;

static SkrVirtioSplitDisposition limit_payload_handler(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    LimitPayload *p = context;
    ++p->calls;
    assert(count == 1 && segments[0].length == 4);
    assert(segments[0].device_writable == p->writable);
    if (p->writable) {
        assert(!segments[0].readable && segments[0].writable == p->expected);
        memcpy(segments[0].writable, "edge", 4);
    } else {
        assert(!segments[0].writable && segments[0].readable == p->expected);
        assert(!memcmp(segments[0].readable, "data", 4));
    }
    *used_length = p->writable ? 4 : 0;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_payload_address_limit(void) {
    for (int writable = 0; writable <= 1; ++writable) {
        Fixture f;
        setup(&f);
        uint8_t payload[] = {0xa5, 'd', 'a', 't', 'a', 0x5a};
        uint8_t before[sizeof payload], used[sizeof f.used];
        memcpy(before, payload, sizeof payload);
        memcpy(used, f.used, sizeof used);
        assert(skr_machine_map_ram(&f.machine, UINT64_MAX - 3, payload + 1, 4,
                                   writable ? SKR_MACHINE_WRITE : SKR_MACHINE_READ) ==
               SKR_MACHINE_OK);
        descriptor(&f, 0, UINT64_MAX - 2, 4, writable ? WRITE : 0, 0);
        offer(&f, 0);
        LimitPayload ctx = {0, writable, payload + 1};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, limit_payload_handler, &ctx, &irq) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(!ctx.calls && !irq && !f.queue.completed && !f.mmio_calls);
        assert(!memcmp(payload, before, sizeof payload));
        assert(!memcmp(f.used, used, sizeof used));
        descriptor(&f, 0, UINT64_MAX - 3, 4, writable ? WRITE : 0, 0);
        assert(skr_virtio_split_service(&f.queue, limit_payload_handler, &ctx, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        if (writable) memcpy(before + 1, "edge", 4);
        put(used + 2, 2, 1);
        put(used + 4, 4, 0);
        put(used + 8, 4, writable ? 4 : 0);
        assert(!memcmp(payload, before, sizeof payload));
        assert(!memcmp(f.used, used, sizeof used));
        assert(ctx.calls == 1 && irq && f.queue.completed == 1 && !f.mmio_calls);
        assert(skr_virtio_split_service(&f.queue, limit_payload_handler, &ctx, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(ctx.calls == 1 && !irq && !f.mmio_calls);
    }
}

/* A late overflowing writable descriptor must not expose an earlier
 * writable segment to the device. Repair the last descriptor only. */
static void check_late_payload_address_limit(void) {
    Fixture f;
    setup(&f);
    uint8_t edge[] = {0xa5, 0x5a, 0x5a, 0x5a, 0x5a, 0xa5};
    uint8_t old_edge[sizeof edge], old_output[sizeof f.output], old_used[sizeof f.used];
    memcpy(old_edge, edge, sizeof edge);
    memcpy(old_output, f.output, sizeof old_output);
    memcpy(old_used, f.used, sizeof old_used);
    assert(skr_machine_map_ram(&f.machine, UINT64_MAX - 3, edge + 1, 4,
                               SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    f.input[0] = 0xb2;
    f.input[1] = 0xc3;
    descriptor(&f, 0, INPUT_ADDRESS, 2, NEXT, 1);
    descriptor(&f, 1, OUTPUT_ADDRESS, 1, WRITE | NEXT, 2);
    descriptor(&f, 2, UINT64_MAX, 2, WRITE, 0);
    offer(&f, 0);
    unsigned calls = 0;
    int irq = 1;
    for (unsigned i = 0; i < 2; ++i) {
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, write_batch_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(!calls && !irq && !f.queue.completed && !f.mmio_calls);
        assert(!memcmp(old_edge, edge, sizeof edge));
        assert(!memcmp(old_output, f.output, sizeof old_output));
        assert(!memcmp(old_used, f.used, sizeof old_used));
    }
    descriptor(&f, 2, UINT64_MAX, 1, WRITE, 0);
    assert(skr_virtio_split_service(&f.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    old_output[0] = 0xb2;
    old_edge[4] = 0xc3;
    put(old_used + 2, 2, 1);
    put(old_used + 4, 4, 0);
    put(old_used + 8, 4, 2);
    assert(!memcmp(old_edge, edge, sizeof edge));
    assert(!memcmp(old_output, f.output, sizeof old_output));
    assert(!memcmp(old_used, f.used, sizeof old_used));
    assert(calls == 1 && irq && f.queue.completed == 1 && !f.mmio_calls);
    assert(skr_virtio_split_service(&f.queue, write_batch_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq && !f.mmio_calls);
}

/* Reject a wrapped producer overrun before dispatch, then accept exactly
 * a full repaired batch without disturbing completed ring entries. */
static void check_wrapped_pending_overrun(void) {
    Fixture f;
    setup(&f);
    f.queue.completed = UINT16_MAX - 1;
    put(f.used + 2, 2, f.queue.completed);
    put(f.available + 2, 2, f.queue.completed);
    for (unsigned i = 0; i < SIZE; ++i) {
        descriptor(&f, i, INPUT_ADDRESS, 0, 0, 0);
        offer(&f, (uint16_t)i);
    }
    uint8_t saved[sizeof f.used];
    memcpy(saved, f.used, sizeof saved);
    put(f.available + 2, 2, SIZE - 1);
    unsigned calls = 0;
    int irq = 1;
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !irq && f.queue.completed == UINT16_MAX - 1);
    assert(!memcmp(saved, f.used, sizeof saved));
    put(f.available + 2, 2, SIZE - 2);
    for (unsigned i = 0; i < SIZE; ++i) {
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == i + 1 && irq);
        unsigned slot = (UINT16_MAX - 1u + i) % SIZE;
        assert(get(f.used + 4 + slot * 8, 4) == i);
        assert(get(f.used + 8 + slot * 8, 4) == 0);
    }
    assert(f.queue.completed == SIZE - 2);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == SIZE && !irq && !f.mmio_calls);
}

/* Invalid API arguments must clear the caller's stale IRQ indication
 * without touching a valid pending queue, which remains serviceable. */
static void check_invalid_service_arguments(void) {
    Fixture f;
    setup(&f);
    descriptor(&f, 0, INPUT_ADDRESS, 0, 0, 0);
    offer(&f, 0);
    uint8_t saved[sizeof f.used];
    memcpy(saved, f.used, sizeof saved);
    unsigned calls = 0;
    int irq = 1;
    assert(skr_virtio_split_service(NULL, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
    assert(!irq && !calls);
    irq = 1;
    assert(skr_virtio_split_service(&f.queue, NULL, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
    assert(!irq && !calls);
    SkrVirtioSplit detached = f.queue;
    detached.machine = NULL;
    irq = 1;
    assert(skr_virtio_split_service(&detached, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
    assert(!irq && !calls);
    assert(!memcmp(saved, f.used, sizeof saved) && !f.queue.completed);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(irq && calls == 1 && f.queue.completed == 1);
    assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(!irq && calls == 1 && !f.mmio_calls);
}

/* Permission faults during reinitialization must not change the active
 * queue, either ring's backing bytes, or device state. */
static void check_init_permission_atomicity(void) {
    const size_t sizes[] = {SIZE * 16, 4 + SIZE * 2, 4 + SIZE * 8};
    const unsigned wrong[] = {SKR_MACHINE_WRITE, SKR_MACHINE_WRITE, SKR_MACHINE_READ};
    for (unsigned which = 0; which < 3; ++which) {
        Fixture f;
        setup(&f);
        unsigned calls = 0;
        int irq = 1;
        descriptor(&f, 0, INPUT_ADDRESS, 0, 0, 0);
        offer(&f, 0);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        uint8_t backing[SIZE * 16], before[sizeof backing], used[sizeof f.used];
        memset(backing, 0xa6, sizeof backing);
        memcpy(before, backing, sizeof before);
        memcpy(used, f.used, sizeof used);
        assert(skr_machine_map_ram(&f.machine, ALIAS_ADDRESS, backing, sizes[which],
                                   wrong[which]) == SKR_MACHINE_OK);
        SkrVirtioSplitLayout layout = f.queue.layout;
        uint64_t *addresses[] = {&layout.descriptors, &layout.available, &layout.used};
        *addresses[which] = ALIAS_ADDRESS;
        assert(skr_virtio_split_init(&f.queue, &f.machine, layout) ==
               SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(f.queue.machine == &f.machine && f.queue.completed == 1 &&
               f.queue.layout.descriptors == DESC_ADDRESS &&
               f.queue.layout.available == AVAIL_ADDRESS &&
               f.queue.layout.used == USED_ADDRESS && f.queue.layout.size == SIZE);
        assert(!memcmp(backing, before, sizeof backing));
        assert(!memcmp(f.used, used, sizeof used));
        assert(calls == 1 && !f.mmio_calls);
        offer(&f, 0);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, NULL) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 2 && f.queue.completed == 2 && get(f.used + 2, 2) == 2);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 2 && !irq && !f.mmio_calls);
    }
}


/* A reserved available-ring flag must not retire the pending request,
 * including across 16-bit index rollover and with IRQ suppression set. */
static void check_reserved_avail_flags_at_wrap(void) {
    for (unsigned bit = 1; bit < 16; ++bit) {
        for (unsigned suppress = 0; suppress < 2; ++suppress) {
            Fixture fixture;
            setup(&fixture);
            unsigned calls = 0;
            int irq = 1;
            fixture.queue.completed = UINT16_MAX;
            put(fixture.used + 2, 2, UINT16_MAX);
            put(fixture.available + 2, 2, UINT16_MAX);
            descriptor(&fixture, 2, UINT64_MAX, 0, 0, 0);
            offer(&fixture, 2);
            assert(get(fixture.available + 2, 2) == 0);
            put(fixture.available, 2, (1u << bit) | suppress);
            uint8_t used_before[sizeof fixture.used];
            uint8_t avail_before[sizeof fixture.available];
            memcpy(used_before, fixture.used, sizeof used_before);
            memcpy(avail_before, fixture.available, sizeof avail_before);
            for (unsigned retry = 0; retry < 2; ++retry) {
                irq = 1;
                assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                       SKR_VIRTIO_SPLIT_MALFORMED);
                assert(!calls && !irq && !fixture.mmio_calls);
                assert(fixture.queue.completed == UINT16_MAX);
                assert(!memcmp(used_before, fixture.used, sizeof used_before));
                assert(!memcmp(avail_before, fixture.available, sizeof avail_before));
            }
            put(fixture.available, 2, suppress);
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(calls == 1 && irq == !suppress && !fixture.mmio_calls);
            assert(fixture.queue.completed == 0 && get(fixture.used + 2, 2) == 0);
            assert(get(fixture.used + 4 + (SIZE - 1) * 8, 4) == 2);
            assert(get(fixture.used + 8 + (SIZE - 1) * 8, 4) == 0);
            assert(!memcmp(fixture.used + 4, used_before + 4, (SIZE - 1) * 8));
            irq = 1;
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(calls == 1 && !irq && !fixture.mmio_calls);
        }
    }
}

/* Device retry or impossible used length at rollover cannot consume
 * the pending head or overwrite an already committed used element. */
static SkrVirtioSplitDisposition zero_capacity_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 1 && !segments[0].length);
    *used_length = state->reported;
    return state->disposition;
}

static void check_zero_capacity_retry_at_wrap(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        f.queue.completed = UINT16_MAX - 1;
        put(f.used + 2, 2, UINT16_MAX - 1);
        put(f.available + 2, 2, UINT16_MAX - 1);
        put(f.available, 2, suppress);
        descriptor(&f, 0, UINT64_MAX, 0, 0, 0);
        descriptor(&f, 1, UINT64_MAX, 0, WRITE, 0);
        offer(&f, 0);
        offer(&f, 1);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, zero_capacity_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 1 && irq == !suppress);
        uint8_t before[sizeof f.used];
        memcpy(before, f.used, sizeof before);
        state.disposition = SKR_VIRTIO_SPLIT_BLOCKED;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, zero_capacity_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_RETRY);
        assert(!irq && f.queue.completed == UINT16_MAX &&
               !memcmp(before, f.used, sizeof before));
        /* Explicit device failure and an unknown callback disposition
         * cannot publish a used entry, even at rollover. */
        const SkrVirtioSplitDisposition failures[] = {
            SKR_VIRTIO_SPLIT_DEVICE_FAILED, (SkrVirtioSplitDisposition)99
        };
        for (size_t i = 0; i < sizeof failures / sizeof failures[0]; ++i) {
            state.disposition = failures[i];
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, zero_capacity_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_DEVICE_ERROR);
            assert(state.calls == 3 + i && !irq && f.queue.completed == UINT16_MAX);
            assert(!memcmp(before, f.used, sizeof before) && !f.mmio_calls);
        }
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        state.reported = 1;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, zero_capacity_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(!irq && f.queue.completed == UINT16_MAX &&
               !memcmp(before, f.used, sizeof before));
        state.reported = 0;
        assert(skr_virtio_split_service(&f.queue, zero_capacity_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 6 && irq == !suppress && f.queue.completed == 0);
        assert(get(f.used + 2, 2) == 0 && get(f.used + 4 + 3 * 8, 4) == 1);
        assert(get(f.used + 8 + 3 * 8, 4) == 0);
        assert(!memcmp(f.used + 4, before + 4, 3 * 8));
        assert(skr_virtio_split_service(&f.queue, zero_capacity_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(!irq && state.calls == 6 && !f.mmio_calls);
    }
}

/* Unsupported indirect descriptor after a valid writable prefix must
 * not dispatch a partial chain or consume a wrapped available entry. */
static void check_late_indirect_at_wrap(void) {
    Fixture f;
    setup(&f);
    unsigned calls = 0;
    int irq = 1;
    f.queue.completed = UINT16_MAX;
    put(f.used + 2, 2, UINT16_MAX);
    put(f.available + 2, 2, UINT16_MAX);
    descriptor(&f, 0, UINT64_MAX, 0, WRITE | NEXT, 1);
    descriptor(&f, 1, UINT64_MAX, 0, WRITE | INDIRECT, 0);
    offer(&f, 0);
    uint8_t before[sizeof f.used], output[sizeof f.output];
    memcpy(before, f.used, sizeof before);
    memcpy(output, f.output, sizeof output);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, empty_pair_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_UNSUPPORTED);
        assert(!calls && !irq && f.queue.completed == UINT16_MAX);
        assert(!memcmp(before, f.used, sizeof before));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!f.mmio_calls);
    }
    descriptor(&f, 1, UINT64_MAX, 0, WRITE, 0);
    assert(skr_virtio_split_service(&f.queue, empty_pair_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && f.queue.completed == 0);
    put(before + 2, 2, 0);
    put(before + 4 + 3 * 8, 4, 0);
    put(before + 8 + 3 * 8, 4, 0);
    assert(!memcmp(before, f.used, sizeof before));
    assert(skr_virtio_split_service(&f.queue, empty_pair_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq && !f.mmio_calls);
}

static void check_late_next_at_wrap(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
        int irq = 1;
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 2, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE | NEXT, SIZE);
        offer(&f, 2);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(!state.calls && !irq && f.queue.completed == UINT16_MAX);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!f.mmio_calls);
        }
        /* NEXT is meaningful only when its flag is present. Leaving the
         * invalid index untouched is a legal repair, even across rollover. */
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, SIZE);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 1 && irq == !suppress && f.queue.completed == 0);
        put(used + 2, 2, 0);
        put(used + 4 + 3 * 8, 4, 2);
        put(used + 8 + 3 * 8, 4, 3);
        assert(!memcmp(used, f.used, sizeof used));
        memcpy(output, "abc", 3);
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 1 && !irq && !f.mmio_calls);
    }
}

/* Every reserved descriptor bit must fail before a device handler runs,
 * including when it is discovered after a writable segment. */
static void check_reserved_descriptor_flags(void) {
    for (unsigned slot = 0; slot < 3; ++slot) {
        for (unsigned bit = 3; bit < 16; ++bit) {
            Fixture fixture;
            setup(&fixture);
            HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 0};
            int irq = 1;
            const uint16_t flags[] = {NEXT, WRITE | NEXT, WRITE};
            const uint64_t addresses[] = {INPUT_ADDRESS, OUTPUT_ADDRESS + 1,
                                           OUTPUT_ADDRESS + 6};
            const uint32_t lengths[] = {3, 1, 2};
            for (unsigned i = 0; i < 3; ++i)
                descriptor(&fixture, i, addresses[i], lengths[i],
                           flags[i] | (i == slot ? 1u << bit : 0), i + 1);
            offer(&fixture, 0);
            uint8_t used_before[sizeof fixture.used], output_before[sizeof fixture.output];
            memcpy(used_before, fixture.used, sizeof used_before);
            memcpy(output_before, fixture.output, sizeof output_before);
            assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(!state.calls && !irq && !fixture.queue.completed && !fixture.mmio_calls);
            assert(!memcmp(used_before, fixture.used, sizeof used_before));
            assert(!memcmp(output_before, fixture.output, sizeof output_before));
            descriptor(&fixture, slot, addresses[slot], lengths[slot], flags[slot], slot + 1);
            assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(state.calls == 1 && irq && fixture.queue.completed == 1);
            assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 4, 4) == 0 &&
                   get(fixture.used + 8, 4) == 3);
            assert(skr_virtio_split_service(&fixture.queue, copy_request, &state, &irq) ==
                   SKR_VIRTIO_SPLIT_EMPTY);
            assert(state.calls == 1 && !irq);
        }
    }
}

/* A bad available-ring head must not replay an already retired request
 * or lose a subsequent valid request across the 16-bit wrap. */
static void check_invalid_available_head_at_wrap(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        unsigned calls = 0;
        int irq = 1;
        f.queue.completed = UINT16_MAX - 1;
        put(f.used + 2, 2, f.queue.completed);
        put(f.available + 2, 2, f.queue.completed);
        put(f.available, 2, suppress);
        for (unsigned i = 0; i < SIZE; ++i)
            descriptor(&f, i, UINT64_MAX, 0, 0, 0);
        offer(&f, 2);
        offer(&f, UINT16_MAX);
        offer(&f, 1);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq == !suppress && f.queue.completed == UINT16_MAX);
        uint8_t used[sizeof f.used];
        memcpy(used, f.used, sizeof used);
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(calls == 1 && !irq && f.queue.completed == UINT16_MAX);
            assert(!memcmp(used, f.used, sizeof used) && !f.mmio_calls);
        }
        put(f.available + 4 + (UINT16_MAX % SIZE) * 2, 2, 3);
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 2 && irq == !suppress && f.queue.completed == 0);
        put(used + 2, 2, 0);
        put(used + 4 + 3 * 8, 4, 3);
        put(used + 8 + 3 * 8, 4, 0);
        assert(!memcmp(used, f.used, sizeof used));
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 3 && irq == !suppress && f.queue.completed == 1);
        put(used + 2, 2, 1);
        put(used + 4, 4, 1);
        put(used + 8, 4, 0);
        assert(!memcmp(used, f.used, sizeof used));
        assert(skr_virtio_split_service(&f.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == 3 && !irq && !f.mmio_calls);
    }
}

/* The interrupt decision belongs to the successful service attempt, not
 * an earlier blocked attempt. Exercise both directions across rollover. */
static void check_irq_policy_changes_after_retry(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available + 2, 2, UINT16_MAX);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == UINT16_MAX);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        put(f.available, 2, !suppress);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == (int)suppress && f.queue.completed == 0);
        put(used + 2, 2, 0);
        put(used + 4 + 3 * 8, 4, 3);
        put(used + 8 + 3 * 8, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A singleton writable queue must retain its sole pending descriptor
 * across backpressure and invalid lengths, then publish exactly one entry. */
static SkrVirtioSplitDisposition singleton_write_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 1 && segments[0].device_writable &&
           segments[0].length == 3 && segments[0].writable &&
           !segments[0].readable);
    if (state->disposition == SKR_VIRTIO_SPLIT_COMPLETE && state->reported == 3)
        memcpy(segments[0].writable, "abc", 3);
    *used_length = state->reported;
    return state->disposition;
}

static void check_singleton_writable_backpressure(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        SkrVirtioSplitLayout layout = f.queue.layout;
        layout.size = 1;
        assert(skr_virtio_split_init(&f.queue, &f.machine, layout) ==
               SKR_VIRTIO_SPLIT_OK);
        f.queue.completed = UINT16_MAX;
        put(f.used + 2, 2, UINT16_MAX);
        put(f.available, 2, suppress);
        put(f.available + 2, 2, 0);
        put(f.available + 4, 2, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 2, 3, WRITE, 0);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 3};
        int irq = 1;
        for (unsigned attempt = 0; attempt < 4; ++attempt) {
            if (attempt == 2)
                state.disposition = SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            if (attempt == 3) {
                state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
                state.reported = 4;
            }
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                             &state, &irq) ==
                   (attempt < 2 ? SKR_VIRTIO_SPLIT_RETRY :
                                  SKR_VIRTIO_SPLIT_DEVICE_ERROR));
            assert(state.calls == attempt + 1 && !irq &&
                   f.queue.completed == UINT16_MAX && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
        }
        state.reported = 3;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 5 && irq == !suppress && f.queue.completed == 0);
        put(used + 2, 2, 0);
        put(used + 4, 4, 0);
        put(used + 8, 4, 3);
        memcpy(output + 2, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, NULL) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 5 && !f.mmio_calls);
    }
}

/* A producer can fill the remaining available slots while the oldest
 * request is blocked.  Retrying must neither skip nor retire later heads. */
static SkrVirtioSplitDisposition ordered_write_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 1 && segments[0].length == 1 &&
           segments[0].device_writable && segments[0].writable &&
           !segments[0].readable);
    if (state->disposition == SKR_VIRTIO_SPLIT_BLOCKED)
        return SKR_VIRTIO_SPLIT_BLOCKED;
    segments[0].writable[0] = (uint8_t)state->reported;
    *used_length = 1;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_full_batch_retry_from(uint16_t initial, unsigned phase) {
    Fixture f;
    setup(&f);
    f.queue.completed = initial;
    put(f.used + 2, 2, initial);
    put(f.available + 2, 2, initial);
    const unsigned heads[] = {2, 0, 3, 1};
    for (unsigned i = 0; i < SIZE; ++i)
        descriptor(&f, i, OUTPUT_ADDRESS + i, 1, WRITE, 0);
    offer(&f, heads[0]);
    uint8_t used[sizeof f.used], output[sizeof f.output];
    memcpy(used, f.used, sizeof used);
    memcpy(output, f.output, sizeof output);
    HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
    int irq = 1;
    assert(skr_virtio_split_service(&f.queue, ordered_write_request,
                                     &state, &irq) == SKR_VIRTIO_SPLIT_RETRY);
    assert(state.calls == 1 && !irq && f.queue.completed == initial);
    for (unsigned i = 1; i < SIZE; ++i)
        offer(&f, heads[i]);
    assert(skr_virtio_split_service(&f.queue, ordered_write_request,
                                     &state, &irq) == SKR_VIRTIO_SPLIT_RETRY);
    assert(state.calls == 2 && !irq && f.queue.completed == initial);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(output, f.output, sizeof output));
    uint8_t available[sizeof f.available], descriptors[sizeof f.descriptors];
    memcpy(available, f.available, sizeof available);
    memcpy(descriptors, f.descriptors, sizeof descriptors);
    /* A transient producer overrun must not invoke the blocked handler
     * or retire any request; restoring the index recovers the full batch. */
    put(f.available + 2, 2, (uint16_t)(initial + SIZE + 1));
    irq = 1;
    assert(skr_virtio_split_service(&f.queue, ordered_write_request,
                                     &state, &irq) == SKR_VIRTIO_SPLIT_MALFORMED);
    assert(state.calls == 2 && !irq && f.queue.completed == initial);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(output, f.output, sizeof output));
    assert(!memcmp(descriptors, f.descriptors, sizeof descriptors));
    put(f.available + 2, 2, (uint16_t)(initial + SIZE));
    assert(!memcmp(available, f.available, sizeof available));
    state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
    for (unsigned i = 0; i < SIZE; ++i) {
        unsigned slot = (uint16_t)(initial + i) % SIZE;
        uint16_t completed = (uint16_t)(initial + i + 1);
        unsigned suppress = (i + phase) % 2;
        state.reported = 0xa0 + i;
        put(f.available, 2, suppress);
        put(available, 2, suppress);
        assert(skr_virtio_split_service(&f.queue, ordered_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == i + 3 && irq == !suppress);
        assert(f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, heads[i]);
        put(used + 8 + 8 * slot, 4, 1);
        output[heads[i]] = (uint8_t)state.reported;
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(available, f.available, sizeof available));
        assert(!memcmp(descriptors, f.descriptors, sizeof descriptors));
    }
    assert(skr_virtio_split_service(&f.queue, ordered_write_request,
                                     &state, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
    assert(state.calls == SIZE + 2 && !irq && !f.mmio_calls);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(output, f.output, sizeof output));
}

static void check_full_batch_arrives_during_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
        for (unsigned phase = 0; phase < 2; ++phase)
            check_full_batch_retry_from(starts[i], phase);
}

/* Nonempty read-only chains have zero device-write capacity. */
static SkrVirtioSplitDisposition read_only_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 2);
    assert(!segments[0].device_writable && segments[0].readable &&
           !segments[0].writable && segments[0].length == 2);
    assert(!segments[1].device_writable && segments[1].readable &&
           !segments[1].writable && segments[1].length == 1);
    assert(!memcmp(segments[0].readable, "ab", 2));
    assert(segments[1].readable[0] == 'c');
    *used_length = state->reported;
    return state->disposition;
}

static void check_read_only_capacity_at_wrap(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned index = 0; index < sizeof starts / sizeof starts[0]; ++index)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned omit_irq = 0; omit_irq < 2; ++omit_irq)
    for (unsigned final_suppress = 0; final_suppress < 2; ++final_suppress) {
        const uint16_t initial = starts[index];
        const uint16_t completed = (uint16_t)(initial + 1);
        const unsigned slot = initial % SIZE;
        Fixture f;
        setup(&f);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input + 2, "ab", 2);
        f.input[9] = 'c';
        descriptor(&f, 3, INPUT_ADDRESS + 2, 2, NEXT, 1);
        descriptor(&f, 1, INPUT_ADDRESS + 9, 1, 0, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], input[sizeof f.input], output[sizeof f.output];
        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        memcpy(used, f.used, sizeof used);
        memcpy(input, f.input, sizeof input);
        memcpy(output, f.output, sizeof output);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_COMPLETE, 1};
        int irq = 1;
        const SkrVirtioSplitDisposition dispositions[] = {
            SKR_VIRTIO_SPLIT_BLOCKED, SKR_VIRTIO_SPLIT_DEVICE_FAILED,
            (SkrVirtioSplitDisposition)99
        };
        for (unsigned i = 0; i < sizeof dispositions / sizeof dispositions[0]; ++i) {
            state.disposition = dispositions[i];
            state.reported = UINT32_MAX;
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, read_only_request,
                                             &state, omit_irq ? NULL : &irq) ==
                   (i == 0 ? SKR_VIRTIO_SPLIT_RETRY : SKR_VIRTIO_SPLIT_DEVICE_ERROR));
            assert(state.calls == i + 1 && irq == (int)omit_irq &&
                   f.queue.completed == initial && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
        }
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        const uint32_t invalid[] = {1, 3, UINT32_MAX};
        for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
            state.reported = invalid[i];
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, read_only_request,
                                             &state, omit_irq ? NULL : &irq) ==
                   SKR_VIRTIO_SPLIT_DEVICE_ERROR);
            assert(state.calls == i + 4 && irq == (int)omit_irq &&
                   f.queue.completed == initial && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
        }
        put(f.available, 2, final_suppress);
        put(avail, 2, final_suppress);
        state.reported = 0;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, read_only_request,
                                         &state, omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 7 && irq == (omit_irq || !final_suppress) && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 0);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, read_only_request,
                                         &state, omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(state.calls == 7 && irq == (int)omit_irq && !f.mmio_calls);
    }
}

/* The used length describes the actual write, not total capacity. */
static SkrVirtioSplitDisposition partial_write_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 3 && segments[0].length == 2 &&
           !segments[0].device_writable && segments[0].readable);
    assert(!memcmp(segments[0].readable, "ab", 2));
    assert(segments[1].device_writable && segments[1].length == 2 &&
           segments[1].writable);
    assert(segments[2].device_writable && segments[2].length == 3 &&
           segments[2].writable);
    if (state->disposition != SKR_VIRTIO_SPLIT_COMPLETE)
        return state->disposition;
    if (state->reported <= 5) {
        for (uint32_t i = 0; i < state->reported; ++i)
            if (i < 2)
                segments[1].writable[i] = (uint8_t)(0x30 + i);
            else
                segments[2].writable[i - 2] = (uint8_t)(0x30 + i);
    }
    *used_length = state->reported;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_partial_writes_at_wrap(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned scenario = 0; scenario < 48 * (sizeof starts / sizeof starts[0]); ++scenario) {
        uint16_t initial = starts[scenario / 48];
        uint16_t completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        uint32_t length = (scenario % 24) / 4;
        unsigned suppress = (scenario / 2) % 2;
        unsigned omit_irq = scenario % 2;
        unsigned final_suppress = suppress ^ ((scenario / 24) % 2);
        Fixture f;
        setup(&f);
        /* Distinct guest addresses can share backing RAM with ring metadata. */
        assert(skr_machine_map_ram(&f.machine, SPLIT_ADDRESS, f.used,
                                   sizeof f.used, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input + 3, "ab", 2);
        descriptor(&f, 3, INPUT_ADDRESS + 3, 2, NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 2, 2, WRITE | NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 9, 3, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], desc[sizeof f.descriptors];
        uint8_t avail[sizeof f.available];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, length};
        int irq = 1;
        const SkrVirtioSplitDisposition dispositions[] = {
            SKR_VIRTIO_SPLIT_BLOCKED, SKR_VIRTIO_SPLIT_DEVICE_FAILED,
            (SkrVirtioSplitDisposition)99, SKR_VIRTIO_SPLIT_COMPLETE,
            SKR_VIRTIO_SPLIT_COMPLETE
        };
        for (unsigned attempt = 0; attempt < 5; ++attempt) {
            state.disposition = dispositions[attempt];
            state.reported = attempt == 3 ? 6 :
                             attempt == 4 ? UINT32_MAX : length;
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                             &state, omit_irq ? NULL : &irq) ==
                   (attempt == 0 ? SKR_VIRTIO_SPLIT_RETRY :
                                   SKR_VIRTIO_SPLIT_DEVICE_ERROR));
            assert(state.calls == attempt + 1 && irq == (int)omit_irq &&
                   f.queue.completed == initial && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
            if (attempt == 0) {
                /* A reserved flag arriving during backpressure must be
                 * rejected before dispatch, even with a valid mixed chain. */
                for (unsigned bit = 1; bit < 16; ++bit) {
                    put(f.available, 2, suppress | (1u << bit));
                    put(avail, 2, suppress | (1u << bit));
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.available, 2, suppress);
                put(avail, 2, suppress);
                /* Re-read avail.idx after backpressure, including wraparound. */
                const uint16_t bad_pending[] = {SIZE + 1, UINT16_MAX};
                for (unsigned i = 0; i < sizeof bad_pending / sizeof bad_pending[0]; ++i) {
                    put(f.available + 2, 2, (uint16_t)(initial + bad_pending[i]));
                    put(avail + 2, 2, (uint16_t)(initial + bad_pending[i]));
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.available + 2, 2, completed);
                put(avail + 2, 2, completed);
                /* A corrupt head must not dispatch the previously blocked
                 * mixed chain or publish a completion. */
                const uint16_t invalid_heads[] = {SIZE, UINT16_MAX};
                for (unsigned i = 0; i < sizeof invalid_heads / sizeof invalid_heads[0]; ++i) {
                    put(f.available + 4 + 2 * slot, 2, invalid_heads[i]);
                    put(avail + 4 + 2 * slot, 2, invalid_heads[i]);
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.available + 4 + 2 * slot, 2, 3);
                put(avail + 4 + 2 * slot, 2, 3);
                /* Revalidate the final writable descriptor's flags on retry,
                 * including unsupported indirect and invalid direction order. */
                for (unsigned bit = 3; bit < 16; ++bit) {
                    unsigned flags = WRITE | (1u << bit);
                    put(f.descriptors + 12, 2, flags);
                    put(desc + 12, 2, flags);
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                const unsigned invalid_flags[] = {WRITE | INDIRECT, 0};
                for (unsigned i = 0; i < sizeof invalid_flags / sizeof invalid_flags[0]; ++i) {
                    put(f.descriptors + 12, 2, invalid_flags[i]);
                    put(desc + 12, 2, invalid_flags[i]);
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           (i == 0 ? SKR_VIRTIO_SPLIT_UNSUPPORTED : SKR_VIRTIO_SPLIT_MALFORMED));
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.descriptors + 12, 2, WRITE);
                put(desc + 12, 2, WRITE);
                /* Revalidate the final writable span after backpressure,
                 * without calling the handler or touching earlier spans. */
                const uint64_t bad_addresses[] = {
                    OUTPUT_ADDRESS + sizeof f.output - 2, INPUT_ADDRESS,
                    DEVICE_ADDRESS, ALIAS_ADDRESS, USED_ADDRESS + 4,
                    SPLIT_ADDRESS + 2, SPLIT_ADDRESS + 12
                };
                for (unsigned i = 0; i < sizeof bad_addresses / sizeof bad_addresses[0]; ++i) {
                    put(f.descriptors, 8, bad_addresses[i]);
                    put(desc, 8, bad_addresses[i]);
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           (i >= 4 ? SKR_VIRTIO_SPLIT_MALFORMED :
                                     SKR_VIRTIO_SPLIT_MEMORY_FAULT));
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.descriptors, 8, OUTPUT_ADDRESS + 9);
                put(desc, 8, OUTPUT_ADDRESS + 9);
                /* A changed final length must be validated afresh, including
                 * aggregate 32-bit length overflow, before device dispatch. */
                const uint32_t bad_lengths[] = {
                    (uint32_t)sizeof f.output, UINT32_MAX
                };
                for (unsigned i = 0; i < sizeof bad_lengths / sizeof bad_lengths[0]; ++i) {
                    put(f.descriptors + 8, 4, bad_lengths[i]);
                    put(desc + 8, 4, bad_lengths[i]);
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           (i == 0 ? SKR_VIRTIO_SPLIT_MEMORY_FAULT :
                                     SKR_VIRTIO_SPLIT_MALFORMED));
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.descriptors + 8, 4, 3);
                put(desc + 8, 4, 3);
                /* Revalidate an interior NEXT link on every retry. */
                const uint16_t invalid_next[] = {1, 3, SIZE, UINT16_MAX};
                for (unsigned i = 0; i < sizeof invalid_next / sizeof invalid_next[0]; ++i) {
                    put(f.descriptors + 16 + 14, 2, invalid_next[i]);
                    put(desc + 16 + 14, 2, invalid_next[i]);
                    irq = 1;
                    assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                                     &state, omit_irq ? NULL : &irq) ==
                           SKR_VIRTIO_SPLIT_MALFORMED);
                    assert(state.calls == 1 && irq == (int)omit_irq &&
                           f.queue.completed == initial && !f.mmio_calls);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(output, f.output, sizeof output));
                    assert(!memcmp(input, f.input, sizeof input));
                    assert(!memcmp(desc, f.descriptors, sizeof desc));
                    assert(!memcmp(avail, f.available, sizeof avail));
                }
                put(f.descriptors + 16 + 14, 2, 0);
                put(desc + 16 + 14, 2, 0);
            }
        }
        /* The driver can change IRQ suppression during a stalled request. */
        put(f.available, 2, final_suppress);
        put(avail, 2, final_suppress);
        state.reported = length;
        assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                         &state, omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 6 && irq == (omit_irq || !final_suppress) &&
               f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, length);
        for (uint32_t i = 0; i < length; ++i)
            output[i < 2 ? 2 + i : 9 + i - 2] = (uint8_t)(0x30 + i);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(skr_virtio_split_service(&f.queue, partial_write_request,
                                         &state, omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 6 && irq == (int)omit_irq && !f.mmio_calls);
    }
}

/* Retrying a blocked request must resolve the current descriptor spans,
 * rather than reusing pointers or data from the original dispatch. */
static void check_relocated_payload_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned index = 0; index < sizeof starts / sizeof starts[0]; ++index)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned omit_irq = 0; omit_irq < 2; ++omit_irq) {
        const uint16_t initial = starts[index];
        const uint16_t completed = (uint16_t)(initial + 1);
        const unsigned slot = initial % SIZE;
        Fixture f;
        setup(&f);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "old", 3);
        memcpy(f.input + 8, "new", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS, 1, WRITE | NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], input[sizeof f.input], output[sizeof f.output];
        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
        memcpy(used, f.used, sizeof used);
        memcpy(input, f.input, sizeof input);
        memcpy(output, f.output, sizeof output);
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && irq == (int)omit_irq && f.queue.completed == initial);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        /* Repoint all spans; an unused terminal NEXT field must be ignored. */
        descriptor(&f, 3, INPUT_ADDRESS + 8, 3, NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 5, 1, WRITE | NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 10, 2, WRITE, UINT16_MAX);
        memcpy(desc, f.descriptors, sizeof desc);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == (omit_irq || !suppress) &&
               f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        output[5] = 'n';
        memcpy(output + 10, "ew", 2);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && irq == (int)omit_irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
    }
}

/* Zero-length spans do not require a mapped address. On retry, a
 * transition to a nonempty span must be checked before dispatch. */
static SkrVirtioSplitDisposition mixed_empty_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    HandlerState *state = context;
    ++state->calls;
    assert(count == 4);
    assert(!segments[0].length && !segments[0].device_writable &&
           !segments[0].readable && !segments[0].writable);
    assert(segments[1].length == 3 && !segments[1].device_writable &&
           segments[1].readable && !segments[1].writable);
    assert(!segments[2].length && segments[2].device_writable &&
           !segments[2].readable && !segments[2].writable);
    assert(segments[3].length == 3 && segments[3].device_writable &&
           !segments[3].readable && segments[3].writable);
    if (state->disposition != SKR_VIRTIO_SPLIT_COMPLETE)
        return state->disposition;
    memcpy(segments[3].writable, segments[1].readable, 3);
    *used_length = 3;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void check_empty_span_transition_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned omit_irq = 0; omit_irq < 2; ++omit_irq) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input + 2, "abc", 3);
        descriptor(&f, 3, DEVICE_ADDRESS, 0, NEXT, 1);
        descriptor(&f, 1, INPUT_ADDRESS + 2, 3, NEXT, 0);
        descriptor(&f, 0, UINT64_MAX, 0, WRITE | NEXT, 2);
        descriptor(&f, 2, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], input[sizeof f.input], output[sizeof f.output];
        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
        memcpy(used, f.used, sizeof used);
        memcpy(input, f.input, sizeof input);
        memcpy(output, f.output, sizeof output);
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, mixed_empty_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && irq == (int)omit_irq && f.queue.completed == initial);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        const unsigned empty_slots[] = {3, 0};
        for (unsigned j = 0; j < 2; ++j) {
            unsigned offset = empty_slots[j] * 16 + 8;
            put(f.descriptors + offset, 4, 1);
            put(desc + offset, 4, 1);
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, mixed_empty_request, &state,
                                             omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_MEMORY_FAULT);
            assert(state.calls == 1 && irq == (int)omit_irq &&
                   f.queue.completed == initial && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
            put(f.descriptors + offset, 4, 0);
            put(desc + offset, 4, 0);
        }
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, mixed_empty_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == (omit_irq || !suppress) &&
               f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output + 5, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, mixed_empty_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && irq == (int)omit_irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
    }
}

/* Ring spans must be resolved again when a blocked request is retried.
 * Rebuild a mapping table between calls, never during device dispatch. */
static void check_ring_permissions_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned omit_irq = 0; omit_irq < 2; ++omit_irq) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        descriptor(&f, 3, OUTPUT_ADDRESS + 4, 3, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && irq == (int)omit_irq && f.queue.completed == initial);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        SkrMachine original = f.machine;
        const uint64_t addresses[] = {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS};
        uint8_t *backings[] = {f.descriptors, f.available, f.used};
        const size_t sizes[] = {sizeof f.descriptors, sizeof f.available, sizeof f.used};
        const unsigned perms[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
        for (unsigned bad = 0; bad < 3; ++bad) {
            SkrMachine replacement = {0};
            for (unsigned ring = 0; ring < 3; ++ring) {
                unsigned permission = perms[ring];
                if (ring == bad)
                    permission = permission == SKR_MACHINE_READ ? SKR_MACHINE_WRITE : SKR_MACHINE_READ;
                assert(skr_machine_map_ram(&replacement, addresses[ring], backings[ring],
                                           sizes[ring], permission) == SKR_MACHINE_OK);
            }
            assert(skr_machine_map_ram(&replacement, OUTPUT_ADDRESS, f.output,
                                       sizeof f.output, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            f.machine = replacement;
            state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
            state.reported = 3;
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                             omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_MEMORY_FAULT);
            assert(state.calls == 1 && irq == (int)omit_irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
        }
        f.machine = original;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == (omit_irq || !suppress) &&
               f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output + 4, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && irq == (int)omit_irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
    }
}

/* Remapping all ring backings between service calls must not write to
 * retired host spans or reuse the old available head. */
static void check_ring_relocation_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned omit_irq = 0; omit_irq < 2; ++omit_irq) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, !suppress);
        descriptor(&f, 3, OUTPUT_ADDRESS, 3, WRITE, 0);
        offer(&f, 3);
        uint8_t old_desc[sizeof f.descriptors], old_avail[sizeof f.available];
        uint8_t old_used[sizeof f.used], expected_output[sizeof f.output];
        memcpy(old_desc, f.descriptors, sizeof old_desc);
        memcpy(old_avail, f.available, sizeof old_avail);
        memcpy(old_used, f.used, sizeof old_used);
        memcpy(expected_output, f.output, sizeof expected_output);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && irq == (int)omit_irq && f.queue.completed == initial);
        assert(!memcmp(old_used, f.used, sizeof old_used));
        assert(!memcmp(expected_output, f.output, sizeof expected_output));

        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
        uint8_t used[sizeof f.used], expected_used[sizeof f.used];
        memset(desc, 0, sizeof desc);
        memcpy(avail, old_avail, sizeof avail);
        memset(used, 0x6b, sizeof used);
        put(used, 2, 0);
        put(used + 2, 2, initial);
        memcpy(expected_used, used, sizeof used);
        put(desc + 16, 8, OUTPUT_ADDRESS + 5);
        put(desc + 24, 4, 3);
        put(desc + 28, 2, WRITE);
        put(avail, 2, suppress);
        put(avail + 4 + 2 * slot, 2, 1);
        SkrMachine replacement = {0};
        assert(skr_machine_map_ram(&replacement, DESC_ADDRESS, desc, sizeof desc,
                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&replacement, AVAIL_ADDRESS, avail, sizeof avail,
                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&replacement, USED_ADDRESS, used, sizeof used,
                                   SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        assert(skr_machine_map_ram(&replacement, OUTPUT_ADDRESS, f.output, sizeof f.output,
                                   SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        f.machine = replacement;
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        state.reported = 3;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == (omit_irq || !suppress) &&
               f.queue.completed == completed);
        put(expected_used + 2, 2, completed);
        put(expected_used + 4 + 8 * slot, 4, 1);
        put(expected_used + 8 + 8 * slot, 4, 3);
        memcpy(expected_output + 5, "abc", 3);
        assert(!memcmp(expected_used, used, sizeof used));
        assert(!memcmp(expected_output, f.output, sizeof expected_output));
        assert(!memcmp(old_desc, f.descriptors, sizeof old_desc));
        assert(!memcmp(old_avail, f.available, sizeof old_avail));
        assert(!memcmp(old_used, f.used, sizeof old_used));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         omit_irq ? NULL : &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && irq == (int)omit_irq && !f.mmio_calls);
        assert(!memcmp(expected_used, used, sizeof used));
        assert(!memcmp(expected_output, f.output, sizeof expected_output));
    }
}

/* Rejected reinitialization must leave a blocked request and its live
 * queue intact, including the completed index across rollover. */
static void check_failed_reinit_preserves_blocked_request(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        descriptor(&f, 3, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&f, 3);
        uint8_t desc[sizeof f.descriptors], avail[sizeof f.available];
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(avail, f.available, sizeof avail);
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq);
        const SkrVirtioSplitLayout bad[] = {
            {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 0},
            {DESC_ADDRESS, AVAIL_ADDRESS + 1, USED_ADDRESS, SIZE},
            {DESC_ADDRESS, AVAIL_ADDRESS, ALIAS_ADDRESS, SIZE}
        };
        const SkrVirtioSplitStatus status[] = {
            SKR_VIRTIO_SPLIT_INVALID_LAYOUT, SKR_VIRTIO_SPLIT_INVALID_LAYOUT,
            SKR_VIRTIO_SPLIT_MEMORY_FAULT
        };
        for (unsigned j = 0; j < sizeof bad / sizeof bad[0]; ++j) {
            assert(skr_virtio_split_init(&f.queue, &f.machine, bad[j]) == status[j]);
            assert(f.queue.machine == &f.machine &&
                   f.queue.layout.descriptors == DESC_ADDRESS &&
                   f.queue.layout.available == AVAIL_ADDRESS &&
                   f.queue.layout.used == USED_ADDRESS &&
                   f.queue.layout.size == SIZE && f.queue.completed == initial);
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                             &irq) == SKR_VIRTIO_SPLIT_RETRY);
            assert(state.calls == j + 2 && !irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
        }
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        state.reported = 3;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 5 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + slot * 8, 4, 3);
        put(used + 8 + slot * 8, 4, 3);
        memcpy(output + 5, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 5 && !irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
    }
}

/* Explicit driver reset discards pending work on the old queue.  A
 * replacement machine must not be able to complete that old request. */
static void check_reinit_replaces_blocked_machine(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture old, fresh;
        setup(&old);
        setup(&fresh);
        old.queue.completed = starts[i];
        put(old.used + 2, 2, starts[i]);
        put(old.available + 2, 2, starts[i]);
        descriptor(&old, 3, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&old, 3);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && old.queue.completed == starts[i]);
        uint8_t desc[sizeof old.descriptors], avail[sizeof old.available];
        uint8_t used[sizeof old.used], output[sizeof old.output];
        memcpy(desc, old.descriptors, sizeof desc);
        memcpy(avail, old.available, sizeof avail);
        memcpy(used, old.used, sizeof used);
        memcpy(output, old.output, sizeof output);
        put(fresh.available, 2, suppress);
        assert(skr_virtio_split_init(&old.queue, &fresh.machine, fresh.queue.layout) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(old.queue.machine == &fresh.machine && old.queue.completed == 0);
        assert(get(fresh.used, 4) == 0);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        state.reported = 3;
        irq = 1;
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 1 && !irq);
        descriptor(&fresh, 1, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&fresh, 1);
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && old.queue.completed == 1);
        assert(get(fresh.used + 2, 2) == 1 && get(fresh.used + 4, 4) == 1 &&
               get(fresh.used + 8, 4) == 3);
        assert(!memcmp(fresh.output + 5, "abc", 3));
        assert(!memcmp(desc, old.descriptors, sizeof desc));
        assert(!memcmp(avail, old.available, sizeof avail));
        assert(!memcmp(used, old.used, sizeof used));
        assert(!memcmp(output, old.output, sizeof output));
        irq = 1;
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !old.mmio_calls && !fresh.mmio_calls);
    }
}

/* Reset the same ring after backpressure, including a wrapped pending
 * head. Driver clears avail before reset; stale descriptors remain inert. */
static void check_same_ring_reset_discards_blocked_head(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned size = 1; size <= SIZE; size *= 2) {
        Fixture f;
        setup(&f);
        f.queue.completed = starts[i];
        put(f.used + 2, 2, starts[i]);
        put(f.available + 2, 2, starts[i]);
        descriptor(&f, 3, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&f, 3);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == starts[i]);
        uint8_t desc[sizeof f.descriptors], used[sizeof f.used];
        uint8_t output[sizeof f.output], avail[sizeof f.available];
        memcpy(desc, f.descriptors, sizeof desc);
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memset(f.available, 0, sizeof f.available);
        put(f.available, 2, suppress);
        memcpy(avail, f.available, sizeof avail);
        SkrVirtioSplitLayout layout = f.queue.layout;
        layout.size = size;
        assert(skr_virtio_split_init(&f.queue, &f.machine, layout) ==
               SKR_VIRTIO_SPLIT_OK);
        memset(used, 0, 4);
        assert(f.queue.layout.size == size && f.queue.completed == 0 &&
               !memcmp(used, f.used, sizeof used));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(!memcmp(avail, f.available, sizeof avail));
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        state.reported = 3;
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 1 && !irq && !memcmp(output, f.output, sizeof output));
        const unsigned new_head = size == 1 ? 0 : 1;
        descriptor(&f, new_head, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&f, new_head);
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == 1);
        put(used + 2, 2, 1);
        put(used + 4, 4, new_head);
        put(used + 8, 4, 3);
        memcpy(output + 5, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
    }
}

/* Failed replacement with another machine must not change the old binding
 * or initialize the candidate's used ring. */
static void check_failed_machine_replacement_preserves_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture old, candidate;
        setup(&old);
        setup(&candidate);
        old.queue.completed = starts[i];
        put(old.used + 2, 2, starts[i]);
        put(old.available + 2, 2, starts[i]);
        put(old.available, 2, suppress);
        descriptor(&old, 3, OUTPUT_ADDRESS + 5, 3, WRITE, 0);
        offer(&old, 3);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq);
        uint8_t old_used[sizeof old.used], old_output[sizeof old.output];
        uint8_t candidate_used[sizeof candidate.used];
        memcpy(old_used, old.used, sizeof old_used);
        memcpy(old_output, old.output, sizeof old_output);
        memset(candidate.used, 0xa5, sizeof candidate.used);
        memcpy(candidate_used, candidate.used, sizeof candidate_used);
        const SkrVirtioSplitLayout bad[] = {
            {ALIAS_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, SIZE},
            {DESC_ADDRESS, ALIAS_ADDRESS, USED_ADDRESS, SIZE},
            {DESC_ADDRESS, AVAIL_ADDRESS, ALIAS_ADDRESS, SIZE},
            {DESC_ADDRESS + 1, AVAIL_ADDRESS, USED_ADDRESS, SIZE},
            {DESC_ADDRESS, AVAIL_ADDRESS + 1, USED_ADDRESS, SIZE},
            {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS + 1, SIZE},
            {DESC_ADDRESS, DESC_ADDRESS, USED_ADDRESS, SIZE},
            {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, 3}
        };
        const SkrVirtioSplitStatus expected[] = {
            SKR_VIRTIO_SPLIT_MEMORY_FAULT, SKR_VIRTIO_SPLIT_MEMORY_FAULT,
            SKR_VIRTIO_SPLIT_MEMORY_FAULT, SKR_VIRTIO_SPLIT_INVALID_LAYOUT,
            SKR_VIRTIO_SPLIT_INVALID_LAYOUT, SKR_VIRTIO_SPLIT_INVALID_LAYOUT,
            SKR_VIRTIO_SPLIT_INVALID_LAYOUT, SKR_VIRTIO_SPLIT_INVALID_LAYOUT
        };
        uint8_t candidate_desc[sizeof candidate.descriptors];
        uint8_t candidate_avail[sizeof candidate.available];
        uint8_t candidate_output[sizeof candidate.output];
        memcpy(candidate_desc, candidate.descriptors, sizeof candidate_desc);
        memcpy(candidate_avail, candidate.available, sizeof candidate_avail);
        memcpy(candidate_output, candidate.output, sizeof candidate_output);
        for (unsigned j = 0; j < sizeof bad / sizeof bad[0]; ++j) {
            assert(skr_virtio_split_init(&old.queue, &candidate.machine, bad[j]) ==
                   expected[j]);
            assert(old.queue.machine == &old.machine &&
                   old.queue.completed == starts[i] && old.queue.layout.size == SIZE &&
                   old.queue.layout.descriptors == DESC_ADDRESS &&
                   old.queue.layout.available == AVAIL_ADDRESS &&
                   old.queue.layout.used == USED_ADDRESS);
            assert(!memcmp(candidate_used, candidate.used, sizeof candidate_used));
            assert(!memcmp(candidate_desc, candidate.descriptors, sizeof candidate_desc));
            assert(!memcmp(candidate_avail, candidate.available, sizeof candidate_avail));
            assert(!memcmp(candidate_output, candidate.output, sizeof candidate_output));
            assert(!memcmp(old_used, old.used, sizeof old_used));
            assert(!memcmp(old_output, old.output, sizeof old_output));
            assert(state.calls == 1 && !old.mmio_calls && !candidate.mmio_calls);
        }
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        state.reported = 3;
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress &&
               old.queue.completed == (uint16_t)(starts[i] + 1));
        put(old_used + 2, 2, (uint16_t)(starts[i] + 1));
        put(old_used + 4 + (starts[i] % SIZE) * 8, 4, 3);
        put(old_used + 8 + (starts[i] % SIZE) * 8, 4, 3);
        memcpy(old_output + 5, "abc", 3);
        assert(!memcmp(old_used, old.used, sizeof old_used));
        assert(!memcmp(old_output, old.output, sizeof old_output));
        assert(!memcmp(candidate_used, candidate.used, sizeof candidate_used));
        irq = 1;
        assert(skr_virtio_split_service(&old.queue, singleton_write_request, &state,
                                         &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !old.mmio_calls && !candidate.mmio_calls);
    }
}

/* Invalid API calls must not retire a request already held by backpressure. */
static void check_invalid_service_preserves_blocked_head(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available, 2, suppress);
        put(f.available + 2, 2, completed);
        put(f.available + 4 + 2 * slot, 2, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 2, 3, WRITE, 0);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 3};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq);
        SkrVirtioSplit detached = f.queue;
        detached.machine = NULL;
        for (unsigned mode = 0; mode < 2; ++mode)
        for (unsigned bad = 0; bad < 3; ++bad) {
            irq = 1;
            assert(skr_virtio_split_service(
                       bad == 0 ? NULL : bad == 1 ? &f.queue : &detached,
                       bad == 1 ? NULL : singleton_write_request,
                       &state, mode ? NULL : &irq) == SKR_VIRTIO_SPLIT_INVALID_ARGUMENT);
            assert(irq == (int)mode && state.calls == 1 &&
                   f.queue.completed == initial && !f.mmio_calls);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 0);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output + 2, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* An unrecognized device disposition is not a completion.  The IRQ
 * output is optional even when a retried writable request finally retires. */
static void check_unknown_disposition_without_irq(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available, 2, suppress);
        put(f.available + 2, 2, completed);
        put(f.available + 4 + 2 * slot, 2, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 2, 3, WRITE, 0);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 3};
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, NULL) == SKR_VIRTIO_SPLIT_RETRY);
        state.disposition = (SkrVirtioSplitDisposition)127;
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(!irq && state.calls == 2 && f.queue.completed == initial);
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, NULL) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(state.calls == 3 && f.queue.completed == initial && !f.mmio_calls);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, NULL) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 4 && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 0);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output + 2, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, NULL) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 4 && !f.mmio_calls);
    }
}

/* A blocked request must revalidate the current available head, rather
 * than retaining a stale descriptor index from the previous callback. */
static void check_head_revalidation_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available, 2, suppress);
        put(f.available + 2, 2, completed);
        put(f.available + 4 + 2 * slot, 2, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS + 2, 3, WRITE, 0);
        descriptor(&f, 1, OUTPUT_ADDRESS + 6, 3, WRITE, 0);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 3};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq);
        put(f.available + 4 + 2 * slot, 2, SIZE);
        put(avail + 4 + 2 * slot, 2, SIZE);
        irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_MALFORMED);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        put(f.available + 4 + 2 * slot, 2, 1);
        put(avail + 4 + 2 * slot, 2, 1);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 1);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output + 6, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                         &state, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A cycle introduced after a blocked dispatch must fail before the handler. */
static void check_cycle_introduced_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], avail[sizeof f.available];
        uint8_t desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE | NEXT, cycle);
        uint8_t malformed[sizeof f.descriptors];
        memcpy(malformed, f.descriptors, sizeof malformed);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
                   == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(state.calls == 1 && !irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(malformed, f.descriptors, sizeof malformed));
        }
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A readable descriptor after a writable one must be revalidated on retry. */
static void check_direction_reversal_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned length = 0; length < 2; ++length) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], avail[sizeof f.available];
        uint8_t desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        descriptor(&f, 1, INPUT_ADDRESS + 4, length, 0, 0);
        uint8_t malformed[sizeof f.descriptors];
        memcpy(malformed, f.descriptors, sizeof malformed);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
                   == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(state.calls == 1 && !irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(malformed, f.descriptors, sizeof malformed));
        }
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

static void check_reserved_avail_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned bit = 1; bit < 16; ++bit) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], avail[sizeof f.available];
        uint8_t desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        put(f.available, 2, suppress | (1u << bit));
        uint8_t malformed[sizeof f.available];
        memcpy(malformed, f.available, sizeof malformed);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
                   == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(state.calls == 1 && !irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(malformed, f.available, sizeof malformed));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
        }
        put(f.available, 2, suppress);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* Revalidate reserved and unsupported indirect flags on every descriptor
 * of a previously blocked mixed chain. */
static void check_descriptor_flags_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned pos = 0; pos < 3; ++pos)
    for (unsigned bit = 2; bit < 16; ++bit) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], avail[sizeof f.available];
        uint8_t desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        unsigned idx = pos == 0 ? 3 : pos - 1;
        unsigned flags = pos == 0 ? NEXT : pos == 1 ? WRITE | NEXT : WRITE;
        put(f.descriptors + 16 * idx + 12, 2, flags | (1u << bit));
        uint8_t malformed[sizeof f.descriptors];
        memcpy(malformed, f.descriptors, sizeof malformed);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
                   == (bit == 2 ? SKR_VIRTIO_SPLIT_UNSUPPORTED : SKR_VIRTIO_SPLIT_MALFORMED));
            assert(state.calls == 1 && !irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(malformed, f.descriptors, sizeof malformed));
        }
        put(f.descriptors + 16 * idx + 12, 2, flags);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* An out-of-range next index in either link must be revalidated on retry. */
static void check_next_index_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress)
    for (unsigned pos = 0; pos < 2; ++pos)
    for (unsigned bad = 0; bad < 3; ++bad) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], avail[sizeof f.available];
        uint8_t desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        unsigned idx = pos == 0 ? 3 : pos - 1;
        const uint16_t invalid[] = {SIZE, SIZE + 1, UINT16_MAX};
        put(f.descriptors + 16 * idx + 14, 2, invalid[bad]);
        uint8_t malformed[sizeof f.descriptors];
        memcpy(malformed, f.descriptors, sizeof malformed);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
                   == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(state.calls == 1 && !irq && f.queue.completed == initial);
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            assert(!memcmp(input, f.input, sizeof input));
            assert(!memcmp(avail, f.available, sizeof avail));
            assert(!memcmp(malformed, f.descriptors, sizeof malformed));
        }
        put(f.descriptors + 16 * idx + 14, 2, pos);
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A changed producer index must be re-read even after backpressure.
 * A withdrawn offer is empty; an impossible backward delta is malformed.
 * Neither may retire the original request or invoke the handler. */
static void check_available_index_revalidation_after_retry(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], completed = (uint16_t)(initial + 1);
        unsigned slot = initial % SIZE;
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        memcpy(f.input, "abc", 3);
        descriptor(&f, 3, INPUT_ADDRESS, 3, NEXT, 0);
        descriptor(&f, 0, OUTPUT_ADDRESS, 1, WRITE | NEXT, 1);
        descriptor(&f, 1, OUTPUT_ADDRESS + 1, 2, WRITE, 0);
        offer(&f, 3);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        uint8_t input[sizeof f.input], avail[sizeof f.available], desc[sizeof f.descriptors];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        memcpy(input, f.input, sizeof input);
        memcpy(avail, f.available, sizeof avail);
        memcpy(desc, f.descriptors, sizeof desc);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 0};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        const uint16_t changed[] = {initial, (uint16_t)(initial - 1),
                                    (uint16_t)(initial + SIZE + 1)};
        for (unsigned j = 0; j < sizeof changed / sizeof changed[0]; ++j) {
            put(f.available + 2, 2, changed[j]);
            uint8_t current[sizeof f.available];
            memcpy(current, f.available, sizeof current);
            for (unsigned attempt = 0; attempt < 2; ++attempt) {
                irq = 1;
                assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
                       == (j == 0 ? SKR_VIRTIO_SPLIT_EMPTY : SKR_VIRTIO_SPLIT_MALFORMED));
                assert(state.calls == 1 && !irq && f.queue.completed == initial);
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(output, f.output, sizeof output));
                assert(!memcmp(input, f.input, sizeof input));
                assert(!memcmp(current, f.available, sizeof current));
                assert(!memcmp(desc, f.descriptors, sizeof desc));
            }
        }
        put(f.available + 2, 2, completed);
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == completed);
        put(used + 2, 2, completed);
        put(used + 4 + 8 * slot, 4, 3);
        put(used + 8 + 8 * slot, 4, 3);
        memcpy(output, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(!memcmp(input, f.input, sizeof input));
        assert(!memcmp(avail, f.available, sizeof avail));
        assert(!memcmp(desc, f.descriptors, sizeof desc));
        assert(skr_virtio_split_service(&f.queue, copy_request, &state, &irq)
               == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 2 && !irq && !f.mmio_calls);
    }
}

/* A later malformed head must not retire or replay the older blocked head. */
static void check_later_bad_head_after_backpressure(void) {
    const uint16_t starts[] = {0, 1, 2, 3, UINT16_MAX - 1, UINT16_MAX};
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i)
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f;
        setup(&f);
        uint16_t initial = starts[i], first = (uint16_t)(initial + 1);
        uint16_t last = (uint16_t)(initial + 2);
        f.queue.completed = initial;
        put(f.used + 2, 2, initial);
        put(f.available + 2, 2, initial);
        put(f.available, 2, suppress);
        descriptor(&f, 0, OUTPUT_ADDRESS + 2, 3, WRITE, 0);
        descriptor(&f, 1, OUTPUT_ADDRESS + 6, 3, WRITE, 0);
        offer(&f, 0);
        HandlerState state = {0, SKR_VIRTIO_SPLIT_BLOCKED, 3};
        int irq = 1;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                       &state, &irq) == SKR_VIRTIO_SPLIT_RETRY);
        assert(state.calls == 1 && !irq && f.queue.completed == initial);
        offer(&f, SIZE);
        uint8_t used[sizeof f.used], output[sizeof f.output];
        memcpy(used, f.used, sizeof used);
        memcpy(output, f.output, sizeof output);
        state.disposition = SKR_VIRTIO_SPLIT_COMPLETE;
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                       &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 2 && irq == !suppress && f.queue.completed == first);
        put(used + 2, 2, first);
        put(used + 4 + 8 * (initial % SIZE), 4, 0);
        put(used + 8 + 8 * (initial % SIZE), 4, 3);
        memcpy(output + 2, "abc", 3);
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(output, f.output, sizeof output));
            irq = 1;
            assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                           &state, &irq) == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(state.calls == 2 && !irq && f.queue.completed == first);
        }
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        put(f.available + 4 + 2 * (first % SIZE), 2, 1);
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                       &state, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(state.calls == 3 && irq == !suppress && f.queue.completed == last);
        put(used + 2, 2, last);
        put(used + 4 + 8 * (first % SIZE), 4, 1);
        put(used + 8 + 8 * (first % SIZE), 4, 3);
        memcpy(output + 6, "abc", 3);
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(output, f.output, sizeof output));
        assert(skr_virtio_split_service(&f.queue, singleton_write_request,
                                       &state, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(state.calls == 3 && !irq && !f.mmio_calls);
    }
}

int main(void) {
    check_later_bad_head_after_backpressure();
    check_available_index_revalidation_after_retry();
    check_next_index_after_retry();
    check_descriptor_flags_after_retry();
    check_reserved_avail_after_retry();
    check_direction_reversal_after_retry();
    check_cycle_introduced_after_retry();
    check_head_revalidation_after_retry();
    check_unknown_disposition_without_irq();
    check_invalid_service_preserves_blocked_head();
    check_failed_machine_replacement_preserves_retry();
    check_same_ring_reset_discards_blocked_head();
    check_reinit_replaces_blocked_machine();
    check_failed_reinit_preserves_blocked_request();
    check_ring_relocation_after_retry();
    check_ring_permissions_after_retry();
    check_empty_span_transition_after_retry();
    check_relocated_payload_after_retry();
    check_partial_writes_at_wrap();
    check_read_only_capacity_at_wrap();
    check_full_batch_arrives_during_retry();
    check_singleton_writable_backpressure();
    check_irq_policy_changes_after_retry();
    check_invalid_available_head_at_wrap();
    check_reserved_descriptor_flags();
    check_late_next_at_wrap();
    check_late_indirect_at_wrap();
    check_zero_capacity_retry_at_wrap();
    check_reserved_avail_flags_at_wrap();
    check_init_permission_atomicity();
    check_invalid_service_arguments();
    check_wrapped_pending_overrun();
    check_ring_address_limit();
    check_payload_address_limit();
    check_late_payload_address_limit();
    check_last_physical_byte();
    check_reserved_flags_after_prefix();
    check_empty_descriptor_direction_order();
    check_short_ring_reinit();
    check_late_writable_cycle();
    check_adjacent_ring_backing();
    check_successful_reinit_resets_only_header();
    check_init_alias_atomicity();
    check_read_alias_and_empty_boundary();
    check_late_alias_after_write();
    check_late_segment_fault_after_write(DEVICE_ADDRESS);
    /* Ordinary RAM without write permission must be rejected just as MMIO. */
    check_late_segment_fault_after_write(INPUT_ADDRESS + 8);
    check_wrapped_batch_fault_repair();
    check_maximum_direct_chain();
    check_normal_and_backpressure();
    check_layout();
    check_malformed_chain();
    check_index_rollover();
    puts("VirtIO split ring bounds, permissions, backpressure and rollover: PASS");
    return 0;
}
