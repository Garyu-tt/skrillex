/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/block_cache.h"

#include <stdint.h>
#ifndef SKR_BLOCK_CACHE_NO_HEAP
#include <stdlib.h>
#endif
#include <string.h>

#ifdef SKR_BLOCK_CACHE_NO_HEAP
#define CACHE_MALLOC(bytes) ((void)(bytes), (void *)0)
#define CACHE_CALLOC(count, bytes) \
    ((void)(count), (void)(bytes), (void *)0)
#define CACHE_FREE(memory) ((void)(memory))
#else
#define CACHE_MALLOC(bytes) malloc(bytes)
#define CACHE_CALLOC(count, bytes) calloc((count), (bytes))
#define CACHE_FREE(memory) free(memory)
#endif

typedef struct SkrBlockCacheEntry {
    uint32_t guest_architecture;
    uint64_t guest_mode;
    uint64_t guest_pc;
    uint8_t *source;
    size_t source_size;
    uint8_t *payload;
    size_t payload_size;
    SkrBlockCacheResource resource;
} SkrBlockCacheEntry;

static int cache_is_ready(const SkrBlockCache *cache) {
    return cache && cache->entries && cache->max_entries && cache->max_bytes &&
           cache->entry_count <= cache->max_entries &&
           cache->bytes_used <= cache->max_bytes;
}

static int range_is_representable(uint64_t start, size_t size) {
    if (!size) return 0;
    return (uintmax_t)(size - 1) <= (uintmax_t)(UINT64_MAX - start);
}

static int key_is_valid(const SkrBlockCacheKey *key) {
    return key && key->guest_architecture && key->source &&
           range_is_representable(key->guest_pc, key->source_size);
}

static int location_matches(const SkrBlockCacheEntry *entry,
                            const SkrBlockCacheKey *key) {
    return entry->guest_architecture == key->guest_architecture &&
           entry->guest_mode == key->guest_mode &&
           entry->guest_pc == key->guest_pc;
}

static int key_matches(const SkrBlockCacheEntry *entry,
                       const SkrBlockCacheKey *key) {
    return location_matches(entry, key) &&
           entry->source_size == key->source_size &&
           memcmp(entry->source, key->source, key->source_size) == 0;
}

static size_t find_entry(const SkrBlockCache *cache,
                         const SkrBlockCacheKey *key) {
    for (size_t index = 0; index < cache->entry_count; ++index) {
        if (key_matches(&cache->entries[index], key)) return index;
    }
    return cache->entry_count;
}

static void remove_entry(SkrBlockCache *cache, size_t index) {
    SkrBlockCacheEntry entry = cache->entries[index];
    cache->bytes_used -= entry.source_size + entry.payload_size + entry.resource.bytes;
    if (index + 1 < cache->entry_count) {
        memmove(&cache->entries[index], &cache->entries[index + 1],
                (cache->entry_count - index - 1) * sizeof *cache->entries);
    }
    --cache->entry_count;
    memset(&cache->entries[cache->entry_count], 0,
           sizeof *cache->entries);
    CACHE_FREE(entry.source);
    CACHE_FREE(entry.payload);
    if (entry.resource.release)
        entry.resource.release(entry.resource.value, entry.resource.context);
}

static void promote_entry(SkrBlockCache *cache, size_t index) {
    if (index + 1 == cache->entry_count) return;
    SkrBlockCacheEntry entry = cache->entries[index];
    memmove(&cache->entries[index], &cache->entries[index + 1],
            (cache->entry_count - index - 1) * sizeof *cache->entries);
    cache->entries[cache->entry_count - 1] = entry;
}

SkrBlockCacheStatus skr_block_cache_init(SkrBlockCache *cache,
                                         size_t max_entries,
                                         size_t max_bytes) {
    if (!cache || !max_entries || !max_bytes ||
        max_entries > SIZE_MAX / sizeof(SkrBlockCacheEntry)) {
        return SKR_BLOCK_CACHE_INVALID_ARGUMENT;
    }
    SkrBlockCacheEntry *entries =
        CACHE_CALLOC(max_entries, sizeof(SkrBlockCacheEntry));
    if (!entries) return SKR_BLOCK_CACHE_OUT_OF_MEMORY;
    SkrBlockCache initialized = {entries, 0, max_entries, 0, max_bytes};
    *cache = initialized;
    return SKR_BLOCK_CACHE_OK;
}

void skr_block_cache_clear(SkrBlockCache *cache) {
    if (!cache || !cache->entries) return;
    while (cache->entry_count) remove_entry(cache, cache->entry_count - 1);
}

void skr_block_cache_destroy(SkrBlockCache *cache) {
    if (!cache) return;
    skr_block_cache_clear(cache);
    CACHE_FREE(cache->entries);
    memset(cache, 0, sizeof *cache);
}

SkrBlockCacheStatus skr_block_cache_put(SkrBlockCache *cache,
                                        const SkrBlockCacheKey *key,
                                        const uint8_t *payload,
                                        size_t payload_size) {
    return skr_block_cache_put_resource(cache, key, payload, payload_size, NULL);
}

SkrBlockCacheStatus skr_block_cache_put_resource(SkrBlockCache *cache,
                                                 const SkrBlockCacheKey *key,
                                                 const uint8_t *payload,
                                                 size_t payload_size,
                                                 const SkrBlockCacheResource *resource) {
    if (!cache_is_ready(cache) || !key_is_valid(key) || !payload ||
        !payload_size || (resource && (!resource->value || !resource->release))) {
        return SKR_BLOCK_CACHE_INVALID_ARGUMENT;
    }
    if (key->source_size > SIZE_MAX - payload_size)
        return SKR_BLOCK_CACHE_ENTRY_TOO_LARGE;
    SkrBlockCacheResource retained = resource ? *resource : (SkrBlockCacheResource){0};
    size_t owned = key->source_size + payload_size;
    if (owned > cache->max_bytes || retained.bytes > cache->max_bytes - owned)
        return SKR_BLOCK_CACHE_ENTRY_TOO_LARGE;
    owned += retained.bytes;

    uint8_t *source_copy = CACHE_MALLOC(key->source_size);
    if (!source_copy) return SKR_BLOCK_CACHE_OUT_OF_MEMORY;
    uint8_t *payload_copy = CACHE_MALLOC(payload_size);
    if (!payload_copy) {
        CACHE_FREE(source_copy);
        return SKR_BLOCK_CACHE_OUT_OF_MEMORY;
    }
    memcpy(source_copy, key->source, key->source_size);
    memcpy(payload_copy, payload, payload_size);

    SkrBlockCacheEntry entry = {
        .guest_architecture = key->guest_architecture,
        .guest_mode = key->guest_mode,
        .guest_pc = key->guest_pc,
        .source = source_copy,
        .source_size = key->source_size,
        .payload = payload_copy,
        .payload_size = payload_size,
        .resource = retained
    };
    size_t existing = find_entry(cache, key);
    if (existing < cache->entry_count) remove_entry(cache, existing);
    while (cache->entry_count >= cache->max_entries ||
           cache->bytes_used > cache->max_bytes - owned) {
        remove_entry(cache, 0);
    }

    cache->entries[cache->entry_count++] = entry;
    cache->bytes_used += owned;
    return SKR_BLOCK_CACHE_OK;
}

static SkrBlockCacheStatus lookup(SkrBlockCache *cache,
                                  const SkrBlockCacheKey *key,
                                  SkrBlockCacheView *view,
                                  int *found, int prefix) {
    if (found) *found = 0;
    if (view) memset(view, 0, sizeof *view);
    if (!cache_is_ready(cache) || !key_is_valid(key) || !view || !found)
        return SKR_BLOCK_CACHE_INVALID_ARGUMENT;
    size_t index = cache->entry_count;
    if (!prefix) {
        index = find_entry(cache, key);
    } else {
        size_t longest = 0;
        for (size_t i = 0; i < cache->entry_count; ++i) {
            const SkrBlockCacheEntry *entry = &cache->entries[i];
            if (entry->source_size > longest &&
                entry->source_size <= key->source_size &&
                location_matches(entry, key) &&
                memcmp(entry->source, key->source, entry->source_size) == 0) {
                longest = entry->source_size;
                index = i;
            }
        }
    }
    if (index == cache->entry_count) return SKR_BLOCK_CACHE_OK;

    SkrBlockCacheEntry *entry = &cache->entries[index];
    view->source = entry->source;
    view->source_size = entry->source_size;
    view->payload = entry->payload;
    view->payload_size = entry->payload_size;
    view->resource = entry->resource.value;
    *found = 1;
    promote_entry(cache, index);
    return SKR_BLOCK_CACHE_OK;
}

SkrBlockCacheStatus skr_block_cache_lookup(SkrBlockCache *cache,
                                           const SkrBlockCacheKey *key,
                                           SkrBlockCacheView *view,
                                           int *found) {
    return lookup(cache, key, view, found, 0);
}

SkrBlockCacheStatus skr_block_cache_lookup_prefix(SkrBlockCache *cache,
                                                  const SkrBlockCacheKey *key,
                                                  SkrBlockCacheView *view,
                                                  int *found) {
    return lookup(cache, key, view, found, 1);
}

static int ranges_overlap(uint64_t left_start, size_t left_size,
                          uint64_t right_start, size_t right_size) {
    uint64_t left_last = left_start + (uint64_t)(left_size - 1);
    uint64_t right_last = right_start + (uint64_t)(right_size - 1);
    return left_start <= right_last && right_start <= left_last;
}

SkrBlockCacheStatus skr_block_cache_invalidate_write(
    SkrBlockCache *cache,
    uint64_t guest_address,
    size_t write_size,
    size_t *invalidated) {
    if (invalidated) *invalidated = 0;
    if (!cache_is_ready(cache) || !invalidated)
        return SKR_BLOCK_CACHE_INVALID_ARGUMENT;
    if (!write_size) return SKR_BLOCK_CACHE_OK;
    if (!range_is_representable(guest_address, write_size))
        return SKR_BLOCK_CACHE_INVALID_ARGUMENT;

    size_t removed = 0;
    size_t index = 0;
    while (index < cache->entry_count) {
        SkrBlockCacheEntry *entry = &cache->entries[index];
        if (ranges_overlap(entry->guest_pc, entry->source_size,
                           guest_address, write_size)) {
            remove_entry(cache, index);
            ++removed;
        } else {
            ++index;
        }
    }
    *invalidated = removed;
    return SKR_BLOCK_CACHE_OK;
}

size_t skr_block_cache_revalidate_image(SkrBlockCache *cache,
                                        uint64_t image_address,
                                        const uint8_t *image,
                                        size_t image_size) {
    if (!cache_is_ready(cache) || !image ||
        !range_is_representable(image_address, image_size))
        return 0;
    size_t removed = 0;
    size_t index = 0;
    while (index < cache->entry_count) {
        const SkrBlockCacheEntry *entry = &cache->entries[index];
        int changed = 0;
        if (ranges_overlap(entry->guest_pc, entry->source_size,
                           image_address, image_size)) {
            if (entry->guest_pc < image_address) {
                changed = 1;
            } else {
                size_t offset = (size_t)(entry->guest_pc - image_address);
                changed = entry->source_size > image_size - offset ||
                          memcmp(entry->source, image + offset,
                                 entry->source_size) != 0;
            }
        }
        if (changed) {
            remove_entry(cache, index);
            ++removed;
        } else {
            ++index;
        }
    }
    return removed;
}

size_t skr_block_cache_entry_count(const SkrBlockCache *cache) {
    return cache_is_ready(cache) ? cache->entry_count : 0;
}

size_t skr_block_cache_byte_count(const SkrBlockCache *cache) {
    return cache_is_ready(cache) ? cache->bytes_used : 0;
}

const char *skr_block_cache_status_name(SkrBlockCacheStatus status) {
    switch (status) {
    case SKR_BLOCK_CACHE_OK:
        return "ok";
    case SKR_BLOCK_CACHE_INVALID_ARGUMENT:
        return "invalid_argument";
    case SKR_BLOCK_CACHE_OUT_OF_MEMORY:
        return "out_of_memory";
    case SKR_BLOCK_CACHE_ENTRY_TOO_LARGE:
        return "entry_too_large";
    default:
        return "unknown";
    }
}
