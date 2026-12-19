/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x87_softfloat.h"
#include <assert.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/linux_direct_sha256.h"

#define E(s, e) {UINT64_C(s), e}
static const SkrX87Ext80 edges[] = {
    E(0,0), E(0,0x8000), E(0x8000000000000000,0x3fff),
    E(0x8000000000000000,0xbfff), E(0x8000000000000000,0x4000),
    E(0xc000000000000000,0x4000), E(0x8000000000000000,0x3ffe),
    E(0x8000000000000000,0xbffe), E(0x8000000000000000,0x7fff),
    E(0x8000000000000000,0xffff), E(0xffffffffffffffff,0x7ffe),
    E(0xffffffffffffffff,0xfffe), E(1,0), E(1,0x8000),
    E(0x7fffffffffffffff,0), E(0x4000000000000000,0),
    E(0x8000000000000000,1), E(0x8000000000000001,1),
    E(0x8000000000000000,0), E(0xffffffffffffffff,0),
    E(0x8000000000000001,0x3fff), E(0xffffffffffffffff,0x3ffe),
    E(0x8000000000000000,0x3fe7), E(0x8000000000000000,0x3fca),
    E(0x8000000000000000,0x3fbf), E(0xc123456789abcdef,0x7fff),
    E(0xc123456789abcdef,0xffff), E(0xd123456789abcdef,0x7fff),
    E(0x8123456789abcdef,0x7fff), E(0x8123456789abcdef,0xffff),
    E(0x823456789abcdef0,0x7fff), E(0x4000000000000000,0x3fff),
    E(0,0x7fff), E(0x4123456789abcdef,0x7fff),
    E(0x8000000000000000,0x3f81), E(0x8000000000000000,0x3f80),
    E(0xffffff0000000000,0x407e), E(0x8000000000000000,0x407f),
    E(0x8000000000000000,0x3c01), E(0x8000000000000000,0x3c00),
    E(0xfffffffffffff800,0x43fe), E(0x8000000000000000,0x43ff),
    E(0xffff000000000000,0x400d), E(0xffffffffffffffff,0x400d),
    E(0x8000000000000000,0x400e), E(0x8000000000000000,0xc00e),
    E(0x8000000000000000,0x401e), E(0x8000000000000000,0xc01e),
    E(0x8000000000000000,0x403e), E(0x8000000000000000,0xc03e),
    E(0xc000000000000000,0x3ffe), E(0xc000000000000000,0xbffe),
    E(0x8000008000000000,0x3fff), E(0x8000000000000400,0x3fff)
};
#undef E
static const uint32_t edges32[] = {
    0,0x80000000,1,0x80000001,0x007fffff,0x00800000,0x00800001,
    0x7f7fffff,0xff7fffff,0x3f800000,0xbf800000,0x3f000000,0x3fc00000,
    0x7f800000,0xff800000,0x7fc12345,0xffc12345,0x7f812345,0xff812345
};
static const uint64_t edges64[] = {
    0,UINT64_C(0x8000000000000000),1,UINT64_C(0x8000000000000001),
    UINT64_C(0x000fffffffffffff),UINT64_C(0x0010000000000000),
    UINT64_C(0x0010000000000001),UINT64_C(0x7fefffffffffffff),
    UINT64_C(0xffefffffffffffff),UINT64_C(0x3ff0000000000000),
    UINT64_C(0xbff0000000000000),UINT64_C(0x3fe0000000000000),
    UINT64_C(0x3ff8000000000000),UINT64_C(0x7ff0000000000000),
    UINT64_C(0xfff0000000000000),UINT64_C(0x7ff8123456789abc),
    UINT64_C(0xfff8123456789abc),UINT64_C(0x7ff0123456789abc),
    UINT64_C(0xfff0123456789abc),UINT64_MAX,UINT64_C(0x7fffffffffffffff),
    32767,32768,65535,UINT64_C(0x7fffffff),UINT64_C(0x80000000),
    UINT64_C(0xffffffff)
};

static void put(uint8_t *p, uint64_t value, unsigned bytes) {
    assert(bytes <= 8);
    for (unsigned i = 0; i < bytes; ++i) p[i] = (uint8_t)(value >> (i * 8));
}
#if defined(__x86_64__)
static uint64_t get(const uint8_t *p, unsigned bytes) {
    uint64_t value = 0; assert(bytes <= 8);
    for (unsigned i = 0; i < bytes; ++i) value |= (uint64_t)p[i] << (i * 8);
    return value;
}
static void put80(uint8_t *p, SkrX87Ext80 value) {
    put(p, value.significand, 8); put(p + 8, value.sign_exponent, 2);
}
#endif
static int equal80(SkrX87Ext80 a, SkrX87Ext80 b) {
    return a.significand == b.significand && a.sign_exponent == b.sign_exponent;
}
static uint64_t random_bits(uint64_t *state) {
    *state ^= *state << 13; *state ^= *state >> 7; *state ^= *state << 17;
    return *state;
}
static SkrX87Ext80 random80(uint64_t *state, unsigned index) {
    SkrX87Ext80 x = {random_bits(state), (uint16_t)random_bits(state)};
    if (index & 1u) x.significand |= UINT64_C(0x8000000000000000);
    if (!(index & 7u)) x.sign_exponent &= 0x8000u;
    return x;
}
static void hash_number(Sha256 *hash, uint64_t value, unsigned bytes) {
    uint8_t encoded[8]; put(encoded, value, bytes); sha256_update(hash, encoded, bytes);
}
static void hash80(Sha256 *hash, SkrX87Ext80 value) {
    hash_number(hash, value.significand, 8); hash_number(hash, value.sign_exponent, 2);
}

#if defined(__x86_64__)
typedef struct {
    SkrX87Ext80 value;
    uint64_t memory;
    uint16_t status;
    uint8_t tag;
} HardwareResult;

/* No FLD setup: FXRSTOR injects raw encodings without quieting NaNs, normalizing
 * pseudo-denormals or raising operand exceptions before the measured opcode.
 * FXSAVE is non-waiting, so it captures unmasked exceptions before #MF; the
 * final FXRSTOR restores the complete host x87/MXCSR/XMM state in the same asm.
 */
static HardwareResult hardware(unsigned kind, unsigned op, SkrX87Ext80 a,
    SkrX87Ext80 b, uint64_t bits, uint16_t control)
{
    _Alignas(16) uint8_t saved[512], input[512] = {0}, output[512];
    uint64_t memory = kind == 2 ? bits : UINT64_C(0xa6b7c8d9eafb1021);
    put(input, control, 2); put(input + 2, 0x0200, 2);
    input[4] = kind == 2 ? 0 : 3;
    put(input + 24, 0x1f80, 4); put80(input + 32, a); put80(input + 48, b);
#define RUN(insn) do { \
    __asm__ volatile("fxsave64 %[saved]\n\tfxrstor64 %[input]\n\t" insn \
        "\n\tfxsave64 %[output]\n\tfxrstor64 %[saved]" \
        : [saved] "=m"(saved), [output] "=m"(output), [memory] "+m"(memory) \
        : [input] "m"(input) \
        : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)", "memory"); \
} while (0)
    if (kind == 0) {
        switch (op) {
        case SKR_X87_ADD: RUN(".byte 0xd8,0xc1"); break;
        case SKR_X87_SUBTRACT: RUN(".byte 0xd8,0xe1"); break;
        case SKR_X87_MULTIPLY: RUN(".byte 0xd8,0xc9"); break;
        case SKR_X87_DIVIDE: RUN(".byte 0xd8,0xf1"); break;
        case SKR_X87_SQRT: RUN(".byte 0xd9,0xfa"); break;
        case SKR_X87_ROUND_TO_INT: RUN(".byte 0xd9,0xfc"); break;
        default: abort();
        }
    } else if (kind == 1) {
        if (op) RUN(".byte 0xdd,0xe1"); else RUN(".byte 0xd8,0xd1");
    } else if (kind == 2) {
        switch (op) {
        case SKR_X87_BINARY32: RUN("flds %[memory]"); break;
        case SKR_X87_BINARY64: RUN("fldl %[memory]"); break;
        case SKR_X87_SIGNED16: RUN("filds %[memory]"); break;
        case SKR_X87_SIGNED32: RUN("fildl %[memory]"); break;
        case SKR_X87_SIGNED64: RUN("fildll %[memory]"); break;
        default: abort();
        }
    } else {
        switch (op) {
        case SKR_X87_BINARY32: RUN("fstps %[memory]"); break;
        case SKR_X87_BINARY64: RUN("fstpl %[memory]"); break;
        case SKR_X87_SIGNED16: RUN("fistps %[memory]"); break;
        case SKR_X87_SIGNED32: RUN("fistpl %[memory]"); break;
        case SKR_X87_SIGNED64: RUN("fistpll %[memory]"); break;
        default: abort();
        }
    }
#undef RUN
    return (HardwareResult){{get(output + 32, 8), (uint16_t)get(output + 40, 2)},
        memory, (uint16_t)get(output + 2, 2), output[4]};
}
static void cpu_identity(void) {
    unsigned a, b, c, d; char vendor[13];
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    memcpy(vendor, &b, 4); memcpy(vendor + 4, &d, 4); memcpy(vendor + 8, &c, 4); vendor[12] = 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    printf("{\"cpu_vendor\":\"%s\",\"signature\":\"%08x\"}\n", vendor, a);
}
#endif

/* Independent architecture projection for the numeric contract. These rules
 * do not authorize any emulator write. The hardware comparison checks each
 * visible SW bit, C1, register destination, memory footprint and TOP/tag.
 */
static unsigned visible_flags(unsigned flags, uint16_t control, int store) {
    if (flags & 1u) return 1;
    if (flags & 4u) return 4;
    if (flags & ~control & 2u) return 2;
    if (store && (flags & ~control & 0x18u)) flags &= ~0x20u;
    return flags;
}
static unsigned visible_round(unsigned flags, unsigned round, uint16_t control, int store) {
    return (flags & ~control & (store ? 0x1fu : 7u)) ? 0 : round;
}
#if defined(__x86_64__)
static void mismatch(unsigned kind, unsigned op, uint16_t control,
    SkrX87Ext80 a, SkrX87Ext80 b, SkrX87Ext80 value, unsigned flags,
    unsigned round, HardwareResult native, uint64_t bits)
{
    fprintf(stderr, "mismatch kind=%u op=%u cw=%04x a=%04x:%016" PRIx64
        " b=%04x:%016" PRIx64 " raw=%04x:%016" PRIx64 "/%02x/C1=%u"
        " native=%04x:%016" PRIx64 "/SW=%04x/tag=%02x bits=%016" PRIx64
        " memory=%016" PRIx64 "\n", kind, op, control, a.sign_exponent,
        a.significand, b.sign_exponent, b.significand, value.sign_exponent,
        value.significand, flags, round, native.value.sign_exponent,
        native.value.significand, native.status, native.tag, bits, native.memory);
    exit(1);
}
#endif

static void sample(Sha256 *hash, int oracle, unsigned kind, unsigned op,
    SkrX87Ext80 a, SkrX87Ext80 b, uint64_t bits, uint16_t control)
{
    SkrX87Ext80Result ext = {{0, 0}, 0, 0};
    SkrX87BitsResult narrow = {0, 0, 0}; SkrX87CompareResult cmp = {0, 0};
    SkrX87FloatStatus status;
    if (kind == 0) status = skr_x87_ext80_calculate((SkrX87Operation)op, a, b, control, &ext);
    else if (kind == 1) status = skr_x87_ext80_compare(a, b, control, op, &cmp);
    else if (kind == 2) status = skr_x87_ext80_from_bits((SkrX87Format)op, bits, control, &ext);
    else status = skr_x87_ext80_to_bits((SkrX87Format)op, a, control, &narrow);
    assert(status == SKR_X87_OK);
    const unsigned flags = kind == 1 ? cmp.exceptions : kind == 3 ? narrow.exceptions : ext.exceptions;
    const unsigned round = kind == 1 ? 0 : kind == 3 ? narrow.rounded_up : ext.rounded_up;
    assert(flags <= 0x3f && round <= 1);
    if (kind == 3 && op != SKR_X87_BINARY64 && op != SKR_X87_SIGNED64)
        assert(narrow.bits <= (op == SKR_X87_SIGNED16 ? UINT16_MAX : UINT32_MAX));
    const unsigned visible = visible_flags(flags, control, kind == 3);
    const unsigned up = visible_round(flags, round, control, kind == 3);
#if defined(__x86_64__)
    if (oracle) {
        const HardwareResult n = hardware(kind, op, a, b, bits, control);
        int bad = (n.status & 0x3fu) != visible || ((n.status >> 9) & 1u) != up ||
            (n.status & 0x8080u) != ((visible & ~control) ? 0x8080u : 0);
        if (kind == 0) {
            bad |= !equal80(n.value, flags & ~control & 7u ? a : ext.value);
            bad |= (n.status & 0x3800u) != 0 || n.tag != 3;
        } else if (kind == 1) {
            bad |= !equal80(n.value, a) || (n.status & 0x3800u) != 0 || n.tag != 3;
            if (!(flags & ~control & 3u)) {
                const unsigned cc = cmp.relation == -1 ? 0x100u : cmp.relation == 0 ? 0x4000u :
                    cmp.relation == 1 ? 0 : 0x4500u;
                bad |= (n.status & 0x4500u) != cc;
            }
        } else if (kind == 2) {
            const int blocked = (flags & ~control & 1u) != 0;
            bad |= (n.status & 0x3800u) != (blocked ? 0 : 0x3800u) || n.tag != (blocked ? 0 : 0x80u);
            if (!blocked) bad |= !equal80(n.value, ext.value);
            bad |= n.memory != bits;
        } else {
            const int blocked = (flags & ~control & 0x1fu) != 0;
            const unsigned width = op == SKR_X87_SIGNED16 ? 16 :
                (op == SKR_X87_BINARY32 || op == SKR_X87_SIGNED32) ? 32 : 64;
            const uint64_t mask = width == 64 ? UINT64_MAX : (UINT64_C(1) << width) - 1;
            const uint64_t expect = blocked ? UINT64_C(0xa6b7c8d9eafb1021) :
                (UINT64_C(0xa6b7c8d9eafb1021) & ~mask) | narrow.bits;
            bad |= n.memory != expect || (n.status & 0x3800u) != (blocked ? 0 : 0x800u) ||
                n.tag != (blocked ? 3 : 2);
            if (blocked) bad |= !equal80(n.value, a);
        }
        if (bad) mismatch(kind, op, control, a, b, ext.value, flags, round, n, narrow.bits);
    }
#else
    (void)oracle; (void)visible; (void)up;
#endif
    hash_number(hash, kind, 1); hash_number(hash, op, 1); hash_number(hash, control, 2);
    hash80(hash, a); hash80(hash, b); hash_number(hash, bits, 8);
    if (kind == 1) hash_number(hash, (uint8_t)cmp.relation, 1);
    else if (kind == 3) hash_number(hash, narrow.bits, 8);
    else hash80(hash, ext.value);
    hash_number(hash, flags, 1); hash_number(hash, round, 1);
}

static void argument_controls(void) {
    SkrX87Ext80Result ext, before; SkrX87BitsResult bits, bits_before;
    SkrX87CompareResult cmp, cmp_before;
    memset(&ext, 0xa5, sizeof ext); memcpy(&before, &ext, sizeof ext);
    memset(&bits, 0x5a, sizeof bits); memcpy(&bits_before, &bits, sizeof bits);
    memset(&cmp, 0x3c, sizeof cmp); memcpy(&cmp_before, &cmp, sizeof cmp);
    for (unsigned cw = 0x100; cw < 0x200; ++cw) {
        assert(skr_x87_ext80_calculate(SKR_X87_ADD, edges[2], edges[2], (uint16_t)cw, &ext) == SKR_X87_RESERVED_PRECISION);
        assert(skr_x87_ext80_compare(edges[2], edges[2], (uint16_t)cw, 0, &cmp) == SKR_X87_RESERVED_PRECISION);
        assert(skr_x87_ext80_from_bits(SKR_X87_BINARY64, 0, (uint16_t)cw, &ext) == SKR_X87_RESERVED_PRECISION);
        assert(skr_x87_ext80_to_bits(SKR_X87_SIGNED16, edges[2], (uint16_t)cw, &bits) == SKR_X87_RESERVED_PRECISION);
    }
    assert(skr_x87_ext80_calculate((SkrX87Operation)99, edges[2], edges[2], 0x37f, &ext) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_calculate((SkrX87Operation)-1, edges[2], edges[2], 0x37f, &ext) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_compare(edges[2], edges[2], 0x37f, 2, &cmp) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_from_bits((SkrX87Format)99, 0, 0x37f, &ext) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_to_bits((SkrX87Format)-1, edges[2], 0x37f, &bits) == SKR_X87_INVALID_ARGUMENT);
    assert(!memcmp(&ext, &before, sizeof ext) && !memcmp(&bits, &bits_before, sizeof bits) && !memcmp(&cmp, &cmp_before, sizeof cmp));
    assert(skr_x87_ext80_calculate(SKR_X87_ADD, edges[2], edges[2], 0x37f, NULL) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_compare(edges[2], edges[2], 0x37f, 0, NULL) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_from_bits(SKR_X87_BINARY32, 0, 0x37f, NULL) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_to_bits(SKR_X87_BINARY64, edges[2], 0x37f, NULL) == SKR_X87_INVALID_ARGUMENT);
    assert(skr_x87_ext80_calculate(SKR_X87_ADD, edges[2], edges[22], 0xf0ff, &ext) == SKR_X87_OK);
    assert(equal80(ext.value, edges[2]) && ext.exceptions == 0x20 && !ext.rounded_up);
}

#if defined(__x86_64__)
static void emit_vectors(void) {
    static const struct { const char *name; unsigned kind, op, a, b; } cases[] = {
        {"exact_tiny",0,SKR_X87_DIVIDE,16,4},
        {"inexact_tiny",0,SKR_X87_DIVIDE,16,5},
        {"denormal_underflow",0,SKR_X87_DIVIDE,12,5},
        {"denormal_overflow",0,SKR_X87_DIVIDE,10,12},
        {"overflow_inexact",0,SKR_X87_MULTIPLY,10,5},
        {"signaling_nan_denormal",0,SKR_X87_ADD,28,12},
        {"unsupported_signaling_nan",0,SKR_X87_ADD,31,28},
        {"quiet_signaling_nan",0,SKR_X87_ADD,25,28},
        {"inexact",0,SKR_X87_DIVIDE,2,5},
        {"store_overflow",3,SKR_X87_BINARY32,10,2},
        {"store_underflow",3,SKR_X87_BINARY32,16,2},
        {"store_inexact_integer",3,SKR_X87_SIGNED32,50,2}
    };
    static const unsigned masks[] = {0x3f,0x3d,0x37,0x2f,0x1f,0x27,0x07,0};
    for (unsigned rc = 0; rc < 4; ++rc) for (unsigned m = 0; m < sizeof masks / sizeof masks[0]; ++m) {
        const uint16_t cw = (uint16_t)(0x340 | (rc << 10) | masks[m]);
        for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
            const SkrX87Ext80 a = edges[cases[i].a], b = edges[cases[i].b];
            SkrX87Ext80Result ext = {{0,0},0,0}; SkrX87BitsResult narrow = {0,0,0};
            if (cases[i].kind == 0)
                assert(skr_x87_ext80_calculate((SkrX87Operation)cases[i].op, a, b, cw, &ext) == SKR_X87_OK);
            else
                assert(skr_x87_ext80_to_bits((SkrX87Format)cases[i].op, a, cw, &narrow) == SKR_X87_OK);
            const HardwareResult n = hardware(cases[i].kind, cases[i].op, a, b, 0, cw);
            printf("{\"vector\":\"%s\",\"cw\":\"%04x\",\"kind\":%u,\"op\":%u,"
                "\"a\":\"%04x:%016" PRIx64 "\",\"b\":\"%04x:%016" PRIx64 "\","
                "\"raw_value\":\"%04x:%016" PRIx64 "\",\"raw_bits\":\"%016" PRIx64 "\","
                "\"raw_flags\":%u,\"raw_c1\":%u,\"native_value\":\"%04x:%016" PRIx64 "\","
                "\"native_sw\":\"%04x\",\"native_tag\":%u,\"native_memory\":\"%016" PRIx64 "\"}\n",
                cases[i].name,cw,cases[i].kind,cases[i].op,a.sign_exponent,a.significand,
                b.sign_exponent,b.significand,ext.value.sign_exponent,ext.value.significand,
                narrow.bits,cases[i].kind == 0 ? ext.exceptions : narrow.exceptions,
                cases[i].kind == 0 ? ext.rounded_up : narrow.rounded_up,
                n.value.sign_exponent,n.value.significand,n.status,n.tag,n.memory);
        }
    }
}
#endif

typedef struct { unsigned rc; uint64_t calls; } ThreadContext;
static void *context_thread(void *arg) {
    ThreadContext *c = arg;
    for (unsigned i = 0; i < 25000; ++i) {
        const uint16_t cw = (uint16_t)(0x7f | (c->rc << 10));
        SkrX87Ext80Result r;
        assert(skr_x87_ext80_calculate(SKR_X87_ADD, edges[2], edges[22], cw, &r) == SKR_X87_OK);
        assert(r.value.sign_exponent == 0x3fff && r.value.significand ==
            (c->rc == 2 ? UINT64_C(0x8000010000000000) : UINT64_C(0x8000000000000000)));
        assert(r.exceptions == 0x20 && r.rounded_up == (c->rc == 2));
        assert(skr_x87_ext80_calculate(SKR_X87_DIVIDE, edges[16], edges[4], (uint16_t)(cw & ~0x10u), &r) == SKR_X87_OK);
        assert(r.value.sign_exponent == 0x6000 && r.value.significand == UINT64_C(0x8000000000000000));
        assert(r.exceptions == 0x10 && !r.rounded_up); c->calls += 2;
    }
    return NULL;
}

int main(int argc, char **argv) {
    int oracle = 0, vectors = 0; const char *expected = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--oracle")) oracle = 1;
        else if (!strcmp(argv[i], "--vectors")) { vectors = 1; oracle = 1; }
        else if (!strncmp(argv[i], "--expect=", 9)) expected = argv[i] + 9;
        else { fprintf(stderr, "unknown argument: %s\n", argv[i]); return 2; }
    }
    if (vectors && expected) { fputs("--vectors does not take --expect\n", stderr); return 2; }
#if defined(__x86_64__)
    if (oracle) cpu_identity();
    if (vectors) { emit_vectors(); return 0; }
    uint16_t cw_before, cw_after; uint32_t mxcsr_before, mxcsr_after;
    __asm__ volatile("fnstcw %0; stmxcsr %1" : "=m"(cw_before), "=m"(mxcsr_before));
#else
    if (oracle) { fputs("Native oracle needs AMD64\n", stderr); return 77; }
#endif
    uint32_t empty[8]; sha256((const uint8_t *)"", 0, empty);
    assert(empty[0] == 0xe3b0c442 && empty[7] == 0x7852b855);
    argument_controls(); Sha256 hash; sha256_init(&hash); uint64_t counts[4] = {0};
    const unsigned nedge = sizeof edges / sizeof edges[0];
    for (unsigned pc = 0; pc < 4; ++pc) {
        if (pc == 1) continue;
        for (unsigned rc = 0; rc < 4; ++rc) {
            const uint16_t cw = (uint16_t)(0x7f | (pc << 8) | (rc << 10));
            for (unsigned kind = 0; kind < 2; ++kind) {
                for (unsigned op = 0; op < (kind == 0 ? 6u : 2u); ++op) {
                    for (unsigned a = 0; a < nedge; ++a) for (unsigned b = 0; b < nedge; ++b) {
                        sample(&hash, oracle, kind, op, edges[a], edges[b], 0, cw); ++counts[kind];
                    }
                    uint64_t seed = UINT64_C(0x9e3779b97f4a7c15) ^ ((uint64_t)cw << 32) ^ (kind << 8) ^ op;
                    for (unsigned i = 0; i < 768; ++i) {
                        SkrX87Ext80 a = random80(&seed, i), b = random80(&seed, i + 1);
                        sample(&hash, oracle, kind, op, a, b, 0, cw); ++counts[kind];
                    }
                    /* Every mask combination, with DE+post, exact tiny,
                     * overflow+inexact, NaN and unsupported priorities. */
                    for (unsigned mask = 0; mask < 64; ++mask) {
                        const uint16_t mcw = (uint16_t)((cw & ~0x3fu) | mask);
                        static const unsigned pairs[][2] = {
                            {12,5},{12,10},{10,12},{16,5},{17,5},{10,4},{11,5},
                            {14,5},{16,4},{2,5},{3,5},{2,0},{0,0},{8,8},{25,12},
                            {28,12},{31,28},{32,12},{18,5},{19,10},{20,24},{21,24}
                        };
                        for (unsigned j = 0; j < sizeof pairs / sizeof pairs[0]; ++j) {
                            sample(&hash, oracle, kind, op, edges[pairs[j][0]], edges[pairs[j][1]], 0, mcw); ++counts[kind];
                        }
                    }
                }
            }
            for (unsigned format = 0; format < 5; ++format) {
                uint64_t seed = UINT64_C(0xf1357aea2e62a9c5) ^ ((uint64_t)cw << 32) ^ format;
                for (unsigned i = 0; i < 768; ++i) {
                    const uint64_t bits = i < sizeof edges64 / sizeof edges64[0] ?
                        (format == SKR_X87_BINARY32 && i < sizeof edges32 / sizeof edges32[0] ? edges32[i] : edges64[i]) : random_bits(&seed);
                    const SkrX87Ext80 a = i < nedge ? edges[i] : random80(&seed, i);
                    sample(&hash, oracle, 2, format, edges[2], edges[2], bits, cw); ++counts[2];
                    sample(&hash, oracle, 3, format, a, edges[2], 0, cw); ++counts[3];
                }
                for (unsigned mask = 0; mask < 64; ++mask) {
                    const uint16_t mcw = (uint16_t)((cw & ~0x3fu) | mask);
                    for (unsigned i = 0; i < nedge; ++i) {
                        const uint64_t bits = format == SKR_X87_BINARY32 ? edges32[i % (sizeof edges32 / sizeof edges32[0])] : edges64[i % (sizeof edges64 / sizeof edges64[0])];
                        sample(&hash, oracle, 2, format, edges[2], edges[2], bits, mcw); ++counts[2];
                        sample(&hash, oracle, 3, format, edges[i], edges[2], 0, mcw); ++counts[3];
                    }
                }
            }
        }
    }
    uint32_t digest[8]; char hex[65]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) snprintf(hex + i * 8, 9, "%08" PRIx32, digest[i]);
    if (expected && strcmp(hex, expected)) {
        fprintf(stderr, "corpus hash mismatch: got %s expected %s\n", hex, expected); return 1;
    }
    pthread_t workers[4]; ThreadContext contexts[4];
    for (unsigned i = 0; i < 4; ++i) { contexts[i] = (ThreadContext){i, 0}; assert(!pthread_create(&workers[i], NULL, context_thread, &contexts[i])); }
    uint64_t concurrent = 0;
    for (unsigned i = 0; i < 4; ++i) { assert(!pthread_join(workers[i], NULL)); concurrent += contexts[i].calls; }
#if defined(__x86_64__)
    __asm__ volatile("fnstcw %0; stmxcsr %1" : "=m"(cw_after), "=m"(mxcsr_after));
    assert(cw_after == cw_before && mxcsr_after == mxcsr_before);
#endif
    printf("{\"arithmetic\":%" PRIu64 ",\"compare\":%" PRIu64 ",\"from_bits\":%" PRIu64
        ",\"to_bits\":%" PRIu64 ",\"pc_rc_controls\":12,\"mask_combinations\":64,\"concurrent_calls\":%" PRIu64
        ",\"native_oracle\":%s,\"corpus_sha256\":\"%s\",\"status\":\"PASS\"}\n",
        counts[0], counts[1], counts[2], counts[3], concurrent, oracle ? "true" : "false", hex);
    return 0;
}
