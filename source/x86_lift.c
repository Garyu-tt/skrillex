/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_lift.h"

#include <string.h>

#define SKR_X86_MAX_BLOCK_INSTRUCTIONS 64u

typedef enum AluKind {
    ALU_ADD,
    ALU_SUB,
    ALU_AND,
    ALU_OR,
    ALU_XOR,
    ALU_COMPARE,
    ALU_TEST
} AluKind;

static UsirValue emit_constant(UsirProgram *program, UsirType type,
                               uint64_t value) {
    return usir_emit_value(program, USIR_OP_CONSTANT, type, NULL, 0, value, 0);
}

static UsirValue emit_unary(UsirProgram *program, UsirOpcode opcode,
                            UsirType type, UsirValue input,
                            uint64_t immediate) {
    return usir_emit_value(program, opcode, type, &input, 1, immediate, 0);
}

static UsirValue emit_binary(UsirProgram *program, UsirOpcode opcode,
                             UsirType type, UsirValue left,
                             UsirValue right) {
    UsirValue inputs[2] = {left, right};
    return usir_emit_value(program, opcode, type, inputs, 2, 0, 0);
}

static int emit_set_flag(UsirProgram *program, UsirFlag flag,
                         UsirValue value) {
    return usir_emit_effect(program, USIR_OP_SET_FLAG, &value, 1, 0,
                            (uint32_t)flag) == USIR_STATUS_OK;
}

static int emit_undefine_flag(UsirProgram *program, UsirFlag flag) {
    return usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                            (uint32_t)flag) == USIR_STATUS_OK;
}

static UsirValue emit_get_register(UsirProgram *program, unsigned index) {
    return usir_emit_value(program, USIR_OP_GET_REGISTER,
                           usir_type_integer(32), NULL, 0, 0, index);
}

static int emit_set_register(UsirProgram *program, unsigned index,
                             UsirValue value) {
    return usir_emit_effect(program, USIR_OP_SET_REGISTER, &value, 1, 0,
                            index) == USIR_STATUS_OK;
}

static int emit_zero_sign_parity(UsirProgram *program, UsirValue value) {
    UsirType i1 = usir_type_integer(1);
    UsirType i32 = usir_type_integer(32);
    UsirValue zero = emit_constant(program, i32, 0);
    UsirValue zf = emit_binary(program, USIR_OP_ICMP_EQ, i1, value, zero);
    UsirValue sf = emit_unary(program, USIR_OP_EXTRACT_BIT, i1, value, 31);
    UsirValue pf = emit_unary(program, USIR_OP_PARITY8, i1, value, 0);
    return zero && zf && sf && pf &&
           emit_set_flag(program, USIR_FLAG_ZERO, zf) &&
           emit_set_flag(program, USIR_FLAG_SIGN, sf) &&
           emit_set_flag(program, USIR_FLAG_PARITY, pf);
}

static UsirValue emit_alu(UsirProgram *program, AluKind kind, UsirValue left,
                          UsirValue right) {
    UsirType i1 = usir_type_integer(1);
    UsirType i32 = usir_type_integer(32);
    UsirOpcode opcode = kind == ALU_ADD   ? USIR_OP_IADD
                        : kind == ALU_SUB || kind == ALU_COMPARE
                            ? USIR_OP_ISUB
                        : kind == ALU_AND || kind == ALU_TEST ? USIR_OP_IAND
                        : kind == ALU_OR                      ? USIR_OP_IOR
                                                              : USIR_OP_IXOR;
    UsirValue value = emit_binary(program, opcode, i32, left, right);
    if (!value || !emit_zero_sign_parity(program, value)) return 0;

    if (kind == ALU_ADD || kind == ALU_SUB || kind == ALU_COMPARE) {
        UsirValue inputs[3] = {left, right, value};
        UsirValue carry = kind == ALU_ADD
                              ? usir_emit_value(program, USIR_OP_CARRY_ADD, i1,
                                                inputs, 3, 0, 0)
                              : emit_binary(program, USIR_OP_ICMP_ULT, i1,
                                            left, right);
        UsirValue overflow = usir_emit_value(
            program,
            kind == ALU_ADD ? USIR_OP_OVERFLOW_ADD : USIR_OP_OVERFLOW_SUB,
            i1, inputs, 3, 0, 0);
        UsirValue auxiliary = usir_emit_value(
            program, USIR_OP_AUX_CARRY, i1, inputs, 3, 0, 0);
        if (!carry || !overflow || !auxiliary ||
            !emit_set_flag(program, USIR_FLAG_CARRY, carry) ||
            !emit_set_flag(program, USIR_FLAG_OVERFLOW, overflow) ||
            !emit_set_flag(program, USIR_FLAG_AUXILIARY, auxiliary))
            return 0;
    } else {
        UsirValue zero = emit_constant(program, i1, 0);
        if (!zero || !emit_set_flag(program, USIR_FLAG_CARRY, zero) ||
            !emit_set_flag(program, USIR_FLAG_OVERFLOW, zero) ||
            !emit_undefine_flag(program, USIR_FLAG_AUXILIARY))
            return 0;
    }
    return value;
}

static UsirValue emit_flag(UsirProgram *program, UsirFlag flag) {
    return usir_emit_value(program, USIR_OP_GET_FLAG, usir_type_integer(1),
                           NULL, 0, 0, (uint32_t)flag);
}

static UsirValue emit_not_i1(UsirProgram *program, UsirValue value) {
    UsirValue one = emit_constant(program, usir_type_integer(1), 1);
    return one ? emit_binary(program, USIR_OP_IXOR, usir_type_integer(1),
                             value, one)
               : 0;
}

static UsirValue emit_condition(UsirProgram *program, unsigned condition) {
    UsirType i1 = usir_type_integer(1);
    UsirValue first = 0;
    UsirValue second = 0;
    UsirValue combined = 0;
    switch (condition & 15u) {
    case 0:
        return emit_flag(program, USIR_FLAG_OVERFLOW);
    case 1:
        first = emit_flag(program, USIR_FLAG_OVERFLOW);
        return first ? emit_not_i1(program, first) : 0;
    case 2:
        return emit_flag(program, USIR_FLAG_CARRY);
    case 3:
        first = emit_flag(program, USIR_FLAG_CARRY);
        return first ? emit_not_i1(program, first) : 0;
    case 4:
        return emit_flag(program, USIR_FLAG_ZERO);
    case 5:
        first = emit_flag(program, USIR_FLAG_ZERO);
        return first ? emit_not_i1(program, first) : 0;
    case 6:
    case 7:
        first = emit_flag(program, USIR_FLAG_CARRY);
        second = emit_flag(program, USIR_FLAG_ZERO);
        combined = first && second
                       ? emit_binary(program, USIR_OP_IOR, i1, first, second)
                       : 0;
        return condition == 6 || !combined ? combined
                                            : emit_not_i1(program, combined);
    case 8:
        return emit_flag(program, USIR_FLAG_SIGN);
    case 9:
        first = emit_flag(program, USIR_FLAG_SIGN);
        return first ? emit_not_i1(program, first) : 0;
    case 10:
        return emit_flag(program, USIR_FLAG_PARITY);
    case 11:
        first = emit_flag(program, USIR_FLAG_PARITY);
        return first ? emit_not_i1(program, first) : 0;
    case 12:
    case 13:
        first = emit_flag(program, USIR_FLAG_SIGN);
        second = emit_flag(program, USIR_FLAG_OVERFLOW);
        combined = first && second
                       ? emit_binary(program, USIR_OP_IXOR, i1, first, second)
                       : 0;
        return condition == 12 || !combined ? combined
                                             : emit_not_i1(program, combined);
    case 14:
    case 15:
        first = emit_flag(program, USIR_FLAG_SIGN);
        second = emit_flag(program, USIR_FLAG_OVERFLOW);
        combined = first && second
                       ? emit_binary(program, USIR_OP_IXOR, i1, first, second)
                       : 0;
        first = emit_flag(program, USIR_FLAG_ZERO);
        combined = combined && first
                       ? emit_binary(program, USIR_OP_IOR, i1, combined, first)
                       : 0;
        return condition == 14 || !combined ? combined
                                             : emit_not_i1(program, combined);
    default:
        return 0;
    }
}

static uint32_t read_u32(const uint8_t *code) {
    return (uint32_t)code[0] | (uint32_t)code[1] << 8 |
           (uint32_t)code[2] << 16 | (uint32_t)code[3] << 24;
}

static uint32_t relative_byte(uint8_t value) {
    /* A signed byte displacement represented modulo 2^32. */
    return value < 128 ? value : (uint32_t)value - UINT32_C(256);
}

static SkrX86MemoryAccess absolute_address(uint32_t displacement) {
    return (SkrX86MemoryAccess){
        .displacement = displacement,
        .base_register = SKR_X86_NO_ADDRESS_REGISTER,
        .index_register = SKR_X86_NO_ADDRESS_REGISTER,
    };
}

/* The caller has already consumed and validated a memory ModR/M byte. */
static int decode_effective_address(const uint8_t *code, size_t code_size,
                                    size_t *position, uint8_t modrm,
                                    SkrX86MemoryAccess *address) {
    unsigned mod = modrm >> 6;
    unsigned base_register = modrm & 7;
    *address = absolute_address(0);
    if (base_register == 4) {
        if (*position == code_size) return 0;
        uint8_t sib = code[(*position)++];
        base_register = sib & 7;
        unsigned index_register = sib >> 3 & 7;
        if (index_register != 4) {
            address->index_register = (uint8_t)index_register;
            address->scale_shift = sib >> 6;
        }
    }
    if (mod != 0 || base_register != 5)
        address->base_register = (uint8_t)base_register;

    if (mod == 1) {
        if (*position == code_size) return 0;
        address->displacement = relative_byte(code[(*position)++]);
    } else if (mod == 2 || address->base_register == SKR_X86_NO_ADDRESS_REGISTER) {
        if (code_size - *position < 4) return 0;
        address->displacement = read_u32(code + *position);
        *position += 4;
    }
    return 1;
}

static UsirValue emit_effective_address(UsirProgram *program,
                                         const SkrX86MemoryAccess *address) {
    UsirType i32 = usir_type_integer(32);
    UsirValue sum = 0;
    if (address->base_register != SKR_X86_NO_ADDRESS_REGISTER) {
        sum = emit_get_register(program, address->base_register);
        if (!sum) return 0;
    }
    if (address->index_register != SKR_X86_NO_ADDRESS_REGISTER) {
        UsirValue index = address->base_register == address->index_register
                              ? sum
                              : emit_get_register(program, address->index_register);
        if (!index) return 0;
        /* Doubling retains the backend's ordinary wrapping i32 ADD form. */
        for (unsigned shift = 0; shift < address->scale_shift; ++shift) {
            index = emit_binary(program, USIR_OP_IADD, i32, index, index);
            if (!index) return 0;
        }
        sum = sum ? emit_binary(program, USIR_OP_IADD, i32, sum, index) : index;
        if (!sum) return 0;
    }
    if (sum && !address->displacement) return sum;
    UsirValue displacement = emit_constant(program, i32, address->displacement);
    if (!displacement) return 0;
    return sum ? emit_binary(program, USIR_OP_IADD, i32, sum, displacement)
               : displacement;
}

static int emit_memory_move(UsirProgram *program,
                             const SkrX86MemoryAccess *access, unsigned reg,
                             int uses_immediate, uint32_t immediate) {
    UsirValue address = emit_effective_address(program, access);
    if (!address) return 0;
    UsirType i32 = usir_type_integer(32);
    if (!access->is_store) {
        UsirValue value = emit_unary(program, USIR_OP_LOAD, i32, address, 0);
        return value && emit_set_register(program, reg, value);
    }
    UsirValue value = uses_immediate ? emit_constant(program, i32, immediate)
                                     : emit_get_register(program, reg);
    UsirValue inputs[2] = {address, value};
    return value && usir_emit_effect(program, USIR_OP_STORE, inputs, 2, 0, 0) ==
                        USIR_STATUS_OK;
}

static int emit_dispatch(UsirProgram *program, uint32_t target) {
    UsirValue address = emit_constant(program, usir_type_integer(32), target);
    return address && usir_emit_effect(program, USIR_OP_DISPATCH, &address, 1,
                                       0, 0) == USIR_STATUS_OK;
}

static int emit_dispatch_if(UsirProgram *program, UsirValue condition,
                            uint32_t taken, uint32_t fallthrough) {
    UsirValue taken_value =
        emit_constant(program, usir_type_integer(32), taken);
    UsirValue fallthrough_value =
        emit_constant(program, usir_type_integer(32), fallthrough);
    UsirValue inputs[3] = {condition, taken_value, fallthrough_value};
    return condition && taken_value && fallthrough_value &&
           usir_emit_effect(program, USIR_OP_DISPATCH_IF, inputs, 3, 0, 0) ==
               USIR_STATUS_OK;
}

static int decode_register_alu(uint8_t opcode, AluKind *kind,
                               unsigned *destination_is_reg,
                               unsigned *writes_destination) {
    *writes_destination = 1;
    switch (opcode) {
    case 0x01: *kind = ALU_ADD; *destination_is_reg = 0; return 1;
    case 0x03: *kind = ALU_ADD; *destination_is_reg = 1; return 1;
    case 0x09: *kind = ALU_OR; *destination_is_reg = 0; return 1;
    case 0x0b: *kind = ALU_OR; *destination_is_reg = 1; return 1;
    case 0x21: *kind = ALU_AND; *destination_is_reg = 0; return 1;
    case 0x23: *kind = ALU_AND; *destination_is_reg = 1; return 1;
    case 0x29: *kind = ALU_SUB; *destination_is_reg = 0; return 1;
    case 0x2b: *kind = ALU_SUB; *destination_is_reg = 1; return 1;
    case 0x31: *kind = ALU_XOR; *destination_is_reg = 0; return 1;
    case 0x33: *kind = ALU_XOR; *destination_is_reg = 1; return 1;
    case 0x39:
        *kind = ALU_COMPARE;
        *destination_is_reg = 0;
        *writes_destination = 0;
        return 1;
    case 0x3b:
        *kind = ALU_COMPARE;
        *destination_is_reg = 1;
        *writes_destination = 0;
        return 1;
    case 0x85:
        *kind = ALU_TEST;
        *destination_is_reg = 0;
        *writes_destination = 0;
        return 1;
    default:
        return 0;
    }
}

static int decode_immediate_alu(uint8_t opcode, AluKind *kind,
                                unsigned *writes_destination) {
    *writes_destination = 1;
    switch (opcode) {
    case 0x05: *kind = ALU_ADD; return 1;
    case 0x0d: *kind = ALU_OR; return 1;
    case 0x25: *kind = ALU_AND; return 1;
    case 0x2d: *kind = ALU_SUB; return 1;
    case 0x35: *kind = ALU_XOR; return 1;
    case 0x3d:
        *kind = ALU_COMPARE;
        *writes_destination = 0;
        return 1;
    default:
        return 0;
    }
}

static void initialize_result(SkrX86LiftResult *result, uint32_t guest_pc) {
    memset(result, 0, sizeof *result);
    result->status = USIR_STATUS_OK;
    result->end = SKR_X86_LIFT_INPUT_END;
    result->fallthrough_pc = guest_pc;
    result->branch_pc = guest_pc;
    result->memory_access = absolute_address(0);
}

UsirStatus skr_x86_lift_block(const uint8_t *code, size_t code_size,
                              uint32_t guest_pc, UsirProgram *program,
                              SkrX86LiftResult *result) {
    SkrX86LiftResult local_result;
    if (!result) result = &local_result;
    initialize_result(result, guest_pc);
    if (!code || !code_size || !program) {
        result->status = USIR_STATUS_INVALID_PROGRAM;
        return result->status;
    }
    usir_program_reset(program);
    size_t position = 0;
    while (position < code_size &&
           result->instruction_count < SKR_X86_MAX_BLOCK_INSTRUCTIONS) {
        size_t start = position;
        uint8_t opcode = code[position++];
        int lifted = 0;
        SkrX86MemoryAccess memory = {0};
        unsigned memory_register = 0;
        uint32_t immediate = 0;

        if (opcode >= 0xb8 && opcode <= 0xbf) {
            if (code_size - position < 4) goto truncated;
            UsirValue value = emit_constant(program, usir_type_integer(32),
                                            read_u32(code + position));
            position += 4;
            if (!value || !emit_set_register(program, opcode - 0xb8, value))
                goto emit_failed;
            lifted = 1;
        } else if (opcode == 0x89 || opcode == 0x8b ||
                   opcode == 0x8d || opcode == 0xc7) {
            if (position == code_size) goto truncated;
            uint8_t modrm = code[position++];
            unsigned reg = modrm >> 3 & 7;
            unsigned rm = modrm & 7;
            int memory_operand = (modrm & 0xc0) != 0xc0;
            if ((opcode == 0xc7 && reg != 0) ||
                (opcode == 0x8d && !memory_operand))
                goto unsupported;
            if (memory_operand &&
                !decode_effective_address(code, code_size, &position, modrm,
                                          &memory))
                goto truncated;
            if (opcode == 0xc7) {
                if (code_size - position < 4) goto truncated;
                immediate = read_u32(code + position);
                position += 4;
            }
            if (opcode == 0x8d || !memory_operand) {
                UsirValue value;
                if (opcode == 0x8d)
                    value = emit_effective_address(program, &memory);
                else if (opcode == 0xc7)
                    value = emit_constant(program, usir_type_integer(32), immediate);
                else
                    value = emit_get_register(program, opcode == 0x89 ? reg : rm);
                unsigned destination = opcode == 0x89 || opcode == 0xc7 ? rm : reg;
                if (!value || !emit_set_register(program, destination, value))
                    goto emit_failed;
                lifted = 1;
            } else {
                memory.width = 4;
                memory.is_store = opcode != 0x8b;
                memory_register = reg;
            }
        } else if (opcode == 0xa1 || opcode == 0xa3) {
            if (code_size - position < 4) goto truncated;
            memory = absolute_address(read_u32(code + position));
            position += 4;
            memory.width = 4;
            memory.is_store = opcode == 0xa3;
        } else {
            AluKind kind;
            unsigned destination_is_reg;
            unsigned writes_destination;
            if (decode_register_alu(opcode, &kind, &destination_is_reg,
                                    &writes_destination)) {
                if (position == code_size) goto truncated;
                uint8_t modrm = code[position];
                if ((modrm & 0xc0) != 0xc0) goto unsupported;
                ++position;
                unsigned reg = modrm >> 3 & 7;
                unsigned rm = modrm & 7;
                unsigned destination = destination_is_reg ? reg : rm;
                unsigned source = destination_is_reg ? rm : reg;
                UsirValue left = emit_get_register(program, destination);
                UsirValue right = source == destination
                                      ? left
                                      : emit_get_register(program, source);
                UsirValue value = left && right
                                      ? emit_alu(program, kind, left, right)
                                      : 0;
                if (!value ||
                    (writes_destination &&
                     !emit_set_register(program, destination, value)))
                    goto emit_failed;
                lifted = 1;
            } else if (decode_immediate_alu(opcode, &kind,
                                            &writes_destination)) {
                if (code_size - position < 4) goto truncated;
                UsirValue left = emit_get_register(program, 0);
                UsirValue right = emit_constant(
                    program, usir_type_integer(32), read_u32(code + position));
                position += 4;
                UsirValue value = left && right
                                      ? emit_alu(program, kind, left, right)
                                      : 0;
                if (!value ||
                    (writes_destination &&
                     !emit_set_register(program, 0, value)))
                    goto emit_failed;
                lifted = 1;
            }
        }

        if (lifted) {
            ++result->instruction_count;
            result->bytes_consumed = position;
            continue;
        }

        if (memory.width) {
            if (result->instruction_count) {
                /* The PC retains a per-instruction recovery point for memory faults. */
                uint32_t next = guest_pc + (uint32_t)start;
                if (!emit_dispatch(program, next)) goto emit_failed;
                result->end = SKR_X86_LIFT_MEMORY_BOUNDARY;
                result->stop_offset = start;
                result->stop_opcode = opcode;
                result->fallthrough_pc = result->branch_pc = next;
            } else {
                uint32_t next = guest_pc + (uint32_t)position;
                if (!emit_memory_move(program, &memory, memory_register,
                                      opcode == 0xc7, immediate) ||
                    !emit_dispatch(program, next))
                    goto emit_failed;
                result->end = SKR_X86_LIFT_MEMORY_INSTRUCTION;
                result->instruction_count = 1;
                result->bytes_consumed = position;
                result->fallthrough_pc = result->branch_pc = next;
                result->memory_access = memory;
            }
            return USIR_STATUS_OK;
        }

        if (opcode >= 0x70 && opcode <= 0x7f) {
            if (position == code_size) goto truncated;
            uint32_t displacement = relative_byte(code[position++]);
            uint32_t fallthrough = guest_pc + (uint32_t)position;
            uint32_t target = fallthrough + displacement;
            UsirValue condition = emit_condition(program, opcode & 15);
            if (!condition ||
                !emit_dispatch_if(program, condition, target, fallthrough))
                goto emit_failed;
            ++result->instruction_count;
            result->bytes_consumed = position;
            result->end = SKR_X86_LIFT_CONDITIONAL_BRANCH;
            result->fallthrough_pc = fallthrough;
            result->branch_pc = target;
            return USIR_STATUS_OK;
        }
        if (opcode == 0x0f) {
            if (position == code_size) goto truncated;
            uint8_t extension = code[position];
            if (extension >= 0x80 && extension <= 0x8f) {
                if (code_size - position < 5) goto truncated;
                ++position;
                uint32_t displacement = read_u32(code + position);
                position += 4;
                uint32_t fallthrough = guest_pc + (uint32_t)position;
                uint32_t target = fallthrough + displacement;
                UsirValue condition = emit_condition(program, extension & 15);
                if (!condition ||
                    !emit_dispatch_if(program, condition, target, fallthrough))
                    goto emit_failed;
                ++result->instruction_count;
                result->bytes_consumed = position;
                result->end = SKR_X86_LIFT_CONDITIONAL_BRANCH;
                result->fallthrough_pc = fallthrough;
                result->branch_pc = target;
                return USIR_STATUS_OK;
            }
            position = start + 1;
            goto unsupported;
        }
        if (opcode == 0xeb || opcode == 0xe9) {
            size_t displacement_size = opcode == 0xeb ? 1u : 4u;
            if (code_size - position < displacement_size) goto truncated;
            uint32_t displacement = opcode == 0xeb
                                        ? relative_byte(code[position])
                                        : read_u32(code + position);
            position += displacement_size;
            uint32_t fallthrough = guest_pc + (uint32_t)position;
            uint32_t target = fallthrough + displacement;
            if (!emit_dispatch(program, target)) goto emit_failed;
            ++result->instruction_count;
            result->bytes_consumed = position;
            result->end = SKR_X86_LIFT_DIRECT_BRANCH;
            result->fallthrough_pc = fallthrough;
            result->branch_pc = target;
            return USIR_STATUS_OK;
        }

unsupported:
        result->stop_offset = start;
        result->stop_opcode = opcode;
        if (!result->instruction_count) {
            usir_program_reset(program);
            result->status = USIR_STATUS_UNSUPPORTED;
            result->end = SKR_X86_LIFT_INTERPRETER_FALLBACK;
            return result->status;
        }
        if (!emit_dispatch(program, guest_pc + (uint32_t)start))
            goto emit_failed;
        result->end = SKR_X86_LIFT_INTERPRETER_FALLBACK;
        result->fallthrough_pc = guest_pc + (uint32_t)start;
        result->branch_pc = result->fallthrough_pc;
        return USIR_STATUS_OK;

truncated:
        result->stop_offset = start;
        result->stop_opcode = opcode;
        if (!result->instruction_count) {
            usir_program_reset(program);
            result->status = USIR_STATUS_INVALID_PROGRAM;
            return result->status;
        }
        if (!emit_dispatch(program, guest_pc + (uint32_t)start))
            goto emit_failed;
        result->end = SKR_X86_LIFT_INTERPRETER_FALLBACK;
        result->fallthrough_pc = guest_pc + (uint32_t)start;
        result->branch_pc = result->fallthrough_pc;
        return USIR_STATUS_OK;

emit_failed:
        result->status = program->status == USIR_STATUS_OK
                             ? USIR_STATUS_INVALID_PROGRAM
                             : program->status;
        return result->status;
    }

    result->bytes_consumed = position;
    result->fallthrough_pc = guest_pc + (uint32_t)position;
    result->branch_pc = result->fallthrough_pc;
    if (position < code_size) {
        result->end = SKR_X86_LIFT_INSTRUCTION_LIMIT;
        result->stop_offset = position;
        result->stop_opcode = code[position];
    }
    if (!emit_dispatch(program, result->fallthrough_pc)) goto emit_failed;
    return USIR_STATUS_OK;
}

const char *skr_x86_lift_end_name(SkrX86LiftEnd end) {
    static const char *const names[] = {
        "input_end", "direct_branch", "conditional_branch",
        "interpreter_fallback", "instruction_limit", "memory_boundary",
        "memory_instruction"};
    return end >= SKR_X86_LIFT_INPUT_END &&
                   end <= SKR_X86_LIFT_MEMORY_INSTRUCTION
               ? names[end]
               : "unknown";
}
