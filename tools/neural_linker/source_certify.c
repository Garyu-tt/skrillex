/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/neural_source.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

enum {
    REQUEST_HEADER_SIZE = 20,
    REQUEST_SOURCE_LIMIT = SKR_X64_MAX_BLOCK_INSTRUCTIONS * 15
};

static const uint8_t request_magic[8] = {
    'S', 'K', 'R', 'N', 'S', 'R', 'C', '1'
};

static uint64_t read_le(const uint8_t *bytes, unsigned width) {
    uint64_t value = 0;
    for (unsigned index = 0; index < width; ++index)
        value |= (uint64_t)bytes[index] << (index * 8u);
    return value;
}

static const char *node_name(uint8_t opcode) {
    switch ((SkrNeuralNodeOpcode)opcode) {
    case SKR_NEURAL_NODE_INPUT: return "INPUT";
    case SKR_NEURAL_NODE_CONST_ZERO: return "CONST_ZERO";
    case SKR_NEURAL_NODE_CONST_ONES: return "CONST_ONES";
    case SKR_NEURAL_NODE_IAND: return "IAND";
    case SKR_NEURAL_NODE_IOR: return "IOR";
    case SKR_NEURAL_NODE_IXOR: return "IXOR";
    default: return NULL;
    }
}

static void print_digest(const uint8_t digest[SKR_NEURAL_SOURCE_DIGEST_SIZE]) {
    for (size_t index = 0; index < SKR_NEURAL_SOURCE_DIGEST_SIZE; ++index)
        printf("%02x", digest[index]);
}

static int print_graph(const SkrNeuralSourceCertificate *certificate) {
    fputs("{\"format\":\"skrillex.bitwise-dag.v1\",\"inputs\":[", stdout);
    for (unsigned index = 0; index < certificate->input_count; ++index) {
        if (index) putchar(',');
        printf("\"%c\"", (int)('x' + index));
    }
    fputs("],\"nodes\":[", stdout);
    for (unsigned index = 0; index < certificate->node_count; ++index) {
        const SkrNeuralNode *node = &certificate->nodes[index];
        const char *name = node_name(node->opcode);
        if (!name) return 0;
        if (index) putchar(',');
        if (node->opcode == SKR_NEURAL_NODE_INPUT) {
            printf("[\"INPUT\",\"%c\"]", (int)('x' + node->first));
        } else if (node->opcode == SKR_NEURAL_NODE_CONST_ZERO) {
            fputs("[\"CONST\",\"zero\"]", stdout);
        } else if (node->opcode == SKR_NEURAL_NODE_CONST_ONES) {
            fputs("[\"CONST\",\"ones\"]", stdout);
        } else {
            printf("[\"%s\",%u,%u]", name, node->first, node->second);
        }
    }
    printf("],\"output\":%u}", certificate->output_node);
    return 1;
}

static int print_certificate(const SkrNeuralSourceCertificate *certificate) {
    fputs("{\"format\":\"skrillex.x64-neural-source-certificate.v1\","
          "\"status\":\"certified\",\"certificate\":{", stdout);
    printf("\"abi_version\":%" PRIu32 ",", certificate->abi_version);
    printf("\"source_byte_count\":%" PRIu32 ",\"source_sha256\":\"",
           certificate->source_byte_count);
    print_digest(certificate->source_digest);
    fputs("\",\"usir_sha256\":\"", stdout);
    print_digest(certificate->usir_digest);
    printf("\",\"guest_pc\":%" PRIu64 ",\"next_pc\":%" PRIu64 ",",
           certificate->guest_pc, certificate->next_pc);
    printf("\"truth_table\":%" PRIu64 ",\"direct_cost\":%" PRIu32 ",",
           certificate->truth_table, certificate->direct_cost);
    printf("\"source_instruction_count\":%" PRIu32
           ",\"usir_instruction_count\":%" PRIu32 ",",
           certificate->source_instruction_count,
           certificate->usir_instruction_count);
    printf("\"input_count\":%u,\"input_registers\":[",
           certificate->input_count);
    for (unsigned index = 0; index < certificate->input_count; ++index) {
        if (index) putchar(',');
        printf("%u", certificate->input_registers[index]);
    }
    printf("],\"output_register\":%u,\"width\":%u,"
           "\"flag_policy\":\"%s\",",
           certificate->output_register, certificate->width,
           certificate->flag_policy == SKR_NEURAL_FLAGS_X86_LOGICAL
               ? "x86-logical-result-v1" : "preserve-v1");
    printf("\"effects\":{\"register_dependencies\":\"%08" PRIx32
           "\",\"register_writes\":\"%08" PRIx32
           "\",\"flag_dependencies\":\"%04" PRIx16
           "\",\"flag_writes\":\"%04" PRIx16
           "\",\"flag_undefined\":\"%04" PRIx16 "\"},\"graph\":",
           certificate->register_dependency_mask,
           certificate->register_effect_mask,
           certificate->flag_dependency_mask,
           certificate->flag_effect_mask,
           certificate->flag_undefined_mask);
    if (!print_graph(certificate)) return 0;
    fputs("}}\n", stdout);
    return !ferror(stdout);
}

static int print_deferred(const SkrNeuralSourceResult *result) {
    printf("{\"format\":\"skrillex.x64-neural-source-certificate.v1\","
           "\"status\":\"deferred\",\"reason\":\"%s\","
           "\"lift_status\":\"%s\",\"lift_end\":%u,"
           "\"bytes_consumed\":%zu,\"needs_more\":%u,"
           "\"stop_offset\":%zu,\"failing_usir_instruction\":",
           skr_neural_source_deferred_reason_name(result->deferred_reason),
           usir_status_name(result->lift_status), (unsigned)result->lift_end,
           result->bytes_consumed, result->needs_more,
           result->stop_offset);
    if (result->failing_instruction == SIZE_MAX)
        fputs("null", stdout);
    else
        printf("%zu", result->failing_instruction);
    fputs("}\n", stdout);
    return !ferror(stdout);
}

static int print_failure(SkrNeuralSourceStatus status,
                         const SkrNeuralSourceResult *result) {
    printf("{\"format\":\"skrillex.x64-neural-source-certificate.v1\","
           "\"status\":\"error\",\"error_kind\":\"%s\","
           "\"lift_status\":\"%s\",\"lift_end\":%u,"
           "\"bytes_consumed\":%zu,\"needs_more\":%u}\n",
           skr_neural_source_status_name(status),
           usir_status_name(result->lift_status), (unsigned)result->lift_end,
           result->bytes_consumed, result->needs_more);
    return !ferror(stdout);
}

int main(void) {
#if defined(_WIN32)
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 1;
#endif
    uint8_t header[REQUEST_HEADER_SIZE];
    if (fread(header, 1, sizeof header, stdin) != sizeof header ||
        memcmp(header, request_magic, sizeof request_magic))
        return 1;
    const uint64_t guest_pc = read_le(header + 8, 8);
    const uint64_t encoded_count = read_le(header + 16, 4);
    if (!encoded_count || encoded_count > REQUEST_SOURCE_LIMIT ||
        encoded_count > UINT64_MAX - guest_pc)
        return 1;
    const size_t byte_count = (size_t)encoded_count;
    uint8_t *bytes = malloc(byte_count);
    if (!bytes) return 1;
    int exit_code = 1;
    if (fread(bytes, 1, byte_count, stdin) != byte_count || fgetc(stdin) != EOF)
        goto done;

    SkrNeuralSourceCertificate certificate;
    SkrNeuralSourceResult result;
    const SkrNeuralSourceStatus status = skr_neural_source_certify_x64(
        bytes, byte_count, guest_pc, &certificate, &result);
    if (status == SKR_NEURAL_SOURCE_OK) {
        exit_code = print_certificate(&certificate) ? 0 : 1;
    } else if (status == SKR_NEURAL_SOURCE_DEFERRED) {
        exit_code = print_deferred(&result) ? 2 : 1;
    } else {
        exit_code = print_failure(status, &result) ? 1 : 1;
    }

done:
    free(bytes);
    return exit_code;
}
