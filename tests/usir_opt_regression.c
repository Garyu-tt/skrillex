/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/usir_opt.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t random_state = UINT32_C(0x91e10da5);

static uint32_t next_random(void) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static UsirValue constant(UsirProgram *program, UsirType type,
                          uint64_t value) {
    return usir_emit_value(program, USIR_OP_CONSTANT, type, NULL, 0, value, 0);
}

static UsirValue binary(UsirProgram *program, UsirOpcode opcode,
                        UsirType type, UsirValue left, UsirValue right) {
    UsirValue inputs[2] = {left, right};
    return usir_emit_value(program, opcode, type, inputs, 2, 0, 0);
}

static uint64_t execute(UsirProgram *program, UsirMachine *machine,
                        UsirStatus expected) {
    uint64_t returned = UINT64_C(0xdeadbeefdeadbeef);
    assert(usir_execute(program, machine, &returned) == expected);
    return returned;
}

static void differential_constants_fixture(void) {
    static const UsirOpcode operations[] = {
        USIR_OP_IADD, USIR_OP_ISUB, USIR_OP_IMUL, USIR_OP_IAND,
        USIR_OP_IOR,  USIR_OP_IXOR, USIR_OP_SHL,  USIR_OP_LSHR,
        USIR_OP_ASHR, USIR_OP_ICMP_EQ, USIR_OP_ICMP_ULT,
        USIR_OP_ICMP_SLT};
    for (unsigned iteration = 0; iteration < 1024; ++iteration) {
        UsirProgram program;
        UsirMachine before_machine;
        UsirMachine after_machine;
        usir_program_init(&program);
        UsirType i32 = usir_type_integer(32);
        UsirOpcode opcode = operations[iteration %
            (sizeof operations / sizeof operations[0])];
        uint32_t left_bits = next_random();
        uint32_t right_bits = next_random();
        if (opcode == USIR_OP_SHL || opcode == USIR_OP_LSHR ||
            opcode == USIR_OP_ASHR)
            right_bits &= 31;
        UsirValue left = constant(&program, i32, left_bits);
        UsirValue right = constant(&program, i32, right_bits);
        UsirType result_type = opcode == USIR_OP_ICMP_EQ ||
                                       opcode == USIR_OP_ICMP_ULT ||
                                       opcode == USIR_OP_ICMP_SLT
                                   ? usir_type_integer(1)
                                   : i32;
        UsirValue value = binary(&program, opcode, result_type, left, right);
        assert(left && right && value);
        assert(usir_emit_effect(&program, USIR_OP_RETURN, &value, 1, 0, 0) ==
               USIR_STATUS_OK);
        memset(&before_machine, 0, sizeof before_machine);
        uint64_t before = execute(&program, &before_machine, USIR_STATUS_OK);
        SkrUsirOptimizeResult result;
        assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
        assert(result.folded_instructions == 1);
        assert(program.instructions[2].opcode == USIR_OP_CONSTANT);
        memset(&after_machine, 0, sizeof after_machine);
        uint64_t after = execute(&program, &after_machine, USIR_STATUS_OK);
        assert(before == after);
        usir_program_free(&program);
    }
}

static void state_and_undefined_fixture(void) {
    UsirProgram program;
    UsirMachine machine;
    SkrUsirOptimizeResult result;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirValue state = usir_emit_value(&program, USIR_OP_GET_REGISTER, i32,
                                      NULL, 0, 0, 3);
    UsirValue one = constant(&program, i32, 1);
    UsirValue sum = binary(&program, USIR_OP_IADD, i32, state, one);
    assert(state && one && sum);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &sum, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
    assert(result.folded_instructions == 0);
    memset(&machine, 0, sizeof machine);
    machine.registers[3] = 41;
    assert(execute(&program, &machine, USIR_STATUS_OK) == 42);

    usir_program_reset(&program);
    UsirValue value = constant(&program, i32, UINT32_C(0x80000000));
    UsirValue shift = constant(&program, i32, 32);
    UsirValue shifted = binary(&program, USIR_OP_ASHR, i32, value, shift);
    assert(value && shift && shifted);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &shifted, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
    assert(result.folded_instructions == 0);
    assert(program.instructions[2].opcode == USIR_OP_ASHR);
    memset(&machine, 0, sizeof machine);
    (void)execute(&program, &machine, USIR_STATUS_UNDEFINED_VALUE);

    usir_program_reset(&program);
    UsirValue schema_inputs[USIR_MAX_INPUTS];
    for (unsigned index = 0; index < USIR_MAX_INPUTS; ++index) {
        schema_inputs[index] = constant(&program, i32, index + 1);
        assert(schema_inputs[index]);
    }
    UsirValue sample = usir_emit_value(
        &program, USIR_OP_GPU_TEXTURE_SAMPLE, i32, schema_inputs,
        USIR_MAX_INPUTS, 0, 0);
    assert(sample);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &sample, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
    assert(result.folded_instructions == 0);
    assert(program.instructions[USIR_MAX_INPUTS].opcode ==
           USIR_OP_GPU_TEXTURE_SAMPLE);
    memset(&machine, 0, sizeof machine);
    (void)execute(&program, &machine, USIR_STATUS_UNSUPPORTED);
    usir_program_free(&program);
}

static void flag_primitive_fixture(void) {
    UsirProgram program;
    UsirMachine machine;
    SkrUsirOptimizeResult result;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirType i1 = usir_type_integer(1);
    UsirValue left = constant(&program, i32, UINT32_MAX);
    UsirValue right = constant(&program, i32, 1);
    UsirValue sum = binary(&program, USIR_OP_IADD, i32, left, right);
    UsirValue inputs[3] = {left, right, sum};
    UsirValue carry = usir_emit_value(&program, USIR_OP_CARRY_ADD, i1,
                                      inputs, 3, 0, 0);
    assert(left && right && sum && carry);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &carry, 1, 0, 0) ==
           USIR_STATUS_OK);
    memset(&machine, 0, sizeof machine);
    uint64_t before = execute(&program, &machine, USIR_STATUS_OK);
    assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
    assert(result.folded_instructions == 2);
    memset(&machine, 0, sizeof machine);
    assert(before == 1 && execute(&program, &machine, USIR_STATUS_OK) == before);
    usir_program_free(&program);
}

static void dead_values_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirType i1 = usir_type_integer(1);
    UsirValue unused = constant(&program, i32, 99);
    UsirValue a = constant(&program, i32, 41);
    UsirValue b = constant(&program, i32, 1);
    assert(unused && a && b);
    UsirValue sum = binary(&program, USIR_OP_IADD, i32, a, b);
    assert(sum);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &sum, 1, 0, 0) ==
           USIR_STATUS_OK);
    UsirMachine machine = {0};
    assert(execute(&program, &machine, USIR_STATUS_OK) == 42);
    assert(skr_usir_fold_constants(&program, NULL) == USIR_STATUS_OK);
    size_t removed;
    assert(skr_usir_eliminate_dead_values(&program, &removed) == USIR_STATUS_OK);
    assert(removed == 3 && program.value_count == 1 &&
           program.instruction_count == 2);
    assert(program.instructions[1].inputs[0] == 1);
    assert(execute(&program, &machine, USIR_STATUS_OK) == 42);

    usir_program_reset(&program);
    UsirValue reg = usir_emit_value(&program, USIR_OP_GET_REGISTER, i32,
                                   NULL, 0, 0, 0);
    UsirValue count = constant(&program, i32, 32);
    assert(reg && count && binary(&program, USIR_OP_ASHR, i32, reg, count));
    UsirValue flag = usir_emit_value(&program, USIR_OP_GET_FLAG, i1, NULL, 0,
                                    0, USIR_FLAG_ZERO);
    assert(flag);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_usir_eliminate_dead_values(&program, &removed) == USIR_STATUS_OK);
    assert(removed == 0 && program.instructions[3].opcode == USIR_OP_GET_FLAG);
    (void)execute(&program, &machine, USIR_STATUS_UNDEFINED_VALUE);

    usir_program_reset(&program);
    UsirValue schema = usir_emit_value(&program, USIR_OP_GPU_THREAD_ID, i32,
                                      NULL, 0, 0, 0);
    assert(schema);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_usir_eliminate_dead_values(&program, &removed) == USIR_STATUS_OK);
    assert(removed == 0);
    (void)execute(&program, &machine, USIR_STATUS_UNSUPPORTED);
    usir_program_free(&program);
}

static void same_operand_fixture(void) {
    static const UsirOpcode operations[] = {
        USIR_OP_ISUB, USIR_OP_IXOR, USIR_OP_ICMP_EQ, USIR_OP_ICMP_ULT,
        USIR_OP_ICMP_SLT};
    UsirProgram program;
    usir_program_init(&program);
    UsirType i8 = usir_type_integer(8);
    UsirType i1 = usir_type_integer(1);
    for (size_t op = 0; op < sizeof operations / sizeof operations[0]; ++op) {
        usir_program_reset(&program);
        UsirValue reg = usir_emit_value(&program, USIR_OP_GET_REGISTER, i8,
                                       NULL, 0, 0, 0);
        UsirValue computed = binary(&program, operations[op], op < 2 ? i8 : i1,
                                     reg, reg);
        assert(reg && computed);
        assert(usir_emit_effect(&program, USIR_OP_RETURN, &computed, 1, 0, 0) ==
               USIR_STATUS_OK);
        for (unsigned value = 0; value < 256; ++value) {
            UsirMachine machine = {0};
            machine.registers[0] = value;
            assert(execute(&program, &machine, USIR_STATUS_OK) == (op == 2));
        }
        SkrUsirOptimizeResult result;
        assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
        assert(result.folded_instructions == 1);
        size_t removed;
        assert(skr_usir_eliminate_dead_values(&program, &removed) == USIR_STATUS_OK);
        assert(removed == 1);
        UsirMachine machine = {0};
        assert(execute(&program, &machine, USIR_STATUS_OK) == (op == 2));
    }

    usir_program_reset(&program);
    UsirValue flag = usir_emit_value(&program, USIR_OP_GET_FLAG, i1, NULL, 0,
                                    0, USIR_FLAG_ZERO);
    UsirValue xor_value = binary(&program, USIR_OP_IXOR, i1, flag, flag);
    assert(flag && xor_value);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &xor_value, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_usir_fold_constants(&program, NULL) == USIR_STATUS_OK);
    size_t removed;
    assert(skr_usir_eliminate_dead_values(&program, &removed) == USIR_STATUS_OK);
    assert(removed == 0);
    UsirMachine machine = {0};
    (void)execute(&program, &machine, USIR_STATUS_UNDEFINED_VALUE);
    usir_program_free(&program);
}

static void integer_extension_optimization_fixture(UsirOpcode opcode) {
    UsirProgram program;
    usir_program_init(&program);
    UsirType i64 = usir_type_integer(64);
    UsirValue narrow = constant(&program, usir_type_integer(8), UINT64_C(0xdeadbeef81));
    UsirValue reg = usir_emit_value(&program, USIR_OP_GET_REGISTER, usir_type_integer(32),
                                    NULL, 0, 0, 1);
    UsirValue dead = usir_emit_value(&program, opcode, i64, &reg, 1, 0, 0);
    UsirValue live = usir_emit_value(&program, opcode, i64, &narrow, 1, 0, 0);
    assert(narrow && reg && dead && live);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &live, 1, 0, 0) == USIR_STATUS_OK);
    UsirMachine machine = {0};
    uint64_t expected = opcode == USIR_OP_SIGN_EXTEND ? UINT64_C(0xffffffffffffff81) : 0x81;
    assert(execute(&program, &machine, USIR_STATUS_OK) == expected);

    SkrUsirOptimizeResult result;
    assert(skr_usir_fold_constants(&program, &result) == USIR_STATUS_OK);
    assert(result.folded_instructions == 1 && program.instructions[3].opcode == USIR_OP_CONSTANT);
    assert(program.instructions[3].immediate == expected);
    size_t removed;
    assert(skr_usir_eliminate_dead_values(&program, &removed) == USIR_STATUS_OK);
    assert(removed == 3 && program.instruction_count == 2);
    assert(execute(&program, &machine, USIR_STATUS_OK) == expected);
    usir_program_free(&program);
}

/* A flag read after a write of the same flag takes the written value; after a
 * conditional write or an undefinition it still reads the machine. */
static void flag_forwarding_fixture(void) {
    static const UsirOpcode between[] = {USIR_OP_INVALID, USIR_OP_SET_FLAG_IF,
                                         USIR_OP_UNDEFINE_FLAG};
    for (unsigned kind = 0; kind < 3; ++kind) {
        UsirProgram program;
        usir_program_init(&program);
        const UsirType i1 = usir_type_integer(1), i64 = usir_type_integer(64);
        UsirValue one = constant(&program, i1, 1);
        UsirValue zero = constant(&program, i1, 0);
        assert(usir_emit_effect(&program, USIR_OP_SET_FLAG, &one, 1, 0,
                                USIR_FLAG_ZERO) == USIR_STATUS_OK);
        if (between[kind] == USIR_OP_SET_FLAG_IF) {
            const UsirValue inputs[] = {one, zero};
            assert(usir_emit_effect(&program, USIR_OP_SET_FLAG_IF, inputs, 2, 0,
                                    USIR_FLAG_ZERO) == USIR_STATUS_OK);
        } else if (between[kind] == USIR_OP_UNDEFINE_FLAG) {
            assert(usir_emit_effect(&program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                                    USIR_FLAG_ZERO) == USIR_STATUS_OK);
        }
        UsirValue read = usir_emit_value(&program, USIR_OP_GET_FLAG, i1, NULL, 0, 0,
                                         USIR_FLAG_ZERO);
        const UsirValue choose[] = {read, constant(&program, i64, 1),
                                    constant(&program, i64, 0)};
        UsirValue wide = usir_emit_value(&program, USIR_OP_SELECT, i64, choose, 3, 0, 0);
        assert(read && wide);
        assert(usir_emit_effect(&program, USIR_OP_RETURN, &wide, 1, 0, 0) == USIR_STATUS_OK);

        const UsirStatus expected = kind == 2 ? USIR_STATUS_UNDEFINED_VALUE : USIR_STATUS_OK;
        UsirMachine before = {0}, after = {0};
        const uint64_t was = execute(&program, &before, expected);
        size_t forwarded = 99;
        assert(skr_usir_forward_flags(&program, &forwarded) == USIR_STATUS_OK);
        assert(forwarded == (kind == 0));
        assert(usir_validate(&program, NULL, 0) == USIR_STATUS_OK);
        assert(execute(&program, &after, expected) == was);
        assert(before.flags == after.flags && before.defined_flags == after.defined_flags);
        if (kind == 0) assert(was == 1);
        if (kind == 1) assert(was == 0);
        usir_program_reset(&program);
    }
}

int main(void) {
    differential_constants_fixture();
    state_and_undefined_fixture();
    flag_primitive_fixture();
    dead_values_fixture();
    same_operand_fixture();
    flag_forwarding_fixture();
    integer_extension_optimization_fixture(USIR_OP_ZERO_EXTEND);
    integer_extension_optimization_fixture(USIR_OP_SIGN_EXTEND);
    puts("USIR conservative constant folding fixtures: PASS");
    return 0;
}
