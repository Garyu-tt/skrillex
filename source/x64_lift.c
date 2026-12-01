/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_lift.h"

typedef enum InstructionKind {
    X64_NOP,
    X64_MOV_IMMEDIATE,
    X64_MOV_REGISTER,
    X64_ALU_REGISTER,
    X64_JMP,
    X64_JCC,
    X64_RETURN
} InstructionKind;

typedef struct DecodedInstruction {
    InstructionKind kind;
    size_t length;
    unsigned width;
    unsigned destination;
    unsigned source;
    unsigned condition;
    uint64_t immediate;
    UsirOpcode operation;
} DecodedInstruction;

static uint64_t read_le(const uint8_t *bytes, unsigned count) {
    uint64_t value = 0;
    for (unsigned index = 0; index < count; ++index)
        value |= (uint64_t)bytes[index] << (8u * index);
    return value;
}

static uint64_t sign_extend(uint64_t value, unsigned width) {
    uint64_t sign = UINT64_C(1) << (width - 1);
    return (value ^ sign) - sign;
}

static UsirOpcode register_alu(unsigned opcode) {
    switch (opcode) {
    case 0x01: case 0x03: return USIR_OP_IADD;
    case 0x09: case 0x0b: return USIR_OP_IOR;
    case 0x21: case 0x23: return USIR_OP_IAND;
    case 0x29: case 0x2b: return USIR_OP_ISUB;
    case 0x31: case 0x33: return USIR_OP_IXOR;
    default: return USIR_OP_INVALID;
    }
}

static int decode(const uint8_t *code, size_t size, DecodedInstruction *out) {
    size_t position = 1;
    unsigned rex = 0;
    unsigned opcode = code[0];
    if ((opcode & 0xf0u) == 0x40u) {
        if (position == size) return 0;
        rex = opcode;
        opcode = code[position++];
    }

    DecodedInstruction decoded = {0};
    decoded.width = rex & 8u ? 64 : 32;
    unsigned reg_extension = (rex & 4u) << 1;
    unsigned rm_extension = (rex & 1u) << 3;
    if (opcode >= 0xb8 && opcode <= 0xbf) {
        unsigned count = decoded.width / 8;
        if (size - position < count) return 0;
        decoded.kind = X64_MOV_IMMEDIATE;
        decoded.destination = (opcode - 0xb8) | rm_extension;
        decoded.immediate = read_le(code + position, count);
        position += count;
    } else if (opcode == 0xc7 || opcode == 0x89 || opcode == 0x8b ||
               (decoded.operation = register_alu(opcode)) != USIR_OP_INVALID) {
        if (position == size) return 0;
        unsigned modrm = code[position++];
        if ((modrm & 0xc0u) != 0xc0u) return 0;
        unsigned rm = (modrm & 7u) | rm_extension;
        unsigned reg = ((modrm >> 3) & 7u) | reg_extension;
        if (opcode == 0xc7) {
            if ((modrm & 0x38u) || size - position < 4) return 0;
            decoded.kind = X64_MOV_IMMEDIATE;
            decoded.destination = rm;
            decoded.immediate = read_le(code + position, 4);
            if (decoded.width == 64)
                decoded.immediate = sign_extend(decoded.immediate, 32);
            position += 4;
        } else {
            decoded.kind = opcode == 0x89 || opcode == 0x8b
                               ? X64_MOV_REGISTER : X64_ALU_REGISTER;
            decoded.destination = opcode & 2u ? reg : rm;
            decoded.source = opcode & 2u ? rm : reg;
        }
    } else if (!rex && (opcode == 0xe9 || opcode == 0xeb || opcode == 0x0f ||
                       (opcode & 0xf0u) == 0x70u)) {
        unsigned count = 1;
        if (opcode == 0xe9 || opcode == 0xeb) {
            decoded.kind = X64_JMP;
            count = opcode == 0xe9 ? 4 : 1;
        } else {
            decoded.kind = X64_JCC;
            if (opcode == 0x0f) {
                if (position == size || (code[position] & 0xf0u) != 0x80u) return 0;
                opcode = code[position++];
                count = 4;
            }
            decoded.condition = opcode & 15u;
        }
        if (size - position < count) return 0;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (!rex && (opcode == 0x90 || opcode == 0xc3)) {
        decoded.kind = opcode == 0xc3 ? X64_RETURN : X64_NOP;
    } else {
        return 0;
    }
    decoded.length = position;
    *out = decoded;
    return 1;
}

static UsirValue constant(UsirProgram *program, unsigned width, uint64_t value) {
    return usir_emit_value(program, USIR_OP_CONSTANT, usir_type_integer(width),
                           NULL, 0, value, 0);
}

static UsirValue read_register(UsirProgram *program, unsigned width,
                               unsigned index) {
    return usir_emit_value(program, USIR_OP_GET_REGISTER,
                           usir_type_integer(width), NULL, 0, 0, index);
}

static int set_register(UsirProgram *program, unsigned index, UsirValue value) {
    return value && usir_emit_effect(program, USIR_OP_SET_REGISTER,
                                    &value, 1, 0, index) == USIR_STATUS_OK;
}

static int set_flag(UsirProgram *program, UsirFlag flag, UsirValue value) {
    return value && usir_emit_effect(program, USIR_OP_SET_FLAG,
                                    &value, 1, 0, (uint32_t)flag) == USIR_STATUS_OK;
}

static UsirValue binary(UsirProgram *program, UsirOpcode operation,
                        unsigned width, UsirValue left, UsirValue right) {
    UsirValue inputs[] = {left, right};
    return usir_emit_value(program, operation, usir_type_integer(width),
                           inputs, 2, 0, 0);
}

static UsirValue read_flag(UsirProgram *program, UsirFlag flag) {
    return usir_emit_value(program, USIR_OP_GET_FLAG, usir_type_integer(1),
                           NULL, 0, 0, (uint32_t)flag);
}

static UsirValue branch_condition(UsirProgram *program, unsigned condition) {
    UsirValue value;
    UsirValue other;
    /* Each odd x86 condition code negates the preceding even condition. */
    switch (condition >> 1) {
    case 0: value = read_flag(program, USIR_FLAG_OVERFLOW); break;
    case 1: value = read_flag(program, USIR_FLAG_CARRY); break;
    case 2: value = read_flag(program, USIR_FLAG_ZERO); break;
    case 3:
        value = read_flag(program, USIR_FLAG_CARRY);
        other = read_flag(program, USIR_FLAG_ZERO);
        value = binary(program, USIR_OP_IOR, 1, value, other);
        break;
    case 4: value = read_flag(program, USIR_FLAG_SIGN); break;
    case 5: value = read_flag(program, USIR_FLAG_PARITY); break;
    default:
        value = read_flag(program, USIR_FLAG_SIGN);
        other = read_flag(program, USIR_FLAG_OVERFLOW);
        value = binary(program, USIR_OP_IXOR, 1, value, other);
        if (condition >= 14) {
            other = read_flag(program, USIR_FLAG_ZERO);
            value = binary(program, USIR_OP_IOR, 1, value, other);
        }
        break;
    }
    if (value && (condition & 1u)) {
        UsirValue one = constant(program, 1, 1);
        if (!one) return 0;
        value = binary(program, USIR_OP_IXOR, 1, value, one);
    }
    return value;
}

static int set_common_flags(UsirProgram *program, unsigned width, UsirValue value) {
    UsirType i1 = usir_type_integer(1);
    UsirValue zero = constant(program, width, 0);
    if (!zero) return 0;
    UsirValue zf = binary(program, USIR_OP_ICMP_EQ, 1, value, zero);
    UsirValue sf = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                   &value, 1, width - 1, 0);
    UsirValue pf = usir_emit_value(program, USIR_OP_PARITY8, i1, &value, 1, 0, 0);
    return set_flag(program, USIR_FLAG_ZERO, zf) &&
           set_flag(program, USIR_FLAG_SIGN, sf) &&
           set_flag(program, USIR_FLAG_PARITY, pf);
}

static int lift_alu(UsirProgram *program, const DecodedInstruction *instruction) {
    unsigned width = instruction->width;
    UsirOpcode operation = instruction->operation;
    UsirValue left = read_register(program, width, instruction->destination);
    UsirValue right = instruction->source == instruction->destination
                          ? left : read_register(program, width, instruction->source);
    if (!left || !right) return 0;
    UsirValue value = binary(program, operation, width, left, right);
    if (!value || !set_common_flags(program, width, value)) return 0;

    if (operation == USIR_OP_IADD || operation == USIR_OP_ISUB) {
        UsirType i1 = usir_type_integer(1);
        UsirValue inputs[] = {left, right, value};
        UsirValue cf = operation == USIR_OP_IADD
                           ? usir_emit_value(program, USIR_OP_CARRY_ADD, i1, inputs, 3, 0, 0)
                           : binary(program, USIR_OP_ICMP_ULT, 1, left, right);
        UsirOpcode overflow = operation == USIR_OP_IADD
                                  ? USIR_OP_OVERFLOW_ADD : USIR_OP_OVERFLOW_SUB;
        UsirValue of = usir_emit_value(program, overflow, i1, inputs, 3, 0, 0);
        UsirValue af = usir_emit_value(program, USIR_OP_AUX_CARRY, i1, inputs, 3, 0, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, cf) ||
            !set_flag(program, USIR_FLAG_OVERFLOW, of) ||
            !set_flag(program, USIR_FLAG_AUXILIARY, af))
            return 0;
    } else {
        UsirValue zero = constant(program, 1, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, zero) ||
            !set_flag(program, USIR_FLAG_OVERFLOW, zero) ||
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
            return 0;
    }
    return set_register(program, instruction->destination, value);
}

static int lift_register_effect(UsirProgram *program,
                                const DecodedInstruction *instruction) {
    switch (instruction->kind) {
    case X64_MOV_IMMEDIATE:
        return set_register(program, instruction->destination,
                            constant(program, instruction->width, instruction->immediate));
    case X64_MOV_REGISTER:
        return set_register(program, instruction->destination,
                            read_register(program, instruction->width, instruction->source));
    case X64_ALU_REGISTER:
        return lift_alu(program, instruction);
    default:
        return 1;
    }
}

UsirStatus skr_x64_lift_block(const uint8_t *code, size_t code_size,
                            uint64_t guest_pc, UsirProgram *program,
                            SkrX64LiftResult *result) {
    SkrX64LiftResult local_result;
    if (!result) result = &local_result;
    *result = (SkrX64LiftResult){.fallthrough_pc = guest_pc, .branch_pc = guest_pc};
    if (program) usir_program_reset(program);
    if (!code || !code_size || !program) {
        result->status = USIR_STATUS_INVALID_PROGRAM;
        return result->status;
    }

    size_t position = 0;
    UsirValue condition = 0;
    while (position < code_size &&
           result->instruction_count < SKR_X64_MAX_BLOCK_INSTRUCTIONS) {
        result->stop_offset = position;
        result->stop_opcode = code[position];
        DecodedInstruction instruction;
        if (!decode(code + position, code_size - position, &instruction)) {
            result->end = SKR_X64_LIFT_UNSUPPORTED;
            if (!result->instruction_count) {
                result->status = USIR_STATUS_UNSUPPORTED;
                return result->status;
            }
            break;
        }
        position += instruction.length;
        ++result->instruction_count;
        result->fallthrough_pc = guest_pc + (uint64_t)position;
        result->branch_pc = result->fallthrough_pc;
        if (instruction.kind == X64_JMP || instruction.kind == X64_JCC ||
            instruction.kind == X64_RETURN) {
            if (instruction.kind == X64_JCC) {
                result->end = SKR_X64_LIFT_CONDITIONAL_BRANCH;
                condition = branch_condition(program, instruction.condition);
                if (!condition) goto emit_failed;
            } else {
                result->end = instruction.kind == X64_JMP
                                  ? SKR_X64_LIFT_DIRECT_BRANCH : SKR_X64_LIFT_RETURN;
            }
            result->branch_pc += instruction.immediate;
            break;
        }
        if (!lift_register_effect(program, &instruction)) goto emit_failed;
    }

    if (result->end == SKR_X64_LIFT_INPUT_END) {
        result->stop_offset = position;
        result->stop_opcode = position < code_size ? code[position] : 0;
        if (position < code_size) result->end = SKR_X64_LIFT_INSTRUCTION_LIMIT;
    }
    result->bytes_consumed = position;
    UsirValue address = constant(program, 64, result->branch_pc);
    if (!address) goto emit_failed;
    UsirStatus status;
    if (condition) {
        UsirValue fallthrough = constant(program, 64, result->fallthrough_pc);
        if (!fallthrough) goto emit_failed;
        UsirValue inputs[] = {condition, address, fallthrough};
        status = usir_emit_effect(program, USIR_OP_DISPATCH_IF, inputs, 3, 0, 0);
    } else {
        status = usir_emit_effect(program, USIR_OP_DISPATCH, &address, 1, 0, 0);
    }
    if (status != USIR_STATUS_OK) goto emit_failed;
    return USIR_STATUS_OK;

emit_failed:
    result->status = program->status;
    usir_program_reset(program);
    result->bytes_consumed = 0;
    result->instruction_count = 0;
    return result->status;
}
