/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_COPY_PLAN_H
#define SKR_RESIDENT_LAB_COPY_PLAN_H
#include "source_layout.h"

/* Experimental #346. Produce a page-clear then file-copy plan for one
 * segment only after validating the entire immutable layout. Clear includes
 * BSS and both page paddings; copy restores the file-backed prefix. A zero
 * copy length means no copy. Caller must keep descriptors stable and output
 * separate; actual address mapping, clearing, copying, permissions, cache
 * maintenance and launch remain outside this pure helper. */
struct skr_lab_copy_plan {
    struct skr_lab_span clear;
    uint64_t source, destination, bytes;
    unsigned final_flags;
};
static inline int skr_lab_plan_copy(struct skr_lab_span aperture,
    struct skr_lab_span readable, struct skr_lab_span source,
    const struct skr_lab_file_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule, size_t index,
    struct skr_lab_copy_plan *out)
{
    if (!out || index>=count || !skr_lab_validate_source_layout(aperture,
        readable,source,segments,count,reserved,reserved_count,entry,granule))
        return 0;
    const struct skr_lab_file_segment *s=&segments[index];
    struct skr_lab_span clear;
    if (!skr_lab_page_footprint(s->memory.span,granule,&clear)) return 0;
    *out=(struct skr_lab_copy_plan){clear,source.start+s->file_offset,
        s->memory.span.start,s->file_size,s->memory.flags};
    return 1;
}
#endif
