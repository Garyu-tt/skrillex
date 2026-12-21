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

/* A late destination alias must not consume the request at rollover.
 * Repair the same offered head, read the final sector, and reuse the queue. */
static void check_alias_repair_at_wrap(void) {
    Fixture f;
    setup(&f);
    f.queue.completed = UINT16_MAX;
    put(f.used + 2, 2, UINT16_MAX);
    put(f.avail + 4 + (SIZE - 1) * 2, 2, 0);
    put(f.avail + 2, 2, 0);
    header(&f, 0, 2);
    descriptor(&f, 2, DATA_A, 256, WRITE | NEXT, 3);
    descriptor(&f, 3, DATA_A + 16, 257, WRITE, 0);
    uint8_t used[sizeof f.used], a[sizeof f.data_a], b[sizeof f.data_b];
    uint8_t image[sizeof f.image];
    memcpy(used, f.used, sizeof used);
    memcpy(a, f.data_a, sizeof a);
    memcpy(b, f.data_b, sizeof b);
    memcpy(image, f.image, sizeof image);
    assert(service(&f) == SKR_VIRTIO_SPLIT_DEVICE_ERROR);
    assert(f.queue.completed == UINT16_MAX);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
    assert(!memcmp(image, f.image, sizeof image));

    descriptor(&f, 3, DATA_B, 257, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(!f.queue.completed);
    put(used + 2, 2, 0);
    put(used + 4 + (SIZE - 1) * 8, 4, 0);
    put(used + 8 + (SIZE - 1) * 8, 4, SECTOR + 1);
    memcpy(a, image + 2 * SECTOR, 256);
    memcpy(b, image + 2 * SECTOR + 256, 256);
    b[256] = 0;
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
    assert(!memcmp(image, f.image, sizeof image));
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);

    put(f.avail + 4, 2, 0);
    put(f.avail + 2, 2, 1);
    header(&f, 0, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(f.queue.completed == 1);
    put(used + 2, 2, 1);
    put(used + 4, 4, 0);
    put(used + 8, 4, SECTOR + 1);
    memcpy(a, image, 256);
    memcpy(b, image + 256, 256);
    assert(!memcmp(used, f.used, sizeof used));
    assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
    assert(!memcmp(image, f.image, sizeof image));
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
}

/* A two-sector request exactly at the media end is valid; one sector
 * beyond the end must not partially copy the valid prefix. */
static void check_multisector_capacity_boundary(void) {
    for (unsigned start = 1; start <= 2; ++start) {
        Fixture f;
        setup(&f);
        uint8_t a[sizeof f.data_a], b[sizeof f.data_b], image[sizeof f.image];
        uint8_t used[sizeof f.used];
        memcpy(a, f.data_a, sizeof a);
        memcpy(b, f.data_b, sizeof b);
        memcpy(image, f.image, sizeof image);
        memcpy(used, f.used, sizeof used);
        header(&f, 0, start);
        descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_B, sizeof f.data_b, WRITE, 0);
        assert(sizeof a + sizeof b == 2 * SECTOR + 1);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(f.queue.completed == 1);
        put(used + 2, 2, 1);
        put(used + 4, 4, 0);
        put(used + 8, 4, start == 1 ? 2 * SECTOR + 1 : 0);
        if (start == 1) {
            memcpy(a, image + SECTOR, sizeof a);
            memcpy(b, image + SECTOR + sizeof a, sizeof b - 1);
        }
        b[sizeof b - 1] = start == 1 ? 0 : 1;
        assert(!memcmp(a, f.data_a, sizeof a));
        assert(!memcmp(b, f.data_b, sizeof b));
        assert(!memcmp(used, f.used, sizeof used));
        assert(!memcmp(image, f.image, sizeof image));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
    }
}

/* A short second backend read must report only the contiguous initialized
 * prefix, not the disjoint status byte or the untouched data suffix. */
typedef struct ShortRead {
    const uint8_t *image;
    unsigned calls;
    uint64_t offsets[2];
    size_t lengths[2];
    size_t responses[2];
} ShortRead;

static size_t short_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    ShortRead *io = context;
    assert(io->calls < 2);
    unsigned call = io->calls++;
    io->offsets[call] = offset;
    io->lengths[call] = size;
    size_t initialized = io->responses[call];
    assert(initialized <= size);
    memcpy(bytes, io->image + offset, initialized);
    return initialized;
}

static void check_short_backend_read(void) {
    const struct {
        size_t first, second;
        unsigned calls;
        uint32_t used_length;
        uint8_t status;
    } cases[] = {
        {0, 0, 1, 0, 1},
        {17, 0, 1, 17, 1},
        {256, 0, 2, 256, 1},
        {256, 17, 2, 273, 1},
        {256, 256, 2, 513, 0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        Fixture f;
        setup(&f);
        ShortRead io = {.image = f.image,
                        .responses = {cases[i].first, cases[i].second}};
        SkrVirtioBlockIo backend = {.context = &io, .read = short_read};
        assert(skr_virtio_block_init_io(&f.block, backend, sizeof f.image));
        header(&f, 0, 1);
        descriptor(&f, 2, DATA_A, 256, WRITE | NEXT, 3);
        descriptor(&f, 3, DATA_B, 257, WRITE, 0);
        uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
        uint8_t image[sizeof f.image];
        memcpy(a, f.data_a, sizeof a);
        memcpy(b, f.data_b, sizeof b);
        memcpy(used, f.used, sizeof used);
        memcpy(image, f.image, sizeof image);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(io.calls == cases[i].calls && io.offsets[0] == SECTOR &&
               io.lengths[0] == 256);
        if (cases[i].calls == 2)
            assert(io.offsets[1] == SECTOR + 256 && io.lengths[1] == 256);
        memcpy(a, image + SECTOR, cases[i].first);
        memcpy(b, image + SECTOR + 256, cases[i].second);
        b[256] = cases[i].status;
        put(used + 2, 2, 1);
        put(used + 4, 4, 0);
        put(used + 8, 4, cases[i].used_length);
        assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
        assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
        assert(!memcmp(image, f.image, sizeof image));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == cases[i].calls);
    }
}

/* A write-through request must flush only after the complete data write.
 * Failed/short writes must not flush; a failed flush must report IOERR. */
typedef struct WriteIo {
    uint8_t *image;
    size_t response;
    int flush_ok;
    unsigned writes, flushes, reads;
} WriteIo;

static size_t write_test_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    WriteIo *io = context;
    (void)offset;
    (void)bytes;
    (void)size;
    ++io->reads;
    return 0;
}

static size_t write_test_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    WriteIo *io = context;
    assert(++io->writes == 1 && io->flushes == 0);
    assert(offset == SECTOR && size == SECTOR && io->response <= size);
    memcpy(io->image + offset, bytes, io->response);
    return io->response;
}

static int write_test_flush(void *context) {
    WriteIo *io = context;
    assert(io->writes == 1 && ++io->flushes == 1);
    return io->flush_ok;
}

static void check_write_through_completion(void) {
    const struct { size_t response; int flush_ok; unsigned flushes; uint8_t status; } cases[] = {
        {0, 1, 0, 1}, {17, 1, 0, 1}, {SECTOR, 0, 1, 1}, {SECTOR, 1, 1, 0}
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        Fixture f;
        setup(&f);
        WriteIo io = {.image = f.image, .response = cases[i].response,
                      .flush_ok = cases[i].flush_ok};
        SkrVirtioBlockIo backend = {.context = &io, .read = write_test_read,
                                    .write = write_test_write, .flush = write_test_flush};
        assert(skr_virtio_block_init_io(&f.block, backend, sizeof f.image));
        assert(skr_virtio_block_features(&f.block) == SKR_VIRTIO_BLOCK_F_FLUSH);
        header(&f, 1, 1);
        descriptor(&f, 2, WRITE_SOURCE, sizeof f.write_source, NEXT, 3);
        descriptor(&f, 3, DATA_B + 19, 1, WRITE, 0);
        uint8_t expected[sizeof f.image], data[sizeof f.data_b], used[sizeof f.used];
        memcpy(expected, f.image, sizeof expected);
        memcpy(data, f.data_b, sizeof data);
        memcpy(used, f.used, sizeof used);
        memcpy(expected + SECTOR, f.write_source, cases[i].response);
        data[19] = cases[i].status;
        put(used + 2, 2, 1);
        put(used + 4, 4, 0);
        put(used + 8, 4, 1);
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(io.writes == 1 && io.flushes == cases[i].flushes && io.reads == 0);
        assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
        assert(!memcmp(expected, f.image, sizeof expected));
        assert(!memcmp(data, f.data_b, sizeof data));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(io.writes == 1 && io.flushes == cases[i].flushes && io.reads == 0);
    }
}

static int explicit_flush(void *context) {
    WriteIo *io = context;
    assert(io->writes == 0 && ++io->flushes == 1);
    return io->flush_ok;
}

static void check_explicit_flush(void) {
    for (unsigned i = 0; i < 5; ++i) {
        Fixture f;
        setup(&f);
        WriteIo io = {.image = f.image, .flush_ok = i != 1};
        SkrVirtioBlockIo backend = {.context = &io, .read = write_test_read};
        if (i != 4) {
            backend.write = write_test_write;
            backend.flush = explicit_flush;
        }
        assert(skr_virtio_block_init_io(&f.block, backend, sizeof f.image));
        header(&f, 4, i == 2 ? 1 : 0);
        descriptor(&f, 2, DATA_B + 19, 1, WRITE, 0);
        uint8_t image[sizeof f.image], data[sizeof f.data_b], used[sizeof f.used];
        memcpy(image, f.image, sizeof image);
        memcpy(data, f.data_b, sizeof data);
        memcpy(used, f.used, sizeof used);
        data[19] = i == 0 ? 0 : i < 3 ? 1 : 2;
        put(used + 2, 2, 1);
        put(used + 8, 4, 1);
        int irq = 0;
        SkrVirtioSplitStatus result = skr_virtio_split_service(
            &f.queue, i == 3 ? skr_virtio_block_request :
            skr_virtio_block_request_writeback, &f.block, &irq);
        assert(result == SKR_VIRTIO_SPLIT_OK && irq == 1);
        assert(io.flushes == (i < 2) && io.writes == 0 && io.reads == 0);
        assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
        assert(!memcmp(image, f.image, sizeof image));
        assert(!memcmp(data, f.data_b, sizeof data));
        assert(skr_virtio_split_service(&f.queue,
            i == 3 ? skr_virtio_block_request :
            skr_virtio_block_request_writeback, &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(irq == 0 && io.flushes == (i < 2) && io.writes == 0 && io.reads == 0);
    }
}

/* Scatter writes in writeback mode must not flush, including on a
 * short second fragment. The backend sees contiguous disk offsets. */
typedef struct ScatterWrite {
    uint8_t *image;
    size_t second;
    unsigned writes, flushes;
} ScatterWrite;

static size_t scatter_write(void *context, uint64_t offset,
                            const uint8_t *bytes, size_t size) {
    ScatterWrite *io = context;
    assert(io->writes < 2 && io->flushes == 0);
    unsigned call = io->writes++;
    assert(offset == SECTOR + (call ? 127 : 0));
    assert(size == (call ? SECTOR - 127 : 127));
    size_t accepted = call ? io->second : size;
    memcpy(io->image + offset, bytes, accepted);
    return accepted;
}

static int scatter_flush(void *context) {
    ScatterWrite *io = context;
    ++io->flushes;
    return 1;
}

static size_t scatter_read(void *context, uint64_t offset,
                           uint8_t *bytes, size_t size) {
    (void)context; (void)offset; (void)bytes; (void)size;
    assert(!"unexpected read during writeback");
    return 0;
}

static void check_writeback_scatter(void) {
    const size_t lengths[] = {0, 19, SECTOR - 127};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
        Fixture f;
        setup(&f);
        for (size_t j = 0; j < sizeof f.write_source; ++j)
            f.write_source[j] = (uint8_t)(j * 37 + j / 127);
        ScatterWrite io = {.image = f.image, .second = lengths[i]};
        SkrVirtioBlockIo backend = {.context = &io, .read = scatter_read,
                                    .write = scatter_write, .flush = scatter_flush};
        assert(skr_virtio_block_init_io(&f.block, backend, sizeof f.image));
        header(&f, 1, 1);
        descriptor(&f, 2, WRITE_SOURCE, 127, NEXT, 3);
        descriptor(&f, 3, WRITE_SOURCE + 127, SECTOR - 127, NEXT, 4);
        descriptor(&f, 4, DATA_B + 19, 1, WRITE, 0);
        uint8_t expected[sizeof f.image], data[sizeof f.data_b], used[sizeof f.used];
        memcpy(expected, f.image, sizeof expected);
        memcpy(data, f.data_b, sizeof data);
        memcpy(used, f.used, sizeof used);
        memcpy(expected + SECTOR, f.write_source, 127 + lengths[i]);
        data[19] = lengths[i] == SECTOR - 127 ? 0 : 1;
        put(used + 2, 2, 1);
        put(used + 8, 4, 1);
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, skr_virtio_block_request_writeback,
                                      &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(irq == 1 && io.writes == 2 && io.flushes == 0 && f.queue.completed == 1);
        assert(!memcmp(expected, f.image, sizeof expected));
        assert(!memcmp(data, f.data_b, sizeof data));
        assert(!memcmp(used, f.used, sizeof used));
        assert(skr_virtio_split_service(&f.queue, skr_virtio_block_request_writeback,
                                      &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(irq == 0 && io.writes == 2 && io.flushes == 0 && f.queue.completed == 1);
    }
}

/* Invalid backend replacement must leave an active block device intact. */
static void check_invalid_backend_replacement(void) {
    Fixture f;
    setup(&f);
    WriteIo io = {.image = f.image};
    SkrVirtioBlockIo valid = {.context = &io, .read = write_test_read,
                               .write = write_test_write, .flush = write_test_flush};
    SkrVirtioBlockIo invalid[] = {
        {.context = &io, .write = write_test_write, .flush = write_test_flush},
        {.context = &io, .read = write_test_read, .write = write_test_write},
        {.context = &io, .read = write_test_read, .flush = write_test_flush}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(!skr_virtio_block_init_io(&f.block, invalid[i], sizeof f.image));
        assert(f.block.image == f.image && f.block.size == sizeof f.image);
        assert(skr_virtio_block_features(&f.block) == SKR_VIRTIO_BLOCK_F_RO);
    }
    assert(!skr_virtio_block_init_io(&f.block, valid, sizeof f.image - 1));
    assert(!skr_virtio_block_init_io(&f.block, valid, 0));
    assert(f.block.image == f.image && f.block.size == sizeof f.image);
    header(&f, 0, 2);
    descriptor(&f, 2, DATA_B, SECTOR + 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(!memcmp(f.data_b, f.image + 2 * SECTOR, SECTOR));
    assert(f.data_b[SECTOR] == 0 && get(f.used + 8, 4) == SECTOR + 1);
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
    assert(io.reads == 0 && io.writes == 0 && io.flushes == 0);
}

static void check_backend_replacement_modes(void) {
    Fixture f;
    setup(&f);
    WriteIo io = {.image = f.image};
    SkrVirtioBlockIo writable = {.context = &io, .read = write_test_read,
                                .write = write_test_write, .flush = write_test_flush};
    assert(skr_virtio_block_init_io(&f.block, writable, sizeof f.image));
    assert(f.block.image == NULL && skr_virtio_block_features(&f.block) ==
           SKR_VIRTIO_BLOCK_F_FLUSH);
    assert(!skr_virtio_block_init(&f.block, f.image, SECTOR - 1));
    assert(!skr_virtio_block_init_io(&f.block, writable, 0));
    assert(f.block.image == NULL && f.block.io.context == &io &&
           f.block.io.read == write_test_read && f.block.io.write == write_test_write &&
           f.block.io.flush == write_test_flush);
    assert(skr_virtio_block_capacity(&f.block) == 3);
    assert(skr_virtio_block_features(&f.block) == SKR_VIRTIO_BLOCK_F_FLUSH);

    assert(skr_virtio_block_init(&f.block, f.image, sizeof f.image));
    assert(f.block.image == f.image && !f.block.io.context && !f.block.io.read &&
           !f.block.io.write && !f.block.io.flush);
    assert(skr_virtio_block_features(&f.block) == SKR_VIRTIO_BLOCK_F_RO);
    header(&f, 0, 2);
    descriptor(&f, 2, DATA_B, SECTOR + 1, WRITE, 0);
    assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
    assert(!memcmp(f.data_b, f.image + 2 * SECTOR, SECTOR));
    assert(f.data_b[SECTOR] == 0 && get(f.used + 8, 4) == SECTOR + 1);
    assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
    assert(!io.reads && !io.writes && !io.flushes);
}

static size_t replacement_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    WriteIo *io = context;
    assert(offset == SECTOR && size == SECTOR);
    ++io->reads;
    memcpy(bytes, io->image + offset, size);
    return size;
}

static void check_callback_readonly_replacement(void) {
    for (unsigned op = 0; op < 3; ++op) {
        Fixture f;
        setup(&f);
        uint8_t new_image[2 * SECTOR];
        memset(new_image, 0x42, sizeof new_image);
        WriteIo old = {.image = f.image}, replacement = {.image = new_image};
        SkrVirtioBlockIo writable = {.context = &old, .read = write_test_read,
                                    .write = write_test_write, .flush = write_test_flush};
        SkrVirtioBlockIo readonly = {.context = &replacement, .read = replacement_read};
        assert(skr_virtio_block_init_io(&f.block, writable, sizeof f.image));
        assert(skr_virtio_block_init_io(&f.block, readonly, sizeof new_image));
        assert(skr_virtio_block_capacity(&f.block) == 2);
        assert(skr_virtio_block_features(&f.block) == SKR_VIRTIO_BLOCK_F_RO);
        assert(f.block.image == NULL && f.block.io.context == &replacement);
        assert(f.block.io.read == replacement_read && !f.block.io.write && !f.block.io.flush);
        header(&f, op == 2 ? 4 : op, op == 2 ? 0 : 1);
        if (op == 0) {
            descriptor(&f, 2, DATA_B, SECTOR + 1, WRITE, 0);
        } else if (op == 1) {
            descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
            descriptor(&f, 3, DATA_B, 1, WRITE, 0);
        } else {
            descriptor(&f, 2, DATA_B, 1, WRITE, 0);
        }
        int irq = 0;
        assert(skr_virtio_split_service(&f.queue, skr_virtio_block_request_writeback,
                                      &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
        assert(irq == 1 && f.queue.completed == 1);
        if (op == 0) {
            assert(!memcmp(f.data_b, new_image + SECTOR, SECTOR));
            assert(f.data_b[SECTOR] == 0 && get(f.used + 8, 4) == SECTOR + 1);
        } else {
            assert(f.data_b[0] == (op == 1 ? 1 : 2));
            assert(get(f.used + 8, 4) == 1);
        }
        assert(replacement.reads == (op == 0 ? 1u : 0u));
        assert(!replacement.writes && !replacement.flushes);
        assert(!old.reads && !old.writes && !old.flushes);
        assert(skr_virtio_split_service(&f.queue, skr_virtio_block_request_writeback,
                                      &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
        assert(irq == 0 && replacement.reads == (op == 0 ? 1u : 0u));
    }
}

/* A sparse backend can expose a disk much larger than addressable RAM.
 * Keep sector arithmetic in uint64_t, including the last aligned sector. */
typedef struct LargeRead {
    uint64_t expected_offset;
    unsigned calls;
} LargeRead;

static size_t large_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    LargeRead *io = context;
    assert(offset == io->expected_offset && size == SECTOR);
    ++io->calls;
    memset(bytes, 0xa6, size);
    return size;
}

static void check_large_backend_offsets(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {UINT64_C(1) << 32, capacity - 1,
                                capacity, UINT64_MAX, capacity - 1};
    for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
        Fixture f;
        setup(&f);
        int valid = i < 2;
        LargeRead io = {.expected_offset = valid ? sectors[i] * SECTOR : 0};
        SkrVirtioBlockIo backend = {.context = &io, .read = large_read};
        assert(skr_virtio_block_init_io(&f.block, backend, size));
        assert(skr_virtio_block_capacity(&f.block) == capacity);
        header(&f, 0, sectors[i]);
        if (i == 4) { /* Two sectors would cross the end. */
            descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
            descriptor(&f, 3, DATA_B, sizeof f.data_b, WRITE, 0);
        } else {
            descriptor(&f, 2, DATA_B, SECTOR + 1, WRITE, 0);
        }
        uint8_t expected_a[sizeof f.data_a], expected_b[sizeof f.data_b];
        memcpy(expected_a, f.data_a, sizeof expected_a);
        memcpy(expected_b, f.data_b, sizeof expected_b);
        if (valid) memset(expected_b, 0xa6, SECTOR);
        expected_b[i == 4 ? sizeof f.data_b - 1 : SECTOR] = valid ? 0 : 1;
        assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
        assert(io.calls == (unsigned)valid && f.queue.completed == 1);
        assert(get(f.used + 2, 2) == 1 && get(f.used + 8, 4) == (valid ? SECTOR + 1 : 0));
        assert(!memcmp(f.data_a, expected_a, sizeof expected_a));
        assert(!memcmp(f.data_b, expected_b, sizeof expected_b));
        assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY && io.calls == (unsigned)valid);
    }
}

/* A valid two-sector read at the 64-bit end must preserve scatter order. */
typedef struct LargeReadPair {
    uint64_t first_offset;
    size_t responses[2];
    unsigned calls;
} LargeReadPair;

static size_t large_read_pair(void *context, uint64_t offset, uint8_t *bytes,
                              size_t size) {
    LargeReadPair *io = context;
    const size_t first = sizeof(((Fixture *)0)->data_a);
    assert(io->calls < 2);
    const size_t relative = io->calls == 0 ? 0 : first;
    assert(size == (io->calls == 0 ? first : 2 * SECTOR - first));
    assert(offset == io->first_offset + relative);
    const size_t initialized = io->responses[io->calls++];
    assert(initialized <= size);
    for (size_t j = 0; j < initialized; ++j)
        bytes[j] = relative + j < SECTOR ? 0x39 : 0xc6;
    return initialized;
}

/* A misbehaving callback may claim more bytes than requested. It must
 * not inflate the used-ring count or advance to another descriptor. */
static size_t overreported_read(void *context, uint64_t offset, uint8_t *bytes,
                                size_t size) {
    LargeReadPair *io = context;
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const unsigned call = io->calls++;
    assert(call < 2);
    assert(offset == io->first_offset + (call ? first : 0));
    assert(size == (call ? 2 * SECTOR - first : first));
    /* Do not actually write outside the requested buffer. */
    if (io->responses[call] == size)
        memset(bytes, 0x39, size);
    return io->responses[call];
}

static void check_overreported_read(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2};
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const size_t second = 2 * SECTOR - first;
    for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
        for (unsigned failing = 0; failing < 2; ++failing) {
            for (unsigned extreme = 0; extreme < 2; ++extreme) {
                Fixture f;
                setup(&f);
                LargeReadPair io = {.first_offset = starts[i] * SECTOR,
                    .responses = {first, second}};
                io.responses[failing] = extreme ? SIZE_MAX :
                    io.responses[failing] + 1;
                SkrVirtioBlockIo backend = {.context = &io,
                                           .read = overreported_read};
                assert(skr_virtio_block_init_io(&f.block, backend, size));
                header(&f, 0, starts[i]);
                descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_B, sizeof f.data_b, WRITE, 0);
                uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
                memcpy(a, f.data_a, sizeof a);
                memcpy(b, f.data_b, sizeof b);
                memcpy(used, f.used, sizeof used);
                if (failing) memset(a, 0x39, sizeof a);
                b[sizeof b - 1] = 1;
                put(used + 2, 2, 1);
                put(used + 8, 4, failing ? first : 0);
                assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
                assert(io.calls == failing + 1 && f.queue.completed == 1);
                assert(!memcmp(a, f.data_a, sizeof a));
                assert(!memcmp(b, f.data_b, sizeof b));
                assert(!memcmp(used, f.used, sizeof used));
                assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
                assert(io.calls == failing + 1);
            }
        }
    }
}

static void check_fragmented_overreported_read(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2};
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const size_t second = 2 * SECTOR - first;
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (unsigned mode = 0; mode < 2; ++mode) {
            for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
                for (unsigned failing = 0; failing < 2; ++failing) {
                    for (unsigned extreme = 0; extreme < 2; ++extreme) {
                        Fixture f;
                        setup(&f);
                        LargeReadPair io = {.first_offset = starts[i] * SECTOR,
                            .responses = {first, second}};
                        io.responses[failing] = extreme ? SIZE_MAX :
                            io.responses[failing] + 1;
                        SkrVirtioBlockIo backend = {.context = &io,
                                                   .read = overreported_read};
                        assert(skr_virtio_block_init_io(&f.block, backend, size));
                        uint8_t hdr[16] = {0}, original[16];
                        put(hdr + 8, 8, starts[i]);
                        memcpy(original, hdr, sizeof hdr);
                        assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
                        descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                        descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
                        descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
                        descriptor(&f, 3, DATA_B, sizeof f.data_b, WRITE, 0);
                        uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
                        memcpy(a, f.data_a, sizeof a);
                        memcpy(b, f.data_b, sizeof b);
                        memcpy(used, f.used, sizeof used);
                        if (failing) memset(a, 0x39, sizeof a);
                        b[sizeof b - 1] = 1;
                        put(used + 2, 2, 1);
                        put(used + 8, 4, failing ? first : 0);
                        int irq = 0;
                        assert(skr_virtio_split_service(&f.queue,
                            mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                            &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                        assert(irq == 1 && !memcmp(hdr, original, sizeof hdr));
                        assert(io.calls == failing + 1 && f.queue.completed == 1);
                        assert(!memcmp(a, f.data_a, sizeof a));
                        assert(!memcmp(b, f.data_b, sizeof b));
                        assert(!memcmp(used, f.used, sizeof used));
                        assert(skr_virtio_split_service(&f.queue,
                            mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                            &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                        assert(irq == 0);
                        assert(io.calls == failing + 1);
                    }
                }
            }
        }
    }
}

static void check_disjoint_overreported_read(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2};
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const size_t second = 2 * SECTOR - first;
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (unsigned mode = 0; mode < 2; ++mode) {
            for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
                for (unsigned failing = 0; failing < 2; ++failing) {
                    for (unsigned extreme = 0; extreme < 2; ++extreme) {
                        Fixture f;
                        setup(&f);
                        LargeReadPair io = {.first_offset = starts[i] * SECTOR,
                            .responses = {first, second}};
                        io.responses[failing] = extreme ? SIZE_MAX :
                            io.responses[failing] + 1;
                        SkrVirtioBlockIo backend = {.context = &io,
                                                   .read = overreported_read};
                        assert(skr_virtio_block_init_io(&f.block, backend, size));
                        uint8_t hdr[16] = {0}, original[16], part_a[16], part_b[16];
                        uint8_t status = 0x7d;
                        put(hdr + 8, 8, starts[i]);
                        memcpy(original, hdr, sizeof hdr);
                        memset(part_a, 0x91, sizeof part_a);
                        memset(part_b, 0x92, sizeof part_b);
                        memcpy(part_a, hdr, cut);
                        memcpy(part_b, hdr + cut, 16 - cut);
                        assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, part_a, sizeof part_a,
                                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
                        assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x1000, part_b, sizeof part_b,
                                                   SKR_MACHINE_READ) == SKR_MACHINE_OK);
                        assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x2000, &status, 1,
                                                   SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
                        descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                        descriptor(&f, 1, DISK_ALIAS + 0x1000, 16 - cut, NEXT, 2);
                        descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
                        descriptor(&f, 3, DATA_B, sizeof f.data_b - 1, WRITE | NEXT, 4);
                        descriptor(&f, 4, DISK_ALIAS + 0x2000, 1, WRITE, 0);
                        uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
                        memcpy(a, f.data_a, sizeof a);
                        memcpy(b, f.data_b, sizeof b);
                        memcpy(used, f.used, sizeof used);
                        if (failing) memset(a, 0x39, sizeof a);
                        put(used + 2, 2, 1);
                        put(used + 8, 4, failing ? first : 0);
                        int irq = 0;
                        assert(skr_virtio_split_service(&f.queue,
                            mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                            &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                        assert(irq == 1 && status == 1);
                        assert(!memcmp(part_a, original, cut));
                        assert(!memcmp(part_b, original + cut, 16 - cut));
                        for (unsigned j = cut; j < 16; ++j) assert(part_a[j] == 0x91);
                        for (unsigned j = 16 - cut; j < 16; ++j) assert(part_b[j] == 0x92);
                        assert(io.calls == failing + 1 && f.queue.completed == 1);
                        assert(!memcmp(a, f.data_a, sizeof a));
                        assert(!memcmp(b, f.data_b, sizeof b));
                        assert(!memcmp(used, f.used, sizeof used));
                        assert(skr_virtio_split_service(&f.queue,
                            mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                            &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                        assert(irq == 0);
                        assert(io.calls == failing + 1);
                    }
                }
            }
        }
    }
}

static void check_disjoint_short_read(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2};
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const size_t second = 2 * SECTOR - first;
    const size_t responses[][2] = {
        {0, 0}, {first - 1, 0}, {first, 0},
        {first, SECTOR - first}, {first, SECTOR - first + 1},
        {first, second - 1}, {first, second}
    };
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (unsigned mode = 0; mode < 2; ++mode) {
            for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
                for (size_t k = 0; k < sizeof responses / sizeof responses[0]; ++k) {
                    Fixture f;
                    setup(&f);
                    const size_t n0 = responses[k][0], n1 = responses[k][1];
                    const unsigned calls = n0 == first ? 2u : 1u;
                    const int success = n0 == first && n1 == second;
                    LargeReadPair io = {.first_offset = starts[i] * SECTOR,
                        .responses = {n0, n1}};
                    SkrVirtioBlockIo backend = {.context = &io,
                                               .read = large_read_pair};
                    assert(skr_virtio_block_init_io(&f.block, backend, size));
                    uint8_t hdr[16] = {0}, original[16], part_a[16], part_b[16];
                    uint8_t status = 0x7d;
                    put(hdr + 8, 8, starts[i]);
                    memcpy(original, hdr, sizeof hdr);
                    memset(part_a, 0x91, sizeof part_a);
                    memset(part_b, 0x92, sizeof part_b);
                    memcpy(part_a, hdr, cut);
                    memcpy(part_b, hdr + cut, 16 - cut);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, part_a, sizeof part_a,
                                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x1000, part_b, sizeof part_b,
                                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x2000, &status, 1,
                                               SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
                    descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                    descriptor(&f, 1, DISK_ALIAS + 0x1000, 16 - cut, NEXT, 2);
                    descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
                    descriptor(&f, 3, DATA_B, sizeof f.data_b - 1, WRITE | NEXT, 4);
                    descriptor(&f, 4, DISK_ALIAS + 0x2000, 1, WRITE, 0);
                    uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
                    memcpy(a, f.data_a, sizeof a);
                    memcpy(b, f.data_b, sizeof b);
                    memcpy(used, f.used, sizeof used);
                    memset(a, 0x39, n0);
                    for (size_t j = 0; j < n1; ++j)
                        b[j] = first + j < SECTOR ? 0x39 : 0xc6;
                    put(used + 2, 2, 1);
                    put(used + 8, 4, success ? 2 * SECTOR + 1 : n0 + n1);
                    int irq = 0;
                    assert(skr_virtio_split_service(&f.queue,
                        mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                    assert(irq == 1 && status == (success ? 0 : 1));
                    assert(!memcmp(part_a, original, cut));
                    assert(!memcmp(part_b, original + cut, 16 - cut));
                    for (unsigned j = cut; j < 16; ++j) assert(part_a[j] == 0x91);
                    for (unsigned j = 16 - cut; j < 16; ++j) assert(part_b[j] == 0x92);
                    assert(io.calls == calls && f.queue.completed == 1);
                    assert(!memcmp(a, f.data_a, sizeof a));
                    assert(!memcmp(b, f.data_b, sizeof b));
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(skr_virtio_split_service(&f.queue,
                        mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                    assert(irq == 0);
                    assert(io.calls == calls);
                }
            }
        }
    }
}

static void check_large_backend_read_pair(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2, capacity - 1};
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const size_t second = 2 * SECTOR - first;
    const size_t responses[][2] = {
        {0, 0}, {first - 1, 0}, {first, 0},
        {first, SECTOR - first}, {first, SECTOR - first + 1},
        {first, second - 1}, {first, second}
    };
    for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
        for (size_t j = 0; j < sizeof responses / sizeof responses[0]; ++j) {
            Fixture f;
            setup(&f);
            const int valid = i < 2;
            const size_t n0 = valid ? responses[j][0] : 0;
            const size_t n1 = valid ? responses[j][1] : 0;
            const unsigned calls = valid ? (n0 == first ? 2u : 1u) : 0u;
            const int success = valid && n0 == first && n1 == second;
            LargeReadPair io = {.first_offset = starts[i] * SECTOR,
                                .responses = {n0, n1}};
            SkrVirtioBlockIo backend = {.context = &io, .read = large_read_pair};
            assert(skr_virtio_block_init_io(&f.block, backend, size));
            header(&f, 0, starts[i]);
            descriptor(&f, 2, DATA_A, sizeof f.data_a, WRITE | NEXT, 3);
            descriptor(&f, 3, DATA_B, sizeof f.data_b, WRITE, 0);
            uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
            memcpy(a, f.data_a, sizeof a);
            memcpy(b, f.data_b, sizeof b);
            memcpy(used, f.used, sizeof used);
            memset(a, 0x39, n0);
            for (size_t k = 0; k < n1; ++k)
                b[k] = first + k < SECTOR ? 0x39 : 0xc6;
            b[sizeof b - 1] = success ? 0 : 1;
            put(used + 2, 2, 1);
            put(used + 8, 4, success ? 2 * SECTOR + 1 : n0 + n1);
            assert(service(&f) == SKR_VIRTIO_SPLIT_OK);
            assert(io.calls == calls && f.queue.completed == 1);
            assert(!memcmp(a, f.data_a, sizeof a));
            assert(!memcmp(b, f.data_b, sizeof b));
            assert(!memcmp(used, f.used, sizeof used));
            assert(service(&f) == SKR_VIRTIO_SPLIT_EMPTY);
            assert(io.calls == calls);
        }
    }
}

typedef struct LargeWrite {
    uint64_t expected_offset;
    unsigned reads, writes, flushes, expected_writes;
    uint8_t expected[2][SECTOR];
} LargeWrite;

static size_t large_write_read(void *context, uint64_t offset, uint8_t *bytes,
                               size_t size) {
    LargeWrite *io = context;
    (void)offset; (void)bytes; (void)size;
    ++io->reads;
    return 0;
}

static size_t large_write(void *context, uint64_t offset, const uint8_t *bytes,
                          size_t size) {
    LargeWrite *io = context;
    assert(offset == io->expected_offset + (uint64_t)io->writes * SECTOR && size == SECTOR);
    assert(io->writes < io->expected_writes && io->flushes == 0);
    assert(!memcmp(bytes, io->expected[io->writes], size));
    ++io->writes;
    return size;
}

static int large_write_flush(void *context) {
    LargeWrite *io = context;
    assert(io->writes == io->expected_writes && ++io->flushes == 1);
    return 1;
}

static void check_large_backend_writes(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {UINT64_C(1) << 32, capacity - 1,
                                capacity, UINT64_MAX, capacity - 2, capacity - 1};
    for (unsigned writeback = 0; writeback < 2; ++writeback) {
        for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
            Fixture f;
            setup(&f);
            int valid = i < 2 || i == 4;
            unsigned count = i >= 4 ? 2u : 1u;
            LargeWrite io = {.expected_offset = valid ? sectors[i] * SECTOR : 0,
                             .expected_writes = valid ? count : 0};
            for (size_t j = 0; j < SECTOR; ++j)
                f.write_source[j] = (uint8_t)(j * 29u + 7u);
            memcpy(io.expected[0], f.write_source, SECTOR);
            for (size_t j = 0; j < SECTOR; ++j)
                io.expected[1][j] = (uint8_t)(f.write_source[j] ^ 0xffu);
            SkrVirtioBlockIo backend = {.context = &io, .read = large_write_read,
                                        .write = large_write, .flush = large_write_flush};
            assert(skr_virtio_block_init_io(&f.block, backend, size));
            assert(skr_virtio_block_capacity(&f.block) == capacity);
            header(&f, 1, sectors[i]);
            descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
            uint8_t second[SECTOR];
            memcpy(second, io.expected[1], sizeof second);
            assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, second, sizeof second,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            if (count == 2) {
                descriptor(&f, 3, DISK_ALIAS, SECTOR, NEXT, 4);
                descriptor(&f, 4, DATA_B + 19, 1, WRITE, 0);
            } else {
                descriptor(&f, 3, DATA_B + 19, 1, WRITE, 0);
            }
            uint8_t data[sizeof f.data_b], used[sizeof f.used];
            memcpy(data, f.data_b, sizeof data);
            memcpy(used, f.used, sizeof used);
            data[19] = valid ? 0 : 1;
            put(used + 2, 2, 1);
            put(used + 8, 4, 1);
            int irq = 0;
            SkrVirtioSplitStatus result = skr_virtio_split_service(
                &f.queue, writeback ? skr_virtio_block_request_writeback :
                skr_virtio_block_request, &f.block, &irq);
            assert(result == SKR_VIRTIO_SPLIT_OK && irq == 1);
            assert(io.reads == 0 && io.writes == io.expected_writes &&
                   io.flushes == (unsigned)(valid && !writeback));
            assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
            assert(!memcmp(data, f.data_b, sizeof data));
            assert(!memcmp(io.expected[0], f.write_source, SECTOR));
            assert(!memcmp(io.expected[1], second, SECTOR));
            assert(skr_virtio_split_service(&f.queue,
                writeback ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
            assert(irq == 0 && io.reads == 0 && io.writes == io.expected_writes &&
                   io.flushes == (unsigned)(valid && !writeback));
        }
    }
}

typedef struct HighShortWrite {
    uint64_t offset;
    size_t responses[2];
    unsigned calls, flushes;
    int flush_ok;
    const uint8_t *data;
} HighShortWrite;

static size_t high_short_write(void *context, uint64_t offset,
                               const uint8_t *bytes, size_t size) {
    HighShortWrite *io = context;
    const size_t first = 333;
    const unsigned i = io->calls++;
    assert(i < 2 && !io->flushes);
    const size_t skip = i ? first : 0;
    assert(offset == io->offset + skip);
    assert(size == (i ? 2 * SECTOR - first : first));
    assert(!memcmp(bytes, io->data + skip, size));
    return io->responses[i];
}

static size_t high_short_write_read(void *context, uint64_t offset,
                                    uint8_t *bytes, size_t size) {
    (void)context; (void)offset; (void)bytes; (void)size;
    assert(!"unexpected read");
    return 0;
}

static int high_short_write_flush(void *context) {
    HighShortWrite *io = context;
    assert(io->calls == 2 && ++io->flushes == 1);
    return io->flush_ok;
}

static void check_high_short_write(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2, capacity - 1};
    const size_t first = 333, second = 2 * SECTOR - first;
    const size_t responses[][2] = {
        {0, 0}, {first - 1, 0}, {first, 0}, {first, 1},
        {first, second - 1}, {first, second},
        /* A callback must never claim more bytes than requested. */
        {first + 1, 0}, {SIZE_MAX, 0},
        {first, second + 1}, {first, SIZE_MAX}
    };
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
            for (size_t j = 0; j < sizeof responses / sizeof responses[0]; ++j) {
                for (unsigned mode = 0; mode < 3; ++mode) {
                    Fixture f;
                    setup(&f);
                    uint8_t payload[2 * SECTOR], snapshot[2 * SECTOR];
                    for (size_t k = 0; k < sizeof payload; ++k)
                        payload[k] = (uint8_t)(k * 29u + k / SECTOR);
                    memcpy(snapshot, payload, sizeof payload);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, payload,
                                               sizeof payload, SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    HighShortWrite io = {.offset = starts[i] * SECTOR,
                        .responses = {responses[j][0], responses[j][1]},
                        .flush_ok = mode != 2, .data = snapshot};
                    SkrVirtioBlockIo backend = {.context = &io, .read = high_short_write_read,
                        .write = high_short_write, .flush = high_short_write_flush};
                    assert(skr_virtio_block_init_io(&f.block, backend, size));
                    uint8_t hdr[16] = {0}, hdr_before[16];
                    put(hdr, 4, 1);
                    put(hdr + 8, 8, starts[i]);
                    memcpy(hdr_before, hdr, sizeof hdr);
                    const uint64_t header_address = DISK_ALIAS + 0x1000;
                    /* Preserve the original physically separate 7/9 header case. */
                    if (cut == sizeof f.header_a) {
                        header(&f, 1, starts[i]);
                    } else {
                        assert(skr_machine_map_ram(&f.machine, header_address, hdr,
                                                   sizeof hdr, SKR_MACHINE_READ) == SKR_MACHINE_OK);
                        descriptor(&f, 0, header_address, cut, NEXT, 1);
                        descriptor(&f, 1, header_address + cut, 16 - cut, NEXT, 2);
                    }
                    descriptor(&f, 2, DISK_ALIAS, first, NEXT, 3);
                    descriptor(&f, 3, DISK_ALIAS + first, second, NEXT, 4);
                    descriptor(&f, 4, DATA_B + 19, 1, WRITE, 0);
                    const unsigned calls = i == 2 ? 0 : (responses[j][0] == first ? 2 : 1);
                    const int full = i != 2 && responses[j][0] == first &&
                                     responses[j][1] == second;
                    const unsigned flushes = full && mode != 0;
                    const int success = full && mode != 2;
                    uint8_t expected[sizeof f.data_b], used[sizeof f.used];
                    memcpy(expected, f.data_b, sizeof expected);
                    memcpy(used, f.used, sizeof used);
                    expected[19] = success ? 0 : 1;
                    put(used + 2, 2, 1);
                    put(used + 8, 4, 1);
                    int irq = 0;
                    assert(skr_virtio_split_service(&f.queue,
                        mode == 0 ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                    assert(irq == 1 && io.calls == calls && io.flushes == flushes);
                    assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
                    assert(!memcmp(expected, f.data_b, sizeof expected));
                    assert(!memcmp(payload, snapshot, sizeof payload));
                    assert(!memcmp(hdr, hdr_before, sizeof hdr));
                    if (cut == sizeof f.header_a) {
                        assert(!memcmp(f.header_a, hdr_before, sizeof f.header_a));
                        assert(!memcmp(f.header_b, hdr_before + sizeof f.header_a, sizeof f.header_b));
                    }
                    assert(skr_virtio_split_service(&f.queue,
                        mode == 0 ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                    assert(irq == 0 && io.calls == calls && io.flushes == flushes);
                }
            }
        }
    }
}

static void check_disjoint_high_short_write(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t starts[] = {UINT64_C(1) << 32, capacity - 2, capacity - 1};
    const size_t first = 333, second = 2 * SECTOR - first;
    const size_t responses[][2] = {
        {0, 0}, {first - 1, 0}, {first, 0}, {first, 1},
        {first, second - 1}, {first, second},
        /* A callback must never claim more bytes than requested. */
        {first + 1, 0}, {SIZE_MAX, 0},
        {first, second + 1}, {first, SIZE_MAX}
    };
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
            for (size_t j = 0; j < sizeof responses / sizeof responses[0]; ++j) {
                for (unsigned mode = 0; mode < 3; ++mode) {
                    Fixture f;
                    setup(&f);
                    uint8_t payload[2 * SECTOR], snapshot[2 * SECTOR];
                    for (size_t k = 0; k < sizeof payload; ++k)
                        payload[k] = (uint8_t)(k * 29u + k / SECTOR);
                    memcpy(snapshot, payload, sizeof payload);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, payload,
                                               sizeof payload, SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    HighShortWrite io = {.offset = starts[i] * SECTOR,
                        .responses = {responses[j][0], responses[j][1]},
                        .flush_ok = mode != 2, .data = snapshot};
                    SkrVirtioBlockIo backend = {.context = &io, .read = high_short_write_read,
                        .write = high_short_write, .flush = high_short_write_flush};
                    assert(skr_virtio_block_init_io(&f.block, backend, size));
                    uint8_t hdr[16] = {0}, part_a[16], part_b[16];
                    uint8_t status[3] = {0x91, 0x7d, 0x92};
                    put(hdr, 4, 1);
                    put(hdr + 8, 8, starts[i]);
                    memset(part_a, 0xa1, sizeof part_a);
                    memset(part_b, 0xa2, sizeof part_b);
                    memcpy(part_a, hdr, cut);
                    memcpy(part_b, hdr + cut, 16 - cut);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x1000,
                                               part_a, sizeof part_a, SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x2000,
                                               part_b, sizeof part_b, SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x3000,
                                               status, sizeof status, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
                    descriptor(&f, 0, DISK_ALIAS + 0x1000, cut, NEXT, 1);
                    descriptor(&f, 1, DISK_ALIAS + 0x2000, 16 - cut, NEXT, 2);
                    descriptor(&f, 2, DISK_ALIAS, first, NEXT, 3);
                    descriptor(&f, 3, DISK_ALIAS + first, second, NEXT, 4);
                    descriptor(&f, 4, DISK_ALIAS + 0x3001, 1, WRITE, 0);
                    const unsigned calls = i == 2 ? 0 : (responses[j][0] == first ? 2 : 1);
                    const int full = i != 2 && responses[j][0] == first &&
                                     responses[j][1] == second;
                    const unsigned flushes = full && mode != 0;
                    const int success = full && mode != 2;
                    uint8_t expected[sizeof f.data_b], used[sizeof f.used];
                    memcpy(expected, f.data_b, sizeof expected);
                    memcpy(used, f.used, sizeof used);
                    put(used + 2, 2, 1);
                    put(used + 8, 4, 1);
                    int irq = 0;
                    assert(skr_virtio_split_service(&f.queue,
                        mode == 0 ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                    assert(irq == 1 && io.calls == calls && io.flushes == flushes);
                    assert(f.queue.completed == 1 && !memcmp(used, f.used, sizeof used));
                    assert(!memcmp(expected, f.data_b, sizeof expected));
                    assert(!memcmp(payload, snapshot, sizeof payload));
                    assert(status[0] == 0x91 && status[1] == (success ? 0 : 1) && status[2] == 0x92);
                    assert(!memcmp(part_a, hdr, cut));
                    assert(!memcmp(part_b, hdr + cut, 16 - cut));
                    for (unsigned k = cut; k < 16; ++k) assert(part_a[k] == 0xa1);
                    for (unsigned k = 16 - cut; k < 16; ++k) assert(part_b[k] == 0xa2);
                    assert(skr_virtio_split_service(&f.queue,
                        mode == 0 ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                    assert(irq == 0 && io.calls == calls && io.flushes == flushes);
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(status[0] == 0x91 && status[1] == (success ? 0 : 1) && status[2] == 0x92);
                }
            }
        }
    }
}

/* A request must not overwrite its own block state. */
static void check_device_state_alias(void) {
    for (unsigned offset = 0; offset < sizeof(SkrVirtioBlock); ++offset) {
        Fixture f;
        setup(&f);
        uint8_t request_header[16] = {0};
        put(request_header, 4, 99);
        uint8_t before[sizeof f.block];
        memcpy(before, &f.block, sizeof before);
        SkrVirtioSplitSegment segments[] = {
            {.readable = request_header, .length = sizeof request_header},
            {.writable = (uint8_t *)&f.block + offset, .length = 1, .device_writable = 1}
        };
        uint32_t used = UINT32_C(0x12345678);
        assert(skr_virtio_block_request(&f.block, segments, 2, &used) ==
               SKR_VIRTIO_SPLIT_DEVICE_FAILED);
        assert(used == UINT32_C(0x12345678));
        assert(!memcmp(before, &f.block, sizeof before));
    }
}

/* Validate all writable destinations before transferring any data. */
static void check_late_device_alias(void) {
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned offset = 0; offset < sizeof(SkrVirtioBlock); ++offset) {
            Fixture f;
            setup(&f);
            uint8_t header_bytes[16] = {0};
            uint8_t before[sizeof f.block];
            uint8_t status = 0xa5;
            memcpy(before, &f.block, sizeof before);
            SkrVirtioSplitSegment segments[] = {
                {.readable = header_bytes, .length = sizeof header_bytes},
                {.writable = f.data_b, .length = SECTOR - 1, .device_writable = 1},
                {.writable = (uint8_t *)&f.block + offset, .length = 1, .device_writable = 1},
                {.writable = &status, .length = 1, .device_writable = 1}
            };
            uint32_t used = UINT32_C(0x12345678);
            assert((mode ? skr_virtio_block_request_writeback : skr_virtio_block_request)(
                &f.block, segments, 4, &used) == SKR_VIRTIO_SPLIT_DEVICE_FAILED);
            assert(used == UINT32_C(0x12345678) && status == 0xa5);
            assert(!memcmp(before, &f.block, sizeof before));
            for (size_t i = 0; i < sizeof f.data_b; ++i)
                assert(f.data_b[i] == 0x7d);
        }
    }
}

/* Adjacent spans must be accepted; a one-byte overlap must fail before writes. */
static void check_writable_adjacency(void) {
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 1; cut <= SECTOR; ++cut) {
            for (unsigned overlap = 0; overlap < 2; ++overlap) {
                Fixture f;
                setup(&f);
                uint8_t hdr[16] = {0};
                uint8_t data[SECTOR + 3];
                memset(data, 0x7d, sizeof data);
                SkrVirtioSplitSegment segs[] = {
                    {.readable = hdr, .length = sizeof hdr},
                    {.writable = data + 1, .length = cut, .device_writable = 1},
                    {.writable = data + 1 + cut - overlap,
                     .length = SECTOR + 1 - cut, .device_writable = 1}
                };
                uint32_t used = UINT32_C(0x12345678);
                SkrVirtioSplitDisposition result =
                    (mode ? skr_virtio_block_request_writeback : skr_virtio_block_request)(
                        &f.block, segs, 3, &used);
                if (overlap) {
                    assert(result == SKR_VIRTIO_SPLIT_DEVICE_FAILED);
                    assert(used == UINT32_C(0x12345678));
                    for (size_t i = 0; i < sizeof data; ++i) assert(data[i] == 0x7d);
                } else {
                    assert(result == SKR_VIRTIO_SPLIT_COMPLETE);
                    assert(used == SECTOR + 1 && data[SECTOR + 1] == 0);
                    assert(!memcmp(data + 1, f.image, SECTOR));
                    assert(data[0] == 0x7d && data[SECTOR + 2] == 0x7d);
                }
            }
        }
    }
}

/* Header fragmentation must not change request decoding or boundary checks. */
static void check_fragmented_header(void) {
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 0; cut <= 16; ++cut) {
            for (unsigned sector = 0; sector <= 3; ++sector) {
                Fixture f;
                setup(&f);
                uint8_t hdr[16] = {0};
                uint8_t output[SECTOR + 3];
                memset(output, 0x7d, sizeof output);
                put(hdr + 8, 8, sector);
                SkrVirtioSplitSegment segs[] = {
                    {.readable = hdr, .length = cut},
                    {.readable = hdr + cut, .length = 16 - cut},
                    {.writable = output + 1, .length = SECTOR, .device_writable = 1},
                    {.writable = output + SECTOR + 1, .length = 1, .device_writable = 1}
                };
                uint32_t used = UINT32_C(0x12345678);
                assert((mode ? skr_virtio_block_request_writeback : skr_virtio_block_request)(
                    &f.block, segs, 4, &used) == SKR_VIRTIO_SPLIT_COMPLETE);
                if (sector < 3) {
                    assert(used == SECTOR + 1 && output[SECTOR + 1] == 0);
                    assert(!memcmp(output + 1, f.image + sector * SECTOR, SECTOR));
                } else {
                    assert(used == 0 && output[SECTOR + 1] == 1);
                    for (size_t i = 1; i <= SECTOR; ++i) assert(output[i] == 0x7d);
                }
                assert(output[0] == 0x7d && output[SECTOR + 2] == 0x7d);
            }
        }
    }
}


/* Fragment the write header through the actual split ring, not just the
 * block handler. Capacity refusal must not reach the backing callbacks. */
static void check_fragmented_write_header(void) {
    const uint64_t sectors[] = {0, 1, 2, 3, UINT64_MAX};
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 0; cut <= 16; ++cut) {
            for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
                Fixture f;
                setup(&f);
                const int valid = sectors[i] < 3;
                LargeWrite io = {.expected_offset = valid ? sectors[i] * SECTOR : 0,
                                 .expected_writes = (unsigned)valid};
                for (size_t j = 0; j < SECTOR; ++j)
                    f.write_source[j] = (uint8_t)(j * 29u + cut);
                memcpy(io.expected[0], f.write_source, SECTOR);
                SkrVirtioBlockIo backend = {.context = &io, .read = large_write_read,
                                            .write = large_write, .flush = large_write_flush};
                assert(skr_virtio_block_init_io(&f.block, backend, sizeof f.image));
                uint8_t hdr[16] = {0}, hdr_before[16];
                put(hdr, 4, 1);
                put(hdr + 8, 8, sectors[i]);
                memcpy(hdr_before, hdr, sizeof hdr);
                assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                           SKR_MACHINE_READ) == SKR_MACHINE_OK);
                descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
                descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
                descriptor(&f, 3, DATA_B + 19, 1, WRITE, 0);
                uint8_t expected[sizeof f.data_b], used[sizeof f.used];
                memcpy(expected, f.data_b, sizeof expected);
                memcpy(used, f.used, sizeof used);
                expected[19] = valid ? 0 : 1;
                put(used + 2, 2, 1);
                put(used + 8, 4, 1);
                int irq = 0;
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                assert(irq == 1 && f.queue.completed == 1);
                assert(io.reads == 0 && io.writes == (unsigned)valid &&
                       io.flushes == (unsigned)(valid && !mode));
                assert(!memcmp(expected, f.data_b, sizeof expected));
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(hdr, hdr_before, sizeof hdr));
                assert(!memcmp(io.expected[0], f.write_source, SECTOR));
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                assert(irq == 0 && f.queue.completed == 1 &&
                       io.writes == (unsigned)valid && io.flushes == (unsigned)(valid && !mode));
            }
        }
    }
}

/* The explicit flush header can straddle descriptors, including empty
 * fragments. Qualify the same status and callback contract via the ring. */
static void check_fragmented_flush_header(void) {
    for (unsigned cut = 0; cut <= 16; ++cut) {
        for (unsigned i = 0; i < 5; ++i) {
            Fixture f;
            setup(&f);
            WriteIo io = {.image = f.image, .flush_ok = i != 1};
            SkrVirtioBlockIo backend = {.context = &io, .read = write_test_read};
            if (i != 4) {
                backend.write = write_test_write;
                backend.flush = explicit_flush;
            }
            assert(skr_virtio_block_init_io(&f.block, backend, sizeof f.image));
            uint8_t hdr[16] = {0}, hdr_before[16];
            put(hdr, 4, 4);
            put(hdr + 8, 8, i == 2 ? 1 : 0);
            memcpy(hdr_before, hdr, sizeof hdr);
            assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
            descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
            descriptor(&f, 2, DATA_B + 19, 1, WRITE, 0);
            uint8_t image[sizeof f.image], data[sizeof f.data_b], used[sizeof f.used];
            memcpy(image, f.image, sizeof image);
            memcpy(data, f.data_b, sizeof data);
            memcpy(used, f.used, sizeof used);
            data[19] = i == 0 ? 0 : i < 3 ? 1 : 2;
            put(used + 2, 2, 1);
            put(used + 8, 4, 1);
            int irq = 0;
            assert(skr_virtio_split_service(&f.queue,
                i == 3 ? skr_virtio_block_request : skr_virtio_block_request_writeback,
                &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
            assert(irq == 1 && f.queue.completed == 1);
            assert(io.flushes == (i < 2) && !io.writes && !io.reads);
            assert(!memcmp(image, f.image, sizeof image));
            assert(!memcmp(data, f.data_b, sizeof data));
            assert(!memcmp(used, f.used, sizeof used));
            assert(!memcmp(hdr, hdr_before, sizeof hdr));
            assert(skr_virtio_split_service(&f.queue,
                i == 3 ? skr_virtio_block_request : skr_virtio_block_request_writeback,
                &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
            assert(irq == 0 && f.queue.completed == 1);
            assert(io.flushes == (i < 2) && !io.writes && !io.reads);
        }
    }
}


/* Exercise all header cuts through actual rings, including the high
 * sector bits and an overflow refusal before any backend call. */
static void check_fragmented_read_high_sector(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {0, UINT64_C(1) << 32, capacity - 1,
                                capacity, UINT64_MAX};
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 0; cut <= 16; ++cut) {
            for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
                Fixture f;
                setup(&f);
                const int valid = i < 3;
                LargeRead io = {.expected_offset = valid ? sectors[i] * SECTOR : 0};
                SkrVirtioBlockIo backend = {.context = &io, .read = large_read};
                assert(skr_virtio_block_init_io(&f.block, backend, size));
                uint8_t hdr[16] = {0}, original[16];
                put(hdr + 8, 8, sectors[i]);
                memcpy(original, hdr, sizeof hdr);
                assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                           SKR_MACHINE_READ) == SKR_MACHINE_OK);
                descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
                descriptor(&f, 2, DATA_B + 17, SECTOR, WRITE | NEXT, 3);
                descriptor(&f, 3, DATA_A + 9, 1, WRITE, 0);
                uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
                memcpy(a, f.data_a, sizeof a);
                memcpy(b, f.data_b, sizeof b);
                memcpy(used, f.used, sizeof used);
                if (valid) memset(b + 17, 0xa6, SECTOR);
                a[9] = valid ? 0 : 1;
                put(used + 2, 2, 1);
                put(used + 8, 4, valid ? SECTOR + 1 : 0);
                int irq = 0;
                SkrVirtioSplitStatus result = skr_virtio_split_service(
                    &f.queue, mode ? skr_virtio_block_request_writeback :
                    skr_virtio_block_request, &f.block, &irq);
                assert(result == SKR_VIRTIO_SPLIT_OK);
                assert(irq == 1 && f.queue.completed == 1 && io.calls == (unsigned)valid);
                assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(original, hdr, sizeof hdr));
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                assert(irq == 0 && f.queue.completed == 1 && io.calls == (unsigned)valid);
            }
        }
    }
}

/* Fragmented high-sector writes must preserve all 64 bits of the backend offset. */
static void check_fragmented_write_high_sector(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {0, UINT64_C(1) << 32, capacity - 1, capacity, UINT64_MAX};
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 0; cut <= 16; ++cut) {
            for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
                Fixture f;
                setup(&f);
                const int valid = i < 3;
                LargeWrite io = {.expected_offset = valid ? sectors[i] * SECTOR : 0,
                                 .expected_writes = (unsigned)valid};
                for (size_t j = 0; j < SECTOR; ++j)
                    f.write_source[j] = (uint8_t)(j * 29u + cut);
                memcpy(io.expected[0], f.write_source, SECTOR);
                SkrVirtioBlockIo backend = {.context = &io, .read = large_write_read,
                                            .write = large_write, .flush = large_write_flush};
                assert(skr_virtio_block_init_io(&f.block, backend, size));
                uint8_t hdr[16] = {0}, hdr_before[16];
                put(hdr, 4, 1);
                put(hdr + 8, 8, sectors[i]);
                memcpy(hdr_before, hdr, sizeof hdr);
                assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                           SKR_MACHINE_READ) == SKR_MACHINE_OK);
                descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
                descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
                descriptor(&f, 3, DATA_B + 19, 1, WRITE, 0);
                uint8_t expected[sizeof f.data_b], used[sizeof f.used];
                memcpy(expected, f.data_b, sizeof expected);
                memcpy(used, f.used, sizeof used);
                expected[19] = valid ? 0 : 1;
                put(used + 2, 2, 1);
                put(used + 8, 4, 1);
                int irq = 0;
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                assert(irq == 1 && f.queue.completed == 1);
                assert(io.reads == 0 && io.writes == (unsigned)valid &&
                       io.flushes == (unsigned)(valid && !mode));
                assert(!memcmp(expected, f.data_b, sizeof expected));
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(hdr, hdr_before, sizeof hdr));
                assert(!memcmp(io.expected[0], f.write_source, SECTOR));
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                assert(irq == 0 && f.queue.completed == 1 &&
                       io.writes == (unsigned)valid && io.flushes == (unsigned)(valid && !mode));
            }
        }
    }
}

/* Two-sector span must be checked before the first backend write. */
static void check_fragmented_two_sector_write(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {0, (UINT64_C(1) << 32) - 1, capacity - 2, capacity - 1, capacity, UINT64_MAX};
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 0; cut <= 16; ++cut) {
            for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
                Fixture f;
                setup(&f);
                const int valid = i < 3;
                LargeWrite io = {.expected_offset = valid ? sectors[i] * SECTOR : 0,
                                 .expected_writes = valid ? 2u : 0u};
                for (size_t j = 0; j < SECTOR; ++j)
                    f.write_source[j] = (uint8_t)(j * 29u + cut);
                memcpy(io.expected[0], f.write_source, SECTOR);
                uint8_t second[SECTOR];
                for (size_t j = 0; j < SECTOR; ++j)
                    second[j] = (uint8_t)(f.write_source[j] ^ 0xffu);
                memcpy(io.expected[1], second, SECTOR);
                assert(skr_machine_map_ram(&f.machine, DISK_ALIAS + 0x1000, second,
                                           sizeof second, SKR_MACHINE_READ) == SKR_MACHINE_OK);
                SkrVirtioBlockIo backend = {.context = &io, .read = large_write_read,
                                            .write = large_write, .flush = large_write_flush};
                assert(skr_virtio_block_init_io(&f.block, backend, size));
                uint8_t hdr[16] = {0}, hdr_before[16];
                put(hdr, 4, 1);
                put(hdr + 8, 8, sectors[i]);
                memcpy(hdr_before, hdr, sizeof hdr);
                assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                           SKR_MACHINE_READ) == SKR_MACHINE_OK);
                descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
                descriptor(&f, 2, WRITE_SOURCE, SECTOR, NEXT, 3);
                descriptor(&f, 3, DISK_ALIAS + 0x1000, SECTOR, NEXT, 4);
                descriptor(&f, 4, DATA_B + 19, 1, WRITE, 0);
                uint8_t expected[sizeof f.data_b], used[sizeof f.used];
                memcpy(expected, f.data_b, sizeof expected);
                memcpy(used, f.used, sizeof used);
                expected[19] = valid ? 0 : 1;
                put(used + 2, 2, 1);
                put(used + 8, 4, 1);
                int irq = 0;
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                assert(irq == 1 && f.queue.completed == 1);
                assert(io.reads == 0 && io.writes == io.expected_writes &&
                       io.flushes == (unsigned)(valid && !mode));
                assert(!memcmp(expected, f.data_b, sizeof expected));
                assert(!memcmp(used, f.used, sizeof used));
                assert(!memcmp(hdr, hdr_before, sizeof hdr));
                assert(!memcmp(io.expected[0], f.write_source, SECTOR));
                assert(!memcmp(io.expected[1], second, SECTOR));
                assert(skr_virtio_split_service(&f.queue,
                    mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                    &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                assert(irq == 0 && f.queue.completed == 1 &&
                       io.writes == io.expected_writes && io.flushes == (unsigned)(valid && !mode));
            }
        }
    }
}

/* Two-sector scatter reads with fragmented headers: exact 64-bit span
 * validation before backend calls and correct short-read accounting. */
static void check_fragmented_two_sector_read(void) {
    const uint64_t size = UINT64_MAX - (SECTOR - 1);
    const uint64_t capacity = size / SECTOR;
    const uint64_t sectors[] = {0, (UINT64_C(1) << 32) - 1, capacity - 2,
                                capacity - 1, capacity, UINT64_MAX};
    const size_t first = sizeof(((Fixture *)0)->data_a);
    const size_t second = 2 * SECTOR - first;
    const size_t responses[][2] = {{first, second}, {first - 1, 0},
                                   {first, second - 1}};
    for (unsigned mode = 0; mode < 2; ++mode) {
        for (unsigned cut = 0; cut <= 16; ++cut) {
            for (size_t i = 0; i < sizeof sectors / sizeof sectors[0]; ++i) {
                for (size_t j = 0; j < sizeof responses / sizeof responses[0]; ++j) {
                    Fixture f;
                    setup(&f);
                    const int valid = i < 3;
                    const size_t n0 = valid ? responses[j][0] : 0;
                    const size_t n1 = valid ? responses[j][1] : 0;
                    const unsigned calls = valid ? (n0 == first ? 2u : 1u) : 0u;
                    const int success = valid && j == 0;
                    LargeReadPair io = {.first_offset = valid ? sectors[i] * SECTOR : 0,
                                        .responses = {n0, n1}};
                    SkrVirtioBlockIo backend = {.context = &io, .read = large_read_pair};
                    assert(skr_virtio_block_init_io(&f.block, backend, size));
                    uint8_t hdr[16] = {0}, original[16];
                    put(hdr + 8, 8, sectors[i]);
                    memcpy(original, hdr, sizeof hdr);
                    assert(skr_machine_map_ram(&f.machine, DISK_ALIAS, hdr, sizeof hdr,
                                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
                    descriptor(&f, 0, DISK_ALIAS, cut, NEXT, 1);
                    descriptor(&f, 1, DISK_ALIAS + cut, 16 - cut, NEXT, 2);
                    descriptor(&f, 2, DATA_A, first, WRITE | NEXT, 3);
                    descriptor(&f, 3, DATA_B, second, WRITE | NEXT, 4);
                    descriptor(&f, 4, DATA_B + second, 1, WRITE, 0);
                    uint8_t a[sizeof f.data_a], b[sizeof f.data_b], used[sizeof f.used];
                    memcpy(a, f.data_a, sizeof a);
                    memcpy(b, f.data_b, sizeof b);
                    memcpy(used, f.used, sizeof used);
                    memset(a, 0x39, n0);
                    for (size_t k = 0; k < n1; ++k)
                        b[k] = first + k < SECTOR ? 0x39 : 0xc6;
                    b[second] = success ? 0 : 1;
                    put(used + 2, 2, 1);
                    put(used + 8, 4, success ? 2 * SECTOR + 1 : n0 + n1);
                    int irq = 0;
                    assert(skr_virtio_split_service(&f.queue,
                        mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_OK);
                    assert(irq == 1 && f.queue.completed == 1 && io.calls == calls);
                    assert(!memcmp(a, f.data_a, sizeof a) && !memcmp(b, f.data_b, sizeof b));
                    assert(!memcmp(used, f.used, sizeof used));
                    assert(!memcmp(original, hdr, sizeof hdr));
                    assert(skr_virtio_split_service(&f.queue,
                        mode ? skr_virtio_block_request_writeback : skr_virtio_block_request,
                        &f.block, &irq) == SKR_VIRTIO_SPLIT_EMPTY);
                    assert(irq == 0 && f.queue.completed == 1 && io.calls == calls);
                }
            }
        }
    }
}

int main(void) {
    check_fragmented_two_sector_read();
    check_fragmented_two_sector_write();
    check_fragmented_write_high_sector();
    check_fragmented_read_high_sector();
    check_fragmented_flush_header();
    check_fragmented_write_header();
    check_fragmented_header();
    check_writable_adjacency();
    check_device_state_alias();
    check_late_device_alias();
    check_high_short_write();
    check_disjoint_high_short_write();
    check_overreported_read();
    check_fragmented_overreported_read();
    check_disjoint_overreported_read();
    check_disjoint_short_read();
    check_large_backend_read_pair();
    check_large_backend_writes();
    check_large_backend_offsets();
    check_callback_readonly_replacement();
    check_backend_replacement_modes();
    check_invalid_backend_replacement();
    check_writeback_scatter();
    check_explicit_flush();
    check_write_through_completion();
    check_short_backend_read();
    check_multisector_capacity_boundary();
    check_alias_repair_at_wrap();
    check_reads();
    check_invalid_reads();
    check_command_rejection();
    check_invalid_destinations();
    puts("VirtIO read-only block requests through split ring: PASS");
    return 0;
}
