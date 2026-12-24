/* SPDX-License-Identifier: GPL-3.0-or-later */
static const ArithmeticForm register_forms[] = {
#define X87_CASE(p,m,w,c) {p,m,w,c},
#include "x64_x87_register_opcodes.h"
#undef X87_CASE
};

static void register_sample(Sha256 *hash, const ArithmeticForm *form, Test80 a, Test80 b,
    uint16_t cw, unsigned top, unsigned empty, uint64_t flags, SkrX64RunMode mode) {
    Fixture f; init(&f); f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
    SkrX64SystemState s = initial();
    s.rflags = flags;
    s.x87.control = cw;
    s.x87.status = (uint16_t)(0x4700u | (top << 11) | (cw & 0x21u));
    for (unsigned i = 0; i < 8; ++i) set_value(&s, i, edges[2 + (i & 3u)]);
    const unsigned binary_transform = form->primary == 0xd9 &&
        (form->modrm == 0xfd || form->modrm == 0xf5 || form->modrm == 0xf8 ||
         form->modrm == 0xf1 || form->modrm == 0xf9 || form->modrm == 0xf3);
    const unsigned other = (top + (binary_transform ? 1u : form->modrm & 7u)) & 7u, destination = (top + 7u) & 7u;
    set_value(&s, top, a); if (other != top) set_value(&s, other, b);
    if (empty & 1u) s.x87.tag |= (uint16_t)(3u << (top * 2u));
    if (empty & 2u) s.x87.tag |= (uint16_t)(3u << (other * 2u));
    if (empty & 4u) s.x87.tag |= (uint16_t)(3u << (destination * 2u));
    const SkrX64SystemState before = s;
    const uint8_t code[] = {form->primary, form->modrm};
    SkrX64RunResult r;
    assert(run(&f, &s, code, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == before.rip + 2 && !r.mmio_accesses && !f.mmio_calls);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers) && s.rflags == before.rflags);
    assert(s.defined_flags == before.defined_flags && s.x87.control == before.x87.control);
    assert(s.fx.mxcsr == before.fx.mxcsr && !memcmp(s.fx.xmm, before.fx.xmm, sizeof s.fx.xmm));
    assert(s.x87.ip_offset == before.rip && !s.fx.ip_high);
    assert(s.x87.operand_offset == before.x87.operand_offset && s.x87.operand_selector == before.x87.operand_selector);
    assert(s.fx.operand_high == before.fx.operand_high);
    assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
#if defined(__x86_64__)
    hardware_compare(form, &before, &s, 0, 0, 0, 0);
#endif
    hash_number(hash, (unsigned)code[0] * 256 + code[1], 2); hash_number(hash, cw, 2);
    hash_number(hash, before.x87.status, 2); hash_number(hash, before.x87.tag, 2); hash_number(hash, flags, 8);
    sha256_update(hash, &before.x87.physical_registers[0][0], sizeof before.x87.physical_registers);
    hash_number(hash, s.x87.status & (form->compare == 3 ? 0xffffu : 0xbaffu), 2);
    hash_number(hash, s.x87.tag, 2);
    sha256_update(hash, &s.x87.physical_registers[0][0], sizeof s.x87.physical_registers);
    ++cases;
}

static void register_corpus(SkrX64RunMode mode, char output[65]) {
    Sha256 hash; sha256_init(&hash);
    for (unsigned op = 0; op < 7; ++op)
    for (unsigned rc = 0; rc < 4; ++rc)
    for (unsigned pc = 0; pc < 4; ++pc) {
        const uint16_t cw = (uint16_t)(0x7fu | (pc << 8) | (rc << 10));
        register_sample(&hash, register_forms + op, edges[2], edges[5], cw, (rc + pc) & 7u, 4, 0x4d7, mode);
    }
    for (unsigned op = 0; op < 7; ++op)
    for (unsigned masked = 0; masked < 2; ++masked)
        register_sample(&hash, register_forms + op, edges[2], edges[5], 0x37eu | masked,
                        masked ? 7 : 0, 0, 0x4d7, mode);
    for (unsigned value = 0; value < sizeof edges / sizeof edges[0]; ++value)
    for (unsigned empty = 0; empty < 2; ++empty)
        register_sample(&hash, register_forms + 7, edges[value], edges[5], 0x37f,
                        value & 7u, empty, 0x4d7, mode);
    for (unsigned op = 8; op < sizeof register_forms / sizeof register_forms[0]; ++op)
    for (unsigned top = 0; top < 8; ++top)
        register_sample(&hash, register_forms + op, edges[(op + top) % 24], edges[5],
                        0x37f, top, top & 3u, 0x4d7, mode);
    /* Representative stack aliases (ST0/ST1/ST7), both invalid masks,
     * full/empty combinations, and taken/untaken conditional moves. */
    for (unsigned op = 19; op < sizeof register_forms / sizeof register_forms[0]; ++op) {
        const unsigned index = register_forms[op].modrm & 7u;
        if (index != 0 && index != 1 && index != 7) continue;
        for (unsigned empty = 0; empty < 8; ++empty)
        for (unsigned masked = 0; masked < 2; ++masked)
        for (unsigned condition = 0; condition < 2; ++condition)
            register_sample(&hash, register_forms + op, edges[15], edges[18], 0x37eu | masked,
                            (op + empty) & 7u, empty, condition ? 0x4d7 : 0x492, mode);
    }
    /* BE/NBE use the OR of CF/ZF; parity must remain an independent input. */
    for (unsigned op = 19; op < sizeof register_forms / sizeof register_forms[0]; ++op) {
        if (register_forms[op].primary != 0xda && register_forms[op].primary != 0xdb) continue;
        for (unsigned condition = 0; condition < 8; ++condition) {
            const uint64_t flags = 0x492u | (condition & 1u) | ((condition & 2u) << 5) | (condition & 4u);
            register_sample(&hash, register_forms + op, edges[3], edges[4], 0x37f,
                            condition, 0, flags, mode);
        }
    }
    uint32_t digest[8]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) sprintf(output + 8 * i, "%08x", digest[i]);
    output[64] = 0;
}
