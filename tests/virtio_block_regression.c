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
    assert(interrupt == (result == SKR_VIRTIO_SPLIT_OK));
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

/* A rejected read beyond capacity must not poison the next valid request. */
static void check_last_sector_after_range_error(void) {
    const uint64_t invalid[] = {3, UINT64_MAX};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        Fixture f;
        setup(&f);
        uint8_t image_before[sizeof f.image];
        memcpy(image_before, f.image, sizeof image_before);
        header(&f, 0, invalid[i]);
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(get(f.used + 2, 2) == 1 && get(f.used + 8, 4) == 0);
        for (size_t j = 0; j < sizeof f.data_b; ++j) assert(f.data_b[j] == 0x7d);
        assert(f.data_a[9] == 1);
        put(f.avail + 6, 2, 0);
        put(f.avail + 2, 2, 2);
        header(&f, 0, 2);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(get(f.used + 2, 2) == 2 && get(f.used + 16, 4) == SECTOR + 1);
        assert(!memcmp(f.data_b, f.image + 2 * SECTOR, SECTOR));
        for (size_t j = SECTOR; j < sizeof f.data_b; ++j) assert(f.data_b[j] == 0x7d);
        for (size_t j = 0; j < sizeof f.data_a; ++j)
            assert(f.data_a[j] == (j == 9 ? 0 : 0x7d));
        assert(!memcmp(f.image, image_before, sizeof image_before));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(get(f.used + 2, 2) == 2);
    }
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
    uint8_t old[8];
    memcpy(old, fixture.used + 4, sizeof old);
    put(fixture.avail + 6, 2, 0);
    put(fixture.avail + 2, 2, 2);
    header(&fixture, 0, 2);
    descriptor(&fixture, 1, HEADER_B, sizeof fixture.header_b, NEXT, 2);
    descriptor(&fixture, 2, DATA_B + 1, SECTOR, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DATA_A + 9, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(fixture.queue.completed == 2 && get(fixture.used + 2, 2) == 2);
    assert(!memcmp(old, fixture.used + 4, sizeof old));
    assert(get(fixture.used + 16, 4) == SECTOR + 1);
    assert(fixture.data_b[0] == 1 && fixture.data_a[9] == 0);
    assert(!memcmp(fixture.data_b + 1, fixture.image + 2 * SECTOR, SECTOR));
    assert(get(fixture.used + 12, 4) == 0);
    for (size_t i = 1 + SECTOR; i < sizeof fixture.data_b; ++i)
        assert(fixture.data_b[i] == 0x7d);
    for (size_t i = 0; i < sizeof fixture.data_a; ++i)
        if (i != 9) assert(fixture.data_a[i] == 0x7d);
    assert(!memcmp(fixture.image, previous, sizeof previous));
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && fixture.queue.completed == 2);
}

/* Rejected commands must not poison a subsequent read on the same chain. */
static void check_read_after_command_rejection(void) {
    const uint32_t types[] = {1, 4, UINT32_MAX};
    for (size_t i = 0; i < sizeof types / sizeof types[0]; ++i) {
        Fixture f;
        setup(&f);
        uint8_t image_before[sizeof f.image], source_before[sizeof f.write_source];
        memcpy(image_before, f.image, sizeof image_before);
        memcpy(source_before, f.write_source, sizeof source_before);
        header(&f, types[i], 0);
        descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
        descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(get(f.used + 2, 2) == 1 && get(f.used + 8, 4) == 1);
        assert(f.data_a[9] == (types[i] == 1 ? 1 : 2));
        for (size_t j = 0; j < sizeof f.data_b; ++j) assert(f.data_b[j] == 0x7d);
        for (size_t j = 0; j < sizeof f.data_a; ++j)
            if (j != 9) assert(f.data_a[j] == 0x7d);
        assert(!memcmp(f.image, image_before, sizeof image_before));
        assert(!memcmp(f.write_source, source_before, sizeof source_before));
        put(f.avail + 6, 2, 0);
        put(f.avail + 2, 2, 2);
        header(&f, 0, 1);
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(get(f.used + 2, 2) == 2 && get(f.used + 12, 4) == 0 &&
               get(f.used + 16, 4) == SECTOR + 1);
        assert(!memcmp(f.data_b, f.image + SECTOR, SECTOR));
        for (size_t j = SECTOR; j < sizeof f.data_b; ++j) assert(f.data_b[j] == 0x7d);
        for (size_t j = 0; j < sizeof f.data_a; ++j)
            assert(f.data_a[j] == (j == 9 ? 0 : 0x7d));
        assert(!memcmp(f.image, image_before, sizeof image_before));
        assert(!memcmp(f.write_source, source_before, sizeof source_before));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(get(f.used + 2, 2) == 2);
    }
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

/* Device-level refusals leave the same available request pending for repair. */
static void check_repair_after_destination_failure(void) {
    for (unsigned alias = 0; alias < 2; ++alias) {
        Fixture f;
        setup(&f);
        header(&f, 0, 1);
        uint8_t before[sizeof f.image];
        memcpy(before, f.image, sizeof before);
        if (alias) {
            assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, f.image,
                                       sizeof f.image, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            descriptor(&f, 2, DISK_ALIAS, SECTOR + 1, WRITE, 0);
        } else {
            descriptor(&f, 2, DATA_A, 256, WRITE | NEXT, 3);
            descriptor(&f, 3, DATA_A + 16, 257, WRITE, 0);
        }
        assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(f.queue.completed == 0 && get(f.used + 2, 2) == 0);
        for (size_t i = 0; i < sizeof f.used; ++i) assert(f.used[i] == 0);
        for (size_t i = 0; i < sizeof f.data_a; ++i) assert(f.data_a[i] == 0x7d);
        for (size_t i = 0; i < sizeof f.data_b; ++i) assert(f.data_b[i] == 0x7d);
        assert(!memcmp(f.image, before, sizeof before));
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 1 && get(f.used + 2, 2) == 1);
        assert(get(f.used + 4, 4) == 0 && get(f.used + 8, 4) == SECTOR + 1);
        assert(!memcmp(f.data_b, before + SECTOR, SECTOR));
        for (size_t i = SECTOR; i < sizeof f.data_b; ++i) assert(f.data_b[i] == 0x7d);
        for (size_t i = 0; i < sizeof f.data_a; ++i)
            assert(f.data_a[i] == (i == 9 ? 0 : 0x7d));
        assert(!memcmp(f.image, before, sizeof before));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(f.queue.completed == 1);
    }
}

/* A refusal after a completed request must not reset or overwrite ring progress. */
static void check_repair_preserves_prior_completion(void) {
    Fixture f;
    setup(&f);
    header(&f, 0, 0);
    descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    uint8_t used_before[sizeof f.used], a_before[sizeof f.data_a], b_before[sizeof f.data_b];
    memcpy(used_before, f.used, sizeof used_before);
    memcpy(a_before, f.data_a, sizeof a_before);
    memcpy(b_before, f.data_b, sizeof b_before);
    put(f.avail + 6, 2, 0);
    put(f.avail + 2, 2, 2);
    header(&f, 0, 2);
    descriptor(&f, 2, DATA_A, 256, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 16, 257, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(f.queue.completed == 1 && !memcmp(f.used, used_before, sizeof used_before));
    assert(!memcmp(f.data_a, a_before, sizeof a_before));
    assert(!memcmp(f.data_b, b_before, sizeof b_before));
    descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 10, 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 2 && get(f.used + 2, 2) == 2);
    assert(!memcmp(f.used + 4, used_before + 4, 8));
    assert(get(f.used + 12, 4) == 0 && get(f.used + 16, 4) == SECTOR + 1);
    assert(!memcmp(f.data_b, f.image + 2 * SECTOR, SECTOR));
    assert(f.data_a[9] == 0 && f.data_a[10] == 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 2);
}

/* Repair an invalid descriptor order without losing the preceding completion. */
static void check_repair_after_readable_tail(void) {
    Fixture f;
    setup(&f);
    header(&f, 0, 0);
    descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    put(f.avail + 6, 2, 0);
    put(f.avail + 2, 2, 2);
    header(&f, 0, 2);
    descriptor(&f, 3, WRITE_SOURCE, 1, 0, 0);
    uint8_t used[sizeof f.used], a[sizeof f.data_a], b[sizeof f.data_b], disk[sizeof f.image];
    memcpy(used, f.used, sizeof used);
    memcpy(a, f.data_a, sizeof a);
    memcpy(b, f.data_b, sizeof b);
    memcpy(disk, f.image, sizeof disk);
    for (unsigned retry = 0; retry < 2; ++retry) {
        assert(service(&f) == SKR_VIRTIO_SPLIT_MALFORMED);
        assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
        assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
        assert(!memcmp(disk, f.image, sizeof disk));
    }
    descriptor(&f, 3, DATA_A + 10, 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 2 && get(f.used + 2, 2) == 2);
    assert(!memcmp(f.used + 4, used + 4, 8));
    assert(get(f.used + 12, 4) == 0 && get(f.used + 16, 4) == SECTOR + 1);
    assert(!memcmp(f.data_b, disk + 2 * SECTOR, SECTOR));
    assert(!memcmp(f.data_b + SECTOR, b + SECTOR, sizeof b - SECTOR));
    for (size_t i = 0; i < sizeof a; ++i)
        assert(f.data_a[i] == (i == 10 ? 0 : a[i]));
    assert(!memcmp(disk, f.image, sizeof disk));
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 2);
}

/* A late unmapped status byte or descriptor cycle must not consume a request. */
static void check_repair_after_late_chain_failure(void) {
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        Fixture f;
        setup(&f);
        header(&f, 0, 1);
        descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        uint8_t used[sizeof f.used], a[sizeof f.data_a], b[sizeof f.data_b], disk[sizeof f.image];
        memcpy(used, f.used, sizeof used);
        memcpy(a, f.data_a, sizeof a);
        memcpy(b, f.data_b, sizeof b);
        memcpy(disk, f.image, sizeof disk);
        put(f.avail + 6, 2, 0);
        put(f.avail + 2, 2, 2);
        header(&f, 0, 2);
        if (cycle)
            descriptor(&f, 3, DATA_A + 10, 1, WRITE | NEXT, 2);
        else
            descriptor(&f, 3, DATA_A + sizeof f.data_a, 1, WRITE, 0);
        for (unsigned retry = 0; retry < 2; ++retry) {
            assert(service(&f) == (cycle ? SKR_VIRTIO_SPLIT_MALFORMED : SKR_VIRTIO_SPLIT_MEMORY_FAULT));
            assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
            assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
            assert(!memcmp(disk, f.image, sizeof disk));
        }
        descriptor(&f, 3, DATA_A + 10, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 2 && get(f.used + 2, 2) == 2);
        assert(!memcmp(f.used + 4, used + 4, 8));
        assert(get(f.used + 12, 4) == 0 && get(f.used + 16, 4) == SECTOR + 1);
        assert(!memcmp(f.data_b, disk + 2 * SECTOR, SECTOR));
        assert(!memcmp(f.data_b + SECTOR, b + SECTOR, sizeof b - SECTOR));
        for (size_t i = 0; i < sizeof a; ++i)
            assert(f.data_a[i] == (i == 10 ? 0 : a[i]));
        assert(!memcmp(disk, f.image, sizeof disk));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 2);
    }
}

/* Empty writable spans must not become data or status destinations. */
static void check_empty_writable_spans(void) {
    Fixture f;
    setup(&f);
    header(&f, 0, 2);
    descriptor(&f, 2, UINT64_MAX, 0, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_B, SECTOR, WRITE | NEXT, 4);
    descriptor(&f, 4, UINT64_MAX, 0, WRITE | NEXT, 5);
    descriptor(&f, 5, DATA_A + 10, 1, WRITE | NEXT, 6);
    descriptor(&f, 6, UINT64_MAX, 0, WRITE, 0);
    uint8_t disk[sizeof f.image], a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
    memcpy(disk, f.image, sizeof disk);
    memcpy(a, f.data_a, sizeof a);
    memcpy(b, f.data_b, sizeof b);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 1 && get(f.used + 2, 2) == 1);
    assert(get(f.used + 4, 4) == 0 && get(f.used + 8, 4) == SECTOR + 1);
    assert(!memcmp(f.data_b, disk + 2 * SECTOR, SECTOR));
    assert(!memcmp(f.data_b + SECTOR, b + SECTOR, sizeof b - SECTOR));
    for (size_t i = 0; i < sizeof a; ++i)
        assert(f.data_a[i] == (i == 10 ? 0 : a[i]));
    assert(!memcmp(disk, f.image, sizeof disk));
    memcpy(a, f.data_a, sizeof a);
    memcpy(b, f.data_b, sizeof b);
    memcpy(used, f.used, sizeof used);
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 1);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
    assert(!memcmp(disk, f.image, sizeof disk));
}

/* An all-empty writable tail supplies no status byte. Repair it in place. */
static void check_repair_after_empty_status(void) {
    Fixture f;
    setup(&f);
    header(&f, 0, 1);
    descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    uint8_t used[sizeof f.used], a[sizeof f.data_a], b[sizeof f.data_b], disk[sizeof f.image];
    memcpy(used, f.used, sizeof used);
    memcpy(a, f.data_a, sizeof a);
    memcpy(b, f.data_b, sizeof b);
    memcpy(disk, f.image, sizeof disk);
    put(f.avail + 6, 2, 0);
    put(f.avail + 2, 2, 2);
    header(&f, 0, 2);
    descriptor(&f, 2, UINT64_MAX, 0, WRITE | NEXT, 3);
    descriptor(&f, 3, UINT64_MAX, 0, WRITE, 0);
    for (unsigned retry = 0; retry < 2; ++retry) {
        assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
        assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
        assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
        assert(!memcmp(disk, f.image, sizeof disk));
    }
    descriptor(&f, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 10, 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 2 && get(f.used + 2, 2) == 2);
    assert(!memcmp(f.used + 4, used + 4, 8));
    assert(get(f.used + 12, 4) == 0 && get(f.used + 16, 4) == SECTOR + 1);
    assert(!memcmp(f.data_b, disk + 2 * SECTOR, SECTOR));
    assert(!memcmp(f.data_b + SECTOR, b + SECTOR, sizeof b - SECTOR));
    for (size_t i = 0; i < sizeof a; ++i)
        assert(f.data_a[i] == (i == 10 ? 0 : a[i]));
    assert(!memcmp(disk, f.image, sizeof disk));
    memcpy(used, f.used, sizeof used);
    memcpy(a, f.data_a, sizeof a);
    memcpy(b, f.data_b, sizeof b);
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 2);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
    assert(!memcmp(disk, f.image, sizeof disk));
}

/* Two already-available heads: an IOERR completion must not consume the next head. */
static void check_batch_error_then_read(void) {
    Fixture f;
    setup(&f);
    uint8_t disk[sizeof f.image];
    memcpy(disk, f.image, sizeof disk);
    header(&f, 0, 3);
    descriptor(&f, 2, DATA_A, 1, WRITE, 0);
    memset(f.write_source, 0, 16);
    put(f.write_source + 8, 8, 2);
    descriptor(&f, 4, WRITE_SOURCE, 16, NEXT, 5);
    descriptor(&f, 5, DATA_B, SECTOR, WRITE | NEXT, 6);
    descriptor(&f, 6, DATA_A + 9, 1, WRITE, 0);
    put(f.avail + 6, 2, 4);
    put(f.avail + 2, 2, 2);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 1 && f.data_a[0] == 1);
    assert(get(f.used + 4, 4) == 0 && get(f.used + 8, 4) == 1);
    for (size_t i = 0; i < sizeof f.data_b; ++i) assert(f.data_b[i] == 0x7d);
    assert(f.data_a[9] == 0x7d);
    uint8_t first[8]; memcpy(first, f.used + 4, sizeof first);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 2 && get(f.used + 2, 2) == 2);
    assert(!memcmp(first, f.used + 4, sizeof first));
    assert(get(f.used + 12, 4) == 4 && get(f.used + 16, 4) == SECTOR + 1);
    assert(!memcmp(f.data_b, disk + 2 * SECTOR, SECTOR));
    for (size_t i = SECTOR; i < sizeof f.data_b; ++i) assert(f.data_b[i] == 0x7d);
    for (size_t i = 0; i < sizeof f.data_a; ++i)
        assert(f.data_a[i] == (i == 0 ? 1 : i == 9 ? 0 : 0x7d));
    assert(!memcmp(disk, f.image, sizeof disk));
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 2);
}

static void check_wrapped_batch_error_then_read(uint32_t type, uint8_t expected_status) {
    Fixture f;
    setup(&f);
    uint8_t disk[sizeof f.image];
    memcpy(disk, f.image, sizeof disk);
    /* Seed a consistent drained ring immediately before 16-bit wrap. */
    f.queue.completed = UINT16_MAX;
    put(f.used + 2, 2, UINT16_MAX);
    put(f.avail + 4 + 2 * (SIZE - 1), 2, 0);
    header(&f, type, 3);
    descriptor(&f, 2, DATA_A, 1, WRITE, 0);
    memset(f.write_source, 0, 16);
    put(f.write_source + 8, 8, 2);
    descriptor(&f, 4, WRITE_SOURCE, 16, NEXT, 5);
    descriptor(&f, 5, DATA_B, SECTOR, WRITE | NEXT, 6);
    descriptor(&f, 6, DATA_A + 9, 1, WRITE, 0);
    put(f.avail + 4, 2, 4);
    put(f.avail + 2, 2, 1);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 0 && get(f.used + 2, 2) == 0 && f.data_a[0] == expected_status);
    assert(get(f.used + 4 + 8 * (SIZE - 1), 4) == 0 && get(f.used + 8 + 8 * (SIZE - 1), 4) == 1);
    for (size_t i = 0; i < sizeof f.data_b; ++i) assert(f.data_b[i] == 0x7d);
    assert(f.data_a[9] == 0x7d);
    uint8_t first[8]; memcpy(first, f.used + 4 + 8 * (SIZE - 1), sizeof first);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 1 && get(f.used + 2, 2) == 1);
    assert(!memcmp(first, f.used + 4 + 8 * (SIZE - 1), sizeof first));
    assert(get(f.used + 4, 4) == 4 && get(f.used + 8, 4) == SECTOR + 1);
    assert(!memcmp(f.data_b, disk + 2 * SECTOR, SECTOR));
    for (size_t i = SECTOR; i < sizeof f.data_b; ++i) assert(f.data_b[i] == 0x7d);
    for (size_t i = 0; i < sizeof f.data_a; ++i)
        assert(f.data_a[i] == (i == 0 ? expected_status : i == 9 ? 0 : 0x7d));
    assert(!memcmp(disk, f.image, sizeof disk));
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 1);
}

/* Recover a range error with a fragmented read, empty span and separate status. */
static void check_fragmented_read_after_range_error(void) {
    const uint64_t invalid[] = {3, UINT64_MAX};
    for (size_t n = 0; n < sizeof invalid / sizeof invalid[0]; ++n) {
        Fixture f;
        setup(&f);
        uint8_t disk[sizeof f.image], original_a[sizeof f.data_a], original_b[sizeof f.data_b];
        memcpy(disk, f.image, sizeof disk);
        memcpy(original_a, f.data_a, sizeof original_a);
        memcpy(original_b, f.data_b, sizeof original_b);
        header(&f, 0, invalid[n]);
        descriptor(&f, 2, DATA_A + 1, 127, WRITE | NEXT, 3);
        descriptor(&f, 3, UINT64_MAX, 0, WRITE | NEXT, 4);
        descriptor(&f, 4, DATA_B + 3, SECTOR - 127, WRITE | NEXT, 5);
        descriptor(&f, 5, DATA_A + 200, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 1 && get(f.used + 2, 2) == 1);
        assert(get(f.used + 4, 4) == 0 && get(f.used + 8, 4) == 0);
        for (size_t i = 0; i < sizeof f.data_a; ++i)
            assert(f.data_a[i] == (i == 200 ? 1 : original_a[i]));
        assert(!memcmp(f.data_b, original_b, sizeof original_b));
        assert(!memcmp(f.image, disk, sizeof disk));
        uint8_t previous[8];
        memcpy(previous, f.used + 4, sizeof previous);
        put(f.avail + 6, 2, 0);
        put(f.avail + 2, 2, 2);
        header(&f, 0, 2);
        descriptor(&f, 5, DATA_A + 201, 1, WRITE, 0);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 2 && get(f.used + 2, 2) == 2);
        assert(!memcmp(f.used + 4, previous, sizeof previous));
        assert(get(f.used + 12, 4) == 0 && get(f.used + 16, 4) == SECTOR + 1);
        for (size_t i = 0; i < sizeof f.data_a; ++i) {
            uint8_t expected = original_a[i];
            if (i >= 1 && i < 128) expected = disk[2 * SECTOR + i - 1];
            if (i == 200) expected = 1;
            if (i == 201) expected = 0;
            assert(f.data_a[i] == expected);
        }
        for (size_t i = 0; i < sizeof f.data_b; ++i) {
            const uint8_t expected = i >= 3 && i < 3 + SECTOR - 127
                ? disk[2 * SECTOR + 127 + i - 3] : original_b[i];
            assert(f.data_b[i] == expected);
        }
        uint8_t used[sizeof f.used], a[sizeof f.data_a], b[sizeof f.data_b];
        memcpy(used, f.used, sizeof used);
        memcpy(a, f.data_a, sizeof a);
        memcpy(b, f.data_b, sizeof b);
        for (unsigned poll = 0; poll < 2; ++poll) {
            assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && f.queue.completed == 2);
            assert(!memcmp(f.used, used, sizeof used));
            assert(!memcmp(f.data_a, a, sizeof a) && !memcmp(f.data_b, b, sizeof b));
            assert(!memcmp(f.image, disk, sizeof disk));
        }
    }
}

int main(void) {
    check_fragmented_read_after_range_error();
    check_batch_error_then_read();
    check_wrapped_batch_error_then_read(0, 1); /* out of range */
    check_wrapped_batch_error_then_read(4, 2); /* unsupported request */
    check_repair_after_empty_status();
    check_reads();
    check_empty_writable_spans();
    check_invalid_reads();
    check_last_sector_after_range_error();
    check_command_rejection();
    check_read_after_command_rejection();
    check_invalid_destinations();
    check_repair_after_destination_failure();
    check_repair_preserves_prior_completion();
    check_repair_after_readable_tail();
    check_repair_after_late_chain_failure();
    puts("VirtIO read-only block requests through split ring: PASS");
    return 0;
}
