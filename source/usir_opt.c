/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/usir_opt.h"

#include <stdlib.h>
#include <string.h>

/* A translator that runs these passes on its own lifter's output and has the
 * emitter validate the result defines SKR_USIR_TRUSTED_PASSES: validating
 * before every pass was a quarter of translation time. */
static UsirStatus pass_input(const UsirProgram *program, char *error, size_t capacity) {
#ifdef SKR_USIR_TRUSTED_PASSES
    (void)error;
    (void)capacity;
    return program && program->instruction_count ? USIR_STATUS_OK : USIR_STATUS_INVALID_PROGRAM;
#else
    return usir_validate(program, error, capacity);
#endif
}

static uint64_t width_mask(unsigned bits) {
    return bits >= 64 ? UINT64_MAX
                      : bits ? (UINT64_C(1) << bits) - 1 : 0;
}

static uint64_t truncate_integer(uint64_t value, UsirType type) {
    if ((type.kind == USIR_TYPE_INTEGER || type.kind == USIR_TYPE_ADDRESS) &&
        type.lanes == 1 && type.bits > 0 && type.bits <= 64)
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
    uint64_t shifted = value >> shift;
    if (value & sign) shifted |= mask ^ (mask >> shift);
    return shifted;
}

static unsigned even_parity8(uint64_t value) {
    unsigned parity = 1;
    for (unsigned bit = 0; bit < 8; ++bit)
        parity ^= (unsigned)(value >> bit) & 1u;
    return parity;
}

static int all_inputs_known(const UsirInstruction *instruction,
                            const unsigned char *known) {
    for (unsigned index = 0; index < instruction->input_count; ++index)
        if (!known[instruction->inputs[index]]) return 0;
    return 1;
}

static int fold_same_operand(const UsirInstruction *instruction,
                              uint64_t *folded) {
    if (instruction->input_count != 2 ||
        instruction->inputs[0] != instruction->inputs[1])
        return 0;
    /* Reflexivity of comparison and modulo subtraction hold at any width.
     * For XOR each pair of corresponding bits is equal. */
    switch ((UsirOpcode)instruction->opcode) {
    case USIR_OP_ICMP_EQ:
        *folded = 1;
        return 1;
    case USIR_OP_ISUB:
    case USIR_OP_IXOR:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_ICMP_SLT:
        *folded = 0;
        return 1;
    default:
        return 0;
    }
}

static int fold_value(const UsirProgram *program, const UsirInstruction *instruction,
                      const unsigned char *known, const uint64_t *values,
                      uint64_t *folded) {
    UsirOpcode opcode = (UsirOpcode)instruction->opcode;
    uint64_t input[USIR_MAX_INPUTS] = {0, 0, 0, 0};
    unsigned bits = instruction->type.bits;
    uint64_t mask = width_mask(bits);

    if (fold_same_operand(instruction, folded)) return 1;
    if (opcode == USIR_OP_SELECT && known[instruction->inputs[0]]) {
        unsigned selected = values[instruction->inputs[0]] ? 1u : 2u;
        if (!known[instruction->inputs[selected]]) return 0;
        *folded = values[instruction->inputs[selected]];
        return 1;
    }
    if (!all_inputs_known(instruction, known)) return 0;
    for (unsigned index = 0; index < instruction->input_count; ++index)
        input[index] = values[instruction->inputs[index]];

    switch (opcode) {
    case USIR_OP_ZERO_EXTEND: *folded = input[0]; return 1;
    case USIR_OP_SIGN_EXTEND: {
        unsigned bits = program->value_types[instruction->inputs[0] - 1].bits;
        uint64_t sign = UINT64_C(1) << (bits - 1);
        *folded = (((input[0] ^ sign) - sign) & mask);
        return 1;
    }
    case USIR_OP_IADD: *folded = (input[0] + input[1]) & mask; return 1;
    case USIR_OP_ISUB: *folded = (input[0] - input[1]) & mask; return 1;
    case USIR_OP_IMUL: *folded = (input[0] * input[1]) & mask; return 1;
    case USIR_OP_IAND: *folded = (input[0] & input[1]) & mask; return 1;
    case USIR_OP_IOR: *folded = (input[0] | input[1]) & mask; return 1;
    case USIR_OP_IXOR: *folded = (input[0] ^ input[1]) & mask; return 1;
    case USIR_OP_SHL:
        if (input[1] >= bits) return 0;
        *folded = (input[0] << input[1]) & mask;
        return 1;
    case USIR_OP_LSHR:
        if (input[1] >= bits) return 0;
        *folded = input[0] >> input[1];
        return 1;
    case USIR_OP_ASHR:
        if (input[1] >= bits) return 0;
        *folded = arithmetic_shift_right(input[0], input[1], bits);
        return 1;
    case USIR_OP_ICMP_EQ: *folded = input[0] == input[1]; return 1;
    case USIR_OP_ICMP_ULT: *folded = input[0] < input[1]; return 1;
    case USIR_OP_ICMP_SLT: {
        UsirType operand = instruction->type;
        (void)operand;
        return 0;
    }
    case USIR_OP_CARRY_ADD: {
        UsirType operand = instruction->type;
        (void)operand;
        return 0;
    }
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
        return 0;
    case USIR_OP_PARITY8: *folded = even_parity8(input[0]); return 1;
    case USIR_OP_CTZ: *folded = input[0] ? (uint64_t)__builtin_ctzll(input[0]) : 64; return 1;
    case USIR_OP_CLZ: *folded = input[0] ? (uint64_t)__builtin_clzll(input[0]) : 64; return 1;
    case USIR_OP_EXTRACT_BIT:
        *folded = (input[0] >> instruction->immediate) & 1;
        return 1;
    default:
        return 0;
    }
}

static int operand_bits(const UsirProgram *program,
                        const UsirInstruction *instruction,
                        unsigned *bits) {
    if (!instruction->input_count || !instruction->inputs[0]) return 0;
    UsirType type = program->value_types[instruction->inputs[0] - 1];
    if (type.kind != USIR_TYPE_INTEGER || type.lanes != 1 || !type.bits ||
        type.bits > 64)
        return 0;
    *bits = type.bits;
    return 1;
}

static int fold_flag_primitive(const UsirProgram *program,
                               const UsirInstruction *instruction,
                               const unsigned char *known,
                               const uint64_t *values, uint64_t *folded) {
    if (!all_inputs_known(instruction, known)) return 0;
    uint64_t input[USIR_MAX_INPUTS] = {
        values[instruction->inputs[0]], 0, 0, 0};
    for (unsigned index = 1; index < instruction->input_count; ++index)
        input[index] = values[instruction->inputs[index]];
    unsigned bits = 0;
    if (!operand_bits(program, instruction, &bits)) return 0;
    switch ((UsirOpcode)instruction->opcode) {
    case USIR_OP_ICMP_SLT:
        *folded = signed_less(input[0], input[1], bits);
        return 1;
    case USIR_OP_CARRY_ADD: {
        uint64_t mask = width_mask(bits);
        *folded = input[0] > mask - input[1];
        return 1;
    }
    case USIR_OP_OVERFLOW_ADD:
        *folded = ((~(input[0] ^ input[1]) & (input[0] ^ input[2])) >>
                   (bits - 1)) & 1;
        return 1;
    case USIR_OP_OVERFLOW_SUB:
        *folded = (((input[0] ^ input[1]) & (input[0] ^ input[2])) >>
                   (bits - 1)) & 1;
        return 1;
    case USIR_OP_AUX_CARRY:
        *folded = ((input[0] ^ input[1] ^ input[2]) >> 4) & 1;
        return 1;
    default:
        return 0;
    }
}

static void replace_with_constant(UsirInstruction *instruction,
                                  uint64_t value) {
    UsirValue result = instruction->result;
    UsirType type = instruction->type;
    memset(instruction, 0, sizeof *instruction);
    instruction->opcode = USIR_OP_CONSTANT;
    instruction->type = type;
    instruction->result = result;
    instruction->immediate = truncate_integer(value, type);
}

UsirStatus skr_usir_fold_constants(UsirProgram *program,
                                   SkrUsirOptimizeResult *result) {
    SkrUsirOptimizeResult local_result = {0};
    if (!result) result = &local_result;
    result->folded_instructions = 0;
    char error[192];
    UsirStatus status = pass_input(program, error, sizeof error);
    if (status != USIR_STATUS_OK) return status;

    unsigned char *known = calloc(program->value_count + 1, sizeof *known);
    uint64_t *values = calloc(program->value_count + 1, sizeof *values);
    if (!known || !values) {
        free(known);
        free(values);
        return USIR_STATUS_OUT_OF_MEMORY;
    }

    for (size_t index = 0; index < program->instruction_count; ++index) {
        UsirInstruction *instruction = &program->instructions[index];
        if (!instruction->result) continue;
        UsirValue result_id = instruction->result;
        if (instruction->opcode == USIR_OP_CONSTANT) {
            known[result_id] = 1;
            values[result_id] =
                truncate_integer(instruction->immediate, instruction->type);
            continue;
        }
        uint64_t folded = 0;
        int can_fold = fold_value(program, instruction, known, values, &folded);
        if (!can_fold)
            can_fold = fold_flag_primitive(program, instruction, known,
                                           values, &folded);
        if (!can_fold) continue;
        replace_with_constant(instruction, folded);
        known[result_id] = 1;
        values[result_id] =
            truncate_integer(folded, instruction->type);
        ++result->folded_instructions;
    }

    free(known);
    free(values);
    return USIR_STATUS_OK;
}

static int removable_value(UsirOpcode opcode) {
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
    case USIR_OP_EXTRACT_BIT:
    case USIR_OP_CTZ:
    case USIR_OP_CLZ:
        return 1;
    default:
        /* Preserve undefined flag reads, trapping shifts, loads and schema ops. */
        return 0;
    }
}

UsirStatus skr_usir_eliminate_dead_values(UsirProgram *program, size_t *removed) {
    if (removed) *removed = 0;
    UsirStatus status = pass_input(program, NULL, 0);
    if (status != USIR_STATUS_OK || !program->value_count) return status;

    UsirValue *live = calloc(program->value_count + 1, sizeof *live);
    if (!live) return USIR_STATUS_OUT_OF_MEMORY;
    for (size_t i = program->instruction_count; i; --i) {
        const UsirInstruction *insn = &program->instructions[i - 1];
        if (insn->result && !live[insn->result] &&
            removable_value((UsirOpcode)insn->opcode))
            continue;
        if (insn->result) live[insn->result] = 1;
        for (unsigned j = 0; j < insn->input_count; ++j)
            live[insn->inputs[j]] = 1;
    }

    size_t kept = 0;
    size_t value_count = 0;
    for (size_t i = 0; i < program->instruction_count; ++i) {
        UsirInstruction insn = program->instructions[i];
        if (insn.result) {
            if (!live[insn.result]) continue;
            UsirValue next_id = (UsirValue)++value_count;
            live[insn.result] = next_id;
            program->value_types[next_id - 1] = insn.type;
            insn.result = next_id;
        }
        for (unsigned j = 0; j < insn.input_count; ++j)
            insn.inputs[j] = live[insn.inputs[j]];
        program->instructions[kept++] = insn;
    }
    if (removed) *removed = program->instruction_count - kept;
    program->instruction_count = kept;
    program->value_count = value_count;
    free(live);
    return USIR_STATUS_OK;
}

/* A guest register read after the program itself wrote or read it needs no
 * second read. full[] names a value equal to the whole register, low[] one
 * equal to its low 32 bits. Nothing but these operations changes a register. */
UsirStatus skr_usir_forward_registers(UsirProgram *program, size_t *forwarded) {
    if (forwarded) *forwarded = 0;
    UsirStatus status = pass_input(program, NULL, 0);
    if (status != USIR_STATUS_OK || !program->value_count) return status;

    UsirValue *renamed = calloc((program->value_count + 1) * 2, sizeof *renamed);
    if (!renamed) return USIR_STATUS_OUT_OF_MEMORY;
    /* For a 64-bit value that widens a 32-bit one: the 32-bit one. */
    UsirValue *narrow = renamed + program->value_count + 1;
    UsirValue full[32] = {0}, low[32] = {0};
    size_t kept = 0, value_count = 0;
    for (size_t i = 0; i < program->instruction_count; ++i) {
        UsirInstruction insn = program->instructions[i];
        for (unsigned j = 0; j < insn.input_count; ++j)
            insn.inputs[j] = renamed[insn.inputs[j]];
        const unsigned reg = insn.auxiliary & 31u;
        if (insn.opcode == USIR_OP_GET_REGISTER) {
            const UsirValue held = insn.type.bits == 64 ? full[reg]
                                   : insn.type.bits == 32 ? low[reg] : 0;
            if (held) {
                renamed[insn.result] = held;
                continue;
            }
        }
        UsirValue source32 = 0;
        if (insn.opcode == USIR_OP_ZERO_EXTEND && insn.type.bits == 64 &&
            program->value_types[insn.inputs[0] - 1].bits == 32)
            source32 = insn.inputs[0];
        if (insn.result) {
            const UsirValue next = (UsirValue)++value_count;
            renamed[insn.result] = next;
            program->value_types[next - 1] = insn.type;
            insn.result = next;
            narrow[next] = source32;
        }
        if (insn.opcode == USIR_OP_GET_REGISTER) {
            if (insn.type.bits == 64) full[reg] = insn.result;
            else if (insn.type.bits == 32) low[reg] = insn.result;
        } else if (insn.opcode == USIR_OP_SET_REGISTER) {
            const UsirValue value = insn.inputs[0];
            const unsigned bits = program->value_types[value - 1].bits;
            full[reg] = bits == 64 ? value : 0;
            low[reg] = bits == 32 ? value : bits == 64 ? narrow[value] : 0;
        } else if (insn.opcode == USIR_OP_SET_REGISTER_SLICE) {
            full[reg] = low[reg] = 0;
        }
        program->instructions[kept++] = insn;
    }
    if (forwarded) *forwarded = program->instruction_count - kept;
    program->instruction_count = kept;
    program->value_count = value_count;
    free(renamed);
    return USIR_STATUS_OK;
}

/* The count of a shift is a constant below the width, so it cannot trap. */
static int shift_cannot_trap(const UsirProgram *program, size_t use) {
    const UsirInstruction *shift = &program->instructions[use];
    while (use--) {
        const UsirInstruction *definition = &program->instructions[use];
        if (definition->result == shift->inputs[1])
            return definition->opcode == USIR_OP_CONSTANT &&
                   definition->immediate < shift->type.bits;
    }
    return 0;
}

/* Whether this instruction cannot leave the program or raise, so that nothing
 * outside can see the registers or flags here. Anything not listed counts as
 * seeing all of them. */
static int blind_to_state(const UsirProgram *program, size_t index) {
    switch ((UsirOpcode)program->instructions[index].opcode) {
    case USIR_OP_CONSTANT: case USIR_OP_SEGMENT_BASE:
    case USIR_OP_ZERO_EXTEND: case USIR_OP_SIGN_EXTEND:
    case USIR_OP_IADD: case USIR_OP_ISUB: case USIR_OP_IMUL:
    case USIR_OP_UMULH: case USIR_OP_SMULH: case USIR_OP_UDIV: case USIR_OP_SDIV:
    case USIR_OP_IAND: case USIR_OP_IOR: case USIR_OP_IXOR:
    case USIR_OP_ICMP_EQ: case USIR_OP_ICMP_ULT: case USIR_OP_ICMP_SLT:
    case USIR_OP_SELECT: case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD: case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY: case USIR_OP_PARITY8: case USIR_OP_EXTRACT_BIT:
    case USIR_OP_CTZ: case USIR_OP_CLZ:
    case USIR_OP_XMM_OP: case USIR_OP_XMM_GET: case USIR_OP_XMM_SET:
        return 1;
    case USIR_OP_SHL: case USIR_OP_LSHR: case USIR_OP_ASHR:
        return shift_cannot_trap(program, index);
    default:
        return 0;
    }
}

UsirStatus skr_usir_eliminate_dead_state(UsirProgram *program, size_t *removed) {
    if (removed) *removed = 0;
    UsirStatus status = pass_input(program, NULL, 0);
    if (status != USIR_STATUS_OK) return status;

    /* Backwards: a flag or register is wanted until a whole write is passed. */
    uint32_t flags = ~0u, registers = ~0u;
    const size_t count = program->instruction_count;
    size_t first = count;
    for (size_t i = count; i; --i) {
        const UsirInstruction insn = program->instructions[i - 1];
        const uint32_t bit = UINT32_C(1) << (insn.auxiliary & 31u);
        switch ((UsirOpcode)insn.opcode) {
        case USIR_OP_SET_FLAG:
        case USIR_OP_UNDEFINE_FLAG:
            if (!(flags & bit)) continue;
            flags &= ~bit;
            break;
        case USIR_OP_SET_FLAG_IF:
        case USIR_OP_UNDEFINE_FLAG_IF:
            if (!(flags & bit)) continue;
            break;
        case USIR_OP_SET_REGISTER:
            if (!(registers & bit)) continue;
            registers &= ~bit;
            break;
        case USIR_OP_GET_REGISTER:
        case USIR_OP_GET_REGISTER_SLICE:
        case USIR_OP_SET_REGISTER_SLICE:
            registers |= bit;
            break;
        default:
            /* shift_cannot_trap looks only below i - 1, not yet overwritten.
             * A flag read can raise, so it sees everything too. */
            if (!blind_to_state(program, i - 1)) flags = registers = ~0u;
            break;
        }
        program->instructions[--first] = insn;
    }
    if (first) {
        memmove(program->instructions, program->instructions + first,
                (count - first) * sizeof *program->instructions);
        program->instruction_count = count - first;
    }
    if (removed) *removed = first;
    return USIR_STATUS_OK;
}

UsirStatus skr_usir_forward_flags(UsirProgram *program, size_t *forwarded) {
    if (forwarded) *forwarded = 0;
    UsirStatus status = pass_input(program, NULL, 0);
    if (status != USIR_STATUS_OK || !program->value_count) return status;

    UsirValue *renamed = calloc(program->value_count + 1, sizeof *renamed);
    if (!renamed) return USIR_STATUS_OUT_OF_MEMORY;
    UsirValue written[USIR_FLAG_COUNT] = {0};
    size_t kept = 0, value_count = 0;
    for (size_t i = 0; i < program->instruction_count; ++i) {
        UsirInstruction insn = program->instructions[i];
        for (unsigned j = 0; j < insn.input_count; ++j)
            insn.inputs[j] = renamed[insn.inputs[j]];
        switch ((UsirOpcode)insn.opcode) {
        case USIR_OP_SET_FLAG:
            written[insn.auxiliary] = insn.inputs[0];
            break;
        case USIR_OP_SET_FLAG_IF:
        case USIR_OP_UNDEFINE_FLAG:
        case USIR_OP_UNDEFINE_FLAG_IF:
            written[insn.auxiliary] = 0;
            break;
        case USIR_OP_GET_FLAG:
            if (written[insn.auxiliary]) {
                renamed[insn.result] = written[insn.auxiliary];
                continue;
            }
            break;
        default:
            break;
        }
        if (insn.result) {
            const UsirValue next = (UsirValue)++value_count;
            renamed[insn.result] = next;
            program->value_types[next - 1] = insn.type;
            insn.result = next;
        }
        program->instructions[kept++] = insn;
    }
    if (forwarded) *forwarded = program->instruction_count - kept;
    program->instruction_count = kept;
    program->value_count = value_count;
    free(renamed);
    return USIR_STATUS_OK;
}
