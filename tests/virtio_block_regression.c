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

typedef struct ShortRead {
    Fixture *fixture;
    unsigned calls;
    unsigned fail_at;
    uint64_t offsets[4];
    size_t lengths[4];
} ShortRead;

static size_t short_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    ShortRead *io = context;
    assert(io->calls < 4 && offset <= sizeof io->fixture->image &&
           size <= sizeof io->fixture->image - offset);
    io->offsets[io->calls] = offset;
    io->lengths[io->calls] = size;
    ++io->calls;
    size_t initialized = io->calls == io->fail_at ? 17 : size;
    assert(initialized <= size);
    memcpy(bytes, io->fixture->image + offset, initialized);
    return initialized;
}

/* A short backend result exposes only the contiguous initialized prefix.
 * The rest of the scatter buffer stays untouched apart from status. */
static void check_short_scatter_read(void) {
    for (unsigned fail_at = 1; fail_at <= 2; ++fail_at) {
        Fixture fixture;
        setup(&fixture);
        ShortRead io = {.fixture = &fixture, .fail_at = fail_at};
        SkrVirtioBlockIo backend = {.context = &io, .read = short_read};
        assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
        header(&fixture, 0, 1);
        descriptor(&fixture, 2, DATA_A, sizeof fixture.data_a, WRITE | NEXT, 3);
        descriptor(&fixture, 3, DATA_B, sizeof fixture.data_b, WRITE, 0);
        uint8_t disk_before[sizeof fixture.image];
        memcpy(disk_before, fixture.image, sizeof disk_before);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        size_t prefix = fail_at == 1 ? 17 : sizeof fixture.data_a + 17;
        assert(io.calls == fail_at && io.offsets[0] == SECTOR &&
               io.lengths[0] == sizeof fixture.data_a);
        if (fail_at == 2) {
            assert(io.offsets[1] == SECTOR + sizeof fixture.data_a &&
                   io.lengths[1] == sizeof fixture.data_b - 1);
        }
        assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 4, 4) == 0 &&
               get(fixture.used + 8, 4) == prefix);
        for (size_t i = 0; i < sizeof fixture.data_a; ++i)
            assert(fixture.data_a[i] == (i < prefix ? fixture.image[SECTOR + i] : 0x7d));
        for (size_t i = 0; i + 1 < sizeof fixture.data_b; ++i)
            assert(fixture.data_b[i] == (sizeof fixture.data_a + i < prefix ?
                   fixture.image[SECTOR + sizeof fixture.data_a + i] : 0x7d));
        assert(fixture.data_b[sizeof fixture.data_b - 1] == 1);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == fail_at);

        /* The failed request is complete, not retried implicitly. A new
         * request against the same backend succeeds and advances once. */
        put(fixture.avail + 6, 2, 0);
        put(fixture.avail + 2, 2, 2);
        header(&fixture, 0, 0);
        descriptor(&fixture, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
        descriptor(&fixture, 3, DATA_A + 9, 1, WRITE, 0);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        assert(io.calls == fail_at + 1 && io.offsets[fail_at] == 0 &&
               io.lengths[fail_at] == SECTOR);
        assert(!memcmp(fixture.data_b, fixture.image, SECTOR) && fixture.data_a[9] == 0);
        assert(get(fixture.used + 2, 2) == 2 && get(fixture.used + 16, 4) == SECTOR + 1);
        assert(!memcmp(fixture.image, disk_before, sizeof disk_before));
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == fail_at + 1);
    }
}

typedef struct SparseRead {
    uint64_t offset;
    unsigned calls;
} SparseRead;

static size_t sparse_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    SparseRead *io = context;
    assert(size == SECTOR);
    io->offset = offset;
    ++io->calls;
    memset(bytes, 0xa6, size);
    return size;
}

/* Exercise the last sector of the largest representable aligned media
 * without allocating a large disk or truncating a 64-bit backend offset. */
static void check_u64_capacity(void) {
    const uint64_t bytes = UINT64_MAX - UINT64_MAX % SECTOR;
    const uint64_t sectors = bytes / SECTOR;
    const uint64_t invalid[] = {sectors, UINT64_MAX};
    Fixture fixture;
    setup(&fixture);
    SparseRead io = {0};
    SkrVirtioBlockIo backend = {.context = &io, .read = sparse_read};
    assert(skr_virtio_block_init_io(&fixture.block, backend, bytes));
    assert(skr_virtio_block_capacity(&fixture.block) == sectors);
    assert(skr_virtio_block_features(&fixture.block) == SKR_VIRTIO_BLOCK_F_RO);
    assert(!skr_virtio_block_init_io(&fixture.block, backend, UINT64_MAX));
    assert(!skr_virtio_block_init_io(&fixture.block, (SkrVirtioBlockIo){0}, bytes));
    assert(skr_virtio_block_capacity(&fixture.block) == sectors);
    descriptor(&fixture, 2, DATA_B, SECTOR, WRITE | NEXT, 3);
    descriptor(&fixture, 3, DATA_A, 1, WRITE, 0);
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        header(&fixture, 0, invalid[i]);
        put(fixture.avail + 4 + 2 * i, 2, 0);
        put(fixture.avail + 2, 2, i + 1);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        assert(io.calls == 0 && fixture.data_a[0] == 1);
        assert(get(fixture.used + 8 + 8 * i, 4) == 0);
        for (unsigned j = 0; j < SECTOR; ++j) assert(fixture.data_b[j] == 0x7d);
    }
    header(&fixture, 0, sectors - 1);
    put(fixture.avail + 8, 2, 0);
    put(fixture.avail + 2, 2, 3);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(io.calls == 1 && io.offset == bytes - SECTOR);
    assert(fixture.data_a[0] == 0 && get(fixture.used + 24, 4) == SECTOR + 1);
    for (unsigned j = 0; j < SECTOR; ++j) assert(fixture.data_b[j] == 0xa6);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == 1);
}

typedef struct ScatterWrite {
    Fixture *fixture;
    unsigned writes, flushes;
    uint64_t offsets[2];
    size_t lengths[2];
} ScatterWrite;

static size_t scatter_write_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    ScatterWrite *io = context;
    assert(offset <= sizeof io->fixture->image && size <= sizeof io->fixture->image - offset);
    memcpy(bytes, io->fixture->image + offset, size);
    return size;
}

static size_t scatter_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    ScatterWrite *io = context;
    assert(io->writes < 2 && offset <= sizeof io->fixture->image &&
           size <= sizeof io->fixture->image - offset);
    io->offsets[io->writes] = offset;
    io->lengths[io->writes++] = size;
    memcpy(io->fixture->image + offset, bytes, size);
    return size;
}

static int scatter_flush(void *context) {
    ScatterWrite *io = context;
    ++io->flushes;
    return 1;
}

/* Split header and payload at uneven byte boundaries, reject an out-of-range
 * request without touching storage, then write exactly the final sector. */
static void check_scatter_write_boundary(void) {
    Fixture fixture;
    setup(&fixture);
    ScatterWrite io = {.fixture = &fixture};
    SkrVirtioBlockIo backend = {.context = &io, .read = scatter_write_read,
        .write = scatter_write, .flush = scatter_flush};
    assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
    for (size_t i = 0; i < SECTOR; ++i) fixture.write_source[i] = (uint8_t)(i * 29 + 7);
    uint8_t before[sizeof fixture.image];
    memcpy(before, fixture.image, sizeof before);
    descriptor(&fixture, 2, WRITE_SOURCE, 17, NEXT, 3);
    descriptor(&fixture, 3, WRITE_SOURCE + 17, SECTOR - 17, NEXT, 4);
    descriptor(&fixture, 4, DATA_A, 1, WRITE, 0);
    header(&fixture, 1, 3);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(fixture.data_a[0] == 1 && io.writes == 0 && io.flushes == 0);
    assert(!memcmp(before, fixture.image, sizeof before));
    assert(get(fixture.used + 2, 2) == 1 && get(fixture.used + 8, 4) == 1);
    header(&fixture, 1, 2);
    put(fixture.avail + 6, 2, 0);
    put(fixture.avail + 2, 2, 2);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(io.writes == 2 && io.flushes == 1);
    assert(io.offsets[0] == 2 * SECTOR && io.lengths[0] == 17);
    assert(io.offsets[1] == 2 * SECTOR + 17 && io.lengths[1] == SECTOR - 17);
    assert(!memcmp(before, fixture.image, 2 * SECTOR));
    assert(!memcmp(fixture.write_source, fixture.image + 2 * SECTOR, SECTOR));
    assert(fixture.data_a[0] == 0 && get(fixture.used + 2, 2) == 2 &&
           get(fixture.used + 16, 4) == 1);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.writes == 2 && io.flushes == 1);
}

typedef struct ShortWrite {
    Fixture *fixture;
    unsigned calls, fail_at, flushes;
    uint64_t offsets[4];
    size_t lengths[4];
} ShortWrite;

static size_t short_write_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    ShortWrite *io = context;
    assert(offset <= sizeof io->fixture->image && size <= sizeof io->fixture->image - offset);
    memcpy(bytes, io->fixture->image + offset, size);
    return size;
}

static size_t short_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    ShortWrite *io = context;
    assert(io->calls < 4 && offset <= sizeof io->fixture->image &&
           size <= sizeof io->fixture->image - offset);
    io->offsets[io->calls] = offset;
    io->lengths[io->calls++] = size;
    size_t count = io->calls == io->fail_at ? 7 : size;
    assert(count <= size);
    memcpy(io->fixture->image + offset, bytes, count);
    return count;
}

static int short_write_flush(void *context) {
    ShortWrite *io = context;
    ++io->flushes;
    return 1;
}

/* A backend short write may persist a prefix. It must not be reported
 * as success, flushed, or silently replayed by the queue. */
static void check_short_scatter_write(void) {
    for (unsigned fail_at = 1; fail_at <= 2; ++fail_at) {
        Fixture fixture;
        setup(&fixture);
        ShortWrite io = {.fixture = &fixture, .fail_at = fail_at};
        SkrVirtioBlockIo backend = {.context = &io, .read = short_write_read,
            .write = short_write, .flush = short_write_flush};
        assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
        uint8_t before[sizeof fixture.image];
        memcpy(before, fixture.image, sizeof before);
        for (size_t i = 0; i < SECTOR; ++i) fixture.write_source[i] = (uint8_t)(before[SECTOR+i] ^ 0xff);
        header(&fixture, 1, 1);
        descriptor(&fixture, 2, WRITE_SOURCE, 17, NEXT, 3);
        descriptor(&fixture, 3, WRITE_SOURCE + 17, SECTOR - 17, NEXT, 4);
        descriptor(&fixture, 4, DATA_A, 1, WRITE, 0);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        assert(io.calls == fail_at && io.flushes == 0);
        assert(io.offsets[0] == SECTOR && io.lengths[0] == 17);
        if (fail_at == 2) assert(io.offsets[1] == SECTOR+17 && io.lengths[1] == SECTOR-17);
        size_t prefix = fail_at == 1 ? 7 : 24;
        assert(!memcmp(fixture.image, before, SECTOR));
        assert(!memcmp(fixture.image+SECTOR, fixture.write_source, prefix));
        assert(!memcmp(fixture.image+SECTOR+prefix, before+SECTOR+prefix, sizeof before-SECTOR-prefix));
        assert(fixture.data_a[0] == 1 && get(fixture.used+2,2) == 1 && get(fixture.used+8,4) == 1);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == fail_at);
        /* A new guest request can repair the sector explicitly. */
        put(fixture.avail+6,2,0);
        put(fixture.avail+2,2,2);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
        assert(io.calls == fail_at+2 && io.flushes == 1);
        assert(io.offsets[fail_at] == SECTOR && io.lengths[fail_at] == 17);
        assert(io.offsets[fail_at+1] == SECTOR+17 && io.lengths[fail_at+1] == SECTOR-17);
        assert(!memcmp(fixture.image+SECTOR, fixture.write_source, SECTOR));
        assert(!memcmp(fixture.image, before, SECTOR) && !memcmp(fixture.image+2*SECTOR, before+2*SECTOR, SECTOR));
        assert(fixture.data_a[0] == 0 && get(fixture.used+2,2) == 2 && get(fixture.used+16,4) == 1);
        assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == fail_at+2 && io.flushes == 1);
    }
}


typedef struct FlushFault {
    Fixture *fixture;
    unsigned writes, flushes;
    int fail;
} FlushFault;

static size_t flush_fault_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    FlushFault *io = context;
    assert(offset <= sizeof io->fixture->image && size <= sizeof io->fixture->image-offset);
    memcpy(bytes, io->fixture->image+offset, size);
    return size;
}

static size_t flush_fault_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    FlushFault *io = context;
    assert(offset == SECTOR && size == SECTOR);
    ++io->writes;
    memcpy(io->fixture->image+offset, bytes, size);
    return size;
}

static int flush_fault_flush(void *context) {
    FlushFault *io = context;
    ++io->flushes;
    return !io->fail;
}

static void check_flush_failure_recovery(void) {
    Fixture fixture;
    setup(&fixture);
    FlushFault io = {.fixture=&fixture,.fail=1};
    SkrVirtioBlockIo backend = {.context=&io,.read=flush_fault_read,
        .write=flush_fault_write,.flush=flush_fault_flush};
    assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
    uint8_t before[sizeof fixture.image];
    memcpy(before, fixture.image, sizeof before);
    header(&fixture, 1, 1);
    descriptor(&fixture, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
    descriptor(&fixture, 3, DATA_A, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(io.writes == 1 && io.flushes == 1 && fixture.data_a[0] == 1);
    assert(get(fixture.used+2,2) == 1 && get(fixture.used+8,4) == 1);
    assert(!memcmp(fixture.image+SECTOR,fixture.write_source,SECTOR));
    assert(!memcmp(fixture.image,before,SECTOR));
    assert(!memcmp(fixture.image+2*SECTOR,before+2*SECTOR,SECTOR));
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.writes == 1 && io.flushes == 1);

    /* Switch to the writeback request handler: malformed FLUSH must not
     * reach storage, a valid failed FLUSH is completed once, and a new
     * explicit retry may succeed without rewriting the previous sector. */
    descriptor(&fixture, 2, DATA_A, 1, WRITE, 0);
    int irq = 0;
    for (unsigned index=2; index<=4; ++index) {
        header(&fixture, 4, index == 2 ? 1 : 0);
        put(fixture.avail+4+2*(index-1),2,0);
        put(fixture.avail+2,2,index);
        if (index == 4) io.fail=0;
        assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                    &fixture.block,&irq) == SKR_VIRTIO_SPLIT_OK && irq);
        assert(fixture.data_a[0] == (index == 4 ? 0 : 1));
        assert(io.writes == 1 && io.flushes == index-1);
        assert(get(fixture.used+2,2) == index);
        assert(get(fixture.used+8+8*(index-1),4) == 1);
        assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                    &fixture.block,&irq) == SKR_VIRTIO_SPLIT_EMPTY && !irq);
        assert(io.writes == 1 && io.flushes == index-1);
    }
    assert(!memcmp(fixture.image+SECTOR,fixture.write_source,SECTOR));
    assert(!memcmp(fixture.image,before,SECTOR));
    assert(!memcmp(fixture.image+2*SECTOR,before+2*SECTOR,SECTOR));
}

/* Invalid backend configuration must not replace a live writable device.
 * Confirm both its capability bits and the original callbacks by issuing
 * a subsequent guest write through the same queue. */
static void check_invalid_backend_reinit(void) {
    Fixture fixture;
    setup(&fixture);
    FlushFault io = {.fixture=&fixture};
    SkrVirtioBlockIo backend = {.context=&io,.read=flush_fault_read,
        .write=flush_fault_write,.flush=flush_fault_flush};
    assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
    uint8_t before[sizeof fixture.image];
    memcpy(before, fixture.image, sizeof before);
    header(&fixture, 1, 1);
    descriptor(&fixture, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
    descriptor(&fixture, 3, DATA_A, 1, WRITE, 0);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(io.writes == 1 && io.flushes == 1 && fixture.data_a[0] == 0);

    FlushFault rejected = {.fixture=&fixture,.fail=1};
    SkrVirtioBlockIo bad = backend;
    bad.context = &rejected;
    const SkrVirtioBlockIo invalid[] = {
        {.context=&rejected,.write=flush_fault_write,.flush=flush_fault_flush},
        {.context=&rejected,.read=flush_fault_read,.write=flush_fault_write},
        {.context=&rejected,.read=flush_fault_read,.flush=flush_fault_flush}
    };
    for (size_t i=0; i<sizeof invalid/sizeof invalid[0]; ++i)
        assert(!skr_virtio_block_init_io(&fixture.block, invalid[i], sizeof fixture.image));
    assert(!skr_virtio_block_init_io(&fixture.block, bad, 0));
    assert(!skr_virtio_block_init_io(&fixture.block, bad, sizeof fixture.image-1));
    assert(skr_virtio_block_capacity(&fixture.block) == 3);
    assert(skr_virtio_block_features(&fixture.block) == SKR_VIRTIO_BLOCK_F_FLUSH);
    assert(io.writes == 1 && io.flushes == 1 && !rejected.writes && !rejected.flushes);
    assert(!memcmp(fixture.image+SECTOR,fixture.write_source,SECTOR));

    memset(fixture.write_source, 0xa9, SECTOR);
    put(fixture.avail+6,2,0);
    put(fixture.avail+2,2,2);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(io.writes == 2 && io.flushes == 2 && !rejected.writes && !rejected.flushes);
    assert(fixture.data_a[0] == 0 && get(fixture.used+2,2) == 2 &&
           get(fixture.used+16,4) == 1);
    assert(!memcmp(fixture.image+SECTOR,fixture.write_source,SECTOR));
    assert(!memcmp(fixture.image,before,SECTOR));
    assert(!memcmp(fixture.image+2*SECTOR,before+2*SECTOR,SECTOR));
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && io.writes == 2 && io.flushes == 2);
}

/* A rejected attempt to replace a live callback-backed device with an
 * invalid memory image must preserve its backend and writeback policy. */
static void check_invalid_image_reinit(void) {
    Fixture fixture;
    setup(&fixture);
    FlushFault io = {.fixture=&fixture};
    SkrVirtioBlockIo backend = {.context=&io,.read=flush_fault_read,
        .write=flush_fault_write,.flush=flush_fault_flush};
    assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
    assert(!skr_virtio_block_init(&fixture.block, NULL, sizeof fixture.image));
    assert(!skr_virtio_block_init(&fixture.block, fixture.image, 0));
    assert(!skr_virtio_block_init(&fixture.block, fixture.image, sizeof fixture.image-1));
    assert(skr_virtio_block_capacity(&fixture.block) == 3);
    assert(skr_virtio_block_features(&fixture.block) == SKR_VIRTIO_BLOCK_F_FLUSH);
    header(&fixture, 1, 1);
    descriptor(&fixture, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
    descriptor(&fixture, 3, DATA_A, 1, WRITE, 0);
    int irq = 0;
    assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                &fixture.block,&irq) == SKR_VIRTIO_SPLIT_OK && irq);
    assert(io.writes == 1 && io.flushes == 0 && fixture.data_a[0] == 0);
    assert(!memcmp(fixture.image+SECTOR,fixture.write_source,SECTOR));
    header(&fixture, 4, 0);
    descriptor(&fixture, 2, DATA_A, 1, WRITE, 0);
    put(fixture.avail+6,2,0);
    put(fixture.avail+2,2,2);
    assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                &fixture.block,&irq) == SKR_VIRTIO_SPLIT_OK && irq);
    assert(io.writes == 1 && io.flushes == 1 && fixture.data_a[0] == 0);
    assert(get(fixture.used+2,2) == 2 && get(fixture.used+16,4) == 1);
    assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                &fixture.block,&irq) == SKR_VIRTIO_SPLIT_EMPTY && !irq);
    assert(io.writes == 1 && io.flushes == 1);
}

/* A successful replacement with read-only callback media must clear
 * write and flush callbacks while preserving ordinary reads. */
static void check_readonly_backend_replacement(void) {
    Fixture fixture;
    setup(&fixture);
    FlushFault io = {.fixture=&fixture};
    SkrVirtioBlockIo backend = {.context=&io,.read=flush_fault_read,
        .write=flush_fault_write,.flush=flush_fault_flush};
    assert(skr_virtio_block_init_io(&fixture.block, backend, sizeof fixture.image));
    SkrVirtioBlockIo readonly = {.context=&io,.read=flush_fault_read};
    assert(skr_virtio_block_init_io(&fixture.block, readonly, 2*SECTOR));
    assert(skr_virtio_block_capacity(&fixture.block) == 2);
    assert(skr_virtio_block_features(&fixture.block) == SKR_VIRTIO_BLOCK_F_RO);
    uint8_t before[sizeof fixture.image];
    memcpy(before, fixture.image, sizeof before);
    header(&fixture, 1, 1);
    descriptor(&fixture, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
    descriptor(&fixture, 3, DATA_A, 1, WRITE, 0);
    int irq = 0;
    assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                &fixture.block,&irq) == SKR_VIRTIO_SPLIT_OK && irq);
    assert(fixture.data_a[0] == 1 && !io.writes && !io.flushes);
    header(&fixture, 4, 0);
    descriptor(&fixture, 2, DATA_A, 1, WRITE, 0);
    put(fixture.avail+6,2,0);
    put(fixture.avail+2,2,2);
    assert(skr_virtio_split_service(&fixture.queue,skr_virtio_block_request_writeback,
                &fixture.block,&irq) == SKR_VIRTIO_SPLIT_OK && irq);
    assert(fixture.data_a[0] == 2 && !io.writes && !io.flushes);
    header(&fixture, 0, 1);
    descriptor(&fixture, 2, DATA_A, 17, WRITE|NEXT, 3);
    descriptor(&fixture, 3, DATA_B, SECTOR-17+1, WRITE, 0);
    put(fixture.avail+8,2,0);
    put(fixture.avail+2,2,3);
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_OK);
    assert(!memcmp(fixture.data_a,before+SECTOR,17));
    assert(!memcmp(fixture.data_b,before+SECTOR+17,SECTOR-17));
    assert(fixture.data_b[SECTOR-17] == 0);
    assert(get(fixture.used+2,2) == 3 && get(fixture.used+24,4) == SECTOR+1);
    assert(!memcmp(fixture.image,before,sizeof before));
    assert(service(&fixture) == SKR_VIRTIO_SPLIT_EMPTY && !io.writes && !io.flushes);
}

int main(void) {
    check_readonly_backend_replacement();
    check_invalid_image_reinit();
    check_invalid_backend_reinit();
    check_flush_failure_recovery();
    check_short_scatter_write();
    check_scatter_write_boundary();
    check_u64_capacity();
    check_short_scatter_read();
    check_reads();
    check_invalid_reads();
    check_command_rejection();
    check_invalid_destinations();
    puts("VirtIO read-only block requests through split ring: PASS");
    return 0;
}
