/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X64_MMX_ALU_H
#define SKR_X64_MMX_ALU_H
#include <stdint.h>

/* Original MMX integer arithmetic, shifts, comparison and permutation. This helper has
 * no architectural side effects: the executor owns faults and retirement. */
static inline int skr_x64_mmx_alu(unsigned opcode, uint64_t left, uint64_t right,
                                 uint64_t *result) {
    if ((opcode & 0xffu) == 0x70u) { /* PSHUFW: the order byte sits above the opcode. */
        const unsigned order = opcode >> 8;
        uint64_t value = 0;
        for (unsigned lane = 0; lane < 4; ++lane)
            value |= ((right >> (16u * ((order >> (2u * lane)) & 3u))) & 0xffffu) << (16u * lane);
        *result = value;
        return 1;
    }
    if (opcode == 0xe4) { /* PMULHUW */
        uint64_t value = 0;
        for (unsigned shift = 0; shift < 64; shift += 16)
            value |= ((((left >> shift) & 0xffffu) * ((right >> shift) & 0xffffu)) >> 16) << shift;
        *result = value;
        return 1;
    }
    switch (opcode) {
    case 0xd4: *result = left + right; return 1; /* PADDQ */
    case 0xfb: *result = left - right; return 1; /* PSUBQ */
    case 0xf4: /* PMULUDQ */
        *result = (left & UINT64_C(0xffffffff)) * (right & UINT64_C(0xffffffff));
        return 1;
    case 0xdb: *result = left & right; return 1;
    case 0xdf: *result = ~left & right; return 1;
    case 0xeb: *result = left | right; return 1;
    case 0xef: *result = left ^ right; return 1;
    default: break;
    }
    if ((opcode >= 0xd1 && opcode <= 0xd3) || opcode == 0xe1 || opcode == 0xe2 ||
        (opcode >= 0xf1 && opcode <= 0xf3)) {
        const unsigned bits = 8u << (opcode & 3u);
        const uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
        const int arithmetic = opcode == 0xe1 || opcode == 0xe2;
        const int left_shift = opcode >= 0xf1;
        uint64_t value = 0;
        for (unsigned shift = 0; shift < 64; shift += bits) {
            const uint64_t lane = (left >> shift) & mask;
            const int negative = arithmetic && (lane & (UINT64_C(1) << (bits - 1)));
            uint64_t moved;
            /* The complete unsigned count is tested before narrowing. Unlike
             * scalar shifts, MMX does not mask a count to five or six bits. */
            if (right >= bits) moved = negative ? mask : 0;
            else if (left_shift) moved = (lane << (unsigned)right) & mask;
            else {
                moved = lane >> (unsigned)right;
                if (negative) moved |= mask ^ (mask >> (unsigned)right);
            }
            value |= moved << shift;
        }
        *result = value;
        return 1;
    }
    if (opcode == 0xd5 || opcode == 0xe5 || opcode == 0xf5) {
        uint64_t value = 0;
        int64_t pair = 0;
        for (unsigned lane = 0; lane < 4; ++lane) {
            const uint64_t a = (left >> (16u * lane)) & 0xffffu;
            const uint64_t b = (right >> (16u * lane)) & 0xffffu;
            const int64_t sa = (int64_t)a - (a & 0x8000u ? 65536 : 0);
            const int64_t sb = (int64_t)b - (b & 0x8000u ? 65536 : 0);
            const int64_t product = sa * sb;
            if (opcode == 0xf5) {
                pair += product;
                if (lane & 1u) {
                    /* 8000*8000 + 8000*8000 wraps to 80000000. Compute
                     * in int64_t, then truncate the packed doubleword. */
                    value |= ((uint64_t)pair & UINT64_C(0xffffffff)) << ((lane - 1u) * 16u);
                    pair = 0;
                }
            } else {
                const unsigned high = opcode == 0xe5 ? 16 : 0;
                value |= (((uint64_t)product >> high) & 0xffffu) << (16u * lane);
            }
        }
        *result = value;
        return 1;
    }
    if ((opcode >= 0x64 && opcode <= 0x66) ||
        (opcode >= 0x74 && opcode <= 0x76)) {
        const unsigned bits = 8u << (opcode & 3u);
        const uint64_t sign = UINT64_C(1) << (bits - 1);
        const uint64_t mask = (sign << 1) - 1;
        uint64_t value = 0;
        for (unsigned shift = 0; shift < 64; shift += bits) {
            const uint64_t a = (left >> shift) & mask, b = (right >> shift) & mask;
            /* Flipping the sign bit gives the order of the signed lanes. */
            if (opcode & 0x10u ? a == b : (a ^ sign) > (b ^ sign))
                value |= mask << shift;
        }
        *result = value;
        return 1;
    }
    if ((opcode >= 0x60 && opcode <= 0x62) ||
        (opcode >= 0x68 && opcode <= 0x6a)) {
        const unsigned bits = 8u << (opcode & 3u);
        const uint64_t mask = (UINT64_C(1) << bits) - 1;
        const unsigned half = opcode & 8u ? 32 : 0;
        uint64_t value = 0;
        for (unsigned shift = 0; shift < 32; shift += bits) {
            value |= ((left >> (half + shift)) & mask) << (2u * shift);
            value |= ((right >> (half + shift)) & mask) << (2u * shift + bits);
        }
        *result = value;
        return 1;
    }
    if (opcode == 0x63 || opcode == 0x67 || opcode == 0x6b) {
        const unsigned input_bits = opcode == 0x6b ? 32 : 16;
        const unsigned output_bits = input_bits / 2;
        const uint64_t modulus = UINT64_C(1) << input_bits;
        const uint64_t mask = (UINT64_C(1) << output_bits) - 1;
        const int64_t minimum = opcode == 0x67 ? 0 : -(int64_t)((mask + 1) / 2);
        const int64_t maximum = opcode == 0x67 ? (int64_t)mask : (int64_t)(mask / 2);
        uint64_t value = 0;
        for (unsigned half = 0; half < 2; ++half) {
            const uint64_t source = half ? right : left;
            for (unsigned shift = 0; shift < 64; shift += input_bits) {
                const uint64_t raw = (source >> shift) & (modulus - 1);
                /* PACKUSWB also interprets the input words as signed. */
                int64_t lane = (int64_t)raw - (raw & (modulus >> 1) ? (int64_t)modulus : 0);
                if (lane < minimum) lane = minimum;
                if (lane > maximum) lane = maximum;
                value |= ((uint64_t)lane & mask) << (half * 32u + shift / 2);
            }
        }
        *result = value;
        return 1;
    }
    if (opcode == 0xda || opcode == 0xde || opcode == 0xe0 || opcode == 0xf6) {
        /* PMINUB, PMAXUB, PAVGB and PSADBW work on unsigned bytes. */
        uint64_t value = 0, sum = 0;
        for (unsigned shift = 0; shift < 64; shift += 8) {
            const unsigned a = (left >> shift) & 0xffu, b = (right >> shift) & 0xffu;
            if (opcode == 0xf6) sum += a > b ? a - b : b - a;
            else value |= (uint64_t)(opcode == 0xda ? (a < b ? a : b)
                                     : opcode == 0xde ? (a > b ? a : b)
                                     : (a + b + 1u) >> 1) << shift;
        }
        *result = opcode == 0xf6 ? sum : value;
        return 1;
    }
    if (opcode == 0xe3 || opcode == 0xea || opcode == 0xee) {
        /* PAVGW (unsigned), PMINSW and PMAXSW (signed words). */
        uint64_t value = 0;
        for (unsigned shift = 0; shift < 64; shift += 16) {
            const unsigned a = (left >> shift) & 0xffffu, b = (right >> shift) & 0xffffu;
            unsigned lane = (a + b + 1u) >> 1;
            if (opcode != 0xe3) {
                /* Flipping the sign bit gives the order of the signed words. */
                const int smaller = (a ^ 0x8000u) < (b ^ 0x8000u);
                lane = (opcode == 0xea) == smaller ? a : b;
            }
            value |= (uint64_t)lane << shift;
        }
        *result = value;
        return 1;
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
