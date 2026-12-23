/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_block.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define DESC UINT64_C(0x1900000000)
#define AVAIL (DESC + UINT64_C(0x1000))
#define USED (DESC + UINT64_C(0x2000))
#define HEADER_A (DESC + UINT64_C(0x3000))
#define HEADER_B (DESC + UINT64_C(0x4000))
#define DATA_A (DESC + UINT64_C(0x5000))
#define DATA_B (DESC + UINT64_C(0x6000))
#define WRITE_SOURCE (DESC + UINT64_C(0x7000))
#define DISK_ALIAS (DESC + UINT64_C(0x8000))

enum { SIZE = 8, NEXT = 1, WRITE = 2, SECTOR = SKR_VIRTIO_BLOCK_SECTOR_SIZE };

typedef struct Fixture {
    SkrMachine machine;
    SkrVirtioSplit queue;
    SkrVirtioBlock block;
    uint8_t descriptors[16 * SIZE];
    uint8_t avail[4 + 2 * SIZE];
    uint8_t used[4 + 8 * SIZE];
    uint8_t header_a[7];
    uint8_t header_b[9];
    uint8_t data_a[333];
    uint8_t data_b[692];
    uint8_t write_source[SECTOR];
    uint8_t image[3 * SECTOR];
} Fixture;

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

static void header(Fixture *fixture, uint32_t type, uint64_t sector) {
    uint8_t bytes[16] = {0};
    put(bytes, 4, type);
    put(bytes + 8, 8, sector);
    memcpy(fixture->header_a, bytes, sizeof fixture->header_a);
    memcpy(fixture->header_b, bytes + sizeof fixture->header_a,
           sizeof fixture->header_b);
}

static void setup(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memset(fixture->data_a, 0x7d, sizeof fixture->data_a);
    memset(fixture->data_b, 0x7d, sizeof fixture->data_b);
    memset(fixture->write_source, 0xfe, sizeof fixture->write_source);
    for (size_t index = 0; index < sizeof fixture->image; ++index)
        fixture->image[index] = (uint8_t)(index * 47 + index / SECTOR);
    assert(!skr_virtio_block_init(&fixture->block, fixture->image, 0));
    assert(!skr_virtio_block_init(&fixture->block, fixture->image, SECTOR - 1));
    assert(skr_virtio_block_init(&fixture->block, fixture->image, sizeof fixture->image));
    assert(skr_virtio_block_capacity(&fixture->block) == 3);
    assert(skr_machine_map_ram(&fixture->machine, DESC, fixture->descriptors,
                               sizeof fixture->descriptors, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, AVAIL, fixture->avail,
                               sizeof fixture->avail, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, USED, fixture->used,
                               sizeof fixture->used, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, HEADER_A, fixture->header_a,
                               sizeof fixture->header_a, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, HEADER_B, fixture->header_b,
                               sizeof fixture->header_b, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, DATA_A, fixture->data_a,
                               sizeof fixture->data_a, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, DATA_B, fixture->data_b,
                               sizeof fixture->data_b, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, WRITE_SOURCE, fixture->write_source,
                               sizeof fixture->write_source, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    SkrVirtioSplitLayout layout = {DESC, AVAIL, USED, SIZE};
    assert(skr_virtio_split_init(&fixture->queue, &fixture->machine, layout) ==
           SKR_VIRTIO_SPLIT_OK);
    descriptor(fixture, 0, HEADER_A, sizeof fixture->header_a, NEXT, 1);
    descriptor(fixture, 1, HEADER_B, sizeof fixture->header_b, NEXT, 2);
    put(fixture->avail + 2, 2, 1);
}

static SkrVirtioSplitStatus service(Fixture *fixture) {
    int interrupt = 1;
    SkrVirtioSplitStatus result = skr_virtio_split_service(
        &fixture->queue, skr_virtio_block_request, &fixture->block, &interrupt);
    assert(interrupt == (result == SKR_VIRTIO_SPLIT_OK && !(get(fixture->avail, 2) & 1u)));
    return result;
}

static void check_reads(void) {
    Fixture fixture;
    setup(&fixture);
    header(&fixture, 0, 1);
    descriptor(&fixture, 2, DATA_A, sizeof fixture.data_a, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DATA_B, sizeof fixture.data_b, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 4, 4) == 0 &&
           get(fixture.used + 8, 4) == 2 * SECTOR + 1);
    assert(!memcmp(fixture.data_a, fixture.image + SECTOR, sizeof fixture.data_a));
    assert(!memcmp(fixture.data_b, fixture.image + SECTOR + sizeof fixture.data_a,
                   sizeof fixture.data_b - 1));
    assert(fixture.data_b[sizeof fixture.data_b - 1] == 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);

    put(fixture.avail + 6, 2, 0);
    put(fixture.avail + 2, 2, 2);
    header(&fixture, 0, 0);
    descriptor(&fixture, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DATA_A + 9, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(!memcmp(fixture.data_b, fixture.image, SECTOR) && fixture.data_a[9] == 0);
    assert(get(fixture.used + 2, 2) == 2 && get(fixture.used + 16, 4) == SECTOR + 1);
}

static void check_invalid_reads(void) {
    const uint64_t sectors[] = {2, 3, UINT64_MAX};
    for (size_t index = 0; index < sizeof sectors / sizeof sectors[0]; ++index) {
        Fixture fixture;
        setup(&fixture);
        header(&fixture, 0, sectors[index]);
        descriptor(&fixture, 2, DATA_A, sizeof fixture.data_a, WRITE | NEXT, 3);
        descriptor(&fixture, 3, DATA_B, sizeof fixture.data_b, WRITE, 0);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 8, 4) == 0);
        for (size_t data = 0; data < sizeof fixture.data_a; ++data)
            assert(fixture.data_a[data] == 0x7d);
        for (size_t data = 0; data + 1 < sizeof fixture.data_b; ++data)
            assert(fixture.data_b[data] == 0x7d);
        assert(fixture.data_b[sizeof fixture.data_b - 1] == 1);
    }

    Fixture fixture;
    setup(&fixture);
    header(&fixture, 0, 0);
    descriptor(&fixture, 2, DATA_B, SECTOR, WRITE, 0); /* 511 data bytes */
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(fixture.data_b[0] == 0x7d && fixture.data_b[SECTOR - 2] == 0x7d &&
           fixture.data_b[SECTOR - 1] == 1 && get(fixture.used + 8, 4) == 0);
}

static void check_command_rejection(void) {
    Fixture fixture;
    setup(&fixture);
    uint8_t previous[sizeof fixture.image];
    memcpy(previous, fixture.image, sizeof previous);
    header(&fixture, 1, 0);
    descriptor(&fixture, 2, WRITE_SOURCE, sizeof fixture.write_source, NEXT, 3);
    descriptor(&fixture, 3, DATA_B, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(fixture.data_b[0] == 1 && get(fixture.used + 8, 4) == 1 &&
           !memcmp(fixture.image, previous, sizeof previous));

    setup(&fixture);
    header(&fixture, 4, 0);
    descriptor(&fixture, 2, DATA_B, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(fixture.data_b[0] == 2 && get(fixture.used + 8, 4) == 1);

    setup(&fixture);
    descriptor(&fixture, 1, HEADER_B, 8, NEXT, 2);
    descriptor(&fixture, 2, DATA_B, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(fixture.data_b[0] == 1 && get(fixture.used + 8, 4) == 1);
}

static void check_invalid_destinations(void) {
    Fixture fixture;
    setup(&fixture);
    header(&fixture, 0, 0);
    descriptor(&fixture, 2, DATA_A, 256, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DATA_A + 16, 257, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(fixture.data_a[16] == 0x7d && get(fixture.used + 2, 2) == 0);

    assert(skr_machine_map_ram(&fixture.machine, DISK_ALIAS, fixture.image,
                               sizeof fixture.image, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    descriptor(&fixture, 2, DISK_ALIAS, SECTOR + 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(fixture.image[0] == 0 && get(fixture.used + 2, 2) == 0);

    descriptor(&fixture, 1, HEADER_B, sizeof fixture.header_b, 0, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(get(fixture.used + 2, 2) == 0);
}

/* Qualify every header cut through the actual guest descriptor ring, including
 * zero-length endpoint fragments and a status byte isolated from payload. */
static void check_ring_header_cuts(void) {
    const uint64_t sectors[] = {0, 1, 2, 3, UINT64_MAX};
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (size_t k = 0; k < sizeof sectors / sizeof sectors[0]; ++k) {
            Fixture f;
            setup(&f);
            uint8_t left[16], right[16], hdr[16] = {0};
            uint8_t expected_a[sizeof f.data_a], expected_b[sizeof f.data_b];
            uint8_t expected_used[sizeof f.used], image[sizeof f.image];
            memset(left, 0x5c, sizeof left);
            memset(right, 0x6d, sizeof right);
            put(hdr + 8, 8, sectors[k]);
            memcpy(left, hdr, cut);
            memcpy(right, hdr + cut, 16 - cut);
            const uint64_t left_addr = DESC + UINT64_C(0x9000);
            const uint64_t right_addr = DESC + UINT64_C(0xa000);
            assert(skr_machine_map_ram(&f.machine, left_addr, left, sizeof left,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            assert(skr_machine_map_ram(&f.machine, right_addr, right, sizeof right,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            descriptor(&f, 0, cut ? left_addr : UINT64_MAX, cut, NEXT, 1);
            descriptor(&f, 1, cut < 16 ? right_addr : UINT64_MAX, 16 - cut, NEXT, 2);
            descriptor(&f, 2, DATA_B + 3, SECTOR, WRITE | NEXT, 3);
            descriptor(&f, 3, DATA_A + 7, 1, WRITE, 0);
            memcpy(expected_a, f.data_a, sizeof expected_a);
            memcpy(expected_b, f.data_b, sizeof expected_b);
            memcpy(expected_used, f.used, sizeof expected_used);
            memcpy(image, f.image, sizeof image);
            const int valid = sectors[k] < 3;
            if (valid) memcpy(expected_b + 3, image + sectors[k] * SECTOR, SECTOR);
            expected_a[7] = valid ? 0 : 1;
            put(expected_used + 2, 2, 1);
            put(expected_used + 8, 4, valid ? SECTOR + 1 : 0);
            assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
            assert(f.queue.completed == 1);
            assert(!memcmp(expected_a, f.data_a, sizeof expected_a));
            assert(!memcmp(expected_b, f.data_b, sizeof expected_b));
            assert(!memcmp(expected_used, f.used, sizeof expected_used));
            assert(!memcmp(image, f.image, sizeof image));
            assert(!memcmp(left, hdr, cut));
            assert(!memcmp(right, hdr + cut, 16 - cut));
            for (size_t i = cut; i < sizeof left; ++i) assert(left[i] == 0x5c);
            for (size_t i = 16 - cut; i < sizeof right; ++i) assert(right[i] == 0x6d);
            assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
            assert(!memcmp(expected_used, f.used, sizeof expected_used));
        }
    }
}

/* A device-level rejection must leave the pending ring entry repairable.
 * Exercise every header cut and payload alias orderings, backing-image aliases and status aliases. */
static void check_ring_recovery_after_alias(unsigned prior, unsigned suppress, unsigned head) {
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (unsigned reverse = 0; reverse <= 4; ++reverse) {
            Fixture f;
            setup(&f);
            /* Advance the real queue, including through its last slot and
             * across ring wrap, rather than fabricating completed state. */
            for (unsigned n = 0; n < prior; ++n) {
                /* Make the overwritten slot distinguishable from a successful
                 * read: at wrap, slot zero previously completed with IOERR. */
                const int range_error = prior >= SIZE && n == 0;
                header(&f, 0, range_error ? 3 : 0);
                descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
                put(f.avail + 4 + 2 * (n % SIZE), 2, 0);
                put(f.avail + 2, 2, n + 1);
                assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
                assert(f.queue.completed == n + 1);
                assert(f.data_a[9] == (range_error ? 1 : 0));
                assert(get(f.used + 8 + 8 * (n % SIZE), 4) ==
                       (range_error ? 0u : SECTOR + 1u));
            }
            put(f.avail, 2, suppress);
            put(f.avail + 4 + 2 * (prior % SIZE), 2, head);
            put(f.avail + 2, 2, prior + 1);
            uint8_t avail_before[sizeof f.avail];
            memcpy(avail_before, f.avail, sizeof avail_before);
            uint8_t hdr[16] = {0};
            uint8_t left[16] = {0}, right[16] = {0};
            uint8_t expected_a[sizeof f.data_a], expected_b[sizeof f.data_b];
            uint8_t expected_used[sizeof f.used], image[sizeof f.image];
            put(hdr + 8, 8, 2);
            memcpy(left, hdr, cut);
            memcpy(right, hdr + cut, 16 - cut);
            const uint64_t a = DESC + UINT64_C(0x9000);
            const uint64_t b = DESC + UINT64_C(0xa000);
            assert(skr_machine_map_ram(&f.machine, a, left, sizeof left,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            assert(skr_machine_map_ram(&f.machine, b, right, sizeof right,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            descriptor(&f, (head + 0) % SIZE, cut ? a : UINT64_MAX, cut, NEXT, (head + 1) % SIZE);
            descriptor(&f, (head + 1) % SIZE, cut < 16 ? b : UINT64_MAX, 16 - cut, NEXT, (head + 2) % SIZE);
            if (reverse == 2) {
                /* Writable guest alias of the backing image must not be used. */
                assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, f.image,
                                           sizeof f.image, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
                descriptor(&f, (head + 2) % SIZE, DISK_ALIAS, 256, WRITE | NEXT, (head + 3) % SIZE);
                descriptor(&f, (head + 3) % SIZE, DATA_B + 256, 256, WRITE | NEXT, (head + 4) % SIZE);
            } else if (reverse >= 3) {
                descriptor(&f, (head + 2) % SIZE, DATA_B, 256, WRITE | NEXT, (head + 3) % SIZE);
                descriptor(&f, (head + 3) % SIZE, DATA_B + 256, 256, WRITE | NEXT, (head + 4) % SIZE);
                if (reverse == 4)
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, f.image,
                                               sizeof f.image, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            } else {
                /* Two payload spans overlap; both are individually mapped. */
                descriptor(&f, (head + 2) % SIZE, DATA_B + (reverse ? 16 : 0), 256, WRITE | NEXT, (head + 3) % SIZE);
                descriptor(&f, (head + 3) % SIZE, DATA_B + (reverse ? 0 : 16), 256, WRITE | NEXT, (head + 4) % SIZE);
            }
            /* A status byte must not alias payload or the backing image. */
            descriptor(&f, (head + 4) % SIZE, reverse == 3 ? DATA_B + 511 :
                       reverse == 4 ? DISK_ALIAS + SECTOR : DATA_A + 7, 1, WRITE, 0);
            memcpy(expected_a, f.data_a, sizeof expected_a);
            memcpy(expected_b, f.data_b, sizeof expected_b);
            memcpy(expected_used, f.used, sizeof expected_used);
            memcpy(image, f.image, sizeof image);
            assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
            assert(f.queue.completed == (unsigned)prior);
            assert(!memcmp(avail_before, f.avail, sizeof avail_before));
            assert(!memcmp(expected_a, f.data_a, sizeof expected_a));
            assert(!memcmp(expected_b, f.data_b, sizeof expected_b));
            assert(!memcmp(expected_used, f.used, sizeof expected_used));
            assert(!memcmp(image, f.image, sizeof image));
            /* Correct only the pending chain, without reset or re-notify. */
            descriptor(&f, (head + 2) % SIZE, DATA_B, 256, WRITE | NEXT, (head + 3) % SIZE);
            descriptor(&f, (head + 3) % SIZE, DATA_B + 256, 256, WRITE | NEXT, (head + 4) % SIZE);
            descriptor(&f, (head + 4) % SIZE, DATA_A + 7, 1, WRITE, 0);
            memcpy(expected_b, image + 2 * SECTOR, SECTOR);
            expected_a[7] = 0;
            put(expected_used + 2, 2, (unsigned)prior + 1);
            put(expected_used + 4 + 8 * (prior % SIZE), 4, head);
            put(expected_used + 8 + 8 * (prior % SIZE), 4, SECTOR + 1);
            assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
            assert(f.queue.completed == (unsigned)prior + 1);
            assert(!memcmp(avail_before, f.avail, sizeof avail_before));
            assert(!memcmp(expected_a, f.data_a, sizeof expected_a));
            assert(!memcmp(expected_b, f.data_b, sizeof expected_b));
            assert(!memcmp(expected_used, f.used, sizeof expected_used));
            assert(!memcmp(image, f.image, sizeof image));
            assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
            assert(!memcmp(expected_used, f.used, sizeof expected_used));
            assert(!memcmp(expected_a, f.data_a, sizeof expected_a));
            assert(!memcmp(expected_b, f.data_b, sizeof expected_b));
        }
    }
}

/* Advance the actual 16-bit producer and consumer indices to 0xffff.
 * A pending refusal across rollover must not become an empty queue or
 * consume the following valid chain. */
static void check_index_rollover_after_refusal(void) {
    for (unsigned suppress = 0; suppress <= 1; ++suppress) {
        Fixture f;
        setup(&f);
        header(&f, 0, 0);
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
        for (unsigned n = 0; n < UINT16_MAX; ++n) {
            put(f.avail + 4 + 2 * (n % SIZE), 2, 0);
            put(f.avail + 2, 2, n + 1);
            assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
            assert(f.queue.completed == n + 1);
        }
        assert(get(f.used + 2, 2) == UINT16_MAX);
        /* Publish two requests with distinct heads, one on each side of wrap. */
        put(f.avail, 2, suppress);
        put(f.avail + 4 + 2 * (UINT16_MAX % SIZE), 2, 0);
        put(f.avail + 4, 2, 4);
        put(f.avail + 2, 2, 1);
        header(&f, 0, 2);
        descriptor(&f, 2, DATA_B, 256, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_B + 16, 257, WRITE, 0);
        descriptor(&f, 4, HEADER_A, sizeof f.header_a, NEXT, 5);
        descriptor(&f, 5, HEADER_B, sizeof f.header_b, NEXT, 6);
        descriptor(&f, 6, DATA_B, SECTOR, WRITE | NEXT, 7);
        descriptor(&f, 7, DATA_A + 10, 1, WRITE, 0);
        uint8_t used_before[sizeof f.used], a_before[sizeof f.data_a];
        uint8_t b_before[sizeof f.data_b], image_before[sizeof f.image];
        uint8_t avail_before[sizeof f.avail];
        memcpy(used_before, f.used, sizeof used_before);
        memcpy(a_before, f.data_a, sizeof a_before);
        memcpy(b_before, f.data_b, sizeof b_before);
        memcpy(image_before, f.image, sizeof image_before);
        memcpy(avail_before, f.avail, sizeof avail_before);
        /* The 16-bit producer delta can wrap to a value larger than the
         * ring. Refuse it before invoking the device, then restore only the
         * advertised producer index and exercise the pending chain below. */
        put(f.avail + 2, 2, SIZE);
        uint8_t malformed_avail[sizeof f.avail];
        memcpy(malformed_avail, f.avail, sizeof malformed_avail);
        assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
        assert(f.queue.completed == UINT16_MAX);
        assert(!memcmp(f.avail, malformed_avail, sizeof malformed_avail));
        assert(!memcmp(f.used, used_before, sizeof used_before));
        assert(!memcmp(f.data_a, a_before, sizeof a_before));
        assert(!memcmp(f.data_b, b_before, sizeof b_before));
        assert(!memcmp(f.image, image_before, sizeof image_before));
        put(f.avail + 2, 2, 1);
        assert(!memcmp(f.avail, avail_before, sizeof avail_before));
        /* Likewise reject unnegotiated available-ring flags across wrap. */
        put(f.avail, 2, suppress | 2u);
        memcpy(malformed_avail, f.avail, sizeof malformed_avail);
        assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
        assert(f.queue.completed == UINT16_MAX);
        assert(!memcmp(f.avail, malformed_avail, sizeof malformed_avail));
        assert(!memcmp(f.used, used_before, sizeof used_before));
        assert(!memcmp(f.data_a, a_before, sizeof a_before));
        assert(!memcmp(f.data_b, b_before, sizeof b_before));
        assert(!memcmp(f.image, image_before, sizeof image_before));
        put(f.avail, 2, suppress);
        assert(!memcmp(f.avail, avail_before, sizeof avail_before));
        /* A bad available head must not consume the following valid entry. */
        const uint16_t bad_heads[] = {SIZE, UINT16_MAX};
        for (size_t i = 0; i < sizeof bad_heads / sizeof bad_heads[0]; ++i) {
            put(f.avail + 4 + 2 * (UINT16_MAX % SIZE), 2, bad_heads[i]);
            memcpy(malformed_avail, f.avail, sizeof malformed_avail);
            uint8_t descriptors_before[sizeof f.descriptors];
            memcpy(descriptors_before, f.descriptors, sizeof descriptors_before);
            assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, descriptors_before, sizeof descriptors_before));
            assert(!memcmp(f.avail, malformed_avail, sizeof malformed_avail));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
        }
        put(f.avail + 4 + 2 * (UINT16_MAX % SIZE), 2, 0);
        assert(!memcmp(f.avail, avail_before, sizeof avail_before));
        /* Refuse malformed chains at the last ring slot without consuming
         * the valid request after wrap. Repair only the affected descriptor. */
        for (unsigned fault = 0; fault < 3; ++fault) {
            if (fault == 0)
                descriptor(&f, 1, HEADER_B, sizeof f.header_b, NEXT, SIZE);
            else if (fault == 1)
                descriptor(&f, 1, HEADER_B, sizeof f.header_b, NEXT, 0);
            else
                descriptor(&f, 1, HEADER_B, sizeof f.header_b, NEXT | 8u, 2);
            uint8_t descriptors_before[sizeof f.descriptors];
            memcpy(descriptors_before, f.descriptors, sizeof descriptors_before);
            assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, descriptors_before, sizeof descriptors_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
            descriptor(&f, 1, HEADER_B, sizeof f.header_b, NEXT, 2);
        }
        /* Exercise separate transport refusals without invoking the device. */
        const struct {
            uint64_t address;
            uint32_t length;
            uint16_t flags;
            SkrVirtioSplitStatus expected;
        } cases[] = {
            {HEADER_B, sizeof f.header_b, NEXT | 4u, SKR_VIRTIO_SPLIT_UNSUPPORTED},
            {HEADER_B, sizeof f.header_b, NEXT | WRITE, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
            {DISK_ALIAS, sizeof f.header_b, NEXT, SKR_VIRTIO_SPLIT_MEMORY_FAULT},
            {DESC, sizeof f.header_b, NEXT, SKR_VIRTIO_SPLIT_MALFORMED},
            {AVAIL, sizeof f.header_b, NEXT, SKR_VIRTIO_SPLIT_MALFORMED}
        };
        for (size_t fault = 0; fault < sizeof cases / sizeof cases[0]; ++fault) {
            descriptor(&f, 1, cases[fault].address, cases[fault].length,
                       cases[fault].flags, 2);
            uint8_t descriptors_before[sizeof f.descriptors];
            memcpy(descriptors_before, f.descriptors, sizeof descriptors_before);
            assert(service(&f) == cases[fault].expected);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, descriptors_before, sizeof descriptors_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
        }
        /* Different guest addresses may still alias the host backing of
         * protected rings. Exercise all three ring kinds across rollover. */
        uint8_t *const backing[] = {f.descriptors, f.avail, f.used};
        const size_t lengths[] = {sizeof f.descriptors, sizeof f.avail, sizeof f.used};
        for (size_t i = 0; i < sizeof backing / sizeof backing[0]; ++i) {
            const uint64_t alias = DISK_ALIAS + UINT64_C(0x1000) * (i + 1);
            assert(skr_machine_map_ram(&f.machine, alias, backing[i],
                                       lengths[i], SKR_MACHINE_READ) == SKR_MACHINE_OK);
            descriptor(&f, 1, alias, sizeof f.header_b, NEXT, 2);
            uint8_t descriptors_before[sizeof f.descriptors];
            memcpy(descriptors_before, f.descriptors, sizeof descriptors_before);
            assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, descriptors_before, sizeof descriptors_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
        }
        descriptor(&f, 1, HEADER_B, sizeof f.header_b, NEXT, 2);
        /* A writable status byte can also alias ring backing at a different
         * guest address. The read must not transfer its payload first. */
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        for (size_t i = 0; i < sizeof backing / sizeof backing[0]; ++i) {
            const uint64_t alias = DISK_ALIAS + UINT64_C(0x1000) * (i + 4);
            assert(skr_machine_map_ram(&f.machine, alias, backing[i],
                                       lengths[i], SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            descriptor(&f, 3, alias + lengths[i] - 1, 1, WRITE, 0);
            uint8_t descriptors_before[sizeof f.descriptors];
            memcpy(descriptors_before, f.descriptors, sizeof descriptors_before);
            assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, descriptors_before, sizeof descriptors_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
        }
        /* Status and payload must never write into the read-only image,
         * even if the guest mapping advertises write permission. A readable
         * fragment after a writable one must also refuse without transfer. */
        assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, f.image,
                                   sizeof f.image, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        for (unsigned fault = 0; fault < 3; ++fault) {
            descriptor(&f, 2, fault == 0 ? DISK_ALIAS : DATA_B,
                       SECTOR, WRITE | NEXT, 3);
            descriptor(&f, 3, fault == 1 ? DISK_ALIAS + SECTOR :
                       fault == 2 ? WRITE_SOURCE : DATA_A + 9,
                       1, fault == 2 ? 0 : WRITE, 0);
            uint8_t desc_before[sizeof f.descriptors];
            uint8_t source_before[sizeof f.write_source];
            memcpy(desc_before, f.descriptors, sizeof desc_before);
            memcpy(source_before, f.write_source, sizeof source_before);
            assert(service(&f) == (fault == 2 ? SKR_VIRTIO_SPLIT_MALFORMED :
                                   SKR_VIRTIO_SPLIT_DEVICE_ERROR));
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, desc_before, sizeof desc_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
            assert(!memcmp(f.write_source, source_before, sizeof source_before));
        }
        /* Reject unmapped, read-only, out-of-bounds and overflowing data
         * spans before the device sees the chain, even at index rollover. */
        const uint64_t bad_data[] = {DISK_ALIAS + UINT64_C(0x9000),
                                    WRITE_SOURCE, DATA_B + sizeof f.data_b - 1,
                                    UINT64_MAX - 1};
        for (size_t i = 0; i < sizeof bad_data / sizeof bad_data[0]; ++i) {
            descriptor(&f, 2, bad_data[i], SECTOR, WRITE | NEXT, 3);
            descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            uint8_t desc_before[sizeof f.descriptors];
            uint8_t source_before[sizeof f.write_source];
            memcpy(desc_before, f.descriptors, sizeof desc_before);
            memcpy(source_before, f.write_source, sizeof source_before);
            assert(service(&f) == SKR_VIRTIO_SPLIT_MEMORY_FAULT);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, desc_before, sizeof desc_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
            assert(!memcmp(f.write_source, source_before, sizeof source_before));
        }
        /* Neither an empty writable span nor a read-only chain supplies
         * a status byte. Refuse without consuming the request after wrap. */
        for (unsigned fault = 0; fault < 2; ++fault) {
            descriptor(&f, 2, fault == 0 ? DATA_B : WRITE_SOURCE,
                       fault == 0 ? 0 : SECTOR, fault == 0 ? WRITE : 0, 0);
            uint8_t desc_before[sizeof f.descriptors];
            uint8_t source_before[sizeof f.write_source];
            memcpy(desc_before, f.descriptors, sizeof desc_before);
            memcpy(source_before, f.write_source, sizeof source_before);
            assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
            assert(f.queue.completed == UINT16_MAX);
            assert(!memcmp(f.descriptors, desc_before, sizeof desc_before));
            assert(!memcmp(f.avail, avail_before, sizeof avail_before));
            assert(!memcmp(f.used, used_before, sizeof used_before));
            assert(!memcmp(f.data_a, a_before, sizeof a_before));
            assert(!memcmp(f.data_b, b_before, sizeof b_before));
            assert(!memcmp(f.image, image_before, sizeof image_before));
            assert(!memcmp(f.write_source, source_before, sizeof source_before));
        }
        descriptor(&f, 2, DATA_B, 256, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_B + 16, 257, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(f.queue.completed == UINT16_MAX);
        assert(!memcmp(f.used, used_before, sizeof used_before));
        assert(!memcmp(f.data_a, a_before, sizeof a_before));
        assert(!memcmp(f.data_b, b_before, sizeof b_before));
        assert(!memcmp(f.image, image_before, sizeof image_before));
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 0 && get(f.used + 2, 2) == 0);
        put(used_before + 2, 2, 0);
        put(used_before + 4 + 8 * (UINT16_MAX % SIZE), 4, 0);
        put(used_before + 8 + 8 * (UINT16_MAX % SIZE), 4, SECTOR + 1);
        memcpy(b_before, image_before + 2 * SECTOR, SECTOR);
        assert(!memcmp(f.used, used_before, sizeof used_before));
        assert(!memcmp(f.data_a, a_before, sizeof a_before));
        assert(!memcmp(f.data_b, b_before, sizeof b_before));
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 1);
        put(used_before + 2, 2, 1);
        put(used_before + 4, 4, 4);
        put(used_before + 8, 4, SECTOR + 1);
        a_before[10] = 0;
        assert(!memcmp(f.used, used_before, sizeof used_before));
        assert(!memcmp(f.data_a, a_before, sizeof a_before));
        assert(!memcmp(f.data_b, b_before, sizeof b_before));
        assert(!memcmp(f.image, image_before, sizeof image_before));
        assert(!memcmp(f.avail, avail_before, sizeof avail_before));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(!memcmp(f.used, used_before, sizeof used_before));
    }
}

/* A completed block-level error is not a transport refusal: it must
 * consume exactly one entry at rollover, preserving the next valid request. */
static void check_completed_errors_across_rollover(void) {
    for (unsigned suppress = 0; suppress <= 1; ++suppress) {
        for (unsigned fault = 0; fault < 22; ++fault) {
            Fixture f;
            setup(&f);
            header(&f, 0, 0);
            descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
            descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            for (unsigned n = 0; n < UINT16_MAX; ++n) {
                put(f.avail + 4 + 2 * (n % SIZE), 2, 0);
                put(f.avail + 2, 2, n + 1);
                assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
                assert(f.queue.completed == n + 1);
            }
            uint8_t next_header[16] = {0};
            put(next_header + 8, 8, 1);
            const uint64_t next_addr = DISK_ALIAS + UINT64_C(0x1000);
            assert(skr_machine_map_ram(&f.machine, next_addr, next_header,
                                       sizeof next_header, SKR_MACHINE_READ) == SKR_MACHINE_OK);
            /* The second request must transfer different data, not merely
             * report completion for the first request's already-written bytes. */
            uint8_t followup_header[16] = {0};
            put(followup_header + 8, 8, 2);
            const uint64_t followup_addr = next_addr + UINT64_C(0x1000);
            assert(skr_machine_map_ram(&f.machine, followup_addr, followup_header,
                                       sizeof followup_header, SKR_MACHINE_READ) == SKR_MACHINE_OK);
            descriptor(&f, 4, followup_addr, sizeof followup_header, NEXT, 5);
            descriptor(&f, 5, DATA_B, SECTOR, WRITE | NEXT, 6);
            descriptor(&f, 6, DATA_A + 10, 1, WRITE, 0);
            put(f.avail, 2, suppress);
            put(f.avail + 4 + 2 * (UINT16_MAX % SIZE), 2, 0);
            put(f.avail + 4, 2, 4);
            put(f.avail + 2, 2, 1);
            /* Invalid reads, unsupported commands, and the exact-fit control
             * all complete with a status byte. */
            if (fault == 0) {
                header(&f, 0, 3);
            } else if (fault == 1) {
                header(&f, 4, 0);
                descriptor(&f, 2, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 2) {
                descriptor(&f, 1, HEADER_B, sizeof f.header_b - 1, NEXT, 2);
                descriptor(&f, 2, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 3) {
                header(&f, 1, 0);
                descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
            } else if (fault == 4) {
                /* A read with only a status byte has no data sectors. */
                descriptor(&f, 2, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 5) {
                /* An otherwise valid read with 511 payload bytes. */
                descriptor(&f, 2, DATA_B, SECTOR - 1, WRITE | NEXT, 3);
            } else if (fault == 6) {
                /* Header plus an unexpected extra readable byte. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, WRITE_SOURCE, 1, NEXT, 2);
            } else if (fault < 9) {
                /* A 64-bit sector must be range-checked before offset
                 * multiplication, including values that wrap to zero. */
                header(&f, 0, fault == 7 ? (UINT64_C(1) << 63) : UINT64_MAX);
            } else if (fault < 11) {
                /* Compare a capacity-crossing transfer against an exact-fit
                 * transfer. Status is the final byte of fragment two. */
                header(&f, 0, fault == 9 ? 2 : 1);
                descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_B, sizeof f.data_b, WRITE, 0);
            } else if (fault < 13) {
                /* Empty header endpoint and trailing writable fragments
                 * must neither map their address nor move the status byte. */
                descriptor(&f, 0, fault == 11 ? UINT64_MAX : next_addr,
                           fault == 11 ? 0 : 16, NEXT, 1);
                descriptor(&f, 1, fault == 11 ? next_addr : UINT64_MAX,
                           fault == 11 ? 16 : 0, NEXT, 2);
                descriptor(&f, 2, DATA_B, SECTOR + 1, WRITE | NEXT, 3);
                descriptor(&f, 3, UINT64_MAX, 0, WRITE, 0);
            } else if (fault == 13) {
                /* A zero-length writable middle fragment must not move the
                 * status or require its unmapped address to be accessible. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B, SECTOR, WRITE | NEXT, 2);
                descriptor(&f, 2, UINT64_MAX, 0, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 14) {
                /* The queue slot is not the descriptor head. Traverse a
                 * nonmonotonic chain crossing the descriptor table boundary. */
                put(f.avail + 4 + 2 * (UINT16_MAX % SIZE), 2, 7);
                descriptor(&f, 7, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B, SECTOR, WRITE | NEXT, 0);
                descriptor(&f, 0, UINT64_MAX, 0, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 15) {
                /* Adjacent writable spans of the same backing are disjoint.
                 * Preserve the independent status byte and next request. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B, 255, WRITE | NEXT, 2);
                descriptor(&f, 2, DATA_B + 255, SECTOR - 255, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 17) {
                /* Adjacent physical spans in reverse address order must
                 * receive the bytes in descriptor-chain order. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B + 257, 255, WRITE | NEXT, 2);
                descriptor(&f, 2, DATA_B, 257, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            } else if (fault >= 20) {
                /* One-byte prefix/suffix of the header at index wrap.
                 * The two spans together form the complete header. */
                const unsigned cut = fault == 20 ? 1 : 15;
                descriptor(&f, 0, next_addr, cut, NEXT, 1);
                descriptor(&f, 1, next_addr + cut, 16 - cut, NEXT, 2);
                descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
            } else if (fault == 19) {
                /* The status byte lies physically between two payload spans,
                 * but logically follows both spans in the descriptor chain. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B, 255, WRITE | NEXT, 2);
                descriptor(&f, 2, DATA_B + 256, SECTOR - 255, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_B + 255, 1, WRITE, 0);
            } else if (fault == 18) {
                /* Descriptor order determines the status byte, even when
                 * its physical address immediately precedes the payload. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B + 1, SECTOR, WRITE | NEXT, 2);
                descriptor(&f, 2, DATA_B, 1, WRITE, 0);
            } else {
                /* A separate one-byte status descriptor immediately follows
                 * the payload in the same backing buffer. */
                descriptor(&f, 0, next_addr, 16, NEXT, 1);
                descriptor(&f, 1, DATA_B, SECTOR, WRITE | NEXT, 2);
                descriptor(&f, 2, DATA_B + SECTOR, 1, WRITE, 0);
            }
            f.data_a[9] = 0x7d;
            uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
            uint8_t image[sizeof f.image], avail[sizeof f.avail], desc[sizeof f.descriptors];
            uint8_t source[sizeof f.write_source];
            memcpy(a, f.data_a, sizeof a);
            memcpy(b, f.data_b, sizeof b);
            memcpy(used, f.used, sizeof used);
            memcpy(image, f.image, sizeof image);
            memcpy(avail, f.avail, sizeof avail);
            memcpy(desc, f.descriptors, sizeof desc);
            memcpy(source, f.write_source, sizeof source);
            assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
            assert(f.queue.completed == 0);
            if (fault == 10) {
                /* Exact-fit counterpart: both remaining sectors are copied
                 * in order, with status in the final byte, at rollover. */
                memcpy(a, image + SECTOR, sizeof a);
                memcpy(b, image + SECTOR + sizeof a, sizeof b - 1);
                b[sizeof b - 1] = 0;
            } else if (fault == 17) {
                memcpy(b + 257, image + SECTOR, 255);
                memcpy(b, image + SECTOR + 255, 257);
                a[9] = 0;
            } else if (fault == 19) {
                memcpy(b, image + SECTOR, 255);
                memcpy(b + 256, image + SECTOR + 255, SECTOR - 255);
                b[255] = 0;
            } else if (fault == 18) {
                memcpy(b + 1, image + SECTOR, SECTOR);
                b[0] = 0;
            } else if (fault >= 11) {
                memcpy(b, image + SECTOR, SECTOR);
                if ((fault >= 13 && fault <= 15) || fault >= 20)
                    a[9] = 0;
                else
                    b[SECTOR] = 0;
            } else if (fault == 9)
                b[sizeof b - 1] = 1;
            else
                a[9] = fault == 1 ? 2 : 1;
            put(used + 2, 2, 0);
            put(used + 4 + 8 * (UINT16_MAX % SIZE), 4, fault == 14 ? 7 : 0);
            put(used + 8 + 8 * (UINT16_MAX % SIZE), 4, fault == 10 ? 2 * SECTOR + 1 :
                fault >= 11 ? SECTOR + 1 : (fault == 0 || fault >= 5) ? 0 : 1);
            assert(!memcmp(a, f.data_a, sizeof a));
            assert(!memcmp(b, f.data_b, sizeof b));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(image, f.image, sizeof image));
            assert(!memcmp(avail, f.avail, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(source, f.write_source, sizeof source));
            /* Poison the second status after the first completion so a
             * missing status write cannot pass because a byte was already 0. */
            f.data_a[10] = 0x7d;
            assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
            assert(f.queue.completed == 1);
            a[10] = 0;
            memcpy(b, image + 2 * SECTOR, SECTOR);
            put(used + 2, 2, 1);
            put(used + 4, 4, 4);
            put(used + 8, 4, SECTOR + 1);
            assert(!memcmp(a, f.data_a, sizeof a));
            assert(!memcmp(b, f.data_b, sizeof b));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(image, f.image, sizeof image));
            assert(!memcmp(avail, f.avail, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(source, f.write_source, sizeof source));
            assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
            assert(f.queue.completed == 1);
            assert(!memcmp(a, f.data_a, sizeof a));
            assert(!memcmp(b, f.data_b, sizeof b));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(image, f.image, sizeof image));
            assert(!memcmp(avail, f.avail, sizeof avail));
            assert(!memcmp(desc, f.descriptors, sizeof desc));
            assert(!memcmp(source, f.write_source, sizeof source));
        }
    }
}

int main(void) {
    check_reads();
    check_invalid_reads();
    check_ring_header_cuts();
    check_ring_recovery_after_alias(0, 0, 0);
    check_ring_recovery_after_alias(1, 0, 0);
    check_ring_recovery_after_alias(SIZE - 1, 0, 0);
    check_ring_recovery_after_alias(SIZE, 0, 0);
    /* Retry after wrap must respect NO_INTERRUPT without changing progress. */
    check_ring_recovery_after_alias(SIZE, 1, 0);
    /* Nonzero head crossing the descriptor-table boundary at ring wrap. */
    check_ring_recovery_after_alias(SIZE, 1, SIZE - 2);
    check_index_rollover_after_refusal();
    check_completed_errors_across_rollover();
    check_command_rejection();
    check_invalid_destinations();
    puts("VirtIO read-only block requests through split ring: PASS");
    return 0;
}
