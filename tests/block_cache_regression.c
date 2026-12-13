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

static void record_release(void *value, void *context) {
    unsigned *count = value;
    ++*count;
    if (context) {
        unsigned *context_count = context;
        ++*context_count;
    }
}

static void resource_budget_and_replacement_fixture(void) {
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 2, 20) == SKR_BLOCK_CACHE_OK);
    const uint8_t bytes[] = {1, 2};
    const uint8_t payload[] = {9};
    SkrBlockCacheKey a = key(SKR_GUEST_ARCH_AMD64, 64, 100, bytes, sizeof bytes);
    SkrBlockCacheKey b = key(SKR_GUEST_ARCH_AMD64, 64, 200, bytes, sizeof bytes);
    SkrBlockCacheKey c = key(SKR_GUEST_ARCH_AMD64, 64, 300, bytes, sizeof bytes);
    unsigned released_a = 0, released_b = 0, released_c = 0;
    unsigned released_replacement = 0, released_rejected = 0;
    unsigned accepted_context = 0, rejected_context = 0;
    const SkrBlockCacheResource resource_a = {&released_a, 5, record_release, &accepted_context};
    const SkrBlockCacheResource resource_b = {&released_b, 5, record_release, &accepted_context};
    const SkrBlockCacheResource resource_c = {&released_c, 0, record_release, NULL};
    const SkrBlockCacheResource replacement = {
        &released_replacement, 10, record_release, &accepted_context
    };
    SkrBlockCacheResource rejected = {&released_rejected, 18, record_release, &rejected_context};

    assert(skr_block_cache_put_resource(&cache, &a, payload, sizeof payload, &resource_a) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_put_resource(&cache, &b, payload, sizeof payload, &resource_b) ==
           SKR_BLOCK_CACHE_OK);
    assert(skr_block_cache_byte_count(&cache) == 16);
    SkrBlockCacheView view;
    int found;
    assert(skr_block_cache_lookup_prefix(&cache, &a, &view, &found) == SKR_BLOCK_CACHE_OK);
    assert(found && view.resource == &released_a);

    assert(skr_block_cache_put_resource(&cache, &a, payload, sizeof payload, &rejected) ==
           SKR_BLOCK_CACHE_ENTRY_TOO_LARGE);
    rejected.bytes = SIZE_MAX;
    assert(skr_block_cache_put_resource(&cache, &a, payload, sizeof payload, &rejected) ==
           SKR_BLOCK_CACHE_ENTRY_TOO_LARGE);
    const SkrBlockCacheResource invalid = {NULL, 0, record_release, NULL};
    assert(skr_block_cache_put_resource(&cache, &a, payload, sizeof payload, &invalid) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    assert(!released_rejected && !released_a && !released_b && !accepted_context && !rejected_context);
    assert(skr_block_cache_entry_count(&cache) == 2 && skr_block_cache_byte_count(&cache) == 16);
    rejected.release(rejected.value, rejected.context);

    /* A third entry fits within the byte limit but exceeds the entry limit. */
    assert(skr_block_cache_put_resource(&cache, &c, payload, sizeof payload, &resource_c) ==
           SKR_BLOCK_CACHE_OK);
    assert(!released_a && released_b == 1 && !released_c);
    assert(skr_block_cache_byte_count(&cache) == 11);
    assert(lookup(&cache, &c, &view) && view.resource == &released_c);
    assert(!lookup(&cache, &b, &view) && !view.resource);

    /* The replacement fits by itself but also evicts A to meet the byte limit. */
    assert(skr_block_cache_put_resource(&cache, &c, payload, sizeof payload, &replacement) ==
           SKR_BLOCK_CACHE_OK);
    assert(released_a == 1 && released_b == 1 && released_c == 1 && !released_replacement);
    assert(skr_block_cache_entry_count(&cache) == 1 && skr_block_cache_byte_count(&cache) == 13);
    assert(lookup(&cache, &c, &view) && view.resource == &released_replacement);
    assert(skr_block_cache_put(&cache, &c, payload, sizeof payload) == SKR_BLOCK_CACHE_OK);
    assert(released_replacement == 1 && skr_block_cache_byte_count(&cache) == 3);
    assert(lookup(&cache, &c, &view) && !view.resource);
    skr_block_cache_destroy(&cache);
    assert(released_a == 1 && released_b == 1 && released_c == 1);
    assert(released_replacement == 1 && released_rejected == 1);
    assert(accepted_context == 3 && rejected_context == 1);
}

static void resource_invalidation_and_teardown_fixture(void) {
    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 4, 32) == SKR_BLOCK_CACHE_OK);
    const uint8_t bytes[] = {1};
    const uint8_t changed[] = {2};
    unsigned releases[4] = {0};
    unsigned contexts[4] = {0};
    for (size_t index = 0; index < 3; ++index) {
        SkrBlockCacheKey entry = key(SKR_GUEST_ARCH_AMD64, 64, 100 + index, bytes, sizeof bytes);
        const SkrBlockCacheResource resource = {&releases[index], 4, record_release, &contexts[index]};
        assert(skr_block_cache_put_resource(&cache, &entry, bytes, sizeof bytes, &resource) ==
               SKR_BLOCK_CACHE_OK);
    }
    assert(skr_block_cache_byte_count(&cache) == 18);
    size_t invalidated;
    assert(skr_block_cache_invalidate_write(&cache, 100, 1, &invalidated) == SKR_BLOCK_CACHE_OK);
    assert(invalidated == 1 && releases[0] == 1 && !releases[1] && !releases[2]);
    assert(contexts[0] == 1 && !contexts[1] && !contexts[2]);
    assert(skr_block_cache_revalidate_image(&cache, 101, bytes, sizeof bytes) == 0);
    assert(!releases[1]);
    assert(skr_block_cache_revalidate_image(&cache, 101, changed, sizeof changed) == 1);
    assert(releases[1] == 1 && !releases[2] && skr_block_cache_byte_count(&cache) == 6);
    skr_block_cache_clear(&cache);
    assert(releases[2] == 1 && skr_block_cache_byte_count(&cache) == 0);

    SkrBlockCacheKey last = key(SKR_GUEST_ARCH_AMD64, 64, 300, bytes, sizeof bytes);
    const SkrBlockCacheResource last_resource = {&releases[3], 4, record_release, &contexts[3]};
    assert(skr_block_cache_put_resource(&cache, &last, bytes, sizeof bytes, &last_resource) ==
           SKR_BLOCK_CACHE_OK);
    skr_block_cache_destroy(&cache);
    skr_block_cache_destroy(&cache);
    for (size_t index = 0; index < 4; ++index)
        assert(releases[index] == 1 && contexts[index] == 1);
}


static void image_boundary_matrix_fixture(void) {
    /* Use small offsets as an independent oracle, including an image whose
     * last byte is UINT64_MAX. Never form an exclusive 64-bit endpoint. */
    const uint64_t bases[] = {UINT64_C(0x1000), UINT64_MAX - 15};
    uint8_t bytes[16];
    const uint8_t payload[] = {0x12, 0x34};
    for (unsigned i = 0; i < sizeof bytes; ++i) bytes[i] = (uint8_t)(i + 1);
    for (unsigned b = 0; b < sizeof bases / sizeof bases[0]; ++b) {
        for (unsigned image_size = 1; image_size <= 12; ++image_size) {
            for (unsigned offset = 0; offset < sizeof bytes; ++offset) {
                for (unsigned length = 1; length <= sizeof bytes - offset; ++length) {
                    for (unsigned changed = 0; changed <= 1; ++changed) {
                        uint8_t source[16];
                        memcpy(source, bytes + offset, length);
                        if (changed) source[0] ^= 0xff;
                        unsigned inside = 0;
                        for (unsigned i = 0; i < length; ++i)
                            inside += offset + i >= 4 && offset + i < 4 + image_size;
                        const int remove = inside != 0 && (inside != length || changed);
                        SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
                        assert(skr_block_cache_init(&cache, 1, 64) == SKR_BLOCK_CACHE_OK);
                        SkrBlockCacheKey entry = key(SKR_GUEST_ARCH_AMD64, 64,
                            bases[b] + offset, source, length);
                        unsigned released = 0, context = 0;
                        const SkrBlockCacheResource resource = {&released, 3, record_release, &context};
                        assert(skr_block_cache_put_resource(&cache, &entry, payload, sizeof payload,
                            &resource) == SKR_BLOCK_CACHE_OK);
                        assert(skr_block_cache_revalidate_image(&cache, UINT64_MAX, bytes, 2) == 0);
                        assert(skr_block_cache_revalidate_image(&cache, bases[b] + 4,
                            bytes + 4, image_size) == (size_t)remove);
                        assert(skr_block_cache_entry_count(&cache) == (size_t)!remove);
                        assert(skr_block_cache_byte_count(&cache) ==
                            (remove ? 0 : length + sizeof payload + resource.bytes));
                        assert(released == (unsigned)remove && context == released);
                        SkrBlockCacheView view;
                        assert(lookup(&cache, &entry, &view) == !remove);
                        if (!remove) {
                            assert(view.source_size == length && !memcmp(view.source, source, length));
                            assert(view.payload_size == sizeof payload && !memcmp(view.payload, payload, sizeof payload));
                            assert(view.resource == &released);
                        } else {
                            assert(!view.source && !view.payload && !view.resource);
                        }
                        skr_block_cache_destroy(&cache);
                        assert(released == 1 && context == 1);
                    }
                }
            }
        }
    }
}

int main(void) {
    image_boundary_matrix_fixture();
    exact_key_and_ownership_fixture();
    lru_and_replacement_fixture();
    invalidation_fixture();
    address_boundary_and_invalid_fixture();
    prefix_and_image_fixture();
    resource_budget_and_replacement_fixture();
    resource_invalidation_and_teardown_fixture();
    puts("block cache regression: ok");
    return 0;
}
