/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESIDENT_LAB_STACK_BUDGET_H
#define SKR_RESIDENT_LAB_STACK_BUDGET_H
#include <stdint.h>

/* #346 lab only: uniform stacks, each with an unmapped guard below it.
 * Physical bytes can feed skr_lab_overhead.stacks. Virtual bytes are a
 * separate aperture requirement, not RAM. No addresses or mappings proved. */
struct skr_lab_stack_budget { uint64_t per_stack, physical, virtual_bytes; };
static inline int skr_lab_measure_stacks(uint64_t count, uint64_t usable,
    uint64_t guard_pages, uint64_t granule, uint64_t physical_limit,
    uint64_t virtual_limit, struct skr_lab_stack_budget *out)
{
    if (!out || !count || !usable || !guard_pages ||
        (granule != 4096 && granule != 16384 && granule != 65536)) return 0;
    uint64_t pages = usable / granule + (usable % granule != 0);
    if (pages > UINT64_MAX / granule || guard_pages > UINT64_MAX / granule) return 0;
    uint64_t stack = pages * granule, guard = guard_pages * granule;
    if (stack > UINT64_MAX - guard) return 0;
    uint64_t span = stack + guard;
    if (count > physical_limit / stack || count > virtual_limit / span) return 0;
    struct skr_lab_stack_budget result = {stack, count * stack, count * span};
    *out = result;
    return 1;
}
#endif
