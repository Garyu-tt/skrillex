/* Shifts by a constant at every width, with the flags each count defines.
 * The loop runs hot, so the translated immediate forms are what is checked. */
#include <stdint.h>
#include <stdio.h>

static uint64_t hash = 1469598103934665603ull;
static void mix(uint64_t value) { hash = (hash ^ value) * 1099511628211ull; }

static uint64_t defined_flags(unsigned width, unsigned count, int arithmetic) {
    const unsigned n = count & (width == 64 ? 63u : 31u);
    uint64_t mask = 0x8d5;
    if (!n) return mask;           /* every flag is left alone */
    mask &= ~(uint64_t)0x10;       /* AF */
    if (n != 1) mask &= ~(uint64_t)0x800;
    if (n >= width && !arithmetic) mask &= ~(uint64_t)0x1;
    return mask;
}

#define SHIFT(op, suffix, size, width, count) do {                              \
    uint64_t result = v, flags;                                                 \
    __asm__ volatile("cmpq %3, %2; " #op #suffix " $" #count ", %" #size "0; "  \
                     "pushfq; popq %1"                                          \
                     : "+q"(result), "=r"(flags) : "r"(v), "r"(w) : "cc");      \
    mix(result);                                                                \
    mix(flags & defined_flags(width, count, #op[1] == 'a'));                    \
} while (0)
#define EVERY(suffix, size, width, count)   \
    SHIFT(shl, suffix, size, width, count); \
    SHIFT(shr, suffix, size, width, count); \
    SHIFT(sar, suffix, size, width, count)
#define COMMON(suffix, size, width)                                      \
    EVERY(suffix, size, width, 0); EVERY(suffix, size, width, 1);        \
    EVERY(suffix, size, width, 2); EVERY(suffix, size, width, 3);        \
    EVERY(suffix, size, width, 7); EVERY(suffix, size, width, 31);       \
    EVERY(suffix, size, width, 32); EVERY(suffix, size, width, 63)

__attribute__((noinline)) static void all(uint64_t v, uint64_t w) {
    COMMON(b, b, 8);
    EVERY(b, b, 8, 8);
    COMMON(w, w, 16);
    EVERY(w, w, 16, 15);
    EVERY(w, w, 16, 16);
    COMMON(l, k, 32);
    COMMON(q, q, 64);
}

int main(void) {
    static const uint64_t in[] = {0, 1, 0x7f, 0x80, 0x8000, 0x80000000,
        0x8000000000000000ull, ~0ull, 0x0123456789abcdefull, 0xfedcba9876543210ull,
        0x55aa55aa55aa55aaull};
    const unsigned n = sizeof in / sizeof *in;
    for (unsigned round = 0; round < 200; ++round)
        for (unsigned i = 0; i < n; ++i) {
            const uint64_t v = in[i] + (round > 3 ? round * 0x9e3779b97f4a7c15ull : 0);
            all(v, in[(i + round) % n]);
        }
    printf("shifts %016llx\n", (unsigned long long)hash);
    return 0;
}
