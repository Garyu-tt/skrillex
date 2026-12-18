/* SPDX-License-Identifier: GPL-3.0-or-later */
static const ArithmeticForm transform_forms[] = {
#define X87_CASE(p,m,w,c) {p,m,w,c},
#include "x64_x87_transform_opcodes.h"
#undef X87_CASE
};

static int normalized_test_exponent(const uint8_t bytes[10]) {
    uint64_t fraction = get64(bytes);
    int exponent = (bytes[8] | ((unsigned)bytes[9] << 8)) & 0x7fff;
    assert(fraction);
    if (!exponent) {
        exponent = 1;
        while (!(fraction >> 63)) { fraction <<= 1; --exponent; }
    }
    return exponent;
}

static void remainder_sample(Sha256 *hash, const ArithmeticForm *form, Test80 a, Test80 b,
    uint16_t cw, unsigned top, unsigned empty, SkrX64RunMode mode) {
    Fixture f; init(&f); f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
    SkrX64SystemState s = initial();
    s.x87.control = cw; s.x87.status = (uint16_t)(0x4700u | (top << 11));
    for (unsigned i = 0; i < 8; ++i) set_value(&s, i, edges[2 + (i & 3u)]);
    set_value(&s, top, a); set_value(&s, (top + 1u) & 7u, b);
    if (empty & 1u) s.x87.tag |= (uint16_t)(3u << (top * 2u));
    if (empty & 2u) s.x87.tag |= (uint16_t)(3u << (((top + 1u) & 7u) * 2u));
    const SkrX64SystemState before = s;
    const uint8_t code[] = {form->primary, form->modrm};
    SkrX64RunResult r; unsigned steps = 0;
    for (;;) {
        uint8_t previous[10]; memcpy(previous, s.x87.physical_registers[top], sizeof previous);
        assert(run(&f, &s, code, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == before.rip + 2 && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers) && s.rflags == before.rflags);
        assert(s.defined_flags == before.defined_flags && s.x87.control == before.x87.control);
        assert(s.fx.mxcsr == before.fx.mxcsr && !memcmp(s.fx.xmm, before.fx.xmm, sizeof s.fx.xmm));
        assert(((s.x87.status >> 11) & 7u) == top);
        assert(++steps < 2048);
        if (!(s.x87.status & 0x0400u) || (s.x87.status & 0x0080u)) break;
        if (get64(s.x87.physical_registers[top]))
            assert(normalized_test_exponent(previous) - normalized_test_exponent(s.x87.physical_registers[top]) >= 32);
        s.rip = before.rip; /* Re-execute the guest's reduction loop body. */
    }
    const unsigned exponent = (s.x87.physical_registers[top][8] |
                                (unsigned)s.x87.physical_registers[top][9] << 8) & 0x7fff;
    const unsigned mask = (s.x87.status & 0x41u) || exponent == 0x7fff ? 0xbaffu :
                          s.x87.status & 0x80u ? 0xbeffu : 0xffffu;
#if defined(__x86_64__)
    hardware_compare(form, &before, &s, 0, 0, steps > 1, mask);
#endif
    assert(s.x87.ip_offset == before.rip && !s.fx.ip_high);
    assert(s.x87.operand_offset == before.x87.operand_offset && s.fx.operand_high == before.fx.operand_high);
    assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
    hash_number(hash, (unsigned)code[0] * 256 + code[1], 2); hash_number(hash, cw, 2);
    hash_number(hash, before.x87.status, 2); hash_number(hash, before.x87.tag, 2);
    sha256_update(hash, &before.x87.physical_registers[0][0], sizeof before.x87.physical_registers);
    hash_number(hash, s.x87.status & mask, 2); hash_number(hash, s.x87.tag, 2); hash_number(hash, steps, 4);
    sha256_update(hash, &s.x87.physical_registers[0][0], sizeof s.x87.physical_registers);
    ++cases;
}

static void transform_corpus(SkrX64RunMode mode, char output[65]) {
    static const uint16_t words[] = {0x037f,0x077f,0x0b7f,0x0f7f,0x037e,0x037d,0x037b,0x0377,0x036f,0x035f,0x0340};
    static const Test80 scales[] = {
        {0,0}, {UINT64_C(0x8000000000000000),0x3fff}, {UINT64_C(0x8000000000000000),0xbfff},
        {UINT64_C(0xa000000000000000),0x4000}, {UINT64_C(0xa000000000000000),0xc000},
        {UINT64_C(0x8000000000000000),0x400e}, {UINT64_C(0x8000000000000000),0xc00e},
        {UINT64_C(0x8000000000000000),0x400f}, {UINT64_C(0x8000000000000000),0xc00f},
        {1,0}, {UINT64_C(0x8000000000000000),0x7fff}, {UINT64_C(0x8000000000000000),0xffff},
        {UINT64_C(0xc123456789abcdef),0x7fff}, {UINT64_C(0x8000000000000001),0x7fff}
    };
    Sha256 hash; sha256_init(&hash);
    for (unsigned item = 0; item < sizeof edges / sizeof edges[0]; ++item)
    for (unsigned profile = 0; profile < sizeof words / sizeof words[0]; ++profile) {
        register_sample(&hash, transform_forms, edges[item], edges[2], words[profile], item & 7u, 4, 0x4d7, mode);
        register_sample(&hash, transform_forms + 1, edges[item], scales[(item + profile) % 14],
                        words[profile], item & 7u, 0, 0x4d7, mode);
    }
    for (unsigned scale = 0; scale < sizeof scales / sizeof scales[0]; ++scale)
    for (unsigned profile = 0; profile < sizeof words / sizeof words[0]; ++profile)
        register_sample(&hash, transform_forms + 1, edges[profile & 1u ? 9 : 8], scales[scale],
                        words[profile], scale & 7u, 0, 0x4d7, mode);
    for (unsigned op = 0; op < 2; ++op)
    for (unsigned empty = 0; empty < 8; ++empty)
    for (unsigned masked = 0; masked < 2; ++masked)
        register_sample(&hash, transform_forms + op, edges[2], edges[5], 0x37eu | masked,
                        empty, empty, 0x4d7, mode);
    for (unsigned pc = 0; pc < 4; ++pc) if (pc != 1)
    for (unsigned rc = 0; rc < 4; ++rc)
    for (unsigned op = 0; op < 2; ++op)
        register_sample(&hash, transform_forms + op, edges[21], scales[3], 0x7fu | (pc << 8) | (rc << 10),
                        3, op ? 0 : 4, 0x4d7, mode);
    const unsigned masks[] = {0x3f,0x3e,0x3d,0x2f,0x1f};
    const Test80 small[] = {{UINT64_C(0xc000000000000000),0x4000},
        {UINT64_C(0xa000000000000000),0x4001}, {UINT64_C(0xe000000000000000),0x4001},
        {UINT64_C(0x8000000000000000),0x4002}, {UINT64_C(0x9000000000000000),0x4002}};
    const Test80 boundaries[][2] = {
        {{UINT64_C(0x8000000000000001),0x3fff},{UINT64_C(0x8000000000000000),0x4000}},
        {{UINT64_MAX,0x3fff},{UINT64_C(0x8000000000000000),0x4000}},
        {{UINT64_C(0x8000000000000000),0x3fff},{UINT64_C(0x8000000000000000),0x4000}},
        {{UINT64_MAX,0x403e},{UINT64_C(0x8000000000000001),0x3fff}},
        {{UINT64_MAX,0x403f},{UINT64_C(0x8000000000000001),0x3fff}}
    };
    for (unsigned op = 2; op < 4; ++op) {
        for (unsigned item = 0; item < sizeof edges / sizeof edges[0]; ++item)
        for (unsigned mask = 0; mask < sizeof masks / sizeof masks[0]; ++mask)
            remainder_sample(&hash, transform_forms + op, edges[item], edges[(item + mask * 7u) % 24],
                             0x340u | masks[mask], item & 7u, 0, mode);
        for (unsigned item = 0; item < sizeof small / sizeof small[0]; ++item)
        for (unsigned sign = 0; sign < 4; ++sign) {
            Test80 a = small[item], b = {UINT64_C(0x8000000000000000),0x4000};
            if (sign & 1u) a.exponent ^= 0x8000;
            if (sign & 2u) b.exponent ^= 0x8000;
            remainder_sample(&hash, transform_forms + op, a, b, 0x37f, item, 0, mode);
        }
        for (unsigned empty = 1; empty < 4; ++empty)
        for (unsigned masked = 0; masked < 2; ++masked)
            remainder_sample(&hash, transform_forms + op, small[2], edges[2],
                             0x37eu | masked, empty, empty, mode);
        remainder_sample(&hash, transform_forms + op, edges[9], edges[4], 0x37f, 3, 0, mode);
        remainder_sample(&hash, transform_forms + op, small[4], edges[6], 0x37f, 3, 0, mode);
        for (unsigned item = 0; item < sizeof boundaries / sizeof boundaries[0]; ++item)
            remainder_sample(&hash, transform_forms + op, boundaries[item][0], boundaries[item][1],
                             0x37f, item, 0, mode);
        for (unsigned pc = 0; pc < 4; ++pc) if (pc != 1)
        for (unsigned rc = 0; rc < 4; ++rc)
            remainder_sample(&hash, transform_forms + op, small[3], small[0],
                             0x7fu | (pc << 8) | (rc << 10), 3, 0, mode);
    }
    uint32_t digest[8]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) sprintf(output + 8 * i, "%08x", digest[i]);
    output[64] = 0;
}
