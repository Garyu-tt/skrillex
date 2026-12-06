/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_STACK_POINTER_H
#define SKR_RESIDENT_LAB_STACK_POINTER_H
#include "stack_layout.h"

/* Validate a 16-byte aligned AArch64 SP for an explicitly selected stack.
 * [sp,sp+live_bytes) must fit the rounded usable span. The exclusive end
 * is a valid empty SP, even when it coincides with another stack's guard.
 * Pure arithmetic only: no mapping, physical ownership or access proof. */
static inline int skr_lab_validate_stack_pointer(uint64_t base, uint64_t end,
    uint64_t count, uint64_t usable, uint64_t guards, uint64_t granule,
    uint64_t physical_limit, uint64_t index, uint64_t sp, uint64_t live_bytes)
{
    struct skr_lab_stack_span span;
    if (!skr_lab_stack_at(base,end,count,usable,guards,granule,
                         physical_limit,index,&span)) return 0;
    return sp%16==0 && sp>=span.stack_begin && sp<=span.stack_end &&
           live_bytes<=span.stack_end-sp;
}
#endif
