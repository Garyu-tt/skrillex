/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef SKRILLEX_X64_CPUID_H
#define SKRILLEX_X64_CPUID_H

#include <stdint.h>

#include "skrillex/x64_mmu.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SkrX64CpuidResult {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
} SkrX64CpuidResult;

/*
 * Return the prepared AMD64 system profile's guest-visible CPU information.
 * The MMU configuration supplies the guest's implemented memory features.
 * A null configuration or an unsupported leaf returns zero registers.
 */
SkrX64CpuidResult skr_x64_cpuid(const SkrX64MmuConfig *paging,
                                 uint32_t leaf, uint32_t subleaf);

#ifdef __cplusplus
}
#endif

#endif
