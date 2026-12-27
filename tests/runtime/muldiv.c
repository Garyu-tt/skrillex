/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One-operand MUL, IMUL, DIV and IDIV at every width, register and memory
 * operands, ordinary and edge values, including dividends wider than the
 * operand. Nothing here may raise #DE. */
#include <stdint.h>
#include <stdio.h>

static uint64_t seed = 0x2545f4914f6cdd1du, hash = 1469598103934665603u;
static uint64_t next(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}
static uint64_t value(void) {
    static const uint64_t edge[] = {0, 1, 2, 3, 7, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff,
        0x7fffffff, 0x80000000, 0xffffffff, 0x7fffffffffffffff, 0x8000000000000000,
        0xffffffffffffffff, 0xfffffffffffffffe, 0x100000000, 0xffffffff80000000};
    const uint64_t r = next();
    if (r % 3 == 0) return edge[(r >> 8) % (sizeof edge / sizeof *edge)];
    return r % 3 == 1 ? next() >> (r >> 8) % 64 : next();
}
static void mix(uint64_t v) { hash = (hash ^ v) * 1099511628211u; }

#define MUL(body, ...)                                                        \
    do {                                                                      \
        uint64_t a = value(), d = value(), b = value(), f;                    \
        uint64_t m = b;                                                       \
        __asm__ volatile(body "\n\tpushfq\n\tpopq %[f]"                       \
                         : "+a"(a), "+d"(d), [f] "=r"(f)                      \
                         : [b] "r"(b), [m] "m"(m) : "cc");                    \
        mix(a); mix(d); mix(f & 0x801u);                                      \
    } while (0)

/* Divide only where x86 would not fault. */
static void divide(unsigned bits, int is_signed, int memory) {
    const uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    uint64_t a = value(), d = value(), b = value() & mask;
    const unsigned shape = (unsigned)(next() % 4);
    if (shape == 0) d = 0;                                     /* cleared */
    if (shape == 1) d = a & (UINT64_C(1) << (bits - 1)) ? mask : 0; /* CQO, CDQ */
    if (shape == 2 && b) d = value() % b;                      /* a wide dividend */
    if (bits == 8 && shape < 3) /* the dividend is AX */
        a = (a & ~UINT64_C(0xff00)) | (shape == 1 && (a & 0x80) ? 0xff00 : shape == 2 && b ? (value() % b) << 8 : 0);
    if (!b) return;
    const uint64_t high = bits == 8 ? a >> 8 & 0xff : d & mask;
    if (!is_signed) {
        if (high >= b) return;
    } else {
        const unsigned __int128 wide = (unsigned __int128)high << bits | (a & mask);
        const unsigned shift = 128 - 2 * bits;
        const __int128 n = (__int128)(wide << shift) >> shift;
        const int64_t divisor = (int64_t)(b << (64 - bits)) >> (64 - bits);
        const __int128 limit = (__int128)1 << (bits - 1);
        if (divisor == -1 && n == (__int128)((unsigned __int128)1 << 127)) return;
        if (n / divisor >= limit || n / divisor < -limit) return;
    }
    uint64_t m = b;
#define D(op, reg)                                                                     \
    do {                                                                               \
        const reg held = (reg)m;                                                       \
        if (memory) __asm__ volatile(op " %[m]" : "+a"(a), "+d"(d) : [m] "m"(held) : "cc"); \
        else __asm__ volatile(op " %[b]" : "+a"(a), "+d"(d) : [b] "r"((reg)b) : "cc");  \
    } while (0)
    if (bits == 64) { if (is_signed) D("idivq", uint64_t); else D("divq", uint64_t); }
    else if (bits == 32) { if (is_signed) D("idivl", uint32_t); else D("divl", uint32_t); }
    else if (bits == 16) { if (is_signed) D("idivw", uint16_t); else D("divw", uint16_t); }
    else { if (is_signed) D("idivb", uint8_t); else D("divb", uint8_t); }
    mix(a); mix(d);
}

int main(void) {
    for (int i = 0; i < 4000; ++i) {
        MUL("mulq %[b]");
        MUL("imulq %[b]");
        MUL("mull %k[b]");
        MUL("imull %k[b]");
        MUL("mulq %[m]");
        MUL("imulq %[m]");
        MUL("mull %[m]");
        MUL("imull %[m]");
        MUL("mulw %w[b]");
        MUL("imulb %b[b]");
        /* The result feeds the next instruction in the same block. */
        MUL("movq %[b], %%rax; mulq %[b]; addq %%rdx, %%rax; imulq %[m]");
        for (unsigned bits = 8; bits <= 64; bits *= 2)
            for (int k = 0; k < 4; ++k) divide(bits, k & 1, k >> 1);
    }
    printf("total %016llx\n", (unsigned long long)hash);
    return 0;
}
