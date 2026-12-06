/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_LOAD_BUDGET_H
#define SKR_RESIDENT_LAB_LOAD_BUDGET_H
#include "source_layout.h"

/* Experimental #346. Account for the simultaneous immutable staging image
 * and exclusive rounded destination pages. Copy bytes count each segment's
 * file-backed prefix, even for reused source slices. The explicit budget is
 * for these spans only: page tables, stacks, runtime and other reservations
 * must be budgeted separately. No allocation, mapping or launch authority.
 * Descriptors must remain stable; out is separate and unchanged on refusal. */
struct skr_lab_load_budget {
    uint64_t staging_bytes, destination_bytes, copy_bytes, simultaneous_bytes;
};
static inline int skr_lab_measure_load(struct skr_lab_span aperture,
    struct skr_lab_span readable, struct skr_lab_span source,
    const struct skr_lab_file_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule, uint64_t budget,
    struct skr_lab_load_budget *out)
{
    if (!out || !skr_lab_validate_source_layout(aperture,readable,source,
        segments,count,reserved,reserved_count,entry,granule)) return 0;
    struct skr_lab_load_budget result={source.size,0,0,source.size};
    if (result.simultaneous_bytes>budget) return 0;
    for (size_t i=0;i<count;i++) {
        struct skr_lab_span pages;
        if (!skr_lab_page_footprint(segments[i].memory.span,granule,&pages) ||
            pages.size>budget-result.simultaneous_bytes ||
            segments[i].file_size>UINT64_MAX-result.copy_bytes) return 0;
        result.destination_bytes+=pages.size;
        result.copy_bytes+=segments[i].file_size;
        result.simultaneous_bytes+=pages.size;
    }
    *out=result;
    return 1;
}
#endif
