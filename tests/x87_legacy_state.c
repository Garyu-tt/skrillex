/* SPDX-License-Identifier: GPL-2.0-only */
#include "skrillex/x87_legacy_state.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    uint8_t image[108], second[108];
    for (unsigned top = 0; top < 8; ++top) {
        SkrX87LegacyState in = {.control = 0x037f, .status = (uint16_t)(top << 11),
            .tag = 0xa1b2, .ip_offset = UINT32_C(0x87654321),
            .ip_selector_opcode = UINT32_C(0x01234567),
            .operand_offset = UINT32_C(0xf1e2d3c4), .operand_selector = 0x1b};
        for (unsigned r = 0; r < 8; ++r)
            for (unsigned j = 0; j < 10; ++j)
                in.physical_registers[r][j] = (uint8_t)(r*11u+j);
        assert(skr_x87_legacy_encode(image, sizeof image, &in));
        for (unsigned i = 0; i < 8; ++i)
            assert(!memcmp(image + 28 + 10u*i, in.physical_registers[(top+i)&7u], 10));
        SkrX87LegacyState out = {0};
        assert(skr_x87_legacy_decode(&out, image, sizeof image));
        assert(out.control == in.control && out.status == in.status && out.tag == in.tag);
        assert(out.ip_offset == in.ip_offset && out.ip_selector_opcode == in.ip_selector_opcode);
        assert(out.operand_offset == in.operand_offset && out.operand_selector == in.operand_selector);
        assert(!memcmp(out.physical_registers, in.physical_registers, sizeof out.physical_registers));
        assert(skr_x87_legacy_encode(second, sizeof second, &out));
        assert(!memcmp(image, second, sizeof image));
        assert(!skr_x87_legacy_encode(second, sizeof second - 1, &out));
        assert(!skr_x87_legacy_decode(&out, image, sizeof image - 1));
        assert(!memcmp(image, second, sizeof image));
        assert(out.status == in.status && !memcmp(out.physical_registers, in.physical_registers, sizeof out.physical_registers));
    }
    puts("x87 legacy wire: all eight TOP positions, payload lanes and refusal PASS");
#if defined(__x86_64__) && defined(__GNUC__)
    for (unsigned i = 1; i <= 8; ++i) {
        __asm__ volatile("fninit");
        for (unsigned n = 0; n < i; ++n) {
            if (n & 1) __asm__ volatile("fld1");
            else __asm__ volatile("fldz");
        }
        __asm__ volatile("fnsave %0; fwait" : "=m"(image));
        SkrX87LegacyState state = {0};
        assert(skr_x87_legacy_decode(&state, image, sizeof image));
        assert(((state.status >> 11) & 7u) == ((8u-i)&7u));
        assert(skr_x87_legacy_encode(second, sizeof second, &state));
        assert(!memcmp(image, second, sizeof image));
    }
    puts("x87 legacy wire: eight native FNSAVE images re-encode byte for byte");
#endif
}
