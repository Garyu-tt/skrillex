/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "skrillex/x64_cpuid.h"

#if defined(SKR_DIAGNOSTIC_PROBE_AMD64_V1) && \
    (!defined(SKR_DIAGNOSTIC_TRACK_OS_XMM) || !defined(SKR_DIAGNOSTIC_X87_SOFTFLOAT) || \
     !defined(SKR_DIAGNOSTIC_SSE_SOFTFLOAT) || !defined(SKR_DIAGNOSTIC_SSE_UNMASKED))
#error "The isolated AMD64-v1 probe requires both numerical backends and SSE traps"
#endif

SkrX64CpuidResult skr_x64_cpuid(const SkrX64MmuConfig *paging,
                                 uint32_t leaf, uint32_t subleaf) {
    SkrX64CpuidResult result = {0};
    /* The implemented leaves have no nonzero subleaves. */
    (void)subleaf;
    if (!paging) return result;

    switch (leaf) {
    case 0:
        result.eax = 7;
#if defined(SKR_DIAGNOSTIC_PROBE_AMD64_V1)
        /* A recognized virtual CPU vendor is part of the baseline profile.
         * glibc 2.39 skips leaf 1 for an unknown vendor, regardless of its
         * reported feature mask. This does not identify the physical host. */
        result.ebx = UINT32_C(0x756e6547); /* GenuineIntel, EBX/EDX/ECX. */
        result.edx = UINT32_C(0x49656e69);
        result.ecx = UINT32_C(0x6c65746e);
#else
        /* Vendor ID bytes in EBX, EDX, ECX order: SkrillexCPU! */
        result.ebx = UINT32_C(0x69726b53);
        result.edx = UINT32_C(0x78656c6c);
        result.ecx = UINT32_C(0x21555043);
#endif
        break;
    case 1:
        result.eax = UINT32_C(6) << 8; /* Family 6, model and stepping zero. */
        result.edx = (UINT32_C(1) << 4) | (UINT32_C(1) << 5) | (UINT32_C(1) << 6) |
                     (UINT32_C(1) << 8) | (UINT32_C(1) << 13) | (UINT32_C(1) << 15);
        /* TSC, MSR, PAE, CX8 (CMPXCHG8B), PGE, CMOV. CX16 remains absent. */
#if defined(SKR_DIAGNOSTIC_PROBE_AMD64_V1)
        /* Fault-finding experiment only, not a feature-completeness claim.
         * Its runner prints an explicit warning. Never enable by default. */
        result.edx |= UINT32_C(0x07800001); /* FPU/MMX/FXSR/SSE/SSE2. */
#elif defined(SKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87) && defined(SKR_DIAGNOSTIC_TRACK_OS_XMM)
        /* Isolated boot experiment only. Do not ship this CPUID override. */
        result.edx |= UINT32_C(1);
#endif

        break;
    case UINT32_C(0x80000000):
        result.eax = UINT32_C(0x80000008);
        break;
    case UINT32_C(0x80000001):
        result.edx = (UINT32_C(1) << 11) | (UINT32_C(1) << 29); /* SYSCALL, LM */
        if (paging->nx_enabled) result.edx |= UINT32_C(1) << 20;
        if (paging->allow_1g_pages) result.edx |= UINT32_C(1) << 26;
        break;
    case UINT32_C(0x80000008):
        result.eax = (UINT32_C(48) << 8) | (paging->physical_address_bits & UINT32_C(0xff));
        break;
    }
    return result;
}
