/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_DIRECT_SHA256_H
#define SKR_LINUX_DIRECT_SHA256_H

#include <stdint.h>
#include <string.h>

/* Freestanding Linux Direct SHA-256. The eight output words are numeric
 * values in digest order. Use be32 to read the corresponding digest bytes. */
typedef struct Sha256 {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t block[64];
    size_t used;
} Sha256;

static uint32_t rotr32(uint32_t value, unsigned count) {
    return value >> count | value << (32u - count);
}

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

static void sha256_block(Sha256 *state, const uint8_t block[64]) {
    static const uint32_t constants[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
        0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
        0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    uint32_t words[64];
    for (unsigned i = 0; i < 16; ++i) words[i] = be32(block + i * 4u);
    for (unsigned i = 16; i < 64; ++i) {
        const uint32_t a = rotr32(words[i - 15], 7) ^
                           rotr32(words[i - 15], 18) ^ (words[i - 15] >> 3);
        const uint32_t b = rotr32(words[i - 2], 17) ^
                           rotr32(words[i - 2], 19) ^ (words[i - 2] >> 10);
        words[i] = words[i - 16] + a + words[i - 7] + b;
    }
    uint32_t a = state->h[0], b = state->h[1], c = state->h[2], d = state->h[3];
    uint32_t e = state->h[4], f = state->h[5], g = state->h[6], h = state->h[7];
    for (unsigned i = 0; i < 64; ++i) {
        const uint32_t upper = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t first = h + upper + choose + constants[i] + words[i];
        const uint32_t lower = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t second = lower + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + first;
        d = c; c = b; b = a; a = first + second;
    }
    state->h[0] += a; state->h[1] += b; state->h[2] += c; state->h[3] += d;
    state->h[4] += e; state->h[5] += f; state->h[6] += g; state->h[7] += h;
}

static void sha256_init(Sha256 *state) {
    *state = (Sha256){.h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}};
}

static void sha256_update(Sha256 *state, const uint8_t *bytes, size_t size) {
    state->bytes += size;
    while (size) {
        size_t part = sizeof state->block - state->used;
        if (part > size) part = size;
        memcpy(state->block + state->used, bytes, part);
        state->used += part;
        bytes += part;
        size -= part;
        if (state->used == sizeof state->block) {
            sha256_block(state, state->block);
            state->used = 0;
        }
    }
}

static void sha256_finish(Sha256 *state, uint32_t output[8]) {
    const uint64_t bits = state->bytes * 8;
    state->block[state->used++] = 0x80;
    if (state->used > 56) {
        memset(state->block + state->used, 0, 64 - state->used);
        sha256_block(state, state->block);
        state->used = 0;
    }
    memset(state->block + state->used, 0, 56 - state->used);
    for (unsigned i = 0; i < 8; ++i)
        state->block[63 - i] = (uint8_t)(bits >> (8u * i));
    sha256_block(state, state->block);
    memcpy(output, state->h, 8 * sizeof output[0]);
}

static void sha256(const uint8_t *bytes, size_t size, uint32_t output[8]) {
    Sha256 state;
    sha256_init(&state);
    sha256_update(&state, bytes, size);
    sha256_finish(&state, output);
}

#endif
