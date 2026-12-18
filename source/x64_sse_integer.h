/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X64_SSE_INTEGER_H
#define SKR_X64_SSE_INTEGER_H
#include "x64_mmx_alu.h"

/* Two qwords describe one architectural XMM register. Lane-independent
 * operations reuse MMX arithmetic; pack/unpack and shift counts explicitly
 * follow 128-bit semantics. No CPU state or host floating point is touched. */
static inline int skr_x64_sse_integer(unsigned op, const uint64_t a[2],
                                       const uint64_t b[2], uint64_t out[2]) {
    if (op == 0x100 || op == 0x101) {
        const uint64_t count = b[0];
        out[0] = out[1] = 0;
        if (count >= 16) return 1;
        if (!count) { out[0] = a[0]; out[1] = a[1]; return 1; }
        if (count >= 8) {
            const unsigned bits = (unsigned)(count - 8) * 8;
            if (op == 0x101) out[1] = a[0] << bits;
            else out[0] = a[1] >> bits;
        } else {
            const unsigned bits = (unsigned)count * 8;
            if (op == 0x101) {
                out[0] = a[0] << bits; out[1] = (a[1] << bits) | (a[0] >> (64 - bits));
            } else {
                out[0] = (a[0] >> bits) | (a[1] << (64 - bits)); out[1] = a[1] >> bits;
            }
        }
        return 1;
    }
    if (op == 0x63 || op == 0x67 || op == 0x6b)
        return skr_x64_mmx_alu(op, a[0], a[1], &out[0]) &&
               skr_x64_mmx_alu(op, b[0], b[1], &out[1]);
    if ((op >= 0x60 && op <= 0x62) || (op >= 0x68 && op <= 0x6a)) {
        const unsigned half = (op >> 3) & 1u;
        return skr_x64_mmx_alu(op & ~8u, a[half], b[half], &out[0]) &&
               skr_x64_mmx_alu(op | 8u, a[half], b[half], &out[1]);
    }
    if (op == 0x6c || op == 0x6d) {
        out[0] = a[op & 1u]; out[1] = b[op & 1u]; return 1;
    }
    const int shift = (op >= 0xd1 && op <= 0xd3) || op == 0xe1 || op == 0xe2 ||
                      (op >= 0xf1 && op <= 0xf3);
    for (unsigned half = 0; half < 2; ++half) {
        const uint64_t left = a[half], right = b[shift ? 0 : half];
        if (op == 0xd4) out[half] = left + right;
        else if (op == 0xfb) out[half] = left - right;
        else if (op == 0xf4) out[half] = (uint64_t)(uint32_t)left * (uint32_t)right;
        else if (op == 0xe4 || op == 0xe0 || op == 0xe3 ||
                 op == 0xda || op == 0xde || op == 0xea || op == 0xee || op == 0xf6) {
            const unsigned bits = op == 0xe4 || op == 0xe3 || op == 0xea || op == 0xee ? 16 : 8;
            const unsigned mask = (1u << bits) - 1u;
            uint64_t value = 0;
            for (unsigned at = 0; at < 64; at += bits) {
                const unsigned x = (unsigned)(left >> at) & mask, y = (unsigned)(right >> at) & mask;
                unsigned lane;
                if (op == 0xe4) lane = (x * y) >> 16;
                else if (op == 0xe0 || op == 0xe3) lane = (x + y + 1u) >> 1;
                else if (op == 0xf6) { value += x > y ? x - y : y - x; continue; }
                else {
                    const unsigned sign = bits == 16 ? 0x8000 : 0;
                    const int less = (x ^ sign) < (y ^ sign);
                    lane = (op & 4u ? !less : less) ? x : y;
                }
                value |= (uint64_t)lane << at;
            }
            out[half] = value;
        } else if (!skr_x64_mmx_alu(op, left, right, &out[half])) return 0;
    }
    return 1;
}
#endif
