/* Native AMD64 register controls. The assembler emits fixed instructions in
 * .text, including both D0 /n and C0 /n 01. No runtime instruction synthesis.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if !defined(__x86_64__) || defined(__ILP32__)
#error "Requires native x86-64 Linux, LP64"
#endif

enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048,
       ARITH = CF | PF | AF | ZF | SF | OF };
enum form { D2_CL, D0_ONE, C0_IMM };
enum base { A, C, D, S, EXT, NREGS };
struct state { uint64_t q[NREGS], seed, before, after; };
typedef void (*run_fn)(struct state *, enum form, unsigned);

/* Preserve the entire compiler red zone. All operands live in registers.
 * The two PUSHFQs sample the actual entry/exit flags without disturbing them.
 * "byte" is an assembler directive. All three inputs have immediate constraints.
 */
#define RUN(PREFIX, OP, MODRM, COUNT, TAIL)                                   \
    __asm__ volatile ("leaq -128(%%rsp), %%rsp\n\t"                          \
                      "pushq %[flags]\n\tpopfq\n\t"                          \
                      "pushfq\n\tpopq %[entry]\n\t"                          \
                      PREFIX ".byte %c[op], %c[rm]" TAIL "\n\t"              \
                      "pushfq\n\tpopq %[flags]\n\t"                          \
                      "leaq 128(%%rsp), %%rsp"                               \
                      : "+a"(a), "+c"(c), "+d"(d), "+S"(s), "+r"(ext),       \
                        [flags] "+r"(flags), [entry] "=&r"(entry)             \
                      : [op] "i"(OP), [rm] "i"(MODRM), [n] "i"(COUNT)        \
                      : "memory", "cc")

#define IMM(P, M, N) case (N): RUN(P, 0xc0, M, N, ", %c[n]"); break;
#define FOUR(P, M, N) IMM(P,M,N) IMM(P,M,N+1) IMM(P,M,N+2) IMM(P,M,N+3)
#define SIXTEEN(P, M, N) FOUR(P,M,N) FOUR(P,M,N+4) FOUR(P,M,N+8) FOUR(P,M,N+12)
#define SIXTYFOUR(P, M, N) SIXTEEN(P,M,N) SIXTEEN(P,M,N+16) \
                           SIXTEEN(P,M,N+32) SIXTEEN(P,M,N+48)
#define FUNCTION(NAME, P, M)                                                  \
static __attribute__((noinline)) void NAME(struct state *v, enum form f, unsigned n) \
{                                                                             \
    uint64_t a = v->q[A], c = v->q[C], d = v->q[D], s = v->q[S];             \
    uint64_t flags = v->seed, entry;                                          \
    register uint64_t ext __asm__("r8") = v->q[EXT];                          \
    if (f == D2_CL) { RUN(P, 0xd2, M, 0, ""); }                              \
    else if (f == D0_ONE) { RUN(P, 0xd0, M, 0, ""); }                        \
    else switch (n) {                                                         \
        SIXTYFOUR(P,M,0) SIXTYFOUR(P,M,64) SIXTYFOUR(P,M,128) SIXTYFOUR(P,M,192) \
        default: abort();                                                     \
    }                                                                         \
    v->q[A] = a; v->q[C] = c; v->q[D] = d; v->q[S] = s; v->q[EXT] = ext;      \
    v->before = entry; v->after = flags;                                      \
}

#define PAIR(NAME, P, M) FUNCTION(rol_##NAME, P, M) FUNCTION(ror_##NAME, P, M+8)
PAIR(al,  "",               0xc0)
PAIR(ah,  "",               0xc4)
PAIR(cl,  "",               0xc1)
PAIR(ch,  "",               0xc5)
PAIR(dh,  "",               0xc6)
PAIR(sil, ".byte 0x40\n\t", 0xc6)
PAIR(r8b, ".byte 0x41\n\t", 0xc0)

struct operand { const char *name; enum base base; unsigned shift; run_fn op[2]; };
#define OPERAND(NAME, B, K) { #NAME, B, K, { rol_##NAME, ror_##NAME } }
static const struct operand operands[] = {
    OPERAND(al, A, 0), OPERAND(ah, A, 8), OPERAND(cl, C, 0), OPERAND(ch, C, 8),
    OPERAND(dh, D, 8), OPERAND(sil, S, 0), OPERAND(r8b, EXT, 0)
};

static uint64_t replace_byte(uint64_t old, unsigned shift, unsigned x)
{
    return (old & ~(UINT64_C(255) << shift)) | ((uint64_t)x << shift);
}

static unsigned rotate_byte(unsigned x, unsigned m, unsigned right)
{
    unsigned n = m % 8;
    for (unsigned i = 0; i < n; ++i)
        x = right ? (x >> 1) | ((x & 1) << 7) : ((x << 1) & 255) | (x >> 7);
    return x;
}

static unsigned expected_flags(unsigned in, unsigned y, unsigned m, unsigned right)
{
    if (!m) return in;
    unsigned carry = right ? y >> 7 : y & 1;
    unsigned out = (in & ~(CF | OF)) | carry;
    if (m == 1) {
        unsigned overflow = (y >> 7) ^ (right ? ((y >> 6) & 1) : carry);
        out |= overflow * OF;
    }
    return out;
}

int main(void)
{
    const unsigned bits[] = {CF, OF, PF, AF, ZF, SF};
    const char *forms[] = {"D2", "D0", "C0"};
    uint64_t cases[3] = {0}, zero = 0, multiple = 0, single = 0, undefined = 0;
    uint64_t initial;
    __asm__ volatile ("leaq -128(%%rsp), %%rsp\n\tpushfq\n\tpopq %0\n\t"
                      "leaq 128(%%rsp), %%rsp" : "=r"(initial) : : "memory");
    initial &= ~(uint64_t)ARITH;
    for (unsigned i = 0; i < sizeof operands / sizeof *operands; ++i) {
        const struct operand *o = &operands[i];
        for (unsigned right = 0; right < 2; ++right)
        for (enum form f = D2_CL; f <= C0_IMM; ++f)
        for (unsigned x = 0; x < 256; ++x) {
            int shared = f == D2_CL && o->base == C && !o->shift;
            unsigned counts = (shared || f == D0_ONE) ? 1 : 256;
            for (unsigned j = 0; j < counts; ++j) {
                unsigned n = shared ? x : f == D0_ONE ? 1 : j;
                unsigned m = n & 31;
                unsigned y = rotate_byte(x, m, right);
                unsigned mask = m > 1 ? ARITH & ~OF : ARITH;
                struct state in = {.q = {
                    [A] = UINT64_C(0xe590c24a8197ab65), [C] = UINT64_C(0x5c77a839d1612f37),
                    [D] = UINT64_C(0x356cb21899ac8d42), [S] = UINT64_C(0x113efe4922b1ad52),
                    [EXT] = UINT64_C(0xca3126477e643dac)
                }};
                if (f == D2_CL) in.q[C] = replace_byte(in.q[C], 0, n);
                in.q[o->base] = replace_byte(in.q[o->base], o->shift, x);
                struct state expected = in;
                expected.q[o->base] = replace_byte(in.q[o->base], o->shift, y);
                for (unsigned seed = 0; seed < 64; ++seed) {
                    unsigned flags = 0;
                    for (unsigned k = 0; k < 6; ++k)
                        if (seed & (1u << k)) flags |= bits[k];
                    unsigned want = expected_flags(flags, y, m, right) & mask;
                    struct state actual = in;
                    actual.seed = initial | flags;
                    o->op[right](&actual, f, n);
                    unsigned before = actual.before & ARITH, after = actual.after & mask;
                    for (unsigned r = 0; r < NREGS; ++r) {
                        if (before == flags && after == want && actual.q[r] == expected.q[r])
                            continue;
                        fprintf(stderr, "FAIL %s %s %s x=%02x n=%u seed=%03x before=%03x "
                                "mask=%03x flags=%03x/%03x q%u=%016" PRIx64 "/%016" PRIx64 "\n",
                                right ? "ROR" : "ROL", forms[f], o->name, x, n, flags,
                                before, mask, after, want, r, actual.q[r], expected.q[r]);
                        return 1;
                    }
                    ++cases[f];
                    zero += !m;
                    multiple += m != 0 && m % 8 == 0;
                    single += m == 1;
                    undefined += m > 1;
                }
            }
        }
    }
    printf("Operands AL AH CL CH DH SIL R8B, arithmetic flag seeds=64\n");
    printf("D2=%" PRIu64 " D0=%" PRIu64 " C0=%" PRIu64 "\n",
           cases[D2_CL], cases[D0_ONE], cases[C0_IMM]);
    printf("masked_zero=%" PRIu64 " nonzero_multiple_of_8=%" PRIu64
           " masked_one=%" PRIu64 " undefined_OF_excluded=%" PRIu64 "\n",
           zero, multiple, single, undefined);
    printf("AMD64 ROL/ROR byte oracle PASS cases=%" PRIu64 "\n",
           cases[D2_CL] + cases[D0_ONE] + cases[C0_IMM]);
    return 0;
}
