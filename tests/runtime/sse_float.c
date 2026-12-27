// SPDX-License-Identifier: GPL-3.0-or-later
/* SSE arithmetic, comparisons and conversions in code hot enough to be
 * translated, over values where x86 and the host FPU differ and MXCSR settings
 * that send the work back to the interpreter. Every result bit, the upper lanes,
 * the MXCSR exception flags and the integer flags must be the processor's.
 * With an argument naming a case, its inputs and outputs are printed. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint64_t value[2];
    uint64_t general, flags;
    uint32_t mxcsr;
} Out;

typedef void Case(const uint64_t *x, const uint64_t *y, const uint32_t *csr, Out *o);

#define RUN(name, body)                                                           \
    static __attribute__((noinline)) void name(const uint64_t *x, const uint64_t *y, \
                                               const uint32_t *csr, Out *o) {     \
        __asm__ volatile("ldmxcsr (%[c])\n\t"                                     \
                         "movdqu (%[x]),%%xmm0\n\t"                               \
                         "movdqu (%[y]),%%xmm1\n\t"                               \
                         "mov (%[y]),%%rax\n\t"                                   \
                         "jmp 1f\n1:\n\t" body "\n\t"                             \
                         "jmp 2f\n2:\n\t"                                         \
                         "movdqu %%xmm0,(%[o])\n\t"                               \
                         "mov %%rax,16(%[o])\n\t"                                 \
                         "stmxcsr 32(%[o])"                                       \
                         :: [c] "r"(csr), [x] "r"(x), [y] "r"(y), [o] "r"(o)      \
                         : "rax", "rcx", "rdx", "r8", "r9", "r10", "xmm0", "xmm1", \
                           "xmm2", "cc", "memory");                               \
    }

#define BINARY(op) RUN(op##_r, #op " %%xmm1,%%xmm0") RUN(op##_m, #op " (%[y]),%%xmm0")
#define PACKED(op) RUN(op##_r, #op " %%xmm1,%%xmm0")
BINARY(addsd) BINARY(subsd) BINARY(mulsd) BINARY(divsd) BINARY(sqrtsd)
BINARY(minsd) BINARY(maxsd)
BINARY(addss) BINARY(subss) BINARY(mulss) BINARY(divss) BINARY(sqrtss)
BINARY(minss) BINARY(maxss)
PACKED(addpd) PACKED(subpd) PACKED(mulpd) PACKED(divpd) PACKED(sqrtpd) PACKED(minpd) PACKED(maxpd)
PACKED(addps) PACKED(subps) PACKED(mulps) PACKED(divps) PACKED(sqrtps) PACKED(minps) PACKED(maxps)
BINARY(cvtsd2ss) BINARY(cvtss2sd)

/* The comparison starts with OF and SF set, which it must clear. */
#define COMPARE(name, op)                                                         \
    RUN(name, "xor %%rax,%%rax\n\t xor %%rcx,%%rcx\n\t xor %%rdx,%%rdx\n\t"      \
              "xor %%r8,%%r8\n\t xor %%r9,%%r9\n\t mov $0x7fffffff,%%r10d\n\t"    \
              "add $1,%%r10d\n\t" op "\n\t"                                       \
              "setb %%al\n\t sete %%cl\n\t setp %%dl\n\t seto %%r8b\n\t"          \
              "sets %%r9b\n\t shl $1,%%ecx\n\t shl $2,%%edx\n\t shl $3,%%r8d\n\t" \
              "shl $4,%%r9d\n\t or %%rcx,%%rax\n\t or %%rdx,%%rax\n\t"            \
              "or %%r8,%%rax\n\t or %%r9,%%rax")
COMPARE(comisd_r, "comisd %%xmm1,%%xmm0")
COMPARE(comisd_m, "comisd (%[y]),%%xmm0")
COMPARE(ucomisd_r, "ucomisd %%xmm1,%%xmm0")
COMPARE(comiss_r, "comiss %%xmm1,%%xmm0")
COMPARE(ucomiss_r, "ucomiss %%xmm1,%%xmm0")
COMPARE(ucomiss_m, "ucomiss (%[y]),%%xmm0")
RUN(comisd_lahf, "comisd %%xmm1,%%xmm0\n\t lahf\n\t movzwl %%ax,%%eax\n\t and $0xd500,%%eax")

#define TOINT(name, op) RUN(name, op)
TOINT(cvttsd2si32, "cvttsd2si %%xmm1,%%eax")
TOINT(cvttsd2si64, "cvttsd2si %%xmm1,%%rax")
TOINT(cvttss2si32, "cvttss2si %%xmm1,%%eax")
TOINT(cvttss2si64, "cvttss2si %%xmm1,%%rax")
TOINT(cvtsd2si32, "cvtsd2si %%xmm1,%%eax")
TOINT(cvtsd2si64, "cvtsd2si (%[y]),%%rax")
TOINT(cvtss2si32, "cvtss2si %%xmm1,%%eax")
TOINT(cvtss2si64, "cvtss2si (%[y]),%%rax")
TOINT(cvttsd2si32_m, "cvttsd2si (%[y]),%%eax")
RUN(cvtsi2sd32, "cvtsi2sd %%eax,%%xmm0")
RUN(cvtsi2sd64, "cvtsi2sd %%rax,%%xmm0")
RUN(cvtsi2ss32, "cvtsi2ss %%eax,%%xmm0")
RUN(cvtsi2ss64, "cvtsi2ss %%rax,%%xmm0")
RUN(cvtsi2sd32_m, "cvtsi2sdl (%[y]),%%xmm0")
RUN(cvtsi2ss64_m, "cvtsi2ssq (%[y]),%%xmm0")
/* Several operations in one block, later ones reading earlier results and
 * flags, with a memory operand in the middle. */
RUN(chain, "addsd %%xmm1,%%xmm0\n\t mulsd (%[y]),%%xmm0\n\t movapd %%xmm0,%%xmm2\n\t"
           "divsd %%xmm1,%%xmm2\n\t sqrtsd %%xmm2,%%xmm2\n\t xor %%eax,%%eax\n\t"
           "ucomisd %%xmm2,%%xmm0\n\t seta %%al\n\t cvttsd2si %%xmm2,%%rcx\n\t"
           "add %%rcx,%%rax\n\t subsd %%xmm2,%%xmm0")

#define BOTH(op) {#op " reg", op##_r}, {#op " mem", op##_m},
#define ONE(op) {#op, op##_r},
#define IT(name) {#name, name},
static const struct {
    const char *name;
    Case *run;
} cases[] = {
    BOTH(addsd) BOTH(subsd) BOTH(mulsd) BOTH(divsd) BOTH(sqrtsd) BOTH(minsd) BOTH(maxsd)
    BOTH(addss) BOTH(subss) BOTH(mulss) BOTH(divss) BOTH(sqrtss) BOTH(minss) BOTH(maxss)
    ONE(addpd) ONE(subpd) ONE(mulpd) ONE(divpd) ONE(sqrtpd) ONE(minpd) ONE(maxpd)
    ONE(addps) ONE(subps) ONE(mulps) ONE(divps) ONE(sqrtps) ONE(minps) ONE(maxps)
    BOTH(cvtsd2ss) BOTH(cvtss2sd)
    IT(comisd_r) IT(comisd_m) IT(ucomisd_r) IT(comiss_r) IT(ucomiss_r) IT(ucomiss_m)
    IT(comisd_lahf)
    IT(cvttsd2si32) IT(cvttsd2si64) IT(cvttss2si32) IT(cvttss2si64) IT(cvtsd2si32)
    IT(cvtsd2si64) IT(cvtss2si32) IT(cvtss2si64) IT(cvttsd2si32_m)
    IT(cvtsi2sd32) IT(cvtsi2sd64) IT(cvtsi2ss32) IT(cvtsi2ss64) IT(cvtsi2sd32_m)
    IT(cvtsi2ss64_m) IT(chain)
};

static const uint64_t doubles[] = {
    0, 0x8000000000000000, 0x3ff0000000000000, 0xbff0000000000000, 0x4000000000000000,
    0x3fe0000000000000, 0x3fb999999999999a, 0x3ff8000000000000, 0x4004000000000000,
    0xc004000000000000, 0x7fefffffffffffff, 0xffefffffffffffff, 0x0010000000000000,
    0x8010000000000000, 0x0010000000000001, 0x000fffffffffffff, 0x0000000000000001,
    0x800fffffffffffff, 0x7ff0000000000000, 0xfff0000000000000, 0x7ff8000000000001,
    0x7ff0000000000001, 0xfff8000000000000, 0xfff4000000000123, 0x41e0000000000000,
    0xc1e0000000000000, 0x41dfffffffc00000, 0x41dfffffffe00000, 0xc1e0000000200000,
    0x43e0000000000000, 0xc3e0000000000000, 0x43dfffffffffffff,
    /* Products and quotients on either side of the smallest normal. */
    0x3fefffffffffffff, 0x3ff0000000000001, 0x1ff0000000000000, 0x2000000000000000,
    0x0180000000000000, 0x7fd0000000000000, 0x3cb0000000000000, 0x36a0000000000000,
    0x380fffffffffffff, 0x47efffffe0000000, 0x47effffff0000000, 0x3810000000000000,
};
static const uint32_t singles[] = {
    0, 0x80000000, 0x3f800000, 0xbf800000, 0x40000000, 0x3f000000, 0x3dcccccd, 0x40200000,
    0xc0200000, 0x7f7fffff, 0xff7fffff, 0x00800000, 0x80800000, 0x00800001, 0x007fffff,
    0x00000001, 0x807fffff, 0x7f800000, 0xff800000, 0x7fc00001, 0x7f800001, 0xffc00000,
    0x4f000000, 0xcf000000, 0x4effffff, 0x5f000000, 0xdf000000, 0x3f7fffff, 0x3f800001,
    0x1f800000, 0x20000000, 0x00ffffff, 0x7e800000, 0x34000000,
};

static uint64_t state = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* One 64-bit half: a double, or two singles, from the table or random. */
static uint64_t pick(int single, unsigned how, unsigned at) {
    if (single) {
        uint64_t half[2];
        for (unsigned i = 0; i < 2; ++i)
            half[i] = how == 0 ? singles[(at + i * 7) % COUNT(singles)]
                    : how == 1 ? singles[next() % COUNT(singles)]
                    : how == 2 ? (uint32_t)next()
                               : (uint32_t)(0x3f000000u + (next() & 0x01ffffffu));
        return half[0] | half[1] << 32;
    }
    return how == 0 ? doubles[at % COUNT(doubles)]
         : how == 1 ? doubles[next() % COUNT(doubles)]
         : how == 2 ? next()
                    : 0x3fe0000000000000ull + (next() & 0x003fffffffffffffull);
}

int main(int argc, char **argv) {
    static const uint32_t settings[] = {0x1f80, 0x1f80, 0x1f80, 0x1fbf, 0x3f80, 0x5f80,
                                        0x7f80, 0x9f80, 0x1fc0, 0x9fc0};
    for (unsigned c = 0; c < COUNT(cases); ++c) {
        const char *name = cases[c].name;
        const int show = argc > 1 && !strcmp(argv[1], name);
        /* Names ending in ss or ps before the form work on singles. */
        const int single = strstr(name, "ss ") || strstr(name, "ps") || strstr(name, "iss") ||
                           strstr(name, "cvttss") || strstr(name, "cvtss") ||
                           !strcmp(name, "cvtsi2ss32") ? 1 : 0;
        uint64_t digest = 1469598103934665603ull;
        state = 0x9e3779b97f4a7c15ull + c;
        for (unsigned pass = 0; pass < 12000; ++pass) {
            uint64_t x[2] __attribute__((aligned(16))), y[2] __attribute__((aligned(16)));
            /* First every pair of table values, then random ones. */
            const size_t table = single ? COUNT(singles) : COUNT(doubles);
            const int paired = pass < table * table;
            const unsigned how = paired ? 0 : 1 + pass % 3;
            x[0] = pick(single, how, (unsigned)(pass / table));
            x[1] = pick(single, how == 0 ? 1 : how, 0);
            y[0] = pick(single, how, (unsigned)(pass % table));
            y[1] = pick(single, how == 0 ? 3 : how, 0);
            if (strstr(name, "cvtsi2") && pass % 2) y[0] = next() >> (pass % 63);
            const uint32_t csr = settings[(uint32_t)(pass * 2654435761u + c) % 65521u % COUNT(settings)];
            Out o = {{0, 0}, 0, 0, 0};
            cases[c].run(x, y, &csr, &o);
            if (show)
                printf("%u csr %04x x %016llx %016llx y %016llx %016llx -> %016llx %016llx "
                       "rax %016llx mxcsr %04x\n",
                       pass, csr, (unsigned long long)x[1], (unsigned long long)x[0],
                       (unsigned long long)y[1], (unsigned long long)y[0],
                       (unsigned long long)o.value[1], (unsigned long long)o.value[0],
                       (unsigned long long)o.general, o.mxcsr);
            const uint64_t words[] = {o.value[0], o.value[1], o.general, o.mxcsr};
            for (unsigned i = 0; i < COUNT(words); ++i)
                for (unsigned b = 0; b < 64; b += 8)
                    digest = (digest ^ (words[i] >> b & 0xff)) * 1099511628211ull;
        }
        printf("%-16s %016llx\n", name, (unsigned long long)digest);
    }
    uint32_t standard = 0x1f80;
    __asm__ volatile("ldmxcsr %0" :: "m"(standard));
    return 0;
}
