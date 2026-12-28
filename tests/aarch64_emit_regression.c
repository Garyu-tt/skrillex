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
    /* Every fixture that runs code runs it through the optional pass too. */
    const size_t shorter = skr_aarch64_drop_moves(memory, code_size);
    assert(shorter <= code_size && shorter % 4 == 0);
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

#if defined(__aarch64__) && defined(__linux__)
/* XMM operations keep their state in memory, which the peephole may forward
 * through x10 and v0: random ones over four registers against a C model. */
static void xmm_reference(uint8_t (*file)[16], unsigned to, unsigned from,
                          unsigned kind, unsigned op) {
    uint8_t a[16], b[16];
    memcpy(a, file[to], 16);
    memcpy(b, file[kind == USIR_XMM_SHIFT ? to : from], 16); /* a count there */
    switch (kind) {
    case USIR_XMM_MOVE: memcpy(a, b, 16); break;
    case USIR_XMM_MOVE_LOW32: memcpy(a, b, 4); break;
    case USIR_XMM_MOVE_LOW64: memcpy(a, b, 8); break;
    case USIR_XMM_MOVQ: memcpy(a, b, 8); memset(a + 8, 0, 8); break;
    case USIR_XMM_UNPACK_LOW64: memcpy(a + 8, b, 8); break;
    case USIR_XMM_HIGH_TO_LOW: memcpy(a, b + 8, 8); break;
    case USIR_XMM_XOR: for (unsigned i = 0; i < 16; ++i) a[i] ^= b[i]; break;
    case USIR_XMM_OR: for (unsigned i = 0; i < 16; ++i) a[i] |= b[i]; break;
    case USIR_XMM_AND: for (unsigned i = 0; i < 16; ++i) a[i] &= b[i]; break;
    case USIR_XMM_SHUFFLE32: { /* the immediate is the lane order */
        uint32_t in[4], out[4];
        memcpy(in, b, 16);
        for (unsigned i = 0; i < 4; ++i) out[i] = in[op >> (2 * i) & 3u];
        memcpy(a, out, 16);
        break;
    }
    case USIR_XMM_SHIFT: { /* `from` is the count, `op` the lane and direction */
        const unsigned bytes = 1u << (op & 3u), count = from;
        for (unsigned i = 0; i < 16; i += bytes) {
            uint64_t x = 0;
            memcpy(&x, a + i, bytes);
            const unsigned bits = bytes * 8;
            if (op >= 0xf0)
                x = count >= bits ? 0 : x << count;
            else if (op >= 0xe0) {
                const int64_t wide = (int64_t)(x << (64 - bits)) >> (64 - bits);
                x = (uint64_t)(wide >> (count >= bits ? bits - 1 : count));
            } else
                x = count >= bits ? 0 : x >> count;
            memcpy(a + i, &x, bytes);
        }
        break;
    }
    default: /* PADDB, PADDQ, PCMPEQB, PANDN, PMINUB or PUNPCKLBW */
        if (op == 0x74) {
            for (unsigned i = 0; i < 16; ++i) a[i] = a[i] == b[i] ? 0xff : 0;
        } else if (op == 0xdf) {
            for (unsigned i = 0; i < 16; ++i) a[i] = (uint8_t)(~a[i] & b[i]);
        } else if (op == 0xda) {
            for (unsigned i = 0; i < 16; ++i) a[i] = a[i] < b[i] ? a[i] : b[i];
        } else if (op == 0x60) {
            uint8_t out[16];
            for (unsigned i = 0; i < 8; ++i) out[2 * i] = a[i], out[2 * i + 1] = b[i];
            memcpy(a, out, 16);
        } else if (op == 0xfc) {
            for (unsigned i = 0; i < 16; ++i) a[i] = (uint8_t)(a[i] + b[i]);
        } else {
            for (unsigned i = 0; i < 16; i += 8) {
                uint64_t x, y;
                memcpy(&x, a + i, 8);
                memcpy(&y, b + i, 8);
                x += y;
                memcpy(a + i, &x, 8);
            }
        }
    }
    memcpy(file[to], a, 16);
}

#ifdef SKR_AARCH64_STATIC_REGS
/* Blocks keep guest registers in host registers, callee-saved ones included. */
static UsirStatus execute_keeping_registers(const uint8_t *code, size_t code_size,
                                            UsirMachine *machine) {
    void *memory = map_generated(code, code_size);
    register uint64_t x0 __asm__("x0") = (uint64_t)(uintptr_t)machine;
    register void *x16 __asm__("x16") = memory;
    __asm__ volatile("stp x29, x30, [sp, #-16]!\n"
                     "blr x16\n"
                     "ldp x29, x30, [sp], #16"
                     : "+r"(x0), "+r"(x16)
                     :
                     : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
                       "x11", "x12", "x13", "x14", "x15", "x17", "x19", "x20", "x21",
                       "x22", "x23", "x24", "x25", "x26", "x27", "x28", "v0", "v1", "v2",
                       "v3", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24",
                       "v25", "v26", "v27", "v28", "v29", "v30", "v31", "cc", "memory");
    assert(munmap(memory, code_size) == 0);
    return (UsirStatus)x0;
}
#endif

static void xmm_forwarding_fixture(void) {
    static const unsigned kinds[] = {
        USIR_XMM_MOVE, USIR_XMM_MOVE_LOW32, USIR_XMM_MOVE_LOW64, USIR_XMM_MOVQ,
        USIR_XMM_UNPACK_LOW64, USIR_XMM_HIGH_TO_LOW, USIR_XMM_XOR, USIR_XMM_OR,
        USIR_XMM_AND, USIR_XMM_INTEGER, USIR_XMM_INTEGER, USIR_XMM_SHIFT, USIR_XMM_SHUFFLE32};
    static const unsigned integers[] = {0xfc, 0xd4, 0x74, 0xdf, 0xda, 0x60};
    static const unsigned shifts[] = {0xf1, 0xf2, 0xf3, 0xe1, 0xe2, 0xd1, 0xd2, 0xd3};
    uint32_t random = 0x5eed;
    for (unsigned round = 0; round < 500; ++round) {
        UsirProgram program;
        usir_program_init(&program);
        uint8_t expected[16][16], actual[16][16];
        for (unsigned i = 0; i < sizeof expected; ++i)
            ((uint8_t *)expected)[i] = (uint8_t)(random_word(&random) >> 13);
        memcpy(actual, expected, sizeof actual);
        uint64_t observed[4] = {0};
        for (unsigned step = 0; step < 24; ++step) {
            const uint32_t r = random_word(&random) >> 7;
            const unsigned to = r & 3, from = r >> 2 & 3;
            const unsigned kind = kinds[(r >> 4) % (sizeof kinds / sizeof kinds[0])];
            const unsigned pick = r >> 9 & 0x3ffu;
            const unsigned op =
                kind == USIR_XMM_INTEGER ? integers[pick % (sizeof integers / sizeof integers[0])]
                : kind == USIR_XMM_SHIFT ? shifts[pick % (sizeof shifts / sizeof shifts[0])]
                : kind == USIR_XMM_SHUFFLE32 ? pick & 0xffu : 0;
            /* A shift has its count where the others name the source. */
            const unsigned second = kind == USIR_XMM_SHIFT ? (pick >> 3) % 70u : from;
            assert(usir_emit_effect(&program, USIR_OP_XMM_OP, NULL, 0, 0,
                                    to | second << 8 | kind << 16 | op << 24) == USIR_STATUS_OK);
            xmm_reference(expected, to, second, kind, op);
            if (step % 5 == 2) { /* sign bits to a register and back */
                const unsigned lane = 1u << ((r >> 10) % 3u == 0 ? 0 : (r >> 10) % 3u + 1u);
                const uint32_t addend = r >> 12 & 0xfffu;
                UsirValue mask = usir_emit_value(&program, USIR_OP_XMM_GET,
                                                 usir_type_integer(32), NULL, 0, 0,
                                                 to | USIR_XMM_GET_MASK(lane));
                UsirValue k = constant(&program, usir_type_integer(32), addend);
                assert(mask && k);
                UsirValue sum = binary(&program, USIR_OP_IADD, usir_type_integer(32), mask, k);
                assert(sum && usir_emit_effect(&program, USIR_OP_XMM_SET, &sum, 1, 0,
                                               from) == USIR_STATUS_OK);
                uint32_t signs = 0;
                for (unsigned i = 0; i < 16u / lane; ++i)
                    signs |= (uint32_t)(expected[to][i * lane + lane - 1u] >> 7) << i;
                const uint64_t written = signs + addend;
                memset(expected[from], 0, 16);
                memcpy(expected[from], &written, 8);
            }
            if (step % 7 == 6) { /* an integer read of what was just written */
                UsirValue low = usir_emit_value(&program, USIR_OP_XMM_GET,
                                                usir_type_integer(64), NULL, 0, 0, to);
                assert(low && usir_emit_effect(&program, USIR_OP_SET_REGISTER, &low, 1, 0,
                                               step / 7) == USIR_STATUS_OK);
                memcpy(&observed[step / 7], expected[to], 8);
            }
        }
        dispatch_to(&program, 0x1234);
        assert(usir_validate(&program, NULL, 0) == USIR_STATUS_OK);
        size_t code_size;
        uint8_t *code = emit_machine_code(&program, &code_size);
        UsirMachine machine = {0};
        machine.xmm = &actual[0][0];
#ifdef SKR_AARCH64_STATIC_REGS
        /* The guest registers stay in their homes: only the XMM file shows. */
        assert(execute_keeping_registers(code, code_size, &machine) == USIR_STATUS_OK);
        assert(memcmp(actual, expected, sizeof expected) == 0);
#else
        assert(execute_generated_machine(code, code_size, &machine) == USIR_STATUS_OK);
        assert(memcmp(actual, expected, sizeof expected) == 0);
        for (unsigned i = 0; i < 3; ++i) assert(machine.registers[i] == observed[i]);
#endif
        free(code);
        usir_program_free(&program);
    }
}

#endif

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
    assert(strcmp(result.error, "unsupported USIR opcode gpu_thread_id") == 0);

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
    /* Each value lives once, so all three take x3 in turn. */
    static const uint32_t expected[] = {
        UINT32_C(0xaa0003f1), UINT32_C(0xb9012e3f),
        UINT32_C(0xb9012a3f), UINT32_C(0xd10083ff),
        UINT32_C(0x528acf09), UINT32_C(0x72a24689),
        UINT32_C(0xaa0903e3), UINT32_C(0xaa0303e9),
        UINT32_C(0xf9000229), UINT32_C(0xb9400229),
        UINT32_C(0xaa0903e3), UINT32_C(0xaa0303e9),
        UINT32_C(0xf9000629), UINT32_C(0x528000e9),
        UINT32_C(0x72a00809), UINT32_C(0xaa0903e3),
        UINT32_C(0xaa0303e9), UINT32_C(0xf9009229),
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
    assert(strcmp(result.error, "unsupported stateful USIR opcode gpu_thread_id") == 0);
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
                       (opcode >= USIR_OP_UMULH && opcode <= USIR_OP_SDIV) ||
                       opcode == USIR_OP_CTZ || opcode == USIR_OP_CLZ ||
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
                       opcode == USIR_OP_GUEST_LOAD ||
                       opcode == USIR_OP_GUEST_STORE ||
                       opcode == USIR_OP_SIDE_EXIT_IF ||
                       opcode == USIR_OP_SEGMENT_BASE ||
                       (opcode >= USIR_OP_XMM_LOAD && opcode <= USIR_OP_XMM_FLOAT_VALUE) ||
                       opcode == USIR_OP_STORE ||
                       opcode == USIR_OP_DISPATCH ||
                       opcode == USIR_OP_DISPATCH_IF;
        assert(skr_aarch64_machine_opcode_is_supported(
                   (UsirOpcode)opcode) == expected);
    }

    usir_program_reset(&program);
    UsirType i8 = usir_type_integer(8);
    UsirValue narrow = constant(&program, i8, 3);
    assert(narrow && binary(&program, USIR_OP_IMUL, i8, narrow, narrow));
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
    for (unsigned width = 16; width <= 64; width *= 2) {
        const UsirType type = usir_type_integer(width);
        const uint64_t mask = UINT64_MAX >> (64 - width);
        UsirProgram program;
        usir_program_init(&program);
        const UsirOpcode get = width == 16 ? USIR_OP_GET_REGISTER_SLICE : USIR_OP_GET_REGISTER;
        const UsirValue left = usir_emit_value(&program, get, type, NULL, 0, 0, 0);
        const UsirValue right = usir_emit_value(&program, get, type, NULL, 0, 0, 1);
        assert(left && right);
        const UsirValue product = binary(&program, USIR_OP_IMUL, type, left, right);
        const UsirValue result = width == 16
            ? usir_emit_value(&program, USIR_OP_ZERO_EXTEND, usir_type_integer(64),
                              &product, 1, 0, 0)
            : product;
        assert(result && usir_emit_effect(&program, USIR_OP_SET_REGISTER,
                                          &result, 1, 0, 2) == USIR_STATUS_OK);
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

/* A block with side paths placed after it and a failing flag read: the failure
 * must reach its own epilogue, not somewhere inside a side path. */
static void failure_past_side_paths_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    const UsirType i1 = usir_type_integer(1), i64 = usir_type_integer(64);
    UsirValue no = constant(&program, i1, 0);
    assert(no);
    for (unsigned i = 0; i < 4; ++i)
        assert(usir_emit_effect(&program, USIR_OP_SIDE_EXIT_IF, &no, 1, 0x3000, 1) ==
               USIR_STATUS_OK);
    UsirValue flag = usir_emit_value(&program, USIR_OP_GET_FLAG, i1, NULL, 0, 0,
                                     USIR_FLAG_OVERFLOW);
    const UsirValue choose[] = {flag, constant(&program, i64, 7), constant(&program, i64, 9)};
    UsirValue chosen = usir_emit_value(&program, USIR_OP_SELECT, i64, choose, 3, 0, 0);
    assert(flag && chosen && usir_emit_effect(&program, USIR_OP_SET_REGISTER, &chosen, 1, 0, 2) ==
                                 USIR_STATUS_OK);
    dispatch_to(&program, UINT32_C(0x2000));

    UsirMachine reference = {.defined_flags = 0x1f};
    reference.registers[2] = 5;
#if defined(__aarch64__) && defined(__linux__)
    UsirMachine generated = reference;
#endif
    assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_UNDEFINED_VALUE);
    size_t code_size;
    uint8_t *code = emit_machine_code(&program, &code_size);
#if defined(__aarch64__) && defined(__linux__)
    assert(execute_generated_machine(code, code_size, &generated) == USIR_STATUS_UNDEFINED_VALUE);
    assert(generated.registers[2] == 5 && !generated.side_exit_retired);
#endif
    free(code);
    usir_program_free(&program);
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
            assert(strncmp(result.error, "invalid USIR: ", sizeof "invalid USIR: " - 1) == 0);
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

static void bounded_validation_message_fixture(void) {
    const char expected[] = "instruction 123: invalid opcode or input count";
    UsirProgram program;
    usir_program_init(&program);
    UsirValue value = 0;
    for (size_t i = 0; i < 130; ++i)
        value = constant(&program, usir_type_integer(32), i);
    finish(&program, value);
    program.instructions[123].opcode = UINT16_MAX;

    for (size_t capacity = 0; capacity <= sizeof expected + 2; ++capacity) {
        char error[sizeof expected + 3];
        memset(error, 'Z', sizeof error);
        assert(usir_validate(&program, error, capacity) == USIR_STATUS_INVALID_PROGRAM);
        if (capacity) {
            size_t written = capacity - 1;
            if (written > sizeof expected - 1)
                written = sizeof expected - 1;
            assert(!memcmp(error, expected, written) && !error[written]);
        }
        for (size_t i = capacity; i < sizeof error; ++i)
            assert(error[i] == 'Z');
    }
    usir_program_free(&program);
}

static void caller_scratch_fixture(void) {
    const uint64_t canary = UINT64_C(0x123456789abcdef0);
    UsirProgram program;
    usir_program_init(&program);
    UsirType i64 = usir_type_integer(64);
    UsirValue a = constant(&program, i64, 13);
    UsirValue b = constant(&program, i64, 29);
    UsirValue sum = binary(&program, USIR_OP_IADD, i64, a, b);
    finish(&program, sum);
    assert(program.value_count == 3);

    UsirMachine expected = {0}, actual;
    expected.registers[1] = 7;
    expected.exited = 1;
    memcpy(&actual, &expected, sizeof actual);
    unsigned char saved[sizeof actual];
    memcpy(saved, &actual, sizeof saved);
    uint64_t result = canary, reference = canary;
    uint64_t scratch[] = {canary, canary, canary, canary, canary, canary};
    assert(usir_execute_with_scratch(&program, &actual, &result, scratch + 1, 3) ==
           USIR_STATUS_OUT_OF_MEMORY);
    assert(usir_execute_with_scratch(&program, &actual, &result, NULL, 4) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(result == canary && !memcmp(&actual, saved, sizeof actual));
    for (size_t i = 0; i < sizeof scratch / sizeof scratch[0]; ++i)
        assert(scratch[i] == canary);

    assert(usir_execute(&program, &expected, &reference) == USIR_STATUS_OK);
    assert(usir_execute_with_scratch(&program, &actual, &result, scratch + 1, 4) ==
           USIR_STATUS_OK);
    assert(result == reference && result == 42);
    assert(!memcmp(&actual, &expected, sizeof actual));
    assert(scratch[0] == canary && scratch[5] == canary);
    usir_program_free(&program);
}

static void borrowed_program_storage_fixture(void) {
    UsirInstruction instructions[3], sentinel;
    UsirType types[2], type_sentinel;
    memset(instructions, 0x5a, sizeof instructions);
    memcpy(&sentinel, &instructions[2], sizeof sentinel);
    memset(types, 0x6b, sizeof types);
    memcpy(&type_sentinel, &types[1], sizeof type_sentinel);

    UsirProgram program;
    usir_program_init(&program);
    assert(usir_program_init_borrowed(&program, NULL, 1, types, 1) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(!program.instructions && !program.caller_storage);
    assert(usir_program_init_borrowed(&program, instructions, 2, types, 1) ==
           USIR_STATUS_OK);
    assert(constant(&program, usir_type_integer(64), 41));
    assert(!constant(&program, usir_type_integer(64), 99));
    assert(program.status == USIR_STATUS_OUT_OF_MEMORY);
    assert(program.instruction_count == 1 && program.value_count == 1);
    usir_program_reset(&program);
    assert(program.instructions == instructions && program.value_types == types);
    UsirValue result_id = constant(&program, usir_type_integer(64), 42);
    assert(result_id == 1);
    finish(&program, result_id);

    UsirPreparedProgram *owned = NULL;
    size_t owned_bytes = 171;
    assert(usir_prepare_execution(&program, &owned, &owned_bytes) == USIR_STATUS_INVALID_PROGRAM);
    assert(!owned && owned_bytes == 171 && program.instruction_count == 2);
    UsirMachine machine = {0};
    uint64_t result = 0, values[2];
    assert(usir_execute_with_scratch(&program, &machine, &result, values, 2) == USIR_STATUS_OK);
    assert(result == 42);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &result_id, 1, 0, 0) ==
           USIR_STATUS_OUT_OF_MEMORY);
    assert(program.instruction_count == 2 && program.value_count == 1);
    usir_program_free(&program);
    assert(!program.instructions && !program.value_types && !program.caller_storage);
    assert(!memcmp(&instructions[2], &sentinel, sizeof sentinel));
    assert(!memcmp(&types[1], &type_sentinel, sizeof type_sentinel));
}

#if defined(__aarch64__) && defined(__linux__)
/* Random code over the machine fields the pass tracks, run before and after it:
 * the fields must end the same. map_generated() applies the pass, so the
 * reference copy is mapped here. */
static uint32_t peep_random(uint64_t *seed) {
    *seed = *seed * UINT64_C(6364136223846793005) + 1;
    return (uint32_t)(*seed >> 33);
}

static void peephole_fuzz_fixture(void) {
    static const unsigned regs[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint64_t seed = 20261226;
    for (unsigned round = 0; round < 20000; ++round) {
        uint32_t code[128];
        size_t n = 0;
        code[n++] = UINT32_C(0xaa0003f1); /* mov x17,x0 */
        /* A branch may land on a cset: the flags it then reads are these. */
        code[n++] = UINT32_C(0xeb1f03ff); /* cmp xzr,xzr */
        for (unsigned r = 0; r < 13; ++r) /* movz xR,#value */
            code[n++] = UINT32_C(0xd2800000) | (peep_random(&seed) & 0xffffu) << 5 | regs[r];
        const size_t body = n + 4 + peep_random(&seed) % 48;
        while (n < body) {
            const uint32_t a = regs[peep_random(&seed) % 13], b = regs[peep_random(&seed) % 13];
            const uint32_t slot = peep_random(&seed) % 4, wide = peep_random(&seed) & 1;
            const unsigned kind = peep_random(&seed) % 13;
            if (kind == 12 && n + 10 < body) {
                /* cmp; cset eq; cmp; cset lo|lt; orr; eor #1; cbnz|cbz, with loads between */
                const unsigned c = regs[peep_random(&seed) % 13], d = regs[peep_random(&seed) % 13];
                const uint32_t compare = UINT32_C(0x6b00001f) | wide << 31 | b << 16 | a << 5;
                const uint32_t load = UINT32_C(0xf9400000) | slot << 10 | 17u << 5 |
                                      regs[peep_random(&seed) % 13];
                code[n++] = compare;
                code[n++] = UINT32_C(0x1a9f17e0) | c;
                code[n++] = compare;
                code[n++] = (peep_random(&seed) & 1 ? UINT32_C(0x1a9f27e0)
                                                    : UINT32_C(0x1a9fa7e0)) | d;
                code[n++] = UINT32_C(0x2a000000) | d << 16 | c << 5 | c;
                if (peep_random(&seed) & 1) code[n++] = load;
                if (peep_random(&seed) & 1) code[n++] = UINT32_C(0x52000000) | c << 5 | c;
                if (peep_random(&seed) & 1) code[n++] = load;
                code[n++] = (peep_random(&seed) & 1 ? UINT32_C(0x35000000)
                                                    : UINT32_C(0x34000000)) | 2u << 5 | c;
                code[n++] = UINT32_C(0x8b000000) | b << 16 | a << 5 | a;
            } else if (kind == 9) { /* movn xA; or movz wA with a run of ones */
                const unsigned low = peep_random(&seed) % 16;
                const unsigned run = ((2u << peep_random(&seed) % (16 - low)) - 1u) << low;
                code[n++] = wide ? UINT32_C(0x92800000) | (peep_random(&seed) % 5000u) << 5 | a
                                 : UINT32_C(0x52800000) | run << 5 | a;
            } else if (kind == 10) { /* and/orr/eor/ands of x or w */
                static const uint32_t logical[] = {0x0a000000, 0x2a000000, 0x4a000000,
                                                   0x6a000000};
                code[n++] = logical[peep_random(&seed) % 4] | wide << 31 | b << 16 |
                            regs[peep_random(&seed) % 13] << 5 | a;
            } else if (kind == 11 && n + 1 < body) { /* add/sub/adds/subs, then cset cs */
                code[n++] = UINT32_C(0x0b000000) | wide << 31 |
                            (peep_random(&seed) % 4) << 29 | b << 16 |
                            regs[peep_random(&seed) % 13] << 5 | a;
                if (code[n - 1] >> 29 & 1u)
                    code[n++] = UINT32_C(0x9a9f37e0) | regs[peep_random(&seed) % 13];
            } else if (kind <= 1) /* ldr/str x|w R,[x17,#slot*8] */
                code[n++] = (wide ? UINT32_C(0xf9000000) : UINT32_C(0xb9000000)) |
                            (kind ? UINT32_C(0x00400000) : 0) |
                            (wide ? slot : slot * 2) << 10 | 17u << 5 | a;
            else if (kind == 2) /* str w R into the upper half of a field */
                code[n++] = UINT32_C(0xb9000000) | (slot * 2 + 1) << 10 | 17u << 5 | a;
            else if (kind == 3) /* stp/ldp x13,x14,[x17,#256] */
                code[n++] = wide ? UINT32_C(0xa9103a2d) : UINT32_C(0xa9503a2d);
            else if (kind == 4) /* mov xA,xB */
                code[n++] = UINT32_C(0xaa0003e0) | b << 16 | a;
            else if (kind == 5) /* add xA,xA,xB */
                code[n++] = UINT32_C(0x8b000000) | b << 16 | a << 5 | a;
            else if (kind == 6 && n + 3 < body) /* cbz xA, two words on */
                code[n++] = UINT32_C(0xb4000000) | 3u << 5 | a;
            else if (kind == 7) /* mov wA,wB */
                code[n++] = UINT32_C(0x2a0003e0) | b << 16 | a;
            else /* movz xA,#0 or #1 */
                code[n++] = UINT32_C(0xd2800000) | wide << 5 | a;
        }
        /* Keep every register's value observable, then return. */
        for (unsigned r = 0; r < 13; ++r)
            if (r < 6 || r == 12)
                code[n++] = UINT32_C(0xf9000000) | (8 + r) << 10 | 17u << 5 | regs[r];
        code[n++] = UINT32_C(0x52800000); /* movz w0,#0 */
        code[n++] = UINT32_C(0xd65f03c0); /* ret */

        uint64_t plain[40], passed[40];
        for (unsigned i = 0; i < 40; ++i)
            plain[i] = passed[i] = (uint64_t)peep_random(&seed) << 32 | peep_random(&seed);
        void *reference = mmap(NULL, sizeof code, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(reference != MAP_FAILED);
        memcpy(reference, code, n * 4);
        assert(mprotect(reference, sizeof code, PROT_READ | PROT_EXEC) == 0);
        __builtin___clear_cache((char *)reference, (char *)reference + n * 4);
        void *shorter = map_generated((const uint8_t *)code, n * 4);
        uint64_t (*run)(uint64_t *);
        memcpy(&run, &reference, sizeof run);
        run(plain);
        memcpy(&run, &shorter, sizeof run);
        run(passed);
        if (memcmp(plain, passed, sizeof plain)) {
            fprintf(stderr, "peephole changed round %u:", round);
            for (size_t i = 0; i < n; ++i) fprintf(stderr, " %08x", code[i]);
            fputc('\n', stderr);
            abort();
        }
        assert(munmap(reference, sizeof code) == 0);
        assert(munmap(shorter, n * 4) == 0);
    }
}
#endif

int main(void) {
#if defined(SKR_AARCH64_STATIC_REGS) && defined(__aarch64__)
    /* The optimising peephole exists only in this configuration; the other
     * fixtures expect the registers in the machine state. */
    xmm_forwarding_fixture();
    peephole_fuzz_fixture();
    puts("AArch64 static-register peephole fixtures: PASS");
    return 0;
#endif
    borrowed_program_storage_fixture();
    caller_scratch_fixture();
    bounded_validation_message_fixture();
    scalar_i32_fixture();
    scalar_i64_fixture();
    integer_extension_fixture(USIR_OP_ZERO_EXTEND);
    integer_extension_fixture(USIR_OP_SIGN_EXTEND);
#if defined(__aarch64__) && defined(__linux__)
    xmm_forwarding_fixture();
#endif
    rejection_fixture();
    stateful_lift_fixture();
    stateful_rejection_fixture();
    stateful_multiply_fixture();
    stateful_shift_fixture(USIR_OP_LSHR);
    stateful_shift_fixture(USIR_OP_SHL);
    stateful_shift_fixture(USIR_OP_ASHR);
    stateful_narrow_alu_fixture(USIR_OP_ISUB);
    stateful_narrow_alu_fixture(USIR_OP_IADD);
    stateful_narrow_xor_fixture();
    stateful_select_and_flag_guard_fixture();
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
    peephole_fuzz_fixture();
#endif
    failure_past_side_paths_fixture();
    puts("AArch64 scalar and stateful USIR emission fixtures: PASS");
    return 0;
}
