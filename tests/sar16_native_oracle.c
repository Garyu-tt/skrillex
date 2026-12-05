/* #218: standalone native x86-64 oracle, not emulator or Switch acceptance.
 * Run on Linux x86-64: cc -std=c11 -O2 -Wall -Wextra -Werror -mno-red-zone -fsanitize=undefined
 * tests/sar16_native_oracle.c -o /tmp/sar16-oracle && /tmp/sar16-oracle
 * AF is undefined; only CF/PF/ZF/SF/OF and preserved DF are compared.
 * Rollback: remove this test-only file. No production code is affected.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if !defined(__x86_64__) || !defined(__GNUC__)
#error This oracle requires an x86-64 GNU-compatible compiler
#endif

static unsigned parity_even(uint8_t x) {
    unsigned ones = 0;
    for (unsigned b = 0; b < 8; ++b) ones += (x >> b) & 1u;
    return !(ones & 1u);
}

int main(void) {
    const uint64_t mask = UINT64_C(0xcc5); /* defined arithmetic flags + DF */
    for (unsigned df = 0; df < 2; ++df) {
        for (uint32_t input = 0; input <= UINT16_MAX; ++input) {
            /* Put the operand at offset 0x1c, as in the observed guest encoding. */
            uint16_t arena[32];
            for (unsigned i = 0; i < 32; ++i) arena[i] = (uint16_t)(0x5310u + i);
            arena[14] = (uint16_t)input;
            uint64_t flags;
            if (df) {
                __asm__ volatile("mov %[base], %%r12; std; sarw $1, 0x1c(%%r12); pushfq; popq %[flags]; cld"
                    : [flags] "=r" (flags), "+m" (arena)
                    : [base] "r" (arena) : "r12", "cc", "memory");
            } else {
                __asm__ volatile("mov %[base], %%r12; cld; sarw $1, 0x1c(%%r12); pushfq; popq %[flags]"
                    : [flags] "=r" (flags), "+m" (arena)
                    : [base] "r" (arena) : "r12", "cc", "memory");
            }
            const uint16_t expected = (uint16_t)((input >> 1) | (input & 0x8000u));
            const uint64_t expected_flags = (input & 1u) | (parity_even((uint8_t)expected) ? 4u : 0u)
                | (expected == 0 ? 0x40u : 0u) | (expected & 0x8000u ? 0x80u : 0u)
                | (df ? 0x400u : 0u);
            if (arena[14] != expected || (flags & mask) != expected_flags) {
                fprintf(stderr, "SAR16 mismatch input=%04x df=%u\n", (unsigned)input, df);
                return EXIT_FAILURE;
            }
            for (unsigned i = 0; i < 32; ++i) {
                if (i != 14 && arena[i] != (uint16_t)(0x5310u + i)) {
                    fprintf(stderr, "SAR16 modified neighbor %u input=%04x\n", i, (unsigned)input);
                    return EXIT_FAILURE;
                }
            }
        }
    }
    puts("SAR16 native x86-64 reference: 131072/131072 PASS");
    return EXIT_SUCCESS;
}
