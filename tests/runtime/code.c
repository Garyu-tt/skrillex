/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Code that changes under a translator: patched instructions, a changed
 * instruction after a translated block, register calls and jumps, and a page
 * that stops being executable. Differential: see run.sh. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

typedef unsigned (*Fn)(void);

static unsigned call_many(Fn f, int times) {
    unsigned sum = 0;
    for (int i = 0; i < times; ++i) sum = sum * 31 + f();
    return sum;
}

/* A register call that ends a longer block. */
static __attribute__((noinline)) void through(uintptr_t target) {
    __asm__ volatile("sub $128,%%rsp; call *%%rax; add $128,%%rsp" :: "a"(target)
                     : "memory", "cc", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11");
}
static void nothing(void) {}

/* mov $value,%eax; ret */
static void put_return(uint8_t *at, unsigned value) {
    const uint8_t code[] = {0xb8, (uint8_t)value, 0, 0, 0, 0xc3};
    memcpy(at, code, sizeof code);
}

/* A loop whose call is in the program text, so that it can be linked straight
 * to a target that is not writable. write is where the target's immediate can
 * be changed, if anywhere, without leaving the loop for the kernel. */
static __attribute__((noinline)) unsigned loop(Fn f, volatile uint8_t *write) {
    unsigned sum = 0;
    for (int i = 0; i < 400; ++i) {
        if (write && i >= 200) *write = (uint8_t)(i & 63);
        sum = sum * 31 + f();
    }
    return sum;
}

/* Code that is executable but not writable, changed every way it can be. */
static int linked_code(void) {
    uint8_t *q = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (q == MAP_FAILED) return 1;
    put_return(q, 7);
    if (mprotect(q, 4096, PROT_READ | PROT_EXEC)) return 1;
    printf("linked %08x\n", loop((Fn)(uintptr_t)q, NULL));
    if (mprotect(q, 4096, PROT_READ | PROT_WRITE)) return 1;
    q[1] = 11;
    if (mprotect(q, 4096, PROT_READ | PROT_EXEC)) return 1;
    printf("linked, reprotected %08x\n", loop((Fn)(uintptr_t)q, NULL));
    if (mmap(q, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) !=
        (void *)q) return 1;
    put_return(q, 13);
    if (mprotect(q, 4096, PROT_READ | PROT_EXEC)) return 1;
    printf("linked, replaced %08x\n", loop((Fn)(uintptr_t)q, NULL));

    /* Writable and executable at once: changed by a plain store in the loop. */
    if (mprotect(q, 4096, PROT_READ | PROT_WRITE | PROT_EXEC)) return 1;
    printf("written in place %08x\n", loop((Fn)(uintptr_t)q, q + 1));

    /* The same page twice: writable here, executable there. */
    char name[] = "/tmp/skrillex-code-XXXXXX";
    const int fd = mkstemp(name);
    if (fd < 0) return 1;
    unlink(name);
    if (ftruncate(fd, 4096)) return 1;
    uint8_t *w = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    uint8_t *x = mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
    if (w == MAP_FAILED || x == MAP_FAILED) return 1;
    put_return(w, 17);
    printf("written through another mapping %08x\n", loop((Fn)(uintptr_t)x, w + 1));
    /* A shared page stays shared however its protection changes. */
    if (mprotect(x, 4096, PROT_READ) || mprotect(x, 4096, PROT_READ | PROT_EXEC)) return 1;
    printf("and after reprotection %08x\n", loop((Fn)(uintptr_t)x, w + 1));
    close(fd);
    return 0;
}

static unsigned one(void) { return 1; }
static unsigned two(void) { return 2; }

int main(void) {
    uint8_t *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 1;
    /* mov $7,%eax; pxor %xmm0,%xmm0; ret */
    static const uint8_t first[] = {0xb8, 7, 0, 0, 0, 0x66, 0x0f, 0xef, 0xc0, 0xc3};
    memcpy(p, first, sizeof first);
    Fn f = (Fn)(uintptr_t)p;
    printf("as written %08x\n", call_many(f, 200));
    p[1] = 9; /* inside the block */
    printf("patched block %08x\n", call_many(f, 200));
    static const uint8_t add[] = {0x83, 0xc0, 0x01, 0x90}; /* add $1,%eax; nop */
    memcpy(p + 5, add, sizeof add); /* the instruction the block stopped before */
    printf("patched tail %08x\n", call_many(f, 200));
    static const uint8_t back[] = {0x66, 0x0f, 0xef, 0xc0};
    memcpy(p + 5, back, sizeof back);
    printf("restored %08x\n", call_many(f, 200));

    /* A block that patches its own next instruction: mov $3 -> byte of the
     * following mov's immediate. lea self(%rip) is avoided: rdi is the page. */
    static const uint8_t self[] = {0xc6, 0x47, 0x04, 0x05,       /* movb $5,4(%rdi) */
                                   0xb8, 0x01, 0, 0, 0, 0xc3}; /* mov $1,%eax; ret */
    memcpy(p + 256, self, sizeof self);
    unsigned (*g)(uint8_t *) = (unsigned (*)(uint8_t *))(uintptr_t)(p + 256);
    unsigned total = 0;
    for (int i = 0; i < 100; ++i) { p[256 + 5] = 1; total += g(p + 256); }
    printf("self-patching %u\n", total);

    /* The same through a 16-byte store: eight bytes written over the block's
     * own last mov and ret, from eight bytes before the changed one. */
    static const uint8_t wide[] = {0xf3, 0x0f, 0x6f, 0x06,       /* movdqu (%rsi),%xmm0 */
                                   0xf3, 0x0f, 0x7f, 0x47, 0x08, /* movdqu %xmm0,8(%rdi) */
                                   0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
                                   0xb8, 0x01, 0, 0, 0, 0xc3};   /* mov $1,%eax; ret */
    memcpy(p + 512, wide, sizeof wide);
    unsigned (*h)(uint8_t *, const uint8_t *) =
        (unsigned (*)(uint8_t *, const uint8_t *))(uintptr_t)(p + 512);
    uint8_t patch[16];
    memcpy(patch, p + 512 + 8, sizeof patch);
    total = 0;
    for (int i = 0; i < 100; ++i) {
        p[512 + 17] = 1;
        patch[9] = (uint8_t)(i | 2); /* the immediate, at offset 17 */
        total += h(p + 512, patch);
    }
    printf("self-patching wide %u\n", total);

    /* Register calls and jumps, with and without REX. */
    Fn table[2] = {one, two};
    uint64_t mixed = 0;
    for (int i = 0; i < 300; ++i) {
        uint64_t a, b, c;
        register Fn r12 __asm__("r12") = table[i & 1];
        register Fn r9 __asm__("r9") = table[(i >> 1) & 1];
        __asm__ volatile("sub $128,%%rsp; call *%1; add $128,%%rsp" : "=a"(a) : "r"(table[i % 2])
                         : "memory", "cc", "rcx", "rdx", "rsi", "rdi", "r8", "r10", "r11");
        __asm__ volatile("sub $128,%%rsp; call *%%r12; add $128,%%rsp" : "=a"(b) : "r"(r12)
                         : "memory", "cc", "rcx", "rdx", "rsi", "rdi", "r8", "r10", "r11");
        __asm__ volatile("lea 1f(%%rip),%%rdx; jmp *%%rdx; ud2; 1: sub $128,%%rsp;"
                         "call *%%r9; add $128,%%rsp" : "=a"(c) : "r"(r9)
                         : "memory", "cc", "rcx", "rdx", "rsi", "rdi", "r8", "r10", "r11");
        mixed = mixed * 31 + a + 3 * b + 5 * c;
    }
    printf("register transfers %016llx\n", (unsigned long long)mixed);

    if (linked_code()) return 1;

    /* A non-canonical target faults, translated or not. */
    fflush(stdout);
    const pid_t wild = fork();
    if (wild < 0) return 1;
    if (!wild) {
        for (int i = 0; i < 200; ++i) through((uintptr_t)nothing);
        through(UINT64_C(0x0000800000000000));
        _exit(0);
    }
    int ended = 0;
    if (waitpid(wild, &ended, 0) != wild) return 1;
    printf("non-canonical call: %s\n",
           WIFEXITED(ended) && !WEXITSTATUS(ended) ? "ran" : "stopped");

    /* A page that is no longer executable must stop, however hot it was. */
    printf("before protect %08x\n", call_many(f, 200));
    fflush(stdout);
    const pid_t child = fork();
    if (child < 0) return 1;
    if (!child) {
        if (mprotect(p, 4096, PROT_READ)) _exit(2);
        call_many(f, 1);
        _exit(0);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child) return 1;
    printf("call into non-executable page: %s\n",
           WIFEXITED(status) && !WEXITSTATUS(status) ? "ran" : "stopped");
    return 0;
}
