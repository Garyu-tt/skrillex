/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main stack_regression_main
#include "x64_system_stack_regression.c"
#undef main

static uint64_t digest = UINT64_C(14695981039346656037);
static unsigned controls, native_controls;

static void record(const void *data, size_t size) {
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; ++i) digest = (digest ^ bytes[i]) * UINT64_C(1099511628211);
}

static void record_run(const Fixture *fixture, const SkrX64SystemState *state,
                        const SkrX64RunResult *result, SkrX64RunStatus status) {
    record(fixture->stack, sizeof fixture->stack);
    record(fixture->tables, sizeof fixture->tables);
    record(fixture->code, sizeof fixture->code);
    record(state->registers, sizeof state->registers);
    const uint64_t values[] = {state->rip, state->rflags, state->defined_flags, state->cr2,
        result->instructions, result->interrupt_entries, result->exception_entries,
        result->memory_address, result->memory_width, result->memory_status,
        result->interrupt_vector, result->interrupt_status, result->mmu_status,
        result->mmu.linear_address, result->mmu.page_fault_error, status};
    record(values, sizeof values);
    ++controls;
}

static SkrX64SystemState stos_state(unsigned width, int backward, uint64_t address, uint64_t count) {
    const unsigned offset = width == 1 ? REP_STOS_BYTE : width == 2 ? REP_STOS_WORD :
                            width == 4 ? REP_STOS_DWORD : REP_STOS_QWORD;
    SkrX64SystemState state = initial_state(CODE_VA + offset, STACK_VA0 + 128, 0);
    state.rflags &= ~(RFLAGS_DF | SKR_X64_INTERRUPT_RFLAGS_IF);
    if (backward) state.rflags |= RFLAGS_DF;
    state.registers[0] = UINT64_C(0x8877665544332211);
    state.registers[1] = count;
    state.registers[7] = address;
    return state;
}

static void expected_stos(uint8_t *bytes, size_t offset, size_t count,
                           unsigned width, int backward, uint64_t value) {
#if defined(__x86_64__)
    void *destination = bytes + offset;
    size_t remaining = count;
#define NATIVE_STOS(suffix) do { \
    if (backward) __asm__ volatile("std; rep stos" suffix "; cld" \
        : "+D"(destination), "+c"(remaining) : "a"(value) : "memory", "cc"); \
    else __asm__ volatile("cld; rep stos" suffix \
        : "+D"(destination), "+c"(remaining) : "a"(value) : "memory", "cc"); \
} while (0)
    switch (width) {
    case 1: NATIVE_STOS("b"); break;
    case 2: NATIVE_STOS("w"); break;
    case 4: NATIVE_STOS("l"); break;
    case 8: NATIVE_STOS("q"); break;
    default: assert(0);
    }
#undef NATIVE_STOS
    assert(!remaining);
    assert((uint8_t *)destination == bytes + offset +
        (backward ? -(ptrdiff_t)(count * width) : (ptrdiff_t)(count * width)));
    ++native_controls;
#else
    for (size_t element = 0; element < count; ++element) {
        size_t at = backward ? offset - element * width : offset + element * width;
        for (unsigned byte = 0; byte < width; ++byte) bytes[at + byte] = (uint8_t)(value >> (8 * byte));
    }
#endif
}

static void widths_directions_and_yields(void) {
    const size_t counts[] = {0, 1, 2, 17, 511, 1023, 1024, 1025, 1537, 2049};
    const unsigned offsets[] = {0, 1, 7};
    for (unsigned width = 1; width <= 8; width *= 2)
    for (unsigned backward = 0; backward != 2; ++backward)
    for (size_t c = 0; c < sizeof counts / sizeof counts[0]; ++c)
    for (size_t a = 0; a < sizeof offsets / sizeof offsets[0]; ++a) {
        const size_t count = counts[c];
        if (count * width > 2 * PAGE - 32) continue;
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t expected[2 * PAGE];
        memcpy(expected, fixture.stack, sizeof expected);
        size_t offset = backward ? 2 * PAGE - 16 - width - offsets[a] : 16 + offsets[a];
        SkrX64SystemState state = stos_state(width, backward, STACK_VA0 + offset, count);
        const uint64_t rip = state.rip, flags = state.rflags;
        expected_stos(expected, offset, count, width, backward, state.registers[0]);
        size_t remaining = count;
        do {
            const size_t completed = remaining > 1024 ? 1024 : remaining;
            SkrX64RunResult result;
            SkrX64RunStatus status = run(&fixture, &state, 1, SKR_X64_RUN_REFERENCE, &result);
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
            remaining -= completed;
            assert(state.registers[1] == remaining);
            assert(result.instructions == (remaining == 0));
            assert(state.rip == rip + (remaining ? 0 : width == 1 || width == 4 ? 2 : 3));
            assert(state.rflags == flags && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            const uint64_t delta = (count - remaining) * width;
            assert(state.registers[7] == STACK_VA0 + offset + (backward ? UINT64_C(0) - delta : delta));
            record_run(&fixture, &state, &result, status);
        } while (remaining);
        assert(!memcmp(expected, fixture.stack, sizeof expected));
    }
}

static void shared_quantum(void) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t code[] = {0xf3,0xaa,0xb9,0x58,0x02,0,0,0xf3,0xaa}; /* 600, then 600 bytes. */
    memcpy(fixture.code, code, sizeof code);
    SkrX64SystemState state = stos_state(1, 0, STACK_VA0, 600);
    state.rip = CODE_VA;
    SkrX64RunResult result;
    SkrX64RunStatus status = run(&fixture, &state, 3, SKR_X64_RUN_REFERENCE, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 2);
    assert(state.rip == CODE_VA + 7 && state.registers[1] == 175);
    assert(state.registers[7] == STACK_VA0 + 1025);
    assert(fixture.stack[0][1024] == 0x11 && fixture.stack[0][1025] == 0xa5);
    record_run(&fixture, &state, &result, status);
    status = run(&fixture, &state, 1, SKR_X64_RUN_REFERENCE, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(state.rip == CODE_VA + sizeof code && !state.registers[1]);
    assert(state.registers[7] == STACK_VA0 + 1200);
    record_run(&fixture, &state, &result, status);
}

static void page_faults(void) {
    for (unsigned split = 0; split < 2; ++split) {
        Fixture fixture;
        init_fixture(&fixture);
        write64(&fixture.machine, leaf_address(STACK_VA1), 0);
        SkrX64SystemState state = stos_state(8, 0, STACK_VA1 - (split ? 4 : 16), 4);
        const uint64_t rip = state.rip;
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture, &state, 1, SKR_X64_RUN_REFERENCE, &result);
        assert(status == SKR_X64_RUN_INTERRUPT_FAULT && !result.instructions);
        assert(state.rip == rip && state.registers[1] == (split ? 4 : 2));
        assert(state.registers[7] == STACK_VA1 - (split ? 4 : 0));
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == STACK_VA1);
        if (split) assert(read_le(&fixture.machine, STACK_PA0 + PAGE - 4, 4) == UINT32_C(0xa5a5a5a5));
        else assert(read_le(&fixture.machine, STACK_PA0 + PAGE - 8, 8) == state.registers[0]);
        record_run(&fixture, &state, &result, status);
    }
}

static void refused_windows(void) {
    for (unsigned row = 0; row < 6; ++row) {
        Fixture fixture;
        init_fixture(&fixture);
        unsigned mmio_calls = 0;
        SkrX64SystemState state = stos_state(1, 0, STACK_VA0, 8);
        if (row < 2) state.registers[7] = UINT64_C(0x0000800000000000);
        if (row == 0) state.registers[1] = 0;
        if (row == 2) state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_DIRECTION);
        if (row == 3) write64(&fixture.machine, leaf_address(STACK_VA0), STACK_PA0 | PTE_PRESENT);
        if (row == 4) {
            const uint64_t mmio = UINT64_C(0x880000000);
            assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE, SKR_MACHINE_WRITE,
                &mmio_calls, NULL, observe_stos_mmio_write) == SKR_MACHINE_OK);
            write64(&fixture.machine, leaf_address(STACK_VA0), mmio | STACK_LEAF);
        }
        const uint64_t rip = state.rip, count = state.registers[1], address = state.registers[7];
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture, &state, row == 5 ? 0 : 1, SKR_X64_RUN_REFERENCE, &result);
        if (row == 0) {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && state.rip == rip + 2);
        } else {
            const SkrX64RunStatus expected = row == 2 ? SKR_X64_RUN_EXECUTION_FAILED :
                row == 3 ? SKR_X64_RUN_INTERRUPT_FAULT : row == 5 ? SKR_X64_RUN_INVALID_ARGUMENT : SKR_X64_RUN_MEMORY_FAULT;
            if (status != expected || result.instructions || state.rip != rip)
                fprintf(stderr, "refused row=%u status=%d expected=%d retired=%zu rip=%llx want=%llx\n",
                    row, status, expected, result.instructions, (unsigned long long)state.rip, (unsigned long long)rip);
            assert(status == expected && !result.instructions && state.rip == rip);
        }
        assert(state.registers[1] == count && state.registers[7] == address && !mmio_calls);
        for (size_t byte = 0; byte < sizeof fixture.stack; ++byte)
            assert(((uint8_t *)fixture.stack)[byte] == 0xa5);
        record_run(&fixture, &state, &result, status);
    }
}

static void code_alias(void) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t alias = UINT64_C(0x880000000);
    assert(skr_machine_map_ram(&fixture.machine, alias, fixture.code, sizeof fixture.code,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(STACK_VA0), alias | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY);
    fixture.code[0] = 0xf3; fixture.code[1] = 0xaa;
    SkrX64SystemState state = stos_state(1, 0, STACK_VA0, 3);
    state.rip = CODE_VA; state.registers[0] = 0x90;
    SkrX64RunResult result;
    SkrX64RunStatus status = run(&fixture, &state, 1, SKR_X64_RUN_REFERENCE, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(state.rip == CODE_VA + 1 && state.registers[1] == 2 && state.registers[7] == STACK_VA0 + 1);
    assert(fixture.code[0] == 0x90 && fixture.code[1] == 0xaa);
    record_run(&fixture, &state, &result, status);
}

static void paging_aliases(void) {
    /* Root/intermediate entries, both leaves, and the high byte of code's leaf.
     * All A/D bits are preset: a list of only pending A/D updates is insufficient. */
    for (unsigned row = 0; row < 6; ++row) {
        Fixture fixture;
        init_fixture(&fixture);
        const unsigned level = row < 3 ? row : 3;
        const uint64_t affected = row == 4 ? STACK_VA0 : CODE_VA;
        const size_t offset = index_offset(affected, 39 - level * 9) + (row == 5 ? 7 : 0);
        write64(&fixture.machine, leaf_address(STACK_VA0),
            (TABLE_PA + level * PAGE) | STACK_LEAF);
        for (size_t byte = 0; byte < sizeof fixture.tables; byte += 8) {
            uint64_t value = read_le(&fixture.machine, TABLE_PA + byte, 8);
            if (value) write64(&fixture.machine, TABLE_PA + byte, value | PTE_ACCESSED | PTE_DIRTY);
        }
        SkrX64SystemState state = stos_state(1, 0, STACK_VA0 + offset, 2);
        state.registers[0] = row == 5 ? 0x80 : 0;
        const uint64_t rip = state.rip;
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture, &state, 1, SKR_X64_RUN_REFERENCE, &result);
        assert(status == SKR_X64_RUN_INTERRUPT_FAULT && !result.instructions);
        assert(state.rip == rip && state.registers[1] == 1 && state.registers[7] == STACK_VA0 + offset + 1);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
        record_run(&fixture, &state, &result, status);
    }
}

typedef struct Polls { Fixture *fixture; unsigned calls, mutate; } Polls;

static void route(void *context, SkrX64Lapic *lapic) {
    Polls *polls = context;
    (void)lapic;
    if (++polls->calls == 3 && polls->mutate) polls->fixture->code[0] = 0x90;
}

static int pending(void *context, uint8_t *vector) { (void)context; *vector = 48; return 1; }
static int accept(void *context, unsigned vector) { (void)context; (void)vector; return 0; }

#ifdef SKR_LINUX_DIRECT_PROGRESS
static void observe(void *context, const SkrX64RunResult *result, size_t loops) {
    Polls *polls = context;
    ++polls->calls;
    assert(loops == polls->calls && result->machine.registers[1] == 8 - (loops - 1));
}
#endif

static void callback_boundaries(void) {
    for (unsigned row = 0; row < 5; ++row) {
        Fixture fixture;
        init_fixture(&fixture);
        fixture.code[0] = 0xf3; fixture.code[1] = 0xaa;
        SkrX64SystemState state = stos_state(1, 0, STACK_VA0, 8);
        state.rip = CODE_VA;
        Polls polls = {&fixture, 0, row == 1};
        const SkrX64InterruptSource source = {NULL, pending, accept};
        SkrX64SystemConfig system = {.idt = {.cs = BOOT_CS, .ss = BOOT_SS}, .lapic = &fixture.lapic};
        if (row < 2) { system.route_interrupts = route; system.route_context = &polls; }
        if (row == 2 || row == 3) system.interrupt_source = &source;
        if (row == 2) state.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
#ifdef SKR_LINUX_DIRECT_PROGRESS
        if (row == 4) {
            system.progress_observer = observe; system.progress_context = &polls;
            system.progress_loop_interval = 1;
        }
#endif
        SkrX64RunResult result;
        SkrX64RunStatus status = skr_x64_run_system(&fixture.machine, &paging, &system,
            CODE_VA, sizeof fixture.code, &state, 1, SKR_X64_RUN_REFERENCE, &result);
        if (row == 2) {
            assert(status == SKR_X64_RUN_INTERRUPT_FAULT && state.registers[1] == 8);
            assert(fixture.stack[0][0] == 0xa5 && !result.instructions);
        } else {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
            assert(state.registers[1] == 0);
            assert(state.rip == CODE_VA + 2);
            /* One poll for the A/D element, one for the chunk. */
            if (row < 2) assert(polls.calls == 2);
#ifdef SKR_LINUX_DIRECT_PROGRESS
            if (row == 4) assert(polls.calls == 8);
#endif
        }
        record_run(&fixture, &state, &result, status);
    }
}

/* A router that rewrites the instruction is observed at the next chunk. */
static void code_change_between_chunks(void) {
    Fixture fixture;
    init_fixture(&fixture);
    fixture.code[0] = 0xf3; fixture.code[1] = 0xaa;
    SkrX64SystemState state = stos_state(1, 0, STACK_VA0, 2049);
    state.rip = CODE_VA;
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
    Polls polls = {&fixture, 0, 1};
    SkrX64SystemConfig system = {.idt = {.cs = BOOT_CS, .ss = BOOT_SS}, .lapic = &fixture.lapic,
        .route_interrupts = route, .route_context = &polls};
    SkrX64RunResult result;
    /* The first run yields at the string quantum; the second sees the new code. */
    for (unsigned run = 0; run < 2; ++run)
        assert(skr_x64_run_system(&fixture.machine, &paging, &system, CODE_VA, sizeof fixture.code,
            &state, 1, SKR_X64_RUN_REFERENCE, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(polls.calls == 3 && result.instructions == 1);
    assert(state.registers[1] == 1025 && state.rip == CODE_VA + 1);
    assert(fixture.stack[0][1022] == 0x11 && fixture.stack[0][1024] == 0xa5);
}

int main(void) {
    code_change_between_chunks();
    widths_directions_and_yields();
    shared_quantum();
    page_faults();
    refused_windows();
    code_alias();
    paging_aliases();
    callback_boundaries();
    printf("STOS page semantics: %u guest checkpoints, %u native cases, digest=%016llx PASS\n",
           controls, native_controls, (unsigned long long)digest);
    return 0;
}
