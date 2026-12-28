/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_X64_NATIVE_FIXED_CACHE_H
#define SKR_X64_NATIVE_FIXED_CACHE_H

#include "skrillex/x64_lift.h"
#include "skrillex/x64_run.h"
#include <string.h>

/* Internal, arena-leased metadata. A hit always compares a fresh executable
 * view; neither guest physical addresses nor hashes establish identity.
 * The caller holds an exclusive lease over the fixed executable arena.
 * Sync and guest MMU/permission checks remain the runner's responsibility. */
#if defined(SKR_X64_FIXED_CACHE_PACKED) && \
    (!defined(SKR_X64_FIXED_CACHE_DENSE) || !defined(SKR_X64_FIXED_CACHE_2WAY))
#error packed code requires the dense two-way profile
#endif
#ifndef SKR_X64_PACKED_SLOTS
#define SKR_X64_PACKED_SLOTS 24576 /* smaller values are for collision tests */
#endif
enum {
#ifdef SKR_X64_FIXED_CACHE_PACKED
    /* Code and the guest bytes that identify it are packed into a ring in
     * what the entries leave of the arena. SLOT_BYTES no longer bounds a block. */
    SKR_X64_FIXED_CACHE_SLOTS = SKR_X64_PACKED_SLOTS,
    SKR_X64_FIXED_CACHE_SLOT_BYTES = 4096,
#elif defined(SKR_X64_FIXED_CACHE_DENSE)
    SKR_X64_FIXED_CACHE_SLOTS = 1536,
    SKR_X64_FIXED_CACHE_SLOT_BYTES = 4096,
#else
    SKR_X64_FIXED_CACHE_SLOTS = 128,
#endif
    SKR_X64_FIXED_CACHE_WINDOW = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15
};
typedef struct SkrX64FixedCacheLease { unsigned busy; } SkrX64FixedCacheLease;
/* Session owner serializes lifecycle and keeps this object alive until end.
 * No external writes to the executable arena while the lease is held. */
typedef struct SkrX64FixedCacheSession {
    uintptr_t arena;
    SkrX64FixedCacheLease call;
} SkrX64FixedCacheSession;
int skr_x64_fixed_session_begin(SkrX64FixedCacheSession *session);
int skr_x64_fixed_session_end(SkrX64FixedCacheSession *session);
SkrX64RunStatus skr_x64_fixed_session_run(SkrX64FixedCacheSession *session,
    const SkrMachine *machine, const SkrX64MmuConfig *paging,
    const SkrX64SystemConfig *system, uint64_t code_start, size_t code_size,
    SkrX64SystemState *state, size_t budget, SkrX64RunResult *result);
/* Packed entries start on a cache line: a hit reads the key below and the head
 * of `lift`, one line each, out of a table far larger than the data cache. */
typedef struct SkrX64FixedCacheEntry {
#ifdef SKR_X64_FIXED_CACHE_PACKED
    _Alignas(64)
#endif
    uint64_t pc;
    uint64_t published_pe;
    size_t code_size;
    uint32_t available, limit;
    int system;
    uint16_t has_access;  /* lift.memory_access.width != 0 */
    uint8_t cannot_fail;  /* no error path once needs_defined flags are defined */
    uint8_t needs_defined;
    uint8_t overwrites_flags; /* a predecessor may leave the flags unwritten */
    uint8_t optimized;        /* skr_aarch64_drop_moves has run over the code */
#ifdef SKR_X64_FIXED_CACHE_PACKED
    uint32_t uses;      /* hits since the code was last written */
    uint32_t kept;      /* guest bytes that identify the block */
    uint64_t code_pos;  /* monotonic ring position of the code */
    uint8_t *guest;     /* in the ring, right after the code */
#endif
    SkrX64LiftResult lift;
#ifndef SKR_X64_FIXED_CACHE_PACKED
    uint8_t bytes[SKR_X64_FIXED_CACHE_WINDOW];
#endif
} SkrX64FixedCacheEntry;
static inline const uint8_t *skr_x64_fixed_cache_bytes(const SkrX64FixedCacheEntry *entry)
{
#ifdef SKR_X64_FIXED_CACHE_PACKED
    return entry->guest;
#else
    return entry->bytes;
#endif
}

static inline int skr_x64_fixed_cache_acquire(SkrX64FixedCacheLease *lease)
{
    return !__atomic_exchange_n(&lease->busy, 1, __ATOMIC_ACQUIRE);
}
static inline void skr_x64_fixed_cache_release(SkrX64FixedCacheLease *lease)
{
    __atomic_store_n(&lease->busy, 0, __ATOMIC_RELEASE);
}
static inline size_t skr_x64_fixed_cache_index(uint64_t pc)
{
    return ((pc >> 1) ^ (pc >> 7) ^ (pc >> 18)) % SKR_X64_FIXED_CACHE_SLOTS;
}
#if defined(SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD) && \
    (SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD != 1 || !defined(SKR_X64_FIXED_CACHE_DENSE))
#error memory lookahead requires the opt-in dense fixed cache
#endif
#ifdef SKR_X64_FIXED_CACHE_PACKED
/* How many of the fetched bytes a new entry has to keep: never fewer than
 * prefix_size or match can ask for. Endings that do not identify themselves
 * keep, and compare, the whole window they were translated from. */
static inline size_t skr_x64_fixed_cache_kept(const SkrX64LiftResult *lift,
                                              size_t available, size_t limit)
{
    const size_t n = lift->bytes_consumed;
    if (!n || n > available) return available;
    switch (lift->end) {
    case SKR_X64_LIFT_DIRECT_BRANCH:
    case SKR_X64_LIFT_CONDITIONAL_BRANCH:
    case SKR_X64_LIFT_RETURN:
    case SKR_X64_LIFT_MEMORY_INSTRUCTION:
    case SKR_X64_LIFT_INSTRUCTION_LIMIT:
        return n;
#ifdef SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD
    case SKR_X64_LIFT_MEMORY_BOUNDARY:
        if (!lift->needs_more && lift->stop_offset == n &&
            lift->instruction_count < limit && available - n >= 15)
            return n + 15;
        return available;
#endif
    default:
        (void)limit;
        return available;
    }
}
#endif
/* Only self-contained endings are identified by their consumed bytes.
 * The dense experiment below also verifies the instruction responsible
 * for a memory boundary. Other dependent ends still take the full path. */
static inline size_t skr_x64_fixed_cache_prefix_size(
    const SkrX64FixedCacheEntry *entry, uint64_t pc, size_t available,
    size_t limit, int system)
{
    if (!entry->code_size || entry->pc != pc || entry->system != system ||
        !entry->lift.bytes_consumed ||
        entry->lift.bytes_consumed > entry->available ||
        entry->available > SKR_X64_FIXED_CACHE_WINDOW ||
        entry->lift.bytes_consumed > available ||
        !entry->lift.instruction_count || entry->lift.instruction_count > limit ||
        !(entry->limit == limit ||
          (entry->lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT &&
           entry->lift.instruction_count < limit &&
           entry->lift.instruction_count < entry->limit)))
        return 0;
    switch (entry->lift.end) {
    case SKR_X64_LIFT_DIRECT_BRANCH:
    case SKR_X64_LIFT_CONDITIONAL_BRANCH:
    case SKR_X64_LIFT_RETURN:
    case SKR_X64_LIFT_MEMORY_INSTRUCTION:
    case SKR_X64_LIFT_INSTRUCTION_LIMIT:
    case SKR_X64_LIFT_SYSCALL: /* the SYSCALL's bytes are among those consumed */
        return entry->lift.bytes_consumed;
#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
    /* A block that stops before an instruction the lifter does not take is
     * still right for as long as its own bytes are: the general loop reads that
     * instruction afresh. At worst a changed one is no longer drawn into the
     * block. Without this every block before an SSE instruction or an indirect
     * call misses the fast path. */
    case SKR_X64_LIFT_UNSUPPORTED:
        return entry->lift.bytes_consumed;
#endif
#ifdef SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD
    case SKR_X64_LIFT_MEMORY_BOUNDARY: {
        /* lift_block_limit stopped before a successfully decoded memory
         * instruction. Compare a full x86 instruction window at that PC,
         * including prefixes, ModR/M, SIB, displacement and immediate.
         * Speculative bytes never extend guest retirement or A-bit commits.
         * A short or changed probe still falls back to the full fetch. */
        const size_t n = entry->lift.bytes_consumed;
        const size_t lookahead = 15;
        if (entry->lift.needs_more || entry->lift.stop_offset != n ||
            entry->lift.instruction_count >= limit ||
            entry->lift.instruction_count >= entry->limit ||
            entry->available - n < lookahead || available - n < lookahead)
            return 0;
        return n + lookahead;
    }
#endif
    default:
        return 0;
    }
}
static inline int skr_x64_fixed_cache_match(const SkrX64FixedCacheEntry *entry,
    uint64_t pc, const uint8_t *bytes, size_t available, size_t limit, int system)
{
    return entry->code_size && entry->pc == pc && entry->available == available &&
        available <= SKR_X64_FIXED_CACHE_WINDOW &&
        (entry->limit == limit ||
         (entry->lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT &&
          entry->lift.instruction_count < limit &&
          entry->lift.instruction_count < entry->limit)) &&
        entry->system == system &&
#ifdef SKR_X64_FIXED_CACHE_PACKED
        !memcmp(entry->guest, bytes, entry->kept);
#else
        !memcmp(entry->bytes, bytes, available);
#endif
}
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
/* Classify only after the real lookup has failed. No extra code read, memcmp,
 * page walk, or replacement decision is needed. Priority follows match's
 * metadata checks; all metadata matching on a known miss means bytes differ. */
static inline void skr_x64_fixed_cache_count_miss(SkrX64FixedCacheStats *stats,
    const SkrX64FixedCacheEntry *entry, uint64_t pc, size_t available,
    size_t limit, int system)
{
    uint64_t *reason;
    if (!entry->code_size) reason = &stats->miss_empty;
    else if (entry->pc != pc) reason = &stats->miss_pc;
    else if (entry->available != available || available > SKR_X64_FIXED_CACHE_WINDOW)
        reason = &stats->miss_span;
    else if (!(entry->limit == limit ||
          (entry->lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT &&
           entry->lift.instruction_count < limit &&
           entry->lift.instruction_count < entry->limit)))
        reason = &stats->miss_budget;
    else if (entry->system != system) reason = &stats->miss_system;
    else reason = &stats->miss_bytes;
    skr_x64_fixed_stats_add(reason, 1, &stats->overflow);
}

/* Called only when prefix_size returned zero. Distinguish an ineligible
 * metadata key from a valid key whose ending needs the following bytes/span. */
static inline void skr_x64_fixed_cache_count_prefix_skip(SkrX64FixedCacheStats *stats,
    const SkrX64FixedCacheEntry *entry, uint64_t pc, size_t available,
    size_t limit, int system)
{
    const int key_ok = entry->code_size && entry->pc == pc && entry->system == system &&
        entry->lift.bytes_consumed && entry->lift.bytes_consumed <= entry->available &&
        entry->available <= SKR_X64_FIXED_CACHE_WINDOW && entry->lift.bytes_consumed <= available &&
        entry->lift.instruction_count && entry->lift.instruction_count <= limit &&
        (entry->limit == limit ||
         (entry->lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT &&
          entry->lift.instruction_count < limit && entry->lift.instruction_count < entry->limit));
    skr_x64_fixed_stats_add(key_ok ? &stats->prefix_skip_tail : &stats->prefix_skip_key,
                            1, &stats->overflow);
}
#endif
#if defined(SKR_X64_FIXED_CACHE_2WAY) || defined(SKR_X64_FIXED_CACHE_4WAY)
#ifdef SKR_X64_FIXED_CACHE_4WAY
#if SKR_X64_FIXED_CACHE_4WAY != 1 || defined(SKR_X64_FIXED_CACHE_2WAY) || !defined(SKR_X64_FIXED_CACHE_DENSE)
#error four-way comparison requires dense geometry and replaces the two-way flag
#endif
enum { SKR_X64_FIXED_CACHE_WAYS = 4 };
#else
enum { SKR_X64_FIXED_CACHE_WAYS = 2 };
#endif
enum { SKR_X64_FIXED_CACHE_SETS = SKR_X64_FIXED_CACHE_SLOTS / SKR_X64_FIXED_CACHE_WAYS };
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS % SKR_X64_FIXED_CACHE_WAYS == 0, "set geometry");
static inline SkrX64FixedCacheEntry *skr_x64_fixed_cache_select(
    SkrX64FixedCacheEntry *slots, const uint8_t *victim,
    uint64_t pc, const uint8_t *bytes, size_t available, size_t limit,
    int system, int *hit)
{
    size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
    SkrX64FixedCacheEntry *base = slots + SKR_X64_FIXED_CACHE_WAYS * set;
    for (unsigned way = 0; way < SKR_X64_FIXED_CACHE_WAYS; ++way) {
        if (skr_x64_fixed_cache_match(base + way, pc, bytes, available, limit, system)) {
            *hit = 1;
            return base + way;
        }
    }
    *hit = 0;
    if (!base[0].code_size) return base;
    if (!base[1].code_size) return base + 1;
#ifdef SKR_X64_FIXED_CACHE_4WAY
    if (!base[2].code_size) return base + 2;
    if (!base[3].code_size) return base + 3;
#endif
    return base + (victim[set] & (SKR_X64_FIXED_CACHE_WAYS - 1u));
}
static inline void skr_x64_fixed_cache_touch(
    SkrX64FixedCacheEntry *slots, uint8_t *victim, SkrX64FixedCacheEntry *entry)
{
    size_t index = (size_t)(entry - slots);
#ifdef SKR_X64_FIXED_CACHE_4WAY
    /* One byte per set. Two-bit way IDs run from LRU (low) to MRU
     * (high). Zero denotes a freshly reset set, initially 0,1,2,3.
     * Keep older IDs, shift newer IDs down and append the touched way.
     * Invalidated slots remain in the permutation and fill before eviction. */
    const unsigned way = index % 4;
    uint8_t *state = victim + index / 4;
    const unsigned order = *state ? *state : 0xe4u;
    if ((order >> 6) == way) return;
    const unsigned keep = (order & 3u) == way ? 0u :
                          ((order >> 2) & 3u) == way ? 3u : 15u;
    *state = (uint8_t)((order & keep) | ((order >> 2) & ~keep) | (way << 6));
#else
    victim[index / 2] = (uint8_t)((index & 1u) ^ 1u);
#endif
}
#endif
static inline void skr_x64_fixed_cache_publish(SkrX64FixedCacheEntry *entry,
    uint64_t pc, const uint8_t *bytes, size_t available, size_t limit,
    int system, const SkrX64LiftResult *lift, size_t code_size)
{
    entry->code_size = 0;
    if (!available || available > SKR_X64_FIXED_CACHE_WINDOW || !code_size) return;
#if defined(SKR_X64_FIXED_CACHE_DENSE) && !defined(SKR_X64_FIXED_CACHE_PACKED)
    /* The shared overflow region is deliberately never a cache entry. */
    if (code_size > SKR_X64_FIXED_CACHE_SLOT_BYTES) return;
#endif
    entry->pc = pc;
    entry->available = (uint32_t)available;
    entry->limit = (uint32_t)limit;
    entry->system = system;
    entry->lift = *lift;
    entry->has_access = lift->memory_access.width != 0;
    entry->cannot_fail = 0; /* The emitter's caller knows better. */
    entry->needs_defined = 0;
    entry->overwrites_flags = 0;
    entry->optimized = 0;
#ifdef SKR_X64_FIXED_CACHE_PACKED
    /* The bytes went into the ring with the code; the caller points at them. */
    (void)bytes;
    entry->kept = (uint32_t)skr_x64_fixed_cache_kept(lift, available, limit);
#else
    memcpy(entry->bytes, bytes, available);
#endif
    entry->code_size = code_size;
}
#endif
