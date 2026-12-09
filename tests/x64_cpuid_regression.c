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
    assert(vendor.eax == 7 && memcmp(bytes, "SkrillexCPU!", sizeof bytes) == 0);
    check_result(skr_x64_cpuid(paging, 0, UINT32_MAX), vendor);

    const SkrX64CpuidResult version = {.eax = UINT32_C(0x600), .edx = UINT32_C(0xa060)};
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

static void check_leaf_isolation(void) {
    const uint32_t known[] = {0, 1, UINT32_C(0x80000000),
                              UINT32_C(0x80000001), UINT32_C(0x80000008)};
    const uint32_t subleaves[] = {0, 1, UINT32_C(0x80000000), UINT32_MAX};
    const SkrX64CpuidResult zero = {0};
    for (unsigned features = 0; features < 4; ++features) {
        for (unsigned bits = 32; bits <= 52; ++bits) {
            SkrX64MmuConfig paging = {.cr3 = UINT64_C(0x12345000),
                .physical_address_bits = bits, .write_protect = features & 1u,
                .nx_enabled = features & 1u, .allow_1g_pages = features >> 1,
                .cr4 = UINT64_C(0x20), .cr0_extra_flags = UINT64_C(2)};
            unsigned char before[sizeof paging];
            memcpy(before, &paging, sizeof paging);
            for (size_t i = 0; i < sizeof known / sizeof known[0]; ++i) {
                for (unsigned bit = 0; bit < 32; ++bit) {
                    const uint32_t leaf = known[i] ^ (UINT32_C(1) << bit);
                    int supported = 0;
                    for (size_t j = 0; j < sizeof known / sizeof known[0]; ++j)
                        if (leaf == known[j]) supported = 1;
                    if (supported) continue;
                    for (size_t j = 0; j < sizeof subleaves / sizeof subleaves[0]; ++j)
                        check_result(skr_x64_cpuid(&paging, leaf, subleaves[j]), zero);
                }
                for (size_t j = 0; j < sizeof subleaves / sizeof subleaves[0]; ++j)
                    check_result(skr_x64_cpuid(NULL, known[i], subleaves[j]), zero);
            }
            assert(memcmp(before, &paging, sizeof paging) == 0);
        }
    }
}

/* Independent MMU control bits must not masquerade as CPUID capabilities. */
static void check_supported_leaf_cross_product(void) {
    const uint32_t subleaves[] = {0, 1, UINT32_C(0x80000000), UINT32_MAX};
    const SkrX64CpuidResult vendor = {.eax = 7, .ebx = UINT32_C(0x69726b53),
        .ecx = UINT32_C(0x21555043), .edx = UINT32_C(0x78656c6c)};
    const SkrX64CpuidResult version = {.eax = UINT32_C(0x600), .edx = UINT32_C(0xa060)};
    const SkrX64CpuidResult maximum = {.eax = UINT32_C(0x80000008)};
    for (unsigned mask = 0; mask < 8; ++mask) {
        for (unsigned bits = 32; bits <= 52; ++bits) {
            for (unsigned controls = 0; controls < 2; ++controls) {
                SkrX64MmuConfig paging = {
                    .cr3 = controls ? UINT64_C(0x12345000) : 0,
                    .physical_address_bits = bits, .write_protect = mask & 1u,
                    .nx_enabled = (mask >> 1) & 1u, .allow_1g_pages = (mask >> 2) & 1u,
                    .cr4 = controls ? UINT64_C(0xb0) : UINT64_C(0x20),
                    .cr0_extra_flags = controls ? UINT64_C(0x40002) : 0};
                const SkrX64CpuidResult features = {.edx = UINT32_C(0x20000800) |
                    ((mask & 2u) ? UINT32_C(0x00100000) : 0) |
                    ((mask & 4u) ? UINT32_C(0x04000000) : 0)};
                const SkrX64CpuidResult widths = {.eax = UINT32_C(0x3000) + bits};
                unsigned char before[sizeof paging];
                memcpy(before, &paging, sizeof paging);
                for (size_t i = 0; i < sizeof subleaves / sizeof subleaves[0]; ++i) {
                    uint32_t subleaf = subleaves[i];
                    check_result(skr_x64_cpuid(&paging, 0, subleaf), vendor);
                    check_result(skr_x64_cpuid(&paging, 1, subleaf), version);
                    check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000000), subleaf), maximum);
                    check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000001), subleaf), features);
                    check_result(skr_x64_cpuid(&paging, UINT32_C(0x80000008), subleaf), widths);
                }
                assert(memcmp(before, &paging, sizeof paging) == 0);
            }
        }
    }
}

int main(void) {
    const SkrX64MmuConfig paging = {.physical_address_bits = 48, .nx_enabled = 1};
    const SkrX64CpuidResult zero = {0};
    check_basic(&paging);
    check_extended();
    check_leaf_isolation();
    check_supported_leaf_cross_product();
    check_result(skr_x64_cpuid(NULL, 0, 0), zero);
    check_result(skr_x64_cpuid(NULL, UINT32_C(0x80000008), 0), zero);
    puts("AMD64 deterministic guest CPUID profile: PASS");
    return 0;
}
