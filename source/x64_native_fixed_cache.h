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
enum {
    SKR_X64_FIXED_CACHE_SLOTS = 128,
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
typedef struct SkrX64FixedCacheEntry {
    uint64_t pc, published_pe;
    size_t available, limit, code_size;
    int system;
    SkrX64LiftResult lift;
    uint8_t bytes[SKR_X64_FIXED_CACHE_WINDOW];
} SkrX64FixedCacheEntry;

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
    return ((pc >> 1) ^ (pc >> 7)) % SKR_X64_FIXED_CACHE_SLOTS;
}
static inline int skr_x64_fixed_cache_match(const SkrX64FixedCacheEntry *entry,
    uint64_t pc, const uint8_t *bytes, size_t available, size_t limit, int system)
{
    return entry->code_size && entry->pc == pc && entry->available == available &&
        available <= sizeof entry->bytes &&
        (entry->limit == limit ||
         (entry->lift.end != SKR_X64_LIFT_INSTRUCTION_LIMIT &&
          entry->lift.instruction_count < limit &&
          entry->lift.instruction_count < entry->limit)) &&
        entry->system == system && !memcmp(entry->bytes, bytes, available);
}
#ifdef SKR_X64_FIXED_CACHE_2WAY
enum { SKR_X64_FIXED_CACHE_SETS = SKR_X64_FIXED_CACHE_SLOTS / 2 };
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS % 2 == 0, "two-way geometry");
static inline SkrX64FixedCacheEntry *skr_x64_fixed_cache_select(
    SkrX64FixedCacheEntry *slots, const uint8_t *victim,
    uint64_t pc, const uint8_t *bytes, size_t available, size_t limit,
    int system, int *hit)
{
    size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
    SkrX64FixedCacheEntry *pair = slots + 2 * set;
    for (unsigned way = 0; way < 2; ++way) {
        if (skr_x64_fixed_cache_match(pair + way, pc, bytes, available, limit, system)) {
            *hit = 1;
            return pair + way;
        }
    }
    *hit = 0;
    if (!pair[0].code_size) return pair;
    if (!pair[1].code_size) return pair + 1;
    return pair + (victim[set] & 1u);
}
static inline void skr_x64_fixed_cache_touch(
    SkrX64FixedCacheEntry *slots, uint8_t *victim, SkrX64FixedCacheEntry *entry)
{
    size_t index = (size_t)(entry - slots);
    victim[index / 2] = (uint8_t)((index & 1u) ^ 1u);
}
#endif
static inline void skr_x64_fixed_cache_publish(SkrX64FixedCacheEntry *entry,
    uint64_t pc, const uint8_t *bytes, size_t available, size_t limit,
    int system, const SkrX64LiftResult *lift, size_t code_size)
{
    entry->code_size = 0;
    if (!available || available > sizeof entry->bytes || !code_size) return;
    entry->pc = pc;
    entry->available = available;
    entry->limit = limit;
    entry->system = system;
    entry->lift = *lift;
    memcpy(entry->bytes, bytes, available);
    entry->code_size = code_size;
}
#endif
