/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_FILE_LAYOUT_H
#define SKR_RESIDENT_LAB_FILE_LAYOUT_H
#include "load_layout.h"

/* Experimental #346, not an ELF parser or loader. Each descriptor maps a
 * file-backed prefix followed by a zero-fill tail. The source offset is
 * relative to a caller-supplied image of image_size bytes, not a pointer.
 * Source slices may overlap (read-only reuse); physical page ownership is
 * checked by the existing page validator. No copying, zeroing, allocation,
 * image authentication, source/destination alias proof, or launch permission.
 * A real loader must establish all of these separately. */
struct skr_lab_file_segment {
    struct skr_lab_segment memory;
    uint64_t file_offset, file_size;
};
static inline int skr_lab_validate_file_layout(struct skr_lab_span aperture,
    const struct skr_lab_file_segment *segments, size_t count,
    const struct skr_lab_span *reserved, size_t reserved_count,
    uint64_t entry, uint64_t granule, uint64_t image_size)
{
    if (!segments || !count || count>SKR_LAB_MAX_SEGMENTS || !image_size)
        return 0;
    struct skr_lab_segment memory[SKR_LAB_MAX_SEGMENTS];
    int entry_backed=0;
    for (size_t i=0;i<count;i++) {
        const struct skr_lab_file_segment *s=&segments[i];
        if (s->file_offset>image_size || s->file_size>image_size-s->file_offset ||
            s->file_size>s->memory.span.size) return 0;
        memory[i]=s->memory;
        if ((s->memory.flags&SKR_LAB_X) &&
            skr_lab_contains((struct skr_lab_span){s->memory.span.start,s->file_size},
                             (struct skr_lab_span){entry,4})) entry_backed=1;
    }
    return entry_backed && skr_lab_validate_page_layout(aperture,memory,count,
        reserved,reserved_count,entry,granule);
}
#endif
