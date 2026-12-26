// SPDX-License-Identifier: GPL-3.0-or-later
/* XMM moves and bitwise operations in loops hot enough to be translated: every
 * load and store width, register forms, the upper bits each form leaves or
 * clears, page crossings and thread-local operands. The output must be the
 * processor's. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static __thread uint8_t local[64] __attribute__((aligned(16), used));

static uint64_t digest = 1469598103934665603ull;
static void mix(const void *data, size_t size) {
    const uint8_t *p = data;
    for (size_t i = 0; i < size; ++i) digest = (digest ^ p[i]) * 1099511628211ull;
}

#define KEEP "movdqa %%xmm0,(%[o])\n movdqa %%xmm1,16(%[o])\n movdqa %%xmm9,32(%[o])\n"
/* Fill the registers so that bits a form must keep or clear show up. */
#define FILL "movdqu 48(%[s]),%%xmm0\n movdqu 64(%[s]),%%xmm1\n movdqu 80(%[s]),%%xmm9\n"

#define CASE(name, body)                                                          \
    static void name(const uint8_t *s, uint8_t *d, uint8_t *o, uint64_t *r) {     \
        uint64_t a = *r;                                                          \
        __asm__ volatile(FILL body KEEP : [a] "+r"(a)                             \
                         : [s] "r"(s), [d] "r"(d), [o] "r"(o)                     \
                         : "xmm0", "xmm1", "xmm9", "memory", "cc");               \
        *r = a;                                                                   \
    }

CASE(full, "movups 1(%[s]),%%xmm0\n movaps 16(%[s]),%%xmm1\n movdqu 3(%[s]),%%xmm9\n"
           "movups %%xmm0,5(%[d])\n movaps %%xmm1,32(%[d])\n movdqu %%xmm9,49(%[d])\n"
           "movdqa 32(%[s]),%%xmm0\n movdqa %%xmm0,64(%[d])\n")
CASE(narrow_loads, "movss 4(%[s]),%%xmm0\n movsd 8(%[s]),%%xmm1\n movd 12(%[s]),%%xmm9\n"
                   "movq 17(%[s]),%%xmm9\n")
CASE(narrow_stores, "movss %%xmm0,1(%[d])\n movsd %%xmm1,9(%[d])\n movd %%xmm9,21(%[d])\n"
                    "movq %%xmm9,33(%[d])\n movlps %%xmm0,41(%[d])\n movhps %%xmm1,57(%[d])\n")
CASE(registers, "movaps %%xmm1,%%xmm0\n movss %%xmm9,%%xmm0\n movsd %%xmm0,%%xmm1\n"
                "movq %%xmm9,%%xmm9\n movdqa %%xmm0,%%xmm9\n")
CASE(logic, "pxor %%xmm1,%%xmm0\n por %%xmm9,%%xmm1\n pand %%xmm0,%%xmm9\n"
            "punpcklqdq %%xmm1,%%xmm0\n pxor %%xmm9,%%xmm9\n")
CASE(to_general, "movd %%xmm0,%k[a]\n mov %[a],(%[d])\n movq %%xmm1,%[a]\n"
                 "movd %%xmm9,%%r11d\n add %%r11,%[a]\n")
CASE(from_general, "movd %k[a],%%xmm0\n movq %[a],%%xmm1\n mov $-7,%%r11\n movd %%r11d,%%xmm9\n"
                   "add $0x1234567,%[a]\n")

static __attribute__((noinline)) void aligned_load(const uint8_t *p) {
    __asm__ volatile("movaps (%[p]),%%xmm0" :: [p] "r"(p) : "xmm0", "memory");
}

static __attribute__((noinline)) void aligned_store(uint8_t *p) {
    __asm__ volatile("movaps %%xmm0,(%[p])" :: [p] "r"(p) : "memory");
}

static void thread_local_moves(const uint8_t *s, uint8_t *d) {
    __asm__ volatile("movdqu 7(%[s]),%%xmm0\n movups %%xmm0,%%fs:local@tpoff+1\n"
                     "movdqu %%fs:local@tpoff+1,%%xmm9\n movdqu %%xmm9,(%[d])\n"
                     :: [s] "r"(s), [d] "r"(d) : "xmm0", "xmm9", "memory");
}

int main(void) {
    /* Two pages each, so accesses near the middle cross a page. */
    uint8_t *s = mmap(NULL, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t *d = mmap(NULL, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t out[48] __attribute__((aligned(16)));
    if (s == MAP_FAILED || d == MAP_FAILED) return 1;
    for (int i = 0; i < 3 * 4096; ++i) s[i] = (uint8_t)(i * 167 + 41);
    uint64_t r = 0x0123456789abcdefull;
    void (*const cases[])(const uint8_t *, uint8_t *, uint8_t *, uint64_t *) = {
        full, narrow_loads, narrow_stores, registers, logic, to_general, from_general};
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
        for (int pass = 0; pass < 300; ++pass) {
            /* Aligned positions; most straddle no page, some end on one. */
            const size_t at = (size_t)(pass % 9) * 16 + (pass % 3 ? 4096 - 64 : 512);
            memset(out, 0, sizeof out);
            cases[c](s + at, d + at, out, &r);
            mix(out, sizeof out);
            mix(d + at, 96);
        }
        mix(&r, sizeof r);
        printf("case %u %016llx\n", c, (unsigned long long)digest);
    }
    for (int pass = 0; pass < 300; ++pass) {
        thread_local_moves(s + pass * 13, d + pass * 16);
        mix(d + pass * 16, 16);
    }
    printf("thread local %016llx\n", (unsigned long long)digest);
    /* Untouched pages: the first access of each translated load or store faults
     * in the page on a path out of the block. */
    uint8_t *far = mmap(NULL, 64 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (far == MAP_FAILED) return 1;
    for (int pass = 0; pass < 63; ++pass) {
        full(s + 512, far + pass * 4096 + 4096 - 48, out, &r);
        mix(far + pass * 4096 + 4096 - 48, 96);
    }
    printf("fresh pages %016llx\n", (unsigned long long)digest);
    /* MOVAPS with an unaligned address faults, translated or not. */
    for (int store = 0; store < 2; ++store) {
        fflush(stdout);
        const pid_t child = fork();
        if (child < 0) return 1;
        if (!child) {
            for (int i = 0; i < 200; ++i) store ? aligned_store(d) : aligned_load(s);
            store ? aligned_store(d + 8) : aligned_load(s + 8);
            _exit(0);
        }
        int status = 0;
        if (waitpid(child, &status, 0) != child) return 1;
        printf("unaligned movaps %s: %s\n", store ? "store" : "load",
               WIFEXITED(status) && !WEXITSTATUS(status) ? "ran" : "stopped");
    }
    return 0;
}
