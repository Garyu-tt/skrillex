/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_LOAD_LAYOUT_H
#define SKR_RESIDENT_LAB_LOAD_LAYOUT_H
#include <stddef.h>
#include <stdint.h>

/* Experimental #346: caller-supplied half-open physical intervals. This
 * validates arithmetic and ownership conflicts, not a Tegra memory map,
 * authenticated image, MMU policy, executable contents or launch permission.
 * Every interval must have a representable exclusive end. No allocations,
 * I/O or hardware access. Fixed bounds make pairwise checking predictable. */
enum { SKR_LAB_R=1, SKR_LAB_W=2, SKR_LAB_X=4,
       SKR_LAB_MAX_SEGMENTS=16, SKR_LAB_MAX_RESERVED=32 };
struct skr_lab_span { uint64_t start, size; };
struct skr_lab_segment { struct skr_lab_span span; unsigned flags; };
static inline int skr_lab_span_valid(struct skr_lab_span s)
{
    return s.size && s.size <= UINT64_MAX-s.start;
}
static inline int skr_lab_contains(struct skr_lab_span a, struct skr_lab_span b)
{
    return skr_lab_span_valid(a) && skr_lab_span_valid(b) &&
           b.start >= a.start && b.start-a.start <= a.size &&
           b.size <= a.size-(b.start-a.start);
}
static inline int skr_lab_overlaps(struct skr_lab_span a, struct skr_lab_span b)
{
    /* Precondition: both spans have been validated. */
    return a.start < b.start+b.size && b.start < a.start+a.size;
}
static inline int skr_lab_validate_layout(struct skr_lab_span aperture,
    const struct skr_lab_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count, uint64_t entry)
{
    if (!skr_lab_span_valid(aperture) || !segments || !count ||
        count>SKR_LAB_MAX_SEGMENTS || reserved_count>SKR_LAB_MAX_RESERVED ||
        (reserved_count && !reserved) || (entry & 3u)) return 0;
    for (size_t i=0;i<reserved_count;i++) {
        if (!skr_lab_contains(aperture,reserved[i])) return 0;
        for (size_t j=0;j<i;j++)
            if (skr_lab_overlaps(reserved[i],reserved[j])) return 0;
    }
    int entry_ok=0;
    for (size_t i=0;i<count;i++) {
        struct skr_lab_span s=segments[i].span;
        unsigned f=segments[i].flags;
        if (!skr_lab_contains(aperture,s) || !(f&SKR_LAB_R) ||
            (f & ~(unsigned)(SKR_LAB_R|SKR_LAB_W|SKR_LAB_X)) ||
            ((f&SKR_LAB_W) && (f&SKR_LAB_X))) return 0;
        for (size_t j=0;j<i;j++)
            if (skr_lab_overlaps(s,segments[j].span)) return 0;
        for (size_t j=0;j<reserved_count;j++)
            if (skr_lab_overlaps(s,reserved[j])) return 0;
        if ((f&SKR_LAB_X) && skr_lab_contains(s,(struct skr_lab_span){entry,4}))
            entry_ok=1;
    }
    return entry_ok;
}
#endif
