/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
#include <stdio.h>
int main(void) {
    const uint32_t binary32[] = {0, 0x80000000u, 0x3f800000u, 0xbfc00000u, 0x00800000u, 0x7f7fffffu, 0x7f800000u};
    const uint64_t binary64[] = {0, UINT64_C(0x8000000000000000), UINT64_C(0x3ff0000000000000),
        UINT64_C(0xbff8000000000000), UINT64_C(0x0010000000000000),
        UINT64_C(0x7fefffffffffffff), UINT64_C(0xfff0000000000000)};
    uint8_t save[108];
    for (unsigned i = 0; i < sizeof binary32 / sizeof binary32[0]; ++i) {
        __asm__ volatile("fninit; flds %1; fnsave %0; fwait" : "=m"(save) : "m"(binary32[i]));
        if (fwrite(save+28, 10, 1, stdout) != 1) return 2;
    }
    for (unsigned i = 0; i < sizeof binary64 / sizeof binary64[0]; ++i) {
        __asm__ volatile("fninit; fldl %1; fnsave %0; fwait" : "=m"(save) : "m"(binary64[i]));
        if (fwrite(save+28, 10, 1, stdout) != 1) return 2;
    }
}
