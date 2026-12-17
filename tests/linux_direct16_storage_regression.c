/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/exoboot/linux_direct16_storage.h"
#include "skrillex/linux_direct16.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { CAP = 65536, DISK = 3 * CAP };
enum { BAD_CRC = 15, BAD_DATA, TIMEOUT, ERROR, UNEXPECTED, REENTER };
static const uint64_t generation = UINT64_C(0x1234567800000009);
static uint8_t bounce[2][CAP], media[2][DISK], expected[DISK], data[DISK];
static SkrLd16Storage storage;
static struct Mock {
    uint32_t last, fail_at;
    unsigned reads, writes, flushes, fault;
    uint64_t first_lba;
} mock;

static uint32_t word(const uint8_t *frame, unsigned i) {
    return skr_linux_direct16_load_le32(frame + 4 * i);
}

static int exchange(void *context, const uint8_t req[64], uint8_t reply[64],
                    uint8_t *buffer, size_t capacity) {
    assert(context == &mock && capacity == CAP);
    assert(word(req, 0) == 0x3153444cu && word(req, 1) == 1);
    assert(skr_linux_direct16_load_le64(req + 8) == generation);
    ++mock.last;
    assert(word(req, 4) == mock.last && mock.last && mock.last != UINT32_MAX);
    unsigned op = word(req, 5), dev = word(req, 6), index = word(req, 7);
    assert(op >= 1 && op <= 3 && dev <= 1 && (!dev || op == 1));
    assert(index == (mock.last & 1u) && buffer == bounce[index]);
    uint64_t lba = skr_linux_direct16_load_le64(req + 32);
    uint32_t count = word(req, 10), sector = word(req, 11);
    assert(sector == (dev ? 2048u : 512u) && count <= CAP / sector);
    size_t n = count * sector;
    assert(word(req, 12) == (op == 2 ? skr_linux_direct16_crc32c(buffer, n) : 0));
    assert(!word(req, 13) && !word(req, 14));
    assert(word(req, 15) == skr_linux_direct16_crc32c(req, 60));

    memset(reply, 0, 64);
    skr_linux_direct16_store_le32(reply, 0x3152444cu);
    memcpy(reply + 4, req + 4, 44);
    memcpy(reply + 56, req + 60, 4);
    if (op == 3) {
        assert(!lba && !count);
        ++mock.flushes;
    } else {
        assert(count && lba >= mock.first_lba);
        lba -= mock.first_lba;
        assert(lba <= (DISK - n) / sector);
        uint8_t *p = media[dev] + lba * sector;
        if (op == 1) {
            ++mock.reads;
            memcpy(buffer, p, n);
            skr_linux_direct16_store_le32(reply + 48, skr_linux_direct16_crc32c(buffer, n));
        } else {
            ++mock.writes;
            memcpy(p, buffer, n);
        }
    }
    /* Make bad echoes internally consistent, including the frame checksum. */
    if (mock.last == mock.fail_at && mock.fault < BAD_CRC)
        reply[4 * mock.fault] ^= 1;
    skr_linux_direct16_store_le32(reply + 60, skr_linux_direct16_crc32c(reply, 60));
    if (mock.last == mock.fail_at) {
        switch (mock.fault) {
        case BAD_CRC: reply[63] ^= 1; break;
        case BAD_DATA: buffer[n - 1] ^= 1; break;
        case TIMEOUT: return 0;
        case ERROR: return -1;
        case UNEXPECTED: return 2;
        case REENTER: {
            SkrVirtioBlockIo io = storage.block[0].io;
            assert(!io.flush(io.context));
            break;
        }
        }
    }
    return 1;
}

static int start(uint64_t raw_bytes, int writable, uint64_t iso_bytes) {
    return skr_ld16_storage_init(&storage, generation, raw_bytes, writable, iso_bytes,
                                 bounce[0], bounce[1], CAP, exchange, &mock);
}

static void fresh(void) {
    storage = (SkrLd16Storage){0};
    mock = (struct Mock){0};
    assert(start(DISK, 1, DISK));
}

static void boundaries(void) {
    assert(!start(0, 1, DISK) && !start(513, 1, DISK) && !start(DISK, 1, 512));
    assert(!start(DISK, 2, 0));
    assert(!skr_ld16_storage_init(&storage, 0, DISK, 0, 0, bounce[0], bounce[1],
                                  CAP, exchange, &mock));
    assert(!skr_ld16_storage_init(&storage, 1, DISK, 0, 0, bounce[0], bounce[1],
                                  CAP - 1, exchange, &mock));
    assert(!skr_ld16_storage_init(&storage, 1, DISK, 0, 0, bounce[0], bounce[0] + 1,
                                  CAP, exchange, &mock));
    assert(!skr_ld16_storage_init(&storage, 1, DISK, 0, 0, (uint8_t *)&storage,
                                  bounce[1], CAP, exchange, &mock));
    assert(start(DISK, 0, 0));
    assert(skr_ld16_storage_ready(&storage, generation, (uintptr_t)bounce, 2 * CAP));
    assert(!storage.block[1].size && !storage.block[1].io.read);
    assert(skr_virtio_block_features(&storage.block[0]) == SKR_VIRTIO_BLOCK_F_RO);
    assert(!storage.block[0].io.write && !storage.block[0].io.flush);
    assert(!start(DISK, 1, DISK));
    fresh();
    SkrVirtioBlockIo raw = storage.block[0].io, iso = storage.block[1].io;
    uintptr_t base = (uintptr_t)bounce;
    assert(skr_ld16_storage_ready(&storage, generation, base, 2 * CAP));
    assert(!skr_ld16_storage_ready(&storage, generation, base, SIZE_MAX));
    assert(!skr_ld16_storage_ready(&storage, generation, base, 2 * CAP - 1));
    assert(!skr_ld16_storage_ready(&storage, generation, base + 1, 2 * CAP));
    assert(!skr_ld16_storage_ready(&storage, generation + 1, base, 2 * CAP));
    storage.busy = 1;
    assert(!skr_ld16_storage_ready(&storage, generation, base, 2 * CAP));
    storage.busy = 0;
    storage.block[1].io.write = raw.write;
    assert(!skr_ld16_storage_ready(&storage, generation, base, 2 * CAP));
    storage.block[1].io = iso;
    SkrLd16Storage moved = storage;
    assert(!skr_ld16_storage_ready(&moved, generation, base, 2 * CAP));
    assert(!iso.write && !iso.flush);
    assert(skr_virtio_block_features(&storage.block[0]) == SKR_VIRTIO_BLOCK_F_FLUSH);
    assert(skr_virtio_block_features(&storage.block[1]) == SKR_VIRTIO_BLOCK_F_RO);
    assert(skr_virtio_block_capacity(&storage.block[1]) == DISK / 512);
    assert(!raw.write(iso.context, 0, data, 512) && !raw.flush(iso.context));
    assert(!raw.write(raw.context, DISK - 1, data, 2));
    assert(!iso.read(iso.context, UINT64_MAX, data, 2));
    assert(!raw.read(raw.context, 1, data, SIZE_MAX));
    assert(!raw.read(raw.context, 0, NULL, 1));
    assert(!raw.write(raw.context, 0, NULL, 1));
    assert(!raw.write(raw.context, 0, bounce[0], 1));
    assert(!iso.read(iso.context, 0, bounce[1] + CAP - 1, 2));
    assert(!raw.read(raw.context, 0, (uint8_t *)&storage, 1));
    assert(!mock.last && !storage.quarantined);
    assert(iso.read(iso.context, DISK - 1, data, 1) == 1 && data[0] == media[1][DISK - 1]);
}

static void ranges(void) {
    fresh();
    SkrVirtioBlockIo raw = storage.block[0].io, iso = storage.block[1].io;
    size_t n = 2 * CAP + 3;
    memcpy(expected, media[0], DISK);
    memcpy(expected + 511, data, n);
    assert(raw.write(raw.context, 511, data, n) == n);
    assert(!memcmp(expected, media[0], DISK));
    assert(mock.reads == 2 && mock.writes == 4 && mock.last == 6);
    assert(raw.flush(raw.context) && mock.flushes == 1);
    assert(iso.read(iso.context, 2047, data, n) == n);
    assert(!memcmp(data, media[1] + 2047, n) && mock.reads == 5);
    assert(raw.read(raw.context, 511, data, n) == n);
    assert(!memcmp(data, expected + 511, n) && mock.reads == 8);
    assert(mock.last == storage.sequence && !storage.quarantined);

    /* A virtually large RAW image with just its final sector resident. */
    storage = (SkrLd16Storage){0};
    mock = (struct Mock){.first_lba = UINT64_C(1) << 32};
    uint64_t end = (mock.first_lba + 1) * 512;
    assert(start(end, 1, 0));
    raw = storage.block[0].io;
    assert(raw.write(raw.context, end - 1, data, 1) == 1);
    assert(media[0][511] == data[0] && mock.reads == 1 && mock.writes == 1);
    assert(!raw.write(raw.context, end - 1, data, 2) && mock.last == 2);
}

/* VirtIO speaks 512-byte sectors even for an ISO backend. Deliberately
 * split a single sector across unaligned descriptor boundaries. */
static void virtio(void) {
    fresh();
    uint8_t header[16] = {1}, status = 0xff;
    header[8] = 5;
    uint32_t used;
    SkrVirtioSplitSegment seg[] = {
        {.readable = header, .length = 16},
        {.readable = data, .length = 17},
        {.readable = data + 17, .length = 495},
        {.writable = &status, .length = 1, .device_writable = 1}
    };
    assert(skr_virtio_block_request(&storage.block[0], seg, 4, &used) ==
           SKR_VIRTIO_SPLIT_COMPLETE);
    assert(!status && used == 1 && mock.flushes == 1);
    assert(!memcmp(media[0] + 5 * 512, data, 512));
    header[0] = 0;
    seg[1] = (SkrVirtioSplitSegment){.writable = data, .length = 17, .device_writable = 1};
    seg[2] = (SkrVirtioSplitSegment){.writable = data + 17, .length = 495, .device_writable = 1};
    assert(skr_virtio_block_request(&storage.block[1], seg, 4, &used) ==
           SKR_VIRTIO_SPLIT_COMPLETE);
    assert(!status && used == 513 && !memcmp(data, media[1] + 5 * 512, 512));
}

static void locked_out(void) {
    uint32_t last = mock.last;
    SkrVirtioBlockIo raw = storage.block[0].io, iso = storage.block[1].io;
    assert(storage.quarantined && !storage.busy && storage.sequence == last);
    assert(!raw.write(raw.context, 0, data, 1));
    assert(!raw.read(raw.context, 0, data, 1));
    assert(!iso.read(iso.context, 0, data, 1));
    assert(!raw.flush(raw.context) && mock.last == last);
    assert(!start(DISK, 1, DISK));
}

static void failures(void) {
    for (unsigned fault = 0; fault <= REENTER; ++fault) {
        fresh();
        mock.fail_at = 2;
        mock.fault = fault;
        SkrVirtioBlockIo iso = storage.block[1].io;
        memset(data, 0x5a, CAP + 1);
        assert(iso.read(iso.context, 0, data, CAP + 1) == CAP);
        assert(!memcmp(data, media[1], CAP) && data[CAP] == 0x5a);
        locked_out();
    }
    fresh();
    mock.fail_at = 1;
    mock.fault = BAD_DATA;
    SkrVirtioBlockIo raw = storage.block[0].io;
    assert(!raw.write(raw.context, 5, data, 2) && !mock.writes);
    locked_out();
    fresh();
    mock.fail_at = 2;
    mock.fault = TIMEOUT; /* The backend may have committed the second write. */
    assert(raw.write(raw.context, 0, data, CAP + 512) == CAP && mock.writes == 2);
    locked_out();
    fresh();
    mock.fail_at = 1;
    mock.fault = 13; /* Nonzero reply status with a valid CRC. */
    assert(!raw.flush(raw.context) && mock.flushes == 1);
    locked_out();
    fresh();
    storage.sequence = mock.last = UINT32_MAX - 2;
    assert(raw.flush(raw.context) && mock.last == UINT32_MAX - 1);
    assert(!raw.flush(raw.context) && mock.flushes == 1);
    locked_out();
    fresh();
    storage.sequence = mock.last = UINT32_MAX - 2;
    assert(!raw.write(raw.context, 1, data, 1) && !mock.reads);
    locked_out();
}

int main(void) {
    for (unsigned i = 0; i < DISK; ++i) {
        media[0][i] = (uint8_t)(i * 7 + i / 509);
        media[1][i] = (uint8_t)(i * 11 + i / 253);
        data[i] = (uint8_t)(i * 3 + i / 61);
    }
    boundaries();
    ranges();
    virtio();
    failures();
    puts("linux_direct16_storage: PASS (in-memory transport)");
    return 0;
}
