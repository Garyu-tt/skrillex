#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "source/x64_mmx_alu.h"
static uint64_t hardware(unsigned op, uint64_t a, uint64_t b) {
    _Alignas(16) uint8_t saved[512];
    uint64_t result;
#define NATIVE(insn) __asm__ volatile("fxsave64 %[saved]; movq %[a],%%mm6; movq %[b],%%mm7; " \
    insn " %%mm7,%%mm6; movq %%mm6,%[result]; fxrstor64 %[saved]" \
    :[saved]"=m"(saved),[result]"=m"(result):[a]"m"(a),[b]"m"(b):"mm6","mm7","memory")
    if (op == 0x66) { NATIVE("pcmpgtd"); }
    else if (op == 0x76) { NATIVE("pcmpeqd"); }
    else { assert(op == 0x6b); NATIVE("packssdw"); }
#undef NATIVE
    return result;
}
int main(void) {
    const unsigned prefixes[] = {0,0x7fff,0x8000,0xffff};
    const unsigned ops[] = {0x66,0x76,0x6b};
    unsigned long count = 0;
    for (unsigned p = 0; p < 4; ++p) for (unsigned low = 0; low < 65536; ++low) {
        const uint32_t first = (prefixes[p] << 16) | low;
        const uint32_t second = ((prefixes[p] ^ 0x8000u) << 16) | (low ^ 0xffffu);
        const uint64_t a = first | ((uint64_t)second << 32);
        const uint64_t alternatives[] = {a, ~a, UINT64_C(0xffff800000007fff),
            UINT64_C(0x800000007fffffff)};
        for (unsigned b = 0; b < 4; ++b) for (unsigned op = 0; op < 3; ++op) {
            uint64_t actual = 0;
            assert(skr_x64_mmx_alu(ops[op], a, alternatives[b], &actual));
            assert(actual == hardware(ops[op], a, alternatives[b]));
            ++count;
        }
    }
    printf("Independent MM6/MM7 dword compare/pack oracle PASS cases=%lu\n", count);
    return 0;
}
