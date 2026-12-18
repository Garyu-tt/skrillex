/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_softfloat.h"
#include <assert.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/linux_direct_sha256.h"

/* Fixed edge corpus includes both signs, zeros, infinities, exact/inexact tiny
 * results, maximum finite values and both quiet/signalling NaN precedences. */
static const uint32_t edges32[] = {
    0, 0x80000000, 0x3f800000, 0xbf800000, 0x40000000, 0xc0000000,
    0x3f000000, 0xbf000000, 0x7f800000, 0xff800000, 0x7f7fffff, 0xff7fffff,
    1, 0x80000001, 0x007fffff, 0x807fffff, 0x00800000, 0x80800000,
    0x3f800001, 0x3f7fffff, 0x33800000, 0xb3800000,
    0x7fc12345, 0xffc23456, 0x7f812345, 0xff823456, 0x00400000, 0x00800001
};
static const uint64_t edges64[] = {
    0, UINT64_C(0x8000000000000000), UINT64_C(0x3ff0000000000000),
    UINT64_C(0xbff0000000000000), UINT64_C(0x4000000000000000),
    UINT64_C(0xc000000000000000), UINT64_C(0x3fe0000000000000),
    UINT64_C(0xbfe0000000000000), UINT64_C(0x7ff0000000000000),
    UINT64_C(0xfff0000000000000), UINT64_C(0x7fefffffffffffff),
    UINT64_C(0xffefffffffffffff), 1, UINT64_C(0x8000000000000001),
    UINT64_C(0x000fffffffffffff), UINT64_C(0x800fffffffffffff),
    UINT64_C(0x0010000000000000), UINT64_C(0x8010000000000000),
    UINT64_C(0x3ff0000000000001), UINT64_C(0x3fefffffffffffff),
    UINT64_C(0x3ca0000000000000), UINT64_C(0xbca0000000000000),
    UINT64_C(0x7ff8123456789abc), UINT64_C(0xfff823456789abcd),
    UINT64_C(0x7ff0123456789abc), UINT64_C(0xfff023456789abcd),
    UINT64_C(0x0008000000000000), UINT64_C(0x0010000000000001)
};

#if defined(__x86_64__)
#define HARDWARE_OP(insn, move, atype) do { \
    uint32_t saved, after; atype value, left = (atype)a, right = (atype)b; \
    __asm__ volatile("stmxcsr %[saved]\n\tldmxcsr %[control]\n\t" \
        move " %[left], %%xmm0\n\t" move " %[right], %%xmm1\n\t" \
        insn "\n\t" move " %%xmm0, %[value]\n\tstmxcsr %[after]\n\t" \
        "ldmxcsr %[saved]" \
        : [saved] "=m"(saved), [after] "=m"(after), [value] "=r"(value) \
        : [control] "m"(control), [left] "r"(left), [right] "r"(right) \
        : "xmm0", "xmm1", "memory"); \
    return (SkrX86FloatResult){value, after & 0x3fu}; \
} while (0)
static SkrX86FloatResult hardware(unsigned width, unsigned op,
    uint64_t a, uint64_t b, uint32_t mxcsr)
{
    const uint32_t control = mxcsr & ~0x3fu;
    if (width == 32) {
        switch (op) {
        case 0: HARDWARE_OP("addss %%xmm1, %%xmm0", "movd", uint32_t);
        case 1: HARDWARE_OP("subss %%xmm1, %%xmm0", "movd", uint32_t);
        case 2: HARDWARE_OP("mulss %%xmm1, %%xmm0", "movd", uint32_t);
        case 3: HARDWARE_OP("divss %%xmm1, %%xmm0", "movd", uint32_t);
        case 4: HARDWARE_OP("sqrtss %%xmm0, %%xmm0", "movd", uint32_t);
        }
    } else {
        switch (op) {
        case 0: HARDWARE_OP("addsd %%xmm1, %%xmm0", "movq", uint64_t);
        case 1: HARDWARE_OP("subsd %%xmm1, %%xmm0", "movq", uint64_t);
        case 2: HARDWARE_OP("mulsd %%xmm1, %%xmm0", "movq", uint64_t);
        case 3: HARDWARE_OP("divsd %%xmm1, %%xmm0", "movq", uint64_t);
        case 4: HARDWARE_OP("sqrtsd %%xmm0, %%xmm0", "movq", uint64_t);
        }
    }
    abort();
}
static void check_daz(void) {
    _Alignas(16) uint8_t image[512];
    __asm__ volatile("fxsave64 %0" : "=m"(image));
    uint32_t mask;
    memcpy(&mask, image + 28, sizeof mask);
    if (!(mask & 0x40u)) {
        fputs("Native oracle requires hardware MXCSR.DAZ support\n", stderr);
        exit(77);
    }
}
#endif

static uint64_t random_bits(uint64_t *state) {
    *state ^= *state << 13; *state ^= *state >> 7; *state ^= *state << 17;
    return *state;
}
static void hash_number(Sha256 *hash, uint64_t value, unsigned bytes) {
    uint8_t encoded[8];
    for (unsigned i = 0; i < bytes; ++i) encoded[i] = (uint8_t)(value >> (i * 8));
    sha256_update(hash, encoded, bytes);
}
static void sample(Sha256 *hash, int oracle, unsigned width, unsigned op,
    uint64_t a, uint64_t b, uint32_t control)
{
    SkrX86FloatResult result = {0, 0};
    const SkrX86FloatStatus status = width == 32 ?
        skr_x86_float32_masked((SkrX86FloatOperation)op, (uint32_t)a, (uint32_t)b,
            control, &result) :
        skr_x86_float64_masked((SkrX86FloatOperation)op, a, b, control, &result);
    assert(status == SKR_X86_FLOAT_OK);
#if defined(__x86_64__)
    if (oracle) {
        const SkrX86FloatResult native = hardware(width, op, a, b, control);
        if (result.bits != native.bits || result.exceptions != native.exceptions) {
            fprintf(stderr, "mismatch width=%u op=%u mxcsr=%08" PRIx32
                " a=%016" PRIx64 " b=%016" PRIx64 " backend=%016" PRIx64
                "/%02" PRIx32 " native=%016" PRIx64 "/%02" PRIx32 "\n",
                width, op, control, a, b, result.bits, result.exceptions,
                native.bits, native.exceptions);
            exit(1);
        }
    }
#else
    assert(!oracle);
#endif
    hash_number(hash, width, 4); hash_number(hash, op, 4);
    hash_number(hash, control, 4); hash_number(hash, a, 8);
    hash_number(hash, b, 8); hash_number(hash, result.bits, 8);
    hash_number(hash, result.exceptions, 4);
}

static void argument_controls(void) {
    const SkrX86FloatResult before = {UINT64_C(0xfedcba9876543210), 0xdeadbeef};
    for (unsigned width = 32; width <= 64; width += 32) {
        SkrX86FloatResult result = before;
#define CALL(op, control, output) (width == 32 ? \
    skr_x86_float32_masked((op), 0, 0, (control), (output)) : \
    skr_x86_float64_masked((op), 0, 0, (control), (output)))
        assert(CALL(SKR_X86_FLOAT_ADD, 0x1f80, NULL) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        assert(CALL((SkrX86FloatOperation)99, 0x1f80, &result) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        assert(CALL((SkrX86FloatOperation)-1, 0x1f80, &result) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        for (unsigned bit = 16; bit < 32; ++bit)
            assert(CALL(SKR_X86_FLOAT_ADD, 0x1f80u | (1u << bit), &result) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        for (unsigned bit = 7; bit < 13; ++bit)
            assert(CALL(SKR_X86_FLOAT_ADD, 0x1f80u & ~(1u << bit), &result) == SKR_X86_FLOAT_UNMASKED_UNQUALIFIED);
        assert(result.bits == before.bits && result.exceptions == before.exceptions);
#undef CALL
    }
}
typedef struct { unsigned rounding; uint64_t calls; } ThreadContext;
static void *context_thread(void *argument) {
    ThreadContext *context = argument;
    const uint32_t control = 0x1fbfu | (context->rounding << 13) |
        (context->rounding & 1u ? 0x8000u : 0x40u);
    for (unsigned i = 0; i < 25000; ++i) {
        SkrX86FloatResult result;
        assert(skr_x86_float32_masked(SKR_X86_FLOAT_ADD, 0x3f800000, 0x33800000,
            control, &result) == SKR_X86_FLOAT_OK);
        assert(result.bits == (context->rounding == 2 ? 0x3f800001u : 0x3f800000u));
        assert(result.exceptions == 0x20);
        assert(skr_x86_float64_masked(SKR_X86_FLOAT_SQRT, UINT64_C(0xbff0000000000000),
            UINT64_MAX, control, &result) == SKR_X86_FLOAT_OK);
        assert(result.bits == UINT64_C(0xfff8000000000000) && result.exceptions == 1);
        context->calls += 2;
    }
    return NULL;
}

int main(int argc, char **argv) {
    int oracle = 0;
    const char *expected = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--oracle")) oracle = 1;
        else if (!strncmp(argv[i], "--expect=", 9)) expected = argv[i] + 9;
        else { fprintf(stderr, "unknown argument: %s\n", argv[i]); return 2; }
    }
#if defined(__x86_64__)
    if (oracle) check_daz();
    uint32_t mxcsr_before, mxcsr_after;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr_before));
#else
    if (oracle) { fputs("Native oracle needs AMD64\n", stderr); return 77; }
#endif
    /* Check the hash implementation independently before sealing the corpus. */
    uint32_t empty[8]; sha256((const uint8_t *)"", 0, empty);
    assert(empty[0] == 0xe3b0c442 && empty[7] == 0x7852b855);
    argument_controls();
    Sha256 hash; sha256_init(&hash); uint64_t count = 0;
    for (unsigned width = 32; width <= 64; width += 32) {
        const size_t edges = sizeof edges32 / sizeof edges32[0];
        assert(edges == sizeof edges64 / sizeof edges64[0]);
        for (unsigned control = 0; control < 16; ++control) {
            const uint32_t mxcsr = 0x1f80u | ((control & 3u) << 13) |
                (control & 4u ? 0x40u : 0) | (control & 8u ? 0x8000u : 0);
            for (unsigned op = 0; op <= SKR_X86_FLOAT_SQRT; ++op) {
                for (size_t a = 0; a < edges; ++a) for (size_t b = 0; b < edges; ++b) {
                    sample(&hash, oracle, width, op, width == 32 ? edges32[a] : edges64[a],
                        width == 32 ? edges32[b] : edges64[b], mxcsr); ++count;
                }
                uint64_t seed = UINT64_C(0x9e3779b97f4a7c15) ^ ((uint64_t)width << 48) ^
                    ((uint64_t)control << 32) ^ op;
                for (unsigned i = 0; i < 512; ++i) {
                    uint64_t a = random_bits(&seed), b = random_bits(&seed);
                    if (width == 32) { a = (uint32_t)a; b = (uint32_t)b; }
                    sample(&hash, oracle, width, op, a, b, mxcsr); ++count;
                }
            }
        }
    }
    uint32_t digest[8]; char hex[65]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) snprintf(hex + i * 8, 9, "%08" PRIx32, digest[i]);
    if (expected && strcmp(hex, expected)) {
        fprintf(stderr, "corpus hash mismatch: got %s expected %s\n", hex, expected);
        return 1;
    }
    pthread_t workers[4]; ThreadContext contexts[4];
    for (unsigned i = 0; i < 4; ++i) {
        contexts[i] = (ThreadContext){i, 0};
        assert(!pthread_create(&workers[i], NULL, context_thread, &contexts[i]));
    }
    uint64_t concurrent = 0;
    for (unsigned i = 0; i < 4; ++i) {
        assert(!pthread_join(workers[i], NULL)); concurrent += contexts[i].calls;
    }
#if defined(__x86_64__)
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr_after));
    assert(mxcsr_after == mxcsr_before);
#endif
    printf("{\"masked_cases\":%" PRIu64 ",\"controls\":16,\"concurrent_calls\":%" PRIu64
        ",\"native_oracle\":%s,\"corpus_sha256\":\"%s\",\"status\":\"PASS\"}\n",
        count, concurrent, oracle ? "true" : "false", hex);
    return 0;
}
