/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_now_supported.h"
#include "x64_system_sse_move_regression.c"
#undef main

/* G09: libXaw7.so.7.0.0 +0x24c44. The source must be read as a word. */
static const struct {
    uint8_t bytes[6];
    unsigned n, dst, src, memory;
} forms[] = {
    {{0x66,0x41,0x0f,0xaf,0x14,0x04}, 6, 2, 0, 1},
    {{0x66,0x47,0x0f,0xaf,0x14,0x0c}, 6,10, 9, 1},
    {{0x66,0x0f,0xaf,0xd1},           4, 2, 1, 0},
    {{0x66,0x41,0x0f,0xaf,0xd1},      5, 2, 9, 0},
    {{0x66,0x44,0x0f,0xaf,0xd1},      5,10, 1, 0},
    {{0x66,0x45,0x0f,0xaf,0xd1},      5,10, 9, 0},
    {{0x66,0x0f,0xaf,0xd2},           4, 2, 2, 0},
    {{0x66,0x45,0x0f,0xaf,0xd2},      5,10,10, 0}
};
#define FORM_COUNT (sizeof forms / sizeof forms[0])

static void profiles(void) {
    UsirProgram p;
    usir_program_init(&p);
    SkrX64LiftResult lift;
    for (size_t i = 0; i < FORM_COUNT; ++i) {
        const uint8_t *code = forms[i].bytes;
        const size_t n = forms[i].n;
        for (size_t length = 1; length < n; ++length) {
            usir_program_reset(&p);
            assert(skr_x64_lift_system_block(code, length, CODE_VA, 1, &p, &lift) ==
                   USIR_STATUS_UNSUPPORTED);
            assert(lift.needs_more && !lift.instruction_count && !p.instruction_count);
        }
        usir_program_reset(&p);
        assert(skr_x64_lift_system_block(code, n, CODE_VA, 1, &p, &lift) == USIR_STATUS_OK);
        assert(lift.bytes_consumed == n && lift.instruction_count == 1);
        assert(lift.memory_access.width == 2 * forms[i].memory);
        if (forms[i].memory) assert(lift.memory_access.is_read_only_alu);
        usir_program_reset(&p);
        assert(skr_x64_lift_block(code, n, CODE_VA, &p, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !p.instruction_count);
    }
    const struct { uint8_t bytes[6]; unsigned n; } rejected[] = {
        {{0xf0,0x66,0x0f,0xaf,0x11}, 5},
        {{0x66,0xf0,0x0f,0xaf,0xd1}, 5},
        {{0x64,0x66,0x0f,0xaf,0x11}, 5},
        {{0x65,0x66,0x0f,0xaf,0x11}, 5}
        /* 66 6B / 66 69 are supported since G14: x64_g14_regression.c. */
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        if (now_supported(rejected[i].bytes, rejected[i].n)) continue;
        usir_program_reset(&p);
        assert(skr_x64_lift_system_block(rejected[i].bytes, rejected[i].n, CODE_VA, 1,
                                         &p, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !p.instruction_count);
    }
    usir_program_free(&p);
}

static uint64_t word(uint64_t old, int x) {
    return (old & ~UINT64_C(0xffff)) | (uint16_t)x;
}

static void check_case(SkrX64RunMode mode, size_t i, int x, int y, unsigned seed,
                       unsigned offset, int missing) {
    const unsigned dst = forms[i].dst, src = forms[i].src;
    const uint64_t cf_of = (UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    const uint64_t undef = (UINT64_C(1) << USIR_FLAG_SIGN) | (UINT64_C(1) << USIR_FLAG_ZERO) |
        (UINT64_C(1) << USIR_FLAG_AUXILIARY) | (UINT64_C(1) << USIR_FLAG_PARITY);
    Fixture f;
    init(&f);
    SkrX64SystemState s = initial();
    s.rflags = (s.rflags & ~UINT64_C(0x801)) | (seed & 1) | ((seed & 2) << 10);
    if (!seed) s.defined_flags &= ~cf_of;
    s.registers[dst] = word(s.registers[dst], x);
    if (forms[i].memory) {
        s.registers[12] = DATA_VA;
        s.registers[src] = offset;
        f.data[offset] = (uint8_t)y;
        f.data[offset + 1] = (uint8_t)((uint16_t)y >> 8);
        pte(&f, DATA_VA, DATA_PA | PTE_P | PTE_U | PTE_NX);
        pte(&f, DATA_VA + PAGE, missing ? 0 : (DATA_PA + PAGE) | PTE_P | PTE_U | PTE_NX);
    } else if (dst != src) {
        s.registers[src] = word(s.registers[src], y);
    } else y = x;
    uint8_t memory[sizeof f.data];
    memcpy(memory, f.data, sizeof memory);
    SkrX64SystemState expected = s;
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, forms[i].bytes, forms[i].n, 0, mode, &r);
    assert(!r.mmio_accesses && !f.mmio_calls && !memcmp(memory, f.data, sizeof memory));
    assert(!(leaf(&f, DATA_VA) & PTE_D) && !(leaf(&f, DATA_VA + PAGE) & PTE_D));
    if (missing && offset == PAGE - 1) {
        assert(status == SKR_X64_RUN_INTERRUPT_FAULT && !r.instructions && s.rip == expected.rip);
        assert(r.mmu_status == SKR_X64_MMU_PAGE_FAULT && s.cr2 == DATA_VA + PAGE);
        assert(r.mmu.page_fault_error == SKR_X64_MMU_PF_USER && r.mmu.linear_address == s.cr2);
    } else {
        const int32_t result = (int32_t)x * y;
        const int overflow = result < INT16_MIN || result > INT16_MAX;
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
        assert(s.rip == WITNESS_PC + forms[i].n && s.cr2 == expected.cr2);
        if (mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks == 1);
        assert(r.memory_width == 2 * forms[i].memory);
        if (forms[i].memory) assert(r.memory_address == DATA_VA + offset);
        assert(!!(leaf(&f, DATA_VA) & PTE_A) == (int)forms[i].memory);
        assert(!!(leaf(&f, DATA_VA + PAGE) & PTE_A) == (offset == PAGE - 1));
        expected.registers[dst] = word(expected.registers[dst], result);
        expected.defined_flags = (expected.defined_flags | cf_of) & ~undef;
        /* Ignore the values of the four architecturally undefined flags only. */
        expected.rflags = (expected.rflags & ~UINT64_C(0x8d5)) | (overflow ? 0x801 : 0) |
                          (s.rflags & 0xd4);
    }
    unchanged(&s, &expected);
    assert(!memcmp(&s.fx, &expected.fx, sizeof s.fx));
}

static void suite(SkrX64RunMode mode) {
    static const int values[] = {-32768,-32767,-182,-181,-2,-1,0,1,2,181,182,32766,32767};
    for (size_t i = 0; i < FORM_COUNT; ++i) {
        for (unsigned a = 0; a < sizeof values / sizeof values[0]; ++a)
        for (unsigned b = 0; b < sizeof values / sizeof values[0]; ++b)
        for (unsigned seed = 0; seed < 4; ++seed)
            check_case(mode, i, values[a], values[b], seed, 32 + ((a + 3*b) & 15), 0);
        if (forms[i].memory) {
            check_case(mode, i, -32768, -1, 0, PAGE - 2, 1);
            check_case(mode, i, -32768, 1, 3, PAGE - 1, 0);
            check_case(mode, i, 181, 182, 2, PAGE - 1, 1);
        }
    }
}

int main(void) {
    profiles();
    suite(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        suite(SKR_X64_RUN_NATIVE);
        puts("x64 IMUL r16, r/m16 regression passed (reference + native)");
    } else puts("x64 IMUL r16, r/m16 regression passed (reference)");
    return 0;
}
