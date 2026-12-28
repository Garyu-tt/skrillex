// SPDX-License-Identifier: GPL-3.0-or-later
// Runs of loads and of stores off one register, which the translator checks
// together: across a page boundary, into a page that faults part of the way
// through, at offsets out of order, and over code about to be executed.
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

/* Five pushes and five pops with rsp set to `top`. */
static void __attribute__((noinline)) push_pop(uint8_t *top, const uint64_t in[5], uint64_t out[5]) {
    __asm__ volatile(
        "mov %%rsp,%%r15\n\t"
        "mov %[top],%%rsp\n\t"
        "pushq 0(%[in])\n\t pushq 8(%[in])\n\t pushq 16(%[in])\n\t"
        "pushq 24(%[in])\n\t pushq 32(%[in])\n\t"
        "popq 0(%[out])\n\t popq 8(%[out])\n\t popq 16(%[out])\n\t"
        "popq 24(%[out])\n\t popq 32(%[out])\n\t"
        "mov %%r15,%%rsp\n\t"
        :
        : [top] "r"(top), [in] "r"(in), [out] "r"(out)
        : "r15", "memory");
}

static void __attribute__((noinline)) store_run(uint8_t *at, uint64_t v) {
    __asm__ volatile(
        "movq %1,16(%0)\n\t movq %1,-24(%0)\n\t movb %b1,40(%0)\n\t"
        "movl %k1,-4(%0)\n\t movw %w1,0(%0)\n\t movq %1,120(%0)\n\t"
        "movq %1,-128(%0)\n\t"
        :
        : "r"(at), "r"(v)
        : "memory");
}

static uint64_t __attribute__((noinline)) load_run(const uint8_t *at) {
    uint64_t a, b, c, d;
    __asm__ volatile(
        "movq 16(%4),%0\n\t movq -24(%4),%1\n\t movzbl 40(%4),%k2\n\t"
        "movslq -4(%4),%3\n\t add -128(%4),%0\n\t xor 120(%4),%1\n\t"
        : "=&r"(a), "=&r"(b), "=&r"(c), "=&r"(d)
        : "r"(at)
        : "memory");
    return a + 3 * b + 5 * c + 7 * d;
}

static sigjmp_buf back;
static volatile uintptr_t fault_at, fault_sp;
static void on_fault(int s, siginfo_t *i, void *context) {
    ucontext_t *u = context;
    (void)s;
    fault_at = (uintptr_t)i->si_addr;
    fault_sp = (uintptr_t)u->uc_mcontext.gregs[REG_RSP];
    siglongjmp(back, 1);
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

    uint8_t *m = mmap(NULL, 4 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return 1;

    /* Every alignment of the runs against the boundary between two pages. */
    for (int off = -144; off <= 144; off += 4) {
        uint64_t in[5], out[5] = {0};
        for (int k = 0; k < 5; ++k) in[k] = (uint64_t)(off + 200) * 0x0101010101ull + k;
        for (int pass = 0; pass < 3; ++pass) {
            push_pop(m + PAGE + off, in, out);
            store_run(m + PAGE + off, in[pass]);
            mix(load_run(m + PAGE + off));
        }
        for (int k = 0; k < 5; ++k) mix(out[k]);
    }
    for (size_t k = 0; k < 2 * PAGE; ++k) mix(m[k]);
    printf("boundary %016llx\n", (unsigned long long)digest);

    /* The page below the boundary faults: what was done before the fault stays,
     * and the fault reports the access that made it. */
    mprotect(m, PAGE, PROT_NONE);
    for (int off = 0; off <= 48; off += 8) {
        uint64_t in[5] = {11, 22, 33, 44, 55}, out[5] = {0};
        memset(m + PAGE, 0, 256);
        fault_at = fault_sp = 0;
        if (!sigsetjmp(back, 1)) push_pop(m + PAGE + off, in, out);
        for (int k = 0; k < 6; ++k) mix(*(uint64_t *)(m + PAGE + 8 * k));
        printf("push %2d fault %+ld rsp %+ld\n", off,
               fault_at ? (long)(fault_at - (uintptr_t)(m + PAGE)) : 0L,
               fault_sp ? (long)(fault_sp - (uintptr_t)(m + PAGE)) : 0L);
    }
    for (int off = 0; off <= 136; off += 8) {
        fault_at = 0;
        memset(m + PAGE, 0, 256);
        if (!sigsetjmp(back, 1)) store_run(m + PAGE + off, 0x1122334455667788ull);
        for (int k = 0; k < 40; ++k) mix(*(uint64_t *)(m + PAGE + 8 * k));
        const long store = fault_at ? (long)(fault_at - (uintptr_t)(m + PAGE)) : 0;
        fault_at = 0;
        if (!sigsetjmp(back, 1)) mix(load_run(m + PAGE + off));
        const long load = fault_at ? (long)(fault_at - (uintptr_t)(m + PAGE)) : 0;
        printf("run %3d store fault %+ld load fault %+ld\n", off, store, load);
    }
    /* The page above the boundary does not admit writes, then not reads either:
     * the lowest address of a run is good and a later one is not. */
    mprotect(m, PAGE, PROT_READ | PROT_WRITE);
    for (int deny = PROT_READ;; deny = PROT_NONE) {
        mprotect(m + 2 * PAGE, PAGE, deny);
        for (int off = -144; off <= 144; off += 8) {
            uint8_t *at = m + 2 * PAGE + off;
            memset(m + 2 * PAGE - 512, 0, 512);
            fault_at = 0;
            if (!sigsetjmp(back, 1)) store_run(at, 0x8877665544332211ull + (uint64_t)off);
            const long store = fault_at ? (long)(fault_at - (uintptr_t)(m + 2 * PAGE)) : -1;
            for (int k = 1; k <= 64; ++k) mix(*(uint64_t *)(m + 2 * PAGE - 8 * k));
            fault_at = 0;
            if (!sigsetjmp(back, 1)) mix(load_run(at));
            const long load = fault_at ? (long)(fault_at - (uintptr_t)(m + 2 * PAGE)) : -1;
            printf("above %d %4d store %ld load %ld\n", deny, off, store, load);
        }
        if (deny == PROT_NONE) break;
    }
    printf("faults %016llx\n", (unsigned long long)digest);

    /* A run of stores whose second one rewrites the instruction after it. */
    uint8_t *code = mmap(NULL, PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    static const uint8_t patch[] = {
        0x48, 0x8d, 0x05, 0x00, 0x00, 0x00, 0x00, /* lea rax,[rip+0] : rax = code+7 */
        0x48, 0x89, 0xb8, 0x4c, 0xff, 0xff, 0xff, /* mov [rax-180],rdi (data below) */
        0x48, 0x89, 0x78, 0x9c,                   /* mov [rax-100],rdi (data below) */
        0x89, 0x70, 0x0f,                         /* mov [rax+15],esi: the immediate */
        0xb8, 0x01, 0x00, 0x00, 0x00,             /* mov eax,imm32 at code+21 */
        0xc3,                                     /* ret */
    };
    memcpy(code + 512, patch, sizeof patch);
    uint32_t (*run)(uint64_t, uint32_t) = (uint32_t(*)(uint64_t, uint32_t))(code + 512);
    for (uint32_t k = 0; k < 200; ++k) mix(run(k, 1000 + k % 3 * k));
    for (int k = 0; k < 512 + 32; k += 8) mix(*(uint64_t *)(code + k));
    printf("patched %016llx\n", (unsigned long long)digest);
    return 0;
}
