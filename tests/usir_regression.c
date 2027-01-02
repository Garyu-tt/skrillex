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
    UsirPreparedProgram *prepared = NULL;
    size_t owned_bytes = 41;
    assert(usir_prepare_execution(&program, &prepared, &owned_bytes) ==
           USIR_STATUS_UNSUPPORTED);
    assert(!prepared && owned_bytes == 41 && program.instruction_count == 2);
    assert(!usir_opcode_is_executable(USIR_OP_GPU_THREAD_ID));
    assert(usir_opcode_is_executable(USIR_OP_IADD));
    usir_program_free(&program);
}

static void prepared_execution_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirPreparedProgram *prepared = NULL;
    size_t owned_bytes = 41;
    assert(usir_prepare_execution(&program, &prepared, &owned_bytes) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(!prepared && owned_bytes == 41);

    UsirType i64 = usir_type_integer(64);
    UsirValue address = usir_emit_value(&program, USIR_OP_GET_REGISTER, i64, NULL, 0, 0, 0);
    UsirValue data = usir_emit_value(&program, USIR_OP_GET_REGISTER, i64, NULL, 0, 0, 1);
    assert(address && data);
    assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER, &data, 1, 0, 2) == USIR_STATUS_OK);
    const UsirValue store[] = {address, data};
    assert(usir_emit_effect(&program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK);
    assert(usir_prepare_execution(&program, &prepared, &owned_bytes) == USIR_STATUS_NO_TERMINATOR);
    assert(!prepared && owned_bytes == 41 && program.instruction_count == 4);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &data, 1, 0, 0) == USIR_STATUS_OK);

    const size_t buffer_bytes = program.instruction_capacity * sizeof *program.instructions +
                                program.value_capacity * sizeof *program.value_types;
    assert(usir_prepare_execution(&program, &prepared, &owned_bytes) == USIR_STATUS_OK);
    assert(prepared && owned_bytes >= buffer_bytes + 3 * sizeof(uint64_t));
    assert(!program.instructions && !program.instruction_capacity &&
           !program.value_types && !program.value_capacity);
    assert(!program.instruction_count && !program.value_count && program.status == USIR_STATUS_OK);

    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) == USIR_STATUS_OK);
    const UsirPreparedProgram *owner = prepared;
    const size_t before_bytes = owned_bytes;
    assert(usir_prepare_execution(&program, &prepared, &owned_bytes) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(prepared == owner && owned_bytes == before_bytes && program.instruction_count == 1);
    UsirPreparedProgram *empty = NULL;
    assert(usir_prepare_execution(&program, &empty, NULL) == USIR_STATUS_OK);
    assert(usir_execute_prepared(empty, NULL, NULL) == USIR_STATUS_INVALID_PROGRAM);
    usir_program_free(&program);

    const uint64_t base = UINT64_C(0x100000100);
    uint8_t memory[16] = {0};
    UsirMachine machine = {
        .memory = memory, .memory_size = sizeof memory, .memory_base = base,
        .exception = 17, .exited = 1
    };
    uint64_t returned = UINT64_MAX;
    assert(usir_execute_prepared(NULL, &machine, &returned) == USIR_STATUS_INVALID_PROGRAM);
    assert(machine.exception == 17 && machine.exited == 1 && returned == UINT64_MAX);
    machine.registers[0] = base;
    machine.registers[1] = UINT64_C(0x1234);
    assert(usir_execute_prepared(prepared, &machine, &returned) == USIR_STATUS_OK);
    assert(machine.exited && !machine.exception && machine.registers[2] == UINT64_C(0x1234));
    assert(returned == UINT64_C(0x1234) && memory[0] == 0x34 && memory[1] == 0x12);

    machine.registers[0] = base + 9;
    machine.registers[1] = UINT64_C(0x5678);
    assert(usir_execute_prepared(prepared, &machine, &returned) == USIR_STATUS_MEMORY_FAULT);
    assert(!machine.exited && !machine.exception && machine.registers[2] == UINT64_C(0x5678));
    assert(returned == UINT64_C(0x1234) && memory[9] == 0);

    machine.registers[0] = base + 8;
    machine.registers[1] = UINT64_C(0x9abc);
    assert(usir_execute_prepared(prepared, &machine, &returned) == USIR_STATUS_OK);
    assert(machine.exited && !machine.exception && machine.registers[2] == UINT64_C(0x9abc));
    assert(returned == UINT64_C(0x9abc) && memory[8] == 0xbc && memory[9] == 0x9a);
    assert(usir_execute_prepared(empty, &machine, &returned) == USIR_STATUS_OK);
    assert(machine.exited && !returned);
    usir_free_prepared(empty);
    usir_free_prepared(prepared);
    usir_free_prepared(NULL);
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

static void flat_memory_range_fixture(void) {
    uint8_t bytes[] = {0x6a, 0x7b, 0x8c, 0x9d};
    UsirProgram program = {0};
    UsirMachine machine = {0};
    machine.memory = bytes;
    machine.memory_size = sizeof bytes;
    machine.memory_base = UINT64_MAX - 2;
    UsirType i16 = usir_type_integer(16);
    UsirValue address = usir_emit_value(&program, USIR_OP_CONSTANT,
        usir_type_address(64, 0), NULL, 0, UINT64_MAX - 1, 0);
    UsirValue value = usir_emit_value(&program, USIR_OP_LOAD, i16,
                                      &address, 1, 0, 0);
    assert(value);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, &value, 1, 0, 0) ==
           USIR_STATUS_OK);
    uint64_t result = 0;
    assert(usir_execute(&program, &machine, &result) == USIR_STATUS_OK);
    assert(result == 0x8c7b);
    program.instructions[0].immediate = UINT64_MAX;
    assert(usir_execute(&program, &machine, &result) == USIR_STATUS_MEMORY_FAULT);
    program.instructions[0].immediate = UINT64_MAX - 3;
    assert(usir_execute(&program, &machine, &result) == USIR_STATUS_MEMORY_FAULT);
    program.instructions[0].type.address_space = 1;
    program.value_types[0].address_space = 1;
    assert(usir_validate(&program, NULL, 0) == USIR_STATUS_INVALID_PROGRAM);
    usir_program_free(&program);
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

static void borrowed_storage_descriptor_overlap_fixture(void) {
    UsirProgram program, untouched;
    unsigned char *inside = (unsigned char *)&program;
    unsigned char *end = inside + sizeof program;
    while (inside < end &&
           (uintptr_t)inside % _Alignof(UsirInstruction) != 0)
        ++inside;
    assert(inside < end);
    memset(&program, 0xa5, sizeof program);
    memcpy(&untouched, &program, sizeof program);
    assert(usir_program_init_borrowed(
               &program, (UsirInstruction *)(void *)inside, 1, NULL, 0) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(memcmp(&program, &untouched, sizeof program) == 0);
}

static void borrowed_storage_alignment_fixture(void) {
    UsirProgram program, untouched;
    UsirInstruction instructions[2] = {{0}};
    UsirType value_types[2] = {{0}};
    unsigned char instruction_raw[sizeof instructions + _Alignof(UsirInstruction)];
    unsigned char value_raw[sizeof value_types + _Alignof(UsirType)];
    uintptr_t instruction_aligned =
        ((uintptr_t)instruction_raw + _Alignof(UsirInstruction) - 1) &
        ~(uintptr_t)(_Alignof(UsirInstruction) - 1);
    uintptr_t value_aligned =
        ((uintptr_t)value_raw + _Alignof(UsirType) - 1) &
        ~(uintptr_t)(_Alignof(UsirType) - 1);
    UsirInstruction *misaligned_instructions =
        (UsirInstruction *)(instruction_aligned + 1);
    UsirType *misaligned_values = (UsirType *)(value_aligned + 1);

    memset(&program, 0xa5, sizeof program);
    memcpy(&untouched, &program, sizeof program);
    assert(usir_program_init_borrowed(&program, misaligned_instructions, 1,
                                      value_types, 1) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(memcmp(&program, &untouched, sizeof program) == 0);

    assert(usir_program_init_borrowed(&program, instructions, 1,
                                      misaligned_values, 1) ==
           USIR_STATUS_INVALID_PROGRAM);
    assert(memcmp(&program, &untouched, sizeof program) == 0);

    /* A zero-capacity region is never dereferenced and needs no alignment. */
    assert(usir_program_init_borrowed(
               &program, (UsirInstruction *)(uintptr_t)1, 0,
               (UsirType *)(uintptr_t)3, 0) == USIR_STATUS_OK);
    assert(program.caller_storage && program.instruction_capacity == 0 &&
           program.value_capacity == 0);
    usir_program_free(&program);

    /* Each aligned live range must be checked for uintptr_t wrap independently. */
    memset(&program, 0xa5, sizeof program);
    memcpy(&untouched, &program, sizeof program);
    assert(usir_program_init_borrowed(
               &program,
               (UsirInstruction *)(UINTPTR_MAX &
                   ~(uintptr_t)(_Alignof(UsirInstruction) - 1)),
               1, value_types, 0) == USIR_STATUS_INVALID_PROGRAM);
    assert(memcmp(&program, &untouched, sizeof program) == 0);
    assert(usir_program_init_borrowed(
               &program, instructions, 0,
               (UsirType *)(UINTPTR_MAX &
                   ~(uintptr_t)(_Alignof(UsirType) - 1)),
               1) == USIR_STATUS_INVALID_PROGRAM);
    assert(memcmp(&program, &untouched, sizeof program) == 0);

    assert(usir_program_init_borrowed(&program, instructions, 2,
                                      value_types, 2) == USIR_STATUS_OK);
    assert(program.caller_storage && program.instructions == instructions &&
           program.value_types == value_types);
    usir_program_free(&program);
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

static void memory_move_fixture(void) {
    static const struct {
        uint8_t bytes[11];
        size_t length;
        uint32_t displacement;
        uint8_t base_register;
        uint8_t index_register;
        uint8_t scale_shift;
        uint8_t is_store;
    } cases[] = {
        /* mov eax,[eax+ecx*2], with an aliased source address register */
        {{0x8b, 0x04, 0x48}, 3, 0, 0, 1, 1, 0},
        /* mov [ebx],eax, with the SIB scale bits ignored for no index */
        {{0x89, 0x04, 0xe3}, 3, 0, 3, SKR_X86_NO_ADDRESS_REGISTER, 0, 1},
        /* mov [ebp+ecx*4-8],0x12345678, with sign-extended disp8 */
        {{0xc7, 0x44, 0x8d, 0xf8, 0x78, 0x56, 0x34, 0x12},
         8, UINT32_MAX - 7, 5, 1, 2, 1},
        /* mov [ebp-7],0x87654321, with a negative disp32 */
        {{0xc7, 0x85, 0xf9, 0xff, 0xff, 0xff, 0x21, 0x43, 0x65, 0x87},
         10, UINT32_MAX - 6, 5, SKR_X86_NO_ADDRESS_REGISTER, 0, 1},
        /* mov [edx+0x00400100],ebx, with no SIB base */
        {{0x89, 0x1c, 0x15, 0x00, 0x01, 0x40, 0x00},
         7, 0x00400100, SKR_X86_NO_ADDRESS_REGISTER, 2, 0, 1},
        /* mov edx,[0x00400101], with an unaligned ModR/M disp32 */
        {{0x8b, 0x15, 0x01, 0x01, 0x40, 0x00},
         6, 0x00400101, SKR_X86_NO_ADDRESS_REGISTER,
         SKR_X86_NO_ADDRESS_REGISTER, 0, 0},
        /* Last complete dword in the window. */
        {{0xa1, 0xfc, 0x0f, 0x40, 0x00},
         5, 0x00400ffc, SKR_X86_NO_ADDRESS_REGISTER,
         SKR_X86_NO_ADDRESS_REGISTER, 0, 0},
        {{0xa3, 0xfc, 0x0f, 0x40, 0x00},
         5, 0x00400ffc, SKR_X86_NO_ADDRESS_REGISTER,
         SKR_X86_NO_ADDRESS_REGISTER, 0, 1},
        /* mov eax,[ecx*8+0x00400003], with 32-bit scale wrap */
        {{0x8b, 0x04, 0xcd, 0x03, 0x00, 0x40, 0x00},
         7, 0x00400003, SKR_X86_NO_ADDRESS_REGISTER, 1, 3, 0},
        /* mov [ebx+ebx],ebx, with base, index and source aliased */
        {{0x89, 0x1c, 0x1b}, 3, 0, 3, 3, 0, 1},
    };
    const uint64_t flags = flag_bit(USIR_FLAG_DIRECTION) |
                           flag_bit(USIR_FLAG_CARRY) |
                           flag_bit(USIR_FLAG_AUXILIARY);
    uint8_t memory[4096];
    UsirProgram program;
    usir_program_init(&program);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        legacy_begin(cases[i].bytes, cases[i].length, 0x00400200,
                     0x80000009, flags);
        r[2] = 0x13;
        r[3] = i == sizeof cases / sizeof cases[0] - 1
                   ? 0x80200091 : 0x00400240;
        r[5] = 0x00400260;
        for (size_t offset = 32; offset < sizeof memory; ++offset)
            image[offset] = (uint8_t)(offset * 37 + offset / 101);
        memcpy(memory, image, sizeof memory);

        SkrX86LiftResult lift;
        assert(skr_x86_lift_block(cases[i].bytes, cases[i].length, base,
                                  &program, &lift) == USIR_STATUS_OK);
        assert(lift.end == SKR_X86_LIFT_MEMORY_INSTRUCTION);
        assert(lift.instruction_count == 1 &&
               lift.bytes_consumed == cases[i].length);
        assert(lift.memory_access.width == 4 &&
               lift.memory_access.displacement == cases[i].displacement &&
               lift.memory_access.base_register == cases[i].base_register &&
               lift.memory_access.index_register == cases[i].index_register &&
               lift.memory_access.scale_shift == cases[i].scale_shift &&
               lift.memory_access.is_store == cases[i].is_store);
        size_t memory_effects = 0;
        for (size_t j = 0; j < program.instruction_count; ++j) {
            unsigned opcode = program.instructions[j].opcode;
            if (opcode == USIR_OP_LOAD || opcode == USIR_OP_STORE)
                ++memory_effects;
        }
        assert(memory_effects == 1);

        UsirMachine machine;
        machine_begin(&machine, r[0], r[1], flags);
        for (size_t reg = 0; reg < 8; ++reg)
            machine.registers[reg] = r[reg];
        machine.memory = memory;
        machine.memory_base = base;
        machine.memory_size = sizeof memory;
        assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
        assert(step());
        assert(machine.exited && machine.next_pc == ip);
        compare_machine_to_legacy(&machine);
        assert(memcmp(memory, image, sizeof memory) == 0);
        legacy_end();
    }
    usir_program_free(&program);
}

static void effective_address_fixture(void) {
    static const uint32_t registers[] = {
        0xdeadbeef, 0x80000009, 0x89abcdef, 0xfffffff0,
        0x10203040, 0xa0000000, 0x01234567, 0x00001234,
    };
    uint64_t flags = flag_bit(USIR_FLAG_CARRY) |
                     flag_bit(USIR_FLAG_OVERFLOW);
    UsirProgram program;
    usir_program_init(&program);
    for (unsigned mod = 0; mod < 3; ++mod) {
        for (unsigned rm = 0; rm < 8; ++rm) {
            unsigned sib_count = rm == 4 ? 256 : 1;
            for (unsigned sib = 0; sib < sib_count; ++sib) {
                /* Follow LEA with C7 /0 register so both stay in one block. */
                uint8_t code[13] = {
                    0x8d, (uint8_t)(mod << 6 | (sib & 7) << 3 | rm)};
                size_t len = 2;
                if (rm == 4) code[len++] = (uint8_t)sib;
                if (mod == 1) {
                    code[len++] = 0x81;
                } else if (mod == 2 || rm == 5 ||
                           (rm == 4 && (sib & 7) == 5)) {
                    static const uint8_t disp[] = {0x81, 0x23, 0x45, 0x80};
                    memcpy(code + len, disp, sizeof disp);
                    len += sizeof disp;
                }
                static const uint8_t pure_move[] = {
                    0xc7, 0xc7, 0xcd, 0xab, 0x78, 0x56};
                memcpy(code + len, pure_move, sizeof pure_move);
                len += sizeof pure_move;
                SkrX86LiftResult lift;
                assert(skr_x86_lift_block(code, len, 0x00400000u, &program,
                                          &lift) == USIR_STATUS_OK);
                assert(lift.end == SKR_X86_LIFT_INPUT_END &&
                       lift.instruction_count == 2 &&
                       !lift.memory_access.width && lift.bytes_consumed == len);
                UsirMachine machine;
                machine_begin(&machine, registers[0], registers[1], flags);
                legacy_begin(code, len, registers[0], registers[1], flags);
                for (unsigned reg = 0; reg < 8; ++reg) {
                    machine.registers[reg] = registers[reg];
                    r[reg] = registers[reg];
                }
                assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
                assert(step() && step());
                assert(machine.next_pc == ip);
                compare_machine_to_legacy(&machine);
                legacy_end();
            }
        }
    }
    usir_program_free(&program);
}

static void memory_boundary_fixture(void) {
    static const uint8_t code[] = {
        0xb8, 0x03, 0x00, 0x40, 0x00,       /* mov eax,0x00400003 */
        0x89, 0x08,                         /* mov [eax],ecx */
        0x8b, 0x18,                         /* mov ebx,[eax] */
        0xb9, 0x01, 0x00, 0x00, 0x00,       /* mov ecx,1 */
    };
    const uint32_t origin = 0x00400000;
    uint8_t memory[] = {0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    uint8_t before[sizeof memory];
    memcpy(before, memory, sizeof memory);
    UsirMachine machine;
    machine_begin(&machine, 0, 7, 0);
    machine.memory = memory;
    machine.memory_base = origin;
    machine.memory_size = sizeof memory;
    UsirProgram program;
    usir_program_init(&program);
    SkrX86LiftResult lift;
    assert(skr_x86_lift_block(code, sizeof code, origin, &program, &lift) ==
           USIR_STATUS_OK);
    assert(lift.end == SKR_X86_LIFT_MEMORY_BOUNDARY &&
           lift.instruction_count == 1 && lift.bytes_consumed == 5 &&
           lift.stop_offset == 5 && lift.stop_opcode == 0x89 &&
           !lift.memory_access.width && lift.fallthrough_pc == origin + 5);
    assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[0] == origin + 3 && machine.next_pc == origin + 5);
    assert(memcmp(memory, before, sizeof memory) == 0);

    for (size_t start = 5; start <= 7; start += 2) {
        assert(skr_x86_lift_block(code + start, sizeof code - start,
                                  origin + (uint32_t)start, &program, &lift) ==
               USIR_STATUS_OK);
        assert(lift.end == SKR_X86_LIFT_MEMORY_INSTRUCTION &&
               lift.instruction_count == 1 && lift.bytes_consumed == 2 &&
               lift.fallthrough_pc == origin + start + 2);
        machine.registers[3] = 0x12345678;
        uint64_t restart_pc = origin + start;
        machine.next_pc = restart_pc;
        assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_MEMORY_FAULT);
        assert(machine.next_pc == restart_pc && !machine.exited);
        assert(machine.registers[3] == 0x12345678 && machine.registers[1] == 7);
        assert(memcmp(memory, before, sizeof memory) == 0);
    }

    static const uint8_t complete[] = {
        0xc7, 0x84, 0xed, 0xc0, 0xff, 0xff, 0xff, 0x21, 0x43, 0x65, 0x87,
    };
    for (size_t len = 1; len < sizeof complete; ++len) {
        assert(skr_x86_lift_block(complete, len, origin, &program, &lift) ==
               USIR_STATUS_INVALID_PROGRAM);
        assert(!program.instruction_count && !lift.instruction_count &&
               !lift.bytes_consumed && lift.stop_offset == 0);
    }
    static const uint8_t truncated_prefix[] = {
        0xb8, 0, 0, 0, 0, 0x8b, 0x04, /* incomplete SIB */
    };
    assert(skr_x86_lift_block(truncated_prefix, sizeof truncated_prefix, origin,
                              &program, &lift) == USIR_STATUS_OK);
    assert(lift.end == SKR_X86_LIFT_INTERPRETER_FALLBACK &&
           lift.stop_offset == 5 && lift.stop_opcode == 0x8b);

    static const uint8_t unsupported[][6] = {
        {0x66, 0x8b, 0x00}, /* operand-size override */
        {0x67, 0x8b, 0x00}, /* address-size override */
        {0x64, 0x8b, 0x00}, /* FS override */
        {0xf0, 0x89, 0x00}, /* LOCK on MOV */
        {0xc7, 0xc8},       /* incorrect group selector */
        {0x8d, 0xc1},       /* LEA requires a memory addressing form */
        {0x03, 0x00},       /* memory ALU has additional exception ordering */
    };
    for (size_t i = 0; i < sizeof unsupported / sizeof unsupported[0]; ++i) {
        assert(skr_x86_lift_block(unsupported[i], sizeof unsupported[i], origin,
                                  &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!program.instruction_count && !lift.instruction_count);
    }
    usir_program_free(&program);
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
    prepared_execution_fixture();
    flat_memory_range_fixture();
    portable_signed_integer_fixture();
    borrowed_storage_alignment_fixture();
    borrowed_storage_descriptor_overlap_fixture();
    validation_boundary_fixture();
    sequence_fixture();
    register_alu_fixture();
    register_move_fixture();
    memory_move_fixture();
    effective_address_fixture();
    memory_boundary_fixture();
    immediate_alu_fixture();
    conditional_branch_fixture();
    direct_branch_fixture();
    fallback_fixture();
    puts("USIR core and differential IA-32 lift fixtures: PASS");
    puts("USIR prepared scalar execution, ownership and restart: PASS");
    return 0;
}
