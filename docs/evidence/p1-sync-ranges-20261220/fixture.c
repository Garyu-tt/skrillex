/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tiny AArch64 USIR-machine ABI fixture. No guest program or replay clock. */
#include "native_code_fixed_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef NDEBUG
#error assertions required
#endif
_Static_assert(offsetof(UsirMachine, registers) == 0 && USIR_STATUS_OK == 0, "test ABI");

static uint8_t *base;
static unsigned fresh, hits, mismatch, refused;
static void invoke(uint8_t *code, size_t n, unsigned value, int kind)
{
    UsirMachine actual = {0}, expected = {0};
    expected.registers[0] = value;
    SkrNativeCodeResult result;
    SkrNativeCodeStatus status;
    if (!kind) {
        /* Emit a different MOVZ for every rewrite. All words execute. */
        assert(n >= 16 && !(n%4) && value <= 65535);
        uint32_t *p = (uint32_t *)(void *)code;
        p[0] = 0xd2800001u | (value << 5);  /* movz x1,#value */
        p[1] = 0xf9000001u;                 /* str x1,[x0] */
        for (size_t j=2; j<n/4-2; ++j) p[j] = 0xd503201fu;
        p[n/4-2] = 0x52800000u;
        p[n/4-1] = 0xd65f03c0u;
        ++fresh;
        status = skr_native_code_execute_machine(code, n, &actual, &result);
    } else {
        const uint64_t pe = skr_native_code_fixed_pe();
        if (kind == 1) ++hits;
        else ++mismatch;
        status = skr_native_code_execute_fixed_hit(code,n,pe ^ (kind == 2),&actual,&result);
    }
    assert(status == SKR_NATIVE_CODE_OK && result.executed && result.allocation_size == n);
    assert(result.machine_status == USIR_STATUS_OK && !memcmp(&actual,&expected,sizeof actual));
}

static void fail(const uint8_t *code, size_t n, SkrNativeCodeStatus expected)
{
    UsirMachine machine = {0};
    SkrNativeCodeResult r;
    assert(skr_native_code_execute_fixed_hit(code,n,1,&machine,&r) == expected);
    assert(!r.executed);
    assert(skr_native_code_execute_machine(code,n,&machine,&r) == expected);
    assert(!r.executed);
    refused += 2;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    base = skr_x64_native_borrowed_test_arena();
    assert(base && !((uintptr_t)base%4096));
    if (!strcmp(argv[1],"mixed")) {
        uint8_t *last = base + 1535*4096;
        uint8_t *large = last + 4096;
        invoke(base,60,1,0);
        invoke(base,64,2,0);
        invoke(base,68,3,0);
        invoke(base,68,3,2);
        invoke(base,68,4,0);
        invoke(base,68,4,2);
        for (unsigned i=0; i<128; ++i) invoke(base,68,4,1);
        invoke(last,4096,5,0);
        invoke(last,4096,5,2);
        invoke(base+4096,124,6,0);
        invoke(base+4096,128,7,0);
        invoke(base+4096,132,8,0);
        invoke(large,4112,9,0);
        invoke(large,65536,10,0);
        invoke(large,4112,11,0);
        fail(base+1,60,SKR_NATIVE_CODE_PROTECTION_FAILED);
        fail(base,0,SKR_NATIVE_CODE_INVALID_ARGUMENT);
        fail(base,5,SKR_NATIVE_CODE_INVALID_ARGUMENT);
        fail(base+SKR_NATIVE_CODE_BARE_METAL_BYTES-4,16,SKR_NATIVE_CODE_PROTECTION_FAILED);
    } else if (!strcmp(argv[1],"noncanonical")) {
        /* The native API permits a four-byte aligned address inside a slot.
         * The observer must reject the geometry without suppressing execution. */
        invoke(base+4,64,1,0);
    } else {
        assert(!strcmp(argv[1],"small") || !strcmp(argv[1],"wide"));
        const size_t n = argv[1][0] == 's' ? 60 : 132;
        for (unsigned j=1; j<=9999; ++j) invoke(base,n,j,0);
        invoke(base,64,10000,0);
    }
    printf("fresh=%u hits=%u mismatches=%u refused=%u\n",fresh,hits,mismatch,refused);
    return 0;
}
