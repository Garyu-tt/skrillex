/* SPDX-License-Identifier: GPL-3.0-or-later */
#if defined(__aarch64__) && defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "skrillex/aarch64_emit.h"
#include "skrillex/x86_lift.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#if defined(__aarch64__) && defined(__linux__)
#include <sys/mman.h>

static uint64_t execute_generated(const uint8_t *code, size_t code_size) {
    void *memory = mmap(NULL, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
    memcpy(memory, code, code_size);
    __builtin___clear_cache((char *)memory, (char *)memory + code_size);
    typedef uint64_t (*GeneratedFunction)(void);
    GeneratedFunction function;
    _Static_assert(sizeof function == sizeof memory,
                   "function and object pointers must have equal size");
    memcpy(&function, &memory, sizeof function);
    uint64_t returned = function();
    assert(munmap(memory, code_size) == 0);
    return returned;
}

static UsirStatus execute_generated_machine(const uint8_t *code,
                                            size_t code_size,
                                            UsirMachine *machine) {
    void *memory = mmap(NULL, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
    memcpy(memory, code, code_size);
    __builtin___clear_cache((char *)memory, (char *)memory + code_size);
    SkrAarch64MachineFunction function;
    _Static_assert(sizeof function == sizeof memory,
                   "function and object pointers must have equal size");
    memcpy(&function, &memory, sizeof function);
    UsirStatus status = function(machine);
    assert(munmap(memory, code_size) == 0);
    return status;
}
#endif

static UsirValue constant(UsirProgram *program, UsirType type,
                          uint64_t value) {
    return usir_emit_value(program, USIR_OP_CONSTANT, type, NULL, 0, value, 0);
}

static UsirValue binary(UsirProgram *program, UsirOpcode opcode,
                        UsirType type, UsirValue left, UsirValue right) {
    UsirValue inputs[2] = {left, right};
    return usir_emit_value(program, opcode, type, inputs, 2, 0, 0);
}

static void finish(UsirProgram *program, UsirValue value) {
    assert(usir_emit_effect(program, USIR_OP_RETURN, &value, 1, 0, 0) ==
           USIR_STATUS_OK);
}

static uint32_t read_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static void expect_words(const uint8_t *code, size_t code_size,
                         const uint32_t *words, size_t word_count) {
    assert(code_size == word_count * 4);
    for (size_t index = 0; index < word_count; ++index)
        assert(read_le32(code + index * 4) == words[index]);
}

static void scalar_i32_fixture(void) {
    static const uint32_t expected[] = {
        UINT32_C(0x528acf01), UINT32_C(0x72a24681),
        UINT32_C(0x52822222), UINT32_C(0x72a22222),
        UINT32_C(0x0b020023), UINT32_C(0x4b020064),
        UINT32_C(0x0a010085), UINT32_C(0x2a0200a6),
        UINT32_C(0x4a0100c7), UINT32_C(0x1b027ce8),
        UINT32_C(0x2a0803e0), UINT32_C(0xd65f03c0)};
    UsirProgram program;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirValue a = constant(&program, i32, UINT32_C(0x12345678));
    UsirValue b = constant(&program, i32, UINT32_C(0x11111111));
    UsirValue add = binary(&program, USIR_OP_IADD, i32, a, b);
    UsirValue sub = binary(&program, USIR_OP_ISUB, i32, add, b);
    UsirValue and_value = binary(&program, USIR_OP_IAND, i32, sub, a);
    UsirValue or_value = binary(&program, USIR_OP_IOR, i32, and_value, b);
    UsirValue xor_value = binary(&program, USIR_OP_IXOR, i32, or_value, a);
    UsirValue product = binary(&program, USIR_OP_IMUL, i32, xor_value, b);
    assert(a && b && add && sub && and_value && or_value && xor_value &&
           product);
    finish(&program, product);

    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_OK);
    assert(result.code_size == sizeof expected);
    assert(result.instruction_count ==
           sizeof expected / sizeof expected[0]);
    uint8_t code[sizeof expected];
    memset(code, 0, sizeof code);
    assert(skr_aarch64_emit(&program, code, sizeof code, &result) ==
           SKR_AARCH64_EMIT_OK);
    expect_words(code, result.code_size, expected,
                 sizeof expected / sizeof expected[0]);
#if defined(__aarch64__) && defined(__linux__)
    uint32_t native = UINT32_C(0x12345678);
    const uint32_t operand = UINT32_C(0x11111111);
    native += operand;
    native -= operand;
    native &= UINT32_C(0x12345678);
    native |= operand;
    native ^= UINT32_C(0x12345678);
    native *= operand;
    assert(execute_generated(code, result.code_size) == native);
#endif
    usir_program_free(&program);
}

static void scalar_i64_fixture(void) {
    static const uint32_t expected[] = {
        UINT32_C(0xd29bde01), UINT32_C(0xf2b35781),
        UINT32_C(0xf2cacf01), UINT32_C(0xf2e24681),
        UINT32_C(0xd2800062), UINT32_C(0x9b027c23),
        UINT32_C(0xaa0303e0), UINT32_C(0xd65f03c0)};
    UsirProgram program;
    usir_program_init(&program);
    UsirType i64 = usir_type_integer(64);
    UsirValue value =
        constant(&program, i64, UINT64_C(0x123456789abcdef0));
    UsirValue three = constant(&program, i64, 3);
    UsirValue product = binary(&program, USIR_OP_IMUL, i64, value, three);
    assert(value && three && product);
    finish(&program, product);
    uint8_t code[sizeof expected];
    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit(&program, code, sizeof code, &result) ==
           SKR_AARCH64_EMIT_OK);
    expect_words(code, result.code_size, expected,
                 sizeof expected / sizeof expected[0]);
#if defined(__aarch64__) && defined(__linux__)
    assert(execute_generated(code, result.code_size) ==
           UINT64_C(0x123456789abcdef0) * UINT64_C(3));
#endif
    usir_program_free(&program);
}

static void rejection_fixture(void) {
    UsirProgram program;
    SkrAarch64EmitResult result;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);

    UsirValue unsupported = usir_emit_value(
        &program, USIR_OP_GPU_THREAD_ID, i32, NULL, 0, 0, 0);
    assert(unsupported);
    finish(&program, unsupported);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE);
    assert(result.failing_instruction == 0 &&
           result.failing_opcode == USIR_OP_GPU_THREAD_ID);

    usir_program_reset(&program);
    UsirValue narrow =
        constant(&program, usir_type_integer(8), UINT64_C(0xff));
    assert(narrow);
    finish(&program, narrow);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_TYPE);

    usir_program_reset(&program);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_FORM);

    usir_program_reset(&program);
    UsirValue value = constant(&program, i32, 1);
    assert(value);
    finish(&program, value);
    uint8_t short_buffer[8];
    memset(short_buffer, 0xa5, sizeof short_buffer);
    assert(skr_aarch64_emit(&program, short_buffer, sizeof short_buffer,
                            &result) ==
           SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    assert(result.code_size == 12);
    for (size_t index = 0; index < sizeof short_buffer; ++index)
        assert(short_buffer[index] == 0xa5);

    usir_program_reset(&program);
    for (unsigned index = 0; index <= SKR_AARCH64_MAX_SSA_VALUES; ++index) {
        value = constant(&program, i32, index);
        assert(value);
    }
    finish(&program, value);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_REGISTER_EXHAUSTED);
    assert(result.failing_instruction == SKR_AARCH64_MAX_SSA_VALUES);
    usir_program_free(&program);
}

static void stateful_lift_fixture(void) {
    static const uint8_t x86[] = {
        0xb8, 0x78, 0x56, 0x34, 0x12, /* mov eax,12345678h */
        0x89, 0xc1                    /* mov ecx,eax */
    };
    static const uint32_t expected[] = {
        UINT32_C(0xaa0003f1), UINT32_C(0xb9012e3f),
        UINT32_C(0xb9012a3f), UINT32_C(0x528acf01),
        UINT32_C(0x72a24681), UINT32_C(0xf9000221),
        UINT32_C(0xb9400222), UINT32_C(0xf9000622),
        UINT32_C(0x528000e3), UINT32_C(0x72a00803),
        UINT32_C(0xf9009223), UINT32_C(0x52800030),
        UINT32_C(0xb9012e30), UINT32_C(0x52800000),
        UINT32_C(0xd65f03c0)};
    UsirProgram program;
    SkrX86LiftResult lift;
    usir_program_init(&program);
    assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00400000),
                              &program, &lift) == USIR_STATUS_OK);
    assert(lift.instruction_count == 2 &&
           lift.bytes_consumed == sizeof x86);
    assert(lift.end == SKR_X86_LIFT_INPUT_END &&
           lift.fallthrough_pc == UINT32_C(0x00400007));

    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_OK);
    assert(result.code_size == sizeof expected);
    assert(result.instruction_count ==
           sizeof expected / sizeof expected[0]);
    uint8_t code[sizeof expected];
    assert(skr_aarch64_emit_machine(&program, code, sizeof code, &result) ==
           SKR_AARCH64_EMIT_OK);
    expect_words(code, result.code_size, expected,
                 sizeof expected / sizeof expected[0]);
    assert(code[0] == 0xf1 && code[1] == 0x03 &&
           code[2] == 0x00 && code[3] == 0xaa);

    UsirMachine reference;
    memset(&reference, 0, sizeof reference);
    for (unsigned index = 0; index < 32; ++index)
        reference.registers[index] =
            UINT64_C(0xfeed000000000000) | index;
    reference.flags = UINT64_C(0x55);
    reference.defined_flags = UINT64_C(0x7f);
    reference.next_pc = UINT64_C(0xdeadbeef);
    reference.exception = 99;
    reference.exited = 1;
    UsirMachine generated = reference;
    assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
#if defined(__aarch64__) && defined(__linux__)
    assert(execute_generated_machine(code, result.code_size, &generated) ==
           USIR_STATUS_OK);
    assert(memcmp(generated.registers, reference.registers,
                  sizeof reference.registers) == 0);
    assert(generated.flags == reference.flags);
    assert(generated.defined_flags == reference.defined_flags);
    assert(generated.memory == reference.memory);
    assert(generated.memory_size == reference.memory_size);
    assert(generated.next_pc == reference.next_pc);
    assert(generated.exception == reference.exception);
    assert(generated.exited == reference.exited);
#else
    (void)generated;
#endif

    uint8_t short_output[sizeof expected - 1];
    memset(short_output, 0xa5, sizeof short_output);
    assert(skr_aarch64_emit_machine(&program, short_output,
                                    sizeof short_output, &result) ==
           SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    assert(result.code_size == sizeof expected);
    for (size_t index = 0; index < sizeof short_output; ++index)
        assert(short_output[index] == 0xa5);
    usir_program_free(&program);
}

static void stateful_rejection_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirValue one = constant(&program, i32, 1);
    assert(one);
    assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER, &one, 1, 0, 0) ==
           USIR_STATUS_OK);
    UsirValue thread_id = usir_emit_value(
        &program, USIR_OP_GPU_THREAD_ID, i32, NULL, 0, 0, 0);
    assert(thread_id);
    finish(&program, thread_id);

    uint8_t output[64];
    memset(output, 0x5a, sizeof output);
    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit_machine(&program, output, sizeof output,
                                    &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE);
    assert(result.failing_instruction == 2 &&
           result.failing_opcode == USIR_OP_GPU_THREAD_ID);
    for (size_t index = 0; index < sizeof output; ++index)
        assert(output[index] == 0x5a);

    for (int opcode = USIR_OP_INVALID; opcode < USIR_OP_COUNT; ++opcode) {
        int expected = opcode == USIR_OP_CONSTANT ||
                       opcode == USIR_OP_GET_REGISTER ||
                       opcode == USIR_OP_SET_REGISTER ||
                       opcode == USIR_OP_DISPATCH;
        assert(skr_aarch64_machine_opcode_is_supported(
                   (UsirOpcode)opcode) == expected);
    }
    usir_program_free(&program);
}

int main(void) {
    scalar_i32_fixture();
    scalar_i64_fixture();
    rejection_fixture();
    stateful_lift_fixture();
    stateful_rejection_fixture();
    puts("AArch64 scalar and stateful USIR emission fixtures: PASS");
    return 0;
}
