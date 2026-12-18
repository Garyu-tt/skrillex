#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include "source/x64_mmx_alu.h"

#if !defined(__x86_64__)
#error Native AMD64 required for this independent oracle
#endif

#define CASE(op,insn) case op: __asm__ volatile("movq %1,%%mm6; movq %2,%%mm7; " insn " %%mm7,%%mm6; movq %%mm6,%0; emms" : "=m"(out) : "m"(left), "m"(right) : "mm6", "mm7", "memory"); break
static uint64_t native(unsigned op, uint64_t left, uint64_t right) {
    uint64_t out;
    switch (op) {
        CASE(0xfd,"paddw"); CASE(0xf9,"psubw");
        CASE(0xed,"paddsw"); CASE(0xe9,"psubsw");
        CASE(0xdd,"paddusw"); CASE(0xd9,"psubusw");
        default: assert(0); return 0;
    }
    return out;
}
#undef CASE

int main(void) {
    const unsigned ops[] = {0xfd,0xf9,0xed,0xe9,0xdd,0xd9};
    const uint64_t rhs[] = {UINT64_C(0x80007fff00010000),
                            UINT64_C(0xfffeffff5555aaaa),
                            UINT64_C(0x0002800180007ffe)};
    _Alignas(16) uint8_t saved[512];
    __asm__ volatile("fxsave64 %0" : "=m"(saved) : : "memory");
    uint64_t cases = 0;
    for (unsigned o = 0; o < sizeof ops / sizeof ops[0]; ++o)
        for (unsigned r = 0; r < sizeof rhs / sizeof rhs[0]; ++r)
            for (uint32_t a = 0; a <= UINT16_MAX; ++a) {
                const uint64_t left = (uint64_t)a * UINT64_C(0x0001000100010001);
                uint64_t got = 0;
                assert(skr_x64_mmx_alu(ops[o], left, rhs[r], &got));
                assert(got == native(ops[o], left, rhs[r]));
                ++cases;
            }
    __asm__ volatile("fxrstor64 %0" : : "m"(saved) : "memory");
    printf("Independent native word sweep PASS: %" PRIu64 " packed cases, all 65536 left values, 12 endpoint/pattern right values, six word operations\n", cases);
    return 0;
}
