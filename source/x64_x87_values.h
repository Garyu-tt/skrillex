/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X64_X87_VALUES_H
#define SKR_X64_X87_VALUES_H
#include <stdint.h>
#include <string.h>

/* Exact memory-load conversion. All binary32/binary64 values fit the
 * extended exponent/precision; PC and RC do not round these loads. The
 * caller owns stack faults, masks, pending exceptions and state commit. */
static inline unsigned skr_x87_expand_memory(uint8_t out[10], const uint8_t *in,
                                              unsigned width) {
    if (width == 10) {
        /* FLD m80fp is an opaque transfer, including SNaNs, denormals and
         * unsupported encodings. It does not raise invalid/denormal. */
        memcpy(out, in, 10);
        return 0;
    }
    uint64_t raw = 0;
    for (unsigned i = 0; i < width; ++i) raw |= (uint64_t)in[i] << (8u * i);
    const unsigned fraction_bits = width == 4 ? 23u : 52u;
    const unsigned maximum = width == 4 ? 255u : 2047u;
    const unsigned exponent = (unsigned)(raw >> fraction_bits) & maximum;
    const uint64_t fraction = raw & ((UINT64_C(1) << fraction_bits) - 1);
    const unsigned sign = (unsigned)(raw >> (8u * width - 1));
    uint64_t significand = 0;
    unsigned extended_exponent = 0, exceptions = 0;
    if (exponent == maximum) {
        significand = (UINT64_C(1) << 63) | (fraction << (63u - fraction_bits));
        extended_exponent = 0x7fff;
        if (fraction) {
            if (!(fraction & (UINT64_C(1) << (fraction_bits - 1)))) exceptions = 1u;
            significand |= UINT64_C(1) << 62; /* Quiet a masked SNaN, preserving payload/sign. */
        }
    } else if (exponent) {
        significand = (fraction | (UINT64_C(1) << fraction_bits)) << (63u - fraction_bits);
        extended_exponent = exponent + 16383u - (maximum >> 1);
    } else if (fraction) {
        significand = fraction << (63u - fraction_bits);
        extended_exponent = 16384u - (maximum >> 1);
        while (!(significand >> 63)) {
            significand <<= 1;
            --extended_exponent;
        }
        exceptions = 2u;
    }
    extended_exponent |= sign << 15;
    for (unsigned i = 0; i < 8; ++i) out[i] = (uint8_t)(significand >> (8u * i));
    out[8] = (uint8_t)extended_exponent;
    out[9] = (uint8_t)(extended_exponent >> 8);
    return exceptions;
}

static inline void skr_x87_indefinite(uint8_t out[10]) {
    memset(out, 0, 7);
    out[7] = 0xc0;
    out[8] = out[9] = 0xff;
}
#endif
