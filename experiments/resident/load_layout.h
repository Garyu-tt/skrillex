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
/* Conservative page mapping contract: each rounded segment footprint owns
 * its pages exclusively, even if adjacent segments have identical flags.
 * Caller supplies the intended granule; this does not probe hardware.
 * Reserved byte ranges cannot be exposed by any rounded mapping. */
static inline int skr_lab_page_footprint(struct skr_lab_span span,
    uint64_t granule, struct skr_lab_span *out)
{
    if (!out || !skr_lab_span_valid(span) ||
        (granule != 4096 && granule != 16384 && granule != 65536)) return 0;
    const uint64_t mask=granule-1;
    const uint64_t start=span.start & ~mask;
    const uint64_t end=span.start+span.size;
    const uint64_t padding=(granule-(end & mask)) & mask;
    if (padding>UINT64_MAX-end) return 0;
    *out=(struct skr_lab_span){start,end+padding-start};
    return 1;
}
static inline int skr_lab_validate_page_layout(struct skr_lab_span aperture,
    const struct skr_lab_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule)
{
    if (!skr_lab_validate_layout(aperture,segments,count,reserved,reserved_count,entry))
        return 0;
    struct skr_lab_span pages[SKR_LAB_MAX_SEGMENTS];
    for (size_t i=0;i<count;i++) {
        if (!skr_lab_page_footprint(segments[i].span,granule,&pages[i]) ||
            !skr_lab_contains(aperture,pages[i])) return 0;
        for (size_t j=0;j<i;j++)
            if (skr_lab_overlaps(pages[i],pages[j])) return 0;
        for (size_t j=0;j<reserved_count;j++)
            if (skr_lab_overlaps(pages[i],reserved[j])) return 0;
    }
    return 1;
}
#endif
