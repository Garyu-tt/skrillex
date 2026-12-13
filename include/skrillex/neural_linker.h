/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_NEURAL_LINKER_H
#define SKRILLEX_NEURAL_LINKER_H

#include "skrillex/usir.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bounded, proof-carrying bitwise recipes emitted by the offline learner.
 *
 * A recipe is not trusted because a model selected it.  Validation recomputes
 * its complete one-bit truth table and reachable direct-operation cost before
 * any USIR instruction is emitted.  With bitwise IAND/IOR/IXOR this one-bit
 * proof applies independently to every bit of the admitted 64-bit slice.
 * This validates the recipe's internal graph/truth/cost relationship; callers
 * must separately bind it to source bytes and source semantics. The current
 * generated fixture does so by lifting and differentially executing the exact
 * x86 bytes before admitting the recipe.
 */
#define SKR_NEURAL_RECIPE_ABI_VERSION 1u
#define SKR_NEURAL_MAX_INPUTS 3u
#define SKR_NEURAL_MAX_NODES 64u

typedef enum SkrNeuralNodeOpcode {
    SKR_NEURAL_NODE_INVALID = 0,
    SKR_NEURAL_NODE_INPUT,
    SKR_NEURAL_NODE_CONST_ZERO,
    SKR_NEURAL_NODE_CONST_ONES,
    SKR_NEURAL_NODE_IAND,
    SKR_NEURAL_NODE_IOR,
    SKR_NEURAL_NODE_IXOR
} SkrNeuralNodeOpcode;

/*
 * INPUT uses first as an input-signature index.  Binary nodes use first and
 * second as earlier node indices.  All unused fields must be zero.
 */
typedef struct SkrNeuralNode {
    uint8_t opcode;
    uint8_t first;
    uint8_t second;
    uint8_t reserved;
} SkrNeuralNode;

typedef enum SkrNeuralFlagPolicy {
    SKR_NEURAL_FLAGS_PRESERVE = 0,
    /* x86 AND/OR/XOR flags: ZF/SF/PF from result, CF=OF=0, AF undefined. */
    SKR_NEURAL_FLAGS_X86_LOGICAL = 1
} SkrNeuralFlagPolicy;

typedef struct SkrNeuralRecipe {
    uint32_t abi_version;
    uint16_t node_count;
    uint8_t input_count;
    uint8_t output_node;
    uint8_t input_registers[SKR_NEURAL_MAX_INPUTS];
    uint8_t output_register;
    uint8_t width;
    uint8_t flag_policy;
    uint8_t reserved0;
    uint64_t truth_table;
    uint32_t direct_cost;
    uint32_t reserved1;
    uint64_t next_pc;
    const SkrNeuralNode *nodes;
} SkrNeuralRecipe;

typedef enum SkrNeuralStatus {
    SKR_NEURAL_OK = 0,
    SKR_NEURAL_INVALID_ARGUMENT,
    SKR_NEURAL_UNSUPPORTED_ABI,
    SKR_NEURAL_MALFORMED_RECIPE,
    SKR_NEURAL_SEMANTIC_MISMATCH,
    SKR_NEURAL_COST_MISMATCH,
    SKR_NEURAL_USIR_ERROR
} SkrNeuralStatus;

typedef struct SkrNeuralResult {
    SkrNeuralStatus status;
    UsirStatus usir_status;
    size_t failing_node;
    uint64_t computed_truth_table;
    uint32_t computed_direct_cost;
    char error[192];
} SkrNeuralResult;

/* Strictly validate structure, mappings, truth table and reachable cost. */
SkrNeuralStatus skr_neural_recipe_validate(const SkrNeuralRecipe *recipe,
                                            SkrNeuralResult *result);

/*
 * Validate and lower a recipe into an initialized UsirProgram. The program is
 * unchanged when validation fails and reset if USIR emission fails. Recipe
 * nodes may overlap caller-owned program storage; they are copied into bounded
 * local storage before reset or emission.
 */
SkrNeuralStatus skr_neural_recipe_build_usir(const SkrNeuralRecipe *recipe,
                                              UsirProgram *program,
                                              SkrNeuralResult *result);

const char *skr_neural_status_name(SkrNeuralStatus status);

#ifdef __cplusplus
}
#endif

#endif
