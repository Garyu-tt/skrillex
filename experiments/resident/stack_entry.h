/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_STACK_ENTRY_H
#define SKR_RESIDENT_LAB_STACK_ENTRY_H
#include "stack_layout.h"

/* AArch64 descending-stack entry plan, 16-byte aligned. Zero frame means
 * SP equals the exclusive upper boundary, not a dereferenceable address.
 * A nonzero frame reserves [sp,stack_end), including alignment padding.
 * Pure lab arithmetic: does not initialize a frame, map memory or enter EL2. */
struct skr_lab_stack_entry { uint64_t stack_begin, sp, stack_end; };
static inline int skr_lab_plan_stack_entry(uint64_t base, uint64_t end,
    uint64_t count, uint64_t usable, uint64_t guards, uint64_t granule,
    uint64_t physical_limit, uint64_t index, uint64_t frame_bytes,
    struct skr_lab_stack_entry *out)
{
    struct skr_lab_stack_span span;
    if (!out || !skr_lab_stack_at(base,end,count,usable,guards,granule,
                                  physical_limit,index,&span)) return 0;
    uint64_t capacity=span.stack_end-span.stack_begin;
    if (frame_bytes>capacity) return 0;
    /* capacity is granule-aligned, so rounding a bounded frame cannot overflow. */
    uint64_t rounded=(frame_bytes/16+(frame_bytes%16!=0))*16;
    struct skr_lab_stack_entry result={span.stack_begin,span.stack_end-rounded,span.stack_end};
    *out=result;
    return 1;
}
#endif
