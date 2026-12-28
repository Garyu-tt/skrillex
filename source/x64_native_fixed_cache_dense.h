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

#ifdef SKR_X64_FIXED_CACHE_PACKED
/* [0, RING) code ring | entries | replacement bytes | ring head. */
enum {
    SKR_X64_DENSE_METADATA_BYTES =
        SKR_X64_FIXED_CACHE_SLOTS * sizeof(SkrX64FixedCacheEntry),
#ifdef SKR_X64_PACKED_RING_TEST_BYTES
    SKR_X64_PACKED_RING_BYTES = SKR_X64_PACKED_RING_TEST_BYTES, /* wrap stress */
#else
    SKR_X64_PACKED_RING_BYTES =
        (SKR_NATIVE_CODE_BARE_METAL_BYTES - SKR_X64_DENSE_METADATA_BYTES -
         SKR_X64_FIXED_CACHE_SETS - 16) & ~63u,
#endif
    /* One block: up to 64 KiB of code followed by its guest bytes. */
    SKR_X64_PACKED_BLOCK_BYTES = 64 * 1024 + 1024,
    SKR_X64_DENSE_METADATA_OFFSET = SKR_X64_PACKED_RING_BYTES,
    SKR_X64_DENSE_VICTIM_OFFSET =
        SKR_X64_DENSE_METADATA_OFFSET + SKR_X64_DENSE_METADATA_BYTES,
    SKR_X64_PACKED_HEAD_OFFSET =
        (SKR_X64_DENSE_VICTIM_OFFSET + SKR_X64_FIXED_CACHE_SETS + 7) & ~7u,
    SKR_X64_DENSE_TOTAL_BYTES = SKR_X64_PACKED_HEAD_OFFSET + 8
};
_Static_assert(SKR_NATIVE_CODE_BARE_METAL_BYTES >= 8u * 1024u * 1024u,
               "packed layout needs at least an 8 MiB arena");
_Static_assert(SKR_X64_PACKED_RING_BYTES >= SKR_X64_PACKED_BLOCK_BYTES &&
               SKR_X64_PACKED_RING_BYTES % 64 == 0 &&
               SKR_X64_DENSE_TOTAL_BYTES <= SKR_NATIVE_CODE_BARE_METAL_BYTES,
               "ring, metadata and replacement bytes must fit");
_Static_assert(SKR_X64_DENSE_METADATA_OFFSET %
                   _Alignof(SkrX64FixedCacheEntry) == 0,
               "mapped metadata alignment");
#else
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
_Static_assert(SKR_NATIVE_CODE_BARE_METAL_BYTES >= 8u * 1024u * 1024u,
               "dense layout needs at least an 8 MiB arena");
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

#endif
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
#ifdef SKR_X64_FIXED_CACHE_PACKED
    memset(arena + SKR_X64_PACKED_HEAD_OFFSET, 0, 8);
#endif
}

#ifdef SKR_X64_FIXED_CACHE_PACKED
/* The head counts every byte ever handed out (including wrap padding), so a
 * block at `pos` is intact exactly while head <= pos + RING. */
static inline uint64_t *skr_x64_packed_head(uint8_t *arena)
{
    return (uint64_t *)(void *)(arena + SKR_X64_PACKED_HEAD_OFFSET);
}
/* Drop an entry whose code the ring has since handed out again. */
static inline void skr_x64_packed_expire(SkrX64FixedCacheEntry *entry, uint64_t head)
{
    if (entry->code_size && head > entry->code_pos + SKR_X64_PACKED_RING_BYTES)
        entry->code_size = 0;
}
static inline void skr_x64_packed_expire_set(SkrX64FixedCacheEntry *slots,
                                             uint64_t pc, uint64_t head)
{
    SkrX64FixedCacheEntry *entry = slots + SKR_X64_FIXED_CACHE_WAYS *
        (skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS);
    for (unsigned way = 0; way < SKR_X64_FIXED_CACHE_WAYS; ++way)
        skr_x64_packed_expire(entry + way, head);
}
_Static_assert(SKR_X64_PACKED_BLOCK_BYTES >= 64 * 1024 + SKR_X64_FIXED_CACHE_WINDOW,
               "guest bytes must not shrink the largest block");
/* Emit at the head, skipping to the start of the ring when the block does not
 * fit before its end. The `kept` guest bytes follow the code, so both expire
 * together. The head moves before anything can use the new bytes. */
static inline SkrAarch64EmitStatus skr_x64_packed_emit(
    const UsirProgram *program, uint8_t *arena, const uint8_t *guest, size_t kept,
    uint8_t **code, uint64_t *position, SkrAarch64EmitResult *result)
{
    uint64_t *head = skr_x64_packed_head(arena);
    const size_t offset = (size_t)(*head % SKR_X64_PACKED_RING_BYTES);
    const size_t largest = SKR_X64_PACKED_BLOCK_BYTES - kept;
    size_t room = SKR_X64_PACKED_RING_BYTES - offset;
    if (room > SKR_X64_PACKED_BLOCK_BYTES) room = SKR_X64_PACKED_BLOCK_BYTES;
    *code = arena + offset;
    *position = *head;
    SkrAarch64EmitStatus status = SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL;
    result->code_size = 0;
    if (room > kept)
        status = skr_aarch64_emit_machine(program, *code, room - kept, result);
    if (status == SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL && room < SKR_X64_PACKED_BLOCK_BYTES &&
        result->code_size <= largest) {
        *head += SKR_X64_PACKED_RING_BYTES - offset;
        room = SKR_X64_PACKED_BLOCK_BYTES;
        *code = arena;
        *position = *head;
        status = skr_aarch64_emit_machine(program, *code, largest, result);
    }
    /* A failed emission may have written anything inside its capacity. */
    if (status != SKR_AARCH64_EMIT_OK) {
        *head += room;
        return status;
    }
#if defined(SKR_AARCH64_COPYPROP) && !defined(SKR_AARCH64_STATIC_REGS)
    result->code_size = skr_aarch64_drop_moves(*code, result->code_size);
#endif
    memcpy(*code + result->code_size, guest, kept);
    *head += (result->code_size + kept + 63u) & ~(size_t)63u;
    return status;
}
/* As skr_x64_packed_emit, for code that already exists. */
static inline int skr_x64_packed_place(uint8_t *arena, const uint8_t *source, size_t size,
                                       const uint8_t *guest, size_t kept,
                                       uint8_t **code, uint64_t *position)
{
    uint64_t *head = skr_x64_packed_head(arena);
    if (!size || size > SKR_X64_PACKED_BLOCK_BYTES - kept) return 0;
    size_t offset = (size_t)(*head % SKR_X64_PACKED_RING_BYTES);
    if (offset + size + kept > SKR_X64_PACKED_RING_BYTES) {
        *head += SKR_X64_PACKED_RING_BYTES - offset;
        offset = 0;
    }
    *code = arena + offset;
    *position = *head;
    *head += (size + kept + 63u) & ~(size_t)63u;
    memcpy(*code, source, size);
    memcpy(*code + size, guest, kept);
    return 1;
}
#ifdef SKR_X64_DIRECT_LINKS
#ifdef SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC
#define SKR_X64_SYNC_CODE(code, size) \
    SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC((const uint8_t *)(const void *)(code), (size))
#else
#define SKR_X64_SYNC_CODE(code, size) \
    __builtin___clear_cache((char *)(code), (char *)(code) + (size))
#endif
#define SKR_X64_UNLINKED UINT32_C(0x14000001) /* b .+4 */
#define SKR_X64_UNLINKED_CALL UINT32_C(0x94000002) /* bl .+8 */

/* Every branch that leaves the block was pointed at another one. Undone before
 * the block's words move, since the offsets are relative. */
static inline void skr_x64_packed_unlink(uint8_t *code, size_t size)
{
    const int32_t words = (int32_t)(size / 4);
    for (int32_t at = 0; at < words; ++at) {
        uint32_t w;
        memcpy(&w, code + at * 4, 4);
        /* b, or the bl of a linked call */
        if ((w & UINT32_C(0x7c000000)) != UINT32_C(0x14000000)) continue;
        const int32_t target = at + ((int32_t)(w << 6) >> 6);
        if (target >= 0 && target < words) continue;
        const uint32_t back = w >> 31 ? SKR_X64_UNLINKED_CALL : SKR_X64_UNLINKED;
        memcpy(code + at * 4, &back, 4);
        SKR_X64_SYNC_CODE(code + at * 4, 4);
    }
}
#endif

#ifdef SKR_AARCH64_STATIC_REGS
/* Most blocks run once, and the optimiser costs more than it could save there,
 * so it runs when a block is wanted a second time, before anything can chain to
 * it. The code only shrinks, in place. Returns nonzero if it has to be
 * published again. */
static inline int skr_x64_packed_optimize(uint8_t *code, SkrX64FixedCacheEntry *entry)
{
    if (entry->optimized) return 0;
    entry->optimized = 1;
#ifdef SKR_X64_DIRECT_LINKS
    skr_x64_packed_unlink(code, entry->code_size);
#endif
    const size_t size = skr_aarch64_drop_moves(code, entry->code_size);
    memmove(code + size, entry->guest, entry->kept);
    entry->guest = code + size;
    entry->code_size = size;
    return 1;
}
#endif

/* Second chance: move a hot block's position-independent code and its guest
 * bytes to the head. The caller must publish it (cache maintenance) before
 * executing it. */
static inline uint8_t *skr_x64_packed_promote(uint8_t *arena, SkrX64FixedCacheEntry *entry)
{
    uint64_t *head = skr_x64_packed_head(arena);
    const size_t used = entry->code_size + entry->kept;
    const size_t length = (used + 63u) & ~(size_t)63u;
    size_t offset = (size_t)(*head % SKR_X64_PACKED_RING_BYTES);
    const size_t source = (size_t)(entry->code_pos % SKR_X64_PACKED_RING_BYTES);
    if (offset + length > SKR_X64_PACKED_RING_BYTES) {
        *head += SKR_X64_PACKED_RING_BYTES - offset;
        offset = 0;
    }
#ifdef SKR_X64_DIRECT_LINKS
    skr_x64_packed_unlink(arena + source, entry->code_size);
#endif
    memmove(arena + offset, arena + source, used);
    entry->guest = arena + offset + entry->code_size;
    entry->code_pos = *head;
    entry->uses = 0;
    *head += length;
    return arena + offset;
}
#endif

#ifndef SKR_X64_FIXED_CACHE_PACKED
/* As skr_x64_dense_emit, for code that already exists. */
static inline int skr_x64_dense_place(uint8_t *arena, size_t index, const uint8_t *source,
                                      size_t size, uint8_t **code)
{
    if (!size || size > SKR_X64_DENSE_OVERFLOW_BYTES) return 0;
    *code = arena + (size <= SKR_X64_FIXED_CACHE_SLOT_BYTES
                         ? index * SKR_X64_FIXED_CACHE_SLOT_BYTES
                         : SKR_X64_DENSE_OVERFLOW_OFFSET);
    memcpy(*code, source, size);
    return 1;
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
#endif
