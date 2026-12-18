/* SPDX-License-Identifier: GPL-3.0-or-later */
static const ArithmeticForm conversion_forms[] = {
#define X87_CASE(p, m, w, c) {p,m,w,c},
#include "x64_x87_conversion_opcodes.h"
#undef X87_CASE
};

static void conversion_sample(Sha256 *hash, const ArithmeticForm *form, Test80 value,
    uint64_t bits, uint16_t cw, unsigned top, unsigned stack_fault, SkrX64RunMode mode) {
    Fixture f; init(&f); f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
    SkrX64SystemState s = initial();
    const unsigned group = (form->modrm >> 3) & 7u;
    const unsigned load = group == 0 || group == 5;
    s.x87.control = cw;
    s.x87.status = (uint16_t)(0x4700u | (top << 11) | (cw & 0x21u));
    for (unsigned i = 0; i < 8; ++i) set_value(&s, i, edges[2 + (i & 3u)]);
    set_value(&s, top, value);
    if (load && !stack_fault) s.x87.tag |= (uint16_t)(3u << (2u * ((top + 7u) & 7u)));
    if (!load && stack_fault) s.x87.tag |= (uint16_t)(3u << (2u * top));
    s.registers[2] = DATA_VA + PAGE - 1;
    s.ds = 0x23;
    put64(f.data + PAGE - 1, bits);
    const SkrX64SystemState before = s;
    const uint8_t code[] = {form->primary, form->modrm};
    SkrX64RunResult r;
    assert(run(&f, &s, code, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == before.rip + 2 && !r.mmio_accesses && !f.mmio_calls);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers) && s.rflags == before.rflags);
    assert(s.defined_flags == before.defined_flags && s.x87.control == before.x87.control);
    assert(!memcmp(s.fx.xmm, before.fx.xmm, sizeof s.fx.xmm) && s.fx.mxcsr == before.fx.mxcsr);
    assert(s.x87.ip_offset == before.rip && !s.fx.ip_high);
    assert(s.x87.ip_selector_opcode == (((uint32_t)(code[0] & 7u) << 24) | ((uint32_t)code[1] << 16) | USER_CS));
    assert(s.x87.operand_offset == before.registers[2] && !s.fx.operand_high && s.x87.operand_selector == before.ds);
    const uint64_t memory = get64(f.data + PAGE - 1);
#if defined(__x86_64__)
    hardware_compare(form, &before, &s, bits, memory, 0, 0);
#endif
    const unsigned blocked = (s.x87.status & ~cw & (load ? 1u : 0x1fu)) != 0;
    const uint64_t ad = load ? PTE_A : blocked ? 0 : PTE_A | PTE_D;
    assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == ad);
    assert((leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)) == ad);
    hash_number(hash, (unsigned)code[0] * 256 + code[1], 2); hash_number(hash, cw, 2);
    hash_number(hash, before.x87.status, 2); hash_number(hash, before.x87.tag, 2);
    sha256_update(hash, &before.x87.physical_registers[0][0], sizeof before.x87.physical_registers);
    hash_number(hash, bits, 8); hash_number(hash, s.x87.status & 0xbaffu, 2);
    hash_number(hash, s.x87.tag, 2); hash_number(hash, memory, 8);
    sha256_update(hash, &s.x87.physical_registers[0][0], sizeof s.x87.physical_registers);
    ++cases;
}

static void conversion_corpus(SkrX64RunMode mode, char output[65]) {
    static const uint16_t words[] = {0x037f,0x077f,0x0b7f,0x0f7f,0x037e,0x0377,0x036f,0x035f,0x0340};
    static const uint64_t integers[] = {0,1,UINT64_MAX,0x7fff,0x8000,0x7fffffff,
        0x80000000,UINT64_C(0x7fffffffffffffff),UINT64_C(0x8000000000000000)};
    Sha256 hash; sha256_init(&hash);
    for (unsigned op = 0; op < sizeof conversion_forms / sizeof conversion_forms[0]; ++op) {
        const unsigned load = op < 3;
        for (unsigned item = 0; item < (load ? sizeof integers / sizeof integers[0] : sizeof edges / sizeof edges[0]); ++item)
        for (unsigned profile = 0; profile < sizeof words / sizeof words[0]; ++profile)
            conversion_sample(&hash, conversion_forms + op, edges[item % 24],
                load ? integers[item] : UINT64_C(0xa6b7c8d9eafb1021), words[profile], (item + profile) & 7u, 0, mode);
        conversion_sample(&hash, conversion_forms + op, edges[2], 1, 0x037f, 0, 1, mode);
        conversion_sample(&hash, conversion_forms + op, edges[2], 1, 0x037e, 7, 1, mode);
    }
    /* A rejected split-page store cannot mutate its first bytes or x87. */
    for (unsigned op = 0; op < sizeof conversion_forms / sizeof conversion_forms[0]; ++op) {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        s.registers[2] = DATA_VA + PAGE - 1;
        pte(&f, DATA_VA + PAGE, 0);
        const SkrX64SystemState before = s;
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        const uint8_t code[] = {conversion_forms[op].primary, conversion_forms[op].modrm};
        SkrX64RunResult r;
        assert(run(&f, &s, code, 2, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(s.cr2 == DATA_VA + PAGE && !r.instructions && s.rip == before.rip);
        assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_USER | (op < 3 ? 0 : SKR_X64_MMU_PF_WRITE)));
        no_fp_change(&s, &before);
        assert(!memcmp(memory, f.data, sizeof memory));
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && !f.mmio_calls);
        ++controls;
    }
    uint32_t digest[8]; sha256_finish(&hash, digest);
    for (unsigned i = 0; i < 8; ++i) sprintf(output + 8 * i, "%08x", digest[i]);
    output[64] = 0;
}
