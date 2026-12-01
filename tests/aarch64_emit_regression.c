/* SPDX-License-Identifier: GPL-3.0-or-later */
#if defined(__aarch64__) && defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "skrillex/aarch64_emit.h"
#include "skrillex/x86_lift.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__aarch64__) && defined(__linux__)
#include <sys/mman.h>

static void *map_generated(const uint8_t *code, size_t code_size) {
    void *memory = mmap(NULL, code_size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
    memcpy(memory, code, code_size);
    assert(mprotect(memory, code_size, PROT_READ | PROT_EXEC) == 0);
    __builtin___clear_cache((char *)memory, (char *)memory + code_size);
    return memory;
}

static uint64_t execute_generated(const uint8_t *code, size_t code_size) {
    void *memory = map_generated(code, code_size);
    typedef uint64_t (*GeneratedFunction)(void);
    GeneratedFunction function;
    _Static_assert(sizeof function == sizeof memory,
                   "function and object pointers must have equal size");
    memcpy(&function, &memory, sizeof function);
    uint64_t returned = function();
    assert(munmap(memory, code_size) == 0);
    return returned;
}

typedef struct ExecutableMachine {
    void *memory;
    size_t code_size;
    SkrAarch64MachineFunction function;
} ExecutableMachine;

static ExecutableMachine prepare_generated_machine(const uint8_t *code,
                                                   size_t code_size) {
    ExecutableMachine executable;
    executable.memory = map_generated(code, code_size);
    executable.code_size = code_size;
    _Static_assert(sizeof executable.function == sizeof executable.memory,
                   "function and object pointers must have equal size");
    memcpy(&executable.function, &executable.memory,
           sizeof executable.function);
    return executable;
}

static void release_generated_machine(ExecutableMachine *executable) {
    assert(munmap(executable->memory, executable->code_size) == 0);
    executable->memory = NULL;
    executable->code_size = 0;
    executable->function = NULL;
}

static UsirStatus execute_generated_machine(const uint8_t *code,
                                            size_t code_size,
                                            UsirMachine *machine) {
    ExecutableMachine executable =
        prepare_generated_machine(code, code_size);
    UsirStatus status = executable.function(machine);
    release_generated_machine(&executable);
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

static uint8_t *emit_machine_code(const UsirProgram *program,
                                  size_t *code_size) {
    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit_machine(program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_OK);
    uint8_t *code = malloc(result.code_size);
    assert(code);
    assert(skr_aarch64_emit_machine(program, code, result.code_size,
                                    &result) ==
           SKR_AARCH64_EMIT_OK);
    *code_size = result.code_size;
    return code;
}

#if defined(__aarch64__) && defined(__linux__)
static uint32_t random_word(uint32_t *state) {
    *state = *state * UINT32_C(1664525) + UINT32_C(1013904223);
    return *state;
}

static void random_machine(UsirMachine *machine, uint32_t *random,
                           uint64_t defined_flags) {
    memset(machine, 0, sizeof *machine);
    for (unsigned index = 0; index < 32; ++index)
        machine->registers[index] =
            ((uint64_t)random_word(random) << 32) | random_word(random);
    machine->flags = random_word(random) &
                     ((UINT64_C(1) << USIR_FLAG_COUNT) - 1);
    machine->defined_flags = defined_flags;
    machine->next_pc = random_word(random);
    machine->exception = random_word(random);
    machine->exited = 1;
}

static void assert_machine_equal(const UsirMachine *generated,
                                 const UsirMachine *reference) {
    assert(memcmp(generated->registers, reference->registers,
                  sizeof reference->registers) == 0);
    assert(generated->flags == reference->flags);
    assert(generated->defined_flags == reference->defined_flags);
    assert(generated->memory == reference->memory);
    assert(generated->memory_size == reference->memory_size);
    assert(generated->next_pc == reference->next_pc);
    assert(generated->exception == reference->exception);
    assert(generated->exited == reference->exited);
}
#endif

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
        UINT32_C(0xb9012a3f), UINT32_C(0xd10083ff),
        UINT32_C(0x528acf09), UINT32_C(0x72a24689),
        UINT32_C(0xf90003e9), UINT32_C(0xf94003e9),
        UINT32_C(0xf9000229), UINT32_C(0xb9400229),
        UINT32_C(0xf90007e9), UINT32_C(0xf94007e9),
        UINT32_C(0xf9000629), UINT32_C(0x528000e9),
        UINT32_C(0x72a00809), UINT32_C(0xf9000be9),
        UINT32_C(0xf9400be9), UINT32_C(0xf9009229),
        UINT32_C(0x5280002a), UINT32_C(0xb9012e2a),
        UINT32_C(0x910083ff), UINT32_C(0x52800000),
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
                       opcode == USIR_OP_GET_FLAG ||
                       opcode == USIR_OP_SET_FLAG ||
                       opcode == USIR_OP_UNDEFINE_FLAG ||
                       opcode == USIR_OP_IADD ||
                       opcode == USIR_OP_ISUB ||
                       opcode == USIR_OP_IAND ||
                       opcode == USIR_OP_IOR ||
                       opcode == USIR_OP_IXOR ||
                       opcode == USIR_OP_ICMP_EQ ||
                       opcode == USIR_OP_ICMP_ULT ||
                       opcode == USIR_OP_CARRY_ADD ||
                       opcode == USIR_OP_OVERFLOW_ADD ||
                       opcode == USIR_OP_OVERFLOW_SUB ||
                       opcode == USIR_OP_AUX_CARRY ||
                       opcode == USIR_OP_PARITY8 ||
                       opcode == USIR_OP_EXTRACT_BIT ||
                       opcode == USIR_OP_DISPATCH ||
                       opcode == USIR_OP_DISPATCH_IF;
        assert(skr_aarch64_machine_opcode_is_supported(
                   (UsirOpcode)opcode) == expected);
    }

    usir_program_reset(&program);
    UsirValue target = 0;
    for (unsigned index = 0;
         index <= SKR_AARCH64_MACHINE_MAX_SSA_VALUES; ++index) {
        target = constant(&program, i32, index);
        assert(target);
    }
    assert(usir_emit_effect(&program, USIR_OP_DISPATCH, &target, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_REGISTER_EXHAUSTED);
    usir_program_free(&program);
}

static void stateful_spill_fixture(void) {
    uint8_t x86[64 * 2];
    for (unsigned index = 0; index < 64; ++index) {
        size_t offset = (size_t)index * 2;
        x86[offset] = 0x01;     /* add eax,ecx */
        x86[offset + 1] = 0xc8;
    }

    UsirProgram program;
    SkrX86LiftResult lift;
    usir_program_init(&program);
    assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00500000),
                              &program, &lift) == USIR_STATUS_OK);
    assert(lift.instruction_count == 64 &&
           lift.bytes_consumed == sizeof x86);
    assert(program.value_count > 512);
    size_t code_size;
    uint8_t *code = emit_machine_code(&program, &code_size);

    UsirMachine reference;
    memset(&reference, 0, sizeof reference);
    reference.registers[0] = UINT32_C(0x12345678);
    reference.registers[1] = UINT32_C(0x01020304);
    reference.defined_flags =
        (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    reference.exception = 123;
    reference.exited = 1;
    UsirMachine generated = reference;
    assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
#if defined(__aarch64__) && defined(__linux__)
    assert(execute_generated_machine(code, code_size, &generated) ==
           USIR_STATUS_OK);
    assert_machine_equal(&generated, &reference);
#else
    (void)generated;
#endif
    free(code);
    usir_program_free(&program);
}

#if defined(__aarch64__) && defined(__linux__)
static void compare_random_program(const UsirProgram *program,
                                   uint32_t *random,
                                   unsigned iterations) {
    size_t code_size;
    uint8_t *code = emit_machine_code(program, &code_size);
    ExecutableMachine executable =
        prepare_generated_machine(code, code_size);
    uint64_t all_defined =
        (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    for (unsigned iteration = 0; iteration < iterations; ++iteration) {
        UsirMachine reference;
        random_machine(&reference, random, all_defined);
        UsirMachine generated = reference;
        UsirStatus expected = usir_execute(program, &reference, NULL);
        UsirStatus actual = executable.function(&generated);
        assert(actual == expected);
        assert_machine_equal(&generated, &reference);
    }
    release_generated_machine(&executable);
    free(code);
}

static void randomized_alu_fixture(void) {
    static const uint8_t register_opcodes[] = {
        0x01, 0x03, 0x09, 0x0b, 0x21, 0x23, 0x29,
        0x2b, 0x31, 0x33, 0x39, 0x3b, 0x85};
    static const uint8_t immediate_opcodes[] = {
        0x05, 0x0d, 0x25, 0x2d, 0x35, 0x3d};
    uint32_t random = UINT32_C(0x6d2b79f5);

    for (size_t operation = 0;
         operation < sizeof register_opcodes; ++operation) {
        uint8_t opcode = register_opcodes[operation];
        uint8_t x86[2] = {opcode, (opcode & 2) ? 0xc1 : 0xc8};
        UsirProgram program;
        SkrX86LiftResult lift;
        usir_program_init(&program);
        assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00400000),
                                  &program, &lift) == USIR_STATUS_OK);
        assert(lift.instruction_count == 1);
        compare_random_program(&program, &random, 64);
        usir_program_free(&program);
    }

    for (size_t operation = 0;
         operation < sizeof immediate_opcodes; ++operation) {
        uint32_t immediate = random_word(&random);
        uint8_t x86[5] = {
            immediate_opcodes[operation],
            (uint8_t)immediate,
            (uint8_t)(immediate >> 8),
            (uint8_t)(immediate >> 16),
            (uint8_t)(immediate >> 24)};
        UsirProgram program;
        SkrX86LiftResult lift;
        usir_program_init(&program);
        assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00410000),
                                  &program, &lift) == USIR_STATUS_OK);
        assert(lift.instruction_count == 1);
        compare_random_program(&program, &random, 64);
        usir_program_free(&program);
    }
}

static uint64_t condition_flags(unsigned bits) {
    uint64_t flags = 0;
    if (bits & 1) flags |= UINT64_C(1) << USIR_FLAG_CARRY;
    if (bits & 2) flags |= UINT64_C(1) << USIR_FLAG_PARITY;
    if (bits & 4) flags |= UINT64_C(1) << USIR_FLAG_ZERO;
    if (bits & 8) flags |= UINT64_C(1) << USIR_FLAG_SIGN;
    if (bits & 16) flags |= UINT64_C(1) << USIR_FLAG_OVERFLOW;
    if (bits & 32) flags |= UINT64_C(1) << USIR_FLAG_DIRECTION;
    return flags;
}

static void randomized_jcc_fixture(int near_form) {
    uint32_t random = UINT32_C(0x9e3779b9);
    uint64_t all_defined =
        (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    for (unsigned condition = 0; condition < 16; ++condition) {
        uint8_t short_x86[] = {(uint8_t)(0x70 + condition), 5};
        uint8_t near_x86[] = {0x0f, (uint8_t)(0x80 + condition),
                             0xf0, 0xff, 0xff, 0xff};
        const uint8_t *x86 = near_form ? near_x86 : short_x86;
        size_t guest_size = near_form ? sizeof near_x86 : sizeof short_x86;
        UsirProgram program;
        SkrX86LiftResult lift;
        usir_program_init(&program);
        assert(skr_x86_lift_block(x86, guest_size, UINT32_C(0x00600000),
                                  &program, &lift) == USIR_STATUS_OK);
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        ExecutableMachine executable =
            prepare_generated_machine(code, code_size);
        for (unsigned bits = 0; bits < 64; ++bits) {
            UsirMachine reference;
            random_machine(&reference, &random, all_defined);
            reference.flags = condition_flags(bits);
            UsirMachine generated = reference;
            assert(usir_execute(&program, &reference, NULL) ==
                   USIR_STATUS_OK);
            assert(executable.function(&generated) == USIR_STATUS_OK);
            assert_machine_equal(&generated, &reference);
        }
        release_generated_machine(&executable);
        free(code);
        usir_program_free(&program);
    }
}

static void direct_jump_fixture(void) {
    static const uint8_t short_x86[] = {0xeb, 0x7f};
    static const uint8_t near_x86[] = {0xe9, 0xf0, 0xff, 0xff, 0xff};
    const uint8_t *blocks[] = {short_x86, near_x86};
    const size_t lengths[] = {sizeof short_x86, sizeof near_x86};
    const uint32_t starts[] = {UINT32_MAX - 1, 0};
    const uint32_t targets[] = {127, UINT32_MAX - 10};
    for (size_t i = 0; i < 2; ++i) {
        UsirProgram program;
        usir_program_init(&program);
        assert(skr_x86_lift_block(blocks[i], lengths[i], starts[i], &program,
                                  NULL) == USIR_STATUS_OK);
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        UsirMachine reference = {0};
        UsirMachine native = reference;
        assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
        assert(execute_generated_machine(code, code_size, &native) ==
               USIR_STATUS_OK);
        assert(reference.next_pc == targets[i]);
        assert_machine_equal(&native, &reference);
        free(code);
        usir_program_free(&program);
    }
}

static void undefined_flag_fixture(void) {
    static const uint8_t branches[] = {0x74, 0x76}; /* JZ and JBE */
    uint32_t random = UINT32_C(0xa511e9b3);
    uint64_t all_defined =
        (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    for (size_t branch = 0; branch < sizeof branches; ++branch) {
        uint8_t x86[7] = {
            0xb8, 0x78, 0x56, 0x34, 0x12, /* mov eax,12345678h */
            branches[branch], 5};
        UsirProgram program;
        SkrX86LiftResult lift;
        usir_program_init(&program);
        assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00700000),
                                  &program, &lift) == USIR_STATUS_OK);
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        ExecutableMachine executable =
            prepare_generated_machine(code, code_size);
        for (unsigned iteration = 0; iteration < 32; ++iteration) {
            UsirMachine reference;
            random_machine(&reference, &random,
                           all_defined &
                               ~(UINT64_C(1) << USIR_FLAG_ZERO));
            UsirMachine generated = reference;
            assert(usir_execute(&program, &reference, NULL) ==
                   USIR_STATUS_UNDEFINED_VALUE);
            assert(executable.function(&generated) ==
                   USIR_STATUS_UNDEFINED_VALUE);
            assert_machine_equal(&generated, &reference);
        }
        release_generated_machine(&executable);
        free(code);
        usir_program_free(&program);
    }
}
#endif

int main(void) {
    scalar_i32_fixture();
    scalar_i64_fixture();
    rejection_fixture();
    stateful_lift_fixture();
    stateful_rejection_fixture();
    stateful_spill_fixture();
#if defined(__aarch64__) && defined(__linux__)
    randomized_alu_fixture();
    randomized_jcc_fixture(0);
    randomized_jcc_fixture(1);
    direct_jump_fixture();
    undefined_flag_fixture();
#endif
    puts("AArch64 scalar and stateful USIR emission fixtures: PASS");
    return 0;
}
