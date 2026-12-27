/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Cost of single x86-64 instruction forms: nanoseconds per loop iteration. */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

enum { N = 1000000 };
static uint64_t cell, other = 7;

static uint64_t now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

#define LOOP(name, body)                                                          \
    do {                                                                          \
        uint64_t a = 1, d = 0;                                                    \
        const uint64_t start = now();                                             \
        for (uint64_t i = 1; i <= N; ++i)                                         \
            __asm__ volatile(body : "+a"(a), "+d"(d), [m] "+m"(cell)              \
                             : [i] "r"(i), [o] "m"(other) : "rcx", "cc");         \
        const uint64_t ns = now() - start;                                        \
        printf("%-12s %7.2f ns  %llx\n", name, (double)ns / N,                    \
               (unsigned long long)(a ^ d ^ cell));                               \
    } while (0)

/* A system call: nanoseconds, and whether every one succeeded. */
static void calls(const char *name, long number, long a0, const void *a1, long a2) {
    const uint64_t start = now();
    int good = 1;
    for (int i = 0; i < N; ++i) {
        long rax = number;
        __asm__ volatile("syscall" : "+a"(rax) : "D"(a0), "S"(a1), "d"(a2) : "rcx", "r11", "memory");
        good &= rax >= 0;
    }
    printf("%-12s %7.2f ns  %d\n", name, (double)(now() - start) / N, good);
}

int main(void) {
    LOOP("register", "add %[i], %%rax");
    LOOP("load", "add %[m], %%rax");
    LOOP("store", "mov %[i], %[m]");
    LOOP("add-to-mem", "addq %[i], %[m]");
    LOOP("lock-add", "lock addq %[i], %[m]");
    LOOP("lock-cmpxchg", "mov %[m], %%rax; lea 1(%%rax), %%rcx; lock cmpxchgq %%rcx, %[m]");
    LOOP("xchg", "mov %[i], %%rax; xchgq %%rax, %[m]");
    LOOP("lock-xadd", "mov %[i], %%rax; lock xaddq %%rax, %[m]");
    LOOP("mul", "mov %[i], %%rax; mulq %[o]");
    LOOP("div", "mov %[i], %%rax; xor %%edx, %%edx; divq %[o]");
    LOOP("idiv32", "mov %k[i], %%eax; cltd; idivl %[o]");
    LOOP("call-ret", "call 1f; jmp 2f; 1: ret; 2:");
    LOOP("call-ind", "lea 1f(%%rip), %%rcx; call *%%rcx; jmp 2f; 1: ret; 2:");
    calls("getpid", 39, 0, 0, 0);
    calls("write-null", 1, open("/dev/null", O_WRONLY), &cell, 4);
    return 0;
}
