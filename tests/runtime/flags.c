/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Conditions read from flags the same stretch of code has just written, or has
 * left alone, or has only written sometimes. Differential: see run.sh. */
#include <stdint.h>
#include <stdio.h>

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * UINT64_C(0x100000001b3); }

/* Every condition after `body`, as a bit mask. */
#define CONDITIONS(body)                                                        \
    __asm__ volatile("mov %[c], %%rcx\n\t" body "\n\t"                          \
        "seto %b[r0]\n\t" "setc %b[r1]\n\t" "sete %b[r2]\n\t" "sets %b[r3]\n\t" \
        "setp %b[r4]\n\t" "setbe %b[r5]\n\t" "setl %b[r6]\n\t" "setle %b[r7]"   \
        : [r0] "=q"(o), [r1] "=q"(c), [r2] "=q"(z), [r3] "=q"(s), [r4] "=q"(p), \
          [r5] "=q"(be), [r6] "=q"(l), [r7] "=q"(le), [a] "+r"(a)              \
        : [b] "r"(b), [c] "r"(count) : "rcx", "cc")
/* The same without OF, which a shift by more than one leaves undefined. */
#define UNSIGNED_CONDITIONS(body)                                               \
    __asm__ volatile("mov %[c], %%rcx\n\t" body "\n\t"                          \
        "setc %b[r1]\n\t" "sete %b[r2]\n\t" "sets %b[r3]\n\t"                     \
        "setp %b[r4]\n\t" "setbe %b[r5]"                                         \
        : [r1] "=q"(c), [r2] "=q"(z), [r3] "=q"(s), [r4] "=q"(p), [r5] "=q"(be), \
          [a] "+r"(a)                                                           \
        : [b] "r"(b), [c] "r"(count) : "rcx", "cc")
#define MASK (o | c << 1 | z << 2 | s << 3 | p << 4 | be << 5 | l << 6 | le << 7)

int main(void) {
    static const uint64_t values[] = {0, 1, 2, 3, 0x7f, 0x80, 0xff, 0x7fffffff, 0x80000000,
        0xffffffff, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000000),
        ~UINT64_C(0), UINT64_C(0x0123456789abcdef)};
    enum { N = sizeof values / sizeof *values };
    uint64_t h = 0;
    for (int round = 0; round < 20; ++round)
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j) {
                uint64_t a, b = values[j];
                const uint64_t count = (uint64_t)((i + j + round) % 5) * (j & 1 ? 1 : 0);
                uint8_t o, c, z, s, p, be, l, le;
#define RUN(body) a = values[i]; CONDITIONS(body); h = mix(mix(h, MASK), a)
#define SHIFT(body) a = values[i]; o = l = le = 0; UNSIGNED_CONDITIONS(body); h = mix(mix(h, MASK), a)
                RUN("cmp %[b], %[a]");
                RUN("add %[b], %[a]");
                RUN("sub %k[b], %k[a]");
                RUN("and %[b], %[a]");
                RUN("cmp %[b], %[a]\n\t adc %[b], %[a]");
                RUN("cmp %[b], %[a]\n\t sbb %b[b], %b[a]");
                RUN("cmp %[b], %[a]\n\t inc %[a]");          /* CF survives */
                RUN("add %[b], %[a]\n\t dec %k[a]");
                SHIFT("cmp %[b], %[a]\n\t shl %%cl, %[a]");     /* count 0 keeps all */
                SHIFT("add %[b], %[a]\n\t shr %%cl, %k[a]");
                SHIFT("sub %[b], %[a]\n\t sar %%cl, %[a]");
                SHIFT("cmp %[b], %[a]\n\t rol %%cl, %[a]");
                RUN("add %[b], %[a]\n\t mov (%%rsp), %%rcx\n\t cmp %[b], %[a]");
                RUN("cmp %[b], %[a]\n\t jbe 1f\n\t add $3, %[a]\n\t1:");
                RUN("test %[a], %[a]\n\t jle 1f\n\t neg %[a]\n\t1:");
                RUN("imul %[b], %[a]\n\t cmp $5, %[a]");
            }
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}
