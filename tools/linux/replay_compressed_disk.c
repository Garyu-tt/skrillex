/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _FILE_OFFSET_BITS 64
#include "replay_compressed_disk.h"

/* The existing hosted Zstd build already supplies the native static library.
 * Ordinary RAW builds retain their dependency-free path. */
#ifdef SKR_REPLAY_KERNEL_ZSTD
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include "replay_disk_file.h"
#include "../../source/linux_direct_sha256.h"
#include <stdlib.h>
#include <string.h>

enum { BASE_HEADER = 160, INDEX_ENTRY = 48, COW_HEADER = 192,
       MAP_HEADER = 64, COMPRESSED_MAX = REPLAY_COMPRESSED_CHUNK + 1024,
       DECODER_MAX = 512 * 1024, MIB = 1024 * 1024 };

struct ReplayCompressedDisk {
    int base_fd, cow_fd;
    struct stat base_identity;
    uint64_t logical, base_bytes, count, index_bytes;
    uint64_t cow_bytes, cow_limit, slots, map_bytes, data_offset;
    uint64_t used, generation;
    unsigned active_map, map_dirty, cache_valid;
    uint64_t cache_index;
    uint8_t original_sha[32], header_sha[32];
    uint8_t *index, *map_wire;
    uint32_t *map;
    void *decoder_workspace;
    size_t decoder_bytes;
    ZSTD_DCtx *decoder;
    uint8_t compressed[COMPRESSED_MAX];
    uint8_t cache[REPLAY_COMPRESSED_CHUNK];
    uint8_t scratch[REPLAY_COMPRESSED_CHUNK];
};

static uint64_t le(const uint8_t *p, unsigned n) {
    uint64_t value = 0;
    for (unsigned i = 0; i < n; ++i) value |= (uint64_t)p[i] << (8 * i);
    return value;
}
static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static void digest(const uint8_t *bytes, size_t size, uint8_t out[32]) {
    uint32_t words[8];
    sha256(bytes, size, words);
    for (unsigned i = 0; i < 32; ++i) out[i] = (uint8_t)(words[i / 4] >> (24 - 8 * (i % 4)));
}
static int hash_matches(const uint8_t *bytes, size_t size, const uint8_t expected[32]) {
    uint8_t actual[32];
    digest(bytes, size, actual);
    return !memcmp(actual, expected, sizeof actual);
}
static int zero(const uint8_t *bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) if (bytes[i]) return 0;
    return 1;
}
static size_t read_at(int fd, uint64_t offset, uint8_t *bytes, size_t size) {
    size_t done = 0;
    while (done < size) {
        ssize_t n = pread(fd, bytes + done, size - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = EIO; break; }
        done += (size_t)n;
    }
    return done;
}
static size_t write_at(int fd, uint64_t offset, const uint8_t *bytes, size_t size) {
    size_t done = 0;
    while (done < size) {
        ssize_t n = pwrite(fd, bytes + done, size - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = EIO; break; }
        done += (size_t)n;
    }
    return done;
}
static int sync_fd(int fd) {
    while (fdatasync(fd)) if (errno != EINTR) return 0;
    return 1;
}
static uint64_t round_page(uint64_t bytes) { return (bytes + 4095) & ~UINT64_C(4095); }
static size_t chunk_size(const ReplayCompressedDisk *d, uint64_t i) {
    uint64_t left = d->logical - i * REPLAY_COMPRESSED_CHUNK;
    return left < REPLAY_COMPRESSED_CHUNK ? (size_t)left : REPLAY_COMPRESSED_CHUNK;
}
static int files_stable(const ReplayCompressedDisk *d) {
    struct stat st;
    if (fstat(d->base_fd, &st)) return 0;
    const struct stat *old = &d->base_identity;
    if (st.st_size != old->st_size || st.st_dev != old->st_dev || st.st_ino != old->st_ino ||
        st.st_mtim.tv_sec != old->st_mtim.tv_sec || st.st_mtim.tv_nsec != old->st_mtim.tv_nsec ||
        st.st_ctim.tv_sec != old->st_ctim.tv_sec || st.st_ctim.tv_nsec != old->st_ctim.tv_nsec) {
        errno = EIO;
        return 0;
    }
    if (d->cow_fd >= 0) {
        if (fstat(d->cow_fd, &st)) return 0;
        if (st.st_size < 0 || (uint64_t)st.st_size != d->cow_bytes) { errno = EIO; return 0; }
    }
    return 1;
}

static int open_base(ReplayCompressedDisk *d, const char *path) {
    d->base_fd = replay_disk_file_open(path, 0, 1, &d->base_bytes);
    if (d->base_fd < 0 || fstat(d->base_fd, &d->base_identity)) return 0;
    uint8_t h[BASE_HEADER];
    if (read_at(d->base_fd, 0, h, sizeof h) != sizeof h) return 0;
    if (memcmp(h, "SKRZBLK1", 8) || le(h + 8, 4) != 1 || le(h + 12, 4) != BASE_HEADER ||
        le(h + 16, 4) != REPLAY_COMPRESSED_CHUNK || le(h + 20, 4) ||
        !hash_matches(h, 128, h + 128)) return 0;
    d->logical = le(h + 24, 8);
    d->count = le(h + 32, 8);
    d->index_bytes = le(h + 40, 8);
    if (!d->logical || d->logical > REPLAY_COMPRESSED_MAX_IMAGE || d->logical % 512 ||
        d->count != (d->logical + REPLAY_COMPRESSED_CHUNK - 1) / REPLAY_COMPRESSED_CHUNK ||
        d->index_bytes != d->count * INDEX_ENTRY || d->index_bytes > SIZE_MAX ||
        le(h + 48, 8) != BASE_HEADER + d->index_bytes || le(h + 56, 8) != d->base_bytes ||
        BASE_HEADER + d->index_bytes > d->base_bytes) return 0;
    d->index = malloc((size_t)d->index_bytes);
    if (!d->index || read_at(d->base_fd, BASE_HEADER, d->index, (size_t)d->index_bytes) != d->index_bytes ||
        !hash_matches(d->index, (size_t)d->index_bytes, h + 96)) return 0;
    memcpy(d->original_sha, h + 64, 32);
    memcpy(d->header_sha, h + 128, 32);
    uint8_t zero_full[32], zero_tail[32];
    digest(d->scratch, sizeof d->scratch, zero_full);
    digest(d->scratch, chunk_size(d, d->count - 1), zero_tail);
    uint64_t next = BASE_HEADER + d->index_bytes;
    for (uint64_t i = 0; i < d->count; ++i) {
        const uint8_t *entry = d->index + i * INDEX_ENTRY;
        uint64_t offset = le(entry, 8), size = le(entry + 8, 4);
        if (le(entry + 12, 4) != chunk_size(d, i)) return 0;
        if (!size) {
            if (offset || memcmp(entry + 16, i + 1 == d->count ? zero_tail : zero_full, 32)) return 0;
        } else {
            if (offset != next || size > COMPRESSED_MAX || size > d->base_bytes - next) return 0;
            next += size;
        }
    }
    if (next != d->base_bytes) return 0;
    d->decoder_bytes = ZSTD_estimateDCtxSize();
    if (!d->decoder_bytes || d->decoder_bytes > DECODER_MAX) return 0;
    d->decoder_workspace = malloc(d->decoder_bytes);
    if (!d->decoder_workspace) return 0;
    d->decoder = ZSTD_initStaticDCtx(d->decoder_workspace, d->decoder_bytes);
    return d->decoder && files_stable(d);
}

static int base_chunk(ReplayCompressedDisk *d, uint64_t i) {
    if (d->cache_valid && d->cache_index == i) return 1;
    const uint8_t *entry = d->index + i * INDEX_ENTRY;
    size_t size = (size_t)le(entry + 8, 4), raw = chunk_size(d, i);
    /* A failed decode must never leave the old cache key on overwritten bytes. */
    d->cache_valid = 0;
    if (!size) memset(d->cache, 0, raw);
    else {
        if (read_at(d->base_fd, le(entry, 8), d->compressed, size) != size) return 0;
        ZSTD_frameHeader frame;
        if (ZSTD_getFrameHeader(&frame, d->compressed, size) != 0 || frame.frameType != ZSTD_frame ||
            frame.dictID || frame.windowSize > REPLAY_COMPRESSED_CHUNK || frame.frameContentSize != raw ||
            ZSTD_findFrameCompressedSize(d->compressed, size) != size) { errno = EILSEQ; return 0; }
        size_t decoded = ZSTD_decompressDCtx(d->decoder, d->cache, raw, d->compressed, size);
        if (ZSTD_isError(decoded) || decoded != raw || !hash_matches(d->cache, raw, entry + 16)) {
            errno = EILSEQ;
            return 0;
        }
    }
    d->cache_index = i;
    d->cache_valid = 1;
    return 1;
}

static void map_snapshot(ReplayCompressedDisk *d, uint64_t generation) {
    memset(d->map_wire, 0, (size_t)d->map_bytes);
    memcpy(d->map_wire, "SKRMAP01", 8);
    put(d->map_wire + 8, generation, 8);
    put(d->map_wire + 16, d->used, 8);
    put(d->map_wire + 24, d->count, 8);
    for (uint64_t i = 0; i < d->count; ++i) put(d->map_wire + MAP_HEADER + i * 4, d->map[i], 4);
    digest(d->map_wire, (size_t)d->map_bytes, d->map_wire + 32);
}

static int valid_snapshot(ReplayCompressedDisk *d) {
    uint8_t expected[32], actual[32];
    memcpy(expected, d->map_wire + 32, 32);
    memset(d->map_wire + 32, 0, 32);
    digest(d->map_wire, (size_t)d->map_bytes, actual);
    memcpy(d->map_wire + 32, expected, 32);
    uint64_t used = le(d->map_wire + 16, 8);
    if (memcmp(expected, actual, 32) || memcmp(d->map_wire, "SKRMAP01", 8) ||
        !le(d->map_wire + 8, 8) || used > d->slots || le(d->map_wire + 24, 8) != d->count ||
        !zero(d->map_wire + MAP_HEADER + d->count * 4,
              (size_t)(d->map_bytes - MAP_HEADER - d->count * 4))) return 0;
    uint8_t *seen = calloc((size_t)d->slots, 1);
    if (!seen) return 0;
    uint64_t found = 0;
    int valid = 1;
    for (uint64_t i = 0; i < d->count; ++i) {
        uint64_t slot = le(d->map_wire + MAP_HEADER + i * 4, 4);
        if (slot > used || (slot && seen[slot - 1])) { valid = 0; break; }
        if (slot) { seen[slot - 1] = 1; ++found; }
    }
    free(seen);
    return valid && found == used;
}

static int open_cow(ReplayCompressedDisk *d, const char *path, uint64_t limit) {
    if (limit < MIB || limit > REPLAY_COW_MAX_BYTES || limit % MIB) return 0;
    d->cow_limit = limit;
    d->map_bytes = round_page(MAP_HEADER + d->count * 4);
    d->data_offset = round_page(COW_HEADER + 2 * d->map_bytes);
    if (limit <= d->data_offset) return 0;
    d->slots = (limit - d->data_offset) / REPLAY_COMPRESSED_CHUNK;
    if (!d->slots) return 0;
    d->cow_bytes = d->data_offset + d->slots * REPLAY_COMPRESSED_CHUNK;
    d->map = calloc((size_t)d->count, sizeof *d->map);
    d->map_wire = malloc((size_t)d->map_bytes);
    if (!d->map || !d->map_wire) return 0;
    uint64_t existing = 0;
    d->cow_fd = replay_disk_file_open(path, 1, 1, &existing);
    int created = 0;
    if (d->cow_fd < 0 && errno == ENOENT) {
        d->cow_fd = replay_disk_file_create(path);
        created = d->cow_fd >= 0;
    }
    if (d->cow_fd < 0) return 0;
    struct stat st;
    if (fstat(d->cow_fd, &st) || (st.st_dev == d->base_identity.st_dev && st.st_ino == d->base_identity.st_ino)) return 0;
    uint8_t h[COW_HEADER] = {0};
    memcpy(h, "SKRCOW01", 8);
    put(h + 8, 1, 4); put(h + 12, COW_HEADER, 4); put(h + 16, REPLAY_COMPRESSED_CHUNK, 4);
    put(h + 24, d->logical, 8); put(h + 32, d->count, 8); put(h + 40, limit, 8);
    put(h + 48, d->slots, 8); put(h + 56, d->map_bytes, 8); put(h + 64, d->data_offset, 8);
    memcpy(h + 72, d->original_sha, 32); memcpy(h + 104, d->header_sha, 32);
    digest(h, 160, h + 160);
    if (created) {
        d->generation = 1;
        map_snapshot(d, 1);
        if (ftruncate(d->cow_fd, (off_t)d->cow_bytes) ||
            write_at(d->cow_fd, 0, h, sizeof h) != sizeof h ||
            write_at(d->cow_fd, COW_HEADER, d->map_wire, (size_t)d->map_bytes) != d->map_bytes ||
            !sync_fd(d->cow_fd)) return 0;
    } else {
        uint8_t actual[COW_HEADER];
        if (existing != d->cow_bytes || read_at(d->cow_fd, 0, actual, sizeof actual) != sizeof actual ||
            memcmp(h, actual, sizeof h)) return 0;
        for (unsigned copy = 0; copy < 2; ++copy) {
            if (read_at(d->cow_fd, COW_HEADER + copy * d->map_bytes,
                        d->map_wire, (size_t)d->map_bytes) != d->map_bytes || !valid_snapshot(d)) continue;
            uint64_t generation = le(d->map_wire + 8, 8), used = le(d->map_wire + 16, 8);
            if (generation == d->generation) {
                if (used != d->used) return 0;
                for (uint64_t i = 0; i < d->count; ++i)
                    if (d->map[i] != le(d->map_wire + MAP_HEADER + i * 4, 4)) return 0;
            } else if (generation > d->generation) {
                d->generation = generation; d->used = used; d->active_map = copy;
                for (uint64_t i = 0; i < d->count; ++i)
                    d->map[i] = (uint32_t)le(d->map_wire + MAP_HEADER + i * 4, 4);
            }
        }
        if (!d->generation) return 0;
    }
    uint64_t padding_at = COW_HEADER + 2 * d->map_bytes;
    size_t padding = (size_t)(d->data_offset - padding_at);
    if (padding && (read_at(d->cow_fd, padding_at, d->scratch, padding) != padding ||
                    !zero(d->scratch, padding))) return 0;
    return files_stable(d);
}

ReplayCompressedDisk *replay_compressed_disk_open(const char *base, const char *cow,
    uint64_t limit, uint64_t *logical_size, int *primary_fd) {
    if (!base || !*base || !logical_size || !primary_fd || (!!cow != !!limit) ||
        (cow && !*cow)) { errno = EINVAL; return NULL; }
    ReplayCompressedDisk *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->base_fd = d->cow_fd = -1;
    if (!open_base(d, base) || (cow && !open_cow(d, cow, limit))) {
        int err = errno ? errno : EILSEQ;
        replay_compressed_disk_close(d);
        errno = err;
        return NULL;
    }
    *logical_size = d->logical;
    *primary_fd = d->cow_fd >= 0 ? d->cow_fd : d->base_fd;
    return d;
}

static int valid_range(ReplayCompressedDisk *d, uint64_t offset, size_t size) {
    if (!d || offset > d->logical || size > d->logical - offset) { errno = EINVAL; return 0; }
    return files_stable(d);
}

size_t replay_compressed_disk_read(ReplayCompressedDisk *d, uint64_t offset,
                                   uint8_t *bytes, size_t size) {
    if ((!bytes && size) || !valid_range(d, offset, size)) return 0;
    size_t done = 0;
    while (done < size) {
        uint64_t i = offset / REPLAY_COMPRESSED_CHUNK;
        size_t local = (size_t)(offset % REPLAY_COMPRESSED_CHUNK);
        size_t part = REPLAY_COMPRESSED_CHUNK - local;
        if (part > size - done) part = size - done;
        if (d->map && d->map[i]) {
            uint64_t at = d->data_offset + ((uint64_t)d->map[i] - 1) * REPLAY_COMPRESSED_CHUNK + local;
            size_t got = read_at(d->cow_fd, at, bytes + done, part);
            done += got;
            if (got != part) break;
        } else {
            if (!base_chunk(d, i)) break;
            memcpy(bytes + done, d->cache + local, part);
            done += part;
        }
        offset += part;
    }
    return done;
}

size_t replay_compressed_disk_write(ReplayCompressedDisk *d, uint64_t offset,
                                    const uint8_t *bytes, size_t size) {
    if (!d || d->cow_fd < 0) { errno = EROFS; return 0; }
    if ((!bytes && size) || !valid_range(d, offset, size) || !size) return 0;
    uint64_t needed = 0, first = offset / REPLAY_COMPRESSED_CHUNK;
    uint64_t last = (offset + size - 1) / REPLAY_COMPRESSED_CHUNK;
    for (uint64_t i = first; i <= last; ++i) needed += !d->map[i];
    if (needed > d->slots - d->used) { errno = ENOSPC; return 0; }
    size_t done = 0;
    while (done < size) {
        uint64_t i = offset / REPLAY_COMPRESSED_CHUNK;
        size_t local = (size_t)(offset % REPLAY_COMPRESSED_CHUNK);
        size_t part = REPLAY_COMPRESSED_CHUNK - local;
        if (part > size - done) part = size - done;
        if (d->map[i]) {
            uint64_t at = d->data_offset + ((uint64_t)d->map[i] - 1) * REPLAY_COMPRESSED_CHUNK + local;
            size_t written = write_at(d->cow_fd, at, bytes + done, part);
            done += written;
            if (written != part) break;
        } else {
            if (!base_chunk(d, i)) break;
            memset(d->scratch, 0, sizeof d->scratch);
            memcpy(d->scratch, d->cache, chunk_size(d, i));
            memcpy(d->scratch + local, bytes + done, part);
            if (write_at(d->cow_fd, d->data_offset + d->used * REPLAY_COMPRESSED_CHUNK,
                         d->scratch, sizeof d->scratch) != sizeof d->scratch) break;
            d->map[i] = (uint32_t)++d->used;
            d->map_dirty = 1;
            done += part;
        }
        offset += part;
    }
    return done;
}

int replay_compressed_disk_flush(ReplayCompressedDisk *d) {
    if (!d || d->cow_fd < 0) { errno = EROFS; return 0; }
    if (!files_stable(d) || !sync_fd(d->cow_fd)) return 0;
    if (!d->map_dirty) return 1;
    if (d->generation == UINT64_MAX) { errno = EOVERFLOW; return 0; }
    unsigned next = d->active_map ^ 1u;
    map_snapshot(d, d->generation + 1);
    if (write_at(d->cow_fd, COW_HEADER + next * d->map_bytes,
                 d->map_wire, (size_t)d->map_bytes) != d->map_bytes || !sync_fd(d->cow_fd)) return 0;
    ++d->generation; d->active_map = next; d->map_dirty = 0;
    return 1;
}

int replay_compressed_disk_close(ReplayCompressedDisk *d) {
    if (!d) return 1;
    int ok = 1;
    if (d->cow_fd >= 0 && close(d->cow_fd)) ok = 0;
    if (d->base_fd >= 0 && close(d->base_fd)) ok = 0;
    free(d->index); free(d->map); free(d->map_wire); free(d->decoder_workspace); free(d);
    return ok;
}

void replay_compressed_disk_info(const ReplayCompressedDisk *d, ReplayCompressedDiskInfo *info) {
    if (!d || !info) return;
    *info = (ReplayCompressedDiskInfo){.logical_bytes = d->logical, .compressed_bytes = d->base_bytes,
        .overlay_bytes = d->cow_bytes, .overlay_limit = d->cow_limit, .dirty_chunks = d->used,
        .slot_count = d->slots, .generation = d->generation,
        .memory_bytes = sizeof *d + (size_t)d->index_bytes + d->decoder_bytes +
                        (d->map ? (size_t)(d->count * 4 + d->map_bytes) : 0)};
    memcpy(info->original_sha256, d->original_sha, 32);
    memcpy(info->base_header_sha256, d->header_sha, 32);
}
#endif
