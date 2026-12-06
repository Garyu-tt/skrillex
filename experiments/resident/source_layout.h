/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_SOURCE_LAYOUT_H
#define SKR_RESIDENT_LAB_SOURCE_LAYOUT_H
#include "file_layout.h"

/* Experimental #346: validate a contiguous immutable staged image, using
 * caller-authoritative physical coordinates for source and destinations.
 * Require the whole image (not just used slices) to be within readable RAM
 * and disjoint from every rounded destination footprint, including BSS and
 * padding. A staging reservation may overlap the source, not destinations.
 * No proof of physical identity, immutability, mapping or actual loading. */
static inline int skr_lab_validate_source_layout(struct skr_lab_span aperture,
    struct skr_lab_span readable, struct skr_lab_span source,
    const struct skr_lab_file_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule)
{
    if (!skr_lab_contains(readable,source) ||
        !skr_lab_validate_file_layout(aperture,segments,count,reserved,
            reserved_count,entry,granule,source.size)) return 0;
    for (size_t i=0;i<count;i++) {
        struct skr_lab_span pages;
        if (!skr_lab_page_footprint(segments[i].memory.span,granule,&pages) ||
            skr_lab_overlaps(source,pages)) return 0;
    }
    return 1;
}
#endif
