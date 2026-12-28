/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/usir.h"

#include <limits.h>
#ifndef SKR_USIR_NO_HEAP
#include <stdlib.h>
#endif
#include <string.h>

/* The caller-owned profile deliberately has no allocator linkage. Owning
 * entry points retain their normal allocation-failure behavior. */
#ifdef SKR_USIR_NO_HEAP
#define USIR_ALLOC(bytes) ((void)(bytes), (void *)0)
#define USIR_RESIZE(memory, bytes) ((void)(memory), (void)(bytes), (void *)0)
#define USIR_RELEASE(memory) ((void)(memory))
#else
#define USIR_ALLOC(bytes) malloc(bytes)
#define USIR_RESIZE(memory, bytes) realloc((memory), (bytes))
#define USIR_RELEASE(memory) free(memory)
#endif

struct UsirPreparedProgram {
    UsirProgram program;
    uint64_t values[];
};

static UsirType make_type(unsigned kind, unsigned bits, unsigned lanes,
                          unsigned address_space) {
    UsirType type;
    type.bits = (uint16_t)bits;
    type.lanes = (uint16_t)lanes;
    type.kind = (uint8_t)kind;
    type.address_space = (uint8_t)address_space;
    return type;
}

UsirType usir_type_void(void) { return make_type(USIR_TYPE_VOID, 0, 0, 0); }
UsirType usir_type_integer(unsigned bits) {
    return make_type(USIR_TYPE_INTEGER, bits, 1, 0);
}
UsirType usir_type_float(unsigned bits) {
    return make_type(USIR_TYPE_FLOAT, bits, 1, 0);
}
UsirType usir_type_vector(UsirType element, unsigned lanes) {
    return make_type(USIR_TYPE_VECTOR, element.bits, lanes,
                     element.address_space);
}
UsirType usir_type_address(unsigned bits, unsigned address_space) {
    return make_type(USIR_TYPE_ADDRESS, bits, 1, address_space);
}
int usir_type_equal(UsirType left, UsirType right) {
    return left.bits == right.bits && left.lanes == right.lanes &&
           left.kind == right.kind &&
           left.address_space == right.address_space;
}

static inline size_t usir_diag_append(char *out, size_t capacity, size_t used,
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

static inline size_t usir_diag_append_size(char *out, size_t capacity,
                                          size_t used, size_t value) {
    char digits[sizeof(size_t) * CHAR_BIT + 1];
    size_t first = sizeof digits - 1;
    digits[first] = '\0';
    do {
        digits[--first] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    return usir_diag_append(out, capacity, used, digits + first,
                           sizeof digits - 1 - first);
}

static void set_error(UsirProgram *program, UsirStatus status,
                      const char *message) {
    if (!program) return;
    program->status = status;
    if (message) {
        (void)usir_diag_append(program->error, sizeof program->error, 0, message, SIZE_MAX);
    } else {
        program->error[0] = '\0';
    }
}

void usir_program_init(UsirProgram *program) {
    if (program) memset(program, 0, sizeof *program);
}

UsirStatus usir_program_init_borrowed(UsirProgram *program,
                                    UsirInstruction *instructions,
                                    size_t instruction_capacity,
                                    UsirType *value_types,
                                    size_t value_capacity) {
    if (!program || (instruction_capacity && !instructions) ||
        (value_capacity && !value_types))
        return USIR_STATUS_INVALID_PROGRAM;
    if (instruction_capacity > SIZE_MAX / sizeof *instructions ||
        value_capacity > SIZE_MAX / sizeof *value_types)
        return USIR_STATUS_OUT_OF_MEMORY;
    usir_program_init(program);
    program->instructions = instructions;
    program->instruction_capacity = instruction_capacity;
    program->value_types = value_types;
    program->value_capacity = value_capacity;
    program->caller_storage = 1;
    return USIR_STATUS_OK;
}

void usir_program_reset(UsirProgram *program) {
    if (!program) return;
    program->instruction_count = 0;
    program->value_count = 0;
    program->status = USIR_STATUS_OK;
    program->error[0] = '\0';
}

void usir_program_free(UsirProgram *program) {
    if (!program) return;
    if (!program->caller_storage) {
        USIR_RELEASE(program->instructions);
        USIR_RELEASE(program->value_types);
    }
    memset(program, 0, sizeof *program);
}

static int reserve_instructions(UsirProgram *program, size_t needed) {
    if (needed <= program->instruction_capacity) return 1;
    if (program->caller_storage) return 0;
    size_t capacity = program->instruction_capacity
                          ? program->instruction_capacity
                          : 32;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) return 0;
        capacity *= 2;
    }
    if (capacity > SIZE_MAX / sizeof *program->instructions) return 0;
    void *memory = USIR_RESIZE(program->instructions,
                           capacity * sizeof *program->instructions);
    if (!memory) return 0;
    program->instructions = memory;
    program->instruction_capacity = capacity;
    return 1;
}

static int reserve_values(UsirProgram *program, size_t needed) {
    if (needed <= program->value_capacity) return 1;
    if (program->caller_storage) return 0;
    size_t capacity = program->value_capacity ? program->value_capacity : 32;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) return 0;
        capacity *= 2;
    }
    if (capacity > SIZE_MAX / sizeof *program->value_types) return 0;
    void *memory = USIR_RESIZE(program->value_types,
                           capacity * sizeof *program->value_types);
    if (!memory) return 0;
    program->value_types = memory;
    program->value_capacity = capacity;
    return 1;
}

static int valid_emit_request(UsirProgram *program, UsirOpcode opcode,
                              unsigned input_count,
                              const UsirValue *inputs) {
    if (!program || opcode <= USIR_OP_INVALID || opcode >= USIR_OP_COUNT ||
        input_count > USIR_MAX_INPUTS || (input_count && !inputs)) {
        set_error(program, USIR_STATUS_INVALID_PROGRAM,
                  "invalid USIR emit request");
        return 0;
    }
    for (unsigned index = 0; index < input_count; ++index) {
        if (!inputs[index] || inputs[index] > program->value_count) {
            set_error(program, USIR_STATUS_INVALID_PROGRAM,
                      "USIR input does not name an existing value");
            return 0;
        }
    }
    return 1;
}

static UsirInstruction *append_instruction(UsirProgram *program,
                                            UsirOpcode opcode,
                                            UsirType type,
                                            const UsirValue *inputs,
                                            unsigned input_count,
                                            uint64_t immediate,
                                            uint32_t auxiliary,
                                            int has_result) {
    if (!valid_emit_request(program, opcode, input_count, inputs)) return NULL;
    if (program->instruction_count == SIZE_MAX ||
        (has_result && (program->value_count == SIZE_MAX ||
                        program->value_count >= UINT32_MAX))) {
        set_error(program, USIR_STATUS_OUT_OF_MEMORY,
                  "USIR program exceeds its representable size");
        return NULL;
    }
    size_t value_needed = program->value_count + (has_result ? 1u : 0u);
    if (!reserve_instructions(program, program->instruction_count + 1) ||
        !reserve_values(program, value_needed)) {
        set_error(program, USIR_STATUS_OUT_OF_MEMORY,
                  "unable to grow USIR program");
        return NULL;
    }
    UsirInstruction *instruction =
        &program->instructions[program->instruction_count++];
    memset(instruction, 0, sizeof *instruction);
    instruction->opcode = (uint16_t)opcode;
    instruction->type = type;
    instruction->input_count = (uint8_t)input_count;
    instruction->immediate = immediate;
    instruction->auxiliary = auxiliary;
    for (unsigned index = 0; index < input_count; ++index)
        instruction->inputs[index] = inputs[index];
    if (has_result) {
        instruction->result = (UsirValue)++program->value_count;
        program->value_types[instruction->result - 1] = type;
    }
    set_error(program, USIR_STATUS_OK, NULL);
    return instruction;
}

UsirValue usir_emit_value(UsirProgram *program, UsirOpcode opcode,
                          UsirType type, const UsirValue *inputs,
                          unsigned input_count, uint64_t immediate,
                          uint32_t auxiliary) {
    if (type.kind == USIR_TYPE_VOID) {
        set_error(program, USIR_STATUS_INVALID_PROGRAM,
                  "a value instruction cannot have void type");
        return 0;
    }
    UsirInstruction *instruction =
        append_instruction(program, opcode, type, inputs, input_count,
                           immediate, auxiliary, 1);
    return instruction ? instruction->result : 0;
}

UsirStatus usir_emit_effect(UsirProgram *program, UsirOpcode opcode,
                            const UsirValue *inputs, unsigned input_count,
                            uint64_t immediate, uint32_t auxiliary) {
    return append_instruction(program, opcode, usir_type_void(), inputs,
                              input_count, immediate, auxiliary, 0)
               ? USIR_STATUS_OK
               : program ? program->status : USIR_STATUS_INVALID_PROGRAM;
}

static void validation_error(char *error, size_t capacity, size_t index,
                             const char *message) {
    if (!error || !capacity) return;
    size_t used = usir_diag_append(error, capacity, 0, "instruction ", 12);
    used = usir_diag_append_size(error, capacity, used, index);
    used = usir_diag_append(error, capacity, used, ": ", 2);
    (void)usir_diag_append(error, capacity, used, message, SIZE_MAX);
}

static int integer_type(UsirType type) {
    return type.kind == USIR_TYPE_INTEGER && type.lanes == 1 && type.bits > 0 &&
           type.bits <= 64;
}

static int address_type(UsirType type) {
    return type.lanes == 1 && type.bits > 0 && type.bits <= 64 &&
           (type.kind == USIR_TYPE_INTEGER || type.kind == USIR_TYPE_ADDRESS);
}

static int flat_address_type(UsirType type) {
    return address_type(type) && type.address_space == 0;
}

static int byte_integer_type(UsirType type) {
    return integer_type(type) && type.bits % 8 == 0;
}

static int extension_integer_type(UsirType type) {
    return integer_type(type) &&
           (type.bits == 8 || type.bits == 16 ||
            type.bits == 32 || type.bits == 64);
}

static UsirType input_type(const UsirProgram *program,
                           const UsirInstruction *instruction,
                           unsigned input) {
    if (input >= instruction->input_count || !instruction->inputs[input] ||
        instruction->inputs[input] > program->value_count)
        return usir_type_void();
    return program->value_types[instruction->inputs[input] - 1];
}

static int binary_same_integer(const UsirProgram *program,
                               const UsirInstruction *instruction) {
    return instruction->input_count == 2 && integer_type(instruction->type) &&
           usir_type_equal(input_type(program, instruction, 0),
                           instruction->type) &&
           usir_type_equal(input_type(program, instruction, 1),
                           instruction->type);
}

static int is_terminator(UsirOpcode opcode) {
    return opcode == USIR_OP_DISPATCH || opcode == USIR_OP_DISPATCH_IF ||
           opcode == USIR_OP_RETURN || opcode == USIR_OP_RAISE;
}

static int opcode_produces_value(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_CONSTANT:
    case USIR_OP_GET_REGISTER:
    case USIR_OP_GET_REGISTER_SLICE:
    case USIR_OP_GET_FLAG:
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_UMULH:
    case USIR_OP_SMULH:
    case USIR_OP_UDIV:
    case USIR_OP_SDIV:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_SHL:
    case USIR_OP_LSHR:
    case USIR_OP_ASHR:
    case USIR_OP_ICMP_EQ:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_ICMP_SLT:
    case USIR_OP_SELECT:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
    case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
    case USIR_OP_PARITY8:
    case USIR_OP_CTZ:
    case USIR_OP_CLZ:
    case USIR_OP_EXTRACT_BIT:
    case USIR_OP_LOAD:
    case USIR_OP_GUEST_LOAD:
    case USIR_OP_SEGMENT_BASE:
    case USIR_OP_XMM_GET:
    case USIR_OP_XMM_FLOAT_VALUE:
    case USIR_OP_ATOMIC_RMW:
    case USIR_OP_FADD:
    case USIR_OP_FSUB:
    case USIR_OP_FMUL:
    case USIR_OP_FDIV:
    case USIR_OP_VECTOR_SPLAT:
    case USIR_OP_VECTOR_EXTRACT:
    case USIR_OP_VECTOR_INSERT:
    case USIR_OP_VECTOR_SHUFFLE:
    case USIR_OP_GPU_THREAD_ID:
    case USIR_OP_GPU_RESOURCE_LOAD:
    case USIR_OP_GPU_TEXTURE_SAMPLE:
        return 1;
    case USIR_OP_SET_REGISTER:
    case USIR_OP_SET_REGISTER_SLICE:
    case USIR_OP_SET_FLAG:
    case USIR_OP_UNDEFINE_FLAG:
    case USIR_OP_SET_FLAG_IF:
    case USIR_OP_UNDEFINE_FLAG_IF:
    case USIR_OP_STORE:
    case USIR_OP_GUEST_STORE:
    case USIR_OP_XMM_LOAD:
    case USIR_OP_XMM_STORE:
    case USIR_OP_XMM_OP:
    case USIR_OP_XMM_SET:
    case USIR_OP_XMM_FLOAT:
    case USIR_OP_SIDE_EXIT_IF:
    case USIR_OP_FENCE:
    case USIR_OP_DISPATCH:
    case USIR_OP_DISPATCH_IF:
    case USIR_OP_RETURN:
    case USIR_OP_RAISE:
    case USIR_OP_GPU_BARRIER:
    case USIR_OP_GPU_RESOURCE_STORE:
        return 0;
    default:
        return -1;
    }
}

UsirStatus usir_validate(const UsirProgram *program, char *error,
                         size_t error_capacity) {
    if (error && error_capacity) error[0] = '\0';
    if (!program || !program->instruction_count) {
        validation_error(error, error_capacity, 0, "program is empty");
        return USIR_STATUS_INVALID_PROGRAM;
    }
    if (!program->instructions ||
        (program->value_count && !program->value_types) ||
        program->instruction_count > program->instruction_capacity ||
        program->value_count > program->value_capacity ||
        program->value_count >= SIZE_MAX ||
        program->value_count > UINT32_MAX) {
        validation_error(error, error_capacity, 0,
                         "program storage tables are missing or inconsistent");
        return USIR_STATUS_INVALID_PROGRAM;
    }
    size_t seen_values = 0;
    int terminated = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        if (terminated) {
            validation_error(error, error_capacity, index,
                             "instruction follows a terminator");
            return USIR_STATUS_INVALID_PROGRAM;
        }
        if (opcode <= USIR_OP_INVALID || opcode >= USIR_OP_COUNT ||
            instruction->input_count > USIR_MAX_INPUTS) {
            validation_error(error, error_capacity, index,
                             "invalid opcode or input count");
            return USIR_STATUS_INVALID_PROGRAM;
        }
        int produces_value = opcode_produces_value(opcode);
        if (produces_value < 0 ||
            !!instruction->result != produces_value) {
            validation_error(error, error_capacity, index,
                             "opcode has the wrong result/effect form");
            return USIR_STATUS_INVALID_PROGRAM;
        }
        for (unsigned input = 0; input < instruction->input_count; ++input) {
            if (!instruction->inputs[input] ||
                instruction->inputs[input] > seen_values) {
                validation_error(error, error_capacity, index,
                                 "input is not a dominating SSA value");
                return USIR_STATUS_INVALID_PROGRAM;
            }
        }
        if (instruction->result) {
            ++seen_values;
            if (instruction->result != seen_values ||
                instruction->type.kind == USIR_TYPE_VOID ||
                seen_values > program->value_count ||
                !usir_type_equal(program->value_types[seen_values - 1],
                                 instruction->type)) {
                validation_error(error, error_capacity, index,
                                 "invalid result id or result type");
                return USIR_STATUS_INVALID_PROGRAM;
            }
        } else if (instruction->type.kind != USIR_TYPE_VOID) {
            validation_error(error, error_capacity, index,
                             "effect instruction must have void type");
            return USIR_STATUS_INVALID_PROGRAM;
        }

        int valid = 1;
        switch (opcode) {
        case USIR_OP_CONSTANT:
            valid = instruction->input_count == 0 &&
                    (integer_type(instruction->type) ||
                     address_type(instruction->type));
            break;
        case USIR_OP_GET_REGISTER:
            valid = instruction->input_count == 0 &&
                    integer_type(instruction->type) &&
                    instruction->auxiliary < 32;
            break;
        case USIR_OP_SET_REGISTER:
            valid = !instruction->result && instruction->input_count == 1 &&
                    integer_type(input_type(program, instruction, 0)) &&
                    instruction->auxiliary < 32;
            break;
        case USIR_OP_GET_REGISTER_SLICE:
        case USIR_OP_SET_REGISTER_SLICE: {
            const int write = opcode == USIR_OP_SET_REGISTER_SLICE;
            UsirType slice = write ? input_type(program, instruction, 0) : instruction->type;
            valid = instruction->input_count == write && integer_type(slice) &&
                    (slice.bits == 8 || slice.bits == 16) &&
                    instruction->immediate <= 64u - slice.bits && instruction->auxiliary < 32;
            break;
        }
        case USIR_OP_GET_FLAG:
            valid = instruction->input_count == 0 &&
                    usir_type_equal(instruction->type, usir_type_integer(1)) &&
                    instruction->auxiliary < USIR_FLAG_COUNT;
            break;
        case USIR_OP_SET_FLAG:
            valid = !instruction->result && instruction->input_count == 1 &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(1)) &&
                    instruction->auxiliary < USIR_FLAG_COUNT;
            break;
        case USIR_OP_UNDEFINE_FLAG:
            valid = !instruction->result && instruction->input_count == 0 &&
                    instruction->auxiliary < USIR_FLAG_COUNT;
            break;
        case USIR_OP_SET_FLAG_IF:
        case USIR_OP_UNDEFINE_FLAG_IF: {
            const int write = opcode == USIR_OP_SET_FLAG_IF;
            const UsirType i1 = usir_type_integer(1);
            valid = instruction->input_count == 1 + write &&
                    usir_type_equal(input_type(program, instruction, 0), i1) &&
                    (!write || usir_type_equal(input_type(program, instruction, 1), i1)) &&
                    instruction->auxiliary < USIR_FLAG_COUNT;
            break;
        }
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_UMULH:
        case USIR_OP_SMULH:
        case USIR_OP_UDIV:
        case USIR_OP_SDIV:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            valid = binary_same_integer(program, instruction);
            break;
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND: {
            UsirType source = input_type(program, instruction, 0);
            valid = instruction->input_count == 1 && !instruction->immediate &&
                    !instruction->auxiliary && extension_integer_type(source) &&
                    extension_integer_type(instruction->type) &&
                    source.bits < instruction->type.bits;
            break;
        }
        case USIR_OP_ICMP_EQ:
        case USIR_OP_ICMP_ULT:
        case USIR_OP_ICMP_SLT: {
            UsirType left = input_type(program, instruction, 0);
            valid = instruction->input_count == 2 && integer_type(left) &&
                    usir_type_equal(left,
                                    input_type(program, instruction, 1)) &&
                    usir_type_equal(instruction->type,
                                    usir_type_integer(1));
            break;
        }
        case USIR_OP_SELECT:
            valid = instruction->input_count == 3 &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(1)) &&
                    usir_type_equal(input_type(program, instruction, 1),
                                    instruction->type) &&
                    usir_type_equal(input_type(program, instruction, 2),
                                    instruction->type);
            break;
        case USIR_OP_CARRY_ADD:
        case USIR_OP_OVERFLOW_ADD:
        case USIR_OP_OVERFLOW_SUB:
        case USIR_OP_AUX_CARRY: {
            UsirType value = input_type(program, instruction, 0);
            valid = instruction->input_count == 3 && integer_type(value) &&
                    usir_type_equal(value,
                                    input_type(program, instruction, 1)) &&
                    usir_type_equal(value,
                                    input_type(program, instruction, 2)) &&
                    usir_type_equal(instruction->type,
                                    usir_type_integer(1));
            break;
        }
        case USIR_OP_PARITY8:
            valid = instruction->input_count == 1 &&
                    integer_type(input_type(program, instruction, 0)) &&
                    usir_type_equal(instruction->type,
                                    usir_type_integer(1));
            break;
        case USIR_OP_CTZ:
        case USIR_OP_CLZ:
            valid = instruction->input_count == 1 &&
                    usir_type_equal(input_type(program, instruction, 0), usir_type_integer(64)) &&
                    usir_type_equal(instruction->type, usir_type_integer(64));
            break;
        case USIR_OP_EXTRACT_BIT: {
            UsirType value = input_type(program, instruction, 0);
            valid = instruction->input_count == 1 && integer_type(value) &&
                    instruction->immediate < value.bits &&
                    usir_type_equal(instruction->type,
                                    usir_type_integer(1));
            break;
        }
        case USIR_OP_LOAD:
            valid = instruction->input_count == 1 &&
                    byte_integer_type(instruction->type) &&
                    flat_address_type(input_type(program, instruction, 0));
            break;
        case USIR_OP_SEGMENT_BASE:
            valid = !instruction->input_count && instruction->auxiliary < 2 &&
                    usir_type_equal(instruction->type, usir_type_integer(64));
            break;
        case USIR_OP_GUEST_LOAD:
            valid = instruction->input_count == 1 && (instruction->auxiliary & 0xffffu) &&
                    !(instruction->auxiliary &
                      ~(instruction->auxiliary & USIR_GUEST_LOAD_WRITE
                            ? UINT32_C(0x7fffffff)
                            : USIR_GUEST_LOAD_CANONICAL | 0xffffu)) &&
                    (!(instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL) ||
                     usir_type_equal(instruction->type, usir_type_integer(64))) &&
                    byte_integer_type(instruction->type) &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(64));
            break;
        case USIR_OP_XMM_LOAD:
        case USIR_OP_XMM_STORE:
            valid = !instruction->result && instruction->input_count == 1 &&
                    (instruction->auxiliary & 0xffffu) &&
                    ((instruction->reserved >> 4) & 3u) < 3u &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(64));
            break;
        case USIR_OP_XMM_OP:
        {
            const unsigned from = (instruction->auxiliary >> 8) & 0xffu;
            const unsigned kind = (instruction->auxiliary >> 16) & 0xffu;
            const unsigned immediate = instruction->auxiliary >> 24;
            valid = !instruction->result && !instruction->input_count &&
                    (instruction->auxiliary & 0xffu) < 16u && kind < USIR_XMM_KINDS &&
                    (kind == USIR_XMM_SHIFT ? usir_xmm_shift_supported(immediate)
                                            : from <= USIR_XMM_SCRATCH) &&
                    (kind != USIR_XMM_INTEGER || usir_xmm_integer_supported(immediate));
            break;
        }
        case USIR_OP_XMM_FLOAT:
        case USIR_OP_XMM_FLOAT_VALUE: {
            const unsigned kind = instruction->auxiliary >> 24;
            const unsigned flags = instruction->reserved;
            const int value = kind == USIR_FLOAT_COMPARE || kind == USIR_FLOAT_TO_INT ||
                              kind == USIR_FLOAT_TRUNCATE;
            valid = kind < USIR_FLOAT_KINDS && (instruction->auxiliary & 0xffffu) &&
                    instruction->input_count == ((flags & USIR_FLOAT_VALUE) ? 1u : 0u) &&
                    (!(flags & USIR_FLOAT_PACKED) ||
                     (kind <= USIR_FLOAT_MAX && !(flags & USIR_FLOAT_VALUE))) &&
                    value == (opcode == USIR_OP_XMM_FLOAT_VALUE) &&
                    (!value || usir_type_equal(instruction->type, usir_type_integer(32)) ||
                     usir_type_equal(instruction->type, usir_type_integer(64))) &&
                    (!(flags & USIR_FLOAT_VALUE) ||
                     usir_type_equal(input_type(program, instruction, 0), usir_type_integer(32)) ||
                     usir_type_equal(input_type(program, instruction, 0), usir_type_integer(64)));
            break;
        }
        case USIR_OP_XMM_GET: {
            const uint32_t lane = instruction->auxiliary >> 8;
            valid = !instruction->input_count && !(instruction->auxiliary & 0xf0u) &&
                    (!lane || lane == 1 || lane == 4 || lane == 8) &&
                    (usir_type_equal(instruction->type, usir_type_integer(32)) ||
                     (!lane && usir_type_equal(instruction->type, usir_type_integer(64))));
            break;
        }
        case USIR_OP_XMM_SET:
            valid = !instruction->result && instruction->input_count == 1 &&
                    instruction->auxiliary < 16u &&
                    (usir_type_equal(input_type(program, instruction, 0),
                                     usir_type_integer(32)) ||
                     usir_type_equal(input_type(program, instruction, 0),
                                     usir_type_integer(64)));
            break;
        case USIR_OP_GUEST_STORE:
            valid = !instruction->result && instruction->input_count == 2 &&
                    (instruction->auxiliary & 0xffffu) &&
                    !(instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL) &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(64)) &&
                    byte_integer_type(input_type(program, instruction, 1));
            break;
        case USIR_OP_STORE:
            valid = !instruction->result && instruction->input_count == 2 &&
                    flat_address_type(input_type(program, instruction, 0)) &&
                    byte_integer_type(input_type(program, instruction, 1));
            break;
        case USIR_OP_SIDE_EXIT_IF:
            valid = !instruction->result && instruction->input_count == 1 &&
                    (instruction->auxiliary & 0xffffu) &&
                    !(instruction->auxiliary & ~(0xffffu | USIR_SIDE_EXIT_REPEATS)) &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(1));
            break;
        case USIR_OP_DISPATCH:
            valid = !instruction->result && instruction->input_count == 1 &&
                    integer_type(input_type(program, instruction, 0));
            break;
        case USIR_OP_DISPATCH_IF:
            valid = !instruction->result && instruction->input_count == 3 &&
                    usir_type_equal(input_type(program, instruction, 0),
                                    usir_type_integer(1)) &&
                    integer_type(input_type(program, instruction, 1)) &&
                    usir_type_equal(input_type(program, instruction, 1),
                                    input_type(program, instruction, 2));
            break;
        case USIR_OP_RETURN:
            valid = !instruction->result && instruction->input_count <= 1;
            break;
        case USIR_OP_RAISE:
            valid = !instruction->result && instruction->input_count == 0;
            break;
        default:
            valid = 1;
            break;
        }
        if (!valid) {
            validation_error(error, error_capacity, index,
                             "opcode operands or result type are invalid");
            return USIR_STATUS_INVALID_PROGRAM;
        }
        if (is_terminator(opcode)) terminated = 1;
    }
    if (seen_values != program->value_count) {
        validation_error(error, error_capacity, program->instruction_count,
                         "program value table is inconsistent");
        return USIR_STATUS_INVALID_PROGRAM;
    }
    if (!terminated) {
        validation_error(error, error_capacity, program->instruction_count,
                         "program has no terminator");
        return USIR_STATUS_NO_TERMINATOR;
    }
    return USIR_STATUS_OK;
}

static uint64_t width_mask(unsigned bits) {
    return bits >= 64 ? UINT64_MAX
                      : bits ? (UINT64_C(1) << bits) - 1 : 0;
}

static uint64_t truncate_value(uint64_t value, UsirType type) {
    if ((type.kind == USIR_TYPE_INTEGER || type.kind == USIR_TYPE_ADDRESS) &&
        type.bits && type.bits <= 64)
        return value & width_mask(type.bits);
    return value;
}

static uint64_t signed_less(uint64_t left, uint64_t right, unsigned bits) {
    uint64_t mask = width_mask(bits);
    uint64_t sign = UINT64_C(1) << (bits - 1);
    return (uint64_t)(((left & mask) ^ sign) < ((right & mask) ^ sign));
}

static uint64_t arithmetic_shift_right(uint64_t value, uint64_t shift,
                                       unsigned bits) {
    uint64_t mask = width_mask(bits);
    uint64_t sign = UINT64_C(1) << (bits - 1);
    value &= mask;
    if (!shift) return value;
    uint64_t result = value >> shift;
    if (value & sign) result |= mask ^ (mask >> shift);
    return result;
}

static unsigned even_parity8(uint64_t value) {
    unsigned parity = 1;
    for (unsigned bit = 0; bit < 8; ++bit)
        parity ^= (unsigned)(value >> bit) & 1u;
    return parity;
}

int usir_opcode_is_executable(UsirOpcode opcode) {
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
    case USIR_OP_UMULH:
    case USIR_OP_SMULH:
    case USIR_OP_UDIV:
    case USIR_OP_SDIV:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_SHL:
    case USIR_OP_LSHR:
    case USIR_OP_ASHR:
    case USIR_OP_ICMP_EQ:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_ICMP_SLT:
    case USIR_OP_SELECT:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
    case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
    case USIR_OP_PARITY8:
    case USIR_OP_CTZ:
    case USIR_OP_CLZ:
    case USIR_OP_EXTRACT_BIT:
    case USIR_OP_LOAD:
    case USIR_OP_GUEST_LOAD:
    case USIR_OP_SEGMENT_BASE:
    case USIR_OP_STORE:
    case USIR_OP_GUEST_STORE:
    case USIR_OP_SIDE_EXIT_IF:
    case USIR_OP_DISPATCH:
    case USIR_OP_DISPATCH_IF:
    case USIR_OP_RETURN:
    case USIR_OP_RAISE:
        return 1;
    default:
        return 0;
    }
}

static uint8_t *memory_at(const UsirMachine *machine, uint64_t address,
                          unsigned bytes) {
    if (!machine->memory || !bytes || address < machine->memory_base ||
        (uint64_t)(bytes - 1) > UINT64_MAX - address)
        return NULL;
    uint64_t offset = address - machine->memory_base;
    if (offset > machine->memory_size ||
        bytes > machine->memory_size - (size_t)offset)
        return NULL;
    return machine->memory + (size_t)offset;
}

static UsirStatus validate_executable(const UsirProgram *program) {
    for (size_t index = 0; index < program->instruction_count; ++index) {
        UsirOpcode opcode =
            (UsirOpcode)program->instructions[index].opcode;
        if (!usir_opcode_is_executable(opcode))
            return USIR_STATUS_UNSUPPORTED;
    }
    return USIR_STATUS_OK;
}

static UsirStatus execute_scalar(const UsirProgram *program, UsirMachine *machine,
                                  uint64_t *return_value, uint64_t *values) {
    machine->exited = 0;
    machine->exception = 0;
    UsirStatus status = USIR_STATUS_OK;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        uint64_t input[USIR_MAX_INPUTS] = {0, 0, 0, 0};
        for (unsigned item = 0; item < instruction->input_count; ++item)
            input[item] = values[instruction->inputs[item]];
        uint64_t result = 0;
        UsirType type = instruction->type;
        unsigned bits = type.bits;
        uint64_t mask = bits && bits <= 64 ? width_mask(bits) : UINT64_MAX;
        switch (opcode) {
        case USIR_OP_CONSTANT:
            result = instruction->immediate;
            break;
        case USIR_OP_GET_REGISTER:
            result = machine->registers[instruction->auxiliary];
            break;
        case USIR_OP_GET_REGISTER_SLICE:
            result = machine->registers[instruction->auxiliary] >> instruction->immediate;
            break;
        case USIR_OP_SEGMENT_BASE:
            result = machine->segment_base[instruction->auxiliary];
            break;
        case USIR_OP_SET_REGISTER: {
            UsirType value_type =
                program->value_types[instruction->inputs[0] - 1];
            machine->registers[instruction->auxiliary] =
                truncate_value(input[0], value_type);
            break;
        }
        case USIR_OP_SET_REGISTER_SLICE: {
            const UsirType slice = program->value_types[instruction->inputs[0] - 1];
            const uint64_t field = width_mask(slice.bits) << instruction->immediate;
            uint64_t *reg = &machine->registers[instruction->auxiliary];
            *reg = (*reg & ~field) | ((input[0] << instruction->immediate) & field);
            break;
        }
        case USIR_OP_GET_FLAG: {
            uint64_t bit = UINT64_C(1) << instruction->auxiliary;
            if (!(machine->defined_flags & bit)) {
                status = USIR_STATUS_UNDEFINED_VALUE;
                goto done;
            }
            result = !!(machine->flags & bit);
            break;
        }
        case USIR_OP_SET_FLAG:
        case USIR_OP_SET_FLAG_IF: {
            const int conditional = opcode == USIR_OP_SET_FLAG_IF;
            if (conditional && !input[0]) break;
            uint64_t bit = UINT64_C(1) << instruction->auxiliary;
            if (input[conditional] & 1) machine->flags |= bit;
            else machine->flags &= ~bit;
            machine->defined_flags |= bit;
            break;
        }
        case USIR_OP_UNDEFINE_FLAG:
        case USIR_OP_UNDEFINE_FLAG_IF:
            if (opcode == USIR_OP_UNDEFINE_FLAG || input[0])
                machine->defined_flags &= ~(UINT64_C(1) << instruction->auxiliary);
            break;
        case USIR_OP_IADD:
            result = (input[0] + input[1]) & mask;
            break;
        case USIR_OP_ISUB:
            result = (input[0] - input[1]) & mask;
            break;
        case USIR_OP_IMUL:
            result = (input[0] * input[1]) & mask;
            break;
        case USIR_OP_UMULH:
            result = __extension__ (uint64_t)(((unsigned __int128)input[0] * input[1]) >> 64);
            break;
        case USIR_OP_SMULH:
            result = __extension__ (uint64_t)((__int128)(int64_t)input[0] * (int64_t)input[1] >> 64);
            break;
        case USIR_OP_UDIV:
            result = input[1] ? input[0] / input[1] : 0;
            break;
        case USIR_OP_SDIV:
            result = !input[1] ? 0
                     : (int64_t)input[1] == -1 ? 0 - input[0]
                     : (uint64_t)((int64_t)input[0] / (int64_t)input[1]);
            break;
        case USIR_OP_IAND:
            result = input[0] & input[1];
            break;
        case USIR_OP_IOR:
            result = input[0] | input[1];
            break;
        case USIR_OP_IXOR:
            result = input[0] ^ input[1];
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            if (input[1] >= bits) {
                status = USIR_STATUS_UNDEFINED_VALUE;
                goto done;
            }
            if (opcode == USIR_OP_SHL) result = (input[0] << input[1]) & mask;
            else if (opcode == USIR_OP_LSHR) result = input[0] >> input[1];
            else result = arithmetic_shift_right(input[0], input[1], bits);
            break;
        case USIR_OP_ICMP_EQ:
            result = input[0] == input[1];
            break;
        case USIR_OP_ICMP_ULT:
            result = input[0] < input[1];
            break;
        case USIR_OP_ICMP_SLT: {
            UsirType operand =
                program->value_types[instruction->inputs[0] - 1];
            result = signed_less(input[0], input[1], operand.bits);
            break;
        }
        case USIR_OP_SELECT:
            result = input[0] ? input[1] : input[2];
            break;
        case USIR_OP_ZERO_EXTEND:
            result = input[0]; /* SSA operand values are already width-normalized. */
            break;
        case USIR_OP_SIGN_EXTEND: {
            unsigned bits = input_type(program, instruction, 0).bits;
            uint64_t sign = UINT64_C(1) << (bits - 1);
            result = (input[0] ^ sign) - sign;
            break;
        }
        case USIR_OP_CARRY_ADD: {
            UsirType operand =
                program->value_types[instruction->inputs[0] - 1];
            uint64_t operand_mask = width_mask(operand.bits);
            result = input[0] > operand_mask - input[1];
            break;
        }
        case USIR_OP_OVERFLOW_ADD: {
            UsirType operand =
                program->value_types[instruction->inputs[0] - 1];
            result = ((~(input[0] ^ input[1]) & (input[0] ^ input[2])) >>
                      (operand.bits - 1)) &
                     1;
            break;
        }
        case USIR_OP_OVERFLOW_SUB: {
            UsirType operand =
                program->value_types[instruction->inputs[0] - 1];
            result = (((input[0] ^ input[1]) & (input[0] ^ input[2])) >>
                      (operand.bits - 1)) &
                     1;
            break;
        }
        case USIR_OP_AUX_CARRY:
            result = ((input[0] ^ input[1] ^ input[2]) >> 4) & 1;
            break;
        case USIR_OP_PARITY8:
            result = even_parity8(input[0]);
            break;
        case USIR_OP_CTZ:
            result = input[0] ? (uint64_t)__builtin_ctzll(input[0]) : 64;
            break;
        case USIR_OP_CLZ:
            result = input[0] ? (uint64_t)__builtin_clzll(input[0]) : 64;
            break;
        case USIR_OP_EXTRACT_BIT:
            result = (input[0] >> instruction->immediate) & 1;
            break;
        case USIR_OP_LOAD: {
            unsigned bytes = bits / 8;
            const uint8_t *src = memory_at(machine, input[0], bytes);
            if (!src) {
                status = USIR_STATUS_MEMORY_FAULT;
                goto done;
            }
            for (unsigned byte = 0; byte < bytes; ++byte)
                result |= (uint64_t)src[byte] << (byte * 8);
            break;
        }
        case USIR_OP_GUEST_LOAD: {
            const unsigned bytes = bits / 8;
            const uint64_t address = input[0];
            const int writing = (instruction->auxiliary & USIR_GUEST_LOAD_WRITE) != 0;
            const uint64_t *table = writing ? machine->store_table : machine->load_table;
            const size_t slot = (size_t)(address >> 12) & 255;
            const int near_code = writing && address - (instruction->immediate -
                ((instruction->auxiliary >> 16) & 0x3fffu) - 7) < USIR_GUEST_STORE_GUARD;
            int hit = !near_code && table && (address & 0xfff) <= 0x1000u - bytes &&
                      table[2 * slot] == ((address & ~UINT64_C(0xfff)) | 1u);
            uint64_t host = hit ? address + table[2 * slot + 1] : 0;
            if (!hit && !near_code && machine->miss_handler)
                host = machine->miss_handler(machine->miss_context, address,
                                             bytes | (writing ? 256u : 0u));
            hit = host != 0;
            if (hit) {
                const uint8_t *src = (const uint8_t *)(uintptr_t)host;
                for (unsigned byte = 0; byte < bytes; ++byte)
                    result |= (uint64_t)src[byte] << (byte * 8);
                if (instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL)
                    hit = (result >> 47) == 0 || (result >> 47) == 0x1ffff;
            }
            if (!hit) {
                machine->next_pc = instruction->immediate;
                machine->side_exit_retired = instruction->auxiliary & 0xffffu;
                machine->exited = 1;
                goto done;
            }
            break;
        }
        case USIR_OP_GUEST_STORE: {
            const unsigned bytes =
                program->value_types[instruction->inputs[1] - 1].bits / 8;
            const uint64_t address = input[0];
            const uint64_t *table = machine->store_table;
            const size_t slot = (size_t)(address >> 12) & 255;
            const uint64_t guarded =
                instruction->immediate - ((instruction->auxiliary >> 16) & 0x3fffu) - 7;
            const int near_code = address - guarded < USIR_GUEST_STORE_GUARD;
            uint64_t host = 0;
            if (!near_code && table && (address & 0xfff) <= 0x1000u - bytes &&
                table[2 * slot] == ((address & ~UINT64_C(0xfff)) | 1u))
                host = address + table[2 * slot + 1];
            if (!host && !near_code && machine->miss_handler)
                host = machine->miss_handler(machine->miss_context, address, bytes | 256u);
            if (!host) {
                machine->next_pc = instruction->immediate;
                machine->side_exit_retired = instruction->auxiliary & 0xffffu;
                machine->exited = 1;
                goto done;
            }
            uint8_t *dst = (uint8_t *)(uintptr_t)host;
            for (unsigned byte = 0; byte < bytes; ++byte)
                dst[byte] = (uint8_t)(input[1] >> (byte * 8));
            break;
        }
        case USIR_OP_STORE: {
            UsirType value_type =
                program->value_types[instruction->inputs[1] - 1];
            unsigned bytes = value_type.bits / 8;
            uint8_t *dst = memory_at(machine, input[0], bytes);
            if (!dst) {
                status = USIR_STATUS_MEMORY_FAULT;
                goto done;
            }
            for (unsigned byte = 0; byte < bytes; ++byte)
                dst[byte] = (uint8_t)(input[1] >> (byte * 8));
            break;
        }
        case USIR_OP_SIDE_EXIT_IF:
            if (input[0]) {
                machine->next_pc = instruction->immediate;
                machine->side_exit_retired = instruction->auxiliary & 0xffffu;
                machine->exited = 1;
                goto done;
            }
            break;
        case USIR_OP_DISPATCH:
            machine->next_pc = input[0];
            machine->exited = 1;
            goto done;
        case USIR_OP_DISPATCH_IF:
            machine->next_pc = input[0] ? input[1] : input[2];
            machine->exited = 1;
            goto done;
        case USIR_OP_RETURN:
            if (return_value)
                *return_value = instruction->input_count ? input[0] : 0;
            machine->exited = 1;
            goto done;
        case USIR_OP_RAISE:
            machine->exception = instruction->auxiliary;
            machine->exited = 1;
            goto done;
        default:
            status = USIR_STATUS_UNSUPPORTED;
            goto done;
        }
        if (instruction->result)
            values[instruction->result] = truncate_value(result, type);
    }
done:
    return status;
}

static UsirStatus validate_scalar_execution(const UsirProgram *program,
                                            const UsirMachine *machine) {
    UsirStatus status = usir_validate(program, NULL, 0);
    if (status != USIR_STATUS_OK) return status;
    if (!machine) return USIR_STATUS_INVALID_PROGRAM;
    return validate_executable(program);
}

UsirStatus usir_execute_with_scratch(const UsirProgram *program, UsirMachine *machine,
                                     uint64_t *return_value, uint64_t *scratch,
                                     size_t scratch_count) {
    UsirStatus status = validate_scalar_execution(program, machine);
    if (status != USIR_STATUS_OK) return status;
    if (!scratch) return USIR_STATUS_INVALID_PROGRAM;
    if (program->value_count >= scratch_count)
        return USIR_STATUS_OUT_OF_MEMORY;
    return execute_scalar(program, machine, return_value, scratch);
}

UsirStatus usir_execute(const UsirProgram *program, UsirMachine *machine,
                        uint64_t *return_value) {
    UsirStatus status = validate_scalar_execution(program, machine);
    if (status != USIR_STATUS_OK) return status;

    const size_t count = program->value_count + 1;
    if (count > SIZE_MAX / sizeof(uint64_t)) return USIR_STATUS_OUT_OF_MEMORY;
    uint64_t *values = USIR_ALLOC(count * sizeof *values);
    if (!values) return USIR_STATUS_OUT_OF_MEMORY;
    status = execute_scalar(program, machine, return_value, values);
    USIR_RELEASE(values);
    return status;
}

UsirStatus usir_prepare_execution(UsirProgram *program,
                                  UsirPreparedProgram **prepared,
                                  size_t *owned_bytes) {
    if (!prepared || *prepared || (program && program->caller_storage))
        return USIR_STATUS_INVALID_PROGRAM;
    UsirStatus status = usir_validate(program, NULL, 0);
    if (status != USIR_STATUS_OK) return status;
    status = validate_executable(program);
    if (status != USIR_STATUS_OK) return status;

    const size_t count = program->value_count + 1;
    if (count > (SIZE_MAX - sizeof(UsirPreparedProgram)) / sizeof(uint64_t) ||
        program->instruction_capacity > SIZE_MAX / sizeof *program->instructions ||
        program->value_capacity > SIZE_MAX / sizeof *program->value_types)
        return USIR_STATUS_OUT_OF_MEMORY;
    const size_t allocation = sizeof(UsirPreparedProgram) + count * sizeof(uint64_t);
    const size_t instructions = program->instruction_capacity * sizeof *program->instructions;
    const size_t types = program->value_capacity * sizeof *program->value_types;
    if (instructions > SIZE_MAX - allocation || types > SIZE_MAX - allocation - instructions)
        return USIR_STATUS_OUT_OF_MEMORY;

    UsirPreparedProgram *owned = USIR_ALLOC(allocation);
    if (!owned) return USIR_STATUS_OUT_OF_MEMORY;
    owned->program = *program;
    usir_program_init(program);
    *prepared = owned;
    if (owned_bytes) *owned_bytes = allocation + instructions + types;
    return USIR_STATUS_OK;
}

UsirStatus usir_execute_prepared(UsirPreparedProgram *prepared,
                                 UsirMachine *machine,
                                 uint64_t *return_value) {
    if (!prepared || !machine) return USIR_STATUS_INVALID_PROGRAM;
    /* Each SSA input is dominated by a value written during this invocation. */
    return execute_scalar(&prepared->program, machine, return_value, prepared->values);
}

void usir_free_prepared(UsirPreparedProgram *prepared) {
    if (!prepared) return;
    usir_program_free(&prepared->program);
    USIR_RELEASE(prepared);
}

const char *usir_opcode_name(UsirOpcode opcode) {
    static const char *const names[USIR_OP_COUNT] = {
        "invalid",       "constant",       "get_register",
        "set_register",  "get_flag",       "set_flag",
        "undefine_flag", "iadd",           "isub",
        "imul",          "iand",           "ior",
        "ixor",          "shl",            "lshr",
        "ashr",          "icmp_eq",        "icmp_ult",
        "icmp_slt",      "select",         "carry_add",
        "overflow_add",  "overflow_sub",   "aux_carry",
        "parity8",       "extract_bit",    "load",
        "store",         "atomic_rmw",     "fence",
        "fadd",          "fsub",           "fmul",
        "fdiv",          "vector_splat",   "vector_extract",
        "vector_insert", "vector_shuffle", "dispatch",
        "dispatch_if",   "return",         "raise",
        "gpu_thread_id", "gpu_barrier",    "gpu_resource_load",
        "gpu_resource_store", "gpu_texture_sample", "get_register_slice",
        "set_register_slice", "set_flag_if", "undefine_flag_if",
        "zero_extend", "sign_extend", "guest_load", "guest_store",
        "side_exit_if", "segment_base", "xmm_load", "xmm_store", "xmm_op",
        "xmm_get", "xmm_set", "xmm_float", "xmm_float_value",
        "umulh", "smulh", "udiv", "sdiv", "ctz", "clz",
    };
    return opcode >= 0 && opcode < USIR_OP_COUNT ? names[opcode] : "invalid";
}

const char *usir_status_name(UsirStatus status) {
    static const char *const names[] = {
        "ok",          "out_of_memory",  "invalid_program",
        "unsupported", "memory_fault",   "undefined_value",
        "no_terminator"};
    return status >= USIR_STATUS_OK && status <= USIR_STATUS_NO_TERMINATOR
               ? names[status]
               : "unknown_status";
}

enum { USIR_PRUNE_VALUES = 4096, USIR_PRUNED = 0xffff };

static int usir_pure_value(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_CONSTANT:
    case USIR_OP_SEGMENT_BASE:
    case USIR_OP_GET_REGISTER:
    case USIR_OP_GET_REGISTER_SLICE:
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_UMULH:
    case USIR_OP_SMULH:
    case USIR_OP_UDIV:
    case USIR_OP_SDIV:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_ICMP_EQ:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_ICMP_SLT:
    case USIR_OP_SELECT:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
    case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
    case USIR_OP_PARITY8:
    case USIR_OP_CTZ:
    case USIR_OP_CLZ:
    case USIR_OP_EXTRACT_BIT:
        return 1;
    default:
        return 0;
    }
}

void usir_program_prune(UsirProgram *program) {
    if (!program || program->value_count >= USIR_PRUNE_VALUES) return;
    uint16_t map[USIR_PRUNE_VALUES];
    unsigned char live[USIR_FLAG_COUNT];
    for (size_t i = 0; i <= program->value_count; ++i) map[i] = 0;
    for (size_t i = 0; i < USIR_FLAG_COUNT; ++i) live[i] = 1;

    for (size_t i = program->instruction_count; i; --i) {
        UsirInstruction *insn = &program->instructions[i - 1];
        int keep = 1;
        switch ((UsirOpcode)insn->opcode) {
        case USIR_OP_SET_FLAG:
        case USIR_OP_UNDEFINE_FLAG:
            keep = live[insn->auxiliary];
            live[insn->auxiliary] = 0;
            break;
        case USIR_OP_SET_FLAG_IF:
        case USIR_OP_UNDEFINE_FLAG_IF:
            /* May keep the previous value, so liveness does not change. */
            keep = live[insn->auxiliary];
            break;
        case USIR_OP_GET_FLAG:
            live[insn->auxiliary] = 1;
            break;
        case USIR_OP_SET_REGISTER:
        case USIR_OP_SET_REGISTER_SLICE:
            break;
        default:
            if (insn->result && usir_pure_value((UsirOpcode)insn->opcode)) {
                keep = map[insn->result] != 0;
            } else {
                for (size_t flag = 0; flag < USIR_FLAG_COUNT; ++flag) live[flag] = 1;
            }
        }
        if (!keep) {
            insn->opcode = USIR_PRUNED;
            continue;
        }
        for (unsigned j = 0; j < insn->input_count; ++j) map[insn->inputs[j]] = 1;
    }

    size_t kept = 0, values = 0;
    for (size_t i = 0; i < program->instruction_count; ++i) {
        UsirInstruction insn = program->instructions[i];
        if (insn.opcode == USIR_PRUNED) continue;
        if (insn.result) {
            program->value_types[values] = program->value_types[insn.result - 1];
            map[insn.result] = (uint16_t)++values;
            insn.result = (UsirValue)values;
        }
        for (unsigned j = 0; j < insn.input_count; ++j) insn.inputs[j] = map[insn.inputs[j]];
        program->instructions[kept++] = insn;
    }
    program->instruction_count = kept;
    program->value_count = values;
}
