/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main preserved_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

typedef struct { uint8_t primary, modrm, width, compare; } ArithmeticForm;
static const ArithmeticForm forms[] = {
#define X87_CASE(p, m, w, c) {p, m, w, c},
#include "x64_x87_arithmetic_opcodes.h"
#undef X87_CASE
};

#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
#include "skrillex/x87_fx64_image.h"
#include "../source/linux_direct_sha256.h"

typedef struct { uint64_t fraction; uint16_t exponent; } Test80;
static const Test80 edges[] = {
    {0,0}, {0,0x8000}, {UINT64_C(0x8000000000000000),0x3fff},
    {UINT64_C(0x8000000000000000),0xbfff}, {UINT64_C(0xc000000000000000),0x4000},
    {UINT64_C(0xa000000000000000),0xc000}, {1,0}, {UINT64_C(0x7fffffffffffffff),0},
    {UINT64_C(0x8000000000000000),1}, {UINT64_MAX,0x7ffe}, {UINT64_MAX,0xfffe},
    {UINT64_C(0x8000000000000000),0x7fff}, {UINT64_C(0x8000000000000000),0xffff},
    {UINT64_C(0xc123456789abcdef),0x7fff}, {UINT64_C(0xc123456789abcdef),0xffff},
    {UINT64_C(0x8000000000000001),0x7fff}, {UINT64_C(0xa000000000000000),0xffff},
    {UINT64_C(0x8000000000000001),0}, {UINT64_C(0x0123456789abcdef),0x1234},
    {0,0x7fff}, {1,0x7fff}, {UINT64_C(0x8000000000000001),0x3fff},
    {UINT64_C(0xffffffffffffffff),0x3ffe}, {UINT64_C(0x8000000000000001),0x0001}
};
static const uint32_t memory32[] = {0,0x80000000,0x3f800000,0xbf800000,1,0x80000001,
    0x7fffff,0x807fffff,0x800000,0x7f7fffff,0x7f800000,0xff800000,0x7fc12345,0xffc54321,0x7f800001,0xff812345};
static const uint64_t memory64[] = {0,UINT64_C(0x8000000000000000),UINT64_C(0x3ff0000000000000),UINT64_C(0xbff0000000000000),
    1,UINT64_C(0x8000000000000001),UINT64_C(0xfffffffffffff),UINT64_C(0x800fffffffffffff),
    UINT64_C(0x10000000000000),UINT64_C(0x7fefffffffffffff),UINT64_C(0x7ff0000000000000),UINT64_C(0xfff0000000000000),
    UINT64_C(0x7ff8123456789abc),UINT64_C(0xfff8abcdef123456),UINT64_C(0x7ff0000000000001),UINT64_C(0xfff0123456789abc)};
static unsigned long cases, native_cases, controls;
static unsigned tolerate_one_ulp;

static void put80(uint8_t *bytes, Test80 value) {
    put64(bytes, value.fraction);
    bytes[8] = (uint8_t)value.exponent; bytes[9] = (uint8_t)(value.exponent >> 8);
}
static void set_value(SkrX64SystemState *s, unsigned physical, Test80 value) {
    put80(s->x87.physical_registers[physical], value);
    s->x87.tag = (uint16_t)((s->x87.tag & ~(3u << (physical * 2u))) |
        (skr_fx64_tag(s->x87.physical_registers[physical]) << (physical * 2u)));
}
static uint16_t control_word(unsigned index, unsigned mask) {
    static const unsigned pc[] = {0,2,3};
    return (uint16_t)(0x40u | mask | (pc[index % 3] << 8) | (((index / 3) & 3u) << 10));
}

#if defined(__x86_64__)
typedef struct { _Alignas(16) uint8_t bytes[512]; } NativeFx;
typedef struct { uint8_t bytes[28]; } NativeEnv;
static void hardware_compare(const ArithmeticForm *form, const SkrX64SystemState *before,
    const SkrX64SystemState *after, uint64_t bits, uint64_t expected_memory,
    unsigned repeat_remainder, unsigned status_mask_override) {
    NativeFx saved = {{0}}, input = {{0}}, output = {{0}};
    NativeEnv environment = {{0}};
    uint64_t memory = bits;
    uint64_t native_flags = before->rflags << 8;
    uint8_t native_overflow = 0;
    uint16_t loop_status = 0;
    unsigned remaining = 2048;
    assert(!(before->rflags & 0x800u));
    put64(input.bytes, before->x87.control | ((uint64_t)before->x87.status << 16));
    put64(input.bytes + 24, before->fx.mxcsr);
    const unsigned top = (before->x87.status >> 11) & 7u;
    for (unsigned i = 0; i < 8; ++i) {
        if (((before->x87.tag >> (2u * i)) & 3u) != 3u) input.bytes[4] |= (uint8_t)(1u << i);
        memcpy(input.bytes + 32 + 16 * i, before->x87.physical_registers[(top + i) & 7u], 10);
    }
    memcpy(input.bytes + 160, before->fx.xmm, sizeof before->fx.xmm);
    /* Each path is one asm statement. All storage is simultaneously live;
     * output precedes FNSTENV, and complete host state is restored last.
     * Every native memory opcode in the independent list addresses [RDX]. */
#define X87_CASE(p, m, w, c) case (p * 256u + m): \
    __asm__ volatile("fxsave64 %[saved]; fxrstor64 %[input]; testb %%al,%%al; sahf; 1: .byte " #p "," #m \
        "; seto %[overflow]; lahf; cmpl $0,%[repeat]; je 2f; fnstsw %[loop]; testw $0x400,%[loop]; jz 2f; " \
        "subl $1,%[remaining]; jnz 1b; 2: fxsave64 %[output]; fnstenv %[environment]; fxrstor64 %[saved]" \
        : [saved] "+m"(saved), [output] "+m"(output), [environment] "+m"(environment), [memory] "+m"(memory) \
          , [flags] "+a"(native_flags), [overflow] "=m"(native_overflow), [loop] "+m"(loop_status), [remaining] "+m"(remaining) \
        : [input] "m"(input), [pointer] "d"(&memory), [repeat] "m"(repeat_remainder) \
        : "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)", "memory", "cc"); break;
    switch ((unsigned)form->primary * 256u + form->modrm) {
#include "x64_x87_arithmetic_opcodes.h"
#include "x64_x87_conversion_opcodes.h"
#include "x64_x87_register_opcodes.h"
#include "x64_x87_transform_opcodes.h"
#include "x64_x87_transcendental_opcodes.h"
    default: assert(0);
    }
#undef X87_CASE
    const unsigned status = (unsigned)skr_x87_legacy_read_le(output.bytes + 2, 2);
    const unsigned tag = (unsigned)skr_x87_legacy_read_le(environment.bytes + 8, 2);
    /* C0/C2/C3 are undefined for arithmetic and a blocked comparison. */
    assert(remaining != 0);
    const unsigned status_mask = status_mask_override ? status_mask_override :
        form->compare == 2 || (form->compare && !(after->x87.status & 0x80u)) ? 0xffffu : 0xbaffu;
    int bad = ((status ^ after->x87.status) & status_mask & (tolerate_one_ulp ? ~0x0200u : ~0u)) != 0 ||
              tag != after->x87.tag;
    const unsigned next_top = (status >> 11) & 7u;
    for (unsigned i = 0; i < 8; ++i) {
        const uint8_t *native = output.bytes + 32 + 16 * i;
        const uint8_t *guest = after->x87.physical_registers[(next_top + i) & 7u];
        if (!memcmp(native, guest, 10)) continue;
        if (tolerate_one_ulp) {
            /* Adjacent ext80 encodings of the same sign, including across a binade. */
            const unsigned ne = (unsigned)skr_x87_legacy_read_le(native + 8, 2), ge = (unsigned)skr_x87_legacy_read_le(guest + 8, 2);
            const uint64_t nf = get64(native), gf = get64(guest);
            const unsigned finite = (ne & 0x7fffu) != 0x7fffu && (ge & 0x7fffu) != 0x7fffu && (ne & 0x8000u) == (ge & 0x8000u);
            const uint64_t top_bit = UINT64_C(0x8000000000000000);
            if (finite && ((ne == ge && (nf - gf == 1 || gf - nf == 1)) ||
                (ne == ge + 1 && nf == top_bit && gf == UINT64_MAX) ||
                (ge == ne + 1 && gf == top_bit && nf == UINT64_MAX) ||
                ((ne & 0x7fffu) == 0 && (ge & 0x7fffu) == 1 && nf == UINT64_C(0x7fffffffffffffff) && gf == top_bit) ||
                ((ge & 0x7fffu) == 0 && (ne & 0x7fffu) == 1 && gf == UINT64_C(0x7fffffffffffffff) && nf == top_bit)))
                continue;
        }
        bad = 1;
    }
    if (bad) {
        fprintf(stderr, "native mismatch opcode=%02x %02x cw=%04x before-sw=%04x tag=%04x memory=%016" PRIx64
            " hardware sw=%04x tag=%04x guest sw=%04x tag=%04x case=%lu\n", form->primary, form->modrm,
            before->x87.control, before->x87.status, before->x87.tag, bits, status, tag, after->x87.status, after->x87.tag, cases);
        for (unsigned i = 0; i < 8; ++i) fprintf(stderr, "slot%u native=%04x:%016" PRIx64 " guest=%04x:%016" PRIx64 "\n", i,
            (unsigned)skr_x87_legacy_read_le(output.bytes + 40 + 16 * i, 2), get64(output.bytes + 32 + 16 * i),
            (unsigned)skr_x87_legacy_read_le(after->x87.physical_registers[(next_top + i) & 7u] + 8, 2),
            get64(after->x87.physical_registers[(next_top + i) & 7u]));
        assert(0);
    }
    if (memory != expected_memory) fprintf(stderr, "memory mismatch opcode=%02x %02x cw=%04x native=%016" PRIx64
        " guest=%016" PRIx64 " case=%lu\n", form->primary, form->modrm, before->x87.control, memory, expected_memory, cases);
    assert(memory == expected_memory && !memcmp(output.bytes + 160, before->fx.xmm, sizeof before->fx.xmm));
    assert(skr_x87_legacy_read_le(output.bytes + 24, 4) == before->fx.mxcsr);
    const uint64_t flags = ((native_flags >> 8) & 0xd5u) | ((uint64_t)native_overflow << 11);
    if (!repeat_remainder && (after->rflags & 0x8d5u) != flags) fprintf(stderr,
        "flags mismatch opcode=%02x %02x cw=%04x native=%04" PRIx64 " guest=%04" PRIx64 " sw=%04x tag=%04x case=%lu\n",
        form->primary, form->modrm, before->x87.control, flags, after->rflags & 0x8d5u, status, tag, cases);
    assert(repeat_remainder || (after->rflags & 0x8d5u) == flags);
    ++native_cases;
}
#endif

static void hash_number(Sha256 *hash, uint64_t value, unsigned width) {
    uint8_t bytes[8]; put64(bytes, value); sha256_update(hash, bytes, width);
}

static void sample(Sha256 *hash, const ArithmeticForm *form, unsigned a, unsigned b,
    uint64_t bits, uint16_t cw, unsigned top, unsigned empty, SkrX64RunMode mode) {
    Fixture f; init(&f); f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
    SkrX64SystemState s = initial();
    s.x87.control = cw;
    s.x87.status = (uint16_t)(0x4700u | (top << 11) | (cw & 0x21u));
    s.x87.tag = 0;
    for (unsigned i = 0; i < 8; ++i) set_value(&s, i, edges[2 + (i & 3u)]);
    const unsigned other = (top + (form->modrm & 7u)) & 7u;
    set_value(&s, top, edges[a]);
    if (!form->width && form->primary != 0xd9 && other != top) set_value(&s, other, edges[b]);
    if (empty & 1u) s.x87.tag |= (uint16_t)(3u << (2u * top));
    if (empty & 2u) s.x87.tag |= (uint16_t)(3u << (2u * other));
    s.x87.operand_offset = 0x89abcdef; s.x87.operand_selector = 0x73; s.ds = 0x23;
    s.registers[2] = DATA_VA + PAGE - 3;
    put64(f.data + PAGE - 3, bits);
    const SkrX64SystemState before = s;
    const uint8_t code[] = {form->primary, form->modrm};
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, code, sizeof code, 0, mode, &r);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED) fprintf(stderr, "guest status=%s opcode=%02x %02x case=%lu\n",
        skr_x64_run_status_name(status), code[0], code[1], cases);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 && s.rip == before.rip + 2);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert((s.rflags & ~(form->compare == 2 ? UINT64_C(0x8d5) : 0)) ==
           (before.rflags & ~(form->compare == 2 ? UINT64_C(0x8d5) : 0)));
    assert(s.defined_flags == before.defined_flags);
    assert(s.x87.control == before.x87.control && s.x87.initialized == 1);
    assert(s.fx.mxcsr == before.fx.mxcsr && !memcmp(s.fx.xmm, before.fx.xmm, sizeof s.fx.xmm));
    assert(s.x87.ip_offset == before.rip && s.fx.ip_high == 0);
    assert(s.x87.ip_selector_opcode == (((uint32_t)(code[0] & 7u) << 24) | ((uint32_t)code[1] << 16) | USER_CS));
    if (form->width) {
        assert(s.x87.operand_offset == before.registers[2] && !s.fx.operand_high && s.x87.operand_selector == 0x23);
    } else assert(s.x87.operand_offset == before.x87.operand_offset && s.fx.operand_high == before.fx.operand_high &&
                  s.x87.operand_selector == before.x87.operand_selector);
    assert(!r.mmio_accesses && !f.mmio_calls && get64(f.data + PAGE - 3) == bits);
    assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == (form->width ? PTE_A : 0));
    assert((leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)) == (form->width > 3 ? PTE_A : 0));
#if defined(__x86_64__)
    hardware_compare(form, &before, &s, bits, bits, 0, 0);
#endif
    hash_number(hash, (unsigned)code[0] * 256 + code[1], 2); hash_number(hash, cw, 2);
    hash_number(hash, before.x87.status, 2); hash_number(hash, before.x87.tag, 2);
    sha256_update(hash, &before.x87.physical_registers[0][0], sizeof before.x87.physical_registers);
    hash_number(hash, bits, 8);
    const unsigned mask = form->compare == 2 || (form->compare && !(s.x87.status & 0x80u)) ? 0xffffu : 0xbaffu;
    hash_number(hash, s.x87.status & mask, 2); hash_number(hash, s.x87.tag, 2);
    hash_number(hash, s.rflags, 8);
    sha256_update(hash, &s.x87.physical_registers[0][0], sizeof s.x87.physical_registers);
    ++cases;
}

static void corpus(SkrX64RunMode mode, char output[65]) {
    Sha256 hash; sha256_init(&hash);
    for (unsigned form = 0; form < sizeof forms / sizeof forms[0]; ++form) {
        for (unsigned profile = 0; profile < 64; ++profile) {
            const uint64_t bits = forms[form].width == 8 ? memory64[profile % 16] : memory32[profile % 16];
            sample(&hash, forms + form, profile % 24, (profile * 7 + form) % 24, bits,
                control_word(profile, profile), profile & 7u, profile / 16, mode);
        }
    }
    static const ArithmeticForm register_core[] = {
        {0xd8,0xc1,0,0}, {0xd8,0xc9,0,0}, {0xd8,0xe1,0,0}, {0xd8,0xe9,0,0},
        {0xd8,0xf1,0,0}, {0xd8,0xf9,0,0}, {0xd8,0xd1,0,1}, {0xdd,0xe1,0,1}
    };
    static const unsigned masks[] = {0x3f,0x3e,0x3d,0x00};
    for (unsigned op = 0; op < sizeof register_core / sizeof register_core[0]; ++op)
        for (unsigned a = 0; a < 24; ++a) for (unsigned b = 0; b < 24; ++b)
            for (unsigned m = 0; m < 4; ++m)
                sample(&hash, register_core + op, a, b, 0, control_word(a + b + m, masks[m]), (a + b) & 7u, 0, mode);
    for (unsigned p = 0; p < 2; ++p) for (unsigned g = 0; g < 8; ++g) {
        ArithmeticForm form = {(uint8_t)(p ? 0xdc : 0xd8), (uint8_t)(g * 8 + 2), (uint8_t)(p ? 8 : 4), (uint8_t)(g == 2 || g == 3)};
        for (unsigned a = 0; a < 24; ++a) for (unsigned b = 0; b < 16; ++b)
            for (unsigned m = 0; m < 4; ++m)
                sample(&hash, &form, a, 0, p ? memory64[b] : memory32[b],
                    control_word(a + b + m, masks[m]), (a + b) & 7u, 0, mode);
    }
    uint32_t digest[8]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) sprintf(output + 8 * i, "%08x", digest[i]);
    output[64] = 0;
}
#include "x64_x87_arithmetic_controls.h"
#include "x64_x87_conversion_regression.h"
#include "x64_x87_register_regression.h"
#include "x64_x87_transform_regression.h"
#include "x64_x87_transcendental_regression.h"
#endif

int main(int argc, char **argv) {
    const SkrX64MmuConfig cpuid_paging = {.physical_address_bits = 48};
    const SkrX64CpuidResult features = skr_x64_cpuid(&cpuid_paging, 1, 0);
    assert(!(features.edx & 1u));
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
    uint32_t hash_check[8]; sha256(NULL, 0, hash_check); assert(hash_check[0] == 0xe3b0c442u);
    char first[65]; corpus(SKR_X64_RUN_REFERENCE, first);
    arithmetic_controls(SKR_X64_RUN_REFERENCE);
    char conversion_first[65]; conversion_corpus(SKR_X64_RUN_REFERENCE, conversion_first);
    char register_first[65]; register_corpus(SKR_X64_RUN_REFERENCE, register_first);
    char transcendental_first[65]; transcendental_corpus(SKR_X64_RUN_REFERENCE, transcendental_first);
    char transform_first[65]; transform_corpus(SKR_X64_RUN_REFERENCE, transform_first);
#if defined(__aarch64__)
    char second[65]; corpus(SKR_X64_RUN_NATIVE, second); assert(!strcmp(first, second));
    arithmetic_controls(SKR_X64_RUN_NATIVE);
    char conversion_second[65]; conversion_corpus(SKR_X64_RUN_NATIVE, conversion_second);
    assert(!strcmp(conversion_first, conversion_second));
    char register_second[65]; register_corpus(SKR_X64_RUN_NATIVE, register_second);
    assert(!strcmp(register_first, register_second));
    char transform_second[65]; transform_corpus(SKR_X64_RUN_NATIVE, transform_second);
    assert(!strcmp(transform_first, transform_second));
    char transcendental_second[65]; transcendental_corpus(SKR_X64_RUN_NATIVE, transcendental_second);
    assert(!strcmp(transcendental_first, transcendental_second));
#endif
    if (argc > 1) assert(!strcmp(first, argv[1]));
    if (argc > 2) assert(!strcmp(conversion_first, argv[2]));
    if (argc > 3) assert(!strcmp(register_first, argv[3]));
    if (argc > 4) assert(!strcmp(transform_first, argv[4]));
    printf("x87 arithmetic: %lu guest cases, %lu native oracle, %lu controls, sha256=%s FPU=clear\n", cases, native_cases, controls, first);
    printf("x87 conversions: sha256=%s FPU=clear\n", conversion_first);
    printf("x87 registers: sha256=%s FPU=clear\n", register_first);
    printf("x87 transforms: sha256=%s FPU=clear\n", transform_first);
    printf("x87 transcendentals and FFREEP: sha256=%s FPU=clear\n", transcendental_first);
#else
    (void)argc; (void)argv;
    for (unsigned i = 0; i < sizeof forms / sizeof forms[0]; ++i) {
        const uint8_t code[] = {forms[i].primary, forms[i].modrm};
        const SkrX64SystemInstruction decoded = skr_x64_decode_system(code, sizeof code, 0);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        if (code[0] == 0xd8 && (code[1] & 0xf8u) == 0xc0u) assert(decoded.opcode == SKR_X64_SYSTEM_FADD_REGISTER);
        else
#endif
        assert(decoded.opcode == SKR_X64_SYSTEM_NONE);
    }
    const uint8_t integer_forms[][2] = {
        {0xdf,0x02},{0xdb,0x02},{0xdf,0x2a},{0xdf,0x12},
        {0xdf,0x1a},{0xdb,0x12},{0xdb,0x1a},{0xdf,0x3a}
    };
    for (unsigned i = 0; i < sizeof integer_forms / sizeof integer_forms[0]; ++i)
        assert(skr_x64_decode_system(integer_forms[i], 2, 0).opcode == SKR_X64_SYSTEM_NONE);
    const uint8_t new_register_forms[][2] = {
        {0xd9,0xe5},{0xdd,0xc0},{0xd9,0xf6},{0xd9,0xf7},
        {0xd9,0xe9},{0xda,0xc1},{0xdb,0xc1},{0xd9,0xf4},{0xd9,0xfd},{0xd9,0xf5},{0xd9,0xf8},
        {0xd9,0xf0},{0xd9,0xf1},{0xd9,0xf9},{0xd9,0xf3},{0xdf,0xc0},{0xdf,0xc7}
    };
    for (unsigned i = 0; i < sizeof new_register_forms / sizeof new_register_forms[0]; ++i)
        assert(skr_x64_decode_system(new_register_forms[i], 2, 0).opcode == SKR_X64_SYSTEM_NONE);
    puts("x87 arithmetic default profile: new opcodes refused, FPU=clear");
#endif
    return 0;
}
