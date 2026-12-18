/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Supplement to the frozen native oracle; no changes to sealed inputs.
 * make build/libskrillex-x87-softfloat.a
 * cc -std=c11 -Wall -Wextra -Werror -Wpedantic -UNDEBUG -Iinclude \
 *   tests/x87_softfloat_api_boundaries.c build/libskrillex-x87-softfloat.a \
 *   -o build/x87-api-boundaries && build/x87-api-boundaries
 */
#include "skrillex/x87_softfloat.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int equal_ext(SkrX87Ext80Result a, SkrX87Ext80Result b)
{
    return a.value.significand == b.value.significand &&
           a.value.sign_exponent == b.value.sign_exponent &&
           a.exceptions == b.exceptions && a.rounded_up == b.rounded_up;
}

static int equal_bits(SkrX87BitsResult a, SkrX87BitsResult b)
{
    return a.bits == b.bits && a.exceptions == b.exceptions &&
           a.rounded_up == b.rounded_up;
}

int main(void)
{
    const SkrX87Ext80 one = {UINT64_C(0x8000000000000000), 0x3fff};
    const SkrX87Ext80 tiny = {UINT64_C(0x8000000000000000), 0x3fe6};
    unsigned reserved = 0, valid = 0;
    /* Only bits 0..5 and 8..11 are numerical controls. Exercise every CW,
     * including ignored high bits and every mask/RC combination. */
    for (unsigned word = 0; word <= UINT16_MAX; ++word) {
        const uint16_t cw = (uint16_t)word;
        const uint16_t canonical = (uint16_t)(cw & 0x0f3f);
        SkrX87Ext80Result a, b;
        SkrX87BitsResult x, y;
        SkrX87CompareResult c, d;
        if ((cw & 0x0300) == 0x0100) {
            unsigned char before_a[sizeof a], before_x[sizeof x], before_c[sizeof c];
            memset(&a, 0xa5, sizeof a); memcpy(before_a, &a, sizeof a);
            memset(&x, 0x5a, sizeof x); memcpy(before_x, &x, sizeof x);
            memset(&c, 0x3c, sizeof c); memcpy(before_c, &c, sizeof c);
            assert(skr_x87_ext80_calculate(SKR_X87_ADD, one, tiny, cw, &a) == SKR_X87_RESERVED_PRECISION);
            assert(skr_x87_ext80_from_bits(SKR_X87_SIGNED16, 0x8000, cw, &a) == SKR_X87_RESERVED_PRECISION);
            assert(skr_x87_ext80_to_bits(SKR_X87_SIGNED32, one, cw, &x) == SKR_X87_RESERVED_PRECISION);
            assert(skr_x87_ext80_compare(one, tiny, cw, 1, &c) == SKR_X87_RESERVED_PRECISION);
            assert(!memcmp(&a, before_a, sizeof a) && !memcmp(&x, before_x, sizeof x) && !memcmp(&c, before_c, sizeof c));
            ++reserved;
            continue;
        }
        assert(skr_x87_ext80_calculate(SKR_X87_ADD, one, tiny, cw, &a) == SKR_X87_OK);
        assert(skr_x87_ext80_calculate(SKR_X87_ADD, one, tiny, canonical, &b) == SKR_X87_OK);
        assert(equal_ext(a, b));
        assert(skr_x87_ext80_compare(one, tiny, cw, 0, &c) == SKR_X87_OK);
        assert(skr_x87_ext80_compare(one, tiny, canonical, 0, &d) == SKR_X87_OK);
        assert(c.relation == d.relation && c.exceptions == d.exceptions);
        const SkrX87Format formats[] = {SKR_X87_BINARY32, SKR_X87_SIGNED16, SKR_X87_SIGNED32};
        const uint64_t values[] = {UINT64_C(0xbf800000), UINT64_C(0x8000), UINT64_C(0x80000000)};
        const uint64_t garbage[] = {UINT64_C(0xa5a5a5a500000000), UINT64_C(0x5a5a5a5a5a5a0000), UINT64_C(0x1234567800000000)};
        const uint64_t masks[] = {UINT64_C(0xffffffff), UINT64_C(0xffff), UINT64_C(0xffffffff)};
        for (unsigned i = 0; i < 3; ++i) {
            assert(skr_x87_ext80_from_bits(formats[i], values[i] | garbage[i], cw, &a) == SKR_X87_OK);
            assert(skr_x87_ext80_from_bits(formats[i], values[i], canonical, &b) == SKR_X87_OK);
            assert(equal_ext(a, b) && a.exceptions == 0);
            assert(skr_x87_ext80_to_bits(formats[i], a.value, cw, &x) == SKR_X87_OK);
            assert(skr_x87_ext80_to_bits(formats[i], b.value, canonical, &y) == SKR_X87_OK);
            assert(equal_bits(x, y) && x.bits == values[i] && !(x.bits & ~masks[i]) && x.exceptions == 0);
        }
        ++valid;
    }
    assert(reserved == 16384 && valid == 49152);
    printf("x87 API CW boundaries: %u reserved, %u valid PASS\n", reserved, valid);
    return 0;
}
