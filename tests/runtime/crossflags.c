/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Flags that cross from one block to the next, over chains of blocks that do
 * and do not overwrite them before reading. */
#include <stdint.h>
#include <stdio.h>

static uint64_t hash = 14695981039346656037u;
static void mix(uint64_t v) { hash = (hash ^ v) * 1099511628211u; }

static uint8_t pages[64 * 4096];

#define FLAGS "pushfq; popq %[f]; andq $0x8d5, %[f]; "
/* The first block ends at the jmp; `body` begins the next one. */
#define CASE(body)                                                                  \
    do {                                                                            \
        uint64_t f = 0, x = a, y = b, c = i & 3;                                    \
        __asm__ volatile("addq %[y], %[x]; jmp 1f; 1: " body                        \
                         : [f] "=&r"(f), [x] "+&r"(x), [y] "+&r"(y), "+&c"(c)       \
                         : [m] "m"(pages[(i * 4096 + i) % sizeof pages]),           \
                           [w] "m"(pages[i % 512 * 8])                              \
                         : "cc", "memory");                                         \
        mix(f); mix(x); mix(y); mix(c);                                             \
    } while (0)

int main(void) {
    uint64_t s = 0x123456789abcdefu;
    for (unsigned i = 0; i < 60000; ++i) {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        const uint64_t a = i & 1 ? s : s >> 60, b = i & 2 ? ~s : s >> 33;
        CASE("adcq $0, %[x]; " FLAGS);                       /* reads at once */
        CASE("incq %[y]; adcq $0, %[x]; " FLAGS);            /* inc keeps CF */
        CASE("decq %[y]; " FLAGS);
        CASE("cmpq %[y], %[x]; " FLAGS);                     /* overwrites all */
        CASE("testq %[x], %[y]; " FLAGS);
        CASE("movq %[w], %[y]; cmpq %[y], %[x]; " FLAGS);    /* memory, then all */
        CASE("movzbq %[m], %[y]; subq %[y], %[x]; " FLAGS);  /* other pages */
        CASE("movq %[y], %[x]; " FLAGS);                     /* writes none */
        CASE("shlq %%cl, %[y]; " FLAGS "andq $0xc5, %[f]; ");    /* count may be 0 */
        CASE("jrcxz 2f; cmpq %[y], %[x]; 2: " FLAGS);        /* leaves before cmp */
        CASE("jc 2f; incq %[x]; 2: cmpq %[x], %[y]; " FLAGS);
        CASE("jmp 3f; 3: jmp 4f; 4: " FLAGS);
        CASE("notq %[x]; leaq 1(%[x]), %[y]; jmp 3f; 3: setbe %%cl; " FLAGS);
        CASE("rolq $1, %[x]; " FLAGS);                       /* only CF and OF */
        CASE("cmpq %[y], %[x]; jmp 3f; 3: xorq %[y], %[x]; jmp 4f; 4: " FLAGS);
    }
    printf("crossflags %016llx\n", (unsigned long long)hash);
    return 0;
}
