/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_FIXED_CACHE_STATS_H
#define SKRILLEX_X64_FIXED_CACHE_STATS_H

#include <stdint.h>

/* Opt-in observations, never input to execution or replacement policy.
 * Lookup outcomes precede A-bit/data/native validation; they are not executed
 * hits. A miss reason describes the selected replacement slot, not a proof of
 * compulsory/capacity/conflict misses. Counters saturate independently; after
 * overflow, arithmetic partition identities must not be used. */
#define SKR_X64_FIXED_STATS_FIELDS(X) \
    X(lookups) X(hit_prefix) X(hit_full) X(misses) \
    X(miss_empty) X(miss_pc) X(miss_span) X(miss_budget) X(miss_system) X(miss_bytes) \
    X(prefix_skip_key) X(prefix_skip_tail) X(prefix_probes) \
    X(prefix_matches) X(prefix_short) X(prefix_changed) \
    X(full_fetches) X(full_fetch_short) X(fetch_ad_commits) X(fetch_ad_retries) \
    X(lift_attempts) X(lift_failures) X(emit_attempts) X(emit_success) X(emit_failures) \
    X(emitter_calls) X(overflow_retries) X(overflow_executions)

/* emit_* describes logical block emission, including a dense overflow retry.
 * emitter_calls counts every actual emitter invocation; overflow_retries is
 * the subset retrying the 4 KiB preflight in the 64 KiB uncached area.
 * overflow_executions counts entries into generated overflow code, including
 * a subsequent IR fault: it is neither publication nor guest retirement. */

typedef struct SkrX64FixedCacheStats {
#define SKR_FIXED_STATS_FIELD(name) uint64_t name;
    SKR_X64_FIXED_STATS_FIELDS(SKR_FIXED_STATS_FIELD)
#undef SKR_FIXED_STATS_FIELD
    unsigned overflow;
} SkrX64FixedCacheStats;

static inline void skr_x64_fixed_stats_add(uint64_t *counter, uint64_t value,
                                         unsigned *overflow)
{
    if (value > UINT64_MAX - *counter) {
        *counter = UINT64_MAX;
        *overflow = 1;
    } else {
        *counter += value;
    }
}

static inline void skr_x64_fixed_stats_accumulate(SkrX64FixedCacheStats *total,
                                                 const SkrX64FixedCacheStats *part)
{
#define SKR_FIXED_STATS_ADD(name) \
    skr_x64_fixed_stats_add(&total->name, part->name, &total->overflow);
    SKR_X64_FIXED_STATS_FIELDS(SKR_FIXED_STATS_ADD)
#undef SKR_FIXED_STATS_ADD
    total->overflow |= part->overflow;
}

#endif
