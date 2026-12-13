/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/neural_source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, \
                #condition); \
        abort(); \
    } \
} while (0)

static const uint8_t absorption[] = {
    0x48, 0x89, 0xf8, /* mov rax,rdi */
    0x48, 0x21, 0xf0, /* and rax,rsi */
    0x48, 0x09, 0xf8, /* or  rax,rdi */
    0x48, 0x21, 0xf0  /* and rax,rsi */
};

static SkrNeuralSourceCertificate certify(const uint8_t *bytes, size_t size,
                                           uint64_t pc) {
    SkrNeuralSourceCertificate certificate;
    SkrNeuralSourceResult result;
    CHECK(skr_neural_source_certify_x64(bytes, size, pc, &certificate,
                                         &result) == SKR_NEURAL_SOURCE_OK);
    CHECK(result.status == SKR_NEURAL_SOURCE_OK);
    CHECK(result.deferred_reason == SKR_NEURAL_SOURCE_DEFER_NONE);
    CHECK(result.lift_status == USIR_STATUS_OK);
    CHECK(result.lift_end == SKR_X64_LIFT_INPUT_END);
    CHECK(result.bytes_consumed == size);
    CHECK(result.stop_offset == size);
    CHECK(!result.needs_more);
    CHECK(result.failing_instruction == (size_t)-1);
    return certificate;
}

static int digests_equal(const uint8_t *left, const uint8_t *right) {
    unsigned difference = 0;
    for (size_t index = 0; index < SKR_NEURAL_SOURCE_DIGEST_SIZE; ++index)
        difference |= left[index] ^ right[index];
    return difference == 0;
}

static void fieldwise_copy(SkrNeuralSourceCertificate *destination,
                           const SkrNeuralSourceCertificate *source) {
    /* Leave structure padding noncanonical to prove verification ignores it. */
    memset(destination, 0xa5, sizeof *destination);
    destination->abi_version = source->abi_version;
    destination->source_byte_count = source->source_byte_count;
    for (size_t index = 0; index < SKR_NEURAL_SOURCE_DIGEST_SIZE; ++index)
        destination->source_digest[index] = source->source_digest[index];
    for (size_t index = 0; index < SKR_NEURAL_SOURCE_DIGEST_SIZE; ++index)
        destination->usir_digest[index] = source->usir_digest[index];
    destination->guest_pc = source->guest_pc;
    destination->next_pc = source->next_pc;
    destination->truth_table = source->truth_table;
    destination->direct_cost = source->direct_cost;
    destination->source_instruction_count = source->source_instruction_count;
    destination->usir_instruction_count = source->usir_instruction_count;
    destination->node_count = source->node_count;
    destination->input_count = source->input_count;
    destination->output_node = source->output_node;
    for (size_t index = 0; index < SKR_NEURAL_MAX_INPUTS; ++index)
        destination->input_registers[index] = source->input_registers[index];
    destination->output_register = source->output_register;
    destination->width = source->width;
    destination->flag_policy = source->flag_policy;
    destination->register_dependency_mask = source->register_dependency_mask;
    destination->register_effect_mask = source->register_effect_mask;
    destination->flag_dependency_mask = source->flag_dependency_mask;
    destination->flag_effect_mask = source->flag_effect_mask;
    destination->flag_undefined_mask = source->flag_undefined_mask;
    for (size_t index = 0; index < SKR_NEURAL_MAX_NODES; ++index) {
        destination->nodes[index].opcode = source->nodes[index].opcode;
        destination->nodes[index].first = source->nodes[index].first;
        destination->nodes[index].second = source->nodes[index].second;
        destination->nodes[index].reserved = source->nodes[index].reserved;
    }
}

static void absorption_certificate(void) {
    static const uint8_t expected_digest[SKR_NEURAL_SOURCE_DIGEST_SIZE] = {
        0x33, 0x8c, 0x77, 0x62, 0x16, 0xd4, 0xcc, 0x9c,
        0xd0, 0x44, 0x6f, 0xff, 0x36, 0x18, 0x1d, 0xf6,
        0xad, 0x73, 0xc6, 0x31, 0x39, 0x3a, 0x9b, 0x07,
        0x4d, 0xcf, 0x64, 0x6f, 0x82, 0xd7, 0x00, 0xa6
    };
    static const uint8_t expected_usir_digest[
        SKR_NEURAL_SOURCE_DIGEST_SIZE] = {
        0x32, 0x9d, 0xea, 0x86, 0x32, 0x96, 0x21, 0xcb,
        0x84, 0x7c, 0x0e, 0x4c, 0x38, 0xe0, 0xa9, 0xaa,
        0xf7, 0x9a, 0xe6, 0x18, 0xa6, 0x17, 0x10, 0x72,
        0xa7, 0xf7, 0xc4, 0xb6, 0x90, 0x02, 0x74, 0xe3
    };
    const uint64_t pc = UINT64_C(0xffffffff80001000);
    const SkrNeuralSourceCertificate certificate =
        certify(absorption, sizeof absorption, pc);
    CHECK(certificate.abi_version == SKR_NEURAL_SOURCE_ABI_VERSION);
    CHECK(certificate.source_byte_count == sizeof absorption);
    for (size_t index = 0; index < sizeof expected_digest; ++index)
        CHECK(certificate.source_digest[index] == expected_digest[index]);
    for (size_t index = 0; index < sizeof expected_usir_digest; ++index)
        CHECK(certificate.usir_digest[index] == expected_usir_digest[index]);
    CHECK(certificate.guest_pc == pc);
    CHECK(certificate.next_pc == pc + sizeof absorption);
    CHECK(certificate.source_instruction_count == 4);
    CHECK(certificate.usir_instruction_count >
          certificate.source_instruction_count);
    CHECK(certificate.input_count == 2);
    CHECK(certificate.input_registers[0] == 7); /* RDI */
    CHECK(certificate.input_registers[1] == 6); /* RSI */
    CHECK(certificate.input_registers[2] == 0);
    CHECK(certificate.output_register == 0);    /* RAX */
    CHECK(certificate.width == 64);
    CHECK(certificate.flag_policy == SKR_NEURAL_FLAGS_X86_LOGICAL);
    CHECK(certificate.node_count == 5);
    CHECK(certificate.output_node == 4);
    CHECK(certificate.truth_table == UINT64_C(0x8));
    CHECK(certificate.direct_cost == 3);
    CHECK(certificate.register_dependency_mask ==
          ((UINT32_C(1) << 7) | (UINT32_C(1) << 6)));
    CHECK(certificate.register_effect_mask == UINT32_C(1));
    CHECK(certificate.flag_dependency_mask == 0);
    CHECK(certificate.flag_effect_mask == UINT16_C(0x3f));
    CHECK(certificate.flag_undefined_mask ==
          (UINT16_C(1) << USIR_FLAG_AUXILIARY));
    CHECK(certificate.nodes[0].opcode == SKR_NEURAL_NODE_INPUT);
    CHECK(certificate.nodes[0].first == 0);
    CHECK(certificate.nodes[1].opcode == SKR_NEURAL_NODE_INPUT);
    CHECK(certificate.nodes[1].first == 1);
    CHECK(certificate.nodes[2].opcode == SKR_NEURAL_NODE_IAND);
    CHECK(certificate.nodes[3].opcode == SKR_NEURAL_NODE_IOR);
    CHECK(certificate.nodes[4].opcode == SKR_NEURAL_NODE_IAND);

    SkrNeuralSourceResult result;
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc,
                                        &certificate, &result) ==
          SKR_NEURAL_SOURCE_OK);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_NONE);

    SkrNeuralSourceCertificate noncanonical_padding;
    fieldwise_copy(&noncanonical_padding, &certificate);
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc,
                                        &noncanonical_padding, &result) ==
          SKR_NEURAL_SOURCE_OK);
}

static void alternate_redundant_sources(void) {
    static const uint8_t and_then_or[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x21, 0xf0, /* and rax,rsi */
        0x48, 0x09, 0xf8  /* or  rax,rdi: (x & y) | x */
    };
    static const uint8_t or_then_and[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x09, 0xf0, /* or  rax,rsi */
        0x48, 0x21, 0xf8  /* and rax,rdi: (x | y) & x */
    };
    static const uint8_t different_or[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x09, 0xf0  /* or  rax,rsi */
    };
    const uint64_t pc = UINT64_C(0x401000);
    const SkrNeuralSourceCertificate left =
        certify(and_then_or, sizeof and_then_or, pc);
    const SkrNeuralSourceCertificate right =
        certify(or_then_and, sizeof or_then_and, pc);
    const SkrNeuralSourceCertificate different =
        certify(different_or, sizeof different_or, pc);
    CHECK(left.input_count == 2 && right.input_count == 2);
    CHECK(left.truth_table == UINT64_C(0xa));
    CHECK(right.truth_table == left.truth_table);
    CHECK(left.direct_cost == 2 && right.direct_cost == 2);
    CHECK(left.nodes[2].opcode == SKR_NEURAL_NODE_IAND);
    CHECK(right.nodes[2].opcode == SKR_NEURAL_NODE_IOR);
    CHECK(!digests_equal(left.usir_digest, right.usir_digest));
    CHECK(different.truth_table == UINT64_C(0xe));
    CHECK(different.truth_table != left.truth_table);
    CHECK(different.direct_cost == 1);

    SkrNeuralSourceResult result;
    CHECK(skr_neural_source_verify_x64(or_then_and, sizeof or_then_and, pc,
                                        &left, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_SOURCE_DIGEST);
}

static void zero_and_ones_nodes(void) {
    static const uint8_t and_zero[] = {
        0x48, 0x89, 0xf8,       /* mov rax,rdi */
        0x48, 0x83, 0xe0, 0x00  /* and rax,0 */
    };
    static const uint8_t or_ones[] = {
        0x48, 0x89, 0xf8,       /* mov rax,rdi */
        0x48, 0x83, 0xc8, 0xff  /* or rax,-1 */
    };
    const SkrNeuralSourceCertificate zero =
        certify(and_zero, sizeof and_zero, UINT64_C(0x2000));
    const SkrNeuralSourceCertificate ones =
        certify(or_ones, sizeof or_ones, UINT64_C(0x3000));
    CHECK(zero.input_count == 1 && zero.truth_table == 0);
    CHECK(zero.node_count == 3 && zero.direct_cost == 1);
    CHECK(zero.nodes[1].opcode == SKR_NEURAL_NODE_CONST_ZERO);
    CHECK(zero.nodes[2].opcode == SKR_NEURAL_NODE_IAND);
    CHECK(ones.input_count == 1 && ones.truth_table == UINT64_C(0x3));
    CHECK(ones.node_count == 3 && ones.direct_cost == 1);
    CHECK(ones.nodes[1].opcode == SKR_NEURAL_NODE_CONST_ONES);
    CHECK(ones.nodes[2].opcode == SKR_NEURAL_NODE_IOR);
}

static void mutation_rejection(void) {
    const uint64_t pc = UINT64_C(0x7fff12345000);
    const SkrNeuralSourceCertificate certificate =
        certify(absorption, sizeof absorption, pc);
    const SkrNeuralSourceCertificate moved =
        certify(absorption, sizeof absorption, pc + 1);
    CHECK(digests_equal(certificate.source_digest, moved.source_digest));
    CHECK(!digests_equal(certificate.usir_digest, moved.usir_digest));
    uint8_t changed_bytes[sizeof absorption];
    memcpy(changed_bytes, absorption, sizeof changed_bytes);
    changed_bytes[10] = 0x09; /* final AND becomes OR; still a valid block. */

    SkrNeuralSourceResult result;
    CHECK(skr_neural_source_verify_x64(changed_bytes, sizeof changed_bytes,
                                        pc, &certificate, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_SOURCE_DIGEST);
    CHECK(result.mismatch_index < SKR_NEURAL_SOURCE_DIGEST_SIZE);

    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc + 1,
                                        &certificate, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_GUEST_PC);

    SkrNeuralSourceCertificate changed = certificate;
    changed.truth_table ^= 1;
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc,
                                        &changed, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_TRUTH_TABLE);

    changed = certificate;
    changed.usir_digest[17] ^= UINT8_C(0x80);
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc,
                                        &changed, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_USIR_DIGEST);
    CHECK(result.mismatch_index == 17);

    changed = certificate;
    changed.nodes[changed.output_node].second = 0;
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc,
                                        &changed, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_NODE);
    CHECK(result.mismatch_index == certificate.output_node);

    changed = certificate;
    changed.nodes[SKR_NEURAL_MAX_NODES - 1].reserved = 1;
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, pc,
                                        &changed, &result) ==
          SKR_NEURAL_SOURCE_CERTIFICATE_MISMATCH);
    CHECK(result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_NODE);
    CHECK(result.mismatch_index == SKR_NEURAL_MAX_NODES - 1);
}

static void expect_deferred(const uint8_t *bytes, size_t size,
                            SkrNeuralSourceDeferredReason reason) {
    SkrNeuralSourceCertificate certificate;
    memset(&certificate, 0xa5, sizeof certificate);
    SkrNeuralSourceResult result;
    CHECK(skr_neural_source_certify_x64(bytes, size, UINT64_C(0x100000),
                                         &certificate, &result) ==
          SKR_NEURAL_SOURCE_DEFERRED);
    CHECK(result.status == SKR_NEURAL_SOURCE_DEFERRED);
    if (result.deferred_reason != reason)
        fprintf(stderr, "expected deferred reason %s, got %s: %s\n",
                skr_neural_source_deferred_reason_name(reason),
                skr_neural_source_deferred_reason_name(result.deferred_reason),
                result.error);
    CHECK(result.deferred_reason == reason);
    CHECK(result.error[0] != '\0');
    CHECK(result.stop_offset <= size);
    if (reason == SKR_NEURAL_SOURCE_DEFER_INCOMPLETE_INPUT ||
        reason == SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT ||
        reason == SKR_NEURAL_SOURCE_DEFER_MEMORY ||
        reason == SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW ||
        reason == SKR_NEURAL_SOURCE_DEFER_INSTRUCTION_LIMIT)
        CHECK(result.failing_instruction == (size_t)-1);
    else
        CHECK(result.failing_instruction != (size_t)-1);
    CHECK(certificate.abi_version == UINT32_C(0xa5a5a5a5));
    CHECK(certificate.nodes[SKR_NEURAL_MAX_NODES - 1].reserved == 0xa5);
    CHECK(strcmp(skr_neural_source_deferred_reason_name(reason),
                 "unknown") != 0);
}

static void unsupported_sources(void) {
    static const uint8_t unsupported_suffix[] = {
        0x48, 0x89, 0xf8, /* valid prefix */
        0x0f, 0x0b        /* UD2 is outside this lifter slice */
    };
    static const uint8_t truncated[] = {0x48};
    static const uint8_t memory[] = {0x48, 0x8b, 0x07}; /* mov rax,[rdi] */
    static const uint8_t conditional_branch[] = {0x74, 0x00}; /* jz +0 */
    static const uint8_t add[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x01, 0xf0  /* add rax,rsi */
    };
    static const uint8_t input_carry[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x19, 0xf0  /* sbb rax,rsi */
    };
    static const uint8_t extra_output[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x89, 0xf1  /* mov rcx,rsi */
    };
    static const uint8_t narrow[] = {
        0x89, 0xf8, /* mov eax,edi */
        0x21, 0xf0  /* and eax,esi */
    };
    static const uint8_t four_inputs[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x21, 0xf0, /* and rax,rsi */
        0x48, 0x09, 0xd0, /* or  rax,rdx */
        0x48, 0x31, 0xc8  /* xor rax,rcx */
    };
    static const uint8_t missing_flags[] = {
        0x48, 0x89, 0xf8 /* mov rax,rdi */
    };
    static const uint8_t unsupported_constant[] = {
        0x48, 0xc7, 0xc0, 0x05, 0x00, 0x00, 0x00, /* mov rax,5 */
        0x48, 0x21, 0xf8                          /* and rax,rdi */
    };
    static const uint8_t dead_dependency[] = {
        0x48, 0x89, 0xf8, /* mov rax,rdi */
        0x48, 0x89, 0xf0, /* mov rax,rsi */
        0x48, 0x21, 0xd0  /* and rax,rdx */
    };
    static const uint8_t no_inputs[] = {
        0x48, 0xc7, 0xc0, 0x00, 0x00, 0x00, 0x00, /* mov rax,0 */
        0x48, 0x83, 0xe0, 0x00                    /* and rax,0 */
    };

    expect_deferred(unsupported_suffix, sizeof unsupported_suffix,
                    SKR_NEURAL_SOURCE_DEFER_PARTIAL_INPUT);
    expect_deferred(truncated, sizeof truncated,
                    SKR_NEURAL_SOURCE_DEFER_INCOMPLETE_INPUT);
    expect_deferred(memory, sizeof memory, SKR_NEURAL_SOURCE_DEFER_MEMORY);
    expect_deferred(conditional_branch, sizeof conditional_branch,
                    SKR_NEURAL_SOURCE_DEFER_CONTROL_FLOW);
    expect_deferred(add, sizeof add, SKR_NEURAL_SOURCE_DEFER_ARITHMETIC);
    expect_deferred(input_carry, sizeof input_carry,
                    SKR_NEURAL_SOURCE_DEFER_INPUT_FLAG);
    expect_deferred(extra_output, sizeof extra_output,
                    SKR_NEURAL_SOURCE_DEFER_MULTIPLE_OUTPUTS);
    expect_deferred(narrow, sizeof narrow,
                    SKR_NEURAL_SOURCE_DEFER_NARROW_REGISTER);
    expect_deferred(four_inputs, sizeof four_inputs,
                    SKR_NEURAL_SOURCE_DEFER_INPUT_LIMIT);
    expect_deferred(missing_flags, sizeof missing_flags,
                    SKR_NEURAL_SOURCE_DEFER_FLAG_CONTRACT);
    expect_deferred(unsupported_constant, sizeof unsupported_constant,
                    SKR_NEURAL_SOURCE_DEFER_UNSUPPORTED_VALUE);
    expect_deferred(dead_dependency, sizeof dead_dependency,
                    SKR_NEURAL_SOURCE_DEFER_DEAD_GRAPH);
    expect_deferred(no_inputs, sizeof no_inputs,
                    SKR_NEURAL_SOURCE_DEFER_NO_INPUTS);
}

static void complexity_limits(void) {
    uint8_t maximum_nodes[3 + 3 * 62];
    size_t maximum_size = 0;
    maximum_nodes[maximum_size++] = 0x48;
    maximum_nodes[maximum_size++] = 0x89;
    maximum_nodes[maximum_size++] = 0xf8; /* mov rax,rdi */
    for (unsigned index = 0; index < 62; ++index) {
        maximum_nodes[maximum_size++] = 0x48;
        maximum_nodes[maximum_size++] = 0x31;
        maximum_nodes[maximum_size++] = 0xf0; /* xor rax,rsi */
    }
    CHECK(maximum_size == sizeof maximum_nodes);
    const SkrNeuralSourceCertificate maximum =
        certify(maximum_nodes, maximum_size, UINT64_C(0x8000));
    CHECK(maximum.node_count == SKR_NEURAL_MAX_NODES);
    CHECK(maximum.output_node == SKR_NEURAL_MAX_NODES - 1);
    CHECK(maximum.direct_cost == 62);
    CHECK(maximum.truth_table == UINT64_C(0xa));

    uint8_t too_many_nodes[3 * SKR_X64_MAX_BLOCK_INSTRUCTIONS];
    size_t size = 0;
    too_many_nodes[size++] = 0x48;
    too_many_nodes[size++] = 0x89;
    too_many_nodes[size++] = 0xf8; /* mov rax,rdi */
    for (unsigned index = 1; index < SKR_X64_MAX_BLOCK_INSTRUCTIONS;
         ++index) {
        too_many_nodes[size++] = 0x48;
        too_many_nodes[size++] = 0x31;
        too_many_nodes[size++] = 0xf0; /* xor rax,rsi */
    }
    CHECK(size == sizeof too_many_nodes);
    expect_deferred(too_many_nodes, size,
                    SKR_NEURAL_SOURCE_DEFER_NODE_LIMIT);

    uint8_t too_many_instructions[SKR_X64_MAX_BLOCK_INSTRUCTIONS + 1];
    memset(too_many_instructions, 0x90, sizeof too_many_instructions);
    expect_deferred(too_many_instructions, sizeof too_many_instructions,
                    SKR_NEURAL_SOURCE_DEFER_INSTRUCTION_LIMIT);
}

static void public_diagnostics(void) {
    CHECK(strcmp(skr_neural_source_status_name(SKR_NEURAL_SOURCE_OK),
                 "ok") == 0);
    CHECK(strcmp(skr_neural_source_status_name((SkrNeuralSourceStatus)99),
                 "unknown") == 0);
    CHECK(strcmp(skr_neural_source_deferred_reason_name(
                     (SkrNeuralSourceDeferredReason)99), "unknown") == 0);
    CHECK(strcmp(skr_neural_source_certificate_field_name(
                     SKR_NEURAL_SOURCE_FIELD_NODE), "node") == 0);
    CHECK(strcmp(skr_neural_source_certificate_field_name(
                     SKR_NEURAL_SOURCE_FIELD_USIR_DIGEST),
                 "usir-digest") == 0);
    CHECK(strcmp(skr_neural_source_certificate_field_name(
                     (SkrNeuralSourceCertificateField)99), "unknown") == 0);

    SkrNeuralSourceCertificate certificate;
    SkrNeuralSourceResult result;
    CHECK(skr_neural_source_certify_x64(NULL, 1, 0, &certificate, &result) ==
          SKR_NEURAL_SOURCE_INVALID_ARGUMENT);
    CHECK(skr_neural_source_verify_x64(absorption, sizeof absorption, 0,
                                        NULL, &result) ==
          SKR_NEURAL_SOURCE_INVALID_ARGUMENT);

    const uint64_t last_valid_pc =
        UINT64_MAX - (uint64_t)sizeof absorption;
    certificate = certify(absorption, sizeof absorption, last_valid_pc);
    CHECK(certificate.next_pc == UINT64_MAX);
    memset(&certificate, 0xa5, sizeof certificate);
    CHECK(skr_neural_source_certify_x64(
              absorption, sizeof absorption, last_valid_pc + 1,
              &certificate, &result) == SKR_NEURAL_SOURCE_INVALID_ARGUMENT);
    CHECK(result.stop_offset == (size_t)-1);
    CHECK(result.failing_instruction == (size_t)-1);
    CHECK(certificate.abi_version == UINT32_C(0xa5a5a5a5));
}

int main(void) {
    absorption_certificate();
    alternate_redundant_sources();
    zero_and_ones_nodes();
    mutation_rejection();
    unsupported_sources();
    complexity_limits();
    public_diagnostics();
    puts("Neural source certificate fresh-lift and fail-closed checks: PASS");
    return 0;
}
