/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_BLOCK_CACHE_H
#define SKRILLEX_BLOCK_CACHE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Stable architecture identifiers for cache keys. Applications may use
 * project-specific values above SKR_GUEST_ARCH_PROJECT_BASE. */
typedef enum SkrGuestArchitecture {
    SKR_GUEST_ARCH_X86 = 1,
    SKR_GUEST_ARCH_AMD64,
    SKR_GUEST_ARCH_ARM32,
    SKR_GUEST_ARCH_AARCH64,
    SKR_GUEST_ARCH_MIPS32,
    SKR_GUEST_ARCH_MIPS64,
    SKR_GUEST_ARCH_RISCV32,
    SKR_GUEST_ARCH_RISCV64,
    SKR_GUEST_ARCH_MAXWELL,
    SKR_GUEST_ARCH_PROJECT_BASE = 0x10000
} SkrGuestArchitecture;

typedef enum SkrBlockCacheStatus {
    SKR_BLOCK_CACHE_OK = 0,
    SKR_BLOCK_CACHE_INVALID_ARGUMENT,
    SKR_BLOCK_CACHE_OUT_OF_MEMORY,
    SKR_BLOCK_CACHE_ENTRY_TOO_LARGE
} SkrBlockCacheStatus;

typedef struct SkrBlockCacheKey {
    uint32_t guest_architecture;
    uint64_t guest_mode;
    uint64_t guest_pc;
    const uint8_t *source;
    size_t source_size;
} SkrBlockCacheKey;

typedef struct SkrBlockCacheResource {
    void *value;
    size_t bytes;
    void (*release)(void *value, void *context);
    void *context;
} SkrBlockCacheResource;

/* Pointers in a view remain valid until the next cache mutation or destroy. */
typedef struct SkrBlockCacheView {
    const uint8_t *source;
    size_t source_size;
    const uint8_t *payload;
    size_t payload_size;
    void *resource;
} SkrBlockCacheView;

struct SkrBlockCacheEntry;

/*
 * A bounded, deterministic LRU cache. The byte limit covers the source,
 * payload and declared resource sizes (excluding entry metadata). Callers
 * must provide external synchronization when sharing it between threads.
 */
typedef struct SkrBlockCache {
    struct SkrBlockCacheEntry *entries;
    size_t entry_count;
    size_t max_entries;
    size_t bytes_used;
    size_t max_bytes;
} SkrBlockCache;

#define SKR_BLOCK_CACHE_INITIALIZER {NULL, 0, 0, 0, 0}

/* Initialize only an object set to SKR_BLOCK_CACHE_INITIALIZER or destroyed. */
SkrBlockCacheStatus skr_block_cache_init(SkrBlockCache *cache,
                                         size_t max_entries,
                                         size_t max_bytes);
void skr_block_cache_clear(SkrBlockCache *cache);
void skr_block_cache_destroy(SkrBlockCache *cache);

/* The cache copies both key->source and payload before changing cache state. */
SkrBlockCacheStatus skr_block_cache_put(SkrBlockCache *cache,
                                        const SkrBlockCacheKey *key,
                                        const uint8_t *payload,
                                        size_t payload_size);

/*
 * Copies the source and payload and accepts an optional owned resource.
 * A supplied resource needs a value and a release callback. Its declared
 * byte size may be zero. Ownership transfers only on success. A view borrows
 * the resource until the entry is removed, which calls release exactly once
 * with the supplied context. The caller keeps any borrowed context valid
 * through that call. The callback must not operate on the cache that calls it.
 */
SkrBlockCacheStatus skr_block_cache_put_resource(SkrBlockCache *cache,
                                                 const SkrBlockCacheKey *key,
                                                 const uint8_t *payload,
                                                 size_t payload_size,
                                                 const SkrBlockCacheResource *resource);

/* A successful call sets found to zero or one. Hits become most-recently used. */
SkrBlockCacheStatus skr_block_cache_lookup(SkrBlockCache *cache,
                                           const SkrBlockCacheKey *key,
                                           SkrBlockCacheView *view,
                                           int *found);

/* Find the longest cached source prefix at the same architecture/mode/PC. */
SkrBlockCacheStatus skr_block_cache_lookup_prefix(SkrBlockCache *cache,
                                                  const SkrBlockCacheKey *key,
                                                  SkrBlockCacheView *view,
                                                  int *found);

/*
 * Invalidates every cached source range overlapping the guest write. A
 * zero-byte write is a valid no-op. The conservative operation spans all
 * architectures and modes represented in the cache.
 */
SkrBlockCacheStatus skr_block_cache_invalidate_write(
    SkrBlockCache *cache,
    uint64_t guest_address,
    size_t write_size,
    size_t *invalidated);

/*
 * Compare cached source ranges fully inside the specified guest image with
 * its current bytes. Remove changed entries and entries that straddle the
 * image boundary. Entries outside the image are unaffected.
 */
size_t skr_block_cache_revalidate_image(SkrBlockCache *cache,
                                        uint64_t image_address,
                                        const uint8_t *image,
                                        size_t image_size);

size_t skr_block_cache_entry_count(const SkrBlockCache *cache);
size_t skr_block_cache_byte_count(const SkrBlockCache *cache);
const char *skr_block_cache_status_name(SkrBlockCacheStatus status);

#ifdef __cplusplus
}
#endif

#endif
