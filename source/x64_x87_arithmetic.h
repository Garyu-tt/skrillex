/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X64_X87_ARITHMETIC_H
#define SKR_X64_X87_ARITHMETIC_H
#include "skrillex/x87_softfloat.h"

static inline SkrX87Ext80 skr_x87_raw80(const uint8_t bytes[10]) {
    SkrX87Ext80 value = {0, (uint16_t)((unsigned)bytes[8] | (unsigned)bytes[9] << 8)};
    for (unsigned i = 0; i < 8; ++i) value.significand |= (uint64_t)bytes[i] << (8u * i);
    return value;
}

static inline void skr_x87_write80(uint8_t bytes[10], SkrX87Ext80 value) {
    for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(value.significand >> (8u * i));
    bytes[8] = (uint8_t)value.sign_exponent;
    bytes[9] = (uint8_t)(value.sign_exponent >> 8);
}

/* Arithmetic operands retain signaling NaNs until the actual operation.
 * This is deliberately separate from FLD, which quiets a binary SNaN.
 * A binary subnormal widens to a normal ext80 value, so retain its source
 * classification separately for architectural operand exceptions. */
static inline SkrX87Ext80 skr_x87_arithmetic_real(uint64_t bits, unsigned width,
                                                unsigned *denormal) {
    const unsigned fraction_bits = width == 4 ? 23u : 52u;
    const unsigned maximum = width == 4 ? 255u : 2047u;
    const unsigned exponent = (unsigned)(bits >> fraction_bits) & maximum;
    const uint64_t fraction = bits & ((UINT64_C(1) << fraction_bits) - 1);
    SkrX87Ext80 value = {0, 0};
    *denormal = !exponent && fraction != 0;
    if (exponent == maximum) {
        value.significand = (UINT64_C(1) << 63) | (fraction << (63u - fraction_bits));
        value.sign_exponent = 0x7fff;
    } else if (exponent) {
        value.significand = (fraction | (UINT64_C(1) << fraction_bits)) << (63u - fraction_bits);
        value.sign_exponent = (uint16_t)(exponent + 16383u - (maximum >> 1));
    } else if (fraction) {
        value.significand = fraction << (63u - fraction_bits);
        value.sign_exponent = (uint16_t)(16384u - (maximum >> 1));
        while (!(value.significand >> 63)) {
            value.significand <<= 1;
            --value.sign_exponent;
        }
    }
    value.sign_exponent |= (uint16_t)((bits >> (width * 8u - 1)) << 15);
    return value;
}

static inline int skr_x87_arithmetic_nan(SkrX87Ext80 value) {
    return (value.sign_exponent & 0x7fffu) == 0x7fffu &&
           (value.significand & UINT64_C(0x7fffffffffffffff)) != 0;
}

typedef struct {
    unsigned exceptions;
    unsigned rounded_up;
    unsigned commit;
} SkrX87ArithmeticDecision;

/* Register arithmetic writes a scaled result on unmasked OE/UE and a rounded
 * result on unmasked PE. Operand exceptions IE/DE/ZE suppress write and pop.
 * Only newly raised flags participate: old SW exception bits stay sticky.
 * Stack faults and memory/store rules are owned by the instruction caller. */
static inline SkrX87ArithmeticDecision skr_x87_arithmetic_decide(unsigned flags,
    unsigned rounded_up, uint16_t control) {
    if (flags & 1u) flags = 1u;
    else if (flags & 4u) flags = 4u;
    else if (flags & ~control & 2u) flags = 2u;
    const unsigned blocked = (flags & ~control & 7u) != 0;
    return (SkrX87ArithmeticDecision){flags, blocked ? 0u : rounded_up, !blocked};
}
#endif
