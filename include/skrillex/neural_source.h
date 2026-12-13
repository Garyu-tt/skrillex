/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_NEURAL_SOURCE_H
#define SKRILLEX_NEURAL_SOURCE_H

#include "skrillex/neural_linker.h"
#include "skrillex/x64_lift.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_NEURAL_SOURCE_ABI_VERSION 1u
#define SKR_NEURAL_SOURCE_DIGEST_SIZE 32u
/*
 * Schema v1 hashes the domain bytes
 * "SKRILLEX\\0NEURAL-SOURCE\\0USIR-DIGEST", then big-endian u32 schema,
 * u64 instruction/value counts, an 'I' instruction section and a 'V' value
 * type section. Only input_count logical operands are present; no C padding
 * or reserved storage participates.
 */
#define SKR_NEURAL_SOURCE_USIR_DIGEST_SCHEMA_VERSION 1u

/*
 * A source certificate is produced from a fresh x86-64 lift.  It owns its
 * bounded graph: callers cannot supply a recipe graph independently of the
 * exact source bytes identified by source_digest. usir_digest canonically
 * binds the complete fresh-lift USIR using the public digest schema version.
 */
typedef struct SkrNeuralSourceCertificate {
    uint32_t abi_version;
    uint32_t source_byte_count;
    uint8_t source_digest[SKR_NEURAL_SOURCE_DIGEST_SIZE];
    uint8_t usir_digest[SKR_NEURAL_SOURCE_DIGEST_SIZE];
    uint64_t guest_pc;
    uint64_t next_pc;
    uint64_t truth_table;
    uint32_t direct_cost;
    uint32_t source_instruction_count;
    uint32_t usir_instruction_count;
    uint16_t node_count;
    uint8_t input_count;
    uint8_t output_node;
    uint8_t input_registers[SKR_NEURAL_MAX_INPUTS];
    uint8_t output_register;
    uint8_t width;
    uint8_t flag_policy;
    uint32_t register_dependency_mask;
    uint32_t register_effect_mask;
    uint16_t flag_dependency_mask;
    uint16_t flag_effect_mask;
    uint16_t flag_undefined_mask;
    SkrNeuralNode nodes[SKR_NEURAL_MAX_NODES];
} SkrNeuralSourceCertificate;

typedef enum SkrNeuralSourceStatus {
    SKR_NEURAL_SOURCE_OK = 0,
    SKR_NEURAL_SOURCE_INVALID_ARGUMENT,
    SKR_NEURAL_SOURCE_LIFT_ERROR,
    SKR_NEURAL_SOURCE_DEFERRED,
    SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH
} SkrNeuralSourceStatus;

/* A stable, machine-readable explanation for a fail-closed deferral. */
typedef enum SkrNeuralSourceDeferredReason {
    SKR_NEURAL_SOURCE_DEFER_NONE = 0,
    SKR_NEURAL_SOURCE_DEFER_INCOMPLETE_INPUT,
    SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT,
    SKR_NEURAL_SOURCE_DEFER_MEMORY,
    SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW,
    SKR_NEURAL_SOURCE_DEFER_INSTRUCTION_LIMIT,
    SKR_NEURAL_SOURCE_DEFER_INPUT_FLAG,
    SKR_NEURAL_SOURCE_DEFER_NARROW_REGISTER,
    SKR_NEURAL_SOURCE_DEFER_ARITHMETIC,
    SKR_NEURAL_SOURCE_DEFER_MULTIPLE_OUTPUTS,
    SKR_NEURAL_SOURCE_DEFER_INPUT_LIMIT,
    SKR_NEURAL_SOURCE_DEFER_NODE_LIMIT,
    SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE,
    SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT,
    SKR_NEURAL_SOURCE_DEFER_DEAD_GRAPH,
    SKR_NEURAL_SOURCE_DEFER_NO_INPUTS
} SkrNeuralSourceDeferredReason;

/* Identifies the first field rejected by fieldwise verification. */
typedef enum SkrNeuralSourceCertificateField {
    SKR_NEURAL_SOURCE_FIELD_NONE = 0,
    SKR_NEURAL_SOURCE_FIELD_ABI_VERSION,
    SKR_NEURAL_SOURCE_FIELD_SOURCE_BYTE_COUNT,
    SKR_NEURAL_SOURCE_FIELD_SOURCE_DIGEST,
    SKR_NEURAL_SOURCE_FIELD_USIR_DIGEST,
    SKR_NEURAL_SOURCE_FIELD_GUEST_PC,
    SKR_NEURAL_SOURCE_FIELD_NEXT_PC,
    SKR_NEURAL_SOURCE_FIELD_TRUTH_TABLE,
    SKR_NEURAL_SOURCE_FIELD_DIRECT_COST,
    SKR_NEURAL_SOURCE_FIELD_SOURCE_INSTRUCTION_COUNT,
    SKR_NEURAL_SOURCE_FIELD_USIR_INSTRUCTION_COUNT,
    SKR_NEURAL_SOURCE_FIELD_NODE_COUNT,
    SKR_NEURAL_SOURCE_FIELD_INPUT_COUNT,
    SKR_NEURAL_SOURCE_FIELD_OUTPUT_NODE,
    SKR_NEURAL_SOURCE_FIELD_INPUT_REGISTER,
    SKR_NEURAL_SOURCE_FIELD_OUTPUT_REGISTER,
    SKR_NEURAL_SOURCE_FIELD_WIDTH,
    SKR_NEURAL_SOURCE_FIELD_FLAG_POLICY,
    SKR_NEURAL_SOURCE_FIELD_REGISTER_DEPENDENCY_MASK,
    SKR_NEURAL_SOURCE_FIELD_REGISTER_EFFECT_MASK,
    SKR_NEURAL_SOURCE_FIELD_FLAG_DEPENDENCY_MASK,
    SKR_NEURAL_SOURCE_FIELD_FLAG_EFFECT_MASK,
    SKR_NEURAL_SOURCE_FIELD_FLAG_UNDEFINED_MASK,
    SKR_NEURAL_SOURCE_FIELD_NODE
} SkrNeuralSourceCertificateField;

typedef struct SkrNeuralSourceResult {
    SkrNeuralSourceStatus status;
    SkrNeuralSourceDeferredReason deferred_reason;
    SkrNeuralSourceCertificateField mismatch_field;
    UsirStatus lift_status;
    SkrX64LiftEnd lift_end;
    size_t bytes_consumed;
    /* Byte offset where x86 lifting stopped, or SIZE_MAX before lifting. */
    size_t stop_offset;
    /* USIR instruction index, or SIZE_MAX when analysis was not reached. */
    size_t failing_instruction;
    size_t mismatch_index;
    uint8_t needs_more;
    char error[192];
} SkrNeuralSourceResult;

/*
 * Freshly lift exactly byte_count bytes and derive the bounded bitwise
 * certificate from effects and SSA dataflow.  certificate is only modified
 * on success.
 */
SkrNeuralSourceStatus skr_neural_source_certify_x64(
    const uint8_t *bytes, size_t byte_count, uint64_t guest_pc,
    SkrNeuralSourceCertificate *certificate,
    SkrNeuralSourceResult *result);

/*
 * Rebuild from bytes and guest_pc, then compare every certificate field and
 * graph-node field explicitly.  Structure padding is never compared.
 */
SkrNeuralSourceStatus skr_neural_source_verify_x64(
    const uint8_t *bytes, size_t byte_count, uint64_t guest_pc,
    const SkrNeuralSourceCertificate *expected,
    SkrNeuralSourceResult *result);

const char *skr_neural_source_status_name(SkrNeuralSourceStatus status);
const char *skr_neural_source_deferred_reason_name(
    SkrNeuralSourceDeferredReason reason);
const char *skr_neural_source_certificate_field_name(
    SkrNeuralSourceCertificateField field);

#ifdef __cplusplus
}
#endif

#endif
