/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_BATCH_COPY_PLAN_H
#define SKR_RESIDENT_LAB_BATCH_COPY_PLAN_H
#include "copy_plan.h"

/* Experimental #346: construct the entire plan before publishing any entry.
 * On success only the first count entries are written, in descriptor order.
 * On refusal the output is unchanged. The caller provides capacity in entries,
 * stable descriptors and disjoint writable output storage. The existing
 * single-segment planner remains the authority for coordinates; at most 16
 * calls are made. No physical memory operations or launch authorization. */
static inline int skr_lab_plan_all_copies(struct skr_lab_span aperture,
    struct skr_lab_span readable, struct skr_lab_span source,
    const struct skr_lab_file_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule, struct skr_lab_copy_plan *out,
    size_t capacity)
{
    if (!out || !count || count>SKR_LAB_MAX_SEGMENTS || capacity<count)
        return 0;
    struct skr_lab_copy_plan staged[SKR_LAB_MAX_SEGMENTS];
    for (size_t i=0;i<count;i++) {
        if (!skr_lab_plan_copy(aperture,readable,source,segments,count,
            reserved,reserved_count,entry,granule,i,&staged[i])) return 0;
    }
    for (size_t i=0;i<count;i++) out[i]=staged[i];
    return 1;
}
#endif
