/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

/* G08, stock libXcursor.so.1.0.2 +0x71d4: D2 C0 (ROL AL, CL).
 * Use the system fixture for paging and full register/flag checks. */
static void check_byte(unsigned form, unsigned right, unsigned opcode,
                       unsigned raw, unsigned seed, SkrX64RunMode mode) {
    const unsigned rex = form >= 8;
    const unsigned index = rex ? form - 8 : form;
    const unsigned high = !rex && index >= 4;
    const unsigned reg = high ? index - 4 : index;
    const unsigned shift = high ? 8 : 0;
    uint8_t code[4];
    unsigned n = 0;
    if (rex) code[n++] = (uint8_t)(0x40 | (index >> 3) | (seed ? 0x0e : 0));
    code[n++] = (uint8_t)opcode;
    code[n++] = (uint8_t)(0xc0 | (right << 3) | (index & 7));
    if (opcode == 0xc0) code[n++] = (uint8_t)raw;
    Fixture f;
    init(&f);
    SkrX64SystemState s = initial();
    const uint64_t cf = UINT64_C(1) << USIR_FLAG_CARRY;
    const uint64_t of = UINT64_C(1) << USIR_FLAG_OVERFLOW;
    s.rflags = seed ? 0xcd7 : 2;
    if (!seed && (raw & 32)) s.defined_flags &= ~(cf | of);
    s.registers[reg] ^= seed ? UINT64_C(0xb2a1ff01a1fbfbb3) : UINT64_C(0xfdeac01832a940b3);
    if (opcode == 0xd2)
        s.registers[1] = (s.registers[1] & ~UINT64_C(255)) | raw;
    SkrX64SystemState expected = s;
    const unsigned count = raw & 31;
    const unsigned input = (unsigned)(s.registers[reg] >> shift) & 255;
    unsigned result = input;
    /* Independent one-bit recurrence, including full rotations. */
    for (unsigned j = 0; j < count; ++j)
        result = right ? (result >> 1) | ((result & 1) << 7)
                       : ((result << 1) & 255) | (result >> 7);
    expected.registers[reg] = (s.registers[reg] & ~(UINT64_C(255) << shift)) |
                              ((uint64_t)result << shift);
    if (count) {
        expected.rflags &= ~UINT64_C(0x801);
        expected.rflags |= right ? result >> 7 : result & 1;
        expected.defined_flags |= cf;
        if (count == 1) {
            expected.defined_flags |= of;
            expected.rflags |= (uint64_t)((input ^ result) >> 7) << 11;
        } else {
            expected.defined_flags &= ~of;
        }
    }
    SkrX64RunResult r;
    assert(run(&f, &s, code, n, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && s.rip == WITNESS_PC + n);
    assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && s.cr2 == expected.cr2);
    unchanged(&s, &expected);
}

static void byte_suite(SkrX64RunMode mode) {
    unsigned cases = 0;
    for (unsigned form = 0; form < 24; ++form)
    for (unsigned right = 0; right < 2; ++right)
    for (unsigned seed = 0; seed < 2; ++seed) {
        for (unsigned j = 0; j < 64; ++j) {
            check_byte(form, right, 0xd2, j < 32 ? j : 192 + j, seed, mode);
            ++cases;
        }
        for (unsigned j = 0; j < 32; ++j) {
            check_byte(form, right, 0xc0, j + 224 * seed, seed, mode);
            ++cases;
        }
        check_byte(form, right, 0xd0, 1, seed, mode);
        ++cases;
    }
    assert(cases == 9312);
    printf("Byte rotate %s PASS cases=%u\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "USIR", cases);
}

static void check_profiles(void) {
    static const uint8_t bytes[][3] = {{0xd2, 0xc0}, {0xd0, 0xc8}, {0xc0, 0xc8, 6}};
    UsirProgram program;
    usir_program_init(&program);
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned n = i == 2 ? 3 : 2;
        const uint8_t *code = bytes[i];
        SkrX64LiftResult lift;
        usir_program_reset(&program);
        assert(skr_x64_lift_system_block(code, n - 1, CODE_VA, 1, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
        usir_program_reset(&program);
        assert(skr_x64_lift_system_block(code, n, CODE_VA, 1, &program, &lift) == USIR_STATUS_OK);
        assert(lift.bytes_consumed == n && lift.instruction_count == 1 && !lift.memory_access.width);
        usir_program_reset(&program);
        assert(skr_x64_lift_block(code, n, CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

int main(void) {
    check_profiles();
    byte_suite(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        byte_suite(SKR_X64_RUN_NATIVE);
    return 0;
}
