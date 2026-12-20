/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native Linux x86-64 byte oracle. Requires the ordinary thread pointer at FS.base.
 * RAX is a modular offset to our private mapping. The real FS base never changes. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if !defined(__linux__) || !defined(__x86_64__) || defined(__ILP32__)
#error "Run on Linux x86-64 LP64"
#endif

/* The three stores are the encodings at Mesa libEGL_mesa +1e024, +1e028, +1e041.
 * The matching loads are additional controls. MOVDQU transports the test bytes. */
#define STORE(tail) __asm__ volatile ("movdqu (%1), %%xmm0\n\t" \
    ".byte 0x64,0x0f,0x11," tail :: "a"(rax), "r"(buf) : "xmm0", "memory")
#define LOAD(tail) __asm__ volatile ("pxor %%xmm0, %%xmm0\n\t" \
    ".byte 0x64,0x0f,0x10," tail "\n\tmovdqu %%xmm0, (%1)" \
    :: "a"(rax), "r"(buf) : "xmm0", "memory")

static __attribute__((noinline)) void store(uintptr_t rax, unsigned disp, const uint8_t *buf)
{
    switch (disp) {
    case 0:  STORE("0x00"); break;
    case 16: STORE("0x40,0x10"); break;
    case 32: STORE("0x40,0x20"); break;
    default: abort();
    }
}

static __attribute__((noinline)) void load(uintptr_t rax, unsigned disp, uint8_t *buf)
{
    switch (disp) {
    case 0:  LOAD("0x00"); break;
    case 16: LOAD("0x40,0x10"); break;
    case 32: LOAD("0x40,0x20"); break;
    default: abort();
    }
}

static const uint8_t inputs[][16] = {
    {0}, /* Mesa zeros XMM0 before the stores. */
    {0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
    {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
    {1,0,0x80,0x7f,0,0,0,0x80,0xff,0xff,0x7f,0xff,0xde,0xad,0xbe,0xef}
};

int main(void)
{
    const long page = sysconf(_SC_PAGESIZE);
    if (page < 4096 || page % 16) return 2;
    const size_t p = (size_t)page, n = 2*p;
    uint8_t *map = mmap(NULL, 4*p, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED || mprotect(map+p, n, PROT_READ | PROT_WRITE)) return 2;
    uint8_t *mem = map+p, *expected = malloc(n);
    if (!expected) return 2;
    const uintptr_t tp = (uintptr_t)__builtin_thread_pointer();
    unsigned cases = 0, split = 0;
    for (unsigned d = 0; d <= 32; d += 16) {
        for (size_t k = 0; k < sizeof inputs / sizeof *inputs; ++k) {
            for (unsigned j = 0; j < 34; ++j) {
                /* All 16 residues inside a page, then all splits 1+15 through 15+1.
                 * Include a range ending at the page boundary and both guard edges. */
                size_t off = j < 16 ? p+64+j : j < 32 ? p-16+(j-16) : j == 32 ? 0 : n-16;
                uintptr_t rax = (uintptr_t)(mem+off) - tp - d;
                uint8_t got[48], want[48];
                for (size_t i = 0; i < n; ++i) expected[i] = (uint8_t)(i*37 + j + 91);
                memcpy(mem, expected, n);
                for (unsigned i = 0; i < 16; ++i) mem[off+i] = inputs[k][i] ^ 0xff;
                memcpy(expected+off, inputs[k], 16);
                store(rax, d, inputs[k]);
                if (memcmp(mem, expected, n)) {
                    fprintf(stderr, "store mismatch disp=%u pattern=%zu site=%u\n", d, k, j);
                    return 1;
                }
                /* Reload independent bytes. Check all surrounding bytes in both buffers. */
                memset(got, 0xa5, sizeof got);
                memset(want, 0xa5, sizeof want);
                for (unsigned i = 0; i < 16; ++i)
                    mem[off+i] = expected[off+i] = want[16+i] = inputs[k][i] ^ 0xff;
                load(rax, d, got+16);
                if (memcmp(got, want, sizeof got) || memcmp(mem, expected, n)) {
                    fprintf(stderr, "load mismatch disp=%u pattern=%zu site=%u\n", d, k, j);
                    return 1;
                }
                ++cases;
                split += off < p && off+16 > p;
            }
        }
    }
    free(expected);
    if (munmap(map, 4*p) || cases != 408 || split != 180) return 2;
    printf("FS MOVUPS AMD64 PASS stores=%u loads=%u split_each=%u page=%ld\n",
           cases, cases, split, page);
    return 0;
}
