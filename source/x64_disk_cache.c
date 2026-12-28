/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * File: header, then records appended one after another.
 * Record: RecordHead, matched guest bytes, SkrX64LiftResult, AArch64 code,
 * padded to 8 bytes.
 *
 * The file is mapped read-only and never executable. New records are buffered
 * and appended with one write per buffer. A record is checksummed in full the
 * first time it is used; a torn tail is cut off at the next open.
 */
#if !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "x64_disk_cache_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    FORMAT = 4, /* 2: translated code tests USIR_TLB_TAG; 3: group_addend;
                 * 4: blocks leave exited and exception to static_enter */
    RECORD_MAGIC = 0x4b4c4253, /* "SBLK" */
    BUCKETS = 1 << 16,
    BUFFER_BYTES = 256 * 1024,
    MAX_CODE = 64 * 1024,
    MAX_MATCH = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15,
    CHAIN_LIMIT = 16,
};

typedef struct FileHead {
    char magic[8];
    uint32_t format, lift_size;
    uint64_t build;
    uint64_t check;
} FileHead;

typedef struct RecordHead {
    uint32_t magic, total; /* total: whole record including padding */
    uint64_t pc;
    uint64_t body_check;   /* bytes, lift and code */
    uint32_t code_size, stored_available, limit;
    uint16_t match;        /* guest bytes to compare */
    uint8_t system, exact; /* exact: available must equal stored_available */
    uint64_t head_check;   /* every field above */
} RecordHead;

typedef struct Node {
    uint32_t offset, next; /* next: node index + 1, newest first */
    uint8_t verified, used;
} Node;

static struct Cache {
    int fd;
    char *path;
    const uint8_t *map;
    size_t max_bytes, flushed, buffered;
    uint8_t *buffer;
    uint32_t *buckets;
    Node *nodes;
    size_t node_count, node_capacity;
    int rejected_full;
    SkrX64DiskCacheStats stats;
} cache = {.fd = -1};

static unsigned char cache_busy;

static uint64_t mix(uint64_t hash, const void *data, size_t size) {
    const uint8_t *bytes = data;
    for (; size >= 8; bytes += 8, size -= 8) {
        uint64_t word;
        memcpy(&word, bytes, 8);
        hash = (hash ^ word) * UINT64_C(0x100000001b3);
        hash ^= hash >> 29;
    }
    for (; size; ++bytes, --size) hash = (hash ^ *bytes) * UINT64_C(0x100000001b3);
    return hash ^ (hash >> 32);
}

#define CHECK_SEED UINT64_C(0xcbf29ce484222325)

/* Identifies the translator: the running binary itself, so that any change to
 * the decoder, lifter, emitter or their build flags discards the file. */
static int binary_identity(uint64_t *identity) {
    const int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    uint8_t chunk[16384];
    uint64_t hash = CHECK_SEED;
    size_t fill = 0, total = 0;
    for (;;) {
        const ssize_t got = read(fd, chunk + fill, sizeof chunk - fill);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { close(fd); return 0; }
        fill += (size_t)got;
        total += (size_t)got;
        if (fill == sizeof chunk || !got) {
            hash = mix(hash, chunk, fill);
            fill = 0;
        }
        if (!got) break;
    }
    close(fd);
    *identity = mix(hash, &total, sizeof total);
    return total != 0;
}

static int write_all(int fd, const uint8_t *data, size_t size, size_t offset) {
    while (size) {
        const ssize_t done = pwrite(fd, data, size, (off_t)offset);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return 0;
        data += done;
        offset += (size_t)done;
        size -= (size_t)done;
    }
    return 1;
}

static size_t bucket_of(uint64_t pc, unsigned system) {
    return (size_t)(((pc ^ system) * UINT64_C(0x9e3779b97f4a7c15)) >> 48) & (BUCKETS - 1);
}

static const uint8_t *record_at(uint32_t offset) {
    return offset < cache.flushed ? cache.map + offset
                                  : cache.buffer + (offset - cache.flushed);
}

static int remember(uint32_t offset, uint64_t pc, unsigned system, int fresh) {
    if (cache.node_count == cache.node_capacity) {
        const size_t capacity = cache.node_capacity ? cache.node_capacity * 2 : 4096;
        Node *nodes = realloc(cache.nodes, capacity * sizeof *nodes);
        if (!nodes) return 0;
        cache.nodes = nodes;
        cache.node_capacity = capacity;
    }
    const size_t bucket = bucket_of(pc, system);
    cache.nodes[cache.node_count] =
        (Node){.offset = offset, .next = cache.buckets[bucket], .verified = fresh, .used = fresh};
    cache.buckets[bucket] = (uint32_t)++cache.node_count;
    return 1;
}

static uint64_t head_checksum(const RecordHead *head) {
    return mix(CHECK_SEED, head, offsetof(RecordHead, head_check));
}

static size_t record_size(size_t match, size_t code_size) {
    return (sizeof(RecordHead) + match + sizeof(SkrX64LiftResult) + code_size + 7u) &
           ~(size_t)7u;
}

static int head_is_valid(const RecordHead *head, size_t room) {
    return head->magic == RECORD_MAGIC && head->head_check == head_checksum(head) &&
           head->code_size && head->code_size <= MAX_CODE && !(head->code_size % 4) &&
           head->match && head->match <= MAX_MATCH &&
           head->match <= head->stored_available && head->total <= room &&
           head->total == record_size(head->match, head->code_size);
}

static void release(void) {
    if (cache.map) munmap((void *)cache.map, cache.max_bytes);
    if (cache.fd >= 0) close(cache.fd); /* also drops the lock */
    free(cache.path);
    free(cache.buffer);
    free(cache.buckets);
    free(cache.nodes);
    const SkrX64DiskCacheStats stats = cache.stats;
    cache = (struct Cache){.fd = -1, .stats = stats};
}

static int start_file(uint64_t build) {
    FileHead head = {.magic = "SKRDBT", .format = FORMAT,
                     .lift_size = sizeof(SkrX64LiftResult), .build = build};
    head.check = mix(CHECK_SEED, &head, offsetof(FileHead, check));
    if (ftruncate(cache.fd, 0) || !write_all(cache.fd, (const uint8_t *)&head, sizeof head, 0))
        return 0;
    cache.flushed = sizeof head;
    return 1;
}

static int load_file(uint64_t build, size_t size) {
    FileHead head;
    if (size < sizeof head || size > cache.max_bytes) return start_file(build);
    memcpy(&head, cache.map, sizeof head);
    if (memcmp(head.magic, "SKRDBT\0", 8) || head.format != FORMAT ||
        head.lift_size != sizeof(SkrX64LiftResult) || head.build != build ||
        head.check != mix(CHECK_SEED, &head, offsetof(FileHead, check)))
        return start_file(build);
    size_t offset = sizeof head;
    while (size - offset >= sizeof(RecordHead)) {
        RecordHead record;
        memcpy(&record, cache.map + offset, sizeof record);
        if (!head_is_valid(&record, size - offset)) break;
        if (!remember((uint32_t)offset, record.pc, record.system, 0)) return 0;
        ++cache.stats.loaded;
        offset += record.total;
    }
    if (offset != size && ftruncate(cache.fd, (off_t)offset)) return 0;
    cache.flushed = offset;
    return 1;
}

static void close_at_exit(void) { skr_x64_disk_cache_close(); }

int skr_x64_disk_cache_open(const char *path, size_t max_bytes) {
    static int registered;
    if (!path || !*path || max_bytes < BUFFER_BYTES || max_bytes > UINT32_MAX ||
        __atomic_exchange_n(&cache_busy, 1, __ATOMIC_ACQUIRE))
        return 0;
    int ok = 0;
    uint64_t build = 0;
    struct stat status;
    if (cache.fd >= 0) goto out; /* already open */
    memset(&cache.stats, 0, sizeof cache.stats);
    if (!binary_identity(&build)) goto out;
    cache.fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (cache.fd < 0) goto out;
    if (fstat(cache.fd, &status) || !S_ISREG(status.st_mode) || status.st_uid != geteuid() ||
        (status.st_mode & 022) || flock(cache.fd, LOCK_EX | LOCK_NB))
        goto fail;
    cache.max_bytes = max_bytes;
    cache.path = strdup(path);
    cache.buffer = malloc(BUFFER_BYTES);
    cache.buckets = calloc(BUCKETS, sizeof *cache.buckets);
    /* Pages past the end of the file are only read after they are written. */
    void *map = mmap(NULL, max_bytes, PROT_READ, MAP_SHARED, cache.fd, 0);
    if (map == MAP_FAILED) goto fail;
    cache.map = map;
    if (!cache.path || !cache.buffer || !cache.buckets ||
        !load_file(build, (size_t)status.st_size))
        goto fail;
    cache.stats.bytes = cache.flushed;
    if (!registered) registered = !atexit(close_at_exit);
    ok = 1;
    goto out;
fail:
    release();
out:
    __atomic_store_n(&cache_busy, 0, __ATOMIC_RELEASE);
    return ok;
}

/* Returns 0 and disables the cache when the file cannot be written. */
static int flush_locked(void) {
    if (!cache.buffered) return 1;
    if (!write_all(cache.fd, cache.buffer, cache.buffered, cache.flushed)) {
        /* Never leave the index pointing at records that are not there. */
        if (ftruncate(cache.fd, (off_t)cache.flushed)) { /* cut off at next open */ }
        release();
        return 0;
    }
    cache.flushed += cache.buffered;
    cache.buffered = 0;
    return 1;
}

void skr_x64_disk_cache_flush(void) {
    if (__atomic_exchange_n(&cache_busy, 1, __ATOMIC_ACQUIRE)) return;
    if (cache.fd >= 0) (void)flush_locked();
    __atomic_store_n(&cache_busy, 0, __ATOMIC_RELEASE);
}

/* Rewrite with the records this run used, through a temporary file. */
static void compact_locked(void) {
    size_t unused = 0;
    for (size_t i = 0; i < cache.node_count; ++i) unused += !cache.nodes[i].used;
    if (!unused) return; /* everything is in use: a rewrite frees nothing */
    const size_t length = strlen(cache.path) + 8;
    char *temporary = malloc(length);
    if (!temporary) return;
    snprintf(temporary, length, "%s.tmp", cache.path);
    (void)unlink(temporary);
    const int fd = open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0) {
        size_t offset = sizeof(FileHead);
        int ok = write_all(fd, cache.map, offset, 0);
        /* Oldest first, so the newest still comes first in its chain. */
        for (size_t i = 0; ok && i < cache.node_count; ++i) {
            if (!cache.nodes[i].used) continue;
            const uint8_t *record = cache.map + cache.nodes[i].offset;
            RecordHead head;
            memcpy(&head, record, sizeof head);
            ok = write_all(fd, record, head.total, offset);
            offset += head.total;
        }
        ok = !fsync(fd) && ok;
        ok = !close(fd) && ok;
        if (!ok || rename(temporary, cache.path)) (void)unlink(temporary);
    }
    free(temporary);
}

void skr_x64_disk_cache_close(void) {
    if (__atomic_exchange_n(&cache_busy, 1, __ATOMIC_ACQUIRE)) return;
    if (cache.fd >= 0 && flush_locked()) {
        if (cache.rejected_full) compact_locked();
        else (void)fdatasync(cache.fd);
        release();
    }
    __atomic_store_n(&cache_busy, 0, __ATOMIC_RELEASE);
}

void skr_x64_disk_cache_stats(SkrX64DiskCacheStats *stats) {
    if (stats) *stats = cache.stats;
}

/* How many guest bytes identify this translation, and whether the number of
 * available bytes must also repeat. Endings that looked no further than the
 * consumed bytes are matched by them alone (the rules of the RAM cache). */
static size_t match_size(const SkrX64LiftResult *lift, size_t available, size_t limit,
                         int *exact) {
    const size_t consumed = lift->bytes_consumed;
    *exact = 0;
    switch (lift->end) {
    case SKR_X64_LIFT_DIRECT_BRANCH:
    case SKR_X64_LIFT_CONDITIONAL_BRANCH:
    case SKR_X64_LIFT_RETURN:
    case SKR_X64_LIFT_MEMORY_INSTRUCTION:
    case SKR_X64_LIFT_INSTRUCTION_LIMIT:
        return consumed;
    case SKR_X64_LIFT_MEMORY_BOUNDARY:
        /* Stopped before a decoded memory instruction: compare it too. */
        if (!lift->needs_more && lift->stop_offset == consumed &&
            lift->instruction_count < limit && available - consumed >= 15)
            return consumed + 15;
        break;
    default:
        break;
    }
    *exact = 1;
    return available;
}

static int lift_is_plausible(const SkrX64LiftResult *lift, size_t match) {
    const unsigned width = lift->memory_access.width;
    return lift->status == USIR_STATUS_OK && lift->instruction_count &&
           lift->instruction_count <= SKR_X64_MAX_BLOCK_INSTRUCTIONS &&
           lift->bytes_consumed && lift->bytes_consumed <= match &&
           (width == 0 || width == 1 || width == 2 || width == 4 || width == 8);
}

int skr_x64_disk_cache_lookup(const SkrX64DiskKey *key, SkrX64LiftResult *lift,
                              const uint8_t **code, size_t *code_size) {
    if (__atomic_exchange_n(&cache_busy, 1, __ATOMIC_ACQUIRE)) return 0;
    int found = 0;
    if (cache.fd < 0) goto out;
    uint32_t link = cache.buckets[bucket_of(key->pc, key->system != 0)];
    for (unsigned seen = 0; link && seen < CHAIN_LIMIT; link = cache.nodes[link - 1].next) {
        Node *node = &cache.nodes[link - 1];
        const uint8_t *record = record_at(node->offset);
        RecordHead head;
        memcpy(&head, record, sizeof head);
        if (head.pc != key->pc || head.system != (key->system != 0)) continue;
        ++seen;
        if (key->available < head.match ||
            (head.exact && key->available != head.stored_available) ||
            memcmp(record + sizeof head, key->bytes, head.match))
            continue;
        SkrX64LiftResult stored;
        memcpy(&stored, record + sizeof head + head.match, sizeof stored);
        if (!lift_is_plausible(&stored, head.match) ||
            stored.instruction_count > key->limit ||
            !(head.limit == key->limit ||
              (stored.end != SKR_X64_LIFT_INSTRUCTION_LIMIT &&
               stored.instruction_count < key->limit && stored.instruction_count < head.limit)))
            continue;
        if (!node->verified) {
            if (mix(CHECK_SEED, record + sizeof head,
                    head.match + sizeof stored + head.code_size) != head.body_check) {
                ++cache.stats.rejected;
                continue;
            }
            node->verified = 1;
        }
        node->used = 1;
        *lift = stored;
        *code = record + sizeof head + head.match + sizeof stored;
        *code_size = head.code_size;
        found = 1;
        break;
    }
    if (found) ++cache.stats.hits;
    else ++cache.stats.misses;
out:
    __atomic_store_n(&cache_busy, 0, __ATOMIC_RELEASE);
    return found;
}

void skr_x64_disk_cache_store(const SkrX64DiskKey *key, const SkrX64LiftResult *lift,
                              const uint8_t *code, size_t code_size) {
    if (__atomic_exchange_n(&cache_busy, 1, __ATOMIC_ACQUIRE)) return;
    if (cache.fd < 0 || !code_size || code_size > MAX_CODE || code_size % 4 ||
        !key->available || key->available > MAX_MATCH ||
        lift->bytes_consumed > key->available)
        goto out;
    int exact;
    const size_t match = match_size(lift, key->available, key->limit, &exact);
    if (!lift_is_plausible(lift, match)) goto out;
    const size_t total = record_size(match, code_size);
    if (total > cache.max_bytes - cache.flushed - cache.buffered) {
        cache.rejected_full = 1;
        ++cache.stats.full;
        goto out;
    }
    if (total > BUFFER_BYTES - cache.buffered && !flush_locked()) goto out;
    uint8_t *record = cache.buffer + cache.buffered;
    memset(record, 0, total);
    memcpy(record + sizeof(RecordHead), key->bytes, match);
    memcpy(record + sizeof(RecordHead) + match, lift, sizeof *lift);
    memcpy(record + sizeof(RecordHead) + match + sizeof *lift, code, code_size);
    RecordHead head = {
        .magic = RECORD_MAGIC, .total = (uint32_t)total, .pc = key->pc,
        .body_check = mix(CHECK_SEED, record + sizeof(RecordHead),
                          match + sizeof *lift + code_size),
        .code_size = (uint32_t)code_size, .stored_available = (uint32_t)key->available,
        .limit = (uint32_t)key->limit, .match = (uint16_t)match,
        .system = key->system != 0, .exact = (uint8_t)exact
    };
    head.head_check = head_checksum(&head);
    memcpy(record, &head, sizeof head);
    if (!remember((uint32_t)(cache.flushed + cache.buffered), key->pc, head.system, 1))
        goto out;
    cache.buffered += total;
    ++cache.stats.stored;
    cache.stats.bytes = cache.flushed + cache.buffered;
out:
    __atomic_store_n(&cache_busy, 0, __ATOMIC_RELEASE);
}
