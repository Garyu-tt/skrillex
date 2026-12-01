/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main skrillex_runtime_main
#include "../source/main.c"
#undef main

#include "skrillex/usir.h"
#include "skrillex/x86_lift.h"

#include <assert.h>
#include <stdio.h>

static uint64_t flag_bit(UsirFlag flag) { return UINT64_C(1) << flag; }

static uint64_t legacy_flags(void) {
    return (cflag ? flag_bit(USIR_FLAG_CARRY) : 0) |
           (pflag ? flag_bit(USIR_FLAG_PARITY) : 0) |
           (aflag ? flag_bit(USIR_FLAG_AUXILIARY) : 0) |
           (zflag ? flag_bit(USIR_FLAG_ZERO) : 0) |
           (sflag ? flag_bit(USIR_FLAG_SIGN) : 0) |
           (oflag ? flag_bit(USIR_FLAG_OVERFLOW) : 0) |
           (dflag ? flag_bit(USIR_FLAG_DIRECTION) : 0);
}

static void set_legacy_flags(uint64_t flags) {
    cflag = !!(flags & flag_bit(USIR_FLAG_CARRY));
    pflag = !!(flags & flag_bit(USIR_FLAG_PARITY));
    aflag = !!(flags & flag_bit(USIR_FLAG_AUXILIARY));
    zflag = !!(flags & flag_bit(USIR_FLAG_ZERO));
    sflag = !!(flags & flag_bit(USIR_FLAG_SIGN));
    oflag = !!(flags & flag_bit(USIR_FLAG_OVERFLOW));
    dflag = !!(flags & flag_bit(USIR_FLAG_DIRECTION));
}

static void legacy_begin(const uint8_t *code, size_t code_size,
                         uint32_t eax, uint32_t ecx, uint64_t flags) {
    base = 0x00400000u;
    size = 4096;
    image = calloc(1, size);
    stack = calloc(1, STACKSIZE);
    assert(image && stack && code_size <= size);
    memcpy(image, code, code_size);
    heap = NULL;
    ip = base;
    memset(r, 0, sizeof r);
    r[0] = eax;
    r[1] = ecx;
    r[4] = BASESTACK + STACKSIZE - 16;
    set_legacy_flags(flags);
    fault = 0;
    steps = 129; /* Keep randomized differential tests quiet. */
    trace_count = 0;
}

static void legacy_end(void) {
    free(image);
    free(stack);
    image = stack = NULL;
    size = 0;
    fault = 0;
}

static void machine_begin(UsirMachine *machine, uint32_t eax, uint32_t ecx,
                          uint64_t flags) {
    memset(machine, 0, sizeof *machine);
    machine->registers[0] = eax;
    machine->registers[1] = ecx;
    machine->registers[4] = BASESTACK + STACKSIZE - 16;
    machine->flags = flags;
    machine->defined_flags = (UINT64_C(1) << USIR_FLAG_COUNT) - 1;
}

static void compare_machine_to_legacy(const UsirMachine *machine) {
    for (unsigned index = 0; index < 8; ++index)
        assert((uint32_t)machine->registers[index] == r[index]);
    uint64_t defined = machine->defined_flags;
    assert(((machine->flags ^ legacy_flags()) & defined) == 0);
}

static void core_ir_fixture(void) {
    UsirProgram program;
    UsirMachine machine;
    uint8_t memory[16] = {0};
    char error[192];
    uint64_t returned = 0;
    usir_program_init(&program);

    UsirType i32 = usir_type_integer(32);
    UsirValue address =
        usir_emit_value(&program, USIR_OP_CONSTANT, i32, NULL, 0, 4, 0);
    UsirValue value = usir_emit_value(&program, USIR_OP_CONSTANT, i32, NULL, 0,
                                      UINT32_C(0x11223344), 0);
    UsirValue store_inputs[2] = {address, value};
    assert(address && value);
    assert(usir_emit_effect(&program, USIR_OP_STORE, store_inputs, 2, 0, 0) ==
           USIR_STATUS_OK);
    UsirValue loaded =
        usir_emit_value(&program, USIR_OP_LOAD, i32, &address, 1, 0, 0);
    assert(loaded);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &loaded, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, error, sizeof error) == USIR_STATUS_OK);
    memset(&machine, 0, sizeof machine);
    machine.memory = memory;
    machine.memory_size = sizeof memory;
    assert(usir_execute(&program, &machine, &returned) == USIR_STATUS_OK);
    assert(returned == UINT32_C(0x11223344));
    assert(memory[4] == 0x44 && memory[5] == 0x33 && memory[6] == 0x22 &&
           memory[7] == 0x11);

    program.instructions[3].inputs[0] = 9999;
    assert(usir_validate(&program, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);
    program.instructions[3].inputs[0] = loaded;
    usir_program_reset(&program);
    UsirValue thread_id = usir_emit_value(
        &program, USIR_OP_GPU_THREAD_ID, i32, NULL, 0, 0, 0);
    assert(thread_id);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &thread_id, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, error, sizeof error) == USIR_STATUS_OK);
    memset(&machine, 0, sizeof machine);
    assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_UNSUPPORTED);
    assert(!usir_opcode_is_executable(USIR_OP_GPU_THREAD_ID));
    assert(usir_opcode_is_executable(USIR_OP_IADD));
    usir_program_free(&program);
}

static uint64_t execute_binary_value(UsirOpcode opcode, unsigned bits,
                                     uint64_t left, uint64_t right) {
    UsirProgram program;
    UsirMachine machine;
    uint64_t returned = 0;
    usir_program_init(&program);
    UsirType operand_type = usir_type_integer(bits);
    UsirType result_type = opcode == USIR_OP_ICMP_SLT
                               ? usir_type_integer(1)
                               : operand_type;
    UsirValue left_value = usir_emit_value(
        &program, USIR_OP_CONSTANT, operand_type, NULL, 0, left, 0);
    UsirValue right_value = usir_emit_value(
        &program, USIR_OP_CONSTANT, operand_type, NULL, 0, right, 0);
    UsirValue inputs[2] = {left_value, right_value};
    UsirValue result = usir_emit_value(&program, opcode, result_type, inputs,
                                       2, 0, 0);
    assert(left_value && right_value && result);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &result, 1, 0, 0) ==
           USIR_STATUS_OK);
    memset(&machine, 0, sizeof machine);
    assert(usir_execute(&program, &machine, &returned) == USIR_STATUS_OK);
    usir_program_free(&program);
    return returned;
}

static void portable_signed_integer_fixture(void) {
    assert(execute_binary_value(USIR_OP_ASHR, 1, 1, 0) == 1);
    assert(execute_binary_value(USIR_OP_ASHR, 8, 0x80, 1) == 0xc0);
    assert(execute_binary_value(USIR_OP_ASHR, 8, 0xff, 7) == 0xff);
    assert(execute_binary_value(USIR_OP_ASHR, 32, UINT32_C(0x80000000), 31) ==
           UINT32_MAX);
    assert(execute_binary_value(USIR_OP_ASHR, 64,
                                UINT64_C(0x8000000000000000), 63) ==
           UINT64_MAX);
    assert(execute_binary_value(USIR_OP_ICMP_SLT, 1, 1, 0) == 1);
    assert(execute_binary_value(USIR_OP_ICMP_SLT, 8, 0x80, 0x7f) == 1);
    assert(execute_binary_value(USIR_OP_ICMP_SLT, 32, UINT32_MAX, 0) == 1);
    assert(execute_binary_value(USIR_OP_ICMP_SLT, 64, UINT64_MAX, 0) == 1);
    assert(execute_binary_value(USIR_OP_ICMP_SLT, 64, 0,
                                UINT64_C(0x8000000000000000)) == 0);
}

static void validation_boundary_fixture(void) {
    char error[192];
    UsirProgram malformed;
    memset(&malformed, 0, sizeof malformed);
    malformed.instruction_count = 1;
    assert(usir_validate(&malformed, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);

    UsirInstruction storage = {0};
    malformed.instructions = &storage;
    malformed.instruction_count = 2;
    malformed.instruction_capacity = 1;
    assert(usir_validate(&malformed, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);

    storage.opcode = USIR_OP_RETURN;
    storage.type = usir_type_void();
    UsirType stored_type = usir_type_integer(32);
    malformed.instruction_count = 1;
    malformed.value_types = &stored_type;
    malformed.value_count = 2;
    malformed.value_capacity = 1;
    assert(usir_validate(&malformed, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);

    UsirProgram program;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirValue value =
        usir_emit_value(&program, USIR_OP_CONSTANT, i32, NULL, 0, 7, 0);
    assert(value);
    UsirValue bogus_effect = usir_emit_value(
        &program, USIR_OP_SET_REGISTER, i32, &value, 1, 0, 0);
    assert(bogus_effect);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &bogus_effect, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);

    static const UsirOpcode schema_effects[] = {
        USIR_OP_FENCE, USIR_OP_GPU_BARRIER, USIR_OP_GPU_RESOURCE_STORE};
    for (size_t index = 0;
         index < sizeof schema_effects / sizeof schema_effects[0]; ++index) {
        usir_program_reset(&program);
        UsirValue bogus_schema_effect = usir_emit_value(
            &program, schema_effects[index], i32, NULL, 0, 0, 0);
        assert(bogus_schema_effect);
        assert(usir_emit_effect(&program, USIR_OP_RETURN,
                                &bogus_schema_effect, 1, 0, 0) ==
               USIR_STATUS_OK);
        assert(usir_validate(&program, error, sizeof error) ==
               USIR_STATUS_INVALID_PROGRAM);
    }

    usir_program_reset(&program);
    assert(usir_emit_effect(&program, USIR_OP_GPU_THREAD_ID,
                            NULL, 0, 0, 0) == USIR_STATUS_OK);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);

    usir_program_reset(&program);
    UsirValue address =
        usir_emit_value(&program, USIR_OP_CONSTANT, i32, NULL, 0, 0, 0);
    UsirValue narrow = usir_emit_value(
        &program, USIR_OP_CONSTANT, usir_type_integer(12), NULL, 0, 0xabc, 0);
    UsirValue store_inputs[2] = {address, narrow};
    assert(address && narrow);
    assert(usir_emit_effect(&program, USIR_OP_STORE, store_inputs, 2, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, error, sizeof error) ==
           USIR_STATUS_INVALID_PROGRAM);

    usir_program_reset(&program);
    address =
        usir_emit_value(&program, USIR_OP_CONSTANT, i32, NULL, 0, 0, 0);
    UsirValue byte = usir_emit_value(
        &program, USIR_OP_CONSTANT, usir_type_integer(8), NULL, 0, 0xaa, 0);
    store_inputs[0] = address;
    store_inputs[1] = byte;
    assert(address && byte);
    assert(usir_emit_effect(&program, USIR_OP_STORE, store_inputs, 2, 0, 0) ==
           USIR_STATUS_OK);
    UsirValue thread_id = usir_emit_value(
        &program, USIR_OP_GPU_THREAD_ID, i32, NULL, 0, 0, 0);
    assert(thread_id);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &thread_id, 1, 0, 0) ==
           USIR_STATUS_OK);
    assert(usir_validate(&program, error, sizeof error) == USIR_STATUS_OK);
    uint8_t memory = 0x55;
    UsirMachine machine;
    memset(&machine, 0, sizeof machine);
    machine.memory = &memory;
    machine.memory_size = 1;
    machine.next_pc = UINT64_C(0x12345678);
    machine.exception = 99;
    machine.exited = 1;
    assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_UNSUPPORTED);
    assert(memory == 0x55);
    assert(machine.next_pc == UINT64_C(0x12345678));
    assert(machine.exception == 99 && machine.exited == 1);
    usir_program_free(&program);
}

static void sequence_fixture(void) {
    static const uint8_t code[] = {
        0xb8, 0x78, 0x56, 0x34, 0x12, /* mov eax,12345678 */
        0x05, 0x88, 0xa9, 0xcb, 0xed, /* add eax,edcba988 */
        0x35, 0xff, 0x00, 0xff, 0x00, /* xor eax,00ff00ff */
        0x3d, 0x00, 0x00, 0x00, 0x00  /* cmp eax,0 */
    };
    UsirProgram program;
    SkrX86LiftResult lift;
    UsirMachine machine;
    char error[192];
    usir_program_init(&program);
    assert(skr_x86_lift_block(code, sizeof code, 0x00400000u, &program,
                              &lift) == USIR_STATUS_OK);
    assert(lift.end == SKR_X86_LIFT_INPUT_END);
    assert(lift.bytes_consumed == sizeof code && lift.instruction_count == 4);
    assert(usir_validate(&program, error, sizeof error) == USIR_STATUS_OK);

    uint64_t initial_flags = flag_bit(USIR_FLAG_DIRECTION) |
                             flag_bit(USIR_FLAG_CARRY);
    machine_begin(&machine, 0, 0, initial_flags);
    assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.exited && machine.next_pc == 0x00400000u + sizeof code);

    legacy_begin(code, sizeof code, 0, 0, initial_flags);
    for (unsigned index = 0; index < 4; ++index) assert(step());
    assert(ip == 0x00400000u + sizeof code);
    compare_machine_to_legacy(&machine);
    legacy_end();
    usir_program_free(&program);
}

static uint32_t random_word(uint32_t *state) {
    *state = *state * UINT32_C(1664525) + UINT32_C(1013904223);
    return *state;
}

static void register_alu_fixture(void) {
    static const uint8_t opcodes[] = {0x01, 0x03, 0x09, 0x0b, 0x21,
                                      0x23, 0x29, 0x2b, 0x31, 0x33,
                                      0x39, 0x3b, 0x85};
    uint32_t random = UINT32_C(0x9e3779b9);
    for (size_t operation = 0; operation < sizeof opcodes; ++operation) {
        uint8_t opcode = opcodes[operation];
        uint8_t code[2] = {opcode, (opcode & 2) ? 0xc1 : 0xc8};
        UsirProgram program;
        SkrX86LiftResult lift;
        usir_program_init(&program);
        assert(skr_x86_lift_block(code, sizeof code, 0x00400000u, &program,
                                  &lift) == USIR_STATUS_OK);
        assert(lift.instruction_count == 1 && lift.bytes_consumed == 2);
        for (unsigned iteration = 0; iteration < 256; ++iteration) {
            uint32_t eax = random_word(&random);
            uint32_t ecx = random_word(&random);
            uint64_t flags = random_word(&random) &
                             ((UINT64_C(1) << USIR_FLAG_COUNT) - 1);
            UsirMachine machine;
            machine_begin(&machine, eax, ecx, flags);
            assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
            assert(machine.next_pc == 0x00400002u);

            legacy_begin(code, sizeof code, eax, ecx, flags);
            assert(step());
            assert(ip == 0x00400002u);
            compare_machine_to_legacy(&machine);
            legacy_end();
        }
        usir_program_free(&program);
    }
}

static void register_move_fixture(void) {
    static const uint8_t encodings[][2] = {{0x89, 0xc8}, {0x8b, 0xc1}};
    uint32_t random = UINT32_C(0x243f6a88);
    for (size_t encoding = 0; encoding < 2; ++encoding) {
        UsirProgram program;
        SkrX86LiftResult lift;
        usir_program_init(&program);
        assert(skr_x86_lift_block(encodings[encoding], 2, 0x00400000u,
                                  &program, &lift) == USIR_STATUS_OK);
        for (unsigned iteration = 0; iteration < 256; ++iteration) {
            uint32_t eax = random_word(&random);
            uint32_t ecx = random_word(&random);
            uint64_t flags = random_word(&random) &
                             ((UINT64_C(1) << USIR_FLAG_COUNT) - 1);
            UsirMachine machine;
            machine_begin(&machine, eax, ecx, flags);
            assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
            legacy_begin(encodings[encoding], 2, eax, ecx, flags);
            assert(step());
            compare_machine_to_legacy(&machine);
            assert(machine.next_pc == ip);
            legacy_end();
        }
        usir_program_free(&program);
    }
}

static void immediate_alu_fixture(void) {
    static const uint8_t opcodes[] = {0x05, 0x0d, 0x25, 0x2d, 0x35, 0x3d};
    uint32_t random = UINT32_C(0xb7e15162);
    for (size_t operation = 0; operation < sizeof opcodes; ++operation) {
        for (unsigned iteration = 0; iteration < 256; ++iteration) {
            uint32_t eax = random_word(&random);
            uint32_t immediate = random_word(&random);
            uint64_t flags = random_word(&random) &
                             ((UINT64_C(1) << USIR_FLAG_COUNT) - 1);
            uint8_t code[5] = {
                opcodes[operation], (uint8_t)immediate,
                (uint8_t)(immediate >> 8), (uint8_t)(immediate >> 16),
                (uint8_t)(immediate >> 24)};
            UsirProgram program;
            SkrX86LiftResult lift;
            UsirMachine machine;
            usir_program_init(&program);
            assert(skr_x86_lift_block(code, sizeof code, 0x00400000u,
                                      &program, &lift) == USIR_STATUS_OK);
            machine_begin(&machine, eax, 0, flags);
            assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
            legacy_begin(code, sizeof code, eax, 0, flags);
            assert(step());
            compare_machine_to_legacy(&machine);
            assert(machine.next_pc == ip);
            legacy_end();
            usir_program_free(&program);
        }
    }
}

static void conditional_branch_fixture(void) {
    for (unsigned condition = 0; condition < 16; ++condition) {
        for (unsigned near_form = 0; near_form < 2; ++near_form) {
            uint8_t code[6] = {0x0f, (uint8_t)(0x80 + condition),
                               5, 0, 0, 0};
            size_t code_size = sizeof code;
            if (!near_form) {
                code[0] = (uint8_t)(0x70 + condition);
                code[1] = 5;
                code_size = 2;
            }
            UsirProgram program;
            SkrX86LiftResult lift;
            usir_program_init(&program);
            assert(skr_x86_lift_block(code, code_size, 0x00400000u, &program,
                                      &lift) == USIR_STATUS_OK);
            assert(lift.end == SKR_X86_LIFT_CONDITIONAL_BRANCH);
            assert(lift.branch_pc == 0x00400000u + code_size + 5);
            assert(lift.fallthrough_pc == 0x00400000u + code_size);
            for (unsigned bits = 0; bits < 64; ++bits) {
                uint64_t flags = 0;
                if (bits & 1) flags |= flag_bit(USIR_FLAG_CARRY);
                if (bits & 2) flags |= flag_bit(USIR_FLAG_PARITY);
                if (bits & 4) flags |= flag_bit(USIR_FLAG_ZERO);
                if (bits & 8) flags |= flag_bit(USIR_FLAG_SIGN);
                if (bits & 16) flags |= flag_bit(USIR_FLAG_OVERFLOW);
                if (bits & 32) flags |= flag_bit(USIR_FLAG_DIRECTION);
                UsirMachine machine;
                machine_begin(&machine, 0, 0, flags);
                assert(usir_execute(&program, &machine, NULL) ==
                       USIR_STATUS_OK);

                legacy_begin(code, code_size, 0, 0, flags);
                assert(step());
                assert(machine.next_pc == ip);
                compare_machine_to_legacy(&machine);
                legacy_end();
            }
            usir_program_free(&program);
        }
    }
}

static void direct_branch_fixture(void) {
    static const uint8_t short_jump[] = {0xeb, 5};
    static const uint8_t near_jump[] = {0xe9, 5, 0, 0, 0};
    const uint8_t *codes[] = {short_jump, near_jump};
    const size_t sizes[] = {sizeof short_jump, sizeof near_jump};
    for (unsigned form = 0; form < 2; ++form) {
        UsirProgram program;
        SkrX86LiftResult lift;
        UsirMachine machine;
        usir_program_init(&program);
        assert(skr_x86_lift_block(codes[form], sizes[form], 0x00400000u,
                                  &program, &lift) == USIR_STATUS_OK);
        assert(lift.end == SKR_X86_LIFT_DIRECT_BRANCH);
        machine_begin(&machine, 0x11223344, 0x55667788,
                      flag_bit(USIR_FLAG_CARRY));
        assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
        legacy_begin(codes[form], sizes[form], 0x11223344, 0x55667788,
                     flag_bit(USIR_FLAG_CARRY));
        assert(step());
        assert(machine.next_pc == ip);
        compare_machine_to_legacy(&machine);
        legacy_end();
        usir_program_free(&program);
    }
}

static void fallback_fixture(void) {
    static const uint8_t partial[] = {0xb8, 1, 0, 0, 0, 0x0f, 0x0b};
    static const uint8_t unsupported[] = {0x0f, 0x0b};
    static const uint8_t truncated[] = {0xb8, 1, 2};
    UsirProgram program;
    SkrX86LiftResult lift;
    UsirMachine machine;
    char error[192];
    usir_program_init(&program);

    assert(skr_x86_lift_block(partial, sizeof partial, 0x00400000u, &program,
                              &lift) == USIR_STATUS_OK);
    assert(lift.end == SKR_X86_LIFT_INTERPRETER_FALLBACK);
    assert(lift.bytes_consumed == 5 && lift.stop_offset == 5 &&
           lift.stop_opcode == 0x0f);
    assert(usir_validate(&program, error, sizeof error) == USIR_STATUS_OK);
    machine_begin(&machine, 0, 0, 0);
    assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[0] == 1 && machine.next_pc == 0x00400005u);

    assert(skr_x86_lift_block(unsupported, sizeof unsupported, 0x00400000u,
                              &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(program.instruction_count == 0 && lift.stop_offset == 0);
    assert(skr_x86_lift_block(truncated, sizeof truncated, 0x00400000u,
                              &program, &lift) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(program.instruction_count == 0);
    usir_program_free(&program);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    core_ir_fixture();
    portable_signed_integer_fixture();
    validation_boundary_fixture();
    sequence_fixture();
    register_alu_fixture();
    register_move_fixture();
    immediate_alu_fixture();
    conditional_branch_fixture();
    direct_branch_fixture();
    fallback_fixture();
    puts("USIR core and differential IA-32 lift fixtures: PASS");
    return 0;
}
