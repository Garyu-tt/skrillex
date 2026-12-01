/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/aarch64_emit.h"

#include <stdio.h>
#include <string.h>

enum {
    AARCH64_MACHINE_NEXT_PC_OFFSET = 288,
    AARCH64_MACHINE_EXCEPTION_OFFSET = 296,
    AARCH64_MACHINE_EXITED_OFFSET = 300
};

#if UINTPTR_MAX == UINT64_MAX
_Static_assert(offsetof(UsirMachine, registers) == 0,
               "AArch64 machine ABI register offset changed");
_Static_assert(offsetof(UsirMachine, next_pc) ==
                   AARCH64_MACHINE_NEXT_PC_OFFSET,
               "AArch64 machine ABI next_pc offset changed");
_Static_assert(offsetof(UsirMachine, exception) ==
                   AARCH64_MACHINE_EXCEPTION_OFFSET,
               "AArch64 machine ABI exception offset changed");
_Static_assert(offsetof(UsirMachine, exited) ==
                   AARCH64_MACHINE_EXITED_OFFSET,
               "AArch64 machine ABI exited offset changed");
#endif

static void reset_result(SkrAarch64EmitResult *result) {
    memset(result, 0, sizeof *result);
    result->status = SKR_AARCH64_EMIT_OK;
    result->failing_instruction = SIZE_MAX;
    result->failing_opcode = USIR_OP_INVALID;
}

static SkrAarch64EmitStatus fail_emit(SkrAarch64EmitResult *result,
                                      SkrAarch64EmitStatus status,
                                      size_t instruction,
                                      UsirOpcode opcode,
                                      const char *message) {
    result->status = status;
    result->failing_instruction = instruction;
    result->failing_opcode = opcode;
    (void)snprintf(result->error, sizeof result->error, "%s", message);
    return status;
}

static int scalar_width(UsirType type) {
    return type.kind == USIR_TYPE_INTEGER && type.lanes == 1 &&
           (type.bits == 32 || type.bits == 64);
}

static UsirType value_type(const UsirProgram *program, UsirValue value) {
    return program->value_types[value - 1];
}

static int add_words(size_t *total, size_t count) {
    if (*total > SIZE_MAX - count) return 0;
    *total += count;
    return 1;
}

static size_t constant_word_count(uint64_t value, unsigned bits) {
    size_t words = 1;
    if (bits == 32) value &= UINT32_MAX;
    for (unsigned shift = 16; shift < bits; shift += 16)
        if ((value >> shift) & UINT64_C(0xffff)) ++words;
    return words;
}

int skr_aarch64_opcode_is_supported(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_CONSTANT:
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_RETURN:
        return 1;
    default:
        return 0;
    }
}

int skr_aarch64_machine_opcode_is_supported(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_CONSTANT:
    case USIR_OP_GET_REGISTER:
    case USIR_OP_SET_REGISTER:
    case USIR_OP_DISPATCH:
        return 1;
    default:
        return 0;
    }
}

static SkrAarch64EmitStatus preflight(const UsirProgram *program,
                                      SkrAarch64EmitResult *result) {
    char validation_error[192];
    UsirStatus validation =
        usir_validate(program, validation_error, sizeof validation_error);
    if (validation != USIR_STATUS_OK) {
        char message[192];
        (void)snprintf(message, sizeof message, "invalid USIR: %.160s",
                       validation_error);
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                         USIR_OP_INVALID, message);
    }

    size_t words = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        size_t emitted = 0;

        if (!skr_aarch64_opcode_is_supported(opcode)) {
            char message[192];
            (void)snprintf(message, sizeof message,
                           "unsupported USIR opcode %s",
                           usir_opcode_name(opcode));
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, opcode, message);
        }

        switch (opcode) {
        case USIR_OP_CONSTANT:
            if (!scalar_width(instruction->type))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "constant type is not i32 or i64");
            if (instruction->result > SKR_AARCH64_MAX_SSA_VALUES)
                return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                                 index, opcode,
                                 "AArch64 SSA register budget is exhausted");
            emitted = constant_word_count(instruction->immediate,
                                          instruction->type.bits);
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            if (!scalar_width(instruction->type))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "integer operation type is not i32 or i64");
            if (instruction->result > SKR_AARCH64_MAX_SSA_VALUES)
                return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                                 index, opcode,
                                 "AArch64 SSA register budget is exhausted");
            emitted = 1;
            break;
        case USIR_OP_RETURN: {
            if (instruction->input_count != 1)
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_FORM,
                                 index, opcode,
                                 "only a one-value RETURN is supported");
            UsirType returned =
                value_type(program, instruction->inputs[0]);
            if (!scalar_width(returned))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "return type is not i32 or i64");
            emitted = 2;
            break;
        }
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, opcode, "unsupported USIR opcode");
        }
        if (!add_words(&words, emitted) || words > SIZE_MAX / 4)
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, index,
                             opcode, "generated code size overflows size_t");
    }

    result->code_size = words * 4;
    result->instruction_count = words;
    return SKR_AARCH64_EMIT_OK;
}

static void emit_word(uint8_t *output, size_t *offset, uint32_t word) {
    output[*offset + 0] = (uint8_t)word;
    output[*offset + 1] = (uint8_t)(word >> 8);
    output[*offset + 2] = (uint8_t)(word >> 16);
    output[*offset + 3] = (uint8_t)(word >> 24);
    *offset += 4;
}

static void emit_constant(uint8_t *output, size_t *offset,
                          const UsirInstruction *instruction) {
    unsigned bits = instruction->type.bits;
    unsigned destination = instruction->result;
    uint64_t value = instruction->immediate;
    if (bits == 32) value &= UINT32_MAX;
    uint32_t movz = bits == 64 ? UINT32_C(0xd2800000)
                               : UINT32_C(0x52800000);
    uint32_t movk = bits == 64 ? UINT32_C(0xf2800000)
                               : UINT32_C(0x72800000);
    uint32_t low = (uint32_t)(value & UINT64_C(0xffff));
    emit_word(output, offset,
              movz | low << 5 | (uint32_t)destination);
    for (unsigned shift = 16; shift < bits; shift += 16) {
        uint32_t part =
            (uint32_t)((value >> shift) & UINT64_C(0xffff));
        if (part)
            emit_word(output, offset,
                      movk | (shift / 16) << 21 | part << 5 |
                          (uint32_t)destination);
    }
}

static uint32_t binary_base(UsirOpcode opcode, unsigned bits) {
    switch (opcode) {
    case USIR_OP_IADD:
        return bits == 64 ? UINT32_C(0x8b000000)
                          : UINT32_C(0x0b000000);
    case USIR_OP_ISUB:
        return bits == 64 ? UINT32_C(0xcb000000)
                          : UINT32_C(0x4b000000);
    case USIR_OP_IMUL:
        return bits == 64 ? UINT32_C(0x9b007c00)
                          : UINT32_C(0x1b007c00);
    case USIR_OP_IAND:
        return bits == 64 ? UINT32_C(0x8a000000)
                          : UINT32_C(0x0a000000);
    case USIR_OP_IOR:
        return bits == 64 ? UINT32_C(0xaa000000)
                          : UINT32_C(0x2a000000);
    case USIR_OP_IXOR:
        return bits == 64 ? UINT32_C(0xca000000)
                          : UINT32_C(0x4a000000);
    default:
        return 0;
    }
}

static void emit_binary(uint8_t *output, size_t *offset,
                        const UsirInstruction *instruction) {
    uint32_t word = binary_base((UsirOpcode)instruction->opcode,
                                instruction->type.bits);
    word |= (uint32_t)instruction->inputs[1] << 16;
    word |= (uint32_t)instruction->inputs[0] << 5;
    word |= (uint32_t)instruction->result;
    emit_word(output, offset, word);
}

static void emit_return(uint8_t *output, size_t *offset,
                        const UsirProgram *program,
                        const UsirInstruction *instruction) {
    UsirValue value = instruction->inputs[0];
    unsigned bits = value_type(program, value).bits;
    uint32_t move = bits == 64 ? UINT32_C(0xaa000000)
                               : UINT32_C(0x2a000000);
    move |= (uint32_t)value << 16;
    move |= 31u << 5;
    emit_word(output, offset, move);
    emit_word(output, offset, UINT32_C(0xd65f03c0));
}

static SkrAarch64EmitStatus preflight_machine(
    const UsirProgram *program, SkrAarch64EmitResult *result) {
    char validation_error[192];
    UsirStatus validation =
        usir_validate(program, validation_error, sizeof validation_error);
    if (validation != USIR_STATUS_OK) {
        char message[192];
        (void)snprintf(message, sizeof message, "invalid USIR: %.160s",
                       validation_error);
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                         USIR_OP_INVALID, message);
    }

    size_t words = 3; /* machine pointer plus exception/exited reset */
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        size_t emitted = 0;
        if (!skr_aarch64_machine_opcode_is_supported(opcode)) {
            char message[192];
            (void)snprintf(message, sizeof message,
                           "unsupported stateful USIR opcode %s",
                           usir_opcode_name(opcode));
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, opcode, message);
        }

        switch (opcode) {
        case USIR_OP_CONSTANT:
            if (!usir_type_equal(instruction->type,
                                 usir_type_integer(32)))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "stateful constant type is not i32");
            if (instruction->result >
                SKR_AARCH64_MACHINE_MAX_SSA_VALUES)
                return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                                 index, opcode,
                                 "stateful SSA register budget is exhausted");
            emitted = constant_word_count(instruction->immediate, 32);
            break;
        case USIR_OP_GET_REGISTER:
            if (!usir_type_equal(instruction->type,
                                 usir_type_integer(32)))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "stateful register read type is not i32");
            if (instruction->result >
                SKR_AARCH64_MACHINE_MAX_SSA_VALUES)
                return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                                 index, opcode,
                                 "stateful SSA register budget is exhausted");
            emitted = 1;
            break;
        case USIR_OP_SET_REGISTER:
            if (!usir_type_equal(
                    value_type(program, instruction->inputs[0]),
                    usir_type_integer(32)))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "stateful register write type is not i32");
            emitted = 1;
            break;
        case USIR_OP_DISPATCH:
            if (!usir_type_equal(
                    value_type(program, instruction->inputs[0]),
                    usir_type_integer(32)))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "stateful dispatch target type is not i32");
            emitted = 5;
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, opcode,
                             "unsupported stateful USIR opcode");
        }
        if (!add_words(&words, emitted) || words > SIZE_MAX / 4)
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, index,
                             opcode, "generated code size overflows size_t");
    }
    result->code_size = words * 4;
    result->instruction_count = words;
    return SKR_AARCH64_EMIT_OK;
}

static uint32_t memory_unsigned_word(uint32_t base, unsigned target,
                                     size_t byte_offset, unsigned scale) {
    return base | (uint32_t)(byte_offset >> scale) << 10 |
           UINT32_C(17) << 5 | (uint32_t)target;
}

static void emit_machine_prologue(uint8_t *output, size_t *offset) {
    /* mov x17,x0 */
    emit_word(output, offset, UINT32_C(0xaa0003f1));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 31,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 31,
                                   AARCH64_MACHINE_EXCEPTION_OFFSET, 2));
}

static void emit_machine_get_register(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    size_t register_offset =
        (size_t)instruction->auxiliary * sizeof(uint64_t);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9400000),
                                   instruction->result,
                                   register_offset, 2));
}

static void emit_machine_set_register(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    size_t register_offset =
        (size_t)instruction->auxiliary * sizeof(uint64_t);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000),
                                   instruction->inputs[0],
                                   register_offset, 3));
}

static void emit_machine_dispatch(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000),
                                   instruction->inputs[0],
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    /* movz w16,#1; str w16,[x17,#exited]; movz w0,#0; ret */
    emit_word(output, offset, UINT32_C(0x52800030));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 16,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_word(output, offset, UINT32_C(0x52800000));
    emit_word(output, offset, UINT32_C(0xd65f03c0));
}

SkrAarch64EmitStatus skr_aarch64_emit(const UsirProgram *program,
                                      uint8_t *output,
                                      size_t output_capacity,
                                      SkrAarch64EmitResult *result) {
    SkrAarch64EmitResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!program || (!output && output_capacity)) {
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_ARGUMENT, SIZE_MAX,
                         USIR_OP_INVALID, "invalid AArch64 emit argument");
    }

    SkrAarch64EmitStatus status = preflight(program, result);
    if (status != SKR_AARCH64_EMIT_OK) return status;
    if (!output) return SKR_AARCH64_EMIT_OK;
    if (output_capacity < result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,
                         USIR_OP_INVALID, "AArch64 output buffer is too small");

    size_t offset = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_CONSTANT:
            emit_constant(output, &offset, instruction);
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            emit_binary(output, &offset, instruction);
            break;
        case USIR_OP_RETURN:
            emit_return(output, &offset, program, instruction);
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, (UsirOpcode)instruction->opcode,
                             "unsupported USIR opcode");
        }
    }
    result->status = SKR_AARCH64_EMIT_OK;
    result->error[0] = '\0';
    return result->status;
}

SkrAarch64EmitStatus skr_aarch64_emit_machine(
    const UsirProgram *program, uint8_t *output, size_t output_capacity,
    SkrAarch64EmitResult *result) {
    SkrAarch64EmitResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!program || (!output && output_capacity)) {
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_ARGUMENT, SIZE_MAX,
                         USIR_OP_INVALID,
                         "invalid stateful AArch64 emit argument");
    }

    SkrAarch64EmitStatus status = preflight_machine(program, result);
    if (status != SKR_AARCH64_EMIT_OK) return status;
    if (!output) return SKR_AARCH64_EMIT_OK;
    if (output_capacity < result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,
                         USIR_OP_INVALID,
                         "stateful AArch64 output buffer is too small");

    size_t offset = 0;
    emit_machine_prologue(output, &offset);
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_CONSTANT:
            emit_constant(output, &offset, instruction);
            break;
        case USIR_OP_GET_REGISTER:
            emit_machine_get_register(output, &offset, instruction);
            break;
        case USIR_OP_SET_REGISTER:
            emit_machine_set_register(output, &offset, instruction);
            break;
        case USIR_OP_DISPATCH:
            emit_machine_dispatch(output, &offset, instruction);
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, (UsirOpcode)instruction->opcode,
                             "unsupported stateful USIR opcode");
        }
    }
    result->status = SKR_AARCH64_EMIT_OK;
    result->error[0] = '\0';
    return result->status;
}

const char *skr_aarch64_emit_status_name(SkrAarch64EmitStatus status) {
    static const char *const names[] = {
        "ok",          "invalid_argument",  "invalid_program",
        "unsupported_opcode", "unsupported_type", "unsupported_form",
        "register_exhausted", "output_too_small"};
    return status >= SKR_AARCH64_EMIT_OK &&
                   status <= SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL
               ? names[status]
               : "unknown_status";
}
