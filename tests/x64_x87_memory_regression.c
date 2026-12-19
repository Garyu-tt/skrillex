/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main preserved_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "skrillex/x87_fx64_image.h"
#include "../source/linux_direct_sha256.h"

typedef struct { uint8_t bytes[10]; } Raw80;
static unsigned long guest_cases, oracle_cases, control_cases;
static const uint8_t code32[] = {0xd9,0x02}, code64[] = {0xdd,0x02};
static const uint8_t code80[] = {0xdb,0x2a}, store80[] = {0xdb,0x3a};

static SkrX64SystemState value_state(unsigned top, unsigned full, unsigned cw,
                                     const Raw80 *value, int store) {
    SkrX64SystemState s = initial();
    s.x87.control = (uint16_t)cw;
    s.x87.status = (uint16_t)(0x4720u | (top << 11));
    s.x87.tag = full ? 0 : 0xffff;
    s.ds = 0x23;
    for (unsigned i = 0; i < 8; ++i) {
        put64(s.x87.physical_registers[i], UINT64_C(0x8000000000000000) + i);
        s.x87.physical_registers[i][8] = 0xff;
        s.x87.physical_registers[i][9] = 0x3f;
    }
    if (store) {
        memcpy(s.x87.physical_registers[top], value->bytes, 10);
        if (full) s.x87.tag |= (uint16_t)(skr_fx64_tag(value->bytes) << (2u * top));
    }
    return s;
}

#if defined(__x86_64__)
typedef struct { _Alignas(16) uint8_t bytes[512]; } NativeFx;
typedef struct { uint8_t bytes[28]; } NativeEnv;
static void native_compare(const SkrX64SystemState *before, const SkrX64SystemState *after,
                             Raw80 memory, const uint8_t *actual, unsigned width, int store) {
    NativeFx saved, input = {{0}}, output;
    NativeEnv environment;
    put64(input.bytes, (uint64_t)before->x87.control | ((uint64_t)before->x87.status << 16));
    put64(input.bytes + 24, before->fx.mxcsr);
    const unsigned top = (before->x87.status >> 11) & 7u;
    for (unsigned i = 0; i < 8; ++i) {
        if (((before->x87.tag >> (2u * i)) & 3u) != 3u) input.bytes[4] |= (uint8_t)(1u << i);
        memcpy(input.bytes + 32 + 16 * i, before->x87.physical_registers[(top + i) & 7u], 10);
    }
    memcpy(input.bytes + 160, before->fx.xmm, sizeof before->fx.xmm);
#define HARDWARE(instruction) __asm__ volatile( \
    "fxsave64 %[saved]; fxrstor64 %[input]; " instruction " %[memory]; " \
    "fxsave64 %[output]; fnstenv %[environment]; fxrstor64 %[saved]" \
    : [saved]"=m"(saved), [output]"=m"(output), [environment]"=m"(environment), [memory]"+m"(memory) \
    : [input]"m"(input) : "memory")
    if (store) { HARDWARE("fstpt"); }
    else if (width == 10) { HARDWARE("fldt"); }
    else if (width == 8) { HARDWARE("fldl"); }
    else { HARDWARE("flds"); }
#undef HARDWARE
    const unsigned status = (unsigned)skr_x87_legacy_read_le(output.bytes + 2, 2);
    const unsigned tag = (unsigned)skr_x87_legacy_read_le(environment.bytes + 8, 2);
    if (((status ^ after->x87.status) & 0xbaffu) || tag != after->x87.tag) {
        fprintf(stderr, "native mismatch width=%u store=%d cw=%04x before-sw=%04x before-tag=%04x: hardware sw=%04x tag=%04x guest sw=%04x tag=%04x\n",
                width, store, before->x87.control, before->x87.status, before->x87.tag,
                status, tag, after->x87.status, after->x87.tag);
        assert(0);
    }
    const unsigned next_top = (status >> 11) & 7u;
    for (unsigned i = 0; i < 8; ++i)
        assert(!memcmp(output.bytes + 32 + 16 * i,
                       after->x87.physical_registers[(next_top + i) & 7u], 10));
    assert(!memcmp(memory.bytes, actual, 10));
    assert(!memcmp(output.bytes + 160, before->fx.xmm, sizeof before->fx.xmm));
    assert(skr_x87_legacy_read_le(output.bytes + 24, 4) == before->fx.mxcsr);
    ++oracle_cases;
}
#endif

static void hash_u16(Sha256 *hash, unsigned value) {
    uint8_t bytes[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
    sha256_update(hash, bytes, 2);
}

static void value_case(Sha256 *hash, const Raw80 *value, unsigned width, int store,
                         unsigned top, unsigned full, unsigned cw, SkrX64RunMode mode) {
    Fixture f; init(&f);
    f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
    SkrX64SystemState s = value_state(top, full, cw, value, store);
    s.registers[2] = DATA_VA + PAGE - 5;
    Raw80 memory;
    if (store) memset(&memory, 0xa5, sizeof memory); else memory = *value;
    memcpy(f.data + PAGE - 5, memory.bytes, 10);
    const SkrX64SystemState before = s;
    const uint8_t *code = store ? store80 : width == 10 ? code80 : width == 8 ? code64 : code32;
    SkrX64RunResult r;
    assert(run(&f, &s, code, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == before.rip + 2);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(s.rflags == before.rflags && s.defined_flags == before.defined_flags);
    assert(s.x87.control == before.x87.control && s.x87.initialized == 1);
    assert(s.fx.mxcsr == before.fx.mxcsr && !memcmp(s.fx.xmm, before.fx.xmm, sizeof s.fx.xmm));
    assert(s.x87.ip_offset == before.rip && s.fx.ip_high == 0);
    assert(s.x87.ip_selector_opcode == (((uint32_t)(code[0] & 7u) << 24) |
                                       ((uint32_t)code[1] << 16) | USER_CS));
    assert(s.x87.operand_offset == before.registers[2] && !s.fx.operand_high && s.x87.operand_selector == 0x23);
    assert(!r.mmio_accesses && !f.mmio_calls);
    const uint8_t *actual = f.data + PAGE - 5;
#if defined(__x86_64__)
    native_compare(&before, &s, memory, actual, width, store);
#endif
    const int write = store && (full || (cw & 1u));
    const uint64_t ad = store ? write ? PTE_A | PTE_D : 0 : PTE_A;
    assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == ad);
    if (width > 5) assert((leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)) == ad);
    hash_u16(hash, width | ((unsigned)store << 8));
    hash_u16(hash, before.x87.control); hash_u16(hash, before.x87.status); hash_u16(hash, before.x87.tag);
    sha256_update(hash, value->bytes, 10);
    hash_u16(hash, s.x87.status & 0xbaffu); hash_u16(hash, s.x87.tag);
    sha256_update(hash, &s.x87.physical_registers[0][0], sizeof s.x87.physical_registers);
    sha256_update(hash, actual, 10);
    ++guest_cases;
}

static void corpus(SkrX64RunMode mode) {
    static const uint32_t v32[] = {0,0x80000000,0x3f800000,0xbf800000,1,0x80000001,
        0x7fffff,0x807fffff,0x800000,0x7f7fffff,0x7f800000,0xff800000,0x7fc12345,0xffc54321,0x7f800001,0xff812345};
    static const uint64_t v64[] = {0,UINT64_C(0x8000000000000000),UINT64_C(0x3ff0000000000000),UINT64_C(0xbff0000000000000),
        1,UINT64_C(0x8000000000000001),UINT64_C(0xfffffffffffff),UINT64_C(0x800fffffffffffff),
        UINT64_C(0x10000000000000),UINT64_C(0x7fefffffffffffff),UINT64_C(0x7ff0000000000000),UINT64_C(0xfff0000000000000),
        UINT64_C(0x7ff8123456789abc),UINT64_C(0xfff8abcdef123456),UINT64_C(0x7ff0000000000001),UINT64_C(0xfff0123456789abc)};
    static const struct { uint64_t significand; unsigned exponent; } v80[] = {
        {0,0},{0,0x8000},{UINT64_C(0x8000000000000000),0x3fff},{UINT64_C(0x8000000000000000),0xbfff},
        {1,0},{UINT64_MAX>>1,0},{UINT64_C(0x8000000000000000),1},{UINT64_MAX,0x7ffe},
        {UINT64_C(0x8000000000000000),0x7fff},{UINT64_C(0x8000000000000000),0xffff},
        {UINT64_C(0xc123456789abcdef),0x7fff},{UINT64_C(0x8000000000000001),0xffff},
        {UINT64_C(0x8000000000000001),0},{UINT64_C(0x0123456789abcdef),0x1234},{0,0x7fff},{1,0x7fff}};
    Sha256 hash; sha256_init(&hash);
    unsigned long first = guest_cases;
    uint64_t random = UINT64_C(0x79bcfd01234568ae);
    for (unsigned family = 0; family < 4; ++family) {
        const unsigned width = family == 0 ? 4 : family == 1 ? 8 : 10;
        for (unsigned item = 0; item < 32; ++item) {
            Raw80 value = {{0}};
            if (item < 16) {
                if (width == 4) put64(value.bytes, v32[item]);
                else if (width == 8) put64(value.bytes, v64[item]);
                else { put64(value.bytes, v80[item].significand); value.bytes[8] = (uint8_t)v80[item].exponent; value.bytes[9] = (uint8_t)(v80[item].exponent >> 8); }
            } else {
                random ^= random << 13; random ^= random >> 7; random ^= random << 17;
                put64(value.bytes, width == 4 ? (uint32_t)random : random);
                if (width == 10) { value.bytes[8] = (uint8_t)(random >> 15); value.bytes[9] = (uint8_t)(random >> 43); }
            }
            for (unsigned top = 0; top < 8; ++top)
                for (unsigned full = 0; full < 2; ++full)
                    for (unsigned masks = 0; masks < 4; ++masks)
                        value_case(&hash, &value, width, family == 3, top, full, 0x37f ^ masks, mode);
            if (item < 16) for (unsigned pc = 0; pc < 4; ++pc) if (pc != 1)
                for (unsigned rc = 0; rc < 4; ++rc)
                    value_case(&hash, &value, width, family == 3, (pc + rc) & 7u,
                               family == 3, (0x7fu | (pc << 8) | (rc << 10)), mode);
        }
    }
    uint32_t digest[8]; sha256_finish(&hash, digest);
    static const uint32_t expected[8] = {0xba72b977,0x64968f66,0x63214140,0xef032824,
        0x1e9bca25,0x6c73fc8d,0x3f80c62d,0xc1785d56};
    assert(!memcmp(digest, expected, sizeof expected));
    printf("x87 memory value corpus %s PASS cases=%lu native-oracle=%lu sha256=",
           mode == SKR_X64_RUN_NATIVE ? "native" : "reference", guest_cases - first, oracle_cases);
    for (unsigned i = 0; i < 8; ++i) printf("%08" PRIx32, digest[i]);
    puts("");
}

#include "x64_x87_memory_controls.h"

int main(void) {
    uint32_t empty_hash[8]; sha256((const uint8_t *)"", 0, empty_hash);
    assert(empty_hash[0] == 0xe3b0c442 && empty_hash[7] == 0x7852b855);
    corpus(SKR_X64_RUN_REFERENCE);
    controls(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        corpus(SKR_X64_RUN_NATIVE); controls(SKR_X64_RUN_NATIVE);
    }
    SkrX64MmuConfig paging = {.physical_address_bits = 48};
    assert(!(skr_x64_cpuid(&paging,1,0).edx & 1u));
    return 0;
}
#else
int main(void) {
    const uint8_t forms[][2] = {{0xd9,0x02},{0xdd,0x02},{0xdb,0x2a},{0xdb,0x3a}};
    for (unsigned i = 0; i < sizeof forms / sizeof forms[0]; ++i)
        assert(skr_x64_decode_system(forms[i],2,0).opcode == SKR_X64_SYSTEM_NONE);
    SkrX64MmuConfig paging = {.physical_address_bits = 48};
    assert(!(skr_x64_cpuid(&paging,1,0).edx & 1u));
    puts("x87 memory value diagnostic default-disabled PASS; CPUID.FPU absent");
    return 0;
}
#endif
