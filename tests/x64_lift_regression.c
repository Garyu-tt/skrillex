/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../source/x64_lift_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define FLAG(flag) (UINT64_C(1) << USIR_FLAG_##flag)
#define ALL_FLAGS ((UINT64_C(1) << USIR_FLAG_COUNT) - 1)

static void check_immediate_moves(UsirProgram *program) {
    const uint64_t pc = UINT64_C(0x0000000140001000);
    const uint64_t value = UINT64_C(0xfedcba9876543210);
    const uint64_t initial = UINT64_C(0xfeedfaceffffffff);
    for (unsigned index = 0; index < 16; ++index) {
        uint8_t code[] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xc3};
        code[0] |= (uint8_t)(index >> 3);
        code[1] |= (uint8_t)(index & 7);
        for (unsigned byte = 0; byte < 8; ++byte)
            code[2 + byte] = (uint8_t)(value >> (byte * 8));
        SkrX64LiftResult result;
        assert(skr_x64_lift_block(code, sizeof code, pc, program, &result) ==
               USIR_STATUS_OK);
        assert(result.end == SKR_X64_LIFT_RETURN && result.bytes_consumed == sizeof code);
        assert(result.instruction_count == 2 && result.stop_offset == 10 &&
               result.stop_opcode == 0xc3 && result.branch_pc == pc + sizeof code);
        UsirMachine machine = {.flags = ALL_FLAGS, .defined_flags = ALL_FLAGS};
        for (unsigned reg = 0; reg < 32; ++reg) machine.registers[reg] = initial;
        assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
        assert(machine.exited && machine.next_pc == pc + sizeof code);
        assert(machine.flags == ALL_FLAGS && machine.defined_flags == ALL_FLAGS);
        for (unsigned reg = 0; reg < 32; ++reg)
            assert(machine.registers[reg] == (reg == index ? value : initial));
    }

    static const uint8_t width_cases[] = {
        0xb8, 0x78, 0x56, 0x34, 0xf2,       /* mov eax, 0xf2345678 */
        0x41, 0xb8, 1, 0, 0, 0,           /* mov r8d, 1 */
        0x49, 0xc7, 0xc7, 0, 0, 0, 0x80,  /* mov r15, -2147483648 */
        0x45, 0x89, 0xc1,                  /* mov r9d, r8d */
        0x4d, 0x8b, 0xf7,                  /* mov r14, r15 */
        0xc3
    };
    SkrX64LiftResult result;
    assert(skr_x64_lift_block(width_cases, sizeof width_cases, pc, program, &result) ==
           USIR_STATUS_OK);
    UsirMachine machine = {.flags = FLAG(DIRECTION), .defined_flags = ALL_FLAGS};
    for (unsigned reg = 0; reg < 32; ++reg) machine.registers[reg] = initial;
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(result.instruction_count == 6 && result.end == SKR_X64_LIFT_RETURN);
    assert(machine.registers[0] == UINT64_C(0xf2345678));
    assert(machine.registers[8] == 1 && machine.registers[9] == 1);
    assert(machine.registers[14] == UINT64_C(0xffffffff80000000));
    assert(machine.registers[15] == UINT64_C(0xffffffff80000000));
    assert(machine.registers[4] == initial && machine.flags == FLAG(DIRECTION));
}

static void check_register_moves(UsirProgram *program) {
    uint64_t initial[16];
    for (unsigned index = 0; index < 16; ++index)
        initial[index] = UINT64_C(0xfeedfaceffffffff) - index;
    for (unsigned width = 32; width <= 64; width += 32) {
        for (unsigned destination = 0; destination < 16; ++destination) {
            for (unsigned source = 0; source < 16; ++source) {
                for (unsigned direction = 0; direction < 2; ++direction) {
                    unsigned reg = direction ? destination : source;
                    unsigned rm = direction ? source : destination;
                    unsigned rex = (width == 64 ? 8u : 0u) |
                                   ((reg >> 3) << 2) | (rm >> 3);
                    uint8_t code[] = {0x40, direction ? 0x8b : 0x89, 0xc0};
                    code[0] |= (uint8_t)rex;
                    code[2] |= (uint8_t)(((reg & 7) << 3) | (rm & 7));
                    const unsigned offset = !rex;
                    assert(skr_x64_lift_block(code + offset, sizeof code - offset,
                                              0, program, NULL) == USIR_STATUS_OK);
                    UsirMachine machine = {.flags = ALL_FLAGS, .defined_flags = ALL_FLAGS};
                    memcpy(machine.registers, initial, sizeof initial);
                    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
                    assert(machine.flags == ALL_FLAGS && machine.defined_flags == ALL_FLAGS);
                    uint64_t value = width == 64 ? initial[source] : (uint32_t)initial[source];
                    for (unsigned index = 0; index < 16; ++index)
                        assert(machine.registers[index] ==
                               (index == destination ? value : initial[index]));
                }
            }
        }
    }
}

typedef enum AluKind {
    ADD,
    SUB,
    AND,
    OR,
    XOR
} AluKind;

typedef struct AluExpected {
    uint64_t result;
    uint64_t flags;
    uint64_t defined;
} AluExpected;

static AluExpected oracle(AluKind kind, unsigned width, uint64_t left, uint64_t right) {
    const uint64_t mask = width == 64 ? UINT64_MAX : UINT32_MAX;
    const uint64_t sign = UINT64_C(1) << (width - 1);
    left &= mask;
    right &= mask;
    AluExpected expected = {.flags = FLAG(DIRECTION), .defined = ALL_FLAGS};
    switch (kind) {
    case ADD:
        expected.result = (left + right) & mask;
        if (expected.result < left) expected.flags |= FLAG(CARRY);
        if ((left & 15) + (right & 15) >= 16) expected.flags |= FLAG(AUXILIARY);
        if ((left >= sign) == (right >= sign) &&
            (left >= sign) != (expected.result >= sign))
            expected.flags |= FLAG(OVERFLOW);
        break;
    case SUB:
        expected.result = (left - right) & mask;
        if (left < right) expected.flags |= FLAG(CARRY);
        if ((left & 15) < (right & 15)) expected.flags |= FLAG(AUXILIARY);
        if ((left >= sign) != (right >= sign) &&
            (left >= sign) != (expected.result >= sign))
            expected.flags |= FLAG(OVERFLOW);
        break;
    case AND: expected.result = left & right; break;
    case OR: expected.result = left | right; break;
    case XOR: expected.result = left ^ right; break;
    }
    if (kind != ADD && kind != SUB) expected.defined &= ~FLAG(AUXILIARY);
    if (!expected.result) expected.flags |= FLAG(ZERO);
    if (expected.result >= sign) expected.flags |= FLAG(SIGN);
    unsigned set_bits = 0;
    for (unsigned bit = 0; bit < 8; ++bit)
        if (expected.result & (UINT64_C(1) << bit)) ++set_bits;
    if (!(set_bits % 2)) expected.flags |= FLAG(PARITY);
    return expected;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* Compare the portable oracle with actual integer flags on an Intel64 host.
 * The balanced LEAs place PUSHFQ below the SysV red zone without changing RFLAGS.
 */
#define RUN_NATIVE_CASE(kind_name, operation, result, input, flags)           \
    case kind_name:                                                           \
        __asm__ volatile ("leaq -128(%%rsp), %%rsp\n\t" operation " %2, %0\n\t" \
                          "pushfq\n\tpopq %1\n\tleaq 128(%%rsp), %%rsp"         \
                          : "+r"(result), "=&r"(flags)                        \
                          : "r"(input) : "cc", "memory");                     \
        break

#define RUN_NATIVE_SWITCH(suffix, kind, result, input, flags)   \
    switch (kind) {                                              \
    RUN_NATIVE_CASE(ADD, "add" suffix, result, input, flags);     \
    RUN_NATIVE_CASE(SUB, "sub" suffix, result, input, flags);     \
    RUN_NATIVE_CASE(AND, "and" suffix, result, input, flags);     \
    RUN_NATIVE_CASE(OR, "or" suffix, result, input, flags);       \
    RUN_NATIVE_CASE(XOR, "xor" suffix, result, input, flags);     \
    }

static void check_hardware(AluKind kind, unsigned width, uint64_t left, uint64_t right,
                           AluExpected expected) {
    uint64_t rflags = 0;
    if (width == 64) {
        RUN_NATIVE_SWITCH("q", kind, left, right, rflags);
    } else {
        uint32_t result32 = (uint32_t)left;
        RUN_NATIVE_SWITCH("l", kind, result32, (uint32_t)right, rflags);
        left = result32;
    }
    assert(left == expected.result);
    static const unsigned host_bits[] = {0, 2, 4, 6, 7, 11};
    for (unsigned flag = 0; flag < sizeof host_bits / sizeof host_bits[0]; ++flag) {
        if (!(expected.defined & (UINT64_C(1) << flag))) continue;
        assert(((rflags >> host_bits[flag]) & 1) == ((expected.flags >> flag) & 1));
    }
}
#endif

static void check_alu(UsirProgram *program) {
    static const uint8_t encodings[][2] = {
        [ADD] = {0x01, 0x03}, [SUB] = {0x29, 0x2b}, [AND] = {0x21, 0x23},
        [OR] = {0x09, 0x0b}, [XOR] = {0x31, 0x33}
    };
    static const uint64_t operands[] = {
        0, 1, 15, 16, UINT32_MAX, UINT64_MAX, UINT64_C(0x8000000000000000),
        UINT64_C(0x7fffffffffffffff), UINT64_C(0x80000000), UINT64_C(0x7fffffff),
        UINT64_C(0xaaaaaaaa55555555)
    };
    const uint64_t pc = UINT64_C(0x0000000140000010);
    for (unsigned width = 32; width <= 64; width += 32) {
        for (unsigned kind = ADD; kind <= XOR; ++kind) {
            for (unsigned direction = 0; direction < 2; ++direction) {
                uint8_t code[] = {width == 64 ? 0x4d : 0x45, encodings[kind][direction],
                                  direction ? 0xd7 : 0xfa, 0xc3};
                SkrX64LiftResult result;
                assert(skr_x64_lift_block(code, sizeof code, pc, program, &result) ==
                       USIR_STATUS_OK);
                assert(result.instruction_count == 2 && result.end == SKR_X64_LIFT_RETURN);
                for (size_t i = 0; i < sizeof operands / sizeof operands[0]; ++i) {
                    for (size_t j = 0; j < sizeof operands / sizeof operands[0]; ++j) {
                        UsirMachine machine = {.flags = ALL_FLAGS, .defined_flags = ALL_FLAGS};
                        machine.registers[10] = operands[i];
                        machine.registers[15] = operands[j];
                        AluExpected expected = oracle((AluKind)kind, width, operands[i],
                                                      operands[j]);
                        assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
                        assert(machine.registers[10] == expected.result);
                        assert(machine.registers[15] == operands[j]);
                        assert(machine.defined_flags == expected.defined);
                        assert((machine.flags & machine.defined_flags) == expected.flags);
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
                        check_hardware((AluKind)kind, width, operands[i], operands[j], expected);
#endif
                    }
                }
            }
        }
    }

    static const uint8_t alias[] = {0x4d, 0x31, 0xf6}; /* xor r14, r14 */
    assert(skr_x64_lift_block(alias, sizeof alias, pc, program, NULL) == USIR_STATUS_OK);
    UsirMachine machine = {.flags = ALL_FLAGS, .defined_flags = ALL_FLAGS};
    machine.registers[14] = UINT64_MAX;
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[14] == 0);
    assert(machine.defined_flags == (ALL_FLAGS & ~FLAG(AUXILIARY)));
    assert((machine.flags & machine.defined_flags) ==
           (FLAG(DIRECTION) | FLAG(ZERO) | FLAG(PARITY)));
}

static void check_dispatch(UsirProgram *program) {
    const uint64_t pc = UINT64_C(0xffff800180001234);
    static const uint8_t short_jump[] = {0x90, 0xeb, 0xfc, 0xc3};
    SkrX64LiftResult result;
    assert(skr_x64_lift_block(short_jump, sizeof short_jump, pc, program, &result) ==
           USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_DIRECT_BRANCH && result.instruction_count == 2 &&
           result.bytes_consumed == 3 && result.stop_offset == 1 && result.stop_opcode == 0xeb);
    assert(result.branch_pc == pc - 1 && result.fallthrough_pc == pc + 3);
    UsirMachine machine = {0};
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.next_pc == pc - 1);

    static const uint8_t near_jump[] = {0xe9, 0, 0, 0, 0x80};
    assert(skr_x64_lift_block(near_jump, sizeof near_jump, pc, program, &result) ==
           USIR_STATUS_OK);
    assert(result.branch_pc == pc + 5 - UINT64_C(0x80000000));
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.next_pc == result.branch_pc);

    uint8_t nops[SKR_X64_MAX_BLOCK_INSTRUCTIONS + 1];
    memset(nops, 0x90, sizeof nops);
    assert(skr_x64_lift_block(nops, sizeof nops, pc, program, &result) == USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_INSTRUCTION_LIMIT &&
           result.instruction_count == SKR_X64_MAX_BLOCK_INSTRUCTIONS &&
           result.stop_offset == SKR_X64_MAX_BLOCK_INSTRUCTIONS &&
           result.stop_opcode == 0x90 && result.branch_pc == pc + result.bytes_consumed);
    assert(skr_x64_lift_block(nops, 1, pc, program, &result) == USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_INPUT_END &&
           result.stop_offset == 1 && result.stop_opcode == 0);
}

static int expected_condition(unsigned condition, uint64_t flags) {
    int carry = !!(flags & FLAG(CARRY));
    int parity = !!(flags & FLAG(PARITY));
    int zero = !!(flags & FLAG(ZERO));
    int sign = !!(flags & FLAG(SIGN));
    int overflow = !!(flags & FLAG(OVERFLOW));
    switch (condition) {
    case 0: return overflow;
    case 1: return !overflow;
    case 2: return carry;
    case 3: return !carry;
    case 4: return zero;
    case 5: return !zero;
    case 6: return carry || zero;
    case 7: return !carry && !zero;
    case 8: return sign;
    case 9: return !sign;
    case 10: return parity;
    case 11: return !parity;
    case 12: return sign != overflow;
    case 13: return sign == overflow;
    case 14: return zero || sign != overflow;
    case 15: return !zero && sign == overflow;
    default: return 0;
    }
}

static void check_conditional_dispatch(UsirProgram *program) {
    static const uint64_t used_flags[] = {
        FLAG(OVERFLOW), FLAG(CARRY), FLAG(ZERO), FLAG(CARRY) | FLAG(ZERO),
        FLAG(SIGN), FLAG(PARITY), FLAG(SIGN) | FLAG(OVERFLOW),
        FLAG(SIGN) | FLAG(OVERFLOW) | FLAG(ZERO)
    };
    const uint64_t pc = UINT64_C(0x0000000180000005);
    for (unsigned condition = 0; condition < 16; ++condition) {
        uint8_t short_code[] = {(uint8_t)(0x70u | condition), 0x7f, 0xc3};
        uint8_t near_code[] = {0x0f, (uint8_t)(0x80u | condition), 0, 0, 0, 0x80, 0xc3};
        for (unsigned near = 0; near < 2; ++near) {
            const uint8_t *code = near ? near_code : short_code;
            size_t length = near ? sizeof near_code : sizeof short_code;
            uint64_t fallthrough = pc + length - 1;
            uint64_t target = near ? fallthrough - UINT64_C(0x80000000)
                                   : fallthrough + UINT64_C(0x7f);
            SkrX64LiftResult result;
            assert(skr_x64_lift_block(code, length, pc, program, &result) ==
                   USIR_STATUS_OK);
            assert(result.end == SKR_X64_LIFT_CONDITIONAL_BRANCH &&
                   result.instruction_count == 1 && result.bytes_consumed == length - 1 &&
                   result.stop_offset == 0 && result.stop_opcode == code[0] &&
                   result.fallthrough_pc == fallthrough && result.branch_pc == target);
            for (uint64_t flags = 0; flags <= ALL_FLAGS; ++flags) {
                UsirMachine machine = {.flags = flags, .defined_flags = ALL_FLAGS};
                assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
                assert(machine.exited && machine.flags == flags &&
                       machine.defined_flags == ALL_FLAGS);
                assert(machine.next_pc == (expected_condition(condition, flags)
                                               ? target : fallthrough));
            }
            for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag) {
                /* Check reads even when an earlier true flag alone fixes the outcome. */
                uint64_t missing = UINT64_C(1) << flag;
                UsirMachine machine = {.flags = ALL_FLAGS, .defined_flags = ALL_FLAGS & ~missing};
                UsirStatus status = used_flags[condition >> 1] & missing
                                        ? USIR_STATUS_UNDEFINED_VALUE : USIR_STATUS_OK;
                assert(usir_execute(program, &machine, NULL) == status);
                assert(machine.exited == (status == USIR_STATUS_OK));
            }
        }
    }
}

static void check_memory_moves(UsirProgram *program) {
    const uint64_t pc = UINT64_C(0x140000003);
    const uint64_t value = UINT64_C(0x1122334455667788);
    const unsigned absent = SKR_X64_NO_ADDRESS_REGISTER;
    const struct {
        uint8_t bytes[8];
        size_t size;
        unsigned reg, base, index, shift, store;
        uint64_t displacement, base_value, index_value, address;
    } cases[] = {
        /* mov r11,[rip - 11] */
        {{0x4c, 0x8b, 0x1d, 0xf5, 0xff, 0xff, 0xff}, 7,
         11, absent, absent, 0, 0, pc - 4, 0, 0, pc - 4},
        /* REX.B does not replace the raw RIP-relative ModR/M field. */
        {{0x4d, 0x8b, 0x05, 0x10, 0, 0, 0}, 7,
         8, absent, absent, 0, 0, pc + 23, 0, 0, pc + 23},
        /* mov [rsp],r11: raw index 100 without REX.X is absent. */
        {{0x4c, 0x89, 0x1c, 0x24}, 4,
         11, 4, absent, 0, 1, 0, pc, 0, pc},
        /* mov r9,[r13+r12*8-8]: REX.X makes raw index 100 into R12. */
        {{0x4f, 0x8b, 0x4c, 0xe5, 0xf8}, 5,
         9, 13, 12, 3, 0, UINT64_MAX - 7, pc, 9, pc + 64},
        /* mov rax,[r12*4-128]: mod=00 SIB base stays absent with REX.B. */
        {{0x4b, 0x8b, 0x04, 0xa5, 0x80, 0xff, 0xff, 0xff}, 8,
         0, absent, 12, 2, 0, UINT64_MAX - 127, 0, 33, 4},
        /* mov rax,[rsp+rax+32768]: the destination is also an input. */
        {{0x48, 0x8b, 0x84, 0x04, 0, 0x80, 0, 0}, 8,
         0, 4, 0, 0, 0, 32768, pc, 3, pc + 32771},
        /* mov rax,[rax] */
        {{0x48, 0x8b, 0x00}, 3,
         0, 0, absent, 0, 0, 0, pc, 0, pc},
        /* mov rax,[r8+r8*2+16], exercising modulo-2^64 wrapping. */
        {{0x4b, 0x8b, 0x44, 0x40, 0x10}, 5,
         0, 8, 8, 1, 0, 16, UINT64_MAX - 3, UINT64_MAX - 3, 4},
        /* mov [rip+4],r9 */
        {{0x4c, 0x89, 0x0d, 4, 0, 0, 0}, 7,
         9, absent, absent, 0, 1, pc + 11, 0, 0, pc + 11}
    };

    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        SkrX64LiftResult result;
        assert(skr_x64_lift_block(cases[sample].bytes, cases[sample].size, pc,
                                  program, &result) == USIR_STATUS_OK);
        assert(result.end == SKR_X64_LIFT_MEMORY_INSTRUCTION && result.instruction_count == 1);
        assert(result.bytes_consumed == cases[sample].size && result.stop_offset == 0 &&
               result.stop_opcode == cases[sample].bytes[0]);
        assert(result.fallthrough_pc == pc + cases[sample].size &&
               result.branch_pc == result.fallthrough_pc);
        const SkrX64MemoryAccess *access = &result.memory_access;
        assert(access->width == 8 && access->is_store == cases[sample].store &&
               access->base_register == cases[sample].base &&
               access->index_register == cases[sample].index &&
               access->scale_shift == cases[sample].shift &&
               access->displacement == cases[sample].displacement);

        uint8_t ram[10] = {0xa5, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x5a};
        uint8_t expected[sizeof ram];
        memcpy(expected, ram, sizeof ram);
        if (cases[sample].store) memset(ram + 1, 0, 8);
        UsirMachine machine = {
            .flags = UINT64_C(0x15),
            .defined_flags = UINT64_C(0x3f),
            .memory = ram,
            .memory_size = sizeof ram,
            .memory_base = cases[sample].address - 1
        };
        machine.registers[cases[sample].reg] = value;
        if (cases[sample].base != absent)
            machine.registers[cases[sample].base] = cases[sample].base_value;
        if (cases[sample].index != absent)
            machine.registers[cases[sample].index] = cases[sample].index_value;
        assert(skr_x64_memory_address(access, &machine) == cases[sample].address);

        /* An eight-byte operation starting after the sentinel cannot fit. */
        UsirMachine fault = machine;
        uint8_t before[sizeof ram];
        memcpy(before, ram, sizeof ram);
        fault.memory_size = 8;
        assert(usir_execute(program, &fault, NULL) == USIR_STATUS_MEMORY_FAULT);
        assert(!fault.exited && fault.registers[cases[sample].reg] ==
                                machine.registers[cases[sample].reg]);
        assert(!memcmp(before, ram, sizeof ram));

        assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
        assert(machine.exited && machine.next_pc == pc + cases[sample].size);
        assert(machine.registers[cases[sample].reg] == value);
        assert(machine.flags == UINT64_C(0x15) && machine.defined_flags == UINT64_C(0x3f));
        assert(!memcmp(expected, ram, sizeof ram));

        for (size_t length = 1; length < cases[sample].size; ++length) {
            assert(skr_x64_lift_block(cases[sample].bytes, length, pc,
                                      program, &result) == USIR_STATUS_UNSUPPORTED);
            assert(!result.bytes_consumed && !result.instruction_count &&
                   !result.memory_access.width && !program->instruction_count);
        }
    }

    static const uint8_t overflow[] = {0x48, 0x8b, 0x01}; /* mov rax,[rcx] */
    SkrX64LiftResult result;
    assert(skr_x64_lift_block(overflow, sizeof overflow, pc, program, &result) ==
           USIR_STATUS_OK);
    uint8_t ram[8] = {0};
    UsirMachine wrapping = {
        .memory = ram, .memory_size = sizeof ram, .memory_base = UINT64_MAX - 2
    };
    wrapping.registers[0] = value;
    wrapping.registers[1] = UINT64_MAX - 2;
    assert(usir_execute(program, &wrapping, NULL) == USIR_STATUS_MEMORY_FAULT);
    assert(!wrapping.exited && wrapping.registers[0] == value);
}

static void check_memory_boundaries(UsirProgram *program) {
    const uint64_t pc = UINT64_C(0x140000003);
    static const uint8_t sequence[] = {
        0xb8, 4, 3, 2, 1,                /* mov eax,0x01020304 */
        0x48, 0x89, 0x44, 0x24, 0xf8,   /* mov [rsp-8],rax */
        0x4c, 0x8b, 0x5c, 0x24, 0xf8,   /* mov r11,[rsp-8] */
        0xc3
    };
    uint8_t ram[8] = {0};
    UsirMachine machine = {.memory = ram, .memory_size = sizeof ram, .memory_base = pc};
    machine.registers[4] = pc + 8;
    SkrX64LiftResult result;
    size_t position = 0;
    for (unsigned block = 0; block < 4; ++block) {
        assert(skr_x64_lift_block(sequence + position, sizeof sequence - position,
                                  pc + position, program, &result) == USIR_STATUS_OK);
        assert(result.instruction_count == 1);
        switch (block) {
        case 0:
            assert(result.end == SKR_X64_LIFT_MEMORY_BOUNDARY && !result.memory_access.width &&
                   result.stop_offset == 5 && result.stop_opcode == 0x48);
            break;
        case 1:
        case 2:
            assert(result.end == SKR_X64_LIFT_MEMORY_INSTRUCTION &&
                   result.memory_access.width == 8 && result.memory_access.is_store == (block == 1));
            assert(skr_x64_memory_address(&result.memory_access, &machine) == pc);
            break;
        case 3:
            assert(result.end == SKR_X64_LIFT_RETURN && !result.memory_access.width);
            break;
        }
        position += result.bytes_consumed;
        assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
        assert(machine.next_pc == pc + position);
    }
    assert(position == sizeof sequence && machine.registers[11] == UINT64_C(0x01020304));
    assert(machine.registers[4] == pc + 8 && ram[0] == 4 && ram[3] == 1);
}

static void check_dword_memory(UsirProgram *program) {
    const uint64_t address = UINT64_C(0x100000008);
    uint8_t ram[9];
    memset(ram, 0x5c, sizeof ram);
    UsirMachine machine = {.memory = ram, .memory_size = sizeof ram, .memory_base = address};
    machine.registers[0] = UINT64_MAX;
    machine.registers[8] = address;
    machine.registers[9] = UINT64_C(0xaabbccdd11223344);
    const uint8_t store[] = {0x45, 0x89, 0x48, 4}; /* mov [r8+4],r9d */
    const uint8_t load[] = {0x41, 0x8b, 0x40, 4};  /* mov eax,[r8+4] */
    SkrX64LiftResult result;
    assert(skr_x64_lift_block(store, sizeof store, address, program, &result) ==
           USIR_STATUS_OK);
    assert(result.memory_access.width == 4 && result.memory_access.data_register == 9);
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    const uint8_t expected[] = {0x5c, 0x5c, 0x5c, 0x5c, 0x44, 0x33, 0x22, 0x11, 0x5c};
    assert(!memcmp(ram, expected, sizeof ram));
    assert(skr_x64_lift_block(load, sizeof load, address, program, &result) ==
           USIR_STATUS_OK);
    assert(result.memory_access.width == 4 && !result.memory_access.data_register);
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[0] == UINT64_C(0x11223344));
}

static void check_segment_overrides(UsirProgram *program) {
    const uint64_t pc = UINT64_C(0x1400fffff);
    const uint64_t value = UINT64_C(0x0123456789abcdef);
    const uint8_t load[] = {0x64, 0x8b, 0x05, 0xf9, 0xff, 0xff, 0xff};
    const uint8_t store[] = {0x65, 0x4f, 0x89, 0x4c, 0xa5, 0xf0};
    const uint8_t wrapped[] = {0x64, 0x48, 0x89, 0x04, 0x25, 0xfc, 0xff, 0xff, 0xff};
    uint8_t ram[] = {0xef, 0xcd, 0xab, 0x89, 0, 0, 0, 0};
    UsirMachine machine = {.memory = ram, .memory_size = sizeof ram};
    machine.registers[0] = UINT64_MAX;
    SkrX64LiftResult result;

    /* mov eax, fs:[rip - 7] includes the FS prefix in the following RIP. */
    assert(skr_x64_lift_system_block(load, sizeof load, pc, 1, program, &result) ==
           USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_MEMORY_INSTRUCTION && result.bytes_consumed == sizeof load);
    assert(result.memory_access.segment == SKR_X64_ADDRESS_FS && result.memory_access.width == 4 &&
           !result.memory_access.is_store);
    assert(skr_x64_memory_address(&result.memory_access, &machine) == pc);
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[0] == UINT64_C(0x89abcdef) && machine.next_pc == pc + sizeof load);

    /* mov gs:[r13 + r12*4 - 16], r9 runs against the staged operand buffer. */
    machine.registers[9] = value;
    machine.registers[12] = 7;
    machine.registers[13] = 0x6000;
    assert(skr_x64_lift_system_block(store, sizeof store, pc, 1, program, &result) ==
           USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_MEMORY_INSTRUCTION && result.bytes_consumed == sizeof store);
    assert(result.memory_access.segment == SKR_X64_ADDRESS_GS && result.memory_access.width == 8 &&
           result.memory_access.is_store && result.memory_access.data_register == 9);
    assert(skr_x64_memory_address(&result.memory_access, &machine) == 0x600c);
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    const uint8_t expected[] = {0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01};
    assert(!memcmp(ram, expected, sizeof ram));
    assert(machine.next_pc == pc + sizeof store);

    /* mov fs:[-4], rax may resolve to a valid span after adding FS.base. */
    memset(ram, 0, sizeof ram);
    machine.registers[0] = value;
    assert(skr_x64_lift_system_block(wrapped, sizeof wrapped, pc, 1, program, &result) ==
           USIR_STATUS_OK);
    assert(result.memory_access.segment == SKR_X64_ADDRESS_FS && result.memory_access.width == 8);
    assert(skr_x64_memory_address(&result.memory_access, &machine) == UINT64_MAX - 3);
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(!memcmp(ram, expected, sizeof ram));

    for (size_t size = 1; size < sizeof load; ++size) {
        assert(skr_x64_lift_system_block(load, size, pc, 1, program, &result) ==
               USIR_STATUS_UNSUPPORTED);
        assert(result.needs_more && result.stop_opcode == 0x64 && !result.instruction_count);
    }
    for (size_t size = 1; size < sizeof store; ++size) {
        assert(skr_x64_lift_system_block(store, size, pc, 1, program, &result) ==
               USIR_STATUS_UNSUPPORTED);
        assert(result.needs_more && result.stop_opcode == 0x65 && !result.instruction_count);
    }
    assert(skr_x64_lift_block(load, sizeof load, pc, program, &result) == USIR_STATUS_UNSUPPORTED);
    assert(!result.needs_more);
    assert(skr_x64_lift_block(store, sizeof store, pc, program, &result) == USIR_STATUS_UNSUPPORTED);
    assert(!result.needs_more);

    static const uint8_t unsupported[][4] = {
        {0x64, 0x65, 0x89, 0x08}, /* Duplicate segment prefix. */
        {0x48, 0x64, 0x89, 0x08}, /* Segment prefix after REX. */
        {0x64, 0x66, 0x01, 0x08}, /* 16-bit memory ADD. */
        {0x65, 0x67, 0x89, 0x08}, /* 32-bit addressing. */
        {0x64, 0x48, 0x89, 0xc0}, /* Register operand. */
        {0x65, 0x48, 0x01, 0x08}  /* Memory ALU. */
    };
    for (size_t i = 0; i < sizeof unsupported / sizeof unsupported[0]; ++i) {
        assert(skr_x64_lift_system_block(unsupported[i], sizeof unsupported[i], pc, 1,
                                         program, &result) == USIR_STATUS_UNSUPPORTED);
        assert(!result.needs_more && !result.instruction_count);
    }
    const uint8_t boundary[] = {0x90, 0x64, 0x89, 0x08};
    assert(skr_x64_lift_system_block(boundary, sizeof boundary, pc, 2, program, &result) ==
           USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_MEMORY_BOUNDARY && result.bytes_consumed == 1 &&
           result.stop_opcode == 0x64 && !result.memory_access.width);
}

static void check_system_instruction_decode(UsirProgram *program) {
    const uint8_t swapgs[] = {0x0f, 0x01, 0xf8};
    const uint8_t rex_swapgs[] = {0x48, 0x0f, 0x01, 0xf8};
    const uint8_t seg_swapgs[] = {0x65, 0x0f, 0x01, 0xf8};
    for (size_t size = 1; size < sizeof swapgs; ++size)
        assert(skr_x64_decode_system(swapgs, size, 0).incomplete);
    SkrX64SystemInstruction decoded = skr_x64_decode_system(swapgs, sizeof swapgs, 0);
    assert(decoded.opcode == SKR_X64_SYSTEM_SWAPGS && decoded.length == sizeof swapgs &&
           !decoded.address.width && !decoded.incomplete);
    assert(skr_x64_decode_system(rex_swapgs, sizeof rex_swapgs, 0).opcode == SKR_X64_SYSTEM_NONE);
    assert(skr_x64_decode_system(seg_swapgs, sizeof seg_swapgs, 0).opcode == SKR_X64_SYSTEM_NONE);
    assert(skr_x64_lift_block(swapgs, sizeof swapgs, 0, program, NULL) == USIR_STATUS_UNSUPPORTED);

    const uint8_t ret[] = {0xc3};
    SkrX64LiftResult result;
    assert(skr_x64_lift_system_block(ret, sizeof ret, 0, 1, program, &result) ==
           USIR_STATUS_UNSUPPORTED);
    assert(!result.needs_more && !result.instruction_count);
    decoded = skr_x64_decode_system(ret, sizeof ret, 0);
    assert(decoded.opcode == SKR_X64_SYSTEM_RETURN_NEAR && decoded.length == 1);
    assert(skr_x64_lift_block(ret, sizeof ret, 0, program, &result) == USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_RETURN);
}

static void check_rejected(UsirProgram *program) {
    static const struct {
        uint8_t bytes[8];
        size_t size;
    } invalid[] = {
        {{0x48}, 1},                           /* truncated REX */
        {{0x48, 0xb8, 1, 2, 3, 4, 5, 6}, 8}, /* truncated imm64 */
        {{0x49, 0x89}, 2},                     /* truncated ModRM */
        {{0x66, 0x41, 0x01, 0x08}, 4},         /* 16-bit memory ADD */
        {{0x48, 0xc7, 0x00, 1, 2, 3, 4}, 7}, /* immediate memory MOV */
        {{0x67, 0x48, 0x8b, 0x00}, 4},         /* address-size override */
        {{0x64, 0x48, 0x8b, 0x00}, 4},         /* FS override */
        {{0x4a, 0x31, 0x08}, 3},               /* memory XOR */
        {{0x48, 0xc7, 0xc8, 1, 2, 3, 4}, 7}, /* C7 /1 */
        {{0x48, 0xc7, 0xc0, 1, 2}, 5},        /* truncated C7 /0 immediate */
        {{0x48, 0x48, 0x8b, 0xc0}, 4},        /* repeated REX */
        {{0x48, 0xc3}, 2},                     /* profiled RET is unprefixed */
        {{0x66, 0x01, 0xc0}, 3},               /* 16-bit register ADD */
        {{0xeb}, 1},                           /* truncated JMP rel8 */
        {{0xe9, 1, 2, 3}, 4},                  /* truncated JMP rel32 */
        {{0x74}, 1},                           /* truncated Jcc rel8 */
        {{0x0f}, 1},                           /* truncated two-byte opcode */
        {{0x0f, 0x85, 1, 2, 3}, 5},            /* truncated Jcc rel32 */
        {{0x40, 0x74, 0x00}, 3},               /* profiled Jcc is unprefixed */
        {{0xe8, 1, 2, 3, 4}, 5},               /* CALL */
        {{0xc2, 4, 0}, 3},                     /* RET imm16 */
        {{0xff, 0xe0}, 2}                      /* indirect JMP */
    };
    const uint64_t pc = UINT64_C(0x140000003);
    for (size_t index = 0; index < sizeof invalid / sizeof invalid[0]; ++index) {
        SkrX64LiftResult result;
        assert(skr_x64_lift_block(invalid[index].bytes, invalid[index].size,
                                  pc, program, &result) == USIR_STATUS_UNSUPPORTED);
        assert(result.status == USIR_STATUS_UNSUPPORTED && result.end == SKR_X64_LIFT_UNSUPPORTED);
        assert(result.stop_offset == 0 && result.stop_opcode == invalid[index].bytes[0]);
        assert(!result.bytes_consumed && !result.instruction_count &&
               !program->instruction_count && !program->value_count);
    }
    static const uint8_t partial[] = {0xb8, 4, 3, 2, 1, 0x48, 0x01};
    SkrX64LiftResult result;
    assert(skr_x64_lift_block(partial, sizeof partial, pc, program, &result) == USIR_STATUS_OK);
    assert(result.end == SKR_X64_LIFT_UNSUPPORTED && result.instruction_count == 1 &&
           result.stop_offset == 5 && result.stop_opcode == 0x48 && result.bytes_consumed == 5);
    UsirMachine machine = {0};
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[0] == UINT64_C(0x01020304) && machine.next_pc == pc + 5);
    assert(skr_x64_lift_block(NULL, 0, pc, program, NULL) == USIR_STATUS_INVALID_PROGRAM);
    assert(!program->instruction_count && !program->value_count);
}

int main(void) {
    UsirProgram program;
    usir_program_init(&program);
    check_immediate_moves(&program);
    check_register_moves(&program);
    check_alu(&program);
    check_dispatch(&program);
    check_conditional_dispatch(&program);
    check_memory_moves(&program);
    check_memory_boundaries(&program);
    check_dword_memory(&program);
    check_segment_overrides(&program);
    check_system_instruction_decode(&program);
    check_rejected(&program);
    usir_program_free(&program);
    puts("x86-64 register, flags, isolated memory and high-PC dispatch: PASS");
    puts("AMD64 System Mode FS/GS memory overrides and SWAPGS decode: PASS");
    return 0;
}
