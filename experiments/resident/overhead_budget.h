/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_OVERHEAD_BUDGET_H
#define SKR_RESIDENT_LAB_OVERHEAD_BUDGET_H
#include "load_budget.h"

/* Experimental #346: caller supplies additional simultaneous committed bytes,
 * not estimates of overlapping ranges. Zero means no additional bytes for
 * that category. This arithmetic does not establish provenance, allocation,
 * granule rounding, real memory availability or permission to launch. */
struct skr_lab_overhead { uint64_t tables, stacks, resident; };
struct skr_lab_total_budget {
    struct skr_lab_load_budget load;
    struct skr_lab_overhead overhead;
    uint64_t total_bytes;
};
static inline int skr_lab_measure_total(struct skr_lab_span aperture,
    struct skr_lab_span readable, struct skr_lab_span source,
    const struct skr_lab_file_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule, uint64_t budget,
    struct skr_lab_overhead overhead, struct skr_lab_total_budget *out)
{
    if (!out || overhead.tables>budget) return 0;
    uint64_t remaining=budget-overhead.tables;
    if (overhead.stacks>remaining) return 0;
    remaining-=overhead.stacks;
    if (overhead.resident>remaining) return 0;
    remaining-=overhead.resident;
    struct skr_lab_total_budget result;
    if (!skr_lab_measure_load(aperture,readable,source,segments,count,reserved,
        reserved_count,entry,granule,remaining,&result.load)) return 0;
    result.overhead=overhead;
    result.total_bytes=budget-remaining+result.load.simultaneous_bytes;
    *out=result;
    return 1;
}
#endif
