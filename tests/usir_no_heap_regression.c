/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/usir.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void borrowed_execution_uses_only_caller_storage(void) {
    UsirProgram program;
    UsirInstruction instructions[4];
    UsirType value_types[4];
    uint64_t scratch[5] = {0};
    UsirMachine machine;
    uint64_t returned = 0;

    memset(instructions, 0, sizeof instructions);
    memset(value_types, 0, sizeof value_types);
    memset(&machine, 0, sizeof machine);

    assert(usir_program_init_borrowed(&program, instructions, 4,
                                      value_types, 4) == USIR_STATUS_OK);
    const UsirType i32 = usir_type_integer(32);
    const UsirValue value = usir_emit_value(
        &program, USIR_OP_CONSTANT, i32, NULL, 0, 42, 0);
    assert(value == 1);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &value, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, NULL, 0) == USIR_STATUS_OK);
    assert(usir_execute_with_scratch(&program, &machine, &returned,
                                     scratch, 5) == USIR_STATUS_OK);
    assert(returned == 42);

    usir_program_reset(&program);
    assert(program.instructions == instructions);
    assert(program.value_types == value_types);
    assert(program.instruction_capacity == 4);
    assert(program.value_capacity == 4);
    usir_program_free(&program);

    instructions[0].opcode = 0x55aa;
    value_types[0].bits = 0x1234;
    assert(instructions[0].opcode == 0x55aa);
    assert(value_types[0].bits == 0x1234);
}

static void borrowed_capacity_failure_is_atomic(void) {
    UsirProgram program;
    UsirInstruction instructions[2];
    UsirType value_types[2];
    memset(instructions, 0, sizeof instructions);
    memset(value_types, 0, sizeof value_types);
    instructions[1].opcode = 0x55aa;
    value_types[1].bits = 0x1234;

    assert(usir_program_init_borrowed(&program, instructions, 1,
                                      value_types, 1) == USIR_STATUS_OK);
    const UsirType i32 = usir_type_integer(32);
    assert(usir_emit_value(&program, USIR_OP_CONSTANT, i32,
                           NULL, 0, 7, 0) == 1);
    assert(usir_emit_value(&program, USIR_OP_CONSTANT, i32,
                           NULL, 0, 8, 0) == 0);
    assert(program.status == USIR_STATUS_OUT_OF_MEMORY);
    assert(program.instruction_count == 1);
    assert(program.value_count == 1);
    assert(instructions[1].opcode == 0x55aa);
    assert(value_types[1].bits == 0x1234);
    usir_program_free(&program);
}

int main(void) {
    borrowed_execution_uses_only_caller_storage();
    borrowed_capacity_failure_is_atomic();
    puts("USIR no-heap borrowed-storage regressions passed");
    return 0;
}
