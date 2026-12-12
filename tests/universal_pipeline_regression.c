/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/aarch64_emit.h"
#include "skrillex/block_cache.h"
#include "skrillex/x86_lift.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    static const uint8_t x86[] = {
        0xb8, 0x78, 0x56, 0x34, 0x12, /* mov eax,12345678h */
        0x89, 0xc1                    /* mov ecx,eax */
    };
    const uint32_t guest_pc = UINT32_C(0x00400000);
    UsirProgram program;
    SkrX86LiftResult lift;
    SkrAarch64EmitResult emission;
    usir_program_init(&program);

    assert(skr_x86_lift_block(x86, sizeof x86, guest_pc, &program, &lift) ==
           USIR_STATUS_OK);
    assert(lift.instruction_count == 2 &&
           lift.end == SKR_X86_LIFT_INPUT_END);
    assert(skr_aarch64_emit_machine(&program, NULL, 0, &emission) ==
           SKR_AARCH64_EMIT_OK);
    assert(emission.code_size > 0 && emission.code_size <= 256);
    uint8_t generated[256];
    memset(generated, 0, sizeof generated);
    assert(skr_aarch64_emit_machine(&program, generated, sizeof generated,
                                    &emission) == SKR_AARCH64_EMIT_OK);

    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 4, 1024) == SKR_BLOCK_CACHE_OK);
    SkrBlockCacheKey key = {
        SKR_GUEST_ARCH_X86, 32, guest_pc, x86, sizeof x86};
    assert(skr_block_cache_put(&cache, &key, generated,
                               emission.code_size) == SKR_BLOCK_CACHE_OK);

    uint8_t expected_first_word[4];
    memcpy(expected_first_word, generated, sizeof expected_first_word);
    memset(generated, 0xa5, emission.code_size);
    SkrBlockCacheView view;
    int found = 0;
    assert(skr_block_cache_lookup(&cache, &key, &view, &found) ==
           SKR_BLOCK_CACHE_OK);
    assert(found && view.payload_size == emission.code_size);
    assert(memcmp(view.payload, expected_first_word,
                  sizeof expected_first_word) == 0);

    uint8_t changed_source[sizeof x86];
    memcpy(changed_source, x86, sizeof x86);
    changed_source[0] ^= 1;
    SkrBlockCacheKey changed = key;
    changed.source = changed_source;
    assert(skr_block_cache_lookup(&cache, &changed, &view, &found) ==
           SKR_BLOCK_CACHE_OK);
    assert(!found);

    size_t invalidated = 0;
    assert(skr_block_cache_invalidate_write(&cache, guest_pc + 5, 1,
                                             &invalidated) ==
           SKR_BLOCK_CACHE_OK);
    assert(invalidated == 1 && skr_block_cache_entry_count(&cache) == 0);

    skr_block_cache_destroy(&cache);
    usir_program_free(&program);
    puts("x86 -> USIR -> AArch64 -> cache integration: PASS");
    return 0;
}
