/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/neural_source.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NO_INDEX ((size_t)-1)

typedef struct Sha256 {
    uint32_t state[8];
    uint64_t byte_count;
    uint8_t block[64];
    size_t block_size;
} Sha256;

static uint32_t rotate_right(uint32_t value, unsigned count) {
    return (value >> count) | (value << (32u - count));
}

static uint32_t load_be32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] << 24 |
           (uint32_t)bytes[1] << 16 |
           (uint32_t)bytes[2] << 8 |
           (uint32_t)bytes[3];
}

static void store_be32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

static void sha256_block(Sha256 *sha, const uint8_t block[64]) {
    static const uint32_t constants[64] = {
        UINT32_C(0x428a2f98), UINT32_C(0x71374491), UINT32_C(0xb5c0fbcf), UINT32_C(0xe9b5dba5),
        UINT32_C(0x3956c25b), UINT32_C(0x59f111f1), UINT32_C(0x923f82a4), UINT32_C(0xab1c5ed5),
        UINT32_C(0xd807aa98), UINT32_C(0x12835b01), UINT32_C(0x243185be), UINT32_C(0x550c7dc3),
        UINT32_C(0x72be5d74), UINT32_C(0x80deb1fe), UINT32_C(0x9bdc06a7), UINT32_C(0xc19bf174),
        UINT32_C(0xe49b69c1), UINT32_C(0xefbe4786), UINT32_C(0x0fc19dc6), UINT32_C(0x240ca1cc),
        UINT32_C(0x2de92c6f), UINT32_C(0x4a7484aa), UINT32_C(0x5cb0a9dc), UINT32_C(0x76f988da),
        UINT32_C(0x983e5152), UINT32_C(0xa831c66d), UINT32_C(0xb00327c8), UINT32_C(0xbf597fc7),
        UINT32_C(0xc6e00bf3), UINT32_C(0xd5a79147), UINT32_C(0x06ca6351), UINT32_C(0x14292967),
        UINT32_C(0x27b70a85), UINT32_C(0x2e1b2138), UINT32_C(0x4d2c6dfc), UINT32_C(0x53380d13),
        UINT32_C(0x650a7354), UINT32_C(0x766a0abb), UINT32_C(0x81c2c92e), UINT32_C(0x92722c85),
        UINT32_C(0xa2bfe8a1), UINT32_C(0xa81a664b), UINT32_C(0xc24b8b70), UINT32_C(0xc76c51a3),
        UINT32_C(0xd192e819), UINT32_C(0xd6990624), UINT32_C(0xf40e3585), UINT32_C(0x106aa070),
        UINT32_C(0x19a4c116), UINT32_C(0x1e376c08), UINT32_C(0x2748774c), UINT32_C(0x34b0bcb5),
        UINT32_C(0x391c0cb3), UINT32_C(0x4ed8aa4a), UINT32_C(0x5b9cca4f), UINT32_C(0x682e6ff3),
        UINT32_C(0x748f82ee), UINT32_C(0x78a5636f), UINT32_C(0x84c87814), UINT32_C(0x8cc70208),
        UINT32_C(0x90befffa), UINT32_C(0xa4506ceb), UINT32_C(0xbef9a3f7), UINT32_C(0xc67178f2)
    };
    uint32_t words[64];
    for (unsigned index = 0; index < 16; ++index)
        words[index] = load_be32(block + index * 4u);
    for (unsigned index = 16; index < 64; ++index) {
        const uint32_t left = words[index - 15];
        const uint32_t right = words[index - 2];
        const uint32_t sigma0 = rotate_right(left, 7) ^
                                rotate_right(left, 18) ^ (left >> 3);
        const uint32_t sigma1 = rotate_right(right, 17) ^
                                rotate_right(right, 19) ^ (right >> 10);
        words[index] = words[index - 16] + sigma0 + words[index - 7] + sigma1;
    }

    uint32_t a = sha->state[0];
    uint32_t b = sha->state[1];
    uint32_t c = sha->state[2];
    uint32_t d = sha->state[3];
    uint32_t e = sha->state[4];
    uint32_t f = sha->state[5];
    uint32_t g = sha->state[6];
    uint32_t h = sha->state[7];
    for (unsigned index = 0; index < 64; ++index) {
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t sum0 = rotate_right(a, 2) ^
                              rotate_right(a, 13) ^ rotate_right(a, 22);
        const uint32_t sum1 = rotate_right(e, 6) ^
                              rotate_right(e, 11) ^ rotate_right(e, 25);
        const uint32_t temporary1 = h + sum1 + choose + constants[index] +
                                    words[index];
        const uint32_t temporary2 = sum0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + temporary1;
        d = c;
        c = b;
        b = a;
        a = temporary1 + temporary2;
    }
    sha->state[0] += a;
    sha->state[1] += b;
    sha->state[2] += c;
    sha->state[3] += d;
    sha->state[4] += e;
    sha->state[5] += f;
    sha->state[6] += g;
    sha->state[7] += h;
}

static void sha256_init(Sha256 *sha) {
    static const uint32_t initial[8] = {
        UINT32_C(0x6a09e667), UINT32_C(0xbb67ae85),
        UINT32_C(0x3c6ef372), UINT32_C(0xa54ff53a),
        UINT32_C(0x510e527f), UINT32_C(0x9b05688c),
        UINT32_C(0x1f83d9ab), UINT32_C(0x5be0cd19)
    };
    memset(sha, 0, sizeof *sha);
    for (unsigned index = 0; index < 8; ++index)
        sha->state[index] = initial[index];
}

static void sha256_update(Sha256 *sha, const uint8_t *bytes, size_t size) {
    sha->byte_count += size;
    while (size) {
        size_t available = sizeof sha->block - sha->block_size;
        size_t take = size < available ? size : available;
        memcpy(sha->block + sha->block_size, bytes, take);
        sha->block_size += take;
        bytes += take;
        size -= take;
        if (sha->block_size == sizeof sha->block) {
            sha256_block(sha, sha->block);
            sha->block_size = 0;
        }
    }
}

static void sha256_finish(Sha256 *sha,
                          uint8_t digest[SKR_NEURAL_SOURCE_DIGEST_SIZE]) {
    const uint64_t bit_count = sha->byte_count * UINT64_C(8);
    sha->block[sha->block_size++] = 0x80;
    if (sha->block_size > 56) {
        memset(sha->block + sha->block_size, 0,
               sizeof sha->block - sha->block_size);
        sha256_block(sha, sha->block);
        sha->block_size = 0;
    }
    memset(sha->block + sha->block_size, 0, 56 - sha->block_size);
    for (unsigned index = 0; index < 8; ++index)
        sha->block[56 + index] = (uint8_t)(bit_count >> (56u - index * 8u));
    sha256_block(sha, sha->block);
    for (unsigned index = 0; index < 8; ++index)
        store_be32(digest + index * 4u, sha->state[index]);
}

static void source_digest(const uint8_t *bytes, size_t size,
                          uint8_t digest[SKR_NEURAL_SOURCE_DIGEST_SIZE]) {
    Sha256 sha;
    sha256_init(&sha);
    sha256_update(&sha, bytes, size);
    sha256_finish(&sha, digest);
}

static void digest_u8(Sha256 *sha, uint8_t value) {
    sha256_update(sha, &value, 1);
}

static void digest_u16(Sha256 *sha, uint16_t value) {
    const uint8_t bytes[2] = {
        (uint8_t)(value >> 8), (uint8_t)value
    };
    sha256_update(sha, bytes, sizeof bytes);
}

static void digest_u32(Sha256 *sha, uint32_t value) {
    uint8_t bytes[4];
    store_be32(bytes, value);
    sha256_update(sha, bytes, sizeof bytes);
}

static void digest_u64(Sha256 *sha, uint64_t value) {
    uint8_t bytes[8];
    for (unsigned index = 0; index < sizeof bytes; ++index)
        bytes[index] = (uint8_t)(value >> (56u - index * 8u));
    sha256_update(sha, bytes, sizeof bytes);
}

static void digest_type(Sha256 *sha, UsirType type) {
    digest_u16(sha, type.bits);
    digest_u16(sha, type.lanes);
    digest_u8(sha, type.kind);
    digest_u8(sha, type.address_space);
}

static void canonical_usir_digest(
    const UsirProgram *program,
    uint8_t digest[SKR_NEURAL_SOURCE_DIGEST_SIZE]) {
    /* Explicit bytes avoid dependence on the compiler's execution charset. */
    static const uint8_t domain[] = {
        0x53, 0x4b, 0x52, 0x49, 0x4c, 0x4c, 0x45, 0x58, 0x00,
        0x4e, 0x45, 0x55, 0x52, 0x41, 0x4c, 0x2d, 0x53, 0x4f,
        0x55, 0x52, 0x43, 0x45, 0x00, 0x55, 0x53, 0x49, 0x52,
        0x2d, 0x44, 0x49, 0x47, 0x45, 0x53, 0x54
    };
    Sha256 sha;
    sha256_init(&sha);
    sha256_update(&sha, domain, sizeof domain);
    digest_u32(&sha, SKR_NEURAL_SOURCE_USIR_DIGEST_SCHEMA_VERSION);
    digest_u64(&sha, (uint64_t)program->instruction_count);
    digest_u64(&sha, (uint64_t)program->value_count);

    /* Schema section 0x49 ('I'): canonical instruction records. */
    digest_u8(&sha, UINT8_C(0x49));
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        digest_u16(&sha, instruction->opcode);
        digest_u8(&sha, instruction->input_count);
        digest_type(&sha, instruction->type);
        digest_u32(&sha, instruction->result);
        for (unsigned input = 0; input < instruction->input_count; ++input)
            digest_u32(&sha, instruction->inputs[input]);
        digest_u64(&sha, instruction->immediate);
        digest_u32(&sha, instruction->auxiliary);
    }

    /* Schema section 0x56 ('V'): canonical SSA value-type records. */
    digest_u8(&sha, UINT8_C(0x56));
    for (size_t index = 0; index < program->value_count; ++index)
        digest_type(&sha, program->value_types[index]);
    sha256_finish(&sha, digest);
}

static void result_init(SkrNeuralSourceResult *result) {
    memset(result, 0, sizeof *result);
    result->stop_offset = NO_INDEX;
    result->failing_instruction = NO_INDEX;
    result->mismatch_index = NO_INDEX;
}

static SkrNeuralSourceStatus fail_status(SkrNeuralSourceResult *result,
                                         SkrNeuralSourceStatus status,
                                         size_t instruction,
                                         const char *format, ...) {
    result->status = status;
    result->failing_instruction = instruction;
    if (format) {
        va_list arguments;
        va_start(arguments, format);
        (void)vsnprintf(result->error, sizeof result->error, format, arguments);
        va_end(arguments);
    }
    return status;
}

static SkrNeuralSourceStatus defer(SkrNeuralSourceResult *result,
                                   SkrNeuralSourceDeferredReason reason,
                                   size_t instruction,
                                   const char *format, ...) {
    result->status = SKR_NEURAL_SOURCE_DEFERRED;
    result->deferred_reason = reason;
    result->failing_instruction = instruction;
    if (format) {
        va_list arguments;
        va_start(arguments, format);
        (void)vsnprintf(result->error, sizeof result->error, format, arguments);
        va_end(arguments);
    }
    return SKR_NEURAL_SOURCE_DEFERRED;
}

static int integer_type(UsirType type, unsigned bits) {
    return type.kind == USIR_TYPE_INTEGER && type.bits == bits &&
           type.lanes == 1 && type.address_space == 0;
}

static UsirType value_type(const UsirProgram *program, UsirValue value) {
    if (!value || value > program->value_count) return usir_type_void();
    return program->value_types[value - 1];
}

static int arithmetic_opcode(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_SHL:
    case USIR_OP_LSHR:
    case USIR_OP_ASHR:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_ICMP_SLT:
    case USIR_OP_SELECT:
    case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
        return 1;
    default:
        return 0;
    }
}

static SkrNeuralSourceStatus preflight_usir(const UsirProgram *program,
                                             SkrNeuralSourceResult *result) {
    uint16_t defined_by_block = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        if (opcode == USIR_OP_GET_FLAG &&
            (instruction->auxiliary >= USIR_FLAG_COUNT ||
             !(defined_by_block & (uint16_t)(1u << instruction->auxiliary))))
            return defer(result, SKR_NEURAL_SOURCE_DEFER_INPUT_FLAG, index,
                         "instruction %zu reads an architectural input flag",
                         index);
        if ((opcode == USIR_OP_SET_FLAG || opcode == USIR_OP_UNDEFINE_FLAG) &&
            instruction->auxiliary < USIR_FLAG_COUNT)
            defined_by_block |= (uint16_t)(1u << instruction->auxiliary);
    }
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        if (opcode == USIR_OP_GET_REGISTER_SLICE ||
            opcode == USIR_OP_SET_REGISTER_SLICE ||
            (opcode == USIR_OP_GET_REGISTER &&
             !integer_type(instruction->type, 64)) ||
            (opcode == USIR_OP_SET_REGISTER &&
             (instruction->input_count != 1 ||
              !integer_type(value_type(program, instruction->inputs[0]), 64))))
            return defer(result, SKR_NEURAL_SOURCE_DEFER_NARROW_REGISTER,
                         index, "instruction %zu has a narrow register effect",
                         index);
        if (opcode == USIR_OP_LOAD || opcode == USIR_OP_STORE ||
            opcode == USIR_OP_ATOMIC_RMW || opcode == USIR_OP_FENCE)
            return defer(result, SKR_NEURAL_SOURCE_DEFER_MEMORY, index,
                         "instruction %zu has a memory effect", index);
        if (opcode == USIR_OP_DISPATCH_IF || opcode == USIR_OP_RETURN ||
            opcode == USIR_OP_RAISE)
            return defer(result, SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW, index,
                         "instruction %zu has a non-sequential control effect",
                         index);
        if (arithmetic_opcode(opcode))
            return defer(result, SKR_NEURAL_SOURCE_DEFER_ARITHMETIC, index,
                         "instruction %zu uses arithmetic opcode %s", index,
                         usir_opcode_name(opcode));
    }
    return SKR_NEURAL_SOURCE_OK;
}

typedef enum DataKind {
    DATA_NONE = 0,
    DATA_NODE,
    DATA_ZERO,
    DATA_ONES,
    DATA_OTHER_CONSTANT
} DataKind;

typedef struct DataSemantic {
    uint8_t kind;
    uint8_t node;
    uint64_t constant;
} DataSemantic;

typedef enum BooleanKind {
    BOOLEAN_NONE = 0,
    BOOLEAN_ZERO,
    BOOLEAN_ONE,
    BOOLEAN_ZERO_RESULT,
    BOOLEAN_SIGN_RESULT,
    BOOLEAN_PARITY_RESULT,
    BOOLEAN_UNDEFINED
} BooleanKind;

typedef struct BooleanSemantic {
    uint8_t kind;
    DataSemantic data;
} BooleanSemantic;

typedef struct Analysis {
    const UsirProgram *program;
    SkrNeuralSourceCertificate *certificate;
    SkrNeuralSourceResult *result;
    DataSemantic *data;
    BooleanSemantic *boolean;
    DataSemantic registers[32];
    BooleanSemantic flags[USIR_FLAG_COUNT];
    int zero_node;
    int ones_node;
    unsigned dispatch_count;
} Analysis;

static SkrNeuralSourceStatus append_node(Analysis *analysis,
                                         SkrNeuralNodeOpcode opcode,
                                         unsigned first, unsigned second,
                                         uint8_t *node) {
    SkrNeuralSourceCertificate *certificate = analysis->certificate;
    if (certificate->node_count >= SKR_NEURAL_MAX_NODES)
        return defer(analysis->result, SKR_NEURAL_SOURCE_DEFER_NODE_LIMIT,
                     analysis->result->failing_instruction,
                     "source graph exceeds %u nodes", SKR_NEURAL_MAX_NODES);
    const uint16_t index = certificate->node_count++;
    certificate->nodes[index].opcode = (uint8_t)opcode;
    certificate->nodes[index].first = (uint8_t)first;
    certificate->nodes[index].second = (uint8_t)second;
    certificate->nodes[index].reserved = 0;
    if (opcode == SKR_NEURAL_NODE_IAND ||
        opcode == SKR_NEURAL_NODE_IOR || opcode == SKR_NEURAL_NODE_IXOR)
        ++certificate->direct_cost;
    *node = (uint8_t)index;
    return SKR_NEURAL_SOURCE_OK;
}

static SkrNeuralSourceStatus materialize(Analysis *analysis,
                                         DataSemantic semantic,
                                         uint8_t *node) {
    if (semantic.kind == DATA_NODE) {
        *node = semantic.node;
        return SKR_NEURAL_SOURCE_OK;
    }
    int *cached = NULL;
    SkrNeuralNodeOpcode opcode = SKR_NEURAL_NODE_INVALID;
    if (semantic.kind == DATA_ZERO) {
        cached = &analysis->zero_node;
        opcode = SKR_NEURAL_NODE_CONST_ZERO;
    } else if (semantic.kind == DATA_ONES) {
        cached = &analysis->ones_node;
        opcode = SKR_NEURAL_NODE_CONST_ONES;
    } else {
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE,
                     analysis->result->failing_instruction,
                     "value is outside the bitwise zero/ones DAG");
    }
    if (*cached >= 0) {
        *node = (uint8_t)*cached;
        return SKR_NEURAL_SOURCE_OK;
    }
    SkrNeuralSourceStatus status = append_node(analysis, opcode, 0, 0, node);
    if (status == SKR_NEURAL_SOURCE_OK) *cached = *node;
    return status;
}

static SkrNeuralSourceStatus initial_register(Analysis *analysis,
                                               unsigned reg,
                                               DataSemantic *semantic) {
    SkrNeuralSourceCertificate *certificate = analysis->certificate;
    if (certificate->input_count >= SKR_NEURAL_MAX_INPUTS)
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_INPUT_LIMIT,
                     analysis->result->failing_instruction,
                     "source depends on more than %u initial registers",
                     SKR_NEURAL_MAX_INPUTS);
    uint8_t node = 0;
    const unsigned input = certificate->input_count;
    SkrNeuralSourceStatus status = append_node(
        analysis, SKR_NEURAL_NODE_INPUT, input, 0, &node);
    if (status != SKR_NEURAL_SOURCE_OK) return status;
    certificate->input_registers[input] = (uint8_t)reg;
    ++certificate->input_count;
    certificate->register_dependency_mask |= UINT32_C(1) << reg;
    semantic->kind = DATA_NODE;
    semantic->node = node;
    semantic->constant = 0;
    return SKR_NEURAL_SOURCE_OK;
}

static int data_is_zero(DataSemantic semantic) {
    return semantic.kind == DATA_ZERO ||
           (semantic.kind == DATA_OTHER_CONSTANT && !semantic.constant);
}

static int data_constant(DataSemantic semantic, uint64_t *value) {
    if (semantic.kind == DATA_ZERO) {
        *value = 0;
        return 1;
    }
    if (semantic.kind == DATA_ONES) {
        *value = UINT64_MAX;
        return 1;
    }
    if (semantic.kind == DATA_OTHER_CONSTANT) {
        *value = semantic.constant;
        return 1;
    }
    return 0;
}

static SkrNeuralSourceStatus analyze_instruction(Analysis *analysis,
                                                  size_t index) {
    const UsirInstruction *instruction =
        &analysis->program->instructions[index];
    const UsirOpcode opcode = (UsirOpcode)instruction->opcode;
    analysis->result->failing_instruction = index;

    if (opcode == USIR_OP_CONSTANT) {
        if (integer_type(instruction->type, 64)) {
            DataSemantic semantic = {DATA_OTHER_CONSTANT, 0,
                                     instruction->immediate};
            if (!instruction->immediate) semantic.kind = DATA_ZERO;
            if (instruction->immediate == UINT64_MAX)
                semantic.kind = DATA_ONES;
            analysis->data[instruction->result] = semantic;
            return SKR_NEURAL_SOURCE_OK;
        }
        if (integer_type(instruction->type, 1)) {
            if (instruction->immediate > 1)
                return defer(analysis->result,
                             SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE,
                             index, "i1 constant is not canonical");
            analysis->boolean[instruction->result].kind =
                instruction->immediate ? BOOLEAN_ONE : BOOLEAN_ZERO;
            return SKR_NEURAL_SOURCE_OK;
        }
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE, index,
                     "constant width is outside the admitted slice");
    }

    if (opcode == USIR_OP_GET_REGISTER) {
        const unsigned reg = instruction->auxiliary;
        if (reg >= 32)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE, index,
                         "register index is out of range");
        if (analysis->registers[reg].kind == DATA_NONE) {
            SkrNeuralSourceStatus status = initial_register(
                analysis, reg, &analysis->registers[reg]);
            if (status != SKR_NEURAL_SOURCE_OK) return status;
        }
        analysis->data[instruction->result] = analysis->registers[reg];
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_SET_REGISTER) {
        const unsigned reg = instruction->auxiliary;
        if (reg >= 32 || instruction->input_count != 1 ||
            analysis->data[instruction->inputs[0]].kind == DATA_NONE)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE, index,
                         "register write has unsupported dataflow");
        analysis->registers[reg] = analysis->data[instruction->inputs[0]];
        analysis->certificate->register_effect_mask |= UINT32_C(1) << reg;
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_IAND || opcode == USIR_OP_IOR ||
        opcode == USIR_OP_IXOR) {
        if (!integer_type(instruction->type, 64) ||
            instruction->input_count != 2)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE, index,
                         "bitwise operation is not a binary i64 operation");
        uint8_t left = 0;
        uint8_t right = 0;
        SkrNeuralSourceStatus status = materialize(
            analysis, analysis->data[instruction->inputs[0]], &left);
        if (status != SKR_NEURAL_SOURCE_OK) return status;
        status = materialize(analysis,
                             analysis->data[instruction->inputs[1]], &right);
        if (status != SKR_NEURAL_SOURCE_OK) return status;
        const SkrNeuralNodeOpcode node_opcode =
            opcode == USIR_OP_IAND ? SKR_NEURAL_NODE_IAND :
            opcode == USIR_OP_IOR ? SKR_NEURAL_NODE_IOR :
                                    SKR_NEURAL_NODE_IXOR;
        uint8_t node = 0;
        status = append_node(analysis, node_opcode, left, right, &node);
        if (status != SKR_NEURAL_SOURCE_OK) return status;
        analysis->data[instruction->result].kind = DATA_NODE;
        analysis->data[instruction->result].node = node;
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_ICMP_EQ) {
        if (!integer_type(instruction->type, 1) ||
            instruction->input_count != 2)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                         "flag equality has an unexpected shape");
        const DataSemantic left = analysis->data[instruction->inputs[0]];
        const DataSemantic right = analysis->data[instruction->inputs[1]];
        DataSemantic compared = {0, 0, 0};
        if (data_is_zero(right)) compared = left;
        else if (data_is_zero(left)) compared = right;
        else
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                         "only result-equals-zero may define a logical flag");
        if (compared.kind == DATA_NONE)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                         "zero flag has unsupported dataflow");
        analysis->boolean[instruction->result].kind = BOOLEAN_ZERO_RESULT;
        analysis->boolean[instruction->result].data = compared;
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_EXTRACT_BIT || opcode == USIR_OP_PARITY8) {
        if (!integer_type(instruction->type, 1) ||
            instruction->input_count != 1 ||
            analysis->data[instruction->inputs[0]].kind == DATA_NONE ||
            (opcode == USIR_OP_EXTRACT_BIT && instruction->immediate != 63))
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                         "logical flag primitive has an unexpected shape");
        analysis->boolean[instruction->result].kind =
            opcode == USIR_OP_EXTRACT_BIT ? BOOLEAN_SIGN_RESULT :
                                            BOOLEAN_PARITY_RESULT;
        analysis->boolean[instruction->result].data =
            analysis->data[instruction->inputs[0]];
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_SET_FLAG) {
        const unsigned flag = instruction->auxiliary;
        if (flag >= USIR_FLAG_COUNT || instruction->input_count != 1 ||
            analysis->boolean[instruction->inputs[0]].kind == BOOLEAN_NONE)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                         "flag write has unsupported dataflow");
        analysis->flags[flag] = analysis->boolean[instruction->inputs[0]];
        analysis->certificate->flag_effect_mask |= (uint16_t)(1u << flag);
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_UNDEFINE_FLAG) {
        const unsigned flag = instruction->auxiliary;
        if (flag >= USIR_FLAG_COUNT)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                         "undefined flag index is out of range");
        analysis->flags[flag] = (BooleanSemantic){BOOLEAN_UNDEFINED, {0, 0, 0}};
        analysis->certificate->flag_effect_mask |= (uint16_t)(1u << flag);
        return SKR_NEURAL_SOURCE_OK;
    }

    if (opcode == USIR_OP_SET_FLAG_IF || opcode == USIR_OP_UNDEFINE_FLAG_IF)
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT, index,
                     "conditional flag effects are not admitted");

    if (opcode == USIR_OP_DISPATCH) {
        uint64_t target = 0;
        ++analysis->dispatch_count;
        if (instruction->input_count != 1 ||
            !data_constant(analysis->data[instruction->inputs[0]], &target) ||
            target != analysis->certificate->next_pc ||
            index + 1 != analysis->program->instruction_count)
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW, index,
                         "dispatch is not the final sequential next_pc");
        return SKR_NEURAL_SOURCE_OK;
    }

    return defer(analysis->result,
                 SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE, index,
                 "USIR opcode %s is outside the admitted source slice",
                 usir_opcode_name(opcode));
}

static unsigned popcount32(uint32_t value) {
    unsigned count = 0;
    while (value) {
        count += value & 1u;
        value >>= 1;
    }
    return count;
}

static unsigned first_set32(uint32_t value) {
    unsigned index = 0;
    while (!(value & 1u)) {
        ++index;
        value >>= 1;
    }
    return index;
}

static int semantic_is_node(DataSemantic semantic, uint8_t node) {
    return semantic.kind == DATA_NODE && semantic.node == node;
}

static int final_flags_are_logical(const Analysis *analysis,
                                   uint8_t output_node) {
    const BooleanSemantic *flags = analysis->flags;
    return flags[USIR_FLAG_CARRY].kind == BOOLEAN_ZERO &&
           flags[USIR_FLAG_OVERFLOW].kind == BOOLEAN_ZERO &&
           flags[USIR_FLAG_AUXILIARY].kind == BOOLEAN_UNDEFINED &&
           flags[USIR_FLAG_ZERO].kind == BOOLEAN_ZERO_RESULT &&
           semantic_is_node(flags[USIR_FLAG_ZERO].data, output_node) &&
           flags[USIR_FLAG_SIGN].kind == BOOLEAN_SIGN_RESULT &&
           semantic_is_node(flags[USIR_FLAG_SIGN].data, output_node) &&
           flags[USIR_FLAG_PARITY].kind == BOOLEAN_PARITY_RESULT &&
           semantic_is_node(flags[USIR_FLAG_PARITY].data, output_node);
}

static unsigned bitwise_value(unsigned opcode, unsigned left,
                              unsigned right) {
    if (opcode == SKR_NEURAL_NODE_IAND) return left & right;
    if (opcode == SKR_NEURAL_NODE_IOR) return left | right;
    return left ^ right;
}

static SkrNeuralSourceStatus finish_graph(Analysis *analysis) {
    SkrNeuralSourceCertificate *certificate = analysis->certificate;
    if (analysis->dispatch_count != 1)
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW,
                     analysis->result->failing_instruction,
                     "source does not have exactly one sequential dispatch");
    if (popcount32(certificate->register_effect_mask) != 1)
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_MULTIPLE_OUTPUTS,
                     analysis->result->failing_instruction,
                     "source must affect exactly one register");

    const unsigned output_register =
        first_set32(certificate->register_effect_mask);
    uint8_t output_node = 0;
    SkrNeuralSourceStatus status = materialize(
        analysis, analysis->registers[output_register], &output_node);
    if (status != SKR_NEURAL_SOURCE_OK) return status;
    certificate->output_register = (uint8_t)output_register;
    certificate->output_node = output_node;

    const uint16_t logical_flags =
        (uint16_t)((1u << USIR_FLAG_CARRY) |
                   (1u << USIR_FLAG_PARITY) |
                   (1u << USIR_FLAG_AUXILIARY) |
                   (1u << USIR_FLAG_ZERO) |
                   (1u << USIR_FLAG_SIGN) |
                   (1u << USIR_FLAG_OVERFLOW));
    if (certificate->flag_dependency_mask ||
        certificate->flag_effect_mask != logical_flags ||
        !final_flags_are_logical(analysis, output_node))
        return defer(analysis->result,
                     SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT,
                     analysis->result->failing_instruction,
                     "final flags are not the structural x86 logical-result flags");
    certificate->flag_undefined_mask =
        (uint16_t)(1u << USIR_FLAG_AUXILIARY);
    if (!certificate->input_count)
        return defer(analysis->result, SKR_NEURAL_SOURCE_DEFER_NO_INPUTS,
                     analysis->result->failing_instruction,
                     "source graph has no architectural register inputs");

    uint8_t reachable[SKR_NEURAL_MAX_NODES] = {0};
    reachable[output_node] = 1;
    for (size_t cursor = certificate->node_count; cursor-- > 0;) {
        if (!reachable[cursor]) continue;
        const SkrNeuralNode *node = &certificate->nodes[cursor];
        if (node->opcode == SKR_NEURAL_NODE_IAND ||
            node->opcode == SKR_NEURAL_NODE_IOR ||
            node->opcode == SKR_NEURAL_NODE_IXOR) {
            reachable[node->first] = 1;
            reachable[node->second] = 1;
        }
    }
    for (size_t index = 0; index < certificate->node_count; ++index)
        if (!reachable[index])
            return defer(analysis->result,
                         SKR_NEURAL_SOURCE_DEFER_DEAD_GRAPH,
                         analysis->result->failing_instruction,
                         "source graph node %zu is not an output dependency",
                         index);

    const unsigned rows = 1u << certificate->input_count;
    uint64_t truth = 0;
    for (unsigned row = 0; row < rows; ++row) {
        unsigned values[SKR_NEURAL_MAX_NODES] = {0};
        for (size_t index = 0; index < certificate->node_count; ++index) {
            const SkrNeuralNode *node = &certificate->nodes[index];
            if (node->opcode == SKR_NEURAL_NODE_INPUT)
                values[index] = (row >> node->first) & 1u;
            else if (node->opcode == SKR_NEURAL_NODE_CONST_ZERO)
                values[index] = 0;
            else if (node->opcode == SKR_NEURAL_NODE_CONST_ONES)
                values[index] = 1;
            else
                values[index] = bitwise_value(node->opcode,
                                              values[node->first],
                                              values[node->second]);
        }
        truth |= (uint64_t)values[output_node] << row;
    }
    certificate->truth_table = truth;
    certificate->width = 64;
    certificate->flag_policy = SKR_NEURAL_FLAGS_X86_LOGICAL;
    return SKR_NEURAL_SOURCE_OK;
}

static SkrNeuralSourceStatus analyze_program(
    const UsirProgram *program, SkrNeuralSourceCertificate *certificate,
    SkrNeuralSourceResult *result) {
    Analysis analysis;
    memset(&analysis, 0, sizeof analysis);
    analysis.program = program;
    analysis.certificate = certificate;
    analysis.result = result;
    analysis.zero_node = -1;
    analysis.ones_node = -1;
    analysis.data = calloc(program->value_count + 1, sizeof *analysis.data);
    analysis.boolean = calloc(program->value_count + 1,
                              sizeof *analysis.boolean);
    if (!analysis.data || !analysis.boolean) {
        free(analysis.boolean);
        free(analysis.data);
        result->lift_status = USIR_STATUS_OUT_OF_MEMORY;
        return fail_status(result, SKR_NEURAL_SOURCE_LIFT_ERROR, NO_INDEX,
                           "out of memory while deriving source dataflow");
    }

    SkrNeuralSourceStatus status = SKR_NEURAL_SOURCE_OK;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        status = analyze_instruction(&analysis, index);
        if (status != SKR_NEURAL_SOURCE_OK) break;
    }
    if (status == SKR_NEURAL_SOURCE_OK) status = finish_graph(&analysis);
    free(analysis.boolean);
    free(analysis.data);
    return status;
}

SkrNeuralSourceStatus skr_neural_source_certify_x64(
    const uint8_t *bytes, size_t byte_count, uint64_t guest_pc,
    SkrNeuralSourceCertificate *certificate,
    SkrNeuralSourceResult *result) {
    SkrNeuralSourceResult local_result;
    if (!result) result = &local_result;
    result_init(result);
    if (!bytes || !byte_count || !certificate || byte_count > UINT32_MAX ||
        (uint64_t)byte_count > UINT64_MAX - guest_pc)
        return fail_status(result, SKR_NEURAL_SOURCE_INVALID_ARGUMENT,
                           NO_INDEX,
                           "bytes, nonzero bounded nonwrapping size, and certificate are required");

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    memset(&lift, 0, sizeof lift);
    const UsirStatus lift_status = skr_x64_lift_block(
        bytes, byte_count, guest_pc, &program, &lift);
    result->lift_status = lift_status;
    result->lift_end = lift.end;
    result->bytes_consumed = lift.bytes_consumed;
    result->stop_offset = lift.stop_offset;
    result->needs_more = lift.needs_more;

    SkrNeuralSourceStatus status = SKR_NEURAL_SOURCE_OK;
    if (lift.needs_more) {
        status = defer(result, SKR_NEURAL_SOURCE_DEFER_INCOMPLETE_INPUT,
                       NO_INDEX,
                       "x86 input ends inside an instruction at byte %zu",
                       lift.stop_offset);
    } else if (lift.end == SKR_X64_LIFT_MEMORY_BOUNDARY ||
               lift.end == SKR_X64_LIFT_MEMORY_INSTRUCTION) {
        status = defer(result, SKR_NEURAL_SOURCE_DEFER_MEMORY,
                       NO_INDEX,
                       "x86 block reaches a memory instruction at byte %zu",
                       lift.stop_offset);
    } else if (lift.end == SKR_X64_LIFT_DIRECT_BRANCH ||
               lift.end == SKR_X64_LIFT_CONDITIONAL_BRANCH ||
               lift.end == SKR_X64_LIFT_RETURN) {
        status = defer(result, SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW,
                       NO_INDEX,
                       "x86 block has a control-flow boundary at byte %zu",
                       lift.stop_offset);
    } else if (lift.end == SKR_X64_LIFT_INSTRUCTION_LIMIT) {
        status = defer(result, SKR_NEURAL_SOURCE_DEFER_INSTRUCTION_LIMIT,
                       NO_INDEX,
                       "x86 block exceeds the lift instruction limit");
    } else if (lift_status != USIR_STATUS_OK ||
               lift.status != USIR_STATUS_OK) {
        if (lift_status == USIR_STATUS_UNSUPPORTED ||
            lift.status == USIR_STATUS_UNSUPPORTED)
            status = defer(
                result, SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT,
                NO_INDEX,
                "x86 lift did not admit the complete source byte string");
        else
            status = fail_status(result, SKR_NEURAL_SOURCE_LIFT_ERROR,
                                 NO_INDEX, "x86 lift failed: %s",
                                 usir_status_name(lift_status));
    } else if (lift.end == SKR_X64_LIFT_UNSUPPORTED ||
               lift.bytes_consumed != byte_count) {
        status = defer(result, SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT,
                       NO_INDEX,
                       "x86 lift did not consume the exact source byte string");
    } else if (lift.end != SKR_X64_LIFT_INPUT_END || lift.needs_more ||
               lift.bytes_consumed != byte_count ||
               lift.fallthrough_pc != guest_pc + byte_count ||
               lift.branch_pc != guest_pc + byte_count) {
        status = defer(result, SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT,
                       NO_INDEX,
                       "x86 lift is not an exact sequential input-end block");
    }
    if (status != SKR_NEURAL_SOURCE_OK) {
        usir_program_free(&program);
        return status;
    }

    char validation_error[192] = {0};
    const UsirStatus validation = usir_validate(
        &program, validation_error, sizeof validation_error);
    if (validation != USIR_STATUS_OK) {
        result->lift_status = validation;
        status = fail_status(result, SKR_NEURAL_SOURCE_LIFT_ERROR, NO_INDEX,
                             "fresh lift produced invalid USIR: %s",
                             validation_error);
        usir_program_free(&program);
        return status;
    }
    status = preflight_usir(&program, result);
    if (status != SKR_NEURAL_SOURCE_OK) {
        usir_program_free(&program);
        return status;
    }

    SkrNeuralSourceCertificate fresh;
    memset(&fresh, 0, sizeof fresh);
    fresh.abi_version = SKR_NEURAL_SOURCE_ABI_VERSION;
    fresh.source_byte_count = (uint32_t)byte_count;
    fresh.guest_pc = guest_pc;
    fresh.next_pc = guest_pc + byte_count;
    fresh.source_instruction_count = (uint32_t)lift.instruction_count;
    fresh.usir_instruction_count = (uint32_t)program.instruction_count;
    source_digest(bytes, byte_count, fresh.source_digest);
    canonical_usir_digest(&program, fresh.usir_digest);
    status = analyze_program(&program, &fresh, result);
    usir_program_free(&program);
    if (status != SKR_NEURAL_SOURCE_OK) return status;

    result->status = SKR_NEURAL_SOURCE_OK;
    result->deferred_reason = SKR_NEURAL_SOURCE_DEFER_NONE;
    result->failing_instruction = NO_INDEX;
    *certificate = fresh;
    return SKR_NEURAL_SOURCE_OK;
}

static SkrNeuralSourceStatus mismatch(
    SkrNeuralSourceResult *result, SkrNeuralSourceCertificateField field,
    size_t index) {
    result->status = SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH;
    result->mismatch_field = field;
    result->mismatch_index = index;
    (void)snprintf(result->error, sizeof result->error,
                   "certificate field %s differs%s",
                   skr_neural_source_certificate_field_name(field),
                   index == NO_INDEX ? "" : " at indexed element");
    return SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH;
}

SkrNeuralSourceStatus skr_neural_source_verify_x64(
    const uint8_t *bytes, size_t byte_count, uint64_t guest_pc,
    const SkrNeuralSourceCertificate *expected,
    SkrNeuralSourceResult *result) {
    SkrNeuralSourceResult local_result;
    if (!result) result = &local_result;
    result_init(result);
    if (!expected)
        return fail_status(result, SKR_NEURAL_SOURCE_INVALID_ARGUMENT,
                           NO_INDEX, "expected certificate is null");
    SkrNeuralSourceCertificate actual;
    SkrNeuralSourceStatus status = skr_neural_source_certify_x64(
        bytes, byte_count, guest_pc, &actual, result);
    if (status != SKR_NEURAL_SOURCE_OK) return status;

#define CHECK_FIELD(member, field_name) do { \
    if (actual.member != expected->member) \
        return mismatch(result, field_name, NO_INDEX); \
} while (0)
    CHECK_FIELD(abi_version, SKR_NEURAL_SOURCE_FIELD_ABI_VERSION);
    CHECK_FIELD(source_byte_count, SKR_NEURAL_SOURCE_FIELD_SOURCE_BYTE_COUNT);
    for (size_t index = 0; index < SKR_NEURAL_SOURCE_DIGEST_SIZE; ++index)
        if (actual.source_digest[index] != expected->source_digest[index])
            return mismatch(result, SKR_NEURAL_SOURCE_FIELD_SOURCE_DIGEST,
                            index);
    CHECK_FIELD(guest_pc, SKR_NEURAL_SOURCE_FIELD_GUEST_PC);
    CHECK_FIELD(next_pc, SKR_NEURAL_SOURCE_FIELD_NEXT_PC);
    for (size_t index = 0; index < SKR_NEURAL_SOURCE_DIGEST_SIZE; ++index)
        if (actual.usir_digest[index] != expected->usir_digest[index])
            return mismatch(result, SKR_NEURAL_SOURCE_FIELD_USIR_DIGEST,
                            index);
    CHECK_FIELD(truth_table, SKR_NEURAL_SOURCE_FIELD_TRUTH_TABLE);
    CHECK_FIELD(direct_cost, SKR_NEURAL_SOURCE_FIELD_DIRECT_COST);
    CHECK_FIELD(source_instruction_count,
                SKR_NEURAL_SOURCE_FIELD_SOURCE_INSTRUCTION_COUNT);
    CHECK_FIELD(usir_instruction_count,
                SKR_NEURAL_SOURCE_FIELD_USIR_INSTRUCTION_COUNT);
    CHECK_FIELD(node_count, SKR_NEURAL_SOURCE_FIELD_NODE_COUNT);
    CHECK_FIELD(input_count, SKR_NEURAL_SOURCE_FIELD_INPUT_COUNT);
    CHECK_FIELD(output_node, SKR_NEURAL_SOURCE_FIELD_OUTPUT_NODE);
    for (size_t index = 0; index < SKR_NEURAL_MAX_INPUTS; ++index)
        if (actual.input_registers[index] !=
            expected->input_registers[index])
            return mismatch(result,
                            SKR_NEURAL_SOURCE_FIELD_INPUT_REGISTER, index);
    CHECK_FIELD(output_register, SKR_NEURAL_SOURCE_FIELD_OUTPUT_REGISTER);
    CHECK_FIELD(width, SKR_NEURAL_SOURCE_FIELD_WIDTH);
    CHECK_FIELD(flag_policy, SKR_NEURAL_SOURCE_FIELD_FLAG_POLICY);
    CHECK_FIELD(register_dependency_mask,
                SKR_NEURAL_SOURCE_FIELD_REGISTER_DEPENDENCY_MASK);
    CHECK_FIELD(register_effect_mask,
                SKR_NEURAL_SOURCE_FIELD_REGISTER_EFFECT_MASK);
    CHECK_FIELD(flag_dependency_mask,
                SKR_NEURAL_SOURCE_FIELD_FLAG_DEPENDENCY_MASK);
    CHECK_FIELD(flag_effect_mask,
                SKR_NEURAL_SOURCE_FIELD_FLAG_EFFECT_MASK);
    CHECK_FIELD(flag_undefined_mask,
                SKR_NEURAL_SOURCE_FIELD_FLAG_UNDEFINED_MASK);
#undef CHECK_FIELD
    for (size_t index = 0; index < SKR_NEURAL_MAX_NODES; ++index) {
        const SkrNeuralNode *left = &actual.nodes[index];
        const SkrNeuralNode *right = &expected->nodes[index];
        if (left->opcode != right->opcode || left->first != right->first ||
            left->second != right->second || left->reserved != right->reserved)
            return mismatch(result, SKR_NEURAL_SOURCE_FIELD_NODE, index);
    }
    result->status = SKR_NEURAL_SOURCE_OK;
    result->mismatch_field = SKR_NEURAL_SOURCE_FIELD_NONE;
    result->mismatch_index = NO_INDEX;
    return SKR_NEURAL_SOURCE_OK;
}

const char *skr_neural_source_status_name(SkrNeuralSourceStatus status) {
    switch (status) {
    case SKR_NEURAL_SOURCE_OK: return "ok";
    case SKR_NEURAL_SOURCE_INVALID_ARGUMENT: return "invalid-argument";
    case SKR_NEURAL_SOURCE_LIFT_ERROR: return "lift-error";
    case SKR_NEURAL_SOURCE_DEFERRED: return "deferred";
    case SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH:
        return "certificate-mismatch";
    default: return "unknown";
    }
}

const char *skr_neural_source_deferred_reason_name(
    SkrNeuralSourceDeferredReason reason) {
    switch (reason) {
    case SKR_NEURAL_SOURCE_DEFER_NONE: return "none";
    case SKR_NEURAL_SOURCE_DEFER_INCOMPLETE_INPUT:
        return "incomplete-input";
    case SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT: return "partial-input";
    case SKR_NEURAL_SOURCE_DEFER_MEMORY: return "memory";
    case SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW: return "control-flow";
    case SKR_NEURAL_SOURCE_DEFER_INSTRUCTION_LIMIT:
        return "instruction-limit";
    case SKR_NEURAL_SOURCE_DEFER_INPUT_FLAG: return "input-flag";
    case SKR_NEURAL_SOURCE_DEFER_NARROW_REGISTER: return "narrow-register";
    case SKR_NEURAL_SOURCE_DEFER_ARITHMETIC: return "arithmetic";
    case SKR_NEURAL_SOURCE_DEFER_MULTIPLE_OUTPUTS:
        return "multiple-outputs";
    case SKR_NEURAL_SOURCE_DEFER_INPUT_LIMIT: return "input-limit";
    case SKR_NEURAL_SOURCE_DEFER_NODE_LIMIT: return "node-limit";
    case SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE:
        return "unsupported-value";
    case SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT: return "flag-contract";
    case SKR_NEURAL_SOURCE_DEFER_DEAD_GRAPH: return "dead-graph";
    case SKR_NEURAL_SOURCE_DEFER_NO_INPUTS: return "no-inputs";
    default: return "unknown";
    }
}

const char *skr_neural_source_certificate_field_name(
    SkrNeuralSourceCertificateField field) {
    switch (field) {
    case SKR_NEURAL_SOURCE_FIELD_NONE: return "none";
    case SKR_NEURAL_SOURCE_FIELD_ABI_VERSION: return "abi-version";
    case SKR_NEURAL_SOURCE_FIELD_SOURCE_BYTE_COUNT:
        return "source-byte-count";
    case SKR_NEURAL_SOURCE_FIELD_SOURCE_DIGEST: return "source-digest";
    case SKR_NEURAL_SOURCE_FIELD_USIR_DIGEST: return "usir-digest";
    case SKR_NEURAL_SOURCE_FIELD_GUEST_PC: return "guest-pc";
    case SKR_NEURAL_SOURCE_FIELD_NEXT_PC: return "next-pc";
    case SKR_NEURAL_SOURCE_FIELD_TRUTH_TABLE: return "truth-table";
    case SKR_NEURAL_SOURCE_FIELD_DIRECT_COST: return "direct-cost";
    case SKR_NEURAL_SOURCE_FIELD_SOURCE_INSTRUCTION_COUNT:
        return "source-instruction-count";
    case SKR_NEURAL_SOURCE_FIELD_USIR_INSTRUCTION_COUNT:
        return "usir-instruction-count";
    case SKR_NEURAL_SOURCE_FIELD_NODE_COUNT: return "node-count";
    case SKR_NEURAL_SOURCE_FIELD_INPUT_COUNT: return "input-count";
    case SKR_NEURAL_SOURCE_FIELD_OUTPUT_NODE: return "output-node";
    case SKR_NEURAL_SOURCE_FIELD_INPUT_REGISTER: return "input-register";
    case SKR_NEURAL_SOURCE_FIELD_OUTPUT_REGISTER: return "output-register";
    case SKR_NEURAL_SOURCE_FIELD_WIDTH: return "width";
    case SKR_NEURAL_SOURCE_FIELD_FLAG_POLICY: return "flag-policy";
    case SKR_NEURAL_SOURCE_FIELD_REGISTER_DEPENDENCY_MASK:
        return "register-dependency-mask";
    case SKR_NEURAL_SOURCE_FIELD_REGISTER_EFFECT_MASK:
        return "register-effect-mask";
    case SKR_NEURAL_SOURCE_FIELD_FLAG_DEPENDENCY_MASK:
        return "flag-dependency-mask";
    case SKR_NEURAL_SOURCE_FIELD_FLAG_EFFECT_MASK:
        return "flag-effect-mask";
    case SKR_NEURAL_SOURCE_FIELD_FLAG_UNDEFINED_MASK:
        return "flag-undefined-mask";
    case SKR_NEURAL_SOURCE_FIELD_NODE: return "node";
    default: return "unknown";
    }
}
