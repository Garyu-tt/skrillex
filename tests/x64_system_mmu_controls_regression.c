assert(read64(machine, DATA_PA + DATA_OFFSET) == UINT64_C(0xaabbccdd80000000));
    assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint8_t rejected[][5] = {
        {0xf0, 0x48, 0x01, 0xd0},       /* Register destination. */
        {0xf0, 0x66, 0x01, 0x13},       /* Word memory ADD. */
        {0xf0, 0x64, 0x48, 0x01, 0x13}, /* FS prefix. */
        {0xf0, 0x48, 0x03, 0x13},       /* Register destination with memory source. */
        {0xf0, 0x00, 0x13},             /* Byte memory ADD. */
        {0xf0, 0x48, 0x83, 0x03, 0x01}  /* Immediate memory ADD. */
    };
    write64(machine, leaf_address(DATA_VA), leaf);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + offset, rejected[sample], sizeof rejected[sample]);
        state = initial_state(0, rip);
        before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == UINT64_C(0xaabbccdd80000000));
        assert(read64(machine, leaf_address(DATA_VA)) == leaf);
    }
}

static void verify_split_locked_memory_register_add(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x40;
    const uint64_t rip = CODE_VA + offset;
    const uint8_t bytes[] = {0xf0, 0x48, 0x01, 0x13}; /* LOCK ADD [RBX],RDX. */
    memcpy(fixture.control + offset, bytes, sizeof bytes);
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0xffffffffa5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5affffffff);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    write64(machine, leaf_address(DATA_VA), first);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[3] = USER_DATA_VA - 4;
    state.registers[2] = 1;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof bytes);
    assert(result.memory_address == USER_DATA_VA - 4 && result.memory_width == 8);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    assert(state.rflags == (fixed | UINT64_C(0x55)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot) == UINT64_C(0x00000000a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a00000000));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_memory_adc_immediate_dword(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + ADC_EXTENDED;
    const uint64_t address = USER_DATA_VA - 2;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint8_t opcode[] = {0x83, 0x95, 0x04, 0xff, 0xff, 0xff, 0x00}; /* Linux ADC [RBP-0xfc],0. */
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + ADC_EXTENDED, opcode, sizeof opcode);
    memset(fixture.data, 0xff, PAGE_SIZE);
    memset(fixture.user_data, 0x5a, PAGE_SIZE);
    fixture.user_data[0] = fixture.user_data[1] = 0xff;
    uint8_t low[PAGE_SIZE], high[PAGE_SIZE];
    memcpy(low, fixture.data, PAGE_SIZE);
    memcpy(high, fixture.user_data, PAGE_SIZE);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[5] = address + 0xfc;
    initial.rflags = preserved | UINT64_C(1);
    write64(machine, leaf_address(DATA_VA), first);
    for (unsigned present = 0; present < 2; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(machine, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA,
                                 SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0), mode) == 4);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }
    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64SystemState state = initial;
    state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_CARRY);
    const uint64_t defined = state.defined_flags;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(result.ir_status == USIR_STATUS_UNDEFINED_VALUE && !result.instructions && state.rip == rip);
    assert(state.rflags == (initial.rflags & ~UINT64_C(1)) && state.defined_flags == defined);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE));

    state = initial;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof opcode);
    assert(result.memory_address == address && result.memory_width == 4);
    assert(state.rflags == (preserved | UINT64_C(0x55)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    low[PAGE_SIZE - 2] = low[PAGE_SIZE - 1] = high[0] = high[1] = 0;
    assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_register_adc_immediate_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t upper = UINT64_C(0xcfd137a900000000);
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t carry_and_direction = (UINT64_C(1) << USIR_FLAG_CARRY) |
                                         (UINT64_C(1) << USIR_FLAG_DIRECTION);
    const struct { uint32_t prior, value; uint8_t immediate, carry; uint64_t flags; } cases[] = {
        {2, 2, 0, 0, 0x000}, /* Linux ADC ESI,0 with CF clear. */
        {2, 3, 0, 1, 0x004},
        {UINT32_MAX, 0, 0, 1, 0x055},
        {UINT32_MAX, 0, 1, 0, 0x055},
        {UINT32_C(0x7fffffff), UINT32_C(0x80000000), 0, 1, 0x894},
        {0, UINT32_MAX, 0xff, 0, 0x084},
        {0, 0, 0xff, 1, 0x055},
        {UINT32_MAX, UINT32_MAX, 0xff, 1, 0x095},
        {UINT32_C(0x80000000), UINT32_C(0x7fffffff), 0xff, 0, 0x805},
        {15, 16, 0, 1, 0x010}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        fixture.control[ADC_ESI + 2] = cases[sample].immediate;
        const uint64_t rip = CODE_VA + ADC_ESI;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[6] = upper | cases[sample].prior;
        state.rflags = (ALU_INITIAL_RFLAGS & ~UINT64_C(1)) | cases[sample].carry;
        if (sample & 1u) state.defined_flags = carry_and_direction;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[6] = cases[sample].value;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + 3 && !result.memory_width);
        assert(state.rflags == (preserved | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    fixture.control[ADC_ESI + 2] = 0;
    for (unsigned carry = 0; carry <= 1; ++carry) {
        SkrX64SystemState state = initial_state(0, CODE_VA + ADC_SEED_CMP);
        state.registers[0] = 1 - carry;
        state.registers[6] = upper | 2;
        state.rflags = preserved | !carry; /* CMP supplies the opposite CF. */
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[6] = 2 + carry;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 2 && state.rip == CODE_VA + ADC_ESI + 3);
        assert(state.rflags == (preserved | (carry ? UINT64_C(4) : 0)));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    SkrX64SystemState state = initial_state(0, CODE_VA + ADC_EXTENDED);
    state.registers[8] = upper | 0x80;
    state.rflags = preserved;
    uint64_t expected[16];
    memcpy(expected, state.registers, sizeof expected);
    expected[8] = 0;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + ADC_EXTENDED + 4);
    assert(state.rflags == (preserved | UINT64_C(0x45)));
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, expected, sizeof expected));

    /* #407 covers the unlocked widths, immediate sizes and accumulator
       forms in the x64-paged ADC/SBB matrix. LOCK remains unsupported. */
    static const uint8_t rejected[][4] = {
        {0xf0, 0x83, 0x10, 0x00},       /* Locked memory ADC. */
        {0xf0, 0x83, 0xd6, 0x00}        /* Locked register ADC. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + ADC_EXTENDED, rejected[sample], sizeof rejected[sample]);
        state = initial_state(0, CODE_VA + ADC_EXTENDED);
        state.registers[0] = DATA_VA + DATA_OFFSET;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == before.rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
    }
}

static void set_efer_operand(SkrX64SystemState *state, uint64_t value) {
    state->registers[0] = (uint32_t)value | UINT64_C(0x91fe263500000000);
    state->registers[1] = SKR_X64_MSR_EFER;
    state->registers[2] = (value >> 32) | UINT64_C(0x7654321000000000);
}

static void verify_accumulator_al_or_immediate(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct {
        uint8_t bytes[3];
        size_t length;
        uint64_t input, initial_flags, output, flags;
    } cases[] = {
        {{0x0c, 0x80}, 2, 0, SKR_X64_INTERRUPT_RFLAGS_FIXED, 0x80, 0x82}, /* Linux OR AL,0x80. */
        {{0x0c, 0x80}, 2, upper | 0x3201, fixed, upper | 0x3281, fixed | 0x84},
        {{0x0c, 0x80}, 2, upper | 0x3201, ALU_INITIAL_RFLAGS, upper | 0x3281, fixed | 0x84},
        {{0x0c, 0}, 2, upper | 0x7f00, ALU_INITIAL_RFLAGS, upper | 0x7f00, fixed | 0x44},
        {{0x4d, 0x0c, 0x03}, 3, upper | 0x7510, ALU_INITIAL_RFLAGS, upper | 0x7513, fixed}
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x10;
    const uint64_t rip = CODE_VA + offset;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const size_t length = cases[sample].length;
        memcpy(fixture.control + offset, cases[sample].bytes, length);
        fixture.control[offset + length] = 0xf4;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = cases[sample].input;
        state.registers[8] = UINT64_C(0xabcd1234567890ef);
        state.rflags = cases[sample].initial_flags;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[0] = cases[sample].output;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~UINT64_C(0x10)) == cases[sample].flags);
        assert(state.defined_flags == defined);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(cases[0].bytes, 1, rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    const uint8_t rejected[][3] = {
        {0xf0, 0x0c, 0x80}, /* LOCK on the implicit register. */
        {0x64, 0x0c, 0x80}, /* FS prefix. */
        {0x66, 0x0c, 0x80}  /* Operand-size prefix outside this profile. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample], sizeof rejected[sample], rip, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_register_bit_scan(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t zero = UINT64_C(1) << 6;
    const struct {
        uint8_t bytes[6];
        unsigned length, destination, source;
        uint64_t input, old_destination, result, flags;
    } cases[] = {
        {{0xf3, 0x48, 0x0f, 0xbc, 0xc9}, 5, 1, 1, 1, 1, 0, 0}, /* Linux BSF RCX,RCX. */
        {{0x48, 0x0f, 0xbc, 0xc2}, 4, 0, 2, UINT64_C(0x8000002000000000), upper, 37, 0},
        {{0x4d, 0x0f, 0xbc, 0xf8}, 4, 15, 8, UINT64_C(0x8000000000000000), upper, 63, 0},
        {{0xf3, 0x48, 0x0f, 0xbc, 0xc2}, 5, 0, 2, 0, upper | 7, upper | 7, zero},
        {{0x0f, 0xbc, 0xc2}, 3, 0, 2, UINT64_C(0xdeadbeef80000000), upper, 31, 0},
        {{0xf3, 0x0f, 0xbc, 0xc2}, 4, 0, 2, UINT64_C(0xdeadbeef00000000),
         upper | 3, upper | 3, zero}, /* Zero input in EDX preserves the full RAX. */
        {{0x66, 0x0f, 0xbc, 0xca}, 4, 1, 2, UINT64_C(0x1234567887658000), upper | 5, upper | 15, 0},
        {{0xf3, 0x66, 0x44, 0x0f, 0xbc, 0xc2}, 6, 8, 2, 0x8108, upper | 9, upper | 3, 0},
        {{0x66, 0x0f, 0xbc, 0xc9}, 4, 1, 1, upper, upper, upper, zero},
        {{0x48, 0x0f, 0xbd, 0xc9}, 4, 1, 1, 1, 1, 0, 0}, /* Linux BSR RCX,RCX. */
        {{0x48, 0x0f, 0xbd, 0xc2}, 4, 0, 2, UINT64_C(0x8000002000000001), upper, 63, 0},
        {{0x4d, 0x0f, 0xbd, 0xf8}, 4, 15, 8, UINT64_C(0x0000100000000001), upper, 44, 0},
        {{0x0f, 0xbd, 0xc2}, 3, 0, 2, UINT64_C(0xdeadbeef00800001), upper, 23, 0},
        {{0x0f, 0xbd, 0xc2}, 3, 0, 2, UINT64_C(0xdeadbeef00000000), upper | 7, upper | 7, zero},
        {{0x66, 0x0f, 0xbd, 0xca}, 4, 1, 2, UINT64_C(0x1234567887658001), upper | 5, upper | 15, 0},
        {{0x66, 0x0f, 0xbd, 0xc9}, 4, 1, 1, upper, upper, upper, zero}
    };
    const uint64_t zero_defined = UINT64_C(1) << USIR_FLAG_ZERO;
    const uint64_t direction_defined = UINT64_C(1) << USIR_FLAG_DIRECTION;
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x30;
    const uint64_t rip = CODE_VA + offset;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.control + offset, cases[sample].bytes, length);
        fixture.control[offset + length] = 0xf4;
        SkrX64SystemState state = initial_state(0, rip);
        const unsigned source = cases[sample].source;
        const unsigned dest = cases[sample].destination;
        state.registers[dest] = cases[sample].old_destination;
        state.registers[source] = cases[sample].input;
        state.rflags = sample ? ALU_INITIAL_RFLAGS : SKR_X64_INTERRUPT_RFLAGS_FIXED;
        state.defined_flags = (sample & 1u) ? direction_defined : SKR_X64_SYSTEM_DEFINED_FLAGS;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[dest] = cases[sample].result;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & (fixed | zero)) ==
               ((sample ? fixed : SKR_X64_INTERRUPT_RFLAGS_FIXED) | cases[sample].flags));
        assert(state.defined_flags == (zero_defined | direction_defined));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].bytes, length, rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const uint8_t rejected[][5] = {
        {0x0f, 0xbc, 0x02},              /* Memory source. */
        {0x48, 0x0f, 0xbd, 0x02},        /* Memory BSR remains outside this profile. */
        {0xf3, 0x48, 0x0f, 0xbc, 0x02},  /* F3 does not admit memory. */
        {0xf0, 0x48, 0x0f, 0xbc, 0xc9},  /* LOCK on a register. */
        {0x64, 0x48, 0x0f, 0xbc, 0xc9},  /* FS prefix. */
        {0xf3, 0x48, 0x0f, 0xbd, 0xc9},  /* F3 outside BSF and existing recognized forms. */
        {0xf3, 0x0f, 0x1e, 0xfb}        /* ENDBR32 remains outside the AMD64 profile. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample], sizeof rejected[sample], rip, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_rip_relative_memory_inc_dec(SkrX64RunMode mode) {
    const uint64_t pointer = CODE_VA + 0xf4000;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t initial = UINT64_C(0xff80492a7fffffff);
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t carry = UINT64_C(1) << USIR_FLAG_CARRY;
    for (unsigned carry_defined = 0; carry_defined <= 1; ++carry_defined) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        write64(machine, leaf_address(pointer), leaf);
        write64(machine, DATA_PA, initial);
        SkrX64SystemState state = initial_state(0, CODE_VA + INC_MEMORY_RIP);
        if (!carry_defined) state.defined_flags &= ~carry;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + INC_MEMORY_RIP + 6);
        assert(result.memory_address == pointer && result.memory_width == 4);
        assert(state.rflags == (flags_base | carry_defined | UINT64_C(0x894)));
        assert(state.defined_flags == before.defined_flags && (result.machine.flags & carry));
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA) == UINT64_C(0xff80492a80000000));
        assert(read64(machine, leaf_address(pointer)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

        state.rip = CODE_VA + DEC_MEMORY_RIP;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + DEC_MEMORY_RIP + 6);
        assert(result.memory_address == pointer && result.memory_width == 4);
        assert(state.rflags == (flags_base | carry_defined | UINT64_C(0x814)));
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA) == initial);
        assert(read64(machine, DATA_PA + 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
    }
}

static void verify_split_memory_inc_dec(SkrX64RunMode mode, unsigned locked) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 4;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF | 1;
    write64(machine, leaf_address(DATA_VA), first);
    assert(skr_machine_write_le(machine, first_slot, 4, 0) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, USER_DATA_PA, 4, UINT32_C(0x80000000)) == SKR_MACHINE_OK);
    const uint64_t dec_rip = CODE_VA + (locked ? LOCK_DEC_QWORD : DEC_MEMORY_QWORD);
    const uint64_t inc_rip = CODE_VA + (locked ? LOCK_INC_QWORD : INC_MEMORY_QWORD);
    SkrX64SystemState state = initial_state(0, dec_rip);
    state.registers[3] = USER_DATA_VA - 4;
    const SkrX64SystemState before = state;

    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == before.defined_flags);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot - 4) == UINT32_C(0xa5a5a5a5));
        assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a80000000));
    }

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == dec_rip + 3 + locked);
    assert(result.memory_address == USER_DATA_VA - 4 && result.memory_width == 8);
    assert(state.rflags == (flags_base | UINT64_C(0x814)) && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot - 4) == UINT64_C(0xffffffffa5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a7fffffff));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state.rip = inc_rip;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == inc_rip + 3 + locked);
    assert(state.rflags == (flags_base | UINT64_C(0x894)) && state.defined_flags == before.defined_flags);
    assert(read64(machine, first_slot - 4) == UINT32_C(0xa5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a80000000));
}

static void verify_memory_inc_dec_aliases(SkrX64RunMode mode, unsigned locked) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t leaf_page = TABLE_PA + 3 * PAGE_SIZE;
    const uint64_t alias_leaf = leaf_page | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t leaf_address_pa = leaf_address(NX_VA);
    const uint64_t inc_rip = CODE_VA + (locked ? LOCK_INC_QWORD : INC_MEMORY_QWORD);
    write64(machine, leaf_address_pa, alias_leaf);
    SkrX64SystemState state = initial_state(0, inc_rip);
    state.registers[3] = NX_VA + (leaf_address_pa - leaf_page);
    SkrX64RunResult result;

    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == inc_rip + 3 + locked && result.memory_width == 8);
    assert(read64(machine, leaf_address_pa) == ((alias_leaf | PTE_ACCESSED | PTE_DIRTY) + 1));
    assert(state.rflags & 1);

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_and_mmio_read, observe_and_mmio_write) ==
           SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), mmio_leaf);
    state = initial_state(0, CODE_VA + (locked ? LOCK_DEC_QWORD : DEC_MEMORY_QWORD));
    const SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
    assert(result.memory_address == DATA_VA + DATA_OFFSET && !result.instructions);
    assert(!result.mmio_accesses && !calls && read64(machine, leaf_address(DATA_VA)) == mmio_leaf);
    assert(state.rip == before.rip && state.rflags == before.rflags);
    assert(state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
}

static void verify_locked_memory_inc_dec(SkrX64RunMode mode) {
    const uint64_t pointer = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t value = UINT64_C(0xff80492a7fffffff);
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t carry = UINT64_C(1) << USIR_FLAG_CARRY;
    const struct { unsigned incoming, defined; } carry_cases[] = {{0, 1}, {1, 1}, {1, 0}};
    const unsigned offsets[] = {LOCK_INC_DWORD, LOCK_DEC_DWORD};
    const uint64_t expected_values[] = {UINT64_C(0xff80492a80000000), value};
    const uint64_t expected_flags[] = {UINT64_C(0x894), UINT64_C(0x814)};

    for (size_t sample = 0; sample < sizeof carry_cases / sizeof carry_cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, value);
        SkrX64SystemState state = initial_state(0, CODE_VA + LOCK_INC_DWORD);
        state.registers[3] = pointer - 0x58;
        state.rflags = flags_base | carry_cases[sample].incoming;
        if (!carry_cases[sample].defined) state.defined_flags &= ~carry;
        const SkrX64SystemState before = state;
        const unsigned visible_carry = carry_cases[sample].incoming & carry_cases[sample].defined;

        for (size_t step = 0; step < sizeof offsets / sizeof offsets[0]; ++step) {
            const uint64_t rip = CODE_VA + offsets[step];
            state.rip = rip;
            SkrX64RunResult result;
            assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + 4);
            assert(result.memory_address == pointer && result.memory_width == 4);
            assert(state.rflags == (flags_base | visible_carry | expected_flags[step]));
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read64(machine, DATA_PA + DATA_OFFSET) == expected_values[step]);
            assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    static const uint8_t rejected[][5] = {
        {0xf0, 0xff, 0xc3},              /* register INC */
        {0xf0, 0x48, 0xff, 0xcb},        /* register DEC */
        {0xf0, 0xff, 0x13},              /* memory CALL */
        {0xf0, 0xff, 0x23},              /* memory JMP */
        {0xf0, 0xff, 0x33},              /* memory PUSH */
        {0xf0, 0x66, 0xff, 0x03},        /* word INC */
        {0xf0, 0x64, 0xff, 0x03},        /* FS override */
        {0xf0, 0x66, 0x0f, 0xb1, 0x13}  /* word CMPXCHG */
    };
    Fixture fixture;
    init_fixture(&fixture);
    write64(&fixture.machine, leaf_address(DATA_VA), leaf);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + LOCK_INC_DWORD, rejected[sample], sizeof rejected[sample]);
        const uint64_t rip = CODE_VA + LOCK_INC_DWORD;
        SkrX64SystemState state = initial_state(0, rip);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
        assert(read64(&fixture.machine, leaf_address(DATA_VA)) == leaf);
    }

    verify_split_memory_inc_dec(mode, 1);
    verify_memory_inc_dec_aliases(mode, 1);
}

static void verify_locked_cmpxchg_memory(SkrX64RunMode mode) {
    const uint64_t pointer = DATA_VA + DATA_OFFSET;
    const uint64_t other = USER_DATA_VA + DATA_OFFSET;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct {
        unsigned offset;
        uint64_t accumulator, prior, next_accumulator, stored, flags;
    } cases[] = {
        {LOCK_CMPXCHG, 0, 0, 0, STORED_DATA, 0x44},
        {LOCK_CMPXCHG, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000000),
                       UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), 0x885},
        {LOCK_CMPXCHG_ACCUMULATOR, pointer, other, other, other, 0x85},
        {LOCK_CMPXCHG_ACCUMULATOR, pointer, pointer, pointer, pointer, 0x44},
        {LOCK_CMPXCHG_SOURCE_POINTER, 1, 1, 1, pointer, 0x44}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, cases[sample].prior);
        const uint64_t rip = CODE_VA + cases[sample].offset;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = cases[sample].accumulator;
        state.registers[11] = pointer;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[0] = cases[sample].next_accumulator;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + 5);
        assert(result.memory_address == pointer && result.memory_width == 8);
        assert(state.rflags == (flags_base | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == cases[sample].stored);
        assert(read64(machine, USER_DATA_PA + DATA_OFFSET) == INITIAL_DATA);
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    Fixture fixture;
    init_fixture(&fixture);
    fixture.control[LOCK_CMPXCHG + 4] = 0xd3; /* LOCK with a register destination. */
    SkrX64SystemState state = initial_state(0, CODE_VA + LOCK_CMPXCHG);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == CODE_VA + LOCK_CMPXCHG);
}

static void verify_locked_cmpxchg_dword_memory(SkrX64RunMode mode) {
    const uint64_t pointer = DATA_VA + DATA_OFFSET;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t upper = UINT64_C(0xffeeddcc00000000);
    const uint64_t sentinel = UINT64_C(0x1122334400000000);
    const uint32_t aliased_low = (uint32_t)pointer + PAGE_SIZE;
    const struct {
        unsigned offset, length;
        uint64_t accumulator, source, next_accumulator;
        uint32_t prior, stored;
        uint64_t flags;
    } cases[] = {
        {LOCK_CMPXCHG_DWORD, 4, 0, 0xff, 0, 0, 0xff, 0x44}, /* Linux lock acquisition. */
        {LOCK_CMPXCHG_DWORD, 4, upper | 0x33, UINT64_C(0x8877665544556677), upper | 0x33,
                               0x33, 0x44556677, 0x44},
        {LOCK_CMPXCHG_DWORD, 4, upper | UINT32_C(0x7fffffff), STORED_DATA, UINT32_C(0x80000000),
                               UINT32_C(0x80000000), UINT32_C(0x80000000), 0x885},
        {LOCK_CMPXCHG_DWORD, 4, upper, STORED_DATA, 1, 1, 1, 0x95},
        {LOCK_CMPXCHG_DWORD_EXTENDED, 5, upper | 2, UINT64_C(0xaabbccddfed54321), upper | 2,
                                        2, UINT32_C(0xfed54321), 0x44},
        {LOCK_CMPXCHG_DWORD_ALIAS, 4, pointer, 0, aliased_low, aliased_low, aliased_low, 0x85}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, sentinel | cases[sample].prior);
        const uint64_t rip = CODE_VA + cases[sample].offset;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = cases[sample].accumulator;
        state.registers[2] = cases[sample].source;
        state.registers[7] = pointer;
        state.registers[10] = cases[sample].source;
        state.registers[15] = pointer;
        state.rflags = ALU_INITIAL_RFLAGS;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[0] = cases[sample].next_accumulator;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(result.memory_address == pointer && result.memory_width == 4);
        assert(state.rflags == (flags_base | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == (sentinel | cases[sample].stored));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    Fixture fixture;
    init_fixture(&fixture);
    fixture.control[LOCK_CMPXCHG_DWORD + 3] = 0xd7; /* LOCK with a register destination. */
    SkrX64SystemState state = initial_state(0, CODE_VA + LOCK_CMPXCHG_DWORD);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == CODE_VA + LOCK_CMPXCHG_DWORD);
}

static void verify_locked_cmpxchg_dword_split(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0x0000a5a5a5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5a5a5a8000);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t rip = CODE_VA + LOCK_CMPXCHG_DWORD;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    write64(machine, leaf_address(DATA_VA), first);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = UINT64_C(0xcfd137a97fffffff);
    state.registers[2] = UINT64_C(0x11aaf1b2c70854e9);
    state.registers[7] = USER_DATA_VA - 2;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t fault = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, fault, mode) == 4);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 4);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 4 && state.registers[0] == UINT32_C(0x80000000));
    assert(state.rflags == (flags_base | UINT64_C(0x885)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state.rip = rip;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 4 && state.registers[0] == UINT32_C(0x80000000));
    assert(state.rflags == (flags_base | UINT64_C(0x44)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot) == UINT64_C(0x54e9a5a5a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a5a5ac708));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_locked_memory_xadd(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x50;
    const uint64_t rip = CODE_VA + offset;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct {
        uint8_t bytes[5];
        unsigned length, width, base, source;
        uint64_t input, prior, output, replaced, flags;
    } cases[] = {
        {{0xf0, 0x48, 0x0f, 0xc1, 0x07}, 5, 8, 7, 0, UINT64_MAX, 1, 0, 1, 0x55}, /* Linux. */
        {{0xf0, 0x45, 0x0f, 0xc1, 0x17}, 5, 4, 15, 10, UINT64_C(0x8877665500000001),
         UINT64_C(0xaabbccdd7fffffff), UINT64_C(0xaabbccdd80000000), UINT32_C(0x7fffffff), 0x894},
        {{0xf0, 0x48, 0x0f, 0xc1, 0x00}, 5, 8, 0, 0, address, 1, address + 1, 1, 0x04}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        memcpy(fixture.control + offset, cases[sample].bytes, cases[sample].length);
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, cases[sample].prior);
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[cases[sample].base] = address;
        state.registers[cases[sample].source] = cases[sample].input;
        state.rflags = ALU_INITIAL_RFLAGS;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].source] = cases[sample].replaced;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(result.memory_address == address && result.memory_width == cases[sample].width);
        assert(state.rflags == (fixed | cases[sample].flags) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == cases[sample].output);
        assert(read64(machine, DATA_PA + DATA_OFFSET + 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint8_t rejected[][6] = {
        {0xf0, 0x48, 0x0f, 0xc1, 0xc7},       /* LOCK register destination. */
        {0xf0, 0x66, 0x0f, 0xc1, 0x07},       /* Word memory destination. */
        {0xf0, 0x0f, 0xc0, 0x07},             /* Byte memory destination. */
        {0xf0, 0x64, 0x48, 0x0f, 0xc1, 0x07}, /* FS override. */
        {0x48, 0x0f, 0xc1, 0x07}              /* Unlocked XADD outside this profile. */
    };
    write64(machine, leaf_address(DATA_VA), leaf);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + offset, rejected[sample], sizeof rejected[sample]);
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[7] = address;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == address + 1);
        assert(read64(machine, leaf_address(DATA_VA)) == leaf);
    }
}

static void verify_split_locked_memory_xadd(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x50;
    const uint8_t bytes[] = {0xf0, 0x48, 0x0f, 0xc1, 0x07};
    memcpy(fixture.control + offset, bytes, sizeof bytes);
    const uint64_t rip = CODE_VA + offset;
    const uint64_t split = USER_DATA_VA - 4;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0x00000001a5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5a00000000);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    write64(machine, leaf_address(DATA_VA), first);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[7] = split;
    state.registers[0] = UINT64_MAX;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    SkrX64RunResult result;
    const SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof bytes);
    assert(result.memory_address == split && result.memory_width == 8 && state.registers[0] == 1);
    assert(!memcmp(state.registers + 1, before.registers + 1, sizeof state.registers - sizeof(uint64_t)));
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    assert(state.rflags == (fixed | UINT64_C(0x55)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot) == UINT64_C(0x00000000a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_locked_cmpxchg_split(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 4;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t rip = CODE_VA + LOCK_CMPXCHG;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    write64(machine, leaf_address(DATA_VA), first);
    assert(skr_machine_write_le(machine, first_slot, 4, 1) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, USER_DATA_PA, 4, 0) == SKR_MACHINE_OK);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = 0;
    state.registers[3] = USER_DATA_VA - 4;

    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        /* Even a comparison that would fail requires a writable destination. */
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot - 4) == UINT64_C(0x00000001a5a5a5a5));
        assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a00000000));
    }

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 5 && state.registers[0] == 1);
    assert(state.rflags == (flags_base | UINT64_C(0x95)) &&
           state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot - 4) == UINT64_C(0x00000001a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a00000000));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state.rip = rip;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 5 && state.registers[0] == 1);
    assert(state.rflags == (flags_base | UINT64_C(0x44)));
    assert(read64(machine, first_slot - 4) == ((uint64_t)(uint32_t)STORED_DATA << 32 | UINT32_C(0xa5a5a5a5)));
    assert(read64(machine, USER_DATA_PA) == (UINT64_C(0x5a5a5a5a00000000) | (STORED_DATA >> 32)));
}

static void verify_locked_cmpxchg_alias_and_mmio(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t leaf_page = TABLE_PA + 3 * PAGE_SIZE;
    const uint64_t alias_leaf = leaf_page | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t leaf_address_pa = leaf_address(NX_VA);
    const uint64_t rip = CODE_VA + LOCK_CMPXCHG;
    write64(machine, leaf_address_pa, alias_leaf);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = alias_leaf | PTE_ACCESSED | PTE_DIRTY;
    state.registers[2] = alias_leaf & ~PTE_PRESENT;
    state.registers[3] = NX_VA + (leaf_address_pa - leaf_page);
    SkrX64RunResult result;

    /* Compare sees pending A/D on its own PTE, then the explicit store replaces them. */
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 5 && (state.rflags & UINT64_C(0x40)));
    assert(state.registers[0] == (alias_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address_pa) == (alias_leaf & ~PTE_PRESENT));

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) ==
           SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), first);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    for (unsigned split = 0; split <= 1; ++split) {
        state = initial_state(0, rip);
        state.registers[3] = USER_DATA_VA - split * 4;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
        assert(result.memory_address == USER_DATA_VA && !result.instructions);
        assert(!result.mmio_accesses && !calls && read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, DATA_PA + PAGE_SIZE - 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
        assert(state.rip == before.rip && state.rflags == before.rflags);
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }
}

static void verify_guest_nxe(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t nx_leaf = NX_PA | PTE_PRESENT | PTE_NX;
    SkrX64SystemState state = initial_state(0, NX_VA);
    SkrX64RunResult result;

    verify_page_fault(&fixture, &state, NX_VA,
                      SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION, mode);
    assert(state.mmu_controls_loaded && state.nx_enabled && state.write_protect);
    assert(read64(machine, leaf_address(NX_VA)) == nx_leaf);

    state.rip = CODE_VA + EFER_FIRST_READ;
    set_efer_operand(&state, 0);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + EFER_WRITE);
    assert(state.registers[0] == (EFER_BASE | SKR_X64_EFER_NXE) && !state.registers[2]);

    set_efer_operand(&state, EFER_BASE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + EFER_SECOND_READ);
    assert(!state.nx_enabled && state.write_protect && state.syscall.sce);

    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CPUID_OFFSET);
    assert(state.registers[0] == EFER_BASE && !state.registers[2] && !state.nx_enabled);
    state.registers[0] = UINT32_C(0x80000001);
    state.registers[1] = 0;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && (state.registers[2] & CPUID_NX) && !state.nx_enabled);

    state.rip = NX_VA;
    verify_page_fault(&fixture, &state, NX_VA,
                      SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_RESERVED, mode);
    assert(!state.nx_enabled && read64(machine, leaf_address(NX_VA)) == nx_leaf);

    state.rip = CODE_VA + EFER_WRITE;
    set_efer_operand(&state, EFER_BASE | SKR_X64_EFER_NXE);
    assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CPUID_OFFSET);
    assert(state.nx_enabled && state.write_protect && state.syscall.sce);
    assert(state.registers[0] == (EFER_BASE | SKR_X64_EFER_NXE) && !state.registers[2]);

    write64(machine, leaf_address(NX_VA), nx_leaf & ~PTE_NX);
    state.rip = NX_VA;
    assert(run(&fixture, &prepared, &state, 4, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.exception_entries && state.halted);
    assert(state.rip == NX_VA + sizeof target_code && state.registers[0] == CODE_MARK);
    assert(read64(machine, leaf_address(NX_VA)) == (NX_PA | PTE_PRESENT | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_invalid_controls(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64RunResult result;
    SkrX64SystemState state = initial_state(0, CODE_VA + CR0_WRITE_OFFSET);
    const uint64_t invalid_cr0[] = {CR0_BASE | (UINT64_C(1) << 30), CR0_BASE & ~SKR_X64_CR0_PG};
    for (size_t index = 0; index < sizeof invalid_cr0 / sizeof invalid_cr0[0]; ++index) {
        state.registers[0] = invalid_cr0[index];
        SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && result.mmu_status == SKR_X64_MMU_INVALID_CONFIG);
        assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
        assert(state.write_protect && state.nx_enabled);
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(before.registers, state.registers, sizeof before.registers));
    }

    state.rip = CODE_VA + EFER_WRITE;
    set_efer_operand(&state, SKR_X64_EFER_LMA); /* A rejected LME change leaves SCE and NXE set. */
    SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
    assert(!result.instructions && result.syscall_status == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
    assert(state.syscall.sce && state.nx_enabled && state.write_protect);
    assert(!memcmp(before.registers, state.registers, sizeof before.registers));

    SkrX64MmuConfig no_nx = prepared;
    no_nx.nx_enabled = 0;
    no_nx.write_protect = 0;
    state = initial_state(0, CODE_VA);
    assert(run(&fixture, &no_nx, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[8] == CR0_BASE);
    assert(state.mmu_controls_loaded && !state.nx_enabled && !state.write_protect);
    state.rip = CODE_VA + EFER_WRITE;
    set_efer_operand(&state, EFER_BASE | SKR_X64_EFER_NXE);
    before = state;
    assert(run(&fixture, &no_nx, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
    assert(!result.instructions && result.syscall_status == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
    assert(state.syscall.sce && !state.nx_enabled && !state.write_protect);
    assert(!memcmp(before.registers, state.registers, sizeof before.registers));
}

static void verify_linux_boot_entry(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    assert(skr_machine_map_ram(machine, CODE_VA, fixture.control, sizeof fixture.control,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    memset(fixture.data, 0, sizeof fixture.data); /* synthetic boot parameters */
    assert(skr_machine_map_ram(machine, DATA_VA, fixture.data, sizeof fixture.data,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(machine, leaf_address(CODE_VA), CODE_VA | PTE_PRESENT);
    write64(machine, leaf_address(DATA_VA), DATA_VA | PTE_PRESENT | PTE_WRITE);
    write64(machine, GDT_PA + BOOT_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + BOOT_DS, STACK_DESCRIPTOR);

    const uint64_t entry = CODE_VA + BOOT_ENTRY_OFFSET;
    SkrX64SystemState state = initial_state(0, entry);
    state.cs = BOOT_CS;
    state.ss = BOOT_DS;
    state.registers[6] = DATA_VA;
    state.rflags = (state.rflags & ~SKR_X64_INTERRUPT_RFLAGS_IF) | RFLAGS_DF;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == entry + 1);
    assert(result.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
    assert(state.rflags == (before.rflags & ~RFLAGS_DF) && state.defined_flags == before.defined_flags);
    assert(state.registers[6] == DATA_VA);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.cs == BOOT_CS && state.ss == BOOT_DS && !state.halted);

    assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && state.rip == entry + 3 && state.halted);
    assert(state.rflags == (before.rflags & ~RFLAGS_DF) && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == (DATA_VA | PTE_PRESENT | PTE_WRITE));
}

static void verify_cr4_dispatch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuConfig seeded = prepared;
    seeded.cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PGE;
    SkrX64SystemState state = initial_state(0, CODE_VA + CR4_READ);
    state.registers[9] = SKR_X64_CR4_PAE;
    SkrX64RunResult result;

    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.cr4_loaded && state.cr4 == seeded.cr4 && state.registers[8] == seeded.cr4);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR4_WRITE);
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(state.rflags == (INITIAL_RFLAGS & ~UINT64_C(0x41)));

    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR4_READ_RSP);
    assert(seeded.cr4 == (SKR_X64_CR4_PAE | SKR_X64_CR4_PGE) && state.cr4 == SKR_X64_CR4_PAE);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[4] == SKR_X64_CR4_PAE);

    const uint64_t rejected[] = {0, SKR_X64_CR4_PGE, SKR_X64_CR4_PSE, UINT64_C(0x1060),
                                 SKR_X64_CR4_PAE | (UINT64_C(1) << 17)};
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        state = initial_state(0, CODE_VA + CR4_WRITE);
        state.registers[9] = rejected[sample];
        const SkrX64SystemState before = state;
        assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(result.mmu_status == SKR_X64_MMU_INVALID_CONFIG && !result.instructions);
        assert(state.rip == before.rip && state.cr4 == seeded.cr4);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }

    const unsigned privileged[] = {CR4_READ, CR4_WRITE};
    for (size_t sample = 0; sample < sizeof privileged / sizeof privileged[0]; ++sample) {
        state = initial_state(3, CODE_VA + privileged[sample]);
        const SkrX64SystemState before = state;
        assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_PRIVILEGE_FAULT);
        assert(!result.instructions && state.rip == before.rip && state.cr4 == seeded.cr4);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }

    state = initial_state(0, CODE_VA + CR4_READ);
    state.cr4_loaded = 1;
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
    assert(result.mmu_status == SKR_X64_MMU_INVALID_CONFIG && !result.instructions && state.cr4 == 0);
    state.cr4_loaded = 2;
    state.cr4 = SKR_X64_CR4_PAE;
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
}

static void verify_cr4_pse_startup(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuConfig seeded = prepared;
    seeded.cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PGE;
    const uint64_t expected = seeded.cr4 | SKR_X64_CR4_PSE;
    SkrX64SystemState state = initial_state(0, CODE_VA + CR4_LINUX_READ);
    SkrX64RunResult result;

    assert(run(&fixture, &seeded, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CR4_LINUX_WRITE);
    assert(state.registers[1] == expected && state.cr4_loaded && state.cr4 == seeded.cr4);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR4_LINUX_READBACK);
    assert(state.cr4 == expected && seeded.cr4 == (SKR_X64_CR4_PAE | SKR_X64_CR4_PGE));
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.cr4 == expected && state.registers[0] == expected);

    state = initial_state(0, CODE_VA + CR4_LINUX_READBACK);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.cr4 == seeded.cr4 && state.registers[0] == seeded.cr4);
}

static void verify_all(SkrX64RunMode mode) {
    verify_write_protect(mode);
    verify_cr0_mp_am_startup(mode);
    verify_cr0_extra_flags_seed(mode);
    verify_user_cannot_bypass_write_protect(mode);
    verify_cs_padded_register_xor(mode);
    verify_byte_and_registers(mode);
    verify_byte_and_ram(mode);
    verify_byte_and_mmio(mode);
    verify_system_word_sar_memory(mode);
    verify_register_xor_memory(mode);
    verify_register_byte_and_memory(mode);
    verify_memory_byte_register_or(mode);
    verify_memory_byte_immediate_xor(mode);
    verify_memory_byte_immediate_add(mode);
    verify_memory_qword_register_or(mode);
    verify_locked_memory_byte_or(mode);
    verify_memory_bit_test(mode);
    verify_memory_bit_immediate_set(mode);
    verify_memory_bit_set(mode);
    verify_memory_setcc(mode);
    verify_split_word_sbb(mode);
    verify_rip_relative_immediate_add_sub(mode);
    verify_rip_relative_memory_and_immediate_dword(mode);
    verify_split_memory_and_immediate_dword(mode);
    verify_word_memory_register_add(mode);
    verify_split_word_memory_register_add(mode);
    verify_locked_memory_add_immediate(mode);
    verify_locked_memory_register_add(mode);
    verify_split_locked_memory_register_add(mode);
    verify_register_adc_immediate_dword(mode);
    verify_memory_adc_immediate_dword(mode);
    verify_accumulator_al_or_immediate(mode);
    verify_register_bit_scan(mode);
    verify_rip_relative_memory_inc_dec(mode);
    verify_split_memory_inc_dec(mode, 0);
    verify_memory_inc_dec_aliases(mode, 0);
    verify_locked_memory_inc_dec(mode);
    verify_locked_cmpxchg_memory(mode);
    verify_locked_cmpxchg_dword_memory(mode);
    verify_locked_cmpxchg_dword_split(mode);
    verify_locked_memory_xadd(mode);
    verify_split_locked_memory_xadd(mode);
    verify_locked_cmpxchg_split(mode);
    verify_locked_cmpxchg_alias_and_mmio(mode);
    verify_guest_nxe(mode);
    verify_invalid_controls(mode);
    verify_linux_boot_entry(mode);
    verify_cr4_dispatch(mode);
    verify_cr4_pse_startup(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest CR0.WP and EFER.NXE: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest CR0.WP and EFER.NXE: PASS");
    }
    puts("AMD64 System Mode 16-bit memory SAR, flags, precise faults and MMIO refusal: PASS");
    puts("AMD64 kernel entry +0x200 CLD/CLI/HLT: PASS");
    puts("AMD64 System CR0.MP/AM Linux write, readback and persistence: PASS");
    puts("AMD64 System CR4 readback, persistence and precise rejections: PASS");
    puts("AMD64 CS-prefixed register XOR, instruction length and split fetch: PASS");
    puts("AMD64 byte AND immediate, precise RAM RMW and MMIO suppression: PASS");
    puts("AMD64 byte AND from read-only RAM, flags and partial register preservation: PASS");
    puts("AMD64 register XOR from checked read-only RAM, flags and precise faults: PASS");
    puts("AMD64 byte register OR, precise RAM RMW and MMIO suppression: PASS");
    puts("AMD64 byte memory immediate XOR, exact RAM write, flags and faults: PASS");
    puts("AMD64 byte memory immediate ADD, exact RAM write and arithmetic flags: PASS");
    puts("AMD64 OR qword register to RAM, flags and precise split writes: PASS");
    puts("AMD64 serialized LOCK OR byte immediate, precise RAM RMW and flags: PASS");
    puts("AMD64 checked RAM BT bit-string offsets, flags and split read faults: PASS");
    puts("AMD64 checked RAM BTS without LOCK, signed offsets and split write faults: PASS");
    puts("AMD64 immediate qword RAM BTS, modulo bit offset and precise split writes: PASS");
    puts("AMD64 checked RAM SETcc predicates, write-only backing and precise faults: PASS");
    puts("AMD64 split-page word SBB and precise write rejection: PASS");
    puts("AMD64 RIP-relative immediate RAM ADD/SUB and precise write rejection: PASS");
    puts("AMD64 dword immediate AND, RIP-relative addressing and precise writes: PASS");
    puts("AMD64 word register ADD to RAM, flags and precise split writes: PASS");
    puts("AMD64 serialized LOCK ADD register to dword/qword RAM, flags and split faults: PASS");
    puts("AMD64 serialized LOCK ADD imm8 to dword RAM, including no-op write: PASS");
    puts("AMD64 dword register ADC immediate, carry input and arithmetic flags: PASS");
    puts("AMD64 memory dword ADC, carry validity and precise split writes: PASS");
    puts("AMD64 accumulator OR AL,imm8, partial register and logical flags: PASS");
    puts("AMD64 register BSF/BSR widths, BMI1-disabled F3 fallback and defined flags: PASS");
    puts("AMD64 memory INC/DEC carry, split writes, PTE aliases and MMIO: PASS");
    puts("AMD64 serialized LOCK INC/DEC, carry, split faults and MMIO: PASS");
    puts("AMD64 serialized LOCK CMPXCHG qword, flags, split faults and aliases: PASS");
    puts("AMD64 serialized LOCK CMPXCHG dword, RAX and exact split writes: PASS");
    puts("AMD64 serialized LOCK XADD memory, register exchange, flags and split faults: PASS");
    return 0;
}
