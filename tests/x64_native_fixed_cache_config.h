// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SKRILLEX_TESTS_X64_NATIVE_FIXED_CACHE_CONFIG_H
#define SKRILLEX_TESTS_X64_NATIVE_FIXED_CACHE_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#define SKR_X64_NATIVE_BORROWED 1
#define SKR_X64_NATIVE_FIXED_CACHE 1
#define SKR_X64_REFERENCE_BORROWED 1
#define SKR_X64_CACHE_ENTRIES 0
#define SKR_USIR_NO_HEAP 1
#define SKR_BLOCK_CACHE_NO_HEAP 1

#define SKR_NATIVE_CODE_BARE_METAL 1
#define SKR_NATIVE_CODE_BARE_METAL_TEST 1
#ifndef SKR_NATIVE_CODE_BARE_METAL_BYTES /* larger arenas: hosted console builds */
#define SKR_NATIVE_CODE_BARE_METAL_BYTES (8u * 1024u * 1024u)
#endif
#define SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT 4096u

uint8_t *skr_x64_native_borrowed_test_arena(void);
void skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t code_size);

#define SKR_NATIVE_CODE_BARE_METAL_BASE \
    ((uintptr_t)skr_x64_native_borrowed_test_arena())
#define SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC(code, code_size) \
    skr_x64_native_borrowed_test_sync((code), (code_size))

#endif
