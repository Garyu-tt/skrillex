/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "skrillex/x64_cpuid.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_result(SkrX64CpuidResult actual, SkrX64CpuidResult expected) {
    assert(actual.eax == expected.eax && actual.ebx == expected.ebx &&
           actual.ecx == expected.ecx && actual.edx == expected.edx);
}

static void check_basic(const SkrX64MmuConfig *paging) {
    const SkrX64CpuidResult vendor = skr_x64_cpuid(paging, 0, 0);
    uint8_t bytes[12];
    const uint32_t words[] = {vendor.ebx, vendor.edx, vendor.ecx};
    for (unsigned word = 0; word < 3; ++word) {
        for (unsigned byte = 0; byte < 4; ++byte)
            bytes[4 * word + byte] = (uint8_t)(words[word] >> (8 * byte));
    }
#ifdef SKR_DIAGNOSTIC_PROBE_AMD64_V1
    assert(vendor.eax == 7 && memcmp(bytes, "GenuineIntel", sizeof bytes) == 0);
    const uint32_t feature_edx = UINT32_C(0x0780a171);
#else
    assert(vendor.eax == 7 && memcmp(bytes, "SkrillexCPU!", sizeof bytes) == 0);
#if defined(SKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87) && defined(SKR_DIAGNOSTIC_TRACK_OS_XMM)
    const uint32_t feature_edx = UINT32_C(0xa171);
#else
    const uint32_t feature_edx = UINT32_C(0xa170);
#endif
#endif
    check_result(skr_x64_cpuid(paging, 0, UINT32_MAX), vendor);

    const SkrX64CpuidResult version = {.eax = UINT32_C(0x600), .edx = feature_edx};
    check_result(skr_x64_cpuid(paging, 1, 0), version);
    check_result(skr_x64_cpuid(paging, 1, UINT32_MAX), version);

    const SkrX64CpuidResult zero = {0};
    for (uint32_t leaf = 2; leaf <= 8; ++leaf)
        check_result(skr_x64_cpuid(paging, leaf, 0), zero);
    check_result(skr_x64_cpuid(paging, 7, 1), zero);
    check_result(skr_x64_cpuid(paging, 7, UINT32_MAX), zero);
    check_result(skr_x64_cpuid(paging, UINT32_C(0x40000000), 0), zero);
}

static void check_extended(void) {
    SkrX64MmuConfig paging = {.physical_address_bits = 48};
    const SkrX64CpuidResult maximum = {.eax = UINT32_C(0x80000008)};
    const SkrX64CpuidResult zero = {0};
    check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000000), 3), maximum);
    for (uint32_t leaf = UINT32_C(0x80000002); leaf <= UINT32_C(0x80000007); ++leaf)
        check_result(skr_x64_cpuid(&paging, leaf, 0), zero);
    check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000009), 0), zero);
    check_result(skr_x64_cpuid(&paging, UINT32_MAX, UINT32_MAX), zero);

    for (unsigned features = 0; features < 4; ++features) {
        paging.nx_enabled = features & 1u;
        paging.allow_1g_pages = features >> 1;
        const uint32_t edx = UINT32_C(0x20000800) |
                             (paging.nx_enabled ? UINT32_C(0x00100000) : 0) |
                             (paging.allow_1g_pages ? UINT32_C(0x04000000) : 0);
        const SkrX64CpuidResult expected = {.edx = edx};
        check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000001), 0), expected);
        check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000001), UINT32_MAX), expected);
    }

    for (unsigned bits = 32; bits <= 52; ++bits) {
        paging.physical_address_bits = bits;
        const SkrX64CpuidResult widths = {.eax = UINT32_C(0x3000) + bits};
        check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000008), 0), widths);
        paging.cr3 = UINT64_MAX;
        paging.write_protect = 1;
        check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000008), UINT32_MAX), widths);
    }
}

int main(void) {
    const SkrX64MmuConfig paging = {.physical_address_bits = 48, .nx_enabled = 1};
    const SkrX64CpuidResult zero = {0};
    check_basic(&paging);
    check_extended();
    check_result(skr_x64_cpuid(NULL, 0, 0), zero);
    check_result(skr_x64_cpuid(NULL, UINT32_C(0x80000008), 0), zero);
    puts("AMD64 deterministic guest CPUID profile: PASS");
    return 0;
}
