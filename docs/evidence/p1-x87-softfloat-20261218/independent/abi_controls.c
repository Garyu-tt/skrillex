#include "skrillex/x87_softfloat.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    const SkrX87Ext80 one = {UINT64_C(0x8000000000000000), 0x3fff};
    const SkrX87Ext80 minus_one = {UINT64_C(0x8000000000000000), 0xbfff};
    unsigned long controls = 0, reserved = 0;
    for (unsigned cw = 0; cw <= UINT16_MAX; ++cw) {
        SkrX87Ext80Result ext, before_ext;
        SkrX87BitsResult bits, before_bits;
        SkrX87CompareResult cmp, before_cmp;
        memset(&ext, 0xa5, sizeof ext); memcpy(&before_ext, &ext, sizeof ext);
        memset(&bits, 0x5a, sizeof bits); memcpy(&before_bits, &bits, sizeof bits);
        memset(&cmp, 0x3c, sizeof cmp); memcpy(&before_cmp, &cmp, sizeof cmp);
        const int rejected = ((cw >> 8) & 3u) == 1;
        const SkrX87FloatStatus wanted = rejected ? SKR_X87_RESERVED_PRECISION : SKR_X87_OK;
        assert(skr_x87_ext80_calculate(SKR_X87_ADD, one, one, (uint16_t)cw, &ext) == wanted);
        if (rejected) assert(!memcmp(&ext, &before_ext, sizeof ext));
        else assert(ext.value.significand == one.significand && ext.value.sign_exponent == 0x4000 &&
                    !ext.exceptions && !ext.rounded_up);
        memcpy(&ext, &before_ext, sizeof ext);
        assert(skr_x87_ext80_from_bits(SKR_X87_SIGNED16, UINT64_C(0xaaaaaaaaaaaa8000), (uint16_t)cw, &ext) == wanted);
        if (rejected) assert(!memcmp(&ext, &before_ext, sizeof ext));
        else assert(ext.value.significand == one.significand && ext.value.sign_exponent == 0xc00e &&
                    !ext.exceptions && !ext.rounded_up);
        assert(skr_x87_ext80_compare(one, minus_one, (uint16_t)cw, cw & 1u, &cmp) == wanted);
        if (rejected) assert(!memcmp(&cmp, &before_cmp, sizeof cmp));
        else assert(cmp.relation == 1 && !cmp.exceptions);
        assert(skr_x87_ext80_to_bits(SKR_X87_SIGNED64, minus_one, (uint16_t)cw, &bits) == wanted);
        if (rejected) assert(!memcmp(&bits, &before_bits, sizeof bits));
        else assert(bits.bits == UINT64_MAX && !bits.exceptions && !bits.rounded_up);
        controls += 4; if (rejected) reserved += 4;
    }
    const int invalid_operations[] = {INT_MIN, -1, 6, 99, INT_MAX};
    const int invalid_formats[] = {INT_MIN, -1, 5, 99, INT_MAX};
    for (unsigned i = 0; i < sizeof invalid_operations / sizeof invalid_operations[0]; ++i) {
        SkrX87Ext80Result value, before; SkrX87BitsResult bits, old_bits;
        memset(&value, 0xa7, sizeof value); memcpy(&before, &value, sizeof value);
        memset(&bits, 0x7a, sizeof bits); memcpy(&old_bits, &bits, sizeof bits);
        assert(skr_x87_ext80_calculate((SkrX87Operation)invalid_operations[i], one, one, 0x37f, &value) == SKR_X87_INVALID_ARGUMENT);
        assert(!memcmp(&value, &before, sizeof value));
        assert(skr_x87_ext80_from_bits((SkrX87Format)invalid_formats[i], 0, 0x37f, &value) == SKR_X87_INVALID_ARGUMENT);
        assert(!memcmp(&value, &before, sizeof value));
        assert(skr_x87_ext80_to_bits((SkrX87Format)invalid_formats[i], one, 0x37f, &bits) == SKR_X87_INVALID_ARGUMENT);
        assert(!memcmp(&bits, &old_bits, sizeof bits));
    }
    assert(controls == 262144 && reserved == 65536);
    printf("Independent ext80 ABI PASS: %lu control-word cases; %lu reserved-PC output-preservation cases; 15 extreme invalid-enum cases\n", controls, reserved);
    return 0;
}
