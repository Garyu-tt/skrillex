/* SPDX-License-Identifier: GPL-3.0-or-later */
/* F2XM1, FYL2X, FYL2XP1 and FPATAN are not correctly rounded on hardware.
 * The guest result must stay within one ext80 ulp of the measured native
 * result, with C1 excluded; NaNs, infinities, zeros, stack faults, exception
 * flags, TOP and tags must match exactly. FFREEP is compared exactly. */
static const ArithmeticForm transcendental_forms[] = {
#define X87_CASE(p,m,w,c) {p,m,w,c},
#include "x64_x87_transcendental_opcodes.h"
#undef X87_CASE
};

static uint64_t transcendental_seed = UINT64_C(0x9e3779b97f4a7c15);
static uint64_t transcendental_next(void) {
    transcendental_seed ^= transcendental_seed << 13;
    transcendental_seed ^= transcendental_seed >> 7;
    transcendental_seed ^= transcendental_seed << 17;
    return transcendental_seed;
}

/* A finite value in the documented domain of the operand. */
static Test80 transcendental_value(unsigned op, unsigned which) {
    const uint64_t fraction = transcendental_next() | UINT64_C(0x8000000000000000);
    const unsigned sign = (unsigned)(transcendental_next() & 1u) << 15;
    const unsigned spread = (unsigned)(transcendental_next() % 96u);
    if (op == 0 || (op == 2 && which == 0)) /* |x| < 1 or |x| < 1 - sqrt(2)/2 */
        return (Test80){fraction, (uint16_t)(sign | (0x3ffdu - spread))};
    if (op == 1 && which == 0) return (Test80){fraction, (uint16_t)(0x3fcfu + spread)};
    return (Test80){fraction, (uint16_t)(sign | (0x3fcfu + spread))};
}

static void transcendental_corpus(SkrX64RunMode mode, char output[65]) {
    static const uint16_t words[] = {0x037f,0x077f,0x0b7f,0x0f7f,0x007f,0x027f,0x037e,0x037d,0x037b,0x0377,0x036f,0x035f};
    Sha256 hash; sha256_init(&hash);
    transcendental_seed = UINT64_C(0x9e3779b97f4a7c15); /* Same corpus in every mode. */
    tolerate_one_ulp = 1;
    for (unsigned op = 0; op < 4; ++op) {
        for (unsigned a = 0; a < sizeof edges / sizeof edges[0]; ++a)
        for (unsigned b = 0; b < sizeof edges / sizeof edges[0]; ++b)
            register_sample(&hash, transcendental_forms + op, edges[a], edges[b],
                            words[(a + b) % 4u], (a + b) & 7u, 0, 0x4d7, mode);
        for (unsigned i = 0; i < 2048; ++i) {
            const Test80 a = transcendental_value(op, 0), b = transcendental_value(op, 1);
            register_sample(&hash, transcendental_forms + op, a, b, words[i % 6u], i & 7u, 0, 0x4d7, mode);
        }
        for (unsigned i = 0; i < 64; ++i)
            register_sample(&hash, transcendental_forms + op, transcendental_value(op, 0), edges[i % 24u],
                            words[6u + i % 6u], i & 7u, 0, 0x4d7, mode);
        for (unsigned empty = 0; empty < 8; ++empty)
        for (unsigned masked = 0; masked < 2; ++masked)
            register_sample(&hash, transcendental_forms + op, edges[2], edges[5], 0x37eu | masked,
                            empty, empty, 0x4d7, mode);
    }
    tolerate_one_ulp = 0;
    for (unsigned op = 4; op < sizeof transcendental_forms / sizeof transcendental_forms[0]; ++op)
    for (unsigned top = 0; top < 8; ++top)
    for (unsigned empty = 0; empty < 8; ++empty)
        register_sample(&hash, transcendental_forms + op, edges[(op + top) % 24], edges[5],
                        0x37f, top, empty, 0x4d7, mode);
    uint32_t digest[8]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) sprintf(output + 8 * i, "%08x", digest[i]);
    output[64] = 0;
}
