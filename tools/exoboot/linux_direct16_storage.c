/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "linux_direct16_storage.h"
#include "skrillex/linux_direct16.h"

#include <string.h>

enum { LD16_READ = 1, LD16_WRITE = 2, LD16_FLUSH = 3 };
enum { RAW_SECTOR = SKR_VIRTIO_BLOCK_SECTOR_SIZE, ISO_SECTOR = 2048 };

static int overlaps(const void *a, size_t size_a, const void *b, size_t size_b) {
    uintptr_t left = (uintptr_t)a, right = (uintptr_t)b;
    return left <= right ? right - left < size_a : left - right < size_b;
}

static int valid_span(const void *data, size_t size, const SkrLd16Storage *s) {
    return data && size && size <= UINTPTR_MAX - (uintptr_t)data &&
           !overlaps(data, size, s, sizeof(*s));
}

static int quarantine(SkrLd16Storage *s) {
    s->quarantined = 1;
    return 0;
}

static int begin(SkrLd16Port *port, int writing) {
    if (!port || !port->owner || port->device > 1) return 0;
    SkrLd16Storage *s = port->owner;
    if (s->quarantined || port != &s->port[port->device]) return 0;
    if (s->busy) return quarantine(s);
    const SkrVirtioBlock *block = &s->block[port->device];
    if (!block->size || (writing && (port->device || !block->io.write))) return 0;
    s->busy = 1;
    return 1;
}

static void put(uint8_t frame[64], unsigned index, uint32_t value) {
    skr_linux_direct16_store_le32(frame + 4 * index, value);
}

/* The only successful reply is fully determined by the request and, for a
 * read, the returned native sectors. Never take lengths from the reply. */
static int issue(SkrLd16Port *port, unsigned op, uint64_t lba, uint32_t count) {
    SkrLd16Storage *s = port->owner;
    if (s->sequence >= UINT32_MAX - 1u) return quarantine(s);
    uint32_t seq = ++s->sequence;
    uint32_t sector = port->device ? ISO_SECTOR : RAW_SECTOR;
    size_t bytes = count * sector;
    uint8_t *buffer = s->bounce[seq & 1u];
    uint8_t request[64] = {0}, reply[64] = {0}, expected[64];
    put(request, 0, UINT32_C(0x3153444c));
    put(request, 1, 1);
    skr_linux_direct16_store_le64(request + 8, s->generation);
    put(request, 4, seq);
    put(request, 5, op);
    put(request, 6, port->device);
    put(request, 7, seq & 1u);
    skr_linux_direct16_store_le64(request + 32, lba);
    put(request, 10, count);
    put(request, 11, sector);
    if (op == LD16_WRITE) put(request, 12, skr_linux_direct16_crc32c(buffer, bytes));
    uint32_t crc = skr_linux_direct16_crc32c(request, 60);
    put(request, 15, crc);

    memcpy(expected, request, sizeof(expected));
    put(expected, 0, UINT32_C(0x3152444c));
    put(expected, 14, crc);
    if (s->exchange(s->context, request, reply, buffer, SKR_LD16_BOUNCE_BYTES) != 1 ||
        s->quarantined)
        return quarantine(s);
    put(expected, 12, op == LD16_READ ? skr_linux_direct16_crc32c(buffer, bytes) : 0);
    put(expected, 15, skr_linux_direct16_crc32c(expected, 60));
    if (memcmp(expected, reply, sizeof(reply))) return quarantine(s);
    return 1;
}

static size_t transfer(SkrLd16Port *port, uint64_t offset, uint8_t *out,
                       const uint8_t *in, size_t size) {
    if (!begin(port, in != NULL)) return 0;
    SkrLd16Storage *s = port->owner;
    uint64_t limit = s->block[port->device].size;
    uint32_t sector = port->device ? ISO_SECTOR : RAW_SECTOR;
    const uint8_t *data = in ? in : out;
    if (offset > limit || size > limit - offset || !valid_span(data, size, s) ||
        overlaps(data, size, s->bounce[0], SKR_LD16_BOUNCE_BYTES) ||
        overlaps(data, size, s->bounce[1], SKR_LD16_BOUNCE_BYTES)) {
        s->busy = 0;
        return 0;
    }

    size_t done = 0;
    while (done < size) {
        uint64_t lba = offset / sector;
        size_t skip = offset % sector;
        size_t n = size - done;
        if (n > SKR_LD16_BOUNCE_BYTES - skip) n = SKR_LD16_BOUNCE_BYTES - skip;
        if (out) {
            uint32_t count = (uint32_t)((skip + n + sector - 1u) / sector);
            if (!issue(port, LD16_READ, lba, count)) break;
            memcpy(out + done, s->bounce[s->sequence & 1u] + skip, n);
        } else {
            /* Only the two boundary sectors can need read/modify/write.
             * Each new frame, including the write, uses the other buffer. */
            int partial = skip || n < sector;
            uint32_t frames = partial ? 2u : 1u;
            if (s->sequence > UINT32_MAX - 1u - frames) {
                quarantine(s);
                break;
            }
            if (partial) {
                if (n > sector - skip) n = sector - skip;
                if (!issue(port, LD16_READ, lba, 1)) break;
            } else {
                n -= n % sector;
            }
            uint8_t *buffer = s->bounce[(s->sequence + 1u) & 1u];
            if (partial) memcpy(buffer, s->bounce[s->sequence & 1u], sector);
            memcpy(buffer + skip, in + done, n);
            if (!issue(port, LD16_WRITE, lba, partial ? 1u : (uint32_t)(n / sector)))
                break;
        }
        done += n;
        offset += n;
    }
    s->busy = 0;
    return done;
}

static size_t read_bytes(void *context, uint64_t offset, uint8_t *out, size_t size) {
    return transfer(context, offset, out, NULL, size);
}

static size_t write_bytes(void *context, uint64_t offset, const uint8_t *in, size_t size) {
    return transfer(context, offset, NULL, in, size);
}

static int flush(void *context) {
    SkrLd16Port *port = context;
    if (!begin(port, 1)) return 0;
    int ok = issue(port, LD16_FLUSH, 0, 0);
    port->owner->busy = 0;
    return ok;
}

int skr_ld16_storage_init(SkrLd16Storage *s, uint64_t generation,
                          uint64_t raw_bytes, int raw_writable, uint64_t iso_bytes,
                          uint8_t *bounce0, uint8_t *bounce1, size_t capacity,
                          SkrLd16Exchange exchange, void *context) {
    if (!s || s->generation || s->sequence || s->busy || s->quarantined ||
        !generation || !exchange ||
        !raw_bytes || raw_bytes % RAW_SECTOR || iso_bytes % ISO_SECTOR ||
        (raw_writable != 0 && raw_writable != 1) || capacity < SKR_LD16_BOUNCE_BYTES ||
        !valid_span(bounce0, SKR_LD16_BOUNCE_BYTES, s) ||
        !valid_span(bounce1, SKR_LD16_BOUNCE_BYTES, s) ||
        overlaps(bounce0, SKR_LD16_BOUNCE_BYTES, bounce1, SKR_LD16_BOUNCE_BYTES))
        return 0;
    SkrLd16Storage next = {
        .port = {{s, 0}, {s, 1}}, .exchange = exchange, .context = context,
        .bounce = {bounce0, bounce1}, .generation = generation
    };
    for (unsigned d = 0; d < (iso_bytes ? 2u : 1u); ++d) {
        SkrVirtioBlockIo io = {.context = &s->port[d], .read = read_bytes};
        if (!d && raw_writable) {
            io.write = write_bytes;
            io.flush = flush;
        }
        if (!skr_virtio_block_init_io(&next.block[d], io, d ? iso_bytes : raw_bytes))
            return 0;
    }
    *s = next;
    return 1;
}

int skr_ld16_storage_ready(const SkrLd16Storage *s, uint64_t generation,
                           uintptr_t base, size_t bytes) {
    const size_t n = SKR_LD16_BOUNCE_BYTES;
    if (!s || !generation || generation != s->generation || !s->exchange ||
        s->busy || s->sequence || s->quarantined || !s->block[0].size ||
        !base || bytes < 2 * n || bytes > UINTPTR_MAX - base ||
        overlaps(s->bounce[0], n, s->bounce[1], n)) return 0;
    for (unsigned d = 0; d < 2; ++d) {
        uintptr_t address = (uintptr_t)s->bounce[d];
        const SkrVirtioBlock *block = &s->block[d];
        if (address < base || address - base > bytes - n ||
            !valid_span(s->bounce[d], n, s)) return 0;
        if (!block->size) continue;
        if (block->size % (d ? ISO_SECTOR : RAW_SECTOR) || block->image ||
            s->port[d].owner != s || s->port[d].device != d ||
            block->io.context != &s->port[d] || block->io.read != read_bytes ||
            ((block->io.write || block->io.flush) &&
             (d || block->io.write != write_bytes || block->io.flush != flush)))
            return 0;
    }
    return 1;
}
