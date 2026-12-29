// SPDX-License-Identifier: GPL-3.0-or-later
// Shifts by CL, double shifts too: every width, counts past it and
// past the mask, flags carried in and read after, in a block reached by a jump
// and run often enough to be linked to its neighbours.
#include <stdint.h>
#include <stdio.h>

static uint64_t digest = UINT64_C(14695981039346656037);
static void mix(uint64_t v) { digest = (digest ^ v) * UINT64_C(1099511628211); }

#define ONE(name, insn)                                                            \
    static uint64_t __attribute__((noinline)) name(uint64_t a, uint64_t b,         \
                                                   uint64_t c, uint64_t *flags) {  \
        uint64_t f;                                                                \
        __asm__ volatile("cmp %[b],%[a]\n\t jmp 1f\n1:\n\t" insn "\n\t"           \
                         "pushfq\n\t pop %[f]"                                     \
                         : [a] "+r"(a), [f] "=r"(f)                                \
                         : [b] "r"(b), "c"(c)                                      \
                         : "cc");                                                  \
        *flags = f;                                                                \
        return a;                                                                  \
    }
ONE(shl8, "shl %%cl,%b[a]")
ONE(shl16, "shl %%cl,%w[a]")
ONE(shl32, "shl %%cl,%k[a]")
ONE(shl64, "shl %%cl,%[a]")
ONE(shr8, "shr %%cl,%b[a]")
ONE(shr16, "shr %%cl,%w[a]")
ONE(shr32, "shr %%cl,%k[a]")
ONE(shr64, "shr %%cl,%[a]")
ONE(sar8, "sar %%cl,%b[a]")
ONE(sar16, "sar %%cl,%w[a]")
ONE(sar32, "sar %%cl,%k[a]")
ONE(sar64, "sar %%cl,%[a]")
ONE(shld16, "shld %%cl,%w[b],%w[a]")
ONE(shld32, "shld %%cl,%k[b],%k[a]")
ONE(shld64, "shld %%cl,%[b],%[a]")
ONE(shrd16, "shrd %%cl,%w[b],%w[a]")
ONE(shrd32, "shrd %%cl,%k[b],%k[a]")
ONE(shrd64, "shrd %%cl,%[b],%[a]")

typedef uint64_t Op(uint64_t, uint64_t, uint64_t, uint64_t *);
static const struct { Op *run; unsigned width; int kind; } ops[] = {
    {shl8, 8, 0},    {shl16, 16, 0},  {shl32, 32, 0},  {shl64, 64, 0},
    {shr8, 8, 0},    {shr16, 16, 0},  {shr32, 32, 0},  {shr64, 64, 0},
    {sar8, 8, 1},    {sar16, 16, 1},  {sar32, 32, 1},  {sar64, 64, 1},
    {shld16, 16, 2}, {shld32, 32, 2}, {shld64, 64, 2},
    {shrd16, 16, 2}, {shrd32, 32, 2}, {shrd64, 64, 2}};

int main(void) {
    uint64_t x = UINT64_C(0x9e3779b97f4a7c15);
    for (unsigned round = 0; round < 40; ++round)
        for (unsigned count = 0; count < 70; ++count)
            for (unsigned o = 0; o < sizeof ops / sizeof *ops; ++o) {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                const uint64_t a = round & 1 ? x : x | UINT64_C(0x8000000080008080);
                const uint64_t b = x * UINT64_C(0x2545f4914f6cdd1d);
                const uint64_t high = (uint64_t)(round % 5) << 8; /* above CL */
                uint64_t f;
                const uint64_t value = ops[o].run(a, b, count | high, &f);
                const unsigned width = ops[o].width;
                const unsigned c = count & (width == 64 ? 63u : 31u);
                uint64_t mask = 0x8d5; /* a zero count leaves every flag */
                if (c) {
                    mask = 0xc4; /* sign, zero, parity */
                    if (ops[o].kind == 1 || c < width) mask |= 1;
                    if (c == 1) mask |= 0x800;
                }
                if (ops[o].kind == 2 && c > width) mask = 0; /* result undefined too */
                else mix(value);
                mix(f & mask);
            }
    printf("%016llx\n", (unsigned long long)digest);
    return 0;
}
