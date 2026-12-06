/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_STACK_LOOKUP_H
#define SKR_RESIDENT_LAB_STACK_LOOKUP_H
#include "stack_budget.h"

/* Classify a byte in the occupied stack aperture, not in spare capacity.
 * Pure lab arithmetic: no proof of canonical VA, mapping or access rights.
 * Return zero and preserve output on invalid configuration or address. */
struct skr_lab_stack_location { uint64_t index, offset; int guard; };
static inline int skr_lab_locate_stack(uint64_t base, uint64_t end,
    uint64_t count, uint64_t usable, uint64_t guards, uint64_t granule,
    uint64_t physical_limit, uint64_t address, struct skr_lab_stack_location *out)
{
    struct skr_lab_stack_budget budget;
    if (!out || end <= base || address < base || address >= end ||
        !skr_lab_measure_stacks(count,usable,guards,granule,physical_limit,
                                end-base,&budget)) return 0;
    if (base % granule || end % granule) return 0;
    uint64_t delta=address-base;
    if (delta >= budget.virtual_bytes) return 0;
    uint64_t stride=budget.virtual_bytes/count;
    uint64_t offset=delta%stride, guard_bytes=stride-budget.per_stack;
    struct skr_lab_stack_location result={delta/stride,
        offset<guard_bytes?offset:offset-guard_bytes,offset<guard_bytes};
    *out=result;
    return 1;
}
#endif
