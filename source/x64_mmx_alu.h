/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X64_MMX_ALU_H
#define SKR_X64_MMX_ALU_H
#include <stdint.h>

/* Original MMX packed add/subtract and bitwise families. This helper has
 * no architectural side effects: the executor owns faults and retirement. */
static inline int skr_x64_mmx_alu(unsigned opcode, uint64_t left, uint64_t right,
                                 uint64_t *result) {
    switch (opcode) {
    case 0xdb: *result = left & right; return 1;
    case 0xdf: *result = ~left & right; return 1;
    case 0xeb: *result = left | right; return 1;
    case 0xef: *result = left ^ right; return 1;
    default: break;
    }
    unsigned saturation;
    switch (opcode) {
    case 0xfc: case 0xfd: case 0xfe: case 0xf8: case 0xf9: case 0xfa:
        saturation = 0; break;
    case 0xec: case 0xed: case 0xe8: case 0xe9:
        saturation = 1; break;
    case 0xdc: case 0xdd: case 0xd8: case 0xd9:
        saturation = 2; break;
    default: return 0;
    }
    const unsigned bits = 8u << (opcode & 3u);
    const int subtract = !(opcode & 4u);
    const uint64_t modulus = UINT64_C(1) << bits;
    const uint64_t mask = modulus - 1;
    uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += bits) {
        const uint64_t a = (left >> shift) & mask, b = (right >> shift) & mask;
        uint64_t lane;
        if (saturation == 1) {
            /* Convert explicitly; avoid implementation-defined narrowing or
             * signed overflow, including the 16-bit saturation endpoints. */
            const int64_t sa = (int64_t)a - (a & (modulus >> 1) ? (int64_t)modulus : 0);
            const int64_t sb = (int64_t)b - (b & (modulus >> 1) ? (int64_t)modulus : 0);
            int64_t sum = subtract ? sa - sb : sa + sb;
            const int64_t minimum = -(int64_t)(modulus >> 1);
            const int64_t maximum = (int64_t)(modulus >> 1) - 1;
            if (sum < minimum) sum = minimum;
            if (sum > maximum) sum = maximum;
            lane = (uint64_t)sum;
        } else if (saturation == 2) {
            lane = subtract ? (a < b ? 0 : a - b) : (a + b > mask ? mask : a + b);
        } else {
            lane = subtract ? a - b : a + b;
        }
        value |= (lane & mask) << shift;
    }
    *result = value;
    return 1;
}
#endif
