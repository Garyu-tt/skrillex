/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone native x86-64 witness; not a guest execution test.
 * cc -std=c11 -O2 -Wall -Wextra -Werror tests/x64_cpuid_prefix_native.c -o /tmp/cpuid-prefix
 * /tmp/cpuid-prefix
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if !defined(__x86_64__) || !(defined(__GNUC__) || defined(__clang__))
#error "This native witness requires an x86-64 GCC-compatible compiler"
#endif

#define RUN(bytes) __asm__ volatile(bytes "\n\t.byte 0x0f,0xa2" \
    : "=a"(out[0]), "=b"(out[1]), "=c"(out[2]), "=d"(out[3]) \
    : "0"(leaf), "2"(subleaf) : "memory")
#define REX_CASE(n, hex) case n: if (override) { RUN(".byte 0x66," #hex); } \
    else { RUN(".byte " #hex); } break

static void query(uint32_t leaf, uint32_t subleaf, unsigned override,
                  unsigned rex, uint32_t out[4]) {
    switch (rex) {
        case 0: if (override) { RUN(".byte 0x66"); } else { RUN(""); } break;
        REX_CASE(1,0x40); REX_CASE(2,0x41); REX_CASE(3,0x42); REX_CASE(4,0x43);
        REX_CASE(5,0x44); REX_CASE(6,0x45); REX_CASE(7,0x46); REX_CASE(8,0x47);
        REX_CASE(9,0x48); REX_CASE(10,0x49); REX_CASE(11,0x4a); REX_CASE(12,0x4b);
        REX_CASE(13,0x4c); REX_CASE(14,0x4d); REX_CASE(15,0x4e); REX_CASE(16,0x4f);
    }
}

int main(void) {
    /* Vendor and maximum supported leaves avoid per-core APIC-ID fields. */
    const uint32_t leaves[] = {0, UINT32_C(0x80000000)};
    unsigned comparisons = 0;
    for (size_t i=0; i<sizeof leaves/sizeof leaves[0]; ++i) {
        for (unsigned override=0; override<2; ++override) {
            for (unsigned rex=0; rex<=16; ++rex) {
                uint32_t before[4], actual[4], after[4];
                query(leaves[i],0,0,0,before);
                query(leaves[i],0,override,rex,actual);
                query(leaves[i],0,0,0,after);
                if (memcmp(before,after,sizeof before) || memcmp(before,actual,sizeof before)) {
                    fprintf(stderr,"CPUID mismatch or unstable baseline: leaf=%08x 66=%u rex=%u\n",
                            (unsigned)leaves[i],override,rex);
                    return 1;
                }
                ++comparisons;
            }
        }
    }
    printf("Native CPUID prefix comparisons: %u PASS\n",comparisons);
    return 0;
}
