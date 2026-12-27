/* SPDX-License-Identifier: GPL-3.0-or-later */
/* LOCK, XCHG, CMPXCHG, XADD and bit operations on memory, at every width and
 * alignment including a page boundary: result, registers and flags. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t pages[2 * 4096] __attribute__((aligned(4096)));
static uint64_t seed = 0x9e3779b97f4a7c15u, hash = 1469598103934665603u;

static uint64_t next(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}
static void mix(uint64_t value) { hash = (hash ^ value) * 1099511628211u; }

#define FLAGS 0x8d5u /* OF SF ZF AF PF CF */
#define CF 0x001u

/* body uses %[m] for the memory operand, a in rax and b in rdx. */
#define OP(type, mask, body)                                                     \
    do {                                                                         \
        for (unsigned n = 0; n < 2000; ++n) {                                    \
            const uint64_t r = next();                                           \
            const size_t at = n % 3 == 0 ? 4096 - sizeof(type) / 2                \
                              : n % 3 == 1 ? (r >> 8) % 64 * sizeof(type)         \
                                           : (r >> 8) % 500;                      \
            type *p = (type *)(void *)(pages + at);                              \
            uint64_t a = r & 1 ? next() : 0, b = next(), f, old = 0;             \
            memcpy(&old, p, sizeof(type));                                       \
            if (r & 2) a = old;                                                  \
            if (r & 4) b = old;                                                  \
            __asm__ volatile(body "\n\tpushfq\n\tpopq %[f]"                      \
                             : "+a"(a), "+d"(b), [f] "=r"(f), [m] "+m"(*p)        \
                             : : "cc", "memory");                                \
            uint64_t now = 0;                                                    \
            memcpy(&now, p, sizeof(type));                                       \
            mix(a); mix(b); mix(now); mix(f & (mask));                           \
        }                                                                        \
        printf("%-28s %016llx\n", body, (unsigned long long)hash);               \
    } while (0)

int main(void) {
    for (size_t i = 0; i < sizeof pages; ++i) pages[i] = (uint8_t)next();
    OP(uint8_t, FLAGS, "lock addb %%dl, %[m]");
    OP(uint16_t, FLAGS, "lock addw %%dx, %[m]");
    OP(uint32_t, FLAGS, "lock subl %%edx, %[m]");
    OP(uint64_t, FLAGS, "lock addq %%rdx, %[m]");
    OP(uint32_t, FLAGS, "lock addl $-7, %[m]");
    OP(uint64_t, FLAGS & ~0x10u, "lock andq %%rdx, %[m]");
    OP(uint32_t, FLAGS & ~0x10u, "lock orl %%edx, %[m]");
    OP(uint16_t, FLAGS & ~0x10u, "lock xorw %%dx, %[m]");
    OP(uint32_t, FLAGS, "lock incl %[m]");
    OP(uint64_t, FLAGS, "lock decq %[m]");
    OP(uint32_t, FLAGS, "lock negl %[m]");
    OP(uint32_t, FLAGS, "lock notl %[m]");
    OP(uint32_t, FLAGS, "stc; lock adcl %%edx, %[m]");
    OP(uint64_t, FLAGS, "stc; lock sbbq %%rdx, %[m]");
    OP(uint8_t, FLAGS, "lock xaddb %%al, %[m]");
    OP(uint16_t, FLAGS, "lock xaddw %%ax, %[m]");
    OP(uint32_t, FLAGS, "lock xaddl %%eax, %[m]");
    OP(uint64_t, FLAGS, "lock xaddq %%rax, %[m]");
    OP(uint64_t, FLAGS, "xaddq %%rax, %[m]");
    OP(uint8_t, FLAGS, "xchgb %%dh, %[m]");
    OP(uint16_t, FLAGS, "xchgw %%dx, %[m]");
    OP(uint32_t, FLAGS, "xchgl %%edx, %[m]");
    OP(uint64_t, FLAGS, "xchgq %%rdx, %[m]");
    OP(uint8_t, FLAGS, "lock cmpxchgb %%dl, %[m]");
    OP(uint16_t, FLAGS, "lock cmpxchgw %%dx, %[m]");
    OP(uint32_t, FLAGS, "lock cmpxchgl %%edx, %[m]");
    OP(uint64_t, FLAGS, "lock cmpxchgq %%rdx, %[m]");
    OP(uint64_t, FLAGS, "cmpxchgq %%rdx, %[m]");
    OP(uint32_t, CF, "lock btsl $5, %[m]");
    OP(uint64_t, CF, "lock btrq $63, %[m]");
    OP(uint16_t, CF, "lock btcw $9, %[m]");
    /* Two in one block, the second seeing the first. */
    OP(uint32_t, FLAGS, "lock xaddl %%eax, %[m]; lock cmpxchgl %%edx, %[m]");
    OP(uint64_t, FLAGS, "movq %[m], %%rax; lock cmpxchgq %%rdx, %[m]; xchgq %%rax, %[m]");
    printf("total %016llx\n", (unsigned long long)hash);
    return 0;
}
