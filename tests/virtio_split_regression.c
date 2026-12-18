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
    unsigned calls = 0;
    int irq = 1;
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !irq && !queue.completed && get(used, 4) == 0 &&
           used[4] == 0x7d && output == 0x5a);
    uint8_t *last = desc + (N - 1) * 16;
    put(last, 8, OUTPUT_ADDRESS);
    put(last + 8, 4, 1);
    put(last + 12, 2, WRITE);
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && irq && queue.completed == 1 && get(used + 2, 2) == 1 &&
           get(used + 4, 4) == 0 && get(used + 8, 4) == 1 &&
           used[12] == 0x7d && output == 0xa5);
    assert(skr_virtio_split_service(&queue, maximum_chain_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == 1 && !irq);
}


/* Distinct guest ranges may still alias host storage. Reject every ring
 * pair even when only its final/first byte overlaps; adjacent spans are
 * valid. Failed initialization must leave the queue and backing bytes intact. */
static void check_ring_host_alias_boundaries(void) {
    enum { D = SIZE * 16, A = 4 + SIZE * 2, U = 4 + SIZE * 8 };
    const size_t lengths[] = {D, A, U};
    const uint64_t addresses[] = {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ, SKR_MACHINE_WRITE};
    const SkrVirtioSplitLayout layout = {DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, SIZE};
    for (unsigned first = 0; first < 3; ++first) {
        for (unsigned second = 0; second < 3; ++second) {
            if (first == second) continue;
            for (unsigned overlap = 0; overlap <= 1; ++overlap) {
                SkrMachine machine = {0};
                SkrVirtioSplit queue = {0};
                uint8_t backing[256], expected[256];
                size_t offsets[3] = {192, 192, 192};
                offsets[first] = 0;
                offsets[second] = lengths[first] - overlap;
                memset(backing, 0x7d, sizeof backing);
                memcpy(expected, backing, sizeof backing);
                for (unsigned i = 0; i < 3; ++i)
                    assert(skr_machine_map_ram(&machine, addresses[i],
                           backing + offsets[i], lengths[i], permissions[i]) ==
                           SKR_MACHINE_OK);
                SkrVirtioSplitStatus result = skr_virtio_split_init(&queue, &machine, layout);
                if (overlap) {
                    assert(result == SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
                    assert(!queue.machine && !queue.completed && !queue.layout.size);
                } else {
                    assert(result == SKR_VIRTIO_SPLIT_OK);
                    assert(queue.machine == &machine && queue.layout.size == SIZE);
                    memset(expected + offsets[2], 0, 4);
                }
                assert(!memcmp(backing, expected, sizeof backing));
                if (overlap) {
                    Fixture live;
                    setup(&live);
                    live.queue.completed = 3;
                    SkrVirtioSplit prior = live.queue;
                    assert(skr_virtio_split_init(&live.queue, &machine, layout) ==
                           SKR_VIRTIO_SPLIT_INVALID_LAYOUT);
                    assert(live.queue.machine == prior.machine &&
                           live.queue.completed == prior.completed &&
                           live.queue.layout.descriptors == prior.layout.descriptors &&
                           live.queue.layout.available == prior.layout.available &&
                           live.queue.layout.used == prior.layout.used &&
                           live.queue.layout.size == prior.layout.size);
                    assert(!memcmp(backing, expected, sizeof backing));
                }
            }
        }
    }
}


/* A full offered ring can contain an invalid middle head. Preserve the
 * completed prefix, then resume exactly at the repaired slot. */
static void check_full_ring_prefix_recovery(void) {
    for (unsigned suppress = 0; suppress <= 1; ++suppress) {
        Fixture fixture;
        setup(&fixture);
        unsigned calls = 0;
        int irq = 1;
        put(fixture.available, 2, suppress);
        for (unsigned i = 0; i < SIZE; ++i) {
            descriptor(&fixture, i, UINT64_MAX, 0, 0, 0);
            offer(&fixture, (uint16_t)(i == 1 ? SIZE : i));
        }
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == 1 && irq == !suppress && fixture.queue.completed == 1);
        uint8_t prefix[sizeof fixture.used];
        memcpy(prefix, fixture.used, sizeof prefix);
        for (unsigned retry = 0; retry < 2; ++retry) {
            irq = 1;
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_MALFORMED);
            assert(calls == 1 && !irq && fixture.queue.completed == 1 &&
                   !memcmp(prefix, fixture.used, sizeof prefix));
        }
        put(fixture.available + 6, 2, 1);
        for (unsigned i = 1; i < SIZE; ++i) {
            assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
                   SKR_VIRTIO_SPLIT_OK);
            assert(calls == i + 1 && irq == !suppress &&
                   fixture.queue.completed == i + 1 &&
                   get(fixture.used + 2, 2) == i + 1);
            for (unsigned j = 0; j <= i; ++j)
                assert(get(fixture.used + 4 + j * 8, 4) == j &&
                       get(fixture.used + 8 + j * 8, 4) == 0);
        }
        assert(skr_virtio_split_service(&fixture.queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_EMPTY);
        assert(calls == SIZE && !irq && !fixture.mmio_calls);
    }
}

/* At maximum queue occupancy, a bad final head must not erase completed
 * entries. After correction, service resumes at the exact pending slot. */
static void check_full_pending_recovery(void) {
    enum { N = SKR_VIRTIO_SPLIT_MAX_SIZE };
    SkrMachine machine = {0};
    SkrVirtioSplit queue;
    uint8_t desc[N * 16] = {0}, avail[4 + N * 2] = {0}, used[4 + N * 8];
    memset(used, 0x7d, sizeof used);
    assert(skr_machine_map_ram(&machine, DESC_ADDRESS, desc, sizeof desc,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, AVAIL_ADDRESS, avail, sizeof avail,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, USED_ADDRESS, used, sizeof used,
                               SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_virtio_split_init(&queue, &machine,
           (SkrVirtioSplitLayout){DESC_ADDRESS, AVAIL_ADDRESS, USED_ADDRESS, N}) ==
           SKR_VIRTIO_SPLIT_OK);
    for (unsigned i = 0; i < N; ++i) {
        put(desc + i * 16, 8, UINT64_MAX);
        put(avail + 4 + i * 2, 2, N - 1 - i);
    }
    put(avail + 4 + (N - 1) * 2, 2, N);
    put(avail + 2, 2, N + 1);
    unsigned calls = 0;
    int irq = 1;
    assert(skr_virtio_split_service(&queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(!calls && !irq && !queue.completed && used[4] == 0x7d);
    put(avail + 2, 2, N);
    put(avail, 2, 1);
    for (unsigned i = 0; i < N - 1; ++i) {
        assert(skr_virtio_split_service(&queue, empty_request, &calls, &irq) ==
               SKR_VIRTIO_SPLIT_OK);
        assert(calls == i + 1 && !irq && queue.completed == i + 1);
        assert(get(used + 4 + i * 8, 4) == N - 1 - i &&
               get(used + 8 + i * 8, 4) == 0);
    }
    uint8_t before[sizeof used];
    memcpy(before, used, sizeof used);
    assert(skr_virtio_split_service(&queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_MALFORMED);
    assert(calls == N - 1 && !irq && queue.completed == N - 1 &&
           !memcmp(before, used, sizeof used));
    put(avail + 4 + (N - 1) * 2, 2, 0);
    put(avail, 2, 0);
    assert(skr_virtio_split_service(&queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_OK);
    assert(calls == N && irq && queue.completed == N &&
           get(used + 2, 2) == N &&
           !memcmp(before + 4, used + 4, (N - 1) * 8) &&
           get(used + 4 + (N - 1) * 8, 4) == 0 &&
           get(used + 8 + (N - 1) * 8, 4) == 0);
    assert(skr_virtio_split_service(&queue, empty_request, &calls, &irq) ==
           SKR_VIRTIO_SPLIT_EMPTY);
    assert(calls == N && !irq);
}

int main(void) {
    check_ring_host_alias_boundaries();
    check_full_ring_prefix_recovery();
    check_full_pending_recovery();
    check_maximum_direct_chain();
    check_normal_and_backpressure();
    check_layout();
    check_malformed_chain();
    check_index_rollover();
    puts("VirtIO split ring bounds, permissions, backpressure and rollover: PASS");
    return 0;
}
