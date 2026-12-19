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


/* Sparse callback-backed disks must not truncate offsets to 32 bits or
 * overflow the byte address when reading the final representable sector. */
typedef struct SparseRead {
    uint64_t expected;
    uint64_t size;
    unsigned calls;
} SparseRead;

static size_t sparse_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    SparseRead *state = context;
    assert(offset == state->expected && offset <= state->size);
    assert(size <= state->size - offset);
    for (size_t i = 0; i < size; ++i)
        bytes[i] = (uint8_t)((offset + i) ^ ((offset + i) >> 32));
    state->expected += size;
    state->calls++;
    return size;
}

static void check_sparse_capacity_boundary(void) {
    const uint64_t disk_size = UINT64_MAX - UINT64_MAX % SECTOR;
    const uint64_t capacity = disk_size / SECTOR;
    const uint64_t sectors[] = {UINT64_C(0x100000000) / SECTOR, capacity - 1,
                                capacity, UINT64_MAX};
    for (unsigned i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
        Fixture fixture;
        setup(&fixture);
        SparseRead state = {.expected = i < 2 ? sectors[i] * SECTOR : 0,
                            .size = disk_size};
        SkrVirtioBlockIo io = {.context = &state, .read = sparse_read};
        assert(skr_virtio_block_init_io(&fixture.block, io, disk_size));
        assert(skr_virtio_block_capacity(&fixture.block) == capacity);
        assert(skr_virtio_block_features(&fixture.block) == SKR_VIRTIO_BLOCK_F_RO);
        header(&fixture, 0, sectors[i]);
        descriptor(&fixture, 2, DATA_A, sizeof fixture.data_a, WRITE | NEXT, 3);
        descriptor(&fixture, 3, DATA_B, SECTOR + 1 - sizeof fixture.data_a, WRITE, 0);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        assert(get(fixture.used + 2, 2) == 1);
        if (i < 2) {
            uint64_t start = sectors[i] * SECTOR;
            assert(state.calls == 2 && state.expected == start + SECTOR);
            for (unsigned j = 0; j < SECTOR; ++j) {
                uint64_t at = start + j;
                uint8_t actual = j < sizeof fixture.data_a
                    ? fixture.data_a[j] : fixture.data_b[j - sizeof fixture.data_a];
                assert(actual == (uint8_t)(at ^ (at >> 32)));
            }
            assert(fixture.data_b[SECTOR - sizeof fixture.data_a] == 0);
            assert(get(fixture.used + 8, 4) == SECTOR + 1);
        } else {
            assert(state.calls == 0 && state.expected == 0);
            for (unsigned j = 0; j < sizeof fixture.data_a; ++j)
                assert(fixture.data_a[j] == 0x7d);
            for (unsigned j = 0; j < SECTOR - sizeof fixture.data_a; ++j)
                assert(fixture.data_b[j] == 0x7d);
            assert(fixture.data_b[SECTOR - sizeof fixture.data_a] == 1);
            assert(get(fixture.used + 8, 4) == 0);
        }
        for (unsigned j = SECTOR + 1 - sizeof fixture.data_a; j < sizeof fixture.data_b; ++j)
            assert(fixture.data_b[j] == 0x7d);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);
    }
}


typedef struct SparseWrite {
    uint64_t expected;
    unsigned writes;
    unsigned flushes;
} SparseWrite;

static size_t unused_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    (void)context; (void)offset; (void)bytes; (void)size;
    assert(!"unexpected read");
    return 0;
}

static size_t sparse_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    SparseWrite *state = context;
    assert(offset == state->expected && size == SECTOR);
    for (size_t i = 0; i < size; ++i) assert(bytes[i] == 0xfe);
    state->writes++;
    return size;
}

static int sparse_flush(void *context) {
    SparseWrite *state = context;
    state->flushes++;
    return 1;
}

static void check_sparse_write_boundary(void) {
    const uint64_t size = UINT64_MAX - UINT64_MAX % SECTOR;
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {UINT64_C(0x100000000) / SECTOR, capacity - 1,
                                capacity, UINT64_MAX};
    for (unsigned wb = 0; wb < 2; ++wb) {
        for (unsigned i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
            Fixture fixture;
            setup(&fixture);
            SparseWrite state = {.expected = i < 2 ? sectors[i] * SECTOR : 0};
            SkrVirtioBlockIo io = {.context = &state, .read = unused_read,
                                   .write = sparse_write, .flush = sparse_flush};
            assert(skr_virtio_block_init_io(&fixture.block, io, size));
            assert(skr_virtio_block_capacity(&fixture.block) == capacity);
            header(&fixture, 1, sectors[i]);
            descriptor(&fixture, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
            descriptor(&fixture, 3, DATA_B, 1, WRITE, 0);
            int irq = 0;
            assert(skr_virtio_split_service(&fixture.queue,
                   wb ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                   &fixture.block, &irq) == SKR_VIRTIO_SPLIT_OK);
            assert(irq && get(fixture.used + 2, 2) == 1 && get(fixture.used + 8, 4) == 1);
            assert(state.writes == (i < 2 ? 1u : 0u));
            assert(state.flushes == (i < 2 && !wb ? 1u : 0u));
            assert(fixture.data_b[0] == (i < 2 ? 0 : 1));
            for (size_t j = 1; j < sizeof fixture.data_b; ++j) assert(fixture.data_b[j] == 0x7d);
            for (size_t j = 0; j < sizeof fixture.write_source; ++j) assert(fixture.write_source[j] == 0xfe);
            assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);
        }
    }
}

/* A valid starting sector does not authorize a multi-sector transfer
 * crossing the final sector; refusal must precede any backing I/O. */
static void check_sparse_crossing_capacity(void) {
    const uint64_t size = UINT64_MAX - UINT64_MAX % SECTOR;
    const uint64_t capacity = size / SECTOR;
    Fixture fixture;
    setup(&fixture);
    SparseRead state = {.expected = (capacity - 1) * SECTOR, .size = size};
    SkrVirtioBlockIo io = {.context = &state, .read = sparse_read};
    assert(skr_virtio_block_init_io(&fixture.block, io, size));
    header(&fixture, 0, capacity - 1);
    descriptor(&fixture, 2, DATA_A, sizeof fixture.data_a, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DATA_B, 2 * SECTOR + 1 - sizeof fixture.data_a, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 0 && state.expected == (capacity - 1) * SECTOR);
    assert(get(fixture.used + 2, 2) == 1);
    for (size_t i = 0; i < sizeof fixture.data_a; ++i) assert(fixture.data_a[i] == 0x7d);
    for (size_t i = 0; i + 1 < sizeof fixture.data_b; ++i) assert(fixture.data_b[i] == 0x7d);
    assert(fixture.data_b[sizeof fixture.data_b - 1] == 1);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);

    /* Retry the same starting sector with a legal length on the same queue. */
    descriptor(&fixture, 3, DATA_B, SECTOR + 1 - sizeof fixture.data_a, WRITE, 0);
    put(fixture.avail + 4 + 2, 2, 0);
    put(fixture.avail + 2, 2, 2);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(state.calls == 2 && state.expected == size);
    assert(get(fixture.used + 2, 2) == 2 && get(fixture.used + 16, 4) == SECTOR + 1);
    assert(fixture.data_b[SECTOR - sizeof fixture.data_a] == 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);
}

/* Reject a two-sector OUT crossing capacity before any write or flush,
 * then accept the legal final sector on the same queue in both cache modes. */
static void check_sparse_write_crossing_capacity(void) {
    const uint64_t size = UINT64_MAX - UINT64_MAX % SECTOR;
    const uint64_t capacity = size / SECTOR;
    for (unsigned wb = 0; wb < 2; ++wb) {
        Fixture fixture;
        setup(&fixture);
        uint8_t payload[2 * SECTOR];
        memset(payload, 0xfe, sizeof payload);
        assert(skr_machine_map_ram(&fixture.machine, DISK_ALIAS, payload,
                                   sizeof payload, SKR_MACHINE_READ) == SKR_MACHINE_OK);
        SparseWrite state = {.expected = (capacity - 1) * SECTOR};
        SkrVirtioBlockIo io = {.context = &state, .read = unused_read,
                               .write = sparse_write, .flush = sparse_flush};
        assert(skr_virtio_block_init_io(&fixture.block, io, size));
        header(&fixture, 1, capacity - 1);
        descriptor(&fixture, 2, DISK_ALIAS, sizeof payload, NEXT, 3);
        descriptor(&fixture, 3, DATA_B, 1, WRITE, 0);
        int irq = 0;
        assert(skr_virtio_split_service(&fixture.queue,
               wb ? skr_virtio_block_request_writeback : skr_virtio_block_request,
               &fixture.block, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(irq && get(fixture.used + 2, 2) == 1 && get(fixture.used + 8, 4) == 1);
        assert(state.writes == 0 && state.flushes == 0 && fixture.data_b[0] == 1);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);
        descriptor(&fixture, 2, DISK_ALIAS, SECTOR, NEXT, 3);
        put(fixture.avail + 4 + 2, 2, 0);
        put(fixture.avail + 2, 2, 2);
        assert(skr_virtio_split_service(&fixture.queue,
               wb ? skr_virtio_block_request_writeback : skr_virtio_block_request,
               &fixture.block, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(irq && get(fixture.used + 2, 2) == 2 && get(fixture.used + 16, 4) == 1);
        assert(state.writes == 1 && state.flushes == !wb && fixture.data_b[0] == 0);
        for (size_t i = 0; i < sizeof payload; ++i) assert(payload[i] == 0xfe);
        for (size_t i = 1; i < sizeof fixture.data_b; ++i) assert(fixture.data_b[i] == 0x7d);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);
    }
}

/* FLUSH accepts no payload and a zero sector only in writeback mode.
 * Malformed requests must never reach the backing adapter. A valid request
 * on the same queue must still complete after all refusals. */
static void check_explicit_flush_shape(void) {
    for (unsigned wb = 0; wb < 2; ++wb) {
        Fixture fixture;
        setup(&fixture);
        SparseWrite state = {0};
        SkrVirtioBlockIo io = {.context = &state, .read = unused_read,
                               .write = sparse_write, .flush = sparse_flush};
        assert(skr_virtio_block_init_io(&fixture.block, io, sizeof fixture.image));
        for (unsigned i = 0; i < 4; ++i) {
            header(&fixture, 4, i == 0 ? UINT64_MAX : 0);
            if (i == 1) {
                descriptor(&fixture, 2, WRITE_SOURCE, 1, NEXT, 3);
                descriptor(&fixture, 3, DATA_B, 1, WRITE, 0);
            } else {
                descriptor(&fixture, 2, DATA_B, i == 2 ? 2 : 1, WRITE, 0);
            }
            memset(fixture.data_b, 0x7d, sizeof fixture.data_b);
            put(fixture.avail + 4 + 2 * i, 2, 0);
            put(fixture.avail + 2, 2, i + 1);
            int irq = 0;
            assert(skr_virtio_split_service(&fixture.queue,
                   wb ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                   &fixture.block, &irq) == SKR_VIRTIO_SPLIT_OK);
            const unsigned status = !wb ? 2 : i == 3 ? 0 : 1;
            const size_t status_pos = i == 2 ? 1 : 0;
            assert(irq && get(fixture.used + 2, 2) == i + 1);
            assert(get(fixture.used + 8 + 8 * i, 4) == (i == 2 ? 0 : 1));
            assert(state.writes == 0 && state.flushes == (wb && i == 3 ? 1u : 0u));
            for (size_t j = 0; j < sizeof fixture.data_b; ++j)
                assert(fixture.data_b[j] == (j == status_pos ? status : 0x7d));
            for (size_t j = 0; j < sizeof fixture.write_source; ++j)
                assert(fixture.write_source[j] == 0xfe);
            assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY);
        }
    }
}

int main(void) {
    check_explicit_flush_shape();
    check_sparse_write_crossing_capacity();
    check_sparse_crossing_capacity();
    check_sparse_write_boundary();
    check_sparse_capacity_boundary();
    check_reads();
    check_invalid_reads();
    check_command_rejection();
    check_invalid_destinations();
    puts("VirtIO read-only block requests through split ring: PASS");
    return 0;
}
