/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "aarch64_tlb_probe.h"
#include "skrillex/aarch64_emit.h"

#include <string.h>

enum {
    AARCH64_MACHINE_FLAGS_OFFSET = 256,
    AARCH64_MACHINE_DEFINED_FLAGS_OFFSET = 264,
    AARCH64_MACHINE_MEMORY_OFFSET = 272,
    AARCH64_MACHINE_MEMORY_SIZE_OFFSET = 280,
    AARCH64_MACHINE_NEXT_PC_OFFSET = 288,
    AARCH64_MACHINE_EXCEPTION_OFFSET = 296,
    AARCH64_MACHINE_EXITED_OFFSET = 300,
    AARCH64_MACHINE_MEMORY_BASE_OFFSET = 304,
    AARCH64_MACHINE_LOAD_TABLE_OFFSET = 312,
    AARCH64_MACHINE_SIDE_EXIT_OFFSET = 320,
    AARCH64_MACHINE_STORE_TABLE_OFFSET = 328,
    AARCH64_MACHINE_MISS_CONTEXT_OFFSET = 336,
    AARCH64_MACHINE_MISS_HANDLER_OFFSET = 344,
    AARCH64_MACHINE_CHAIN_PAGE_OFFSET = 352,
    AARCH64_MACHINE_CHAIN_HEAD_OFFSET = 360,
    AARCH64_MACHINE_CHAIN_DIRTY_OFFSET = 368,
    AARCH64_MACHINE_CHAIN_RETIRED_OFFSET = 376,
    AARCH64_MACHINE_CHAIN_LAST_OFFSET = 384,
    AARCH64_MACHINE_CHAIN_FROM_OFFSET = 392,
    AARCH64_MACHINE_CHAIN_LEFT_OFFSET = 400,
    AARCH64_GUEST_REFILL_WORDS = 10,
    AARCH64_MACHINE_SET_FLAG_WORDS = 5,
    AARCH64_MACHINE_UNDEFINE_FLAG_WORDS = 3,
    AARCH64_MACHINE_FLAG_GUARD_WORDS = 2
};

#if UINTPTR_MAX == UINT64_MAX
_Static_assert(offsetof(UsirMachine, registers) == 0,
               "AArch64 machine ABI register offset changed");
_Static_assert(offsetof(UsirMachine, flags) ==
                   AARCH64_MACHINE_FLAGS_OFFSET,
               "AArch64 machine ABI flags offset changed");
_Static_assert(offsetof(UsirMachine, defined_flags) ==
                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET,
               "AArch64 machine ABI defined_flags offset changed");
_Static_assert(offsetof(UsirMachine, memory) ==
                   AARCH64_MACHINE_MEMORY_OFFSET,
               "AArch64 machine ABI memory offset changed");
_Static_assert(offsetof(UsirMachine, memory_size) ==
                   AARCH64_MACHINE_MEMORY_SIZE_OFFSET,
               "AArch64 machine ABI memory_size offset changed");
_Static_assert(offsetof(UsirMachine, next_pc) ==
                   AARCH64_MACHINE_NEXT_PC_OFFSET,
               "AArch64 machine ABI next_pc offset changed");
_Static_assert(offsetof(UsirMachine, exception) ==
                   AARCH64_MACHINE_EXCEPTION_OFFSET,
               "AArch64 machine ABI exception offset changed");
_Static_assert(offsetof(UsirMachine, exited) ==
                   AARCH64_MACHINE_EXITED_OFFSET,
               "AArch64 machine ABI exited offset changed");
_Static_assert(offsetof(UsirMachine, memory_base) ==
                   AARCH64_MACHINE_MEMORY_BASE_OFFSET,
               "AArch64 machine ABI memory_base offset changed");
#endif

static void reset_result(SkrAarch64EmitResult *result) {
    memset(result, 0, sizeof *result);
    result->status = SKR_AARCH64_EMIT_OK;
    result->failing_instruction = SIZE_MAX;
    result->failing_opcode = USIR_OP_INVALID;
}

/* Keep emission diagnostics independent of hosted printf. */
static size_t append_emit_text(char *out, size_t capacity, size_t used,
                               const char *text, size_t limit) {
    if (!capacity || used >= capacity)
        return used;
    while (limit && used < capacity - 1 && *text) {
        out[used++] = *text++;
        --limit;
    }
    out[used] = '\0';
    return used;
}

static SkrAarch64EmitStatus fail_emit_detail(SkrAarch64EmitResult *result,
                                             SkrAarch64EmitStatus status,
                                             size_t instruction, UsirOpcode opcode,
                                             const char *prefix, const char *detail,
                                             size_t detail_limit) {
    result->status = status;
    result->failing_instruction = instruction;
    result->failing_opcode = opcode;
    size_t used = append_emit_text(result->error, sizeof result->error, 0,
                                   prefix, SIZE_MAX);
    (void)append_emit_text(result->error, sizeof result->error, used,
                           detail, detail_limit);
    return status;
}

static SkrAarch64EmitStatus fail_emit(SkrAarch64EmitResult *result,
                                      SkrAarch64EmitStatus status,
                                      size_t instruction,
                                      UsirOpcode opcode,
                                      const char *message) {
    return fail_emit_detail(result, status, instruction, opcode, "", message, SIZE_MAX);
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

static uint64_t guest_store_guarded(const UsirInstruction *instruction) {
    return instruction->immediate - (instruction->auxiliary >> 16) - 7;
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
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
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
    case USIR_OP_GET_REGISTER_SLICE:
    case USIR_OP_SET_REGISTER_SLICE:
    case USIR_OP_GET_FLAG:
    case USIR_OP_SET_FLAG:
    case USIR_OP_UNDEFINE_FLAG:
    case USIR_OP_SET_FLAG_IF:
    case USIR_OP_UNDEFINE_FLAG_IF:
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_SHL:
    case USIR_OP_LSHR:
    case USIR_OP_ASHR:
    case USIR_OP_ICMP_EQ:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_SELECT:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
    case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
    case USIR_OP_PARITY8:
    case USIR_OP_EXTRACT_BIT:
    case USIR_OP_LOAD:
    case USIR_OP_GUEST_LOAD:
    case USIR_OP_STORE:
    case USIR_OP_GUEST_STORE:
    case USIR_OP_DISPATCH:
    case USIR_OP_DISPATCH_IF:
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
        return fail_emit_detail(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                                USIR_OP_INVALID, "invalid USIR: ", validation_error, 160);
    }

    size_t words = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        size_t emitted = 0;

        if (!skr_aarch64_opcode_is_supported(opcode)) {
            return fail_emit_detail(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE, index,
                                    opcode, "unsupported USIR opcode ", usir_opcode_name(opcode),
                                    SIZE_MAX);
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
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND:
            if (!scalar_width(instruction->type) ||
                ((opcode == USIR_OP_ZERO_EXTEND || opcode == USIR_OP_SIGN_EXTEND) &&
                 !scalar_width(value_type(program, instruction->inputs[0]))))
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

enum {
    AARCH64_STACK_ADJUST_CHUNK = 4080,
    AARCH64_MAX_BRANCH_WORDS = 0x01ffffff
};

typedef struct MachinePlan {
    size_t frame_size;
    size_t adjust_words;
    size_t total_words;
    size_t undefined_error_offset;
    size_t memory_fault_offset;
    int has_undefined_exit;
    int has_memory_fault_exit;
} MachinePlan;

_Static_assert(offsetof(UsirMachine, load_table) == AARCH64_MACHINE_LOAD_TABLE_OFFSET,
               "UsirMachine.load_table offset");
_Static_assert(offsetof(UsirMachine, side_exit_retired) == AARCH64_MACHINE_SIDE_EXIT_OFFSET,
               "UsirMachine.side_exit_retired offset");

_Static_assert(offsetof(UsirMachine, store_table) == AARCH64_MACHINE_STORE_TABLE_OFFSET,
               "UsirMachine.store_table offset");
_Static_assert(offsetof(UsirMachine, miss_context) == AARCH64_MACHINE_MISS_CONTEXT_OFFSET,
               "UsirMachine.miss_context offset");
_Static_assert(offsetof(UsirMachine, chain_page) == AARCH64_MACHINE_CHAIN_PAGE_OFFSET &&
               offsetof(UsirMachine, chain_head) == AARCH64_MACHINE_CHAIN_HEAD_OFFSET &&
               offsetof(UsirMachine, chain_dirty) == AARCH64_MACHINE_CHAIN_DIRTY_OFFSET &&
               offsetof(UsirMachine, chain_retired) == AARCH64_MACHINE_CHAIN_RETIRED_OFFSET &&
               offsetof(UsirMachine, chain_last) == AARCH64_MACHINE_CHAIN_LAST_OFFSET &&
               offsetof(UsirMachine, chain_from) == AARCH64_MACHINE_CHAIN_FROM_OFFSET &&
               offsetof(UsirMachine, chain_left) == AARCH64_MACHINE_CHAIN_LEFT_OFFSET,
               "machine chain offsets");
_Static_assert(offsetof(UsirMachine, miss_handler) == AARCH64_MACHINE_MISS_HANDLER_OFFSET,
               "UsirMachine.miss_handler offset");

static int machine_i1(UsirType type) {
    return usir_type_equal(type, usir_type_integer(1));
}

static int machine_scalar(UsirType type) {
    return machine_i1(type) || scalar_width(type);
}

static unsigned machine_memory_bytes(UsirType type) {
    if (type.kind != USIR_TYPE_INTEGER || type.lanes != 1)
        return 0;
    return type.bits == 8 || type.bits == 16 || type.bits == 32 || type.bits == 64
               ? type.bits / 8
               : 0;
}

static uint64_t machine_value_mask(UsirType type) {
    return type.bits == 64 ? UINT64_MAX
                           : (UINT64_C(1) << type.bits) - 1;
}

static unsigned machine_register_width(UsirType type) {
    return type.bits == 64 ? 64 : 32;
}

static size_t stack_adjust_word_count(size_t frame_size) {
    return (frame_size + AARCH64_STACK_ADJUST_CHUNK - 1) /
           AARCH64_STACK_ADJUST_CHUNK;
}

static SkrAarch64EmitStatus unsupported_machine_type(
    SkrAarch64EmitResult *result, size_t index, UsirOpcode opcode,
    const char *message) {
    return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE, index,
                     opcode, message);
}

static SkrAarch64EmitStatus preflight_machine(
    const UsirProgram *program, SkrAarch64EmitResult *result,
    MachinePlan *plan) {
    char validation_error[192];
    UsirStatus validation =
        usir_validate(program, validation_error, sizeof validation_error);
    if (validation != USIR_STATUS_OK) {
        return fail_emit_detail(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                                USIR_OP_INVALID, "invalid USIR: ", validation_error, 160);
    }
    if (program->value_count > SKR_AARCH64_MACHINE_MAX_SSA_VALUES)
        return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                         SIZE_MAX, USIR_OP_INVALID,
                         "stateful SSA spill budget is exhausted");

    memset(plan, 0, sizeof *plan);
    plan->frame_size = (program->value_count * 8 + 15) & ~(size_t)15;
    plan->adjust_words = stack_adjust_word_count(plan->frame_size);
    size_t words = 3 + plan->adjust_words;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        size_t emitted = 0;
        if (!skr_aarch64_machine_opcode_is_supported(opcode)) {
            return fail_emit_detail(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE, index,
                                    opcode, "unsupported stateful USIR opcode ", usir_opcode_name(opcode),
                                    SIZE_MAX);
        }

        switch (opcode) {
        case USIR_OP_CONSTANT:
            if (!machine_scalar(instruction->type) &&
                !machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful constant type is not i1/i8/i16/i32/i64");
            emitted = constant_word_count(
                          instruction->immediate &
                              machine_value_mask(instruction->type),
                          machine_register_width(instruction->type)) +
                      1;
            break;
        case USIR_OP_GET_REGISTER:
            if (!scalar_width(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful register read type is not i32/i64");
            emitted = 2;
            break;
        case USIR_OP_SET_REGISTER:
            if (!scalar_width(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful register write type is not i32/i64");
            emitted = 2;
            break;
        case USIR_OP_GET_REGISTER_SLICE:
        case USIR_OP_ZERO_EXTEND:
            emitted = 3;
            break;
        case USIR_OP_SIGN_EXTEND:
            emitted = instruction->type.bits == 16 ? 4 : 3;
            break;
        case USIR_OP_SET_REGISTER_SLICE:
            emitted = 4;
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            if (!machine_memory_bytes(instruction->type))
                return unsupported_machine_type(result, index, opcode,
                                                "stateful shift requires i8/i16/i32/i64");
            emitted = 7 + (instruction->type.bits < 32 ?
                           1 + (opcode == USIR_OP_ASHR) : 0);
            plan->has_undefined_exit = 1;
            break;
        case USIR_OP_GET_FLAG:
            if (!machine_i1(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful flag read type is not i1");
            emitted = 6;
            plan->has_undefined_exit = 1;
            break;
        case USIR_OP_SET_FLAG:
        case USIR_OP_SET_FLAG_IF:
            emitted = AARCH64_MACHINE_SET_FLAG_WORDS;
            if (opcode == USIR_OP_SET_FLAG_IF)
                emitted += AARCH64_MACHINE_FLAG_GUARD_WORDS;
            break;
        case USIR_OP_UNDEFINE_FLAG:
        case USIR_OP_UNDEFINE_FLAG_IF:
            emitted = AARCH64_MACHINE_UNDEFINE_FLAG_WORDS;
            if (opcode == USIR_OP_UNDEFINE_FLAG_IF)
                emitted += AARCH64_MACHINE_FLAG_GUARD_WORDS;
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
            if (!machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful arithmetic type is not i8/i16/i32/i64");
            emitted = 4 + (instruction->type.bits < 32);
            break;
        case USIR_OP_IMUL:
            if (!scalar_width(instruction->type) && machine_memory_bytes(instruction->type) != 2)
                return unsupported_machine_type(result, index, opcode,
                                                "stateful multiply type is not i16/i32/i64");
            emitted = 4 + (instruction->type.bits == 16);
            break;
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            if (!machine_scalar(instruction->type) && !machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "unsupported stateful logical type");
            emitted = 4;
            break;
        case USIR_OP_ICMP_EQ:
        case USIR_OP_ICMP_ULT:
        case USIR_OP_CARRY_ADD: {
            const UsirType operand = value_type(program, instruction->inputs[0]);
            if (!machine_i1(instruction->type) || !machine_memory_bytes(operand))
                return unsupported_machine_type(
                    result, index, opcode,
                    "unsupported stateful comparison or carry type");
            emitted = 5;
            break;
        }
        case USIR_OP_SELECT:
            if (!machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful select type is not i8/i16/i32/i64");
            emitted = 6;
            break;
        case USIR_OP_OVERFLOW_ADD:
        case USIR_OP_OVERFLOW_SUB: {
            const UsirType operand = value_type(program, instruction->inputs[0]);
            if (!machine_i1(instruction->type) || !machine_memory_bytes(operand))
                return unsupported_machine_type(
                    result, index, opcode,
                    "unsupported stateful overflow type");
            emitted = 8;
            break;
        }
        case USIR_OP_AUX_CARRY:
            if (!machine_i1(instruction->type) ||
                !machine_memory_bytes(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful auxiliary-carry operands are not i8/i16/i32/i64");
            emitted = 7;
            break;
        case USIR_OP_PARITY8:
            if (!machine_i1(instruction->type) ||
                !machine_memory_bytes(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful parity operand is not i8/i16/i32/i64");
            emitted = 8;
            break;
        case USIR_OP_EXTRACT_BIT:
            if (!machine_i1(instruction->type) ||
                !machine_memory_bytes(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful bit extraction requires an i8/i16/i32/i64 operand");
            emitted = 3;
            break;
        case USIR_OP_LOAD: {
            unsigned bytes = machine_memory_bytes(instruction->type);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || !scalar_width(address))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful load requires i32/i64 address and i8/i16/i32/i64 value");
            emitted = 18 + 2 * bytes + (address.bits == 64 && bytes > 1 ? 3 : 0);
            plan->has_memory_fault_exit = 1;
            break;
        }
        case USIR_OP_GUEST_LOAD: {
            unsigned bytes = machine_memory_bytes(instruction->type);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || address.bits != 64 || !(instruction->auxiliary & 0xffffu))
                return unsupported_machine_type(
                    result, index, opcode,
                    "guest load requires i64 address and i8/i16/i32/i64 value");
            /* address, table, probe, load, result, skip; then the side exit:
             * pc, store pc, count, store count, exited, store, epilogue. */
            emitted = 2 + (bytes > 1 ? 11 : 8) + 3 +
                      (instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL ? 3 : 0) +
                      AARCH64_GUEST_REFILL_WORDS +
                      constant_word_count(instruction->immediate, 64) + 5 +
                      plan->adjust_words + 2;
            break;
        }
        case USIR_OP_GUEST_STORE: {
            UsirType stored = value_type(program, instruction->inputs[1]);
            unsigned bytes = machine_memory_bytes(stored);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || address.bits != 64 || !(instruction->auxiliary & 0xffffu))
                return unsupported_machine_type(
                    result, index, opcode,
                    "guest store requires i64 address and i8/i16/i32/i64 value");
            /* address, guard constant, sub, cmp, branch, table, probe, value,
             * store, skip, side exit. */
            emitted = 1 + constant_word_count(guest_store_guarded(instruction), 64) + 3 +
                      AARCH64_GUEST_REFILL_WORDS +
                      1 + (bytes > 1 ? 11 : 8) + 3 +
                      constant_word_count(instruction->immediate, 64) + 5 +
                      plan->adjust_words + 2;
            break;
        }
        case USIR_OP_STORE: {
            UsirType stored =
                value_type(program, instruction->inputs[1]);
            unsigned bytes = machine_memory_bytes(stored);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || !scalar_width(address))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful store requires i32/i64 address and i8/i16/i32/i64 value");
            emitted = 18 + 2 * bytes + (address.bits == 64 && bytes > 1 ? 3 : 0);
            plan->has_memory_fault_exit = 1;
            break;
        }
        case USIR_OP_DISPATCH:
            if (!scalar_width(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful dispatch target type is not i32/i64");
            emitted = 6 + plan->adjust_words;
            break;
        case USIR_OP_DISPATCH_IF:
            if (!machine_i1(
                    value_type(program, instruction->inputs[0])) ||
                !scalar_width(
                    value_type(program, instruction->inputs[1])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful conditional dispatch types are invalid");
            emitted = 10 + plan->adjust_words;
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
    if (plan->has_undefined_exit) {
        plan->undefined_error_offset = words * 4;
        if (!add_words(&words, plan->adjust_words + 2))
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM,
                             SIZE_MAX, USIR_OP_INVALID,
                             "generated code size overflows size_t");
    }
    if (plan->has_memory_fault_exit) {
        plan->memory_fault_offset = words * 4;
        if (!add_words(&words, plan->adjust_words + 2))
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM,
                             SIZE_MAX, USIR_OP_INVALID,
                             "generated code size overflows size_t");
    }
    if (words > AARCH64_MAX_BRANCH_WORDS)
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                         USIR_OP_INVALID,
                         "generated code exceeds AArch64 branch range");
    plan->total_words = words;
    result->code_size = words * 4;
    result->instruction_count = words;
    return SKR_AARCH64_EMIT_OK;
}

static uint32_t memory_unsigned_word(uint32_t opcode, unsigned target,
                                     unsigned base_register,
                                     size_t byte_offset, unsigned scale) {
    return opcode | (uint32_t)(byte_offset >> scale) << 10 |
           (uint32_t)base_register << 5 | (uint32_t)target;
}

static size_t spill_offset(UsirValue value) {
    return ((size_t)value - 1) * 8;
}

static void emit_spill_load(uint8_t *output, size_t *offset,
                            unsigned target, UsirValue value) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), target, 31,
                                   spill_offset(value), 3));
}

static void emit_spill_store(uint8_t *output, size_t *offset,
                             unsigned source, UsirValue value) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), source, 31,
                                   spill_offset(value), 3));
}

static void emit_stack_adjust(uint8_t *output, size_t *offset,
                              size_t frame_size, int subtract) {
    size_t remaining = frame_size;
    uint32_t base = subtract ? UINT32_C(0xd1000000)
                             : UINT32_C(0x91000000);
    while (remaining) {
        unsigned chunk = remaining > AARCH64_STACK_ADJUST_CHUNK
                             ? AARCH64_STACK_ADJUST_CHUNK
                             : (unsigned)remaining;
        emit_word(output, offset,
                  base | (uint32_t)chunk << 10 |
                      UINT32_C(31) << 5 | UINT32_C(31));
        remaining -= chunk;
    }
}

static void emit_machine_prologue(uint8_t *output, size_t *offset,
                                  const MachinePlan *plan) {
    /* mov x17,x0 */
    emit_word(output, offset, UINT32_C(0xaa0003f1));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 31, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 31, 17,
                                   AARCH64_MACHINE_EXCEPTION_OFFSET, 2));
    emit_stack_adjust(output, offset, plan->frame_size, 1);
}

static void emit_machine_constant(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    UsirInstruction temporary = *instruction;
    temporary.result = 9;
    temporary.type =
        usir_type_integer(machine_register_width(instruction->type));
    temporary.immediate &= machine_value_mask(instruction->type);
    emit_constant(output, offset, &temporary);
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_get_register(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    size_t register_offset =
        (size_t)instruction->auxiliary * sizeof(uint64_t);
    unsigned wide = instruction->type.bits == 64;
    emit_word(output, offset,
              memory_unsigned_word(wide ? UINT32_C(0xf9400000)
                                        : UINT32_C(0xb9400000),
                                   9, 17, register_offset, 2 + wide));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_set_register(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    size_t register_offset =
        (size_t)instruction->auxiliary * sizeof(uint64_t);
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   register_offset, 3));
}

static uint32_t ubfm_word(unsigned bits, unsigned destination,
                          unsigned source, unsigned immediate_rotate,
                          unsigned immediate_mask) {
    uint32_t base = bits == 64 ? UINT32_C(0xd3400000)
                               : UINT32_C(0x53000000);
    return base | (uint32_t)immediate_rotate << 16 |
           (uint32_t)immediate_mask << 10 |
           (uint32_t)source << 5 | (uint32_t)destination;
}

static void emit_integer_extension(uint8_t *output, size_t *offset,
                                    const UsirInstruction *instruction,
                                    unsigned destination, unsigned source, unsigned bits) {
    const unsigned result_bits = instruction->type.bits;
    if (instruction->opcode == USIR_OP_ZERO_EXTEND) {
        /* A W write also clears the upper half of its X register. */
        emit_word(output, offset, ubfm_word(32, destination, source, 0, bits - 1));
        return;
    }
    const unsigned width = result_bits == 64 ? 64 : 32;
    /* SBFM uses the same fields as UBFM with bit 30 clear. */
    emit_word(output, offset, ubfm_word(width, destination, source, 0, bits - 1) &
                              ~UINT32_C(0x40000000));
    if (result_bits == 16)
        emit_word(output, offset, ubfm_word(32, destination, destination, 0, 15));
}

static void emit_machine_get_register_slice(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    const size_t reg = (size_t)instruction->auxiliary * sizeof(uint64_t);
    const unsigned low = (unsigned)instruction->immediate;
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 9, 17, reg, 3));
    emit_word(output, offset, ubfm_word(64, 9, 9, low, low + instruction->type.bits - 1));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_set_register_slice(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction, unsigned bits) {
    const size_t reg = (size_t)instruction->auxiliary * sizeof(uint64_t);
    const unsigned rotate = (64u - (unsigned)instruction->immediate) & 63u;
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 9, 17, reg, 3));
    emit_spill_load(output, offset, 10, instruction->inputs[0]);
    emit_word(output, offset, UINT32_C(0xb3400000) | rotate << 16 | (bits - 1) << 10 |
                                UINT32_C(10) << 5 | 9u); /* bfi x9,x10,#low,#bits */
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9000000), 9, 17, reg, 3));
}

static uint32_t branch_word(size_t source_offset, size_t target_offset) {
    int64_t displacement =
        ((int64_t)target_offset - (int64_t)source_offset) / 4;
    return UINT32_C(0x14000000) |
           ((uint32_t)displacement & UINT32_C(0x03ffffff));
}

static void emit_machine_get_flag(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan) {
    unsigned flag = instruction->auxiliary;
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
    /* tbnz x9,#flag,+8 skips the branch to the shared error epilogue. */
    emit_word(output, offset,
              UINT32_C(0x37000000) | (uint32_t)flag << 19 |
                  UINT32_C(2) << 5 | UINT32_C(9));
    emit_word(output, offset,
              branch_word(*offset, plan->undefined_error_offset));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_FLAGS_OFFSET, 3));
    emit_word(output, offset, ubfm_word(64, 9, 9, flag, flag));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_set_flag(
    uint8_t *output, size_t *offset, unsigned flag, UsirValue value) {
    emit_spill_load(output, offset, 9, value);
    /* flags and defined_flags are neighbours: ldp x10,x11,[x17,#flags] */
    emit_word(output, offset, UINT32_C(0xa9402e2a) |
                                  (uint32_t)(AARCH64_MACHINE_FLAGS_OFFSET / 8) << 15);
    /* bfi x10,x9,#flag,#1 */
    emit_word(output, offset,
              UINT32_C(0xb340012a) | ((64u - flag) & 63u) << 16);
    /* orr x11,x11,#(1 << flag) */
    emit_word(output, offset,
              UINT32_C(0xb240016b) | ((64u - flag) & 63u) << 16);
    /* stp x10,x11,[x17,#flags] */
    emit_word(output, offset, UINT32_C(0xa9002e2a) |
                                  (uint32_t)(AARCH64_MACHINE_FLAGS_OFFSET / 8) << 15);
}

static void emit_machine_flag_guard(uint8_t *output, size_t *offset,
                                    UsirValue condition, unsigned body_words) {
    emit_spill_load(output, offset, 9, condition);
    emit_word(output, offset, UINT32_C(0x34000009) | (body_words + 1u) << 5); /* cbz w9 */
}

static void emit_machine_undefine_flag(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    unsigned flag = instruction->auxiliary;
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
    /* and x9,x9,#~(1 << flag): 63 ones rotated so that the zero lands on the flag */
    emit_word(output, offset,
              UINT32_C(0x9240f929) | ((63u - flag) & 63u) << 16);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
}

static void emit_machine_binary(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    const UsirOpcode opcode = (UsirOpcode)instruction->opcode;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    uint32_t word = binary_base(opcode, machine_register_width(instruction->type));
    word |= UINT32_C(10) << 16 | UINT32_C(9) << 5 | UINT32_C(11);
    emit_word(output, offset, word);
    if ((opcode == USIR_OP_IADD || opcode == USIR_OP_ISUB || opcode == USIR_OP_IMUL) &&
        instruction->type.bits < 32)
        emit_word(output, offset, ubfm_word(32, 11, 11, 0, instruction->type.bits - 1));
    emit_spill_store(output, offset, 11, instruction->result);
}

static uint32_t cset_word(unsigned destination, unsigned condition) {
    unsigned inverted = condition ^ 1u;
    return UINT32_C(0x1a800400) | UINT32_C(31) << 16 |
           (uint32_t)inverted << 12 | UINT32_C(31) << 5 |
           (uint32_t)destination;
}

static void emit_machine_comparison_or_flag(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    unsigned bits) {
    UsirOpcode opcode = (UsirOpcode)instruction->opcode;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    if (opcode == USIR_OP_CARRY_ADD && bits < 32) {
        /* The narrow carry is the first bit above the operand width. */
        emit_word(output, offset, UINT32_C(0x0b0a012b)); /* add w11,w9,w10 */
        emit_word(output, offset, ubfm_word(32, 11, 11, bits, bits));
    } else {
        const int carry = opcode == USIR_OP_CARRY_ADD;
        uint32_t arithmetic = carry ? UINT32_C(0x2b000000) : UINT32_C(0x6b000000);
        unsigned condition = carry ? 2u : (opcode == USIR_OP_ICMP_EQ ? 0u : 3u);
        if (bits == 64) arithmetic |= UINT32_C(0x80000000);
        emit_word(output, offset,
                  arithmetic | UINT32_C(10) << 16 |
                      UINT32_C(9) << 5 | UINT32_C(31));
        emit_word(output, offset, cset_word(11, condition));
    }
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_select(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    emit_word(output, offset, UINT32_C(0x7100013f)); /* cmp w9,#0 */
    const uint32_t sf = instruction->type.bits == 64 ? UINT32_C(0x80000000) : 0;
    emit_word(output, offset, sf | UINT32_C(0x1a8b114b)); /* csel w/x11,w/x10,w/x11,ne */
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_overflow(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    unsigned bits) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    uint32_t sf = bits == 64 ? UINT32_C(0x80000000) : 0;
    int add = (UsirOpcode)instruction->opcode == USIR_OP_OVERFLOW_ADD;
    /* XOR operands and result, then AND for subtraction or BIC for addition. */
    emit_word(output, offset, sf | (add ? UINT32_C(0x4a0a012c)
                                       : UINT32_C(0x4a0a012a)));
    emit_word(output, offset, sf | UINT32_C(0x4a0b012b));
    emit_word(output, offset, sf | (add ? UINT32_C(0x0a2c016b)
                                       : UINT32_C(0x0a0a016b)));
    emit_word(output, offset, ubfm_word(bits, 11, 11, bits - 1, bits - 1));
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_aux_carry(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    emit_word(output, offset, UINT32_C(0x4a0a0129)); /* eor w9,w9,w10 */
    emit_word(output, offset, UINT32_C(0x4a0b0129)); /* eor w9,w9,w11 */
    emit_word(output, offset, ubfm_word(32, 9, 9, 4, 4));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_parity(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    for (unsigned shift = 4; shift; shift >>= 1)
        emit_word(output, offset,
                  UINT32_C(0x4a400000) | UINT32_C(9) << 16 |
                      (uint32_t)shift << 10 | UINT32_C(9) << 5 |
                      UINT32_C(9));
    emit_word(output, offset, ubfm_word(32, 9, 9, 0, 0));
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset, UINT32_C(0x4a0a0129)); /* eor w9,w9,w10 */
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_extract_bit(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    unsigned bits) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    unsigned bit = (unsigned)instruction->immediate;
    emit_word(output, offset, ubfm_word(bits, 9, 9, bit, bit));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_valid_or_fault(uint8_t *output, size_t *offset,
                                unsigned valid_condition,
                                size_t fault_offset) {
    /* A true condition skips the following unconditional fault branch. */
    emit_word(output, offset,
              UINT32_C(0x54000000) | UINT32_C(2) << 5 |
                  (uint32_t)valid_condition);
    emit_word(output, offset, branch_word(*offset, fault_offset));
}

static void emit_machine_shift(uint8_t *output, size_t *offset,
                               const UsirInstruction *instruction, const MachinePlan *plan) {
    const unsigned bits = instruction->type.bits;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_word(output, offset, UINT32_C(0xf100015f) | bits << 10); /* cmp x10,#bits */
    emit_valid_or_fault(output, offset, 3, plan->undefined_error_offset); /* b.lo */
    /* Narrow USIR spills are zero extended. ASRV needs the sign of the
     * narrow operand in bit 31. Keep the resulting spill canonical. */
    if (bits < 32 && instruction->opcode == USIR_OP_ASHR)
        emit_word(output, offset, ubfm_word(32, 9, 9, 0, bits - 1) & ~UINT32_C(0x40000000));
    const uint32_t base = bits == 64 ? UINT32_C(0x9ac02000) : UINT32_C(0x1ac02000);
    uint32_t operation = base;
    if (instruction->opcode == USIR_OP_LSHR) operation |= UINT32_C(0x400); /* LSRV */
    if (instruction->opcode == USIR_OP_ASHR) operation |= UINT32_C(0x800); /* ASRV */
    emit_word(output, offset, operation | UINT32_C(10) << 16 | UINT32_C(9) << 5 | 9u);
    if (bits < 32) emit_word(output, offset, ubfm_word(32, 9, 9, 0, bits - 1));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_memory_address(
    uint8_t *output, size_t *offset, UsirValue address_value,
    unsigned address_bits, unsigned bytes, const MachinePlan *plan) {
    emit_spill_load(output, offset, 9, address_value);
    if (address_bits == 64 && bytes > 1) {
        /* adds xzr,x9,#(bytes-1); carry means the guest interval wraps. */
        emit_word(output, offset, UINT32_C(0xb1000000) |
                  (uint32_t)(bytes - 1) << 10 | UINT32_C(9) << 5 | UINT32_C(31));
        emit_valid_or_fault(output, offset, 3, plan->memory_fault_offset);
    }
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                   AARCH64_MACHINE_MEMORY_OFFSET, 3));
    /* cbnz x10,+8; b memory_fault */
    emit_word(output, offset,
              UINT32_C(0xb5000000) | UINT32_C(2) << 5 |
                  UINT32_C(10));
    emit_word(output, offset,
              branch_word(*offset, plan->memory_fault_offset));

    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                   AARCH64_MACHINE_MEMORY_BASE_OFFSET, 3));
    emit_word(output, offset,
              UINT32_C(0xeb000000) | UINT32_C(11) << 16 |
                  UINT32_C(9) << 5 | UINT32_C(31)); /* cmp x9,x11 */
    emit_valid_or_fault(output, offset, 2, plan->memory_fault_offset);
    emit_word(output, offset,
              UINT32_C(0xcb000000) | UINT32_C(11) << 16 |
                  UINT32_C(9) << 5 | UINT32_C(9)); /* sub x9,x9,x11 */

    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 12, 17,
                                   AARCH64_MACHINE_MEMORY_SIZE_OFFSET, 3));
    emit_word(output, offset,
              UINT32_C(0xeb000000) | UINT32_C(12) << 16 |
                  UINT32_C(9) << 5 | UINT32_C(31)); /* cmp x9,x12 */
    emit_valid_or_fault(output, offset, 9, plan->memory_fault_offset);
    emit_word(output, offset,
              UINT32_C(0xcb000000) | UINT32_C(9) << 16 |
                  UINT32_C(12) << 5 | UINT32_C(12)); /* sub x12,x12,x9 */
    emit_word(output, offset,
              UINT32_C(0xf1000000) | (uint32_t)bytes << 10 |
                  UINT32_C(12) << 5 | UINT32_C(31)); /* cmp x12,#bytes */
    emit_valid_or_fault(output, offset, 2, plan->memory_fault_offset);
    emit_word(output, offset,
              UINT32_C(0x8b000000) | UINT32_C(9) << 16 |
                  UINT32_C(10) << 5 | UINT32_C(10)); /* add x10,x10,x9 */
}

static void emit_machine_load(
    uint8_t *output, size_t *offset, const UsirProgram *program,
    const UsirInstruction *instruction, const MachinePlan *plan) {
    unsigned bytes = machine_memory_bytes(instruction->type);
    emit_machine_memory_address(output, offset, instruction->inputs[0],
                                value_type(program, instruction->inputs[0]).bits,
                                bytes, plan);
    emit_word(output, offset,
              UINT32_C(0x39400000) | UINT32_C(10) << 5 |
                  UINT32_C(11)); /* ldrb w11,[x10] */
    for (unsigned byte = 1; byte < bytes; ++byte) {
        emit_word(output, offset,
                  UINT32_C(0x39400000) | (uint32_t)byte << 10 |
                      UINT32_C(10) << 5 | UINT32_C(12));
        emit_word(output, offset,
                  (bytes == 8 ? UINT32_C(0xaa000000) : UINT32_C(0x2a000000)) |
                      UINT32_C(12) << 16 |
                      (uint32_t)(byte * 8) << 10 |
                      UINT32_C(11) << 5 | UINT32_C(11));
    }
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_store(
    uint8_t *output, size_t *offset, const UsirProgram *program,
    const UsirInstruction *instruction, const MachinePlan *plan) {
    UsirType stored = value_type(program, instruction->inputs[1]);
    unsigned bytes = machine_memory_bytes(stored);
    unsigned register_bits = machine_register_width(stored);
    emit_machine_memory_address(output, offset, instruction->inputs[0],
                                value_type(program, instruction->inputs[0]).bits,
                                bytes, plan);
    emit_spill_load(output, offset, 11, instruction->inputs[1]);
    for (unsigned byte = 0; byte < bytes; ++byte) {
        emit_word(output, offset,
                  UINT32_C(0x39000000) | (uint32_t)byte << 10 |
                      UINT32_C(10) << 5 | UINT32_C(11));
        if (byte + 1 < bytes)
            emit_word(output, offset,
                      ubfm_word(register_bits, 11, 11, 8, register_bits - 1));
    }
}

static void emit_machine_success_epilogue(
    uint8_t *output, size_t *offset, const MachinePlan *plan) {
    emit_stack_adjust(output, offset, plan->frame_size, 0);
    emit_word(output, offset, UINT32_C(0x52800000)); /* movz w0,#OK */
    emit_word(output, offset, UINT32_C(0xd65f03c0)); /* ret */
}

static size_t guest_exit_words(const UsirInstruction *instruction, const MachinePlan *plan) {
    return constant_word_count(instruction->immediate, 64) + 5 + plan->adjust_words + 2;
}

/* Leave before the instruction at guest address `immediate`. */
static void emit_machine_guest_exit(uint8_t *output, size_t *offset,
                                    const UsirInstruction *instruction,
                                    const MachinePlan *plan) {
    UsirInstruction pc = *instruction;
    pc.result = 9;
    pc.type = usir_type_integer(64);
    emit_constant(output, offset, &pc);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    emit_word(output, offset,
              UINT32_C(0x5280000a) |
                  (instruction->auxiliary & 0xffffu) << 5); /* movz w10,#n */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 10, 17,
                                   AARCH64_MACHINE_SIDE_EXIT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_machine_success_epilogue(output, offset, plan);
}

/* A table miss: ask miss_handler for the host address of x9. On success x12
 * holds it and execution resumes at byte offset `hit`; otherwise it falls
 * through to the side exit that follows. A block is a leaf that keeps its
 * values in stack slots, so only x17 and x30 are live across the call. */
static void emit_guest_refill(uint8_t *output, size_t *offset, unsigned info, size_t hit) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 16, 17,
                                   AARCH64_MACHINE_MISS_HANDLER_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xb4000000) | 9u << 5 | 16u); /* cbz x16,exit */
    emit_word(output, offset, UINT32_C(0xa9bf7bf1));                 /* stp x17,x30,[sp,#-16]! */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 0, 17,
                                   AARCH64_MACHINE_MISS_CONTEXT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xaa0903e1));                 /* mov x1,x9 */
    emit_word(output, offset, UINT32_C(0x52800002) | info << 5);     /* movz w2,#info */
    emit_word(output, offset, UINT32_C(0xd63f0200));                 /* blr x16 */
    emit_word(output, offset, UINT32_C(0xa8c17bf1));                 /* ldp x17,x30,[sp],#16 */
    emit_word(output, offset, UINT32_C(0xaa0003ec));                 /* mov x12,x0 */
    const int64_t back = ((int64_t)hit - (int64_t)*offset) / 4;
    emit_word(output, offset,
              UINT32_C(0xb5000000) | ((uint32_t)back & 0x7ffffu) << 5 | 12u); /* cbnz x12,hit */
}

static void emit_machine_guest_store(
    uint8_t *output, size_t *offset, const UsirProgram *program,
    const UsirInstruction *instruction, const MachinePlan *plan) {
    const unsigned bytes =
        machine_memory_bytes(value_type(program, instruction->inputs[1]));
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    UsirInstruction guarded = *instruction;
    guarded.result = 13;
    guarded.type = usir_type_integer(64);
    guarded.immediate = guest_store_guarded(instruction);
    emit_constant(output, offset, &guarded);
    emit_word(output, offset, UINT32_C(0xcb0d012d)); /* sub x13,x9,x13 */
    emit_word(output, offset,
              UINT32_C(0xf100001f) | USIR_GUEST_STORE_GUARD << 10 |
                  UINT32_C(13) << 5); /* cmp x13,#guard */
    const size_t probe_words = bytes > 1 ? 11 : 8;
    const size_t stub_words = guest_exit_words(instruction, plan);
    /* b.lo over the table load, probe, value load, store, skip branch and refill. */
    emit_word(output, offset,
              skr_tlb_probe_branch(3u, 0, probe_words + 5 + AARCH64_GUEST_REFILL_WORDS));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                   AARCH64_MACHINE_STORE_TABLE_OFFSET, 3));
    uint32_t probe[SKR_AARCH64_TLB_PROBE_MAX_WORDS];
    const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 9, 10, 12, 11, 13,
                                                   bytes, 0, probe_words + 3);
    for (size_t i = 0; i < used; ++i) emit_word(output, offset, probe[i]);
    const size_t hit = *offset;
    emit_spill_load(output, offset, 11, instruction->inputs[1]);
    const uint32_t store = bytes == 8 ? UINT32_C(0xf9000000)
                         : bytes == 4 ? UINT32_C(0xb9000000)
                         : bytes == 2 ? UINT32_C(0x79000000) : UINT32_C(0x39000000);
    emit_word(output, offset, store | UINT32_C(12) << 5 | UINT32_C(11));
    emit_word(output, offset, branch_word(*offset, *offset +
              (stub_words + AARCH64_GUEST_REFILL_WORDS + 1) * 4));
    emit_guest_refill(output, offset, bytes | 256u, hit);
    emit_machine_guest_exit(output, offset, instruction, plan);
}

static void emit_machine_guest_load(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan) {
    const unsigned bytes = machine_memory_bytes(instruction->type);
    /* x9 address, x10 table, x12 host address; x11 and x13 are probe scratch. */
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                   AARCH64_MACHINE_LOAD_TABLE_OFFSET, 3));
    const size_t probe_words = bytes > 1 ? 11 : 8;
    const int canonical = (instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL) != 0;
    /* The miss target follows the load, the optional address check, the spill
     * store and the skip branch. */
    const size_t miss = probe_words + 3 + (canonical ? 3 : 0);
    uint32_t probe[SKR_AARCH64_TLB_PROBE_MAX_WORDS];
    const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 9, 10, 12, 11, 13,
                                                   bytes, 0, miss);
    for (size_t i = 0; i < used; ++i) emit_word(output, offset, probe[i]);
    const size_t hit = *offset;
    const uint32_t load = bytes == 8 ? UINT32_C(0xf9400000)
                        : bytes == 4 ? UINT32_C(0xb9400000)
                        : bytes == 2 ? UINT32_C(0x79400000) : UINT32_C(0x39400000);
    emit_word(output, offset, load | UINT32_C(12) << 5 | UINT32_C(11));
    if (canonical) {
        /* sbfx x13,x11,#0,#48 ; cmp x13,x11 ; b.ne stub (spill store, branch) */
        emit_word(output, offset, UINT32_C(0x9340bc00) | UINT32_C(11) << 5 | UINT32_C(13));
        emit_word(output, offset,
                  UINT32_C(0xeb00001f) | UINT32_C(11) << 16 | UINT32_C(13) << 5);
        /* A non-canonical value leaves; it is not a table miss. */
        emit_word(output, offset,
                  skr_tlb_probe_branch(1u, 0, 3 + AARCH64_GUEST_REFILL_WORDS));
    }
    emit_spill_store(output, offset, 11, instruction->result);
    const size_t stub_words = guest_exit_words(instruction, plan);
    emit_word(output, offset, branch_word(*offset, *offset +
              (stub_words + AARCH64_GUEST_REFILL_WORDS + 1) * 4));
    emit_guest_refill(output, offset, bytes, hit);
    emit_machine_guest_exit(output, offset, instruction, plan);
}

static void emit_machine_dispatch(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_machine_success_epilogue(output, offset, plan);
}

static void emit_machine_dispatch_if(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan, unsigned bits) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    emit_word(output, offset,
              UINT32_C(0x71000000) | UINT32_C(9) << 5 |
                  UINT32_C(31)); /* cmp w9,#0 */
    emit_word(output, offset,
              (bits == 64 ? UINT32_C(0x9a800000) : UINT32_C(0x1a800000)) |
                  UINT32_C(11) << 16 |
                  UINT32_C(1) << 12 | UINT32_C(10) << 5 |
                  UINT32_C(10)); /* csel w10,w10,w11,ne */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 10, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280002b)); /* movz w11,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 11, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_machine_success_epilogue(output, offset, plan);
}

static void emit_machine_status_epilogue(
    uint8_t *output, size_t *offset, const MachinePlan *plan,
    UsirStatus status) {
    emit_stack_adjust(output, offset, plan->frame_size, 0);
    emit_word(output, offset,
              UINT32_C(0x52800000) |
                  (uint32_t)status << 5);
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
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND:
            emit_integer_extension(output, &offset, instruction,
                instruction->result, instruction->inputs[0],
                value_type(program, instruction->inputs[0]).bits);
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

/* A flag read fails only on an undefined flag. When every such read is of a
 * flag the block has not undefined itself, its definedness is decided at entry. */
static void classify_failure(const UsirProgram *program, const MachinePlan *plan,
                             SkrAarch64EmitResult *result) {
    uint32_t needs = 0, defined = 0, undefined = 0;
    result->cannot_fail = 0;
    result->needs_defined = 0;
    if (plan->has_memory_fault_exit) return;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const uint32_t bit = UINT32_C(1) << (instruction->auxiliary & 31u);
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_GET_FLAG:
            if (undefined & bit) return;
            if (!(defined & bit)) needs |= bit;
            break;
        case USIR_OP_SET_FLAG:
            defined |= bit;
            undefined &= ~bit;
            break;
        case USIR_OP_UNDEFINE_FLAG:
        case USIR_OP_UNDEFINE_FLAG_IF:
            undefined |= bit;
            defined &= ~bit;
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            return; /* An out-of-range count is an error path. */
        default:
            break;
        }
    }
    result->cannot_fail = 1;
    result->needs_defined = needs;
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

    MachinePlan plan;
    SkrAarch64EmitStatus status =
        preflight_machine(program, result, &plan);
    if (status != SKR_AARCH64_EMIT_OK) return status;
    classify_failure(program, &plan, result);
    if (!output) return SKR_AARCH64_EMIT_OK;
    if (output_capacity < result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,
                         USIR_OP_INVALID,
                         "stateful AArch64 output buffer is too small");

    size_t offset = 0;
    emit_machine_prologue(output, &offset, &plan);
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_CONSTANT:
            emit_machine_constant(output, &offset, instruction);
            break;
        case USIR_OP_GET_REGISTER:
            emit_machine_get_register(output, &offset, instruction);
            break;
        case USIR_OP_SET_REGISTER:
            emit_machine_set_register(output, &offset, instruction);
            break;
        case USIR_OP_GET_REGISTER_SLICE:
            emit_machine_get_register_slice(output, &offset, instruction);
            break;
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND:
            emit_spill_load(output, &offset, 9, instruction->inputs[0]);
            emit_integer_extension(output, &offset, instruction, 9, 9,
                value_type(program, instruction->inputs[0]).bits);
            emit_spill_store(output, &offset, 9, instruction->result);
            break;
        case USIR_OP_SET_REGISTER_SLICE:
            emit_machine_set_register_slice(output, &offset, instruction,
                value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_GET_FLAG:
            emit_machine_get_flag(output, &offset, instruction, &plan);
            break;
        case USIR_OP_SET_FLAG:
        case USIR_OP_SET_FLAG_IF: {
            const int conditional = instruction->opcode == USIR_OP_SET_FLAG_IF;
            if (conditional)
                emit_machine_flag_guard(output, &offset, instruction->inputs[0],
                                        AARCH64_MACHINE_SET_FLAG_WORDS);
            emit_machine_set_flag(output, &offset, instruction->auxiliary,
                                  instruction->inputs[conditional]);
            break;
        }
        case USIR_OP_UNDEFINE_FLAG:
        case USIR_OP_UNDEFINE_FLAG_IF:
            if (instruction->opcode == USIR_OP_UNDEFINE_FLAG_IF)
                emit_machine_flag_guard(output, &offset, instruction->inputs[0],
                                        AARCH64_MACHINE_UNDEFINE_FLAG_WORDS);
            emit_machine_undefine_flag(output, &offset, instruction);
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            emit_machine_binary(output, &offset, instruction);
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            emit_machine_shift(output, &offset, instruction, &plan);
            break;
        case USIR_OP_ICMP_EQ:
        case USIR_OP_ICMP_ULT:
        case USIR_OP_CARRY_ADD:
            emit_machine_comparison_or_flag(
                output, &offset, instruction,
                value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_SELECT:
            emit_machine_select(output, &offset, instruction);
            break;
        case USIR_OP_OVERFLOW_ADD:
        case USIR_OP_OVERFLOW_SUB:
            emit_machine_overflow(output, &offset, instruction,
                                  value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_AUX_CARRY:
            emit_machine_aux_carry(output, &offset, instruction);
            break;
        case USIR_OP_PARITY8:
            emit_machine_parity(output, &offset, instruction);
            break;
        case USIR_OP_EXTRACT_BIT:
            emit_machine_extract_bit(output, &offset, instruction,
                                     value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_LOAD:
            emit_machine_load(output, &offset, program, instruction, &plan);
            break;
        case USIR_OP_GUEST_LOAD:
            emit_machine_guest_load(output, &offset, instruction, &plan);
            break;
        case USIR_OP_GUEST_STORE:
            emit_machine_guest_store(output, &offset, program, instruction, &plan);
            break;
        case USIR_OP_STORE:
            emit_machine_store(output, &offset, program, instruction, &plan);
            break;
        case USIR_OP_DISPATCH:
            emit_machine_dispatch(output, &offset, instruction, &plan);
            result->chain_exit = offset - 4;
            break;
        case USIR_OP_DISPATCH_IF:
            emit_machine_dispatch_if(output, &offset, instruction, &plan,
                                     value_type(program, instruction->inputs[1]).bits);
            result->chain_exit = offset - 4;
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, (UsirOpcode)instruction->opcode,
                             "unsupported stateful USIR opcode");
        }
    }
    if (plan.has_undefined_exit)
        emit_machine_status_epilogue(
            output, &offset, &plan, USIR_STATUS_UNDEFINED_VALUE);
    if (plan.has_memory_fault_exit)
        emit_machine_status_epilogue(
            output, &offset, &plan, USIR_STATUS_MEMORY_FAULT);
    if (offset != result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                         USIR_OP_INVALID,
                         "internal stateful code size mismatch");
    result->status = SKR_AARCH64_EMIT_OK;
    result->error[0] = '\0';
    return result->status;
}

/* Chaining stubs. x17 is the machine and x30 the runner's return address
 * throughout; x10..x16 are free between blocks and w0 keeps the status. */
static void chain_word(uint8_t *code, size_t *offset, uint32_t word) {
    emit_word(code, offset, word);
}
static void chain_machine(uint8_t *code, size_t *offset, uint32_t base,
                          unsigned reg, unsigned at, unsigned scale) {
    emit_word(code, offset, memory_unsigned_word(base, reg, 17, at, scale));
}
static void chain_constant(uint8_t *code, size_t *offset, unsigned reg,
                           uint64_t value, unsigned bits) {
    const uint32_t wide = bits == 64 ? UINT32_C(0x80000000) : 0;
    chain_word(code, offset, wide | UINT32_C(0x52800000) |
                             (uint32_t)(value & 0xffffu) << 5 | reg); /* movz */
    for (unsigned half = 1; half < bits / 16; ++half) {
        const uint32_t part = (uint32_t)(value >> (16 * half)) & 0xffffu;
        if (part)
            chain_word(code, offset, wide | UINT32_C(0x72800000) | half << 21 |
                                     part << 5 | reg); /* movk */
    }
}
/* Point the branch at `from` (b.cond, cbz or cbnz) to `to`. */
static void chain_branch19(uint8_t *code, size_t from, size_t to) {
    uint32_t word;
    memcpy(&word, code + from, 4);
    word |= ((uint32_t)((to - from) / 4) & 0x7ffffu) << 5;
    memcpy(code + from, &word, 4);
}
static void chain_jump(uint8_t *code, size_t from, size_t to) {
    size_t at = from;
    chain_word(code, &at, UINT32_C(0x14000000) |
                          ((uint32_t)(((int64_t)to - (int64_t)from) / 4) & 0x3ffffffu));
}

size_t skr_aarch64_emit_chain(uint8_t *code, size_t code_size, size_t capacity,
                              const SkrAarch64EmitResult *result,
                              const SkrAarch64Chain *chain) {
    if (!code || !result || !chain || code_size < 8 || (code_size & 3) ||
        capacity < code_size || capacity - code_size < SKR_AARCH64_CHAIN_BYTES)
        return code_size;
    const size_t page_at = (size_t)(chain->pc & 0xfff);
    const int successor = chain->successor && result->cannot_fail && chain->length &&
                          chain->length <= 64 && chain->length <= 4096 - page_at;
    if (!result->chain_exit && !successor) return code_size;
    size_t offset = code_size, give_up[8], patches = 0, footer_adr[2], adrs = 0;

    if (result->chain_exit) {
        chain_jump(code, result->chain_exit, offset); /* instead of ret */
        chain_machine(code, &offset, UINT32_C(0xb9400000), 10,
                      AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 2);
        give_up[patches++] = offset;
        chain_word(code, &offset, UINT32_C(0x34000000) | 10); /* cbz w10 */
        chain_machine(code, &offset, UINT32_C(0xf9400000), 11,
                      AARCH64_MACHINE_NEXT_PC_OFFSET, 3);
        footer_adr[adrs++] = offset;
        chain_word(code, &offset, UINT32_C(0x10000000) | 12); /* adr x12,footer */
        chain_word(code, &offset, UINT32_C(0xf9400000) | 12u << 5 | 13); /* ldr x13,[x12] */
        chain_word(code, &offset, UINT32_C(0xeb00001f) | 13u << 16 | 11u << 5);
        const size_t first = offset;
        chain_word(code, &offset, UINT32_C(0x54000000)); /* b.eq try */
        chain_word(code, &offset, UINT32_C(0x91000000) | 32u << 10 | 12u << 5 | 12);
        chain_word(code, &offset, UINT32_C(0xf9400000) | 12u << 5 | 13);
        chain_word(code, &offset, UINT32_C(0xeb00001f) | 13u << 16 | 11u << 5);
        give_up[patches++] = offset;
        chain_word(code, &offset, UINT32_C(0x54000001)); /* b.ne */
        chain_branch19(code, first, offset);
        /* ldp x13,x14,[x12,#8] */
        chain_word(code, &offset, UINT32_C(0xa9400000) | 1u << 15 | 14u << 10 |
                                  12u << 5 | 13);
        give_up[patches++] = offset;
        chain_word(code, &offset, UINT32_C(0xb4000000) | 13); /* cbz x13: empty */
        chain_machine(code, &offset, UINT32_C(0xf9400000), 15,
                      AARCH64_MACHINE_CHAIN_HEAD_OFFSET, 3);
        chain_word(code, &offset, UINT32_C(0xf9400000) | 15u << 5 | 15);
        chain_word(code, &offset, UINT32_C(0xcb000000) | 14u << 16 | 15u << 5 | 15);
        chain_constant(code, &offset, 16, chain->ring_window, 64);
        chain_word(code, &offset, UINT32_C(0xeb00001f) | 16u << 16 | 15u << 5);
        give_up[patches++] = offset;
        chain_word(code, &offset, UINT32_C(0x54000008)); /* b.hi */
        chain_machine(code, &offset, UINT32_C(0xf9400000), 15,
                      AARCH64_MACHINE_CHAIN_DIRTY_OFFSET, 3);
        chain_word(code, &offset, UINT32_C(0xb9400000) | 15u << 5 | 15);
        give_up[patches++] = offset;
        chain_word(code, &offset, UINT32_C(0x35000000) | 15); /* cbnz w15 */
        chain_word(code, &offset, UINT32_C(0xd61f0000) | 13u << 5); /* br x13 */
        for (size_t i = 0; i < patches; ++i) chain_branch19(code, give_up[i], offset);
        chain_word(code, &offset, UINT32_C(0xd65f03c0)); /* ret */
    }

    size_t entry = 0;
    if (successor) {
        size_t refuse[12], refusals = 0;
        entry = offset;
        chain_machine(code, &offset, UINT32_C(0xf9400000), 10,
                      AARCH64_MACHINE_CHAIN_PAGE_OFFSET, 3);
        if (page_at)
            chain_word(code, &offset, UINT32_C(0x91000000) | (uint32_t)page_at << 10 |
                                      10u << 5 | 10);
        for (size_t at = 0; at < chain->length;) {
            const size_t left = chain->length - at;
            const unsigned width = left >= 8 ? 8 : left >= 4 ? 4 : left >= 2 ? 2 : 1;
            static const uint32_t load[9] = {0, 0x39400000, 0x79400000, 0,
                                             0xb9400000, 0, 0, 0, 0xf9400000};
            uint64_t value = 0;
            for (unsigned i = 0; i < width; ++i)
                value |= (uint64_t)chain->bytes[at + i] << (8 * i);
            /* at is a multiple of width: every wider piece came before. */
            chain_word(code, &offset, load[width] | (uint32_t)(at / width) << 10 |
                                      10u << 5 | 11);
            chain_constant(code, &offset, 12, value, width == 8 ? 64 : 32);
            chain_word(code, &offset, (width == 8 ? UINT32_C(0xeb00001f)
                                                  : UINT32_C(0x6b00001f)) |
                                      12u << 16 | 11u << 5);
            refuse[refusals++] = offset;
            chain_word(code, &offset, UINT32_C(0x54000001)); /* b.ne */
            at += width;
        }
        if (result->needs_defined) {
            chain_machine(code, &offset, UINT32_C(0xf9400000), 11,
                          AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3);
            chain_constant(code, &offset, 12, result->needs_defined, 64);
            chain_word(code, &offset, UINT32_C(0xea20001f) | 11u << 16 |
                                      12u << 5); /* bics xzr,x12,x11 */
            refuse[refusals++] = offset;
            chain_word(code, &offset, UINT32_C(0x54000001));
        }
        chain_machine(code, &offset, UINT32_C(0xb9400000), 11,
                      AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 2);
        chain_word(code, &offset, UINT32_C(0x51000000) | 1u << 10 | 11u << 5 | 11);
        chain_machine(code, &offset, UINT32_C(0xb9000000), 11,
                      AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 2);
        chain_machine(code, &offset, UINT32_C(0xf9400000), 11,
                      AARCH64_MACHINE_CHAIN_RETIRED_OFFSET, 3);
        chain_machine(code, &offset, UINT32_C(0xf9400000), 12,
                      AARCH64_MACHINE_CHAIN_LAST_OFFSET, 3);
        chain_word(code, &offset, UINT32_C(0x8b000000) | 12u << 16 | 11u << 5 | 11);
        chain_machine(code, &offset, UINT32_C(0xf9000000), 11,
                      AARCH64_MACHINE_CHAIN_RETIRED_OFFSET, 3);
        chain_constant(code, &offset, 12, chain->instructions, 64);
        chain_machine(code, &offset, UINT32_C(0xf9000000), 12,
                      AARCH64_MACHINE_CHAIN_LAST_OFFSET, 3);
        footer_adr[adrs++] = offset;
        chain_word(code, &offset, UINT32_C(0x10000000) | 12);
        chain_machine(code, &offset, UINT32_C(0xf9000000), 12,
                      AARCH64_MACHINE_CHAIN_FROM_OFFSET, 3);
        chain_jump(code, offset, 4); /* the prologue, past mov x17,x0 */
        offset += 4;
        for (size_t i = 0; i < refusals; ++i) chain_branch19(code, refuse[i], offset);
        chain_word(code, &offset, UINT32_C(0x52800000)); /* movz w0,#OK */
        chain_word(code, &offset, UINT32_C(0xd65f03c0));
    }

    while (offset & 7) chain_word(code, &offset, UINT32_C(0xd503201f)); /* nop */
    for (size_t i = 0; i < adrs; ++i) {
        const uint32_t distance = (uint32_t)(offset - footer_adr[i]);
        uint32_t word;
        memcpy(&word, code + footer_adr[i], 4);
        word |= (distance & 3u) << 29 | (distance >> 2) << 5;
        memcpy(code + footer_adr[i], &word, 4);
    }
    const SkrAarch64ChainFooter footer = {.pc = chain->pc,
        .entry_offset = (uint32_t)entry, .magic = SKR_AARCH64_CHAIN_MAGIC};
    memcpy(code + offset, &footer, sizeof footer);
    return offset + sizeof footer;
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
