/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_X64_NATIVE_FIXED_CACHE_DENSE_H
#define SKR_X64_NATIVE_FIXED_CACHE_DENSE_H

#include "x64_native_fixed_cache.h"
#include "skrillex/aarch64_emit.h"

/* Experimental hosted raw-mmap layout. This is not a new permission scheme:
 * the adapter still owns one leased 8 MiB RWX mapping. Real bare-metal arrays
 * and per-block mmap/mprotect backends are outside this storage contract. */
#if !defined(SKR_X64_FIXED_CACHE_DENSE) || \
    !defined(SKR_X64_NATIVE_FIXED_CACHE) || \
    (!defined(SKR_X64_FIXED_CACHE_2WAY) && !defined(SKR_X64_FIXED_CACHE_4WAY)) || \
    !defined(SKR_NATIVE_CODE_BARE_METAL_TEST)
#error dense fixed cache requires a hosted-test fixed associative profile
#endif

enum {
    SKR_X64_DENSE_CODE_BYTES =
        SKR_X64_FIXED_CACHE_SLOTS * SKR_X64_FIXED_CACHE_SLOT_BYTES,
    SKR_X64_DENSE_OVERFLOW_OFFSET = SKR_X64_DENSE_CODE_BYTES,
    SKR_X64_DENSE_OVERFLOW_BYTES = 64 * 1024,
    SKR_X64_DENSE_METADATA_OFFSET =
        SKR_X64_DENSE_OVERFLOW_OFFSET + SKR_X64_DENSE_OVERFLOW_BYTES,
    SKR_X64_DENSE_METADATA_BYTES =
        SKR_X64_FIXED_CACHE_SLOTS * sizeof(SkrX64FixedCacheEntry),
    SKR_X64_DENSE_VICTIM_OFFSET =
        SKR_X64_DENSE_METADATA_OFFSET + SKR_X64_DENSE_METADATA_BYTES,
    SKR_X64_DENSE_TOTAL_BYTES =
        SKR_X64_DENSE_VICTIM_OFFSET + SKR_X64_FIXED_CACHE_SETS
};
_Static_assert(SKR_NATIVE_CODE_BARE_METAL_BYTES == 8u * 1024u * 1024u,
               "dense layout is qualified only for the existing 8 MiB arena");
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS == 1536 &&
               SKR_X64_FIXED_CACHE_SLOT_BYTES == 4096,
               "dense geometry mismatch");
_Static_assert(SKR_X64_FIXED_CACHE_SLOT_BYTES % 4 == 0 &&
               SKR_X64_DENSE_OVERFLOW_OFFSET % 4 == 0,
               "AArch64 instruction alignment");
_Static_assert(SKR_X64_DENSE_METADATA_OFFSET %
                   _Alignof(SkrX64FixedCacheEntry) == 0 &&
               SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT %
                   _Alignof(SkrX64FixedCacheEntry) == 0,
               "mapped metadata alignment");
_Static_assert(SKR_X64_DENSE_TOTAL_BYTES <= SKR_NATIVE_CODE_BARE_METAL_BYTES,
               "code, overflow, metadata and replacement bytes must fit");

/* Callers validate the complete mapping and hold its exclusive lease before
 * obtaining these typed views. The raw mmap storage has no declared C type. */
static inline SkrX64FixedCacheEntry *skr_x64_dense_entries(uint8_t *arena)
{
    return (SkrX64FixedCacheEntry *)(void *)(
        arena + SKR_X64_DENSE_METADATA_OFFSET);
}
static inline uint8_t *skr_x64_dense_victims(uint8_t *arena)
{
    return arena + SKR_X64_DENSE_VICTIM_OFFSET;
}
static inline void skr_x64_dense_reset(uint8_t *arena)
{
    memset(skr_x64_dense_entries(arena), 0, SKR_X64_DENSE_METADATA_BYTES);
    memset(skr_x64_dense_victims(arena), 0, SKR_X64_FIXED_CACHE_SETS);
}

/* OUTPUT_TOO_SMALL is a preflight result: no output bytes have been written.
 * Retrying the same program preserves the old 64 KiB admission ceiling. The
 * overflow buffer is uncached; callers must never publish its address/size. */
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
static inline SkrAarch64EmitStatus skr_x64_dense_emit_observed(
    const UsirProgram *program, uint8_t *arena, size_t index,
    uint8_t **code, SkrAarch64EmitResult *result, SkrX64FixedCacheStats *stats)
#else
static inline SkrAarch64EmitStatus skr_x64_dense_emit(
    const UsirProgram *program, uint8_t *arena, size_t index,
    uint8_t **code, SkrAarch64EmitResult *result)
#endif
{
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    if (stats) skr_x64_fixed_stats_add(&stats->emitter_calls, 1, &stats->overflow);
#endif
    if (!arena || !code || !result || index >= SKR_X64_FIXED_CACHE_SLOTS)
        return skr_aarch64_emit_machine(NULL, NULL, 0, result);
    *code = arena + index * SKR_X64_FIXED_CACHE_SLOT_BYTES;
    SkrAarch64EmitStatus status = skr_aarch64_emit_machine(
        program, *code, SKR_X64_FIXED_CACHE_SLOT_BYTES, result);
    if (status != SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL ||
        result->code_size > SKR_X64_DENSE_OVERFLOW_BYTES)
        return status;
    *code = arena + SKR_X64_DENSE_OVERFLOW_OFFSET;
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
    if (stats) {
        skr_x64_fixed_stats_add(&stats->overflow_retries, 1, &stats->overflow);
        skr_x64_fixed_stats_add(&stats->emitter_calls, 1, &stats->overflow);
    }
#endif
    return skr_aarch64_emit_machine(program, *code,
                                    SKR_X64_DENSE_OVERFLOW_BYTES, result);
}
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
/* Preserve the unobserved helper's source interface for other internal users.
 * Only the runner supplies its per-call result; counters never drive policy. */
static inline SkrAarch64EmitStatus skr_x64_dense_emit(
    const UsirProgram *program, uint8_t *arena, size_t index,
    uint8_t **code, SkrAarch64EmitResult *result)
{
    return skr_x64_dense_emit_observed(program, arena, index, code, result, NULL);
}
#endif
#endif
