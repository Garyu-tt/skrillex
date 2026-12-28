/* SPDX-License-Identifier: GPL-3.0-or-later */
/* BSF and BSR at every width, register and memory forms, zero source included. */
#include <stdint.h>
#include <stdio.h>
static uint64_t hash = 1469598103934665603u;
static void mix(uint64_t v) { hash = (hash ^ v) * 1099511628211u; }
#define SCAN(op, type, reg, src_constraint)                                          \
    do {                                                                             \
        uint64_t d = old;                                                            \
        type s = (type)x;                                                            \
        unsigned char z;                                                             \
        __asm__ volatile(op " %" reg "[s], %" reg "[d]\n\tsetz %[z]"                 \
                         : [d] "+r"(d), [z] "=q"(z) : [s] src_constraint(s) : "cc"); \
        mix(d); mix(z);                                                              \
    } while (0)
int main(void) {
    static uint64_t cell;
    uint64_t seed = 0x9e3779b97f4a7c15u, old = 0;
    for (int i = 0; i < 40000; ++i) {
        seed = seed * 6364136223846793005u + 1442695040888963407u;
        uint64_t x = seed >> (seed >> 58);
        if (i % 7 == 0) x = 0;
        if (i % 11 == 0) x = (uint64_t)1 << (i % 64);
        if (i % 13 == 0) x <<= 32;
        cell = x;
        old = seed ^ 0xa5a5a5a5a5a5a5a5u;
        SCAN("bsf", uint16_t, "w", "r"); SCAN("bsr", uint16_t, "w", "r");
        SCAN("bsf", uint32_t, "k", "r"); SCAN("bsr", uint32_t, "k", "r");
        SCAN("bsf", uint64_t, "q", "r"); SCAN("bsr", uint64_t, "q", "r");
        SCAN("bsf", uint16_t, "w", "m"); SCAN("bsr", uint16_t, "w", "m");
        SCAN("bsf", uint32_t, "k", "m"); SCAN("bsr", uint32_t, "k", "m");
        SCAN("bsf", uint64_t, "q", "m"); SCAN("bsr", uint64_t, "q", "m");
        uint64_t a = x, b = x;
        __asm__ volatile("bsf %0, %0" : "+r"(a) : : "cc");
        __asm__ volatile("bsr %k0, %k0" : "+r"(b) : : "cc");
        mix(a); mix(b);
        uint64_t c = old;
        __asm__ volatile("bsf %1, %0" : "+r"(c) : "m"(cell) : "cc");
        mix(c);
    }
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
