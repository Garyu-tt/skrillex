/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/block_cache.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static SkrBlockCacheKey key(uint32_t architecture, uint64_t mode,
                            uint64_t pc, const uint8_t *source,
                            size_t source_size) {
    SkrBlockCacheKey result = {architecture, mode, pc, source, source_size};
    return result;
}

static int lookup(SkrBlockCache *cache, const SkrBlockCacheKey *cache_key,
                  SkrBlockCacheView *view) {
    int found = -1;
    assert(skr_block_cache_lookup(cache, cache_key, view, &found) ==
           SKR_BLOCK_CACHE_OK);
    return found;
}

static void exact_key_and_ownership_fixture(void) {
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 8, 128) == SKR_BLOCK_CACHE_OK);
    uint8_t source_a[] = {0x01, 0xd8};
    uint8_t source_b[] = {0x29, 0xd8};
    uint8_t payload_a[] = {0xaa, 0xbb, 0xcc};
    uint8_t payload_b[] = {0x11, 0x22};
    SkrBlockCacheKey a = key(SKR_GUEST_ARCH_X86, 32, 0x1000,
                             source_a, sizeof source_a);
    SkrBlockCacheKey b = key(SKR_GUEST_ARCH_X86, 32, 0x1000,
                             source_b, sizeof source_b);
    assert(skr_block_cache_put(&cache, &a, payload_a, sizeof payload_a) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &b, payload_b, sizeof payload_b) ==
           SKR_BLOCK_CACHE_OK);

    source_a[0] = 0xff;
    payload_a[0] = 0xff;
    const uint8_t original_a[] = {0x01, 0xd8};
    a.source = original_a;
    SkrBlockCacheView view;
    assert(lookup(&cache, &a, &view));
    assert(view.source_size == 2 && view.source[0] == 0x01);
    assert(view.payload_size == 3 && view.payload[0] == 0xaa);
    assert(lookup(&cache, &b, &view));
    assert(view.payload_size == 2 && view.payload[0] == 0x11);

    const uint8_t changed[] = {0x31, 0xc0};
    SkrBlockCacheKey miss = key(SKR_GUEST_ARCH_X86, 32, 0x1000,
                                changed, sizeof changed);
    assert(!lookup(&cache, &miss, &view));
    SkrBlockCacheKey other_mode = key(SKR_GUEST_ARCH_X86, 64, 0x1000,
                                      original_a, sizeof original_a);
    assert(!lookup(&cache, &other_mode, &view));
    SkrBlockCacheKey other_arch = key(SKR_GUEST_ARCH_ARM32, 32, 0x1000,
                                      original_a, sizeof original_a);
    assert(!lookup(&cache, &other_arch, &view));
    assert(skr_block_cache_entry_count(&cache) == 2);
    assert(skr_block_cache_byte_count(&cache) == 9);
    skr_block_cache_destroy(&cache);
}

static void lru_and_replacement_fixture(void) {
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 2, 12) == SKR_BLOCK_CACHE_OK);
    const uint8_t one[] = {1, 1};
    const uint8_t two[] = {2, 2};
    const uint8_t three[] = {3, 3};
    const uint8_t code[] = {0xa0, 0xa1};
    SkrBlockCacheKey a = key(SKR_GUEST_ARCH_X86, 32, 0x10, one, sizeof one);
    SkrBlockCacheKey b = key(SKR_GUEST_ARCH_X86, 32, 0x20, two, sizeof two);
    SkrBlockCacheKey c = key(SKR_GUEST_ARCH_X86, 32, 0x30, three,
                             sizeof three);
    assert(skr_block_cache_put(&cache, &a, code, sizeof code) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &b, code, sizeof code) ==
           SKR_BLOCK_CACHE_OK);
    SkrBlockCacheView view;
    assert(lookup(&cache, &a, &view));
    assert(skr_block_cache_put(&cache, &c, code, sizeof code) ==
           SKR_BLOCK_CACHE_OK);
    assert(!lookup(&cache, &b, &view));
    assert(lookup(&cache, &a, &view) && lookup(&cache, &c, &view));

    const uint8_t replacement[] = {9, 8, 7, 6, 5, 4, 3, 2};
    assert(skr_block_cache_put(&cache, &a, replacement,
                               sizeof replacement) == SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_entry_count(&cache) == 1);
    assert(skr_block_cache_byte_count(&cache) == 10);
    assert(lookup(&cache, &a, &view));
    assert(view.payload_size == sizeof replacement && view.payload[0] == 9);

    const uint8_t oversized[11] = {0};
    assert(skr_block_cache_put(&cache, &b, oversized, sizeof oversized) ==
           SKR_BLOCK_CACHE_ENTRY_TOO_LARGE);
    assert(skr_block_cache_entry_count(&cache) == 1);
    assert(lookup(&cache, &a, &view));
    skr_block_cache_destroy(&cache);
}

static void invalidation_fixture(void) {
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 8, 256) == SKR_BLOCK_CACHE_OK);
    const uint8_t four[] = {1, 2, 3, 4};
    const uint8_t payload[] = {0xc0};
    SkrBlockCacheKey a = key(SKR_GUEST_ARCH_X86, 32, 100, four, sizeof four);
    SkrBlockCacheKey b = key(SKR_GUEST_ARCH_X86, 64, 104, four, sizeof four);
    SkrBlockCacheKey c = key(SKR_GUEST_ARCH_ARM32, 0, 200, four, sizeof four);
    assert(skr_block_cache_put(&cache, &a, payload, sizeof payload) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &b, payload, sizeof payload) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &c, payload, sizeof payload) ==
           SKR_BLOCK_CACHE_OK);
    size_t removed = 99;
    assert(skr_block_cache_invalidate_write(&cache, 103, 2, &removed) ==
           SKR_BLOCK_CACHE_OK);
    assert(removed == 2 && skr_block_cache_entry_count(&cache) == 1);
    SkrBlockCacheView view;
    assert(!lookup(&cache, &a, &view) && !lookup(&cache, &b, &view));
    assert(lookup(&cache, &c, &view));

    assert(skr_block_cache_invalidate_write(&cache, 200, 0, &removed) ==
           SKR_BLOCK_CACHE_OK);
    assert(removed == 0 && skr_block_cache_entry_count(&cache) == 1);
    skr_block_cache_clear(&cache);
    assert(skr_block_cache_entry_count(&cache) == 0);
    assert(skr_block_cache_byte_count(&cache) == 0);
    skr_block_cache_destroy(&cache);
}

static void address_boundary_and_invalid_fixture(void) {
    SkrBlockCache invalid = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&invalid, 0, 64) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    assert(skr_block_cache_init(&invalid, 4, 0) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);

    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 4, 64) == SKR_BLOCK_CACHE_OK);
    const uint8_t last[] = {0xfe};
    const uint8_t tail[] = {1, 2, 3, 4};
    const uint8_t payload[] = {0xd6, 0x5f, 0x03, 0xc0};
    SkrBlockCacheKey at_last = key(SKR_GUEST_ARCH_AMD64, 64, UINT64_MAX,
                                   last, sizeof last);
    SkrBlockCacheKey ending_at_last = key(SKR_GUEST_ARCH_AMD64, 64,
                                          UINT64_MAX - 3, tail, sizeof tail);
    assert(skr_block_cache_put(&cache, &at_last, payload, sizeof payload) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &ending_at_last, payload,
                               sizeof payload) == SKR_BLOCK_CACHE_OK);
    size_t removed = 0;
    assert(skr_block_cache_invalidate_write(&cache, UINT64_MAX, 1, &removed) ==
           SKR_BLOCK_CACHE_OK);
    assert(removed == 2 && skr_block_cache_entry_count(&cache) == 0);

    SkrBlockCacheKey crossing = key(SKR_GUEST_ARCH_AMD64, 64,
                                    UINT64_MAX - 1, tail, 3);
    assert(skr_block_cache_put(&cache, &crossing, payload, sizeof payload) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    assert(skr_block_cache_invalidate_write(&cache, UINT64_MAX - 1, 3,
                                            &removed) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    assert(removed == 0);

    SkrBlockCacheKey empty = key(SKR_GUEST_ARCH_X86, 32, 0, tail, 0);
    assert(skr_block_cache_put(&cache, &empty, payload, sizeof payload) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    SkrBlockCacheKey ordinary = key(SKR_GUEST_ARCH_X86, 32, 0,
                                    tail, sizeof tail);
    assert(skr_block_cache_put(&cache, &ordinary, payload, 0) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    assert(strcmp(skr_block_cache_status_name(SKR_BLOCK_CACHE_OK), "ok") == 0);
    skr_block_cache_destroy(&cache);
}

static void prefix_and_image_fixture(void) {
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 4, 64) == SKR_BLOCK_CACHE_OK);
    uint8_t bytes[] = {1, 2, 3, 4};
    const uint8_t payload[] = {9};
    SkrBlockCacheKey short_key = key(SKR_GUEST_ARCH_X86, 32, 100, bytes, 2);
    SkrBlockCacheKey long_key = key(SKR_GUEST_ARCH_X86, 32, 100, bytes, 4);
    SkrBlockCacheKey other = key(SKR_GUEST_ARCH_X86, 32, 200, bytes, 2);
    assert(skr_block_cache_put(&cache, &short_key, payload, 1) == SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &long_key, payload, 1) == SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put(&cache, &other, payload, 1) == SKR_BLOCK_CACHE_OK);
    SkrBlockCacheView view;
    int found;
    assert(skr_block_cache_lookup_prefix(&cache, &long_key, &view, &found) ==
           SKR_BLOCK_CACHE_OK);
    assert(found && view.source_size == 4);
    bytes[2] ^= 0xff;
    assert(skr_block_cache_lookup_prefix(&cache, &long_key, &view, &found) ==
           SKR_BLOCK_CACHE_OK);
    assert(found && view.source_size == 2);
    assert(skr_block_cache_revalidate_image(&cache, 100, bytes, 4) == 1);
    assert(skr_block_cache_revalidate_image(&cache, 101, bytes + 1, 3) == 1);
    assert(skr_block_cache_entry_count(&cache) == 1);
    assert(lookup(&cache, &other, &view));
    skr_block_cache_destroy(&cache);
}

int main(void) {
    exact_key_and_ownership_fixture();
    lru_and_replacement_fixture();
    invalidation_fixture();
    address_boundary_and_invalid_fixture();
    prefix_and_image_fixture();
    puts("block cache regression: ok");
    return 0;
}
