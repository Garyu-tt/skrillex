/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/aarch64_emit.h"
#include "skrillex/native_code.h"
#include "skrillex/neural_source.h"

#ifndef SKR_NEURAL_FIXTURE_HEADER
#define SKR_NEURAL_FIXTURE_HEADER "neural_linker_fixture.h"
#endif
#include SKR_NEURAL_FIXTURE_HEADER

#ifndef SKR_NEURAL_EXPECT_OUTPUT_REGISTER
#define SKR_NEURAL_EXPECT_OUTPUT_REGISTER 0
#endif

#ifndef SKR_NEURAL_EXPECT_GUEST_PC
#define SKR_NEURAL_EXPECT_GUEST_PC UINT64_C(0x400000)
#endif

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

static int is_hex_digest(const char *text) {
    if (!text || strlen(text) != 64) return 0;
    for (size_t index = 0; index < 64; ++index)
        if (!((text[index] >= '0' && text[index] <= '9') ||
              (text[index] >= 'a' && text[index] <= 'f')))
            return 0;
    return 1;
}

static void generated_binding_fixture(void) {
    static const uint8_t expected_x86[] = {
        0x48, 0x89, (uint8_t)(0xf8u + SKR_NEURAL_EXPECT_OUTPUT_REGISTER),
        0x48, 0x21, (uint8_t)(0xf0u + SKR_NEURAL_EXPECT_OUTPUT_REGISTER),
        0x48, 0x09, (uint8_t)(0xf8u + SKR_NEURAL_EXPECT_OUTPUT_REGISTER),
        0x48, 0x21, (uint8_t)(0xf0u + SKR_NEURAL_EXPECT_OUTPUT_REGISTER)
    };
    CHECK(SKR_NEURAL_EXPECT_OUTPUT_REGISTER == 0 ||
          SKR_NEURAL_EXPECT_OUTPUT_REGISTER == 2);
    CHECK(skr_neural_fixture_x86_size == sizeof expected_x86);
    CHECK(sizeof skr_neural_fixture_x86 == sizeof expected_x86);
    CHECK(memcmp(skr_neural_fixture_x86, expected_x86,
                 sizeof expected_x86) == 0);
    CHECK(skr_neural_fixture_task_id[0] != '\0');
    CHECK(is_hex_digest(skr_neural_fixture_source_certificate_id));
    CHECK(is_hex_digest(skr_neural_fixture_semantic_class_id));
    CHECK(is_hex_digest(skr_neural_fixture_translation_rule_id));
    CHECK(is_hex_digest(skr_neural_fixture_model_digest));
    CHECK(is_hex_digest(skr_neural_fixture_knowledge_digest));
    CHECK(skr_neural_fixture_source_certificate.guest_pc ==
          SKR_NEURAL_EXPECT_GUEST_PC);

    const SkrNeuralRecipe *recipe = &skr_neural_fixture_recipe;
    CHECK(recipe->abi_version == SKR_NEURAL_RECIPE_ABI_VERSION);
    CHECK(recipe->input_count == 2 && recipe->truth_table == UINT64_C(0x8));
    CHECK(recipe->direct_cost == 1 && recipe->width == 64);
    CHECK(recipe->input_registers[0] == 7); /* RDI */
    CHECK(recipe->input_registers[1] == 6); /* RSI */
    CHECK(recipe->output_register == SKR_NEURAL_EXPECT_OUTPUT_REGISTER);
    CHECK(recipe->flag_policy == SKR_NEURAL_FLAGS_X86_LOGICAL);
    CHECK(recipe->next_pc ==
          SKR_NEURAL_EXPECT_GUEST_PC + skr_neural_fixture_x86_size);

    SkrNeuralResult result;
    CHECK(skr_neural_recipe_validate(recipe, &result) == SKR_NEURAL_OK);
    CHECK(result.computed_truth_table == UINT64_C(0x8));
    CHECK(result.computed_direct_cost == 1);
}

static void invalid_recipe_fixture(void) {
    SkrNeuralResult result;
    SkrNeuralRecipe bad = skr_neural_fixture_recipe;

    bad.abi_version++;
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_UNSUPPORTED_ABI);
    CHECK(result.failing_node == (size_t)-1);

    bad = skr_neural_fixture_recipe;
    bad.truth_table ^= 1;
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_SEMANTIC_MISMATCH);

    bad = skr_neural_fixture_recipe;
    bad.direct_cost++;
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_COST_MISMATCH);

    bad = skr_neural_fixture_recipe;
    bad.input_registers[1] = bad.input_registers[0];
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_MALFORMED_RECIPE);

    bad = skr_neural_fixture_recipe;
    bad.flag_policy = 0xff;
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_MALFORMED_RECIPE);

    SkrNeuralNode nodes[SKR_NEURAL_MAX_NODES];
    CHECK(bad.node_count <= SKR_NEURAL_MAX_NODES);
    memcpy(nodes, skr_neural_fixture_recipe.nodes,
           skr_neural_fixture_recipe.node_count * sizeof nodes[0]);
    size_t binary = 0;
    while (binary < skr_neural_fixture_recipe.node_count &&
           nodes[binary].opcode < SKR_NEURAL_NODE_IAND)
        ++binary;
    CHECK(binary < skr_neural_fixture_recipe.node_count);
    nodes[binary].first = (uint8_t)binary;
    bad = skr_neural_fixture_recipe;
    bad.nodes = nodes;
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_MALFORMED_RECIPE);
    CHECK(result.failing_node == binary);

    memcpy(nodes, skr_neural_fixture_recipe.nodes,
           skr_neural_fixture_recipe.node_count * sizeof nodes[0]);
    nodes[skr_neural_fixture_recipe.node_count] =
        (SkrNeuralNode){SKR_NEURAL_NODE_IOR, 0, 1, 0};
    bad = skr_neural_fixture_recipe;
    bad.nodes = nodes;
    ++bad.node_count;
    CHECK(skr_neural_recipe_validate(&bad, &result) ==
          SKR_NEURAL_MALFORMED_RECIPE);
    CHECK(result.failing_node == (size_t)bad.node_count - 1);

    UsirProgram unchanged;
    usir_program_init(&unchanged);
    const UsirValue value = usir_emit_value(
        &unchanged, USIR_OP_CONSTANT, usir_type_integer(64), NULL, 0, 7, 0);
    CHECK(value && unchanged.instruction_count == 1);
    bad = skr_neural_fixture_recipe;
    bad.truth_table ^= 1;
    CHECK(skr_neural_recipe_build_usir(&bad, &unchanged, &result) ==
          SKR_NEURAL_SEMANTIC_MISMATCH);
    CHECK(unchanged.instruction_count == 1 && unchanged.value_count == 1);
    usir_program_free(&unchanged);

    CHECK(strcmp(skr_neural_status_name(SKR_NEURAL_OK), "ok") == 0);
    CHECK(strcmp(skr_neural_status_name((SkrNeuralStatus)99), "unknown") == 0);
}

static void overlapping_borrowed_recipe_fixture(void) {
    const size_t instruction_capacity = 64;
    void *storage = calloc(instruction_capacity, sizeof(UsirInstruction));
    UsirType *types = calloc(instruction_capacity, sizeof *types);
    CHECK(storage && types);
    memcpy(storage, skr_neural_fixture_recipe.nodes,
           skr_neural_fixture_recipe.node_count * sizeof(SkrNeuralNode));

    SkrNeuralRecipe overlapping = skr_neural_fixture_recipe;
    overlapping.nodes = storage;
    UsirProgram program;
    memset(&program, 0, sizeof program);
    CHECK(usir_program_init_borrowed(&program, storage, instruction_capacity,
                                     types, instruction_capacity) ==
          USIR_STATUS_OK);
    SkrNeuralResult result;
    CHECK(skr_neural_recipe_build_usir(&overlapping, &program, &result) ==
          SKR_NEURAL_OK);
    CHECK(usir_validate(&program, NULL, 0) == USIR_STATUS_OK);
    usir_program_free(&program);
    free(types);
    free(storage);
}

static UsirMachine initial_machine(uint64_t x, uint64_t y, uint64_t z) {
    UsirMachine machine;
    memset(&machine, 0, sizeof machine);
    for (unsigned index = 0; index < 32; ++index)
        machine.registers[index] =
            UINT64_C(0x9e3779b97f4a7c15) * (index + 1u) ^
            UINT64_C(0x6a09e667f3bcc909);
    const SkrNeuralRecipe *recipe = &skr_neural_fixture_recipe;
    machine.registers[recipe->input_registers[0]] = x;
    machine.registers[recipe->input_registers[1]] = y;
    for (unsigned index = 0; index < 32; ++index) {
        if (index != recipe->input_registers[0] &&
            index != recipe->input_registers[1] &&
            index != recipe->output_register) {
            machine.registers[index] = z;
            break;
        }
    }
    machine.flags = UINT64_C(0x55);
    machine.defined_flags = (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
    machine.next_pc = UINT64_C(0xdeadbeefcafebabe);
    machine.exception = UINT32_C(0x12345678);
    machine.exited = 1;
    machine.memory_base = UINT64_C(0x100000000);
    return machine;
}

static void check_machine_equal(const UsirMachine *left,
                                const UsirMachine *right) {
    CHECK(memcmp(left, right, sizeof *left) == 0);
}

static void check_case(const UsirProgram *source,
                       const UsirProgram *learned,
                       const uint8_t *native_code,
                       size_t native_size,
                       uint64_t x, uint64_t y, uint64_t z) {
    UsirMachine initial = initial_machine(x, y, z);
    UsirMachine reference = initial;
    UsirMachine synthesized = initial;
    CHECK(usir_execute(source, &reference, NULL) == USIR_STATUS_OK);
    CHECK(usir_execute(learned, &synthesized, NULL) == USIR_STATUS_OK);
    CHECK(reference.registers[skr_neural_fixture_recipe.output_register] ==
          (x & y));
    check_machine_equal(&reference, &synthesized);

    UsirMachine native = initial;
    SkrNativeCodeResult native_result;
    const SkrNativeCodeCapability capability = skr_native_code_capability();
    const SkrNativeCodeStatus status = skr_native_code_execute_machine(
        native_code, native_size, &native, &native_result);
#if defined(__aarch64__) && defined(__linux__)
    CHECK(capability == SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT);
    CHECK(status == SKR_NATIVE_CODE_OK);
    CHECK(native_result.executed &&
          native_result.machine_status == USIR_STATUS_OK);
    check_machine_equal(&native, &reference);
#else
    CHECK(capability == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE);
    CHECK(status == SKR_NATIVE_CODE_UNAVAILABLE);
    CHECK(!native_result.executed);
    check_machine_equal(&native, &initial);
#endif
}

static void x86_usir_native_fixture(void) {
    const SkrNeuralRecipe *recipe = &skr_neural_fixture_recipe;
    const uint64_t guest_pc = recipe->next_pc - skr_neural_fixture_x86_size;
    CHECK(guest_pc == SKR_NEURAL_EXPECT_GUEST_PC);

    SkrNeuralSourceResult source_result;
    CHECK(skr_neural_source_verify_x64(
              skr_neural_fixture_x86, skr_neural_fixture_x86_size, guest_pc,
              &skr_neural_fixture_source_certificate, &source_result) ==
          SKR_NEURAL_SOURCE_OK);
    CHECK(source_result.mismatch_field == SKR_NEURAL_SOURCE_FIELD_NONE);

    UsirProgram source;
    usir_program_init(&source);
    SkrX64LiftResult lift;
    CHECK(skr_x64_lift_block(skr_neural_fixture_x86,
                             skr_neural_fixture_x86_size, guest_pc,
                             &source, &lift) == USIR_STATUS_OK);
    CHECK(lift.status == USIR_STATUS_OK);
    CHECK(lift.end == SKR_X64_LIFT_INPUT_END);
    CHECK(lift.bytes_consumed == skr_neural_fixture_x86_size);
    CHECK(lift.instruction_count == 4);
    CHECK(lift.fallthrough_pc == recipe->next_pc &&
          lift.branch_pc == recipe->next_pc);
    CHECK(usir_validate(&source, NULL, 0) == USIR_STATUS_OK);

    UsirProgram learned;
    usir_program_init(&learned);
    SkrNeuralResult neural;
    CHECK(skr_neural_recipe_build_usir(recipe, &learned, &neural) ==
          SKR_NEURAL_OK);
    CHECK(usir_validate(&learned, NULL, 0) == USIR_STATUS_OK);

    SkrAarch64EmitResult emit;
    CHECK(skr_aarch64_emit_machine(&learned, NULL, 0, &emit) ==
          SKR_AARCH64_EMIT_OK);
    CHECK(emit.code_size && emit.code_size <= SKR_NATIVE_CODE_MAX_SIZE);
    uint8_t *native_code = malloc(emit.code_size);
    CHECK(native_code);
    CHECK(skr_aarch64_emit_machine(&learned, native_code, emit.code_size,
                                   &emit) == SKR_AARCH64_EMIT_OK);

    for (unsigned assignment = 0; assignment < 8; ++assignment) {
        const uint64_t x = (assignment & 1u) ? UINT64_MAX : 0;
        const uint64_t y = (assignment & 2u) ? UINT64_MAX : 0;
        const uint64_t z = (assignment & 4u) ? UINT64_MAX : 0;
        check_case(&source, &learned, native_code, emit.code_size, x, y, z);
    }
    static const uint64_t edges[][3] = {
        {UINT64_C(0x0123456789abcdef), UINT64_C(0xfedcba9876543210),
         UINT64_C(0xaaaaaaaaaaaaaaaa)},
        {UINT64_C(0x8000000000000000), UINT64_C(0x7fffffffffffffff),
         UINT64_C(0x0000000000000001)},
        {UINT64_C(0x5555555555555555), UINT64_C(0x3333333333333333),
         UINT64_C(0x0f0f0f0f0f0f0f0f)},
        {UINT64_C(0xffff0000ffff0000), UINT64_C(0x00ffff0000ffff00),
         UINT64_C(0x13579bdf2468ace0)},
        {UINT64_C(0x0000000000000001), UINT64_C(0), UINT64_MAX},
    };
    for (size_t index = 0; index < sizeof edges / sizeof edges[0]; ++index)
        check_case(&source, &learned, native_code, emit.code_size,
                   edges[index][0], edges[index][1], edges[index][2]);

    free(native_code);
    usir_program_free(&learned);
    usir_program_free(&source);
}

int main(void) {
    generated_binding_fixture();
    invalid_recipe_fixture();
    overlapping_borrowed_recipe_fixture();
    x86_usir_native_fixture();
    puts("Neural Linker verified recipe and x86-64 USIR parity: PASS");
#if defined(__aarch64__) && defined(__linux__)
    puts("Neural Linker learned AArch64 native execution: PASS");
#else
    puts("Neural Linker native execution unavailable on this host: PASS");
#endif
    return 0;
}
