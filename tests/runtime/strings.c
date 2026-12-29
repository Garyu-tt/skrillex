// SPDX-License-Identifier: GPL-3.0-or-later
// REP STOS and REP MOVS, which translated code carries out itself: every width,
// counts around a page and around what it takes on, operands across a page
// boundary, overlap both ways, the direction flag, faults part of the way
// through, flags and registers across the instruction, and code it has written.
#define _GNU_SOURCE
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>

#define PAGE 4096

static uint64_t digest = UINT64_C(14695981039346656037);
static void mix(uint64_t v) { digest = (digest ^ v) * UINT64_C(1099511628211); }
static void mix_bytes(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) mix(p[i]);
}

typedef struct { uint64_t rcx, rsi, rdi, flags, kept; } After;

/* The flags of `l - r` are pending when the instruction runs and read after it,
 * and r8..r12 must come through. */
#define STRING_OP(name, insn)                                                              \
    static void __attribute__((noinline)) name(void *to, const void *from, uint64_t n,    \
                                              uint64_t value, uint64_t l, After *after) { \
        uint64_t rcx = n, flags, kept;                                                     \
        const void *rsi = from;                                                            \
        void *rdi = to;                                                                    \
        __asm__ volatile(                                                                  \
            "mov %[l],%%r8\n\t lea 1(%[l]),%%r9\n\t lea 2(%[l]),%%r10\n\t"                \
            "lea 3(%[l]),%%r11\n\t lea 4(%[l]),%%r12\n\t"                                 \
            "cmp $1000,%[l]\n\t" insn "\n\t"                                              \
            "pushfq\n\t pop %[flags]\n\t"                                                  \
            "lea (%%r8,%%r9,2),%[kept]\n\t lea (%[kept],%%r10,4),%[kept]\n\t"             \
            "add %%r11,%[kept]\n\t xor %%r12,%[kept]\n\t"                                 \
            : "+c"(rcx), "+S"(rsi), "+D"(rdi), [flags] "=&r"(flags), [kept] "=&r"(kept)   \
            : [l] "r"(l), "a"(value)                                                       \
            : "r8", "r9", "r10", "r11", "r12", "memory", "cc");                            \
        after->rcx = rcx;                                                                  \
        after->rsi = (uint64_t)rsi;                                                        \
        after->rdi = (uint64_t)rdi;                                                        \
        after->flags = flags & 0xcd5;                                                      \
        after->kept = kept;                                                                \
    }
STRING_OP(stosb, "rep stosb")
STRING_OP(stosd, "rep stosl")
STRING_OP(stosq, "rep stosq")
STRING_OP(movsb, "rep movsb")
STRING_OP(movsd, "rep movsl")
STRING_OP(movsq, "rep movsq")
STRING_OP(stosq_back, "std\n\t rep stosq\n\t cld")
STRING_OP(movsb_back, "std\n\t rep movsb\n\t cld")

typedef void Op(void *, const void *, uint64_t, uint64_t, uint64_t, After *);
static const struct { Op *run; unsigned width; int copy; } ops[] = {
    {stosb, 1, 0}, {stosd, 4, 0}, {stosq, 8, 0}, {movsb, 1, 1}, {movsd, 4, 1}, {movsq, 8, 1}};

static sigjmp_buf back;
static volatile uint64_t fault_at, fault_rcx, fault_rsi, fault_rdi;
static void on_fault(int s, siginfo_t *i, void *context) {
    ucontext_t *u = context;
    (void)s;
    fault_at = (uint64_t)i->si_addr;
    fault_rcx = (uint64_t)u->uc_mcontext.gregs[REG_RCX];
    fault_rsi = (uint64_t)u->uc_mcontext.gregs[REG_RSI];
    fault_rdi = (uint64_t)u->uc_mcontext.gregs[REG_RDI];
    siglongjmp(back, 1);
}

static void report(const After *a, const uint8_t *m) {
    mix(a->rcx);
    mix(a->rsi - (uint64_t)m);
    mix(a->rdi - (uint64_t)m);
    mix(a->flags);
    mix(a->kept);
}

static void fill(uint8_t *m, size_t n) {
    for (size_t i = 0; i < n; ++i) m[i] = (uint8_t)(i * 31 + (i >> 8));
}

int main(void) {
    static uint8_t alternate[1 << 16];
    stack_t ss = {.ss_sp = alternate, .ss_size = sizeof alternate};
    sigaltstack(&ss, NULL);
    struct sigaction act;
    memset(&act, 0, sizeof act);
    act.sa_sigaction = on_fault;
    act.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &act, NULL);

    const size_t size = 8 * PAGE;
    uint8_t *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return 1;
    After a;

    static const uint64_t counts[] = {0, 1, 2, 3, 4, 7, 31, 511, 512, 513, 1023, 1024, 1025,
                                      4095, 4096, 4097, 5000};
    static const int shifts[] = {0, 1, 3, 4, 7, 8, -1, -5, -8};
    for (unsigned o = 0; o < 6; ++o) {
        const unsigned w = ops[o].width;
        for (unsigned c = 0; c < sizeof counts / sizeof *counts; ++c) {
            const uint64_t n = counts[c];
            if (n * w > 2 * PAGE + 64) continue;
            for (unsigned s = 0; s < sizeof shifts / sizeof *shifts; ++s) {
                fill(m, size);
                uint8_t *to = m + 4 * PAGE - 16 + shifts[s];
                const uint8_t *from = m + PAGE - 8 + shifts[(s + 3) % 9];
                ops[o].run(to, from, n, UINT64_C(0x8877665544332211), 999 + s % 3, &a);
                report(&a, m);
                if (n) mix_bytes(to - 16, n * w + 32);
            }
        }
        /* Overlap, both ways round. */
        if (ops[o].copy)
            for (int d = -17; d <= 17; ++d) {
                fill(m, size);
                ops[o].run(m + PAGE + 64 + d, m + PAGE + 64, 40, 0, 1000, &a);
                report(&a, m);
                mix_bytes(m + PAGE + 32, 40 * w + 96);
                fill(m, size);
                ops[o].run(m + 2 * PAGE - 32 + d, m + 2 * PAGE - 32, 24, 0, 1000, &a);
                report(&a, m);
                mix_bytes(m + 2 * PAGE - 64, 24 * w + 96);
            }
    }

    /* The direction flag: down, and across a boundary. */
    for (int i = 0; i < 200; ++i) {
        fill(m, size);
        stosq_back(m + 2 * PAGE + 64 + i % 9, m, 20, i, i + 900, &a);
        report(&a, m);
        movsb_back(m + 3 * PAGE + 17, m + PAGE + 21 + i % 5, 60, 0, i + 900, &a);
        report(&a, m);
        mix_bytes(m + 2 * PAGE - 128, 256);
        mix_bytes(m + 3 * PAGE - 64, 128);
    }

    /* Warm: the same sites again and again, as a library's fill and copy are. */
    for (int i = 0; i < 20000; ++i) {
        stosq(m + 5 * PAGE - 40 + i % 80, m, 3 + i % 9, i, i % 2000, &a);
        report(&a, m);
        movsq(m + 6 * PAGE - 24 + i % 48, m + 5 * PAGE - 40 + i % 80, 1 + i % 6, 0, i % 2000, &a);
        report(&a, m);
        if (i % 97 == 0) mix_bytes(m + 5 * PAGE - 64, PAGE + 128);
    }

    /* Faults part of the way through: a page that cannot be written, then one
     * that cannot be reached at all, as destination and as source. */
    for (int protection = 0; protection < 2; ++protection) {
        for (unsigned o = 0; o < 6; ++o)
            for (int lead = 0; lead <= 40; lead += 5) {
                if (mprotect(m + 3 * PAGE, PAGE, PROT_READ | PROT_WRITE)) return 2;
                fill(m, size);
                if (mprotect(m + 3 * PAGE, PAGE, protection ? PROT_NONE : PROT_READ)) return 3;
                if (!sigsetjmp(back, 1)) {
                    ops[o].run(m + 3 * PAGE - lead, m + PAGE, 30, 7, 1000, &a);
                    report(&a, m);
                } else {
                    mix(fault_at - (uint64_t)m);
                    mix(fault_rcx);
                    mix(fault_rdi - (uint64_t)m);
                    if (ops[o].copy) mix(fault_rsi - (uint64_t)m);
                }
                mix_bytes(m + 3 * PAGE - 64, 64);
                if (protection && ops[o].copy) {
                    if (!sigsetjmp(back, 1)) {
                        ops[o].run(m + 6 * PAGE, m + 3 * PAGE - lead, 30, 7, 1000, &a);
                        report(&a, m);
                    } else {
                        mix(fault_at - (uint64_t)m);
                        mix(fault_rcx);
                        mix(fault_rdi - (uint64_t)m);
                        mix(fault_rsi - (uint64_t)m);
                    }
                    mix_bytes(m + 6 * PAGE, 30 * ops[o].width);
                }
            }
    }
    if (mprotect(m + 3 * PAGE, PAGE, PROT_READ | PROT_WRITE)) return 4;

    /* Code written by a fill and by a copy, run, and written over again. */
    uint8_t *code = mmap(NULL, 2 * PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) return 5;
    for (int i = 0; i < 600; ++i) {
        /* mov eax,imm32; ret */
        uint8_t body[8] = {0xb8, (uint8_t)i, (uint8_t)(i >> 8), 0, 0, 0xc3, 0x90, 0x90};
        uint64_t word;
        memcpy(&word, body, 8);
        uint8_t *at = code + PAGE - 8 * (i % 3);
        if (i % 2) stosq(at, m, 2, word, 1, &a);
        else movsq(at, body, 1, 0, 1, &a);
        int (*run)(void) = (int (*)(void))at;
        mix((uint64_t)run());
        mix((uint64_t)run());
    }

    printf("%012llx\n", (unsigned long long)(digest & UINT64_C(0xffffffffffff)));
    return 0;
}
