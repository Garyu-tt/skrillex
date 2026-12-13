/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/neural_linker.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define NO_NODE ((size_t)-1)

static SkrNeuralStatus fail(SkrNeuralResult *result, SkrNeuralStatus status,
                            size_t node, const char *format, ...) {
    if (result) {
        result->status = status;
        result->failing_node = node;
        if (format) {
            va_list arguments;
            va_start(arguments, format);
            (void)vsnprintf(result->error, sizeof result->error, format,
                            arguments);
            va_end(arguments);
        }
    }
    return status;
}

static unsigned bitwise(unsigned opcode, unsigned left, unsigned right) {
    if (opcode == SKR_NEURAL_NODE_IAND) return left & right;
    if (opcode == SKR_NEURAL_NODE_IOR) return left | right;
    return left ^ right;
}

static int is_binary(unsigned opcode) {
    return opcode == SKR_NEURAL_NODE_IAND ||
           opcode == SKR_NEURAL_NODE_IOR ||
           opcode == SKR_NEURAL_NODE_IXOR;
}

static SkrNeuralStatus validate_shape(const SkrNeuralRecipe *recipe,
                                      SkrNeuralResult *result) {
    if (!recipe)
        return fail(result, SKR_NEURAL_INVALID_ARGUMENT, NO_NODE,
                    "recipe is null");
    if (recipe->abi_version != SKR_NEURAL_RECIPE_ABI_VERSION)
        return fail(result, SKR_NEURAL_UNSUPPORTED_ABI, NO_NODE,
                    "recipe ABI %u is not supported", recipe->abi_version);
    if (!recipe->nodes || !recipe->node_count ||
        recipe->node_count > SKR_NEURAL_MAX_NODES)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "recipe must contain 1 to %u nodes",
                    SKR_NEURAL_MAX_NODES);
    if (recipe->input_count > SKR_NEURAL_MAX_INPUTS)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "recipe has too many inputs");
    if (recipe->output_node >= recipe->node_count)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "output does not name a recipe node");
    if (recipe->width != 64)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "only the 64-bit recipe slice is admitted");
    if (recipe->output_register >= 32)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "output register is out of range");
    if (recipe->flag_policy != SKR_NEURAL_FLAGS_PRESERVE &&
        recipe->flag_policy != SKR_NEURAL_FLAGS_X86_LOGICAL)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "unknown flag policy");
    if (recipe->reserved0 || recipe->reserved1)
        return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                    "recipe reserved fields must be zero");

    for (unsigned input = 0; input < SKR_NEURAL_MAX_INPUTS; ++input) {
        if (input >= recipe->input_count) {
            if (recipe->input_registers[input])
                return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                            "unused input mappings must be zero");
            continue;
        }
        if (recipe->input_registers[input] >= 32)
            return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                        "input register is out of range");
        for (unsigned prior = 0; prior < input; ++prior)
            if (recipe->input_registers[input] ==
                recipe->input_registers[prior])
                return fail(result, SKR_NEURAL_MALFORMED_RECIPE, NO_NODE,
                            "input registers must be distinct");
    }

    for (size_t index = 0; index < recipe->node_count; ++index) {
        const SkrNeuralNode *node = &recipe->nodes[index];
        if (node->reserved)
            return fail(result, SKR_NEURAL_MALFORMED_RECIPE, index,
                        "node reserved field must be zero");
        switch (node->opcode) {
        case SKR_NEURAL_NODE_INPUT:
            if (node->first >= recipe->input_count || node->second)
                return fail(result, SKR_NEURAL_MALFORMED_RECIPE, index,
                            "input node has an invalid signature index");
            break;
        case SKR_NEURAL_NODE_CONST_ZERO:
        case SKR_NEURAL_NODE_CONST_ONES:
            if (node->first || node->second)
                return fail(result, SKR_NEURAL_MALFORMED_RECIPE, index,
                            "constant node carries operands");
            break;
        case SKR_NEURAL_NODE_IAND:
        case SKR_NEURAL_NODE_IOR:
        case SKR_NEURAL_NODE_IXOR:
            if (node->first >= index || node->second >= index)
                return fail(result, SKR_NEURAL_MALFORMED_RECIPE, index,
                            "binary operands must name earlier nodes");
            break;
        default:
            return fail(result, SKR_NEURAL_MALFORMED_RECIPE, index,
                        "node has an unsupported opcode");
        }
    }
    return SKR_NEURAL_OK;
}

SkrNeuralStatus skr_neural_recipe_validate(const SkrNeuralRecipe *recipe,
                                            SkrNeuralResult *result) {
    SkrNeuralResult local;
    if (!result) result = &local;
    memset(result, 0, sizeof *result);
    result->failing_node = NO_NODE;

    SkrNeuralStatus status = validate_shape(recipe, result);
    if (status != SKR_NEURAL_OK) return status;

    const unsigned row_count = 1u << recipe->input_count;
    const uint64_t valid_truth_bits = (UINT64_C(1) << row_count) - 1;
    if (recipe->truth_table & ~valid_truth_bits)
        return fail(result, SKR_NEURAL_SEMANTIC_MISMATCH, NO_NODE,
                    "truth table has rows outside the input signature");

    uint64_t computed_truth = 0;
    for (unsigned row = 0; row < row_count; ++row) {
        unsigned values[SKR_NEURAL_MAX_NODES];
        for (size_t index = 0; index < recipe->node_count; ++index) {
            const SkrNeuralNode *node = &recipe->nodes[index];
            if (node->opcode == SKR_NEURAL_NODE_INPUT)
                values[index] = (row >> node->first) & 1u;
            else if (node->opcode == SKR_NEURAL_NODE_CONST_ZERO)
                values[index] = 0;
            else if (node->opcode == SKR_NEURAL_NODE_CONST_ONES)
                values[index] = 1;
            else
                values[index] = bitwise(node->opcode,
                                        values[node->first],
                                        values[node->second]);
        }
        computed_truth |= (uint64_t)values[recipe->output_node] << row;
    }
    result->computed_truth_table = computed_truth;
    if (computed_truth != recipe->truth_table)
        return fail(result, SKR_NEURAL_SEMANTIC_MISMATCH, NO_NODE,
                    "recipe truth table does not match its graph");

    uint8_t seen[SKR_NEURAL_MAX_NODES] = {0};
    seen[recipe->output_node] = 1;
    uint32_t cost = 0;
    /* Operands always precede users, so one descending pass closes reachability. */
    for (size_t cursor = recipe->node_count; cursor-- > 0;) {
        const unsigned index = (unsigned)cursor;
        if (!seen[index]) continue;
        const SkrNeuralNode *node = &recipe->nodes[index];
        if (is_binary(node->opcode)) {
            ++cost;
            seen[node->first] = 1;
            seen[node->second] = 1;
        }
    }
    for (size_t index = 0; index < recipe->node_count; ++index)
        if (!seen[index])
            return fail(result, SKR_NEURAL_MALFORMED_RECIPE, index,
                        "dead recipe nodes are not admitted");
    result->computed_direct_cost = cost;
    if (cost != recipe->direct_cost)
        return fail(result, SKR_NEURAL_COST_MISMATCH, NO_NODE,
                    "declared direct cost does not match reachable graph");

    result->status = SKR_NEURAL_OK;
    return SKR_NEURAL_OK;
}

static UsirValue emit_value(UsirProgram *program, UsirOpcode opcode,
                            UsirType type, UsirValue left,
                            UsirValue right, unsigned count,
                            uint64_t immediate, uint32_t auxiliary) {
    UsirValue inputs[2] = {left, right};
    return usir_emit_value(program, opcode, type, inputs, count,
                           immediate, auxiliary);
}

static int set_flag(UsirProgram *program, UsirFlag flag, UsirValue value) {
    return usir_emit_effect(program, USIR_OP_SET_FLAG, &value, 1, 0,
                            (uint32_t)flag) == USIR_STATUS_OK;
}

static int emit_x86_logical_flags(UsirProgram *program, UsirValue value) {
    const UsirType i1 = usir_type_integer(1);
    const UsirType i64 = usir_type_integer(64);
    const UsirValue zero64 = emit_value(program, USIR_OP_CONSTANT, i64,
                                        0, 0, 0, 0, 0);
    const UsirValue zero1 = emit_value(program, USIR_OP_CONSTANT, i1,
                                       0, 0, 0, 0, 0);
    const UsirValue zf = emit_value(program, USIR_OP_ICMP_EQ, i1,
                                    value, zero64, 2, 0, 0);
    const UsirValue sf = emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                    value, 0, 1, 63, 0);
    const UsirValue pf = emit_value(program, USIR_OP_PARITY8, i1,
                                    value, 0, 1, 0, 0);
    return zero64 && zero1 && zf && sf && pf &&
           set_flag(program, USIR_FLAG_ZERO, zf) &&
           set_flag(program, USIR_FLAG_SIGN, sf) &&
           set_flag(program, USIR_FLAG_PARITY, pf) &&
           set_flag(program, USIR_FLAG_CARRY, zero1) &&
           set_flag(program, USIR_FLAG_OVERFLOW, zero1) &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                            USIR_FLAG_AUXILIARY) == USIR_STATUS_OK;
}

SkrNeuralStatus skr_neural_recipe_build_usir(const SkrNeuralRecipe *recipe,
                                              UsirProgram *program,
                                              SkrNeuralResult *result) {
    SkrNeuralResult local;
    if (!result) result = &local;
    SkrNeuralStatus status = skr_neural_recipe_validate(recipe, result);
    if (status != SKR_NEURAL_OK) return status;
    if (!program)
        return fail(result, SKR_NEURAL_INVALID_ARGUMENT, NO_NODE,
                    "USIR program is null");

    /* The recipe may reside in borrowed program storage. Copy every byte that
       remains live before reset/emission can overwrite or reallocate it. */
    SkrNeuralRecipe local_recipe = *recipe;
    SkrNeuralNode local_nodes[SKR_NEURAL_MAX_NODES];
    memcpy(local_nodes, recipe->nodes,
           recipe->node_count * sizeof local_nodes[0]);
    local_recipe.nodes = local_nodes;
    recipe = &local_recipe;

    usir_program_reset(program);
    UsirValue values[SKR_NEURAL_MAX_NODES] = {0};
    const UsirType i64 = usir_type_integer(64);
    for (size_t index = 0; index < recipe->node_count; ++index) {
        const SkrNeuralNode *node = &recipe->nodes[index];
        if (node->opcode == SKR_NEURAL_NODE_INPUT) {
            values[index] = emit_value(
                program, USIR_OP_GET_REGISTER, i64, 0, 0, 0, 0,
                recipe->input_registers[node->first]);
        } else if (node->opcode == SKR_NEURAL_NODE_CONST_ZERO ||
                   node->opcode == SKR_NEURAL_NODE_CONST_ONES) {
            values[index] = emit_value(
                program, USIR_OP_CONSTANT, i64, 0, 0, 0,
                node->opcode == SKR_NEURAL_NODE_CONST_ONES ? UINT64_MAX : 0,
                0);
        } else {
            const UsirOpcode opcode =
                node->opcode == SKR_NEURAL_NODE_IAND ? USIR_OP_IAND :
                node->opcode == SKR_NEURAL_NODE_IOR ? USIR_OP_IOR :
                                                     USIR_OP_IXOR;
            values[index] = emit_value(program, opcode, i64,
                                        values[node->first],
                                        values[node->second], 2, 0, 0);
        }
        if (!values[index]) goto usir_failed;
    }

    const UsirValue output = values[recipe->output_node];
    if (recipe->flag_policy == SKR_NEURAL_FLAGS_X86_LOGICAL &&
        !emit_x86_logical_flags(program, output))
        goto usir_failed;
    if (usir_emit_effect(program, USIR_OP_SET_REGISTER, &output, 1, 0,
                         recipe->output_register) != USIR_STATUS_OK)
        goto usir_failed;
    const UsirValue next_pc = emit_value(program, USIR_OP_CONSTANT, i64,
                                         0, 0, 0, recipe->next_pc, 0);
    if (!next_pc ||
        usir_emit_effect(program, USIR_OP_DISPATCH, &next_pc, 1, 0, 0) !=
            USIR_STATUS_OK)
        goto usir_failed;

    result->usir_status = usir_validate(program, result->error,
                                        sizeof result->error);
    if (result->usir_status != USIR_STATUS_OK) goto usir_failed;
    result->status = SKR_NEURAL_OK;
    return SKR_NEURAL_OK;

usir_failed:
    result->usir_status = program->status;
    if (result->usir_status == USIR_STATUS_OK)
        result->usir_status = usir_validate(program, result->error,
                                            sizeof result->error);
    usir_program_reset(program);
    return fail(result, SKR_NEURAL_USIR_ERROR, NO_NODE,
                "USIR construction failed: %s",
                usir_status_name(result->usir_status));
}

const char *skr_neural_status_name(SkrNeuralStatus status) {
    switch (status) {
    case SKR_NEURAL_OK: return "ok";
    case SKR_NEURAL_INVALID_ARGUMENT: return "invalid argument";
    case SKR_NEURAL_UNSUPPORTED_ABI: return "unsupported ABI";
    case SKR_NEURAL_MALFORMED_RECIPE: return "malformed recipe";
    case SKR_NEURAL_SEMANTIC_MISMATCH: return "semantic mismatch";
    case SKR_NEURAL_COST_MISMATCH: return "cost mismatch";
    case SKR_NEURAL_USIR_ERROR: return "USIR error";
    default: return "unknown";
    }
}
