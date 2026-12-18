/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x87_softfloat.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Compile the caller with -fshort-enums against a normally built backend.
 * Invalid wire values must arrive intact, not truncate into valid opcodes. */
int main(void)
{
    const SkrX87Ext80 one = {UINT64_C(0x8000000000000000), 0x3fff};
    const uint32_t invalid[] = {6, 7, 255, 256, 257, 65536, UINT32_C(0x80000000), UINT32_MAX};
    SkrX87Ext80Result ext, ext_before;
    SkrX87BitsResult bits, bits_before;
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        volatile uint32_t raw = invalid[i];
        memset(&ext, 0xa5, sizeof ext);
        memcpy(&ext_before, &ext, sizeof ext);
        memset(&bits, 0x5a, sizeof bits);
        memcpy(&bits_before, &bits, sizeof bits);
        assert(skr_x87_ext80_calculate((SkrX87Operation)raw, one, one, 0x37f, &ext) == SKR_X87_INVALID_ARGUMENT);
        assert(!memcmp(&ext, &ext_before, sizeof ext));
        assert(skr_x87_ext80_from_bits((SkrX87Format)raw, 0, 0x37f, &ext) == SKR_X87_INVALID_ARGUMENT);
        assert(!memcmp(&ext, &ext_before, sizeof ext));
        assert(skr_x87_ext80_to_bits((SkrX87Format)raw, one, 0x37f, &bits) == SKR_X87_INVALID_ARGUMENT);
        assert(!memcmp(&bits, &bits_before, sizeof bits));
    }
    assert(skr_x87_ext80_calculate(SKR_X87_ADD, one, one, 0x37f, &ext) == SKR_X87_OK);
    assert(ext.value.significand == one.significand && ext.value.sign_exponent == 0x4000 && ext.exceptions == 0);
    assert(skr_x87_ext80_to_bits(SKR_X87_SIGNED32, one, 0x37f, &bits) == SKR_X87_OK);
    assert(bits.bits == 1 && bits.exceptions == 0);
    assert(sizeof(SkrX87Operation) == 4 && sizeof(SkrX87Format) == 4 && sizeof(SkrX87FloatStatus) == 4);
    puts("x87 fixed-width ABI: 24 invalid calls preserve output; valid controls PASS");
    return 0;
}
