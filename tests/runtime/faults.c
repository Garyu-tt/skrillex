/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Access faults taken in the middle of hot loops, so that they come from
 * translated blocks: the address, the running values and what was written
 * before must be those of the faulting instruction. */
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#define PAGE 4096ul
#define PAGES 16ul
static unsigned char *area;
static volatile uintptr_t fault_at;
static volatile unsigned faults;
static sigjmp_buf back;

/* Demand paging: open the page the fault names and run the instruction again. */
static void open_page(int signal, siginfo_t *info, void *context) {
    (void)signal;
    (void)context;
    const uintptr_t at = (uintptr_t)info->si_addr;
    fault_at = fault_at * 31 + (at - (uintptr_t)area) + (unsigned)info->si_code;
    ++faults;
    if (at < (uintptr_t)area || at >= (uintptr_t)area + PAGES * PAGE ||
        mprotect((void *)(at & ~(PAGE - 1)), PAGE, PROT_READ | PROT_WRITE))
        _exit(3);
}

static void leave(int signal, siginfo_t *info, void *context) {
    fault_at = (uintptr_t)info->si_addr;
    ++faults;
    (void)context;
    siglongjmp(back, signal);
}

static void on(int signal, void (*handler)(int, siginfo_t *, void *)) {
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_sigaction = handler;
    a.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(signal, &a, NULL);
}

#define WALK(type, name)                                                         \
    static __attribute__((noinline)) uint64_t name(volatile type *p, size_t n) { \
        uint64_t sum = 0;                                                        \
        for (size_t i = 0; i < n; ++i) { p[i] = (type)(i * 7 + 1); sum += p[i]; } \
        for (size_t i = 0; i < n; ++i) sum = sum * 3 + p[i];                     \
        return sum;                                                              \
    }
WALK(uint8_t, walk8)
WALK(uint16_t, walk16)
WALK(uint32_t, walk32)
WALK(uint64_t, walk64)

typedef uint64_t Pair __attribute__((vector_size(16)));
static __attribute__((noinline)) uint64_t walk128(volatile Pair *p, size_t n) {
    Pair sum = {0, 0};
    for (size_t i = 0; i < n; ++i) { p[i] = (Pair){i, i * 3}; }
    for (size_t i = 0; i < n; ++i) { sum += p[i]; }
    return sum[0] * 31 + sum[1];
}

static __attribute__((noinline)) uint64_t peek(volatile uint64_t *p) { return *p; }
static __attribute__((noinline)) void poke(volatile uint64_t *p, uint64_t v) { *p = v; }

int main(void) {
    area = mmap(NULL, PAGES * PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (area == MAP_FAILED) return 1;
    on(SIGSEGV, open_page);
    for (unsigned round = 0; round < 3; ++round) {
        uint64_t sum;
#define ROUND(type, walk)                                                        \
        mprotect(area, PAGES * PAGE, PROT_NONE);                                 \
        faults = 0; fault_at = 0;                                                \
        sum = walk((volatile type *)area, PAGES * PAGE / sizeof(type));          \
        printf("%s %u faults=%u at=%lx sum=%016lx\n", #walk, round, faults,      \
               (unsigned long)fault_at, (unsigned long)sum);
        ROUND(uint8_t, walk8)
        ROUND(uint16_t, walk16)
        ROUND(uint32_t, walk32)
        ROUND(uint64_t, walk64)
        ROUND(Pair, walk128)
    }

    /* Warm the two single accesses so they are translated, then refuse them. */
    mprotect(area, PAGES * PAGE, PROT_READ | PROT_WRITE);
    uint64_t total = 0;
    for (unsigned i = 0; i < 2000; ++i) {
        poke((uint64_t *)(area + i % 512 * 8), i);
        total += peek((uint64_t *)(area + i % 512 * 8));
    }
    printf("warm %lu\n", (unsigned long)total);
    mprotect(area + PAGE, PAGE, PROT_READ);
    mprotect(area + 2 * PAGE, PAGE, PROT_NONE);
    on(SIGSEGV, leave);
    on(SIGBUS, leave);
    const uintptr_t refused[] = {
        (uintptr_t)area + PAGE, (uintptr_t)area + 2 * PAGE, (uintptr_t)area + 2 * PAGE - 4,
        16, UINT64_C(0x140000000), UINT64_C(0x500000000), UINT64_C(0x7f1234567000),
        UINT64_C(0x8000000000), UINT64_C(0xfffffff8), UINT64_C(0x100000000),
        UINT64_C(0xfffffffffffffff8), UINT64_C(0x8000000000000000)};
    for (unsigned k = 0; k < sizeof refused / sizeof *refused; ++k)
        for (int writing = 0; writing < 2; ++writing) {
            volatile uint64_t value = 0;
            faults = 0; fault_at = 0;
            const int got = sigsetjmp(back, 1);
            if (!got) {
                if (writing) poke((uint64_t *)refused[k], 0x1122334455667788ull);
                else value = peek((uint64_t *)refused[k]);
            }
            const uintptr_t seen = fault_at;
            printf("%2u %s signal=%d addr=%lx value=%lx\n", k, writing ? "write" : "read ", got,
                   (unsigned long)(seen >= (uintptr_t)area && seen < (uintptr_t)area + PAGES * PAGE
                                       ? seen - (uintptr_t)area : seen),
                   (unsigned long)value);
        }

    return 0;
}
