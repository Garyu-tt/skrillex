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

static void expect_word_sequence(const uint8_t *code, size_t code_size,
                                 const uint32_t *words,
                                 size_t word_count) {
    assert(code_size % 4 == 0);
    assert(word_count <= code_size / 4);
    for (size_t start = 0; start + word_count <= code_size / 4;
         ++start) {
        size_t index = 0;
        while (index < word_count &&
               read_le32(code + (start + index) * 4) == words[index])
            ++index;
        if (index == word_count)
            return;
    }
    fputs("expected AArch64 word sequence was not emitted\n", stderr);
    abort();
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

static void dispatch_to(UsirProgram *program, uint32_t target) {
    UsirValue target_value =
        constant(program, usir_type_integer(32), target);
    assert(target_value);
    assert(usir_emit_effect(program, USIR_OP_DISPATCH, &target_value, 1,
                            0, 0) == USIR_STATUS_OK);
}

static void build_memory_copy_program(UsirProgram *program, unsigned bits,
                                      uint32_t source_address,
                                      uint32_t destination_address) {
    UsirType i32 = usir_type_integer(32);
    UsirType value_type = usir_type_integer(bits);
    UsirValue source = constant(program, i32, source_address);
    assert(source);
    UsirValue loaded = usir_emit_value(
        program, USIR_OP_LOAD, value_type, &source, 1, 0, 0);
    assert(loaded);
    UsirValue destination = constant(program, i32, destination_address);
    assert(destination);
    UsirValue store_inputs[2] = {destination, loaded};
    assert(usir_emit_effect(program, USIR_OP_STORE, store_inputs, 2, 0,
                            0) == USIR_STATUS_OK);
    dispatch_to(program, UINT32_C(0x1234abcd));
    assert(usir_validate(program, NULL, 0) == USIR_STATUS_OK);
}

static void build_memory_store_program(UsirProgram *program, unsigned bits,
                                       uint32_t destination_address,
                                       uint32_t value) {
    UsirType i32 = usir_type_integer(32);
    UsirType value_type = usir_type_integer(bits);
    UsirValue destination = constant(program, i32, destination_address);
    UsirValue stored = constant(program, value_type, value);
    assert(destination && stored);
    UsirValue store_inputs[2] = {destination, stored};
    assert(usir_emit_effect(program, USIR_OP_STORE, store_inputs, 2, 0,
                            0) == USIR_STATUS_OK);
    dispatch_to(program, UINT32_C(0x1234abcd));
    assert(usir_validate(program, NULL, 0) == USIR_STATUS_OK);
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

static void assert_machine_state_equal(const UsirMachine *generated,
                                       const UsirMachine *reference) {
    assert(memcmp(generated->registers, reference->registers,
                  sizeof reference->registers) == 0);
    assert(generated->flags == reference->flags);
    assert(generated->defined_flags == reference->defined_flags);
    assert(generated->memory_size == reference->memory_size);
    assert(generated->next_pc == reference->next_pc);
    assert(generated->exception == reference->exception);
    assert(generated->exited == reference->exited);
    assert(generated->memory_base == reference->memory_base);
}

static void assert_machine_equal(const UsirMachine *generated,
                                 const UsirMachine *reference) {
    assert_machine_state_equal(generated, reference);
    assert(generated->memory == reference->memory);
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

static void integer_extension_fixture(UsirOpcode opcode) {
    const int is_signed = opcode == USIR_OP_SIGN_EXTEND;
    UsirProgram program;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32), i64 = usir_type_integer(64);
    UsirValue input = constant(&program, i32, UINT64_C(0xffedcba980000001));
    UsirValue widened = usir_emit_value(&program, opcode, i64, &input, 1, 0, 0);
    assert(input && widened);
    finish(&program, widened);
    uint8_t scalar_code[64];
    SkrAarch64EmitResult emission;
    assert(skr_aarch64_emit(&program, scalar_code, sizeof scalar_code, &emission) ==
           SKR_AARCH64_EMIT_OK);
    const uint32_t scalar_extension = is_signed ? UINT32_C(0x93407c22)
                                                : UINT32_C(0x53007c22);
    expect_word_sequence(scalar_code, emission.code_size, &scalar_extension, 1);
    UsirMachine machine = {0};
    uint64_t returned;
    assert(usir_execute(&program, &machine, &returned) == USIR_STATUS_OK);
    assert(returned == (is_signed ? UINT64_C(0xffffffff80000001) : UINT64_C(0x80000001)));
#if defined(__aarch64__) && defined(__linux__)
    assert(execute_generated(scalar_code, emission.code_size) == returned);
#endif

    const unsigned widths[] = {8, 16, 32, 64};
    const uint64_t source_register = UINT64_C(0xdeadbeef80feb5ff);
    const uint64_t destination_register = UINT64_C(0xfedcba9876543210);
    for (size_t in = 0; in + 1 < sizeof widths / sizeof widths[0]; ++in) {
        for (size_t out = in + 1; out < sizeof widths / sizeof widths[0]; ++out) {
            usir_program_reset(&program);
            unsigned low_bit = widths[in] < 32 ? 8 : 0;
            input = usir_emit_value(&program,
                low_bit ? USIR_OP_GET_REGISTER_SLICE : USIR_OP_GET_REGISTER,
                usir_type_integer(widths[in]), NULL, 0, low_bit, 3);
            widened = usir_emit_value(&program, opcode,
                                        usir_type_integer(widths[out]), &input, 1, 0, 0);
            assert(input && widened);
            const int narrow_write = widths[out] == 16;
            assert(usir_emit_effect(&program,
                narrow_write ? USIR_OP_SET_REGISTER_SLICE : USIR_OP_SET_REGISTER,
                &widened, 1, 0, 5) == USIR_STATUS_OK);
            dispatch_to(&program, 0x1234);

            UsirMachine before = {.flags = 0x51, .defined_flags = 0x6f};
            before.registers[3] = source_register;
            before.registers[5] = destination_register;
            UsirMachine reference = before;
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            uint64_t source_mask = (UINT64_C(1) << widths[in]) - 1;
            uint64_t expected = (source_register >> low_bit) & source_mask;
            if (is_signed && (expected & (UINT64_C(1) << (widths[in] - 1))))
                expected |= ~source_mask;
            if (widths[out] < 64)
                expected &= (UINT64_C(1) << widths[out]) - 1;
            if (narrow_write) expected |= destination_register & ~UINT64_C(0xffff);
            assert(reference.registers[5] == expected && reference.next_pc == 0x1234);
            assert(reference.flags == before.flags && reference.defined_flags == before.defined_flags);

            size_t code_size;
            uint8_t *code = emit_machine_code(&program, &code_size);
            uint32_t base = !is_signed ? UINT32_C(0x53000129) :
                            widths[out] == 64 ? UINT32_C(0x93400129) : UINT32_C(0x13000129);
            const uint32_t words[] = {base | (widths[in] - 1u) << 10, UINT32_C(0x53003d29)};
            expect_word_sequence(code, code_size, words, is_signed && narrow_write ? 2 : 1);
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine native = before;
            assert(execute_generated_machine(code, code_size, &native) == USIR_STATUS_OK);
            assert_machine_state_equal(&native, &reference);
#endif
            free(code);
        }
    }

    const unsigned invalid[][4] = {
        {8, 8, 0, 0}, {16, 8, 0, 0}, {1, 16, 0, 0}, {24, 32, 0, 0},
        {32, 40, 0, 0}, {8, 16, 1, 0}, {8, 16, 0, 1}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        usir_program_reset(&program);
        input = constant(&program, usir_type_integer(invalid[i][0]), 0xff);
        widened = usir_emit_value(&program, opcode,
            usir_type_integer(invalid[i][1]), &input, 1, invalid[i][2], invalid[i][3]);
        assert(input && widened);
        finish(&program, widened);
        assert(usir_validate(&program, NULL, 0) == USIR_STATUS_INVALID_PROGRAM);
    }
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
    assert(generated.memory_base == reference.memory_base);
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
                       opcode == USIR_OP_GET_REGISTER_SLICE ||
                       opcode == USIR_OP_SET_REGISTER_SLICE ||
                       opcode == USIR_OP_GET_FLAG ||
                       opcode == USIR_OP_SET_FLAG ||
                       opcode == USIR_OP_UNDEFINE_FLAG ||
                       opcode == USIR_OP_SET_FLAG_IF ||
                       opcode == USIR_OP_UNDEFINE_FLAG_IF ||
                       opcode == USIR_OP_IADD ||
                       opcode == USIR_OP_ISUB ||
                       opcode == USIR_OP_IMUL ||
                       opcode == USIR_OP_IAND ||
                       opcode == USIR_OP_IOR ||
                       opcode == USIR_OP_IXOR ||
                       opcode == USIR_OP_SHL ||
                       opcode == USIR_OP_LSHR ||
                       opcode == USIR_OP_ASHR ||
                       opcode == USIR_OP_ICMP_EQ ||
                       opcode == USIR_OP_ICMP_ULT ||
                       opcode == USIR_OP_SELECT ||
                       opcode == USIR_OP_ZERO_EXTEND ||
                       opcode == USIR_OP_SIGN_EXTEND ||
                       opcode == USIR_OP_CARRY_ADD ||
                       opcode == USIR_OP_OVERFLOW_ADD ||
                       opcode == USIR_OP_OVERFLOW_SUB ||
                       opcode == USIR_OP_AUX_CARRY ||
                       opcode == USIR_OP_PARITY8 ||
                       opcode == USIR_OP_EXTRACT_BIT ||
                       opcode == USIR_OP_LOAD ||
                       opcode == USIR_OP_STORE ||
                       opcode == USIR_OP_DISPATCH ||
                       opcode == USIR_OP_DISPATCH_IF;
        assert(skr_aarch64_machine_opcode_is_supported(
                   (UsirOpcode)opcode) == expected);
    }

    usir_program_reset(&program);
    /* i16 multiplication is now supported; i1 is not a machine multiply width. */
    UsirType i1 = usir_type_integer(1);
    UsirValue narrow = constant(&program, i1, 1);
    assert(narrow && binary(&program, USIR_OP_IMUL, i1, narrow, narrow));
    dispatch_to(&program, UINT32_C(0x2000));
    assert(skr_aarch64_emit_machine(&program, output, sizeof output, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_TYPE);
    assert(result.failing_instruction == 1 && result.failing_opcode == USIR_OP_IMUL);
    for (size_t index = 0; index < sizeof output; ++index)
        assert(output[index] == 0x5a);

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

static void stateful_multiply_fixture(void) {
    const uint64_t operands[][2] = {
        {0x123, 0x38},
        {UINT64_MAX, 0x38},
        {UINT64_C(0x80000000), 3},
        {UINT64_C(0x8000000000000000), 2},
        {UINT64_C(0x0000000100000001), UINT64_C(0x0000000100000000)}
    };
    for (unsigned width = 32; width <= 64; width *= 2) {
        const UsirType type = usir_type_integer(width);
        const uint64_t mask = width == 64 ? UINT64_MAX : UINT32_MAX;
        UsirProgram program;
        usir_program_init(&program);
        const UsirValue left = usir_emit_value(&program, USIR_OP_GET_REGISTER, type,
                                               NULL, 0, 0, 0);
        const UsirValue right = usir_emit_value(&program, USIR_OP_GET_REGISTER, type,
                                                NULL, 0, 0, 1);
        assert(left && right);
        const UsirValue product = binary(&program, USIR_OP_IMUL, type, left, right);
        assert(product && usir_emit_effect(&program, USIR_OP_SET_REGISTER,
                                           &product, 1, 0, 2) == USIR_STATUS_OK);
        dispatch_to(&program, UINT32_C(0x2000));

        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        const uint32_t instruction = width == 64 ? UINT32_C(0x9b0a7d2b)
                                                 : UINT32_C(0x1b0a7d2b);
        expect_word_sequence(code, code_size, &instruction, 1);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable = prepare_generated_machine(code, code_size);
#endif
        for (size_t i = 0; i < sizeof operands / sizeof operands[0]; ++i) {
            UsirMachine reference = {
                .registers = {operands[i][0], operands[i][1], UINT64_MAX},
                .flags = 0x65, .defined_flags = 0x6f
            };
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine generated = reference;
#endif
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            assert(reference.registers[2] == ((operands[i][0] * operands[i][1]) & mask));
            assert(reference.flags == 0x65 && reference.defined_flags == 0x6f);
            assert(reference.next_pc == 0x2000 && reference.exited && !reference.exception);
#if defined(__aarch64__) && defined(__linux__)
            assert(executable.function(&generated) == USIR_STATUS_OK);
            assert_machine_equal(&generated, &reference);
#endif
        }
#if defined(__aarch64__) && defined(__linux__)
        release_generated_machine(&executable);
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void stateful_narrow_multiply_fixture(void) {
    const uint64_t operands[][2] = {{0, 255}, {255, 255}, {65535, 65535},
        {0x8000, 2}, {0x80, 2}, {0x1234, 0x4321}, {3, 7}};
    for (unsigned width=8;width<=16;width*=2) {
        const UsirType type=usir_type_integer(width);
        const uint64_t mask=UINT64_MAX>>(64-width);
        const uint64_t adjacent=UINT64_C(0x123456789abcdef0)&~mask;
        UsirProgram program;
        usir_program_init(&program);
        const UsirValue left=usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE,
            type,NULL,0,0,0);
        const UsirValue right=usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE,
            type,NULL,0,0,1);
        const UsirValue product=binary(&program, USIR_OP_IMUL, type, left,right);
        const UsirValue widened=usir_emit_value(&program, USIR_OP_ZERO_EXTEND,
            usir_type_integer(64),&product,1,0,0);
        assert(left && right && product && widened);
        assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER_SLICE,&product,1,0,2)==USIR_STATUS_OK);
        assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER,&widened,1,0,3)==USIR_STATUS_OK);
        dispatch_to(&program, UINT32_C(0x2000));
        size_t code_size;
        uint8_t *code=emit_machine_code(&program,&code_size);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable=prepare_generated_machine(code,code_size);
#endif
        for (size_t i=0;i<sizeof operands/sizeof operands[0];++i) {
            const uint64_t expected=(operands[i][0]*operands[i][1])&mask;
            UsirMachine reference={.registers={adjacent|(operands[i][0]&mask),
                adjacent|(operands[i][1]&mask),adjacent|mask,UINT64_MAX},
                .flags=0x65,.defined_flags=0x6f};
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine generated=reference;
#endif
            assert(usir_execute(&program,&reference,NULL)==USIR_STATUS_OK);
            assert(reference.registers[2]==(adjacent|expected));
            assert(reference.registers[3]==expected);
            assert(reference.flags==0x65 && reference.defined_flags==0x6f);
            assert(reference.next_pc==0x2000 && reference.exited && !reference.exception);
#if defined(__aarch64__) && defined(__linux__)
            assert(executable.function(&generated)==USIR_STATUS_OK);
            assert_machine_equal(&generated,&reference);
#endif
        }
#if defined(__aarch64__) && defined(__linux__)
        release_generated_machine(&executable);
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void stateful_shift_fixture(UsirOpcode opcode) {
    for (unsigned width = 32; width <= 64; width *= 2) {
        const UsirType type = usir_type_integer(width);
        const uint64_t counts[] = {0, 1, 2, width - 1, width, width + 1,
                                   UINT64_C(0x100000003), UINT64_MAX};
        const uint64_t words[] = {UINT64_C(0xfedcba9887654321), UINT64_C(0x7654321076543210)};
        const uint64_t mask = width == 64 ? UINT64_MAX : UINT32_MAX;
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t initial_output = UINT64_C(0x123456789abcdef0);
        UsirProgram program;
        usir_program_init(&program);
        UsirValue input = usir_emit_value(&program, USIR_OP_GET_REGISTER, type,
                                          NULL, 0, 0, 0);
        UsirValue count = usir_emit_value(&program, USIR_OP_GET_REGISTER, type,
                                          NULL, 0, 0, 1);
        assert(input && count);
        UsirValue shifted = binary(&program, opcode, type, input, count);
        assert(shifted && usir_emit_effect(&program, USIR_OP_SET_REGISTER,
                                           &shifted, 1, 0, 2) == USIR_STATUS_OK);
        dispatch_to(&program, UINT32_C(0x2000));

        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        uint32_t operation = opcode == USIR_OP_SHL ? UINT32_C(0x1aca2129) :
                             opcode == USIR_OP_LSHR ? UINT32_C(0x1aca2529) : UINT32_C(0x1aca2929);
        if (width == 64) operation |= UINT32_C(0x80000000);
        expect_word_sequence(code, code_size, &operation, 1);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable = prepare_generated_machine(code, code_size);
#endif
        for (size_t word = 0; word < sizeof words / sizeof words[0]; ++word) {
            uint64_t operand = words[word] & mask;
            for (size_t index = 0; index < sizeof counts / sizeof counts[0]; ++index) {
                uint64_t shift = counts[index] & mask;
                UsirStatus status = shift < width ? USIR_STATUS_OK : USIR_STATUS_UNDEFINED_VALUE;
                uint64_t expected = initial_output;
                if (status == USIR_STATUS_OK) {
                    if (opcode == USIR_OP_SHL)
                        expected = (operand << shift) & mask;
                    else if (opcode == USIR_OP_ASHR && (operand & sign))
                        expected = ~((~operand & mask) >> shift) & mask;
                    else
                        expected = operand >> shift;
                }
                UsirMachine reference = {.flags = 0x65, .defined_flags = 0x6f};
                reference.registers[0] = words[word];
                reference.registers[1] = counts[index];
                reference.registers[2] = initial_output;
#if defined(__aarch64__) && defined(__linux__)
                UsirMachine generated = reference;
#endif
                assert(usir_execute(&program, &reference, NULL) == status);
                assert(reference.registers[2] == expected);
                assert(reference.flags == 0x65 && reference.defined_flags == 0x6f);
#if defined(__aarch64__) && defined(__linux__)
                assert(executable.function(&generated) == status);
                assert_machine_equal(&generated, &reference);
#endif
            }
        }
#if defined(__aarch64__) && defined(__linux__)
        release_generated_machine(&executable);
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void stateful_narrow_alu_fixture(UsirOpcode operation) {
    enum {
        CF = 1u << USIR_FLAG_CARRY, PF = 1u << USIR_FLAG_PARITY, AF = 1u << USIR_FLAG_AUXILIARY,
        ZF = 1u << USIR_FLAG_ZERO, SF = 1u << USIR_FLAG_SIGN, OF = 1u << USIR_FLAG_OVERFLOW,
        DF = 1u << USIR_FLAG_DIRECTION
    };
    const int addition = operation == USIR_OP_IADD;
    for (unsigned width = 8; width <= 16; width *= 2) {
        const UsirType type = usir_type_integer(width);
        const UsirType i1 = usir_type_integer(1);
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t mask = (sign << 1) - 1;
        const uint64_t adjacent = UINT64_C(0xa5cc4321abcdef12) & ~(mask << 8);
        const struct NarrowAluCase {
            uint64_t left, right, result, flags;
        } sub_cases[] = {
            {0, 1, mask, CF | PF | AF | SF},
            {sign - 1, mask, sign, CF | SF | OF | (width == 8 ? 0 : PF)},
            {3, 3, 0, PF | ZF},
            {0x12, 3, 0x0f, PF | AF},
            {sign | 3, sign | 1, 2, 0}
        }, add_cases[] = {
            {mask, 1, 0, CF | PF | AF | ZF},
            {sign - 1, 1, sign, AF | SF | OF | (width == 8 ? 0 : PF)},
            {sign, sign, 0, CF | PF | ZF | OF},
            {0x0f, 1, 0x10, AF},
            {0x12, 3, 0x15, 0}
        };
        const struct NarrowAluCase *cases = addition ? add_cases : sub_cases;
        const size_t case_count = addition ? sizeof add_cases / sizeof add_cases[0]
                                           : sizeof sub_cases / sizeof sub_cases[0];
        UsirProgram program;
        usir_program_init(&program);
        UsirValue address = constant(&program, usir_type_integer(64), 0x201);
        UsirValue left = usir_emit_value(&program, USIR_OP_LOAD, type, &address, 1, 0, 0);
        UsirValue right = usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE, type, NULL, 0, 8, 1);
        UsirValue expected = usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE, type, NULL, 0, 8, 2);
        assert(left && right && expected);
        UsirValue result = binary(&program, operation, type, left, right);
        UsirValue output = addition ? result : binary(&program, USIR_OP_IAND, type, left, right);
        UsirValue zero = constant(&program, type, 0);
        assert(result && output && zero);
        UsirValue arithmetic[] = {left, right, result};
        const UsirOpcode overflow = addition ? USIR_OP_OVERFLOW_ADD : USIR_OP_OVERFLOW_SUB;
        const UsirValue flags[USIR_FLAG_COUNT] = {
            [USIR_FLAG_CARRY] = addition ? usir_emit_value(&program, USIR_OP_CARRY_ADD, i1, arithmetic, 3, 0, 0)
                                        : binary(&program, USIR_OP_ICMP_ULT, i1, left, right),
            [USIR_FLAG_PARITY] = usir_emit_value(&program, USIR_OP_PARITY8, i1, &result, 1, 0, 0),
            [USIR_FLAG_AUXILIARY] = usir_emit_value(&program, USIR_OP_AUX_CARRY, i1, arithmetic, 3, 0, 0),
            [USIR_FLAG_ZERO] = binary(&program, USIR_OP_ICMP_EQ, i1, result, zero),
            [USIR_FLAG_SIGN] = usir_emit_value(&program, USIR_OP_EXTRACT_BIT, i1, &result, 1, width - 1, 0),
            [USIR_FLAG_OVERFLOW] = usir_emit_value(&program, overflow, i1, arithmetic, 3, 0, 0),
            /* Verify the spill is truncated before a full comparison. */
            [USIR_FLAG_DIRECTION] = binary(&program, USIR_OP_ICMP_EQ, i1, result, expected)
        };
        for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag)
            assert(flags[flag] && usir_emit_effect(&program, USIR_OP_SET_FLAG, &flags[flag], 1, 0, flag) ==
                                      USIR_STATUS_OK);
        assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER_SLICE, &output, 1, 8, 3) == USIR_STATUS_OK);
        dispatch_to(&program, UINT32_C(0x2000));

        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable = prepare_generated_machine(code, code_size);
#endif
        for (size_t sample = 0; sample < case_count; ++sample) {
            uint8_t ram[] = {0x5a, (uint8_t)cases[sample].left, (uint8_t)(cases[sample].left >> 8), 0xa5};
            UsirMachine reference = {
                .registers = {[1] = adjacent | (cases[sample].right << 8),
                              [2] = adjacent | (cases[sample].result << 8), [3] = adjacent | (mask << 8)},
                .flags = (UINT64_C(1) << USIR_FLAG_COUNT) - 1,
                .memory_base = 0x200, .memory = ram, .memory_size = sizeof ram
            };
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine generated = reference;
#endif
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            assert(reference.flags == (cases[sample].flags | DF));
            assert(reference.defined_flags == (UINT64_C(1) << USIR_FLAG_COUNT) - 1);
            uint64_t slice = addition ? cases[sample].result : cases[sample].left & cases[sample].right;
            assert(reference.registers[3] == (adjacent | (slice << 8)));
#if defined(__aarch64__) && defined(__linux__)
            assert(executable.function(&generated) == USIR_STATUS_OK);
            assert_machine_equal(&generated, &reference);
#endif
        }
#if defined(__aarch64__) && defined(__linux__)
        release_generated_machine(&executable);
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void stateful_narrow_xor_fixture(void) {
    enum {
        PF = 1u << USIR_FLAG_PARITY, AF = 1u << USIR_FLAG_AUXILIARY,
        ZF = 1u << USIR_FLAG_ZERO, SF = 1u << USIR_FLAG_SIGN,
        DF = 1u << USIR_FLAG_DIRECTION, ALL_FLAGS = (1u << USIR_FLAG_COUNT) - 1
    };
    for (unsigned width = 8; width <= 16; width *= 2) {
        const UsirType type = usir_type_integer(width);
        const UsirType i1 = usir_type_integer(1);
        const uint64_t sign = UINT64_C(1) << (width - 1);
        const uint64_t mask = (sign << 1) - 1;
        const uint64_t high = UINT64_C(0x0123456789abcdef) & ~mask;
        const struct { uint64_t left, right; unsigned flags; } cases[] = {
            {mask, mask, PF | ZF},
            {sign | 1, 0, SF | (width == 8 ? PF : 0)},
            {0xff, 0, PF | (width == 8 ? SF : 0)},
            {2, 3, 0}
        };
        UsirProgram program;
        usir_program_init(&program);
        UsirValue left = usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE, type, NULL, 0, 0, 0);
        UsirValue right = usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE, type, NULL, 0, 0, 1);
        UsirValue result = binary(&program, USIR_OP_IXOR, type, left, right);
        UsirValue cleared = constant(&program, i1, 0);
        UsirValue zero = constant(&program, type, 0);
        assert(result && cleared && zero);
        const UsirValue flags[USIR_FLAG_COUNT] = {
            [USIR_FLAG_CARRY] = cleared,
            [USIR_FLAG_PARITY] = usir_emit_value(&program, USIR_OP_PARITY8, i1, &result, 1, 0, 0),
            [USIR_FLAG_ZERO] = binary(&program, USIR_OP_ICMP_EQ, i1, result, zero),
            [USIR_FLAG_SIGN] = usir_emit_value(&program, USIR_OP_EXTRACT_BIT, i1, &result, 1, width - 1, 0),
            [USIR_FLAG_OVERFLOW] = cleared
        };
        for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag) {
            if (flags[flag])
                assert(usir_emit_effect(&program, USIR_OP_SET_FLAG, &flags[flag], 1, 0, flag) ==
                       USIR_STATUS_OK);
        }
        assert(usir_emit_effect(&program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_AUXILIARY) ==
               USIR_STATUS_OK);
        assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER_SLICE, &result, 1, 0, 0) ==
               USIR_STATUS_OK);
        dispatch_to(&program, 0x2000);

        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        const uint32_t eor = UINT32_C(0x4a0a012b);
        expect_word_sequence(code, code_size, &eor, 1);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable = prepare_generated_machine(code, code_size);
#endif
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            UsirMachine reference = {
                .registers = {high | cases[sample].left, ~mask | cases[sample].right},
                .flags = ALL_FLAGS, .defined_flags = ALL_FLAGS
            };
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine generated = reference;
#endif
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            assert(reference.registers[0] == (high | (cases[sample].left ^ cases[sample].right)));
            assert(reference.flags == (cases[sample].flags | AF | DF));
            assert(reference.defined_flags == (ALL_FLAGS & ~AF));
#if defined(__aarch64__) && defined(__linux__)
            assert(executable.function(&generated) == USIR_STATUS_OK);
            assert_machine_equal(&generated, &reference);
#endif
        }
#if defined(__aarch64__) && defined(__linux__)
        release_generated_machine(&executable);
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void guarded_flag_read_fixture(void) {
    UsirProgram p;
    usir_program_init(&p);
    const UsirType i1=usir_type_integer(1),i64=usir_type_integer(64);
    const UsirValue reg=usir_emit_value(&p,USIR_OP_GET_REGISTER,i64,NULL,0,0,0);
    const UsirValue guard=usir_emit_value(&p,USIR_OP_EXTRACT_BIT,i1,&reg,1,0,0);
    const UsirValue cf=usir_emit_value(&p,USIR_OP_GET_FLAG,i1,&guard,1,0,USIR_FLAG_CARRY);
    const UsirValue yes=constant(&p,i64,1),no=constant(&p,i64,0);
    const UsirValue inputs[]={cf,yes,no};
    const UsirValue value=usir_emit_value(&p,USIR_OP_SELECT,i64,inputs,3,0,0);
    assert(value && usir_emit_effect(&p,USIR_OP_SET_REGISTER,&value,1,0,1)==USIR_STATUS_OK);
    dispatch_to(&p,UINT32_C(0x2000));
    size_t size;
    uint8_t *code=emit_machine_code(&p,&size);
#if defined(__aarch64__) && defined(__linux__)
    ExecutableMachine executable=prepare_generated_machine(code,size);
#endif
    for (unsigned active=0;active<2;++active)
    for (unsigned defined=0;defined<2;++defined)
    for (unsigned bit=0;bit<2;++bit) {
        UsirMachine reference={.registers={active,UINT64_MAX},.flags=bit,.defined_flags=defined};
#if defined(__aarch64__) && defined(__linux__)
        UsirMachine generated=reference;
#endif
        const UsirStatus expected=active&&!defined?USIR_STATUS_UNDEFINED_VALUE:USIR_STATUS_OK;
        assert(usir_execute(&p,&reference,NULL)==expected);
        assert(reference.registers[1]==(active&&!defined?UINT64_MAX:active?bit:0));
#if defined(__aarch64__) && defined(__linux__)
        assert(executable.function(&generated)==expected);
        assert_machine_equal(&generated,&reference);
#endif
    }
#if defined(__aarch64__) && defined(__linux__)
    release_generated_machine(&executable);
#endif
    free(code);
    usir_program_free(&p);
}

static void stateful_select_and_flag_guard_fixture(void) {
    enum { CF = 1u << USIR_FLAG_CARRY, OF = 1u << USIR_FLAG_OVERFLOW,
           DF = 1u << USIR_FLAG_DIRECTION };
    const uint64_t left = UINT64_C(0xfedc432176541082);
    const uint64_t right = UINT64_C(0x001002409a0a2105);
    const uint64_t alternative = UINT64_C(0x12348765abcdef68);
    const uint64_t initial_output = UINT64_C(0xa1975482cf496318);
    for (unsigned width = 8; width <= 64; width *= 2) {
        const UsirType type = usir_type_integer(width);
        const UsirType i1 = usir_type_integer(1);
        const uint64_t mask = width == 64 ? UINT64_MAX : (UINT64_C(1) << width) - 1;
        UsirProgram program;
        usir_program_init(&program);
        UsirValue controls = usir_emit_value(&program, USIR_OP_GET_REGISTER, usir_type_integer(32),
                                             NULL, 0, 0, 0);
        assert(controls);
        UsirValue condition = usir_emit_value(&program, USIR_OP_EXTRACT_BIT, i1, &controls, 1, 0, 0);
        UsirValue flag_value = usir_emit_value(&program, USIR_OP_EXTRACT_BIT, i1, &controls, 1, 1, 0);
        UsirValue undefine = usir_emit_value(&program, USIR_OP_EXTRACT_BIT, i1, &controls, 1, 2, 0);
        UsirValue first = constant(&program, type, left);
        UsirValue second = constant(&program, type, right);
        assert(condition && flag_value && undefine && first && second);
        const UsirValue select[] = {condition, binary(&program, USIR_OP_IOR, type, first, second),
                                    constant(&program, type, alternative)};
        assert(select[1] && select[2]);
        UsirValue output = usir_emit_value(&program, USIR_OP_SELECT, type, select, 3, 0, 0);
        assert(output);
        const UsirOpcode store = width < 32 ? USIR_OP_SET_REGISTER_SLICE : USIR_OP_SET_REGISTER;
        assert(usir_emit_effect(&program, store, &output, 1, width < 32 ? 8 : 0, 3) == USIR_STATUS_OK);
        const UsirValue set[] = {condition, flag_value};
        assert(usir_emit_effect(&program, USIR_OP_SET_FLAG_IF, set, 2, 0, USIR_FLAG_CARRY) == USIR_STATUS_OK);
        assert(usir_emit_effect(&program, USIR_OP_UNDEFINE_FLAG_IF, &undefine, 1,
                                0, USIR_FLAG_OVERFLOW) == USIR_STATUS_OK);
        dispatch_to(&program, UINT32_C(0x2000));

        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable = prepare_generated_machine(code, code_size);
#endif
        for (unsigned input = 0; input < 16; ++input) {
            const uint64_t initial_flags = DF | OF | CF;
            const uint64_t initial_defined = DF | ((input & 8) ? CF | OF : 0);
            UsirMachine reference = {
                .registers = {[0] = input, [3] = initial_output},
                .flags = initial_flags, .defined_flags = initial_defined
            };
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine generated = reference;
#endif
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            const uint64_t chosen = ((input & 1) ? left | right : alternative) & mask;
            const uint64_t expected = width < 32 ? (initial_output & ~(mask << 8)) | (chosen << 8) : chosen;
            assert(reference.registers[3] == expected);
            assert(reference.flags == ((input & 1) && !(input & 2) ? initial_flags & ~(uint64_t)CF
                                                                 : initial_flags));
            uint64_t defined = initial_defined | ((input & 1) ? CF : 0);
            if (input & 4) defined &= ~(uint64_t)OF;
            assert(reference.defined_flags == defined);
#if defined(__aarch64__) && defined(__linux__)
            assert(executable.function(&generated) == USIR_STATUS_OK);
            assert_machine_equal(&generated, &reference);
#endif
        }
#if defined(__aarch64__) && defined(__linux__)
        release_generated_machine(&executable);
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void stateful_register_slice_rejection_fixture(void) {
    for (unsigned width = 8; width <= 16; width *= 2) {
        const unsigned offset = 64 - width;
        UsirProgram program;
        usir_program_init(&program);
        UsirValue slice = usir_emit_value(&program, USIR_OP_GET_REGISTER_SLICE,
                                          usir_type_integer(width), NULL, 0, offset, 0);
        assert(slice && usir_emit_effect(&program, USIR_OP_SET_REGISTER_SLICE,
                                         &slice, 1, offset, 31) == USIR_STATUS_OK);
        dispatch_to(&program, UINT32_C(0x2000));
        SkrAarch64EmitResult result;
        assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) == SKR_AARCH64_EMIT_OK);
        for (size_t index = 0; index < 2; ++index) {
            program.instructions[index].immediate = offset + 1;
            assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) ==
                   SKR_AARCH64_EMIT_INVALID_PROGRAM);
            program.instructions[index].immediate = offset;
        }
        usir_program_free(&program);
    }
}

static void stateful_memory_type_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirValue address = constant(
        &program, usir_type_integer(16), UINT32_C(0x1000));
    assert(address);
    UsirValue loaded = usir_emit_value(
        &program, USIR_OP_LOAD, usir_type_integer(64), &address, 1, 0, 0);
    assert(loaded);
    dispatch_to(&program, UINT32_C(0x2000));
    assert(usir_validate(&program, NULL, 0) == USIR_STATUS_OK);

    uint8_t output[128];
    memset(output, 0xa5, sizeof output);
    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit_machine(&program, output, sizeof output,
                                    &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_TYPE);
    assert(result.failing_instruction == 1 &&
           result.failing_opcode == USIR_OP_LOAD);
    for (size_t index = 0; index < sizeof output; ++index)
        assert(output[index] == 0xa5);
    usir_program_free(&program);
}

static void stateful_memory_qword_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirType i64 = usir_type_integer(64);
    UsirValue address = usir_emit_value(&program, USIR_OP_GET_REGISTER, i64,
                                        NULL, 0, 0, 0);
    const uint64_t value = UINT64_C(0xe1786a5240312abc);
    UsirValue input = constant(&program, i64, value);
    const UsirValue store[] = {address, input};
    assert(address && input);
    assert(usir_emit_effect(&program, USIR_OP_STORE, store, 2, 0, 0) ==
           USIR_STATUS_OK);
    UsirValue output = usir_emit_value(&program, USIR_OP_LOAD, i64, &address, 1, 0, 0);
    assert(output && usir_emit_effect(&program, USIR_OP_SET_REGISTER,
                                      &output, 1, 0, 1) == USIR_STATUS_OK);
    dispatch_to(&program, UINT32_C(0x2000));
    size_t code_size;
    uint8_t *code = emit_machine_code(&program, &code_size);
    for (unsigned wraps = 0; wraps <= 1; ++wraps) {
        uint8_t ref_bytes[17], gen_bytes[17];
        memset(ref_bytes, 0xa5, sizeof ref_bytes);
        memcpy(gen_bytes, ref_bytes, sizeof gen_bytes);
        UsirMachine reference = {0};
        reference.memory = ref_bytes + 1;
        reference.memory_size = sizeof ref_bytes - 1;
        reference.memory_base = UINT64_MAX - 7;
        reference.registers[0] = reference.memory_base + wraps;
        UsirMachine generated = reference;
        generated.memory = gen_bytes + 1;
        UsirStatus status = wraps ? USIR_STATUS_MEMORY_FAULT : USIR_STATUS_OK;
        assert(usir_execute(&program, &reference, NULL) == status);
        assert(reference.registers[1] == (wraps ? 0 : value));
        for (unsigned byte = 0; byte < 8; ++byte)
            assert(ref_bytes[1 + byte] == (wraps ? 0xa5 : (uint8_t)(value >> (byte * 8))));
        assert(ref_bytes[0] == 0xa5 && ref_bytes[9] == 0xa5);
#if defined(__aarch64__) && defined(__linux__)
        assert(execute_generated_machine(code, code_size, &generated) == status);
        assert_machine_state_equal(&generated, &reference);
        assert(!memcmp(gen_bytes, ref_bytes, sizeof gen_bytes));
#else
        (void)generated;
#endif
    }
    free(code);
    usir_program_free(&program);
}

static void stateful_memory_success_fixture(void) {
    static const unsigned widths[] = {8, 16, 32};
    static const uint32_t load_i16_words[] = {
        UINT32_C(0x3940014b), /* ldrb w11,[x10] */
        UINT32_C(0x3940054c), /* ldrb w12,[x10,#1] */
        UINT32_C(0x2a0c216b)  /* orr w11,w11,w12,lsl #8 */
    };
    static const uint32_t store_i16_words[] = {
        UINT32_C(0x3900014b), /* strb w11,[x10] */
        UINT32_C(0x53087d6b), /* lsr w11,w11,#8 */
        UINT32_C(0x3900054b)  /* strb w11,[x10,#1] */
    };
    static const uint32_t width_i16_words[] = {
        UINT32_C(0xf100099f), /* cmp x12,#2 */
        UINT32_C(0x54000042)  /* b.hs +8 */
    };

    for (size_t width_index = 0;
         width_index < sizeof widths / sizeof widths[0];
         ++width_index) {
        unsigned bits = widths[width_index];
        unsigned bytes = bits / 8;
        const uint64_t base = UINT64_C(0x1000);
        const size_t memory_size = 31;
        const size_t source_offset = memory_size - bytes;
        const size_t destination_offset = 17;
        UsirProgram program;
        usir_program_init(&program);
        build_memory_copy_program(
            &program, bits, (uint32_t)(base + source_offset),
            (uint32_t)(base + destination_offset));
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);

        if (bits == 16) {
            expect_word_sequence(
                code, code_size, load_i16_words,
                sizeof load_i16_words / sizeof load_i16_words[0]);
            expect_word_sequence(
                code, code_size, store_i16_words,
                sizeof store_i16_words / sizeof store_i16_words[0]);
            expect_word_sequence(
                code, code_size, width_i16_words,
                sizeof width_i16_words / sizeof width_i16_words[0]);
        }

        uint8_t reference_memory[32];
        uint8_t generated_memory[32];
        for (size_t index = 0; index < sizeof reference_memory; ++index)
            reference_memory[index] = (uint8_t)(index * 7 + 3);
        memcpy(generated_memory, reference_memory,
               sizeof generated_memory);
        uint8_t source_bytes[4] = {0};
        memcpy(source_bytes, reference_memory + source_offset, bytes);

        UsirMachine reference = {0};
        reference.memory = reference_memory;
        reference.memory_size = memory_size;
        reference.memory_base = base;
        reference.next_pc = UINT64_C(0xfeedface);
        reference.exception = UINT32_C(0x5a5a5a5a);
        reference.exited = 1;
        UsirMachine generated = reference;
        generated.memory = generated_memory;
        assert(usir_execute(&program, &reference, NULL) ==
               USIR_STATUS_OK);
        assert(memcmp(reference_memory + destination_offset,
                      source_bytes, bytes) == 0);
#if defined(__aarch64__) && defined(__linux__)
        assert(execute_generated_machine(code, code_size, &generated) ==
               USIR_STATUS_OK);
        assert_machine_state_equal(&generated, &reference);
        assert(memcmp(generated_memory, reference_memory,
                      sizeof generated_memory) == 0);
#else
        (void)generated;
#endif

        if (width_index == 0) {
            uint8_t *short_output = malloc(code_size - 1);
            assert(short_output);
            memset(short_output, 0xa5, code_size - 1);
            SkrAarch64EmitResult result;
            assert(skr_aarch64_emit_machine(
                       &program, short_output, code_size - 1, &result) ==
                   SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
            assert(result.code_size == code_size);
            for (size_t index = 0; index < code_size - 1; ++index)
                assert(short_output[index] == 0xa5);
            free(short_output);
        }

        free(code);
        usir_program_free(&program);
    }
}

static void stateful_memory_constant_store_fixture(void) {
    static const unsigned widths[] = {8, 16, 32};
    const uint64_t base = UINT64_C(0x2000);
    const size_t memory_size = 31;
    const uint32_t stored_value = UINT32_C(0xa1b2c3d4);

    for (size_t width_index = 0;
         width_index < sizeof widths / sizeof widths[0];
         ++width_index) {
        unsigned bits = widths[width_index];
        unsigned bytes = bits / 8;
        size_t destination_offset = memory_size - bytes;
        UsirProgram program;
        usir_program_init(&program);
        build_memory_store_program(
            &program, bits, (uint32_t)(base + destination_offset),
            stored_value);
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);

        uint8_t reference_memory[32];
        uint8_t generated_memory[32];
        memset(reference_memory, 0x5c, sizeof reference_memory);
        memcpy(generated_memory, reference_memory,
               sizeof generated_memory);
        UsirMachine reference = {0};
        reference.memory = reference_memory;
        reference.memory_size = memory_size;
        reference.memory_base = base;
        reference.exception = UINT32_C(0x77777777);
        reference.exited = 1;
        UsirMachine generated = reference;
        generated.memory = generated_memory;

        assert(usir_execute(&program, &reference, NULL) ==
               USIR_STATUS_OK);
        for (unsigned byte = 0; byte < bytes; ++byte)
            assert(reference_memory[destination_offset + byte] ==
                   (uint8_t)(stored_value >> (byte * 8)));
        assert(reference_memory[memory_size] == 0x5c);
#if defined(__aarch64__) && defined(__linux__)
        assert(execute_generated_machine(code, code_size, &generated) ==
               USIR_STATUS_OK);
        assert_machine_state_equal(&generated, &reference);
        assert(memcmp(generated_memory, reference_memory,
                      sizeof generated_memory) == 0);
#else
        (void)generated;
#endif
        free(code);
        usir_program_free(&program);
    }
}

static void stateful_memory_fault_fixture(void) {
    typedef struct MemoryFaultCase {
        uint32_t address;
        size_t memory_size;
        unsigned bits;
        int null_memory;
        int load_fault;
    } MemoryFaultCase;
    static const MemoryFaultCase cases[] = {
        {UINT32_C(0x1000), 16, 32, 1, 1},
        {UINT32_C(0x0fff), 16, 8, 0, 1},
        {UINT32_C(0x1010), 16, 8, 0, 1},
        {UINT32_C(0x100f), 16, 16, 0, 0},
        {UINT32_C(0x100e), 16, 32, 0, 0}
    };
    const uint64_t base = UINT64_C(0x1000);

    for (size_t case_index = 0;
         case_index < sizeof cases / sizeof cases[0]; ++case_index) {
        const MemoryFaultCase *test = &cases[case_index];
        UsirProgram program;
        usir_program_init(&program);
        if (case_index == 0) {
            UsirValue flag = usir_emit_value(
                &program, USIR_OP_GET_FLAG, usir_type_integer(1), NULL,
                0, 0, USIR_FLAG_ZERO);
            assert(flag);
        }
        if (test->load_fault)
            build_memory_copy_program(&program, test->bits, test->address,
                                      UINT32_C(0x1004));
        else
            build_memory_store_program(&program, test->bits,
                                       test->address,
                                       UINT32_C(0xa1b2c3d4));
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);

        uint8_t reference_memory[16];
        uint8_t generated_memory[16];
        uint8_t original_memory[16];
        for (size_t index = 0; index < sizeof reference_memory; ++index)
            reference_memory[index] = (uint8_t)(0xd0 + index);
        memcpy(generated_memory, reference_memory,
               sizeof generated_memory);
        memcpy(original_memory, reference_memory,
               sizeof original_memory);

        UsirMachine reference = {0};
        reference.memory = test->null_memory ? NULL : reference_memory;
        reference.memory_size = test->memory_size;
        reference.memory_base = base;
        reference.defined_flags =
            UINT64_C(1) << USIR_FLAG_ZERO;
        reference.next_pc = UINT64_C(0x1122334455667788);
        reference.exception = UINT32_C(0xa5a5a5a5);
        reference.exited = 1;
        UsirMachine generated = reference;
        generated.memory =
            test->null_memory ? NULL : generated_memory;

        assert(usir_execute(&program, &reference, NULL) ==
               USIR_STATUS_MEMORY_FAULT);
        assert(memcmp(reference_memory, original_memory,
                      sizeof reference_memory) == 0);
#if defined(__aarch64__) && defined(__linux__)
        ExecutableMachine executable =
            prepare_generated_machine(code, code_size);
        assert(executable.function(&generated) ==
               USIR_STATUS_MEMORY_FAULT);
        /* A second fault proves that the shared error exit restored SP. */
        assert(executable.function(&generated) ==
               USIR_STATUS_MEMORY_FAULT);
        if (case_index == 0) {
            UsirMachine undefined_reference = reference;
            undefined_reference.defined_flags = 0;
            undefined_reference.exception = UINT32_C(0x5a5a5a5a);
            undefined_reference.exited = 1;
            UsirMachine undefined_generated = undefined_reference;
            assert(usir_execute(&program, &undefined_reference, NULL) ==
                   USIR_STATUS_UNDEFINED_VALUE);
            assert(executable.function(&undefined_generated) ==
                   USIR_STATUS_UNDEFINED_VALUE);
            assert_machine_equal(&undefined_generated,
                                 &undefined_reference);
        }
        release_generated_machine(&executable);
        assert_machine_state_equal(&generated, &reference);
        assert(memcmp(generated_memory, original_memory,
                      sizeof generated_memory) == 0);
#else
        (void)generated;
#endif
        free(code);
        usir_program_free(&program);
    }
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

/* Decode the emitted move-wide instructions on any host, not just AArch64. */
static uint64_t decode_move_wide(const uint8_t *code, unsigned moves,
                                 unsigned bits, unsigned destination) {
    uint64_t value = 0;
    uint64_t width_mask = bits == 32 ? UINT32_MAX : UINT64_MAX;
    for (unsigned i = 0; i < moves; ++i) {
        const uint8_t *p = code + 4 * i;
        uint32_t word = (uint32_t)p[0] | (uint32_t)p[1] << 8 |
                        (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        assert((word >> 31) == (bits == 64));
        assert((word & 31u) == destination);
        unsigned shift = ((word >> 21) & 3u) * 16;
        assert(shift < bits);
        uint64_t part = (uint64_t)((word >> 5) & 0xffffu) << shift;
        uint32_t opcode = word & UINT32_C(0x7f800000);
        if (i == 0) {
            assert(opcode == UINT32_C(0x12800000) ||
                   opcode == UINT32_C(0x52800000));
            value = opcode == UINT32_C(0x12800000) ? ~part : part;
        } else {
            assert(opcode == UINT32_C(0x72800000));
            value = (value & ~(UINT64_C(0xffff) << shift)) | part;
        }
    }
    return value & width_mask;
}

static void move_wide_constants(void) {
    const uint16_t samples[] = {0, UINT16_MAX, 1, 0x8001};
    for (unsigned bits = 32; bits <= 64; bits += 32) {
        unsigned cases = 1u << (bits / 8);
        for (unsigned pattern = 0; pattern < cases; ++pattern) {
            uint64_t value = 0;
            unsigned zeros = 0, ones = 0;
            for (unsigned lane = 0; lane < bits / 16; ++lane) {
                uint16_t part = samples[(pattern >> (2 * lane)) & 3];
                value |= (uint64_t)part << (16 * lane);
                zeros += part == 0;
                ones += part == UINT16_MAX;
            }
            unsigned moves = bits / 16 - (zeros > ones ? zeros : ones);
            if (!moves) moves = 1;
            UsirProgram p;
            usir_program_init(&p);
            finish(&p, constant(&p, usir_type_integer(bits), value));
            UsirMachine machine = {0};
            uint64_t reference;
            assert(usir_execute(&p, &machine, &reference) == USIR_STATUS_OK);
            assert(reference == value);
            SkrAarch64EmitResult result;
            uint8_t code[24];
            assert(skr_aarch64_emit(&p, NULL, 0, &result) == SKR_AARCH64_EMIT_OK);
            size_t required = (moves + 2) * 4;
            assert(result.code_size == required);
            memset(code, 0xa5, sizeof code);
            assert(skr_aarch64_emit(&p, code, required - 1, &result) ==
                   SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
            assert(result.code_size == required);
            for (size_t i = 0; i < sizeof code; ++i) assert(code[i] == 0xa5);
            assert(skr_aarch64_emit(&p, code, required, &result) == SKR_AARCH64_EMIT_OK);
            assert(result.code_size == required);
            assert(decode_move_wide(code, moves, bits, 1) == reference);
            for (size_t i = required; i < sizeof code; ++i) assert(code[i] == 0xa5);
#if defined(__aarch64__) && defined(__linux__)
            assert(execute_generated(code, result.code_size) == reference);
#endif
            usir_program_free(&p);
        }
    }
}


/* A sizing query is NULL/0, not NULL/nonzero. An optional result pointer
 * must not change refusal, sizing, or emitted bytes. Reuse a populated result
 * to expose stale diagnostic metadata across invalid arguments and retries. */
static void move_wide_argument_retry(
    SkrAarch64EmitStatus (*emit)(const UsirProgram *, uint8_t *, size_t,
                                 SkrAarch64EmitResult *),
    const UsirProgram *program, uint8_t *code, const uint8_t *baseline,
    size_t required, size_t capacity, SkrAarch64EmitResult *result) {
    assert(emit(program, NULL, required, result) == SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    assert(result->status == SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    assert(result->code_size == 0 && result->instruction_count == 0);
    assert(result->failing_instruction == SIZE_MAX);
    assert(result->failing_opcode == USIR_OP_INVALID && result->error[0] != '\0');
    assert(emit(program, NULL, 0, result) == SKR_AARCH64_EMIT_OK);
    assert(result->status == SKR_AARCH64_EMIT_OK && result->error[0] == '\0');
    assert(result->code_size == required && result->instruction_count == required / 4);
    assert(result->failing_instruction == SIZE_MAX && result->failing_opcode == USIR_OP_INVALID);
    assert(emit(program, NULL, 0, NULL) == SKR_AARCH64_EMIT_OK);
    assert(emit(program, NULL, required, NULL) == SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    memset(code, 0xa5, capacity);
    assert(emit(program, code, required - 1, NULL) == SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    for (size_t i = 0; i < capacity; ++i) assert(code[i] == 0xa5);
    assert(emit(program, code, capacity, NULL) == SKR_AARCH64_EMIT_OK);
    assert(memcmp(code, baseline, capacity) == 0);
}

/* The stateful emitter materializes a width-normalized value in x9/w9,
 * spills it, then consumes it through a guest register write. */
static void stateful_move_wide_constants(void) {
    const uint16_t samples[] = {0, UINT16_MAX, 1, 0x8081};
    for (unsigned width = 8; width <= 64; width *= 2) {
        const unsigned bits = width == 64 ? 64 : 32;
        const uint64_t mask = UINT64_MAX >> (64 - width);
        const unsigned lanes = (width + 15) / 16;
        const unsigned cases = 1u << (2 * lanes);
        for (unsigned pattern = 0; pattern < cases; ++pattern) {
            uint64_t value = 0;
            for (unsigned lane = 0; lane < lanes; ++lane)
                value |= (uint64_t)samples[(pattern >> (2 * lane)) & 3] << (16 * lane);
            const uint64_t expected = value & mask;
            value = expected | ~mask; /* Upper bits must not leak into the spill. */
            unsigned zeros = 0, ones = 0;
            for (unsigned shift = 0; shift < bits; shift += 16) {
                const uint16_t lane = (uint16_t)(expected >> shift);
                zeros += lane == 0;
                ones += lane == UINT16_MAX;
            }
            unsigned moves = bits / 16 - (zeros > ones ? zeros : ones);
            if (!moves) moves = 1;

            UsirProgram program;
            usir_program_init(&program);
            UsirValue v = constant(&program, usir_type_integer(width), value);
            assert(v == 1);
            if (width < 32)
                v = usir_emit_value(&program, USIR_OP_ZERO_EXTEND,
                    usir_type_integer(32), &v, 1, 0, 0);
            assert(v && usir_emit_effect(&program, USIR_OP_SET_REGISTER,
                                         &v, 1, 0, 2) == USIR_STATUS_OK);
            dispatch_to(&program, UINT32_C(0x2000));
            UsirMachine reference = {.registers = {0, 0, UINT64_MAX}};
#if defined(__aarch64__) && defined(__linux__)
            UsirMachine generated = reference;
#endif
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            assert(reference.registers[2] == expected);
            assert(reference.next_pc == 0x2000 && reference.exited && !reference.exception);

            SkrAarch64EmitResult result;
            assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) ==
                   SKR_AARCH64_EMIT_OK);
            size_t required = result.code_size;
            uint8_t *code = malloc(required + 4);
            assert(code);
            memset(code, 0xa5, required + 4);
            assert(skr_aarch64_emit_machine(&program, code, required - 1, &result) ==
                   SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
            assert(result.code_size == required);
            for (size_t i = 0; i < required + 4; ++i) assert(code[i] == 0xa5);
            assert(skr_aarch64_emit_machine(&program, code, required, &result) ==
                   SKR_AARCH64_EMIT_OK);
            assert(result.code_size == required);
            /* Three fixed prologue words and one stack adjustment for this program. */
            assert(required >= (4 + moves + 1) * 4);
            assert(decode_move_wide(code + 16, moves, bits, 9) == expected);
            assert(read_le32(code + 16 + moves * 4) == UINT32_C(0xf90003e9));
            for (size_t i = required; i < required + 4; ++i) assert(code[i] == 0xa5);
            /* Exercise every short stateful output capacity before retrying
             * into the same buffer with excess room. */
            uint8_t *baseline = malloc(required + 4);
            assert(baseline);
            memcpy(baseline, code, required + 4);
            for (size_t capacity = 0; capacity < required; ++capacity) {
                memset(code, 0xa5, required + 4);
                assert(skr_aarch64_emit_machine(&program, code, capacity, &result) ==
                       SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
                assert(result.code_size == required);
                assert(result.status == SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
                assert(result.error[0] != '\0');
                assert(result.instruction_count == required / 4);
                assert(result.failing_instruction == SIZE_MAX);
                assert(result.failing_opcode == USIR_OP_INVALID);
                for (size_t i = 0; i < required + 4; ++i) assert(code[i] == 0xa5);
                assert(skr_aarch64_emit_machine(&program, code, required + 4, &result) ==
                       SKR_AARCH64_EMIT_OK);
                assert(result.code_size == required);
                assert(result.status == SKR_AARCH64_EMIT_OK);
                assert(result.error[0] == '\0');
                assert(result.instruction_count == required / 4);
                assert(result.failing_instruction == SIZE_MAX);
                assert(result.failing_opcode == USIR_OP_INVALID);
                assert(memcmp(code, baseline, required + 4) == 0);
            }
            move_wide_argument_retry(skr_aarch64_emit_machine, &program, code,
                                     baseline, required, required + 4, &result);
            free(baseline);
#if defined(__aarch64__) && defined(__linux__)
            assert(execute_generated_machine(code, required, &generated) == USIR_STATUS_OK);
            assert_machine_equal(&generated, &reference);
#endif
            free(code);
            usir_program_free(&program);
        }
    }
}


/* Exercise every scalar SSA destination with adjacent variable-size sequences.
 * The independent decoder must reconstruct each constant at its own offset. */
static void scalar_move_wide_register_budget(void) {
    const uint64_t samples[] = {
        0, UINT64_MAX, UINT64_C(0x12340000),
        UINT64_C(0xffffabcdffffffff), UINT64_C(0x8001000200030004),
        UINT64_C(0x000000000001ffff)
    };
    for (unsigned bits = 32; bits <= 64; bits += 32) {
        for (unsigned phase = 0; phase < 6; ++phase) {
            UsirProgram program;
            usir_program_init(&program);
            uint64_t values[SKR_AARCH64_MAX_SSA_VALUES];
            unsigned lengths[SKR_AARCH64_MAX_SSA_VALUES];
            size_t required = 8; /* Return move and RET. */
            UsirValue last = 0;
            for (unsigned reg = 1; reg <= SKR_AARCH64_MAX_SSA_VALUES; ++reg) {
                uint64_t value = samples[(reg + phase) % 6];
                if (bits == 32) value &= UINT32_MAX;
                unsigned zeros = 0, ones = 0;
                for (unsigned shift = 0; shift < bits; shift += 16) {
                    uint16_t lane = (uint16_t)(value >> shift);
                    zeros += lane == 0;
                    ones += lane == UINT16_MAX;
                }
                unsigned moves = bits / 16 - (zeros > ones ? zeros : ones);
                if (!moves) moves = 1;
                values[reg - 1] = value;
                lengths[reg - 1] = moves;
                required += moves * 4;
                last = constant(&program, usir_type_integer(bits), value);
                assert(last == reg);
            }
            finish(&program, last);
            UsirMachine machine = {0};
            uint64_t reference;
            assert(usir_execute(&program, &machine, &reference) == USIR_STATUS_OK);
            assert(reference == values[last - 1]);
            SkrAarch64EmitResult result;
            uint8_t code[SKR_AARCH64_MAX_SSA_VALUES * 16 + 12];
            memset(code, 0xa5, sizeof code);
            assert(skr_aarch64_emit(&program, NULL, 0, &result) == SKR_AARCH64_EMIT_OK);
            assert(result.code_size == required);
            assert(skr_aarch64_emit(&program, code, required - 1, &result) ==
                   SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
            assert(result.code_size == required);
            for (size_t i = 0; i < sizeof code; ++i) assert(code[i] == 0xa5);
            assert(skr_aarch64_emit(&program, code, required, &result) == SKR_AARCH64_EMIT_OK);
            assert(result.code_size == required);
            size_t offset = 0;
            for (unsigned reg = 1; reg <= SKR_AARCH64_MAX_SSA_VALUES; ++reg) {
                unsigned moves = lengths[reg - 1];
                assert(decode_move_wide(code + offset, moves, bits, reg) == values[reg - 1]);
                offset += moves * 4;
            }
            assert(offset + 8 == required);
            uint32_t return_move = bits == 64 ? UINT32_C(0xaa0003e0) : UINT32_C(0x2a0003e0);
            assert(read_le32(code + offset) == (return_move | ((uint32_t)last << 16)));
            assert(read_le32(code + offset + 4) == UINT32_C(0xd65f03c0));
            for (size_t i = required; i < sizeof code; ++i) assert(code[i] == 0xa5);
            /* Every short capacity must refuse before the first write, even
             * at instruction boundaries. Retry into the same buffer, with
             * extra room, and require the same bytes and untouched tail. */
            uint8_t expected[sizeof code];
            memcpy(expected, code, sizeof expected);
            for (size_t capacity = 0; capacity < required; ++capacity) {
                memset(code, 0xa5, sizeof code);
                assert(skr_aarch64_emit(&program, code, capacity, &result) ==
                       SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
                assert(result.code_size == required);
                assert(result.status == SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
                assert(result.error[0] != '\0');
                assert(result.instruction_count == required / 4);
                assert(result.failing_instruction == SIZE_MAX);
                assert(result.failing_opcode == USIR_OP_INVALID);
                for (size_t i = 0; i < sizeof code; ++i) assert(code[i] == 0xa5);
                assert(skr_aarch64_emit(&program, code, sizeof code, &result) ==
                       SKR_AARCH64_EMIT_OK);
                assert(result.code_size == required);
                assert(result.status == SKR_AARCH64_EMIT_OK);
                assert(result.error[0] == '\0');
                assert(result.instruction_count == required / 4);
                assert(result.failing_instruction == SIZE_MAX);
                assert(result.failing_opcode == USIR_OP_INVALID);
                assert(memcmp(code, expected, sizeof code) == 0);
            }
            move_wide_argument_retry(skr_aarch64_emit, &program, code,
                                     expected, required, sizeof code, &result);
#if defined(__aarch64__) && defined(__linux__)
            assert(execute_generated(code, required) == reference);
#endif
            usir_program_free(&program);
        }
    }
}

int main(void) {
    scalar_move_wide_register_budget();
    move_wide_constants();
    stateful_move_wide_constants();
    scalar_i32_fixture();
    scalar_i64_fixture();
    integer_extension_fixture(USIR_OP_ZERO_EXTEND);
    integer_extension_fixture(USIR_OP_SIGN_EXTEND);
    rejection_fixture();
    stateful_lift_fixture();
    stateful_rejection_fixture();
    stateful_multiply_fixture();
    stateful_narrow_multiply_fixture();
    stateful_shift_fixture(USIR_OP_LSHR);
    stateful_shift_fixture(USIR_OP_SHL);
    stateful_shift_fixture(USIR_OP_ASHR);
    stateful_narrow_alu_fixture(USIR_OP_ISUB);
    stateful_narrow_alu_fixture(USIR_OP_IADD);
    stateful_narrow_xor_fixture();
    stateful_select_and_flag_guard_fixture();
    guarded_flag_read_fixture();
    stateful_register_slice_rejection_fixture();
    stateful_memory_type_fixture();
    stateful_memory_qword_fixture();
    stateful_memory_success_fixture();
    stateful_memory_constant_store_fixture();
    stateful_memory_fault_fixture();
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
