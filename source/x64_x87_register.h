/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X64_X87_REGISTER_H
#define SKR_X64_X87_REGISTER_H
#include "skrillex/x87_fx64_image.h"

static inline void skr_x87_set_register(SkrX64X87Environment *x87, unsigned slot, SkrX87Ext80 value) {
    skr_x87_write80(x87->physical_registers[slot], value);
    x87->tag = (uint16_t)((x87->tag & ~(3u << (2u * slot))) |
        (skr_fx64_tag(x87->physical_registers[slot]) << (2u * slot)));
}

static inline void skr_x87_stack_exception(SkrX64X87Environment *x87, unsigned overflow) {
    x87->status = (uint16_t)((x87->status & ~0x0200u) | 0x41u | (overflow << 9));
    if (!(x87->control & 1u)) x87->status |= 0x8080u;
}

/* Fixed hardware constants are rounded directly to ext80 according to RC;
 * PC does not narrow them, and loading them never raises precision. */
static inline SkrX87Ext80 skr_x87_constant(unsigned which, unsigned rounding) {
    static const SkrX87Ext80 lower[] = {
        {UINT64_C(0x8000000000000000),0x3fff}, {UINT64_C(0xd49a784bcd1b8afe),0x4000},
        {UINT64_C(0xb8aa3b295c17f0bb),0x3fff}, {UINT64_C(0xc90fdaa22168c234),0x4000},
        {UINT64_C(0x9a209a84fbcff798),0x3ffd}, {UINT64_C(0xb17217f7d1cf79ab),0x3ffe}, {0,0}
    };
    SkrX87Ext80 value = lower[which];
    if (which > 0 && which < 6 && (rounding == 2 || (rounding == 0 && which != 1)))
        ++value.significand;
    return value;
}

static inline int skr_x87_register_execute(SkrX64X87Environment *x87, unsigned opcode,
                                           uint64_t flags, uint64_t defined_flags) {
    const unsigned primary = 0xd8u | ((opcode >> 8) & 7u), modrm = opcode & 0xffu;
    const unsigned group = (modrm >> 3) & 7u;
    const unsigned top = (x87->status >> 11) & 7u, other = (top + (modrm & 7u)) & 7u;
    const unsigned top_empty = ((x87->tag >> (2u * top)) & 3u) == 3u;
    const unsigned other_empty = ((x87->tag >> (2u * other)) & 3u) == 3u;
    const SkrX87Ext80 indefinite = {UINT64_C(0xc000000000000000),0xffff};
    if (primary == 0xddu && group == 0u) { /* FFREE releases one physical slot; C1 clears. */
        x87->tag |= (uint16_t)(3u << (2u * other));
        x87->status &= (uint16_t)~0x0200u;
    } else if (primary == 0xdfu && group == 0u) { /* FFREEP: FFREE ST(i), then pop without a stack check. */
        x87->tag |= (uint16_t)((3u << (2u * other)) | (3u << (2u * top)));
        x87->status = (uint16_t)((x87->status & ~0x3a00u) | (((top + 1u) & 7u) << 11));
    } else if (primary == 0xdau || primary == 0xdbu) { /* FCMOVcc */
        const uint64_t cf = UINT64_C(1) << USIR_FLAG_CARRY, zf = UINT64_C(1) << USIR_FLAG_ZERO;
        const uint64_t mask = group == 0 ? cf : group == 1 ? zf : group == 2 ? cf | zf : UINT64_C(1) << USIR_FLAG_PARITY;
        if ((defined_flags & mask) != mask) return 0;
        const unsigned take = ((flags & mask) != 0) != (primary == 0xdbu);
        if (top_empty || other_empty) {
            skr_x87_stack_exception(x87, 0);
            if (x87->control & 1u) skr_x87_set_register(x87, top, indefinite);
        } else {
            /* Like flag comparisons, successful FCMOV preserves C1. */
            if (take) skr_x87_set_register(x87, top, skr_x87_raw80(x87->physical_registers[other]));
        }
    } else if (primary == 0xd9u && group == 0u) { /* FLD ST(i) */
        const unsigned destination = (top + 7u) & 7u;
        const unsigned overflow = ((x87->tag >> (2u * destination)) & 3u) != 3u;
        const unsigned fault = overflow || other_empty;
        if (fault) {
            /* An empty source reports underflow even if the push slot is full. */
            skr_x87_stack_exception(x87, overflow && !other_empty);
            if (!(x87->control & 1u)) return 1;
        } else x87->status &= (uint16_t)~0x0200u;
        skr_x87_set_register(x87, destination, fault ? indefinite : skr_x87_raw80(x87->physical_registers[other]));
        x87->status = (uint16_t)((x87->status & ~0x3800u) | (destination << 11));
    } else if (primary == 0xd9u && group == 1u) { /* FXCH ST(i) */
        const unsigned fault = top_empty || other_empty;
        if (fault) {
            skr_x87_stack_exception(x87, 0);
            if (!(x87->control & 1u)) return 1;
        } else x87->status &= (uint16_t)~0x0200u;
        const SkrX87Ext80 a = top_empty ? indefinite : skr_x87_raw80(x87->physical_registers[top]);
        const SkrX87Ext80 b = other_empty ? indefinite : skr_x87_raw80(x87->physical_registers[other]);
        skr_x87_set_register(x87, top, b);
        skr_x87_set_register(x87, other, a);
    } else if (primary == 0xddu) { /* FST/FSTP ST(i) */
        if (top_empty) {
            skr_x87_stack_exception(x87, 0);
            if (!(x87->control & 1u)) return 1;
        } else x87->status &= (uint16_t)~0x0200u;
        skr_x87_set_register(x87, other, top_empty ? indefinite : skr_x87_raw80(x87->physical_registers[top]));
        if (group == 3u) {
            x87->tag |= (uint16_t)(3u << (2u * top));
            x87->status = (uint16_t)((x87->status & ~0x3800u) | (((top + 1u) & 7u) << 11));
        }
    } else if (modrm == 0xe0u || modrm == 0xe1u) { /* FCHS/FABS */
        if (top_empty) {
            skr_x87_stack_exception(x87, 0);
            if (x87->control & 1u) skr_x87_set_register(x87, top, indefinite);
        } else {
            x87->status &= (uint16_t)~0x0200u;
            if (modrm == 0xe0u) x87->physical_registers[top][9] ^= 0x80u;
            else x87->physical_registers[top][9] &= 0x7fu;
        }
    } else if (modrm == 0xe5u) { /* FXAM never raises operand/stack exceptions. */
        const SkrX87Ext80 value = skr_x87_raw80(x87->physical_registers[top]);
        const unsigned exponent = value.sign_exponent & 0x7fffu;
        unsigned classification;
        if (((x87->tag >> (2u * top)) & 3u) == 3u) classification = 0x4100u;
        else if (exponent && !(value.significand >> 63)) classification = 0;
        else if (exponent == 0x7fffu) classification = value.significand == UINT64_C(0x8000000000000000) ? 0x0500u : 0x0100u;
        else if (!exponent) classification = value.significand ? 0x4400u : 0x4000u;
        else classification = 0x0400u;
        x87->status = (uint16_t)((x87->status & ~0x4700u) | classification |
                                 ((value.sign_exponent >> 15) << 9));
    } else if (modrm == 0xf6u || modrm == 0xf7u) {
        const unsigned next = (top + (modrm == 0xf6u ? 7u : 1u)) & 7u;
        x87->status = (uint16_t)((x87->status & ~0x3a00u) | (next << 11));
    } else if (modrm >= 0xe8u && modrm <= 0xeeu) {
        const unsigned slot = (top + 7u) & 7u;
        const unsigned full = ((x87->tag >> (2u * slot)) & 3u) != 3u;
        if (full) {
            skr_x87_stack_exception(x87, 1);
            if (!(x87->control & 1u)) return 1;
        } else x87->status &= (uint16_t)~0x0200u;
        const SkrX87Ext80 value = full ? (SkrX87Ext80){UINT64_C(0xc000000000000000),0xffff} :
            skr_x87_constant(modrm - 0xe8u, (x87->control >> 10) & 3u);
        skr_x87_set_register(x87, slot, value);
        x87->status = (uint16_t)((x87->status & ~0x3800u) | (slot << 11));
    } /* FNOP leaves the register stack and status unchanged. */
    return 1;
}
#endif
