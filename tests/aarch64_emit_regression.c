    assert(unsupported);
    finish(&program, unsupported);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE);
    assert(result.failing_instruction == 0 &&
           result.failing_opcode == USIR_OP_GPU_THREAD_ID);

    usir_program_reset(&program);
    UsirValue narrow =
        constant(&program, usir_type_integer(8), UINT64_C(0xff));
    assert(narrow);
    finish(&program, narrow);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_TYPE);

    usir_program_reset(&program);
    assert(usir_emit_effect(&program, USIR_OP_RETURN, NULL, 0, 0, 0) ==
           USIR_STATUS_OK);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_FORM);

    usir_program_reset(&program);
    UsirValue value = constant(&program, i32, 1);
    assert(value);
    finish(&program, value);
    uint8_t short_buffer[8];
    memset(short_buffer, 0xa5, sizeof short_buffer);
    assert(skr_aarch64_emit(&program, short_buffer, sizeof short_buffer,
                            &result) ==
           SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    assert(result.code_size == 12);
    for (size_t index = 0; index < sizeof short_buffer; ++index)
        assert(short_buffer[index] == 0xa5);

    /* A NULL output is sizing-only only when capacity is also zero. */
    assert(skr_aarch64_emit(&program, NULL, 1, &result) ==
           SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    assert(result.code_size == 0 &&
           result.failing_instruction == SIZE_MAX &&
           result.failing_opcode == USIR_OP_INVALID);
    assert(skr_aarch64_emit(&program, NULL, 1, NULL) ==
           SKR_AARCH64_EMIT_INVALID_ARGUMENT);

    usir_program_reset(&program);
    for (unsigned index = 0; index <= SKR_AARCH64_MAX_SSA_VALUES; ++index) {
        value = constant(&program, i32, index);
        assert(value);
    }
    finish(&program, value);
    assert(skr_aarch64_emit(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_REGISTER_EXHAUSTED);
    assert(result.failing_instruction == SKR_AARCH64_MAX_SSA_VALUES);
    usir_program_free(&program);
}

static void stateful_lift_fixture(void) {
    static const uint8_t x86[] = {
        0xb8, 0x78, 0x56, 0x34, 0x12, /* mov eax,12345678h */
        0x89, 0xc1                    /* mov ecx,eax */
    };
    static const uint32_t expected[] = {
        UINT32_C(0xaa0003f1), UINT32_C(0xb9012e3f),
        UINT32_C(0xb9012a3f), UINT32_C(0xd10083ff),
        UINT32_C(0x528acf09), UINT32_C(0x72a24689),
        UINT32_C(0xf90003e9), UINT32_C(0xf94003e9),
        UINT32_C(0xf9000229), UINT32_C(0xb9400229),
        UINT32_C(0xf90007e9), UINT32_C(0xf94007e9),
        UINT32_C(0xf9000629), UINT32_C(0x528000e9),
        UINT32_C(0x72a00809), UINT32_C(0xf9000be9),
        UINT32_C(0xf9400be9), UINT32_C(0xf9009229),
        UINT32_C(0x5280002a), UINT32_C(0xb9012e2a),
        UINT32_C(0x910083ff), UINT32_C(0x52800000),
        UINT32_C(0xd65f03c0)};
    UsirProgram program;
    SkrX86LiftResult lift;
    usir_program_init(&program);
    assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00400000),
                              &program, &lift) == USIR_STATUS_OK);
    assert(lift.instruction_count == 2 &&
           lift.bytes_consumed == sizeof x86);
    assert(lift.end == SKR_X86_LIFT_INPUT_END &&
           lift.fallthrough_pc == UINT32_C(0x00400007));

    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) ==
           SKR_AARCH64_EMIT_OK);
    assert(result.code_size == sizeof expected);
    assert(result.instruction_count ==
           sizeof expected / sizeof expected[0]);
    uint8_t code[sizeof expected];
    assert(skr_aarch64_emit_machine(&program, code, sizeof code, &result) ==
           SKR_AARCH64_EMIT_OK);
    expect_words(code, result.code_size, expected,
                 sizeof expected / sizeof expected[0]);
    assert(code[0] == 0xf1 && code[1] == 0x03 &&
           code[2] == 0x00 && code[3] == 0xaa);

    UsirMachine reference;
    memset(&reference, 0, sizeof reference);
    for (unsigned index = 0; index < 32; ++index)
        reference.registers[index] =
            UINT64_C(0xfeed000000000000) | index;
    reference.flags = UINT64_C(0x55);
    reference.defined_flags = UINT64_C(0x7f);
    reference.next_pc = UINT64_C(0xdeadbeef);
    reference.exception = 99;
    reference.exited = 1;
    UsirMachine generated = reference;
    assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
#if defined(__aarch64__) && defined(__linux__)
    assert(execute_generated_machine(code, result.code_size, &generated) ==
           USIR_STATUS_OK);
    assert(memcmp(generated.registers, reference.registers,
                  sizeof reference.registers) == 0);
    assert(generated.flags == reference.flags);
    assert(generated.defined_flags == reference.defined_flags);
    assert(generated.memory == reference.memory);
    assert(generated.memory_size == reference.memory_size);
    assert(generated.memory_base == reference.memory_base);
    assert(generated.next_pc == reference.next_pc);
    assert(generated.exception == reference.exception);
    assert(generated.exited == reference.exited);
#else
    (void)generated;
#endif

    uint8_t short_output[sizeof expected - 1];
    memset(short_output, 0xa5, sizeof short_output);
    assert(skr_aarch64_emit_machine(&program, short_output,
                                    sizeof short_output, &result) ==
           SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    assert(result.code_size == sizeof expected);
    for (size_t index = 0; index < sizeof short_output; ++index)
        assert(short_output[index] == 0xa5);
    usir_program_free(&program);
}

static void stateful_rejection_fixture(void) {
    UsirProgram program;
    usir_program_init(&program);
    UsirType i32 = usir_type_integer(32);
    UsirValue one = constant(&program, i32, 1);
    assert(one);
    assert(usir_emit_effect(&program, USIR_OP_SET_REGISTER, &one, 1, 0, 0) ==
           USIR_STATUS_OK);
    UsirValue thread_id = usir_emit_value(
        &program, USIR_OP_GPU_THREAD_ID, i32, NULL, 0, 0, 0);
    assert(thread_id);
    finish(&program, thread_id);

    uint8_t output[64];
    memset(output, 0x5a, sizeof output);
    SkrAarch64EmitResult result;
    assert(skr_aarch64_emit_machine(&program, output, sizeof output,
                                    &result) ==
           SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE);
    assert(result.failing_instruction == 2 &&
           result.failing_opcode == USIR_OP_GPU_THREAD_ID);
    for (size_t index = 0; index < sizeof output; ++index)
        assert(output[index] == 0x5a);

    /* Invalid buffer arguments are rejected before program preflight. */
    assert(skr_aarch64_emit_machine(&program, NULL, 1, &result) ==
           SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    assert(result.code_size == 0 &&
           result.failing_instruction == SIZE_MAX &&
           result.failing_opcode == USIR_OP_INVALID);

    for (int opcode = USIR_OP_INVALID; opcode < USIR_OP_COUNT; ++opcode) {
        int expected = opcode == USIR_OP_CONSTANT ||
                       opcode == USIR_OP_GET_REGISTER ||
                       opcode == USIR_OP_SET_REGISTER ||
                       opcode == USIR_OP_GET_REGISTER_SLICE ||
                       opcode == USIR_OP_SET_REGISTER_SLICE ||
                       opcode == USIR_OP_GET_FLAG ||
                       opcode == USIR_OP_SET_FLAG ||
                       opcode == USIR_OP_UNDEFINE_FLAG ||
                       opcode == USIR_OP_SET_FLAG_IF ||