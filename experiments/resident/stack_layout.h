/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_STACK_LAYOUT_H
#define SKR_RESIDENT_LAB_STACK_LAYOUT_H
#include "stack_budget.h"

/* Pure arithmetic for an explicitly supplied virtual aperture [base,end).
 * Does not establish VA canonicality, physical ownership or MMU protection.
 * Every stack has a lower guard, then its rounded usable region. */
struct skr_lab_stack_span { uint64_t guard_begin, stack_begin, stack_end; };
static inline int skr_lab_stack_at(uint64_t base, uint64_t end,
    uint64_t count, uint64_t usable, uint64_t guard_pages, uint64_t granule,
    uint64_t physical_limit, uint64_t index, struct skr_lab_stack_span *out)
{
    struct skr_lab_stack_budget budget;
    if (!out || index >= count || end <= base ||
        !skr_lab_measure_stacks(count,usable,guard_pages,granule,physical_limit,
                                end-base,&budget)) return 0;
    if (base % granule || end % granule) return 0;
    uint64_t stride = budget.virtual_bytes / count;
    uint64_t begin = base + index * stride;
    struct skr_lab_stack_span result = {
        begin, begin + (stride-budget.per_stack), begin + stride
    };
    *out = result;
    return 1;
}
#endif
