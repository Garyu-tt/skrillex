/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Same fixture runs against the original element path and the page window. */
#define main stack_regression_main
#include "x64_system_stack_regression.c"
#undef main

#define SOURCE_VA (CODE_VA + 8 * PAGE)
#define DESTINATION_VA (CODE_VA + 12 * PAGE)
#define SOURCE_PA UINT64_C(0x880000000)
#define DESTINATION_PA UINT64_C(0x990000000)
#define ALIAS_PA UINT64_C(0xaa0000000)
enum { COPY_BYTES = 3 * PAGE };

typedef struct CopyFixture {
    Fixture base;
    uint8_t source[COPY_BYTES], destination[COPY_BYTES];
} CopyFixture;

static uint64_t digest;
static unsigned controls, native_controls;
static SkrX64RunMode execution_mode;

static void record(const void *data, size_t size) {
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; ++i) digest = (digest ^ bytes[i]) * UINT64_C(1099511628211);
}

static void record_run(const CopyFixture *fixture, const SkrX64SystemState *state,
                       const SkrX64RunResult *result, SkrX64RunStatus status) {
    record(fixture->source, sizeof fixture->source);
    record(fixture->destination, sizeof fixture->destination);
    record(fixture->base.stack, sizeof fixture->base.stack);
    record(fixture->base.tables, sizeof fixture->base.tables);
    record(fixture->base.code, sizeof fixture->base.code);
    record(state->registers, sizeof state->registers);
    const uint64_t values[] = {state->rip, state->rflags, state->defined_flags, state->cr2,
        state->page_fault_active, state->page_fault_no_progress, state->interrupt_shadow,
        result->instructions, result->interrupt_entries, result->exception_entries,
        result->memory_address, result->memory_width, result->memory_status,
        result->interrupt_vector, result->interrupt_status, result->mmu_status,
        result->mmu.linear_address, result->mmu.page_fault_error, status};
    record(values, sizeof values);
    ++controls;
}

static void init_copy(CopyFixture *fixture) {
    init_fixture(&fixture->base);
    for (size_t byte = 0; byte < COPY_BYTES; ++byte) {
        fixture->source[byte] = (uint8_t)(byte * 37u + byte / 251u + 17u);
        fixture->destination[byte] = 0xa5;
    }
    SkrMachine *machine = &fixture->base.machine;
    assert(skr_machine_map_ram(machine, SOURCE_PA, fixture->source, COPY_BYTES,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, DESTINATION_PA, fixture->destination, COPY_BYTES,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    for (unsigned page = 0; page < 3; ++page) {
        write64(machine, leaf_address(SOURCE_VA + page * PAGE), SOURCE_PA + page * PAGE + STACK_LEAF);
        write64(machine, leaf_address(DESTINATION_VA + page * PAGE), DESTINATION_PA + page * PAGE + STACK_LEAF);
    }
}

static void preset_ad(CopyFixture *fixture) {
    for (size_t byte = 0; byte < sizeof fixture->base.tables; byte += 8) {
        uint64_t value = read_le(&fixture->base.machine, TABLE_PA + byte, 8);
        if (value) write64(&fixture->base.machine, TABLE_PA + byte, value | PTE_ACCESSED | PTE_DIRTY);
    }
}

static SkrX64SystemState movs_state(unsigned width, int backward, uint64_t source,
                                   uint64_t destination, uint64_t count) {
    const unsigned offset = width == 1 ? REP_MOVS_BYTE : width == 2 ? REP_MOVS_WORD :
                            width == 4 ? REP_MOVS_DWORD : REP_MOVS_QWORD;
    SkrX64SystemState state = initial_state(CODE_VA + offset, STACK_VA0 + 128, 0);
    state.rflags &= ~(RFLAGS_DF | SKR_X64_INTERRUPT_RFLAGS_IF);
    if (backward) state.rflags |= RFLAGS_DF;
    state.registers[1] = count;
    state.registers[6] = source;
    state.registers[7] = destination;
    return state;
}

static void expected_movs(uint8_t *destination, const uint8_t *source,
                          size_t count, unsigned width, int backward) {
    const ptrdiff_t change = (backward ? -1 : 1) * (ptrdiff_t)(count * width);
#if defined(__x86_64__)
    const uint8_t *original_source = source;
    uint8_t *original_destination = destination;
    size_t remaining = count;
#define NATIVE_MOVS(suffix) do { \
    if (backward) __asm__ volatile("std; rep movs" suffix "; cld" \
        : "+D"(destination), "+S"(source), "+c"(remaining) : : "memory", "cc"); \
    else __asm__ volatile("cld; rep movs" suffix \
        : "+D"(destination), "+S"(source), "+c"(remaining) : : "memory", "cc"); \
} while (0)
    switch (width) {
    case 1: NATIVE_MOVS("b"); break;
    case 2: NATIVE_MOVS("w"); break;
    case 4: NATIVE_MOVS("l"); break;
    case 8: NATIVE_MOVS("q"); break;
    default: assert(0);
    }
#undef NATIVE_MOVS
    assert(!remaining && destination == original_destination + change && source == original_source + change);
    ++native_controls;
#else
    (void)change;
    for (size_t i = 0; i < count; ++i) {
        uint8_t value[8];
        const ptrdiff_t offset = (backward ? -1 : 1) * (ptrdiff_t)(i * width);
        memcpy(value, source + offset, width);
        memcpy(destination + offset, value, width);
    }
#endif
}

static void widths_directions_segments_and_yields(void) {
    const size_t counts[] = {0, 1, 2, 17, 511, 1023, 1024, 1025, 1537, 2049};
    for (unsigned width = 1; width <= 8; width *= 2)
    for (unsigned backward = 0; backward < 2; ++backward)
    for (unsigned segment = 0; segment < 3; ++segment)
    for (unsigned misalign = 0; misalign < 3; ++misalign)
    for (size_t c = 0; c < sizeof counts / sizeof counts[0]; ++c) {
        const size_t count = counts[c];
        if (count * width > COPY_BYTES - 64) continue;
        CopyFixture fixture;
        init_copy(&fixture);
        const size_t src = backward ? COPY_BYTES - 32 - width - misalign : 16 + misalign;
        const size_t dst = backward ? COPY_BYTES - 16 - width - misalign * 3 : 32 + misalign * 3;
        uint8_t expected[COPY_BYTES];
        memcpy(expected, fixture.destination, sizeof expected);
        expected_movs(expected + dst, fixture.source + src, count, width, backward);
        SkrX64SystemState state = movs_state(width, backward, SOURCE_VA + src, DESTINATION_VA + dst, count);
        if (segment) {
            const size_t offset = (size_t)(state.rip - CODE_VA);
            const size_t length = width == 1 || width == 4 ? 2 : 3;
            memmove(fixture.base.code + 1, fixture.base.code + offset, length);
            fixture.base.code[0] = segment == 1 ? 0x64 : 0x65;
            state.rip = CODE_VA;
            state.segment_bases.fs = state.segment_bases.gs = SOURCE_VA;
            state.registers[6] = src;
        }
        const uint64_t rip = state.rip, flags = state.rflags, original_source = state.registers[6];
        size_t remaining = count;
        do {
            const size_t completed = remaining > 1024 ? 1024 : remaining;
            SkrX64RunResult result;
            const SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
            remaining -= completed;
            assert(state.registers[1] == remaining && result.instructions == (remaining == 0));
            assert(state.rip == rip + (remaining ? 0 : (width == 1 || width == 4 ? 2 : 3) + (segment != 0)));
            assert(state.rflags == flags && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            const uint64_t delta = (count - remaining) * width;
            assert(state.registers[6] == original_source + (backward ? UINT64_C(0) - delta : delta));
            assert(state.registers[7] == DESTINATION_VA + dst + (backward ? UINT64_C(0) - delta : delta));
            record_run(&fixture, &state, &result, status);
        } while (remaining);
        assert(!memcmp(expected, fixture.destination, sizeof expected));
    }
}

static void overlaps_and_physical_aliases(void) {
    const int distances[] = {-17, -8, -1, 0, 1, 7, 16};
    for (unsigned width = 1; width <= 8; width *= 2)
    for (unsigned backward = 0; backward < 2; ++backward)
    for (unsigned alias = 0; alias < 2; ++alias)
    for (size_t d = 0; d < sizeof distances / sizeof distances[0]; ++d) {
        CopyFixture fixture;
        init_copy(&fixture);
        const size_t src = PAGE + 512;
        const size_t dst = src + distances[d];
        uint8_t expected[COPY_BYTES];
        memcpy(expected, fixture.source, sizeof expected);
        expected_movs(expected + dst, expected + src, 33, width, backward);
        if (alias) {
            assert(skr_machine_map_ram(&fixture.base.machine, ALIAS_PA, fixture.source, COPY_BYTES,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            for (unsigned page = 0; page < 3; ++page)
                write64(&fixture.base.machine, leaf_address(DESTINATION_VA + page * PAGE), ALIAS_PA + page * PAGE + STACK_LEAF);
        }
        preset_ad(&fixture);
        SkrX64SystemState state = movs_state(width, backward, SOURCE_VA + src,
            (alias ? DESTINATION_VA : SOURCE_VA) + dst, 33);
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && !state.registers[1]);
        assert(!memcmp(expected, fixture.source, sizeof expected));
        record_run(&fixture, &state, &result, status);
    }
}

static void shared_quantum(void) {
    CopyFixture fixture;
    init_copy(&fixture);
    const uint8_t code[] = {0xf3,0xa4,0xb9,0x58,0x02,0,0,0xf3,0xa4};
    memcpy(fixture.base.code, code, sizeof code);
    SkrX64SystemState state = movs_state(1, 0, SOURCE_VA, DESTINATION_VA, 600);
    state.rip = CODE_VA;
    SkrX64RunResult result;
    SkrX64RunStatus status = run(&fixture.base, &state, 3, execution_mode, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 2);
    assert(state.rip == CODE_VA + 7 && state.registers[1] == 175);
    assert(state.registers[6] == SOURCE_VA + 1025 && state.registers[7] == DESTINATION_VA + 1025);
    assert(!memcmp(fixture.source, fixture.destination, 1025) && fixture.destination[1025] == 0xa5);
    record_run(&fixture, &state, &result, status);
    status = run(&fixture.base, &state, 1, execution_mode, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(state.rip == CODE_VA + sizeof code && !state.registers[1]);
    assert(state.registers[6] == SOURCE_VA + 1200 && state.registers[7] == DESTINATION_VA + 1200);
    assert(!memcmp(fixture.source, fixture.destination, 1200));
    record_run(&fixture, &state, &result, status);
}

static void fault_and_retry(void) {
    /* Source/destination faults, split elements, both directions, repeated
     * unchanged refusals, then repair without restarting the instruction. */
    for (unsigned source_fault = 0; source_fault < 2; ++source_fault)
    for (unsigned split = 0; split < 2; ++split)
    for (unsigned backward = 0; backward < 2; ++backward) {
        CopyFixture fixture;
        init_copy(&fixture);
        const uint64_t fault_va = (source_fault ? SOURCE_VA : DESTINATION_VA) + (backward ? 0 : PAGE);
        const uint64_t old_pte = read_le(&fixture.base.machine, leaf_address(fault_va), 8);
        write64(&fixture.base.machine, leaf_address(fault_va), 0);
        const size_t at = backward ? PAGE + (split ? 4 : 8) : PAGE - (split ? 4 : 16);
        SkrX64SystemState state = movs_state(8, backward, SOURCE_VA + at, DESTINATION_VA + at, 4);
        const uint64_t rip = state.rip;
        const size_t completed = split ? (backward ? 1 : 0) : 2;
        const size_t fault_at = at + (backward ? -(ptrdiff_t)(completed * 8) : (ptrdiff_t)(completed * 8));
        for (unsigned retry = 0; retry < 2; ++retry) {
            SkrX64RunResult result;
            SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
            assert(status == SKR_X64_RUN_INTERRUPT_FAULT && !result.instructions && state.rip == rip);
            assert(state.registers[1] == 4 - completed);
            assert(state.registers[6] == SOURCE_VA + fault_at && state.registers[7] == DESTINATION_VA + fault_at);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
            const uint64_t expected_fault = (source_fault ? SOURCE_VA : DESTINATION_VA) +
                (backward ? fault_at : PAGE);
            assert(result.mmu.linear_address == expected_fault);
            assert(!!(result.mmu.page_fault_error & SKR_X64_MMU_PF_WRITE) == !source_fault);
            record_run(&fixture, &state, &result, status);
        }
        write64(&fixture.base.machine, leaf_address(fault_va), old_pte);
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && !state.registers[1]);
        uint8_t expected[COPY_BYTES];
        memset(expected, 0xa5, sizeof expected);
        expected_movs(expected + at, fixture.source + at, 4, 8, backward);
        assert(!memcmp(expected, fixture.destination, sizeof expected));
        record_run(&fixture, &state, &result, status);
    }
}

static int observe_copy_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    (void)offset; (void)bytes; (void)size;
    ++*(unsigned *)context;
    return 1;
}

static void refused_and_short_windows(void) {
    for (unsigned row = 0; row < 10; ++row) {
        CopyFixture fixture;
        init_copy(&fixture);
        unsigned mmio_calls = 0;
        SkrX64SystemState state = movs_state(8, 0, SOURCE_VA, DESTINATION_VA, 4);
        if (row == 0 || row == 2) state.registers[6] = UINT64_C(0x0000800000000000);
        if (row == 1) state.registers[7] = UINT64_C(0x0000800000000000);
        if (row == 2) state.registers[1] = 0;
        if (row == 3) state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_DIRECTION);
        if (row == 4) write64(&fixture.base.machine, leaf_address(DESTINATION_VA), DESTINATION_PA | PTE_PRESENT);
        if (row == 5 || row == 6) {
            assert(skr_machine_map_mmio(&fixture.base.machine, ALIAS_PA, PAGE,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE, &mmio_calls,
                observe_copy_mmio_read, observe_stos_mmio_write) == SKR_MACHINE_OK);
            write64(&fixture.base.machine, leaf_address(row == 5 ? SOURCE_VA : DESTINATION_VA), ALIAS_PA | STACK_LEAF);
        }
        if (row == 7) {
            write64(&fixture.base.machine, leaf_address(SOURCE_VA), 0);
            write64(&fixture.base.machine, leaf_address(DESTINATION_VA), 0);
        }
        if (row == 9) {
            /* One element fits the RAM mapping; the next split element must
             * preserve both destination data and its restart registers. */
            assert(skr_machine_map_ram(&fixture.base.machine, ALIAS_PA, fixture.source, 12,
                SKR_MACHINE_READ) == SKR_MACHINE_OK);
            write64(&fixture.base.machine, leaf_address(SOURCE_VA), ALIAS_PA | STACK_LEAF);
        }
        const uint64_t rip = state.rip, source = state.registers[6], destination = state.registers[7];
        const uint64_t count = state.registers[1];
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture.base, &state, row == 8 ? 0 : 1, execution_mode, &result);
        if (row == 2) {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && state.rip == rip + 3);
        } else {
            const SkrX64RunStatus expected = row == 3 ? SKR_X64_RUN_EXECUTION_FAILED :
                row == 4 || row == 7 ? SKR_X64_RUN_INTERRUPT_FAULT :
                row == 8 ? SKR_X64_RUN_INVALID_ARGUMENT : SKR_X64_RUN_MEMORY_FAULT;
            assert(status == expected && !result.instructions && state.rip == rip);
        }
        const unsigned copied = row == 9 ? 8 : 0;
        assert(state.registers[1] == count - (row == 9));
        assert(state.registers[6] == source + copied && state.registers[7] == destination + copied);
        assert(!mmio_calls);
        if (row == 7) assert(result.mmu.linear_address == SOURCE_VA && !(result.mmu.page_fault_error & SKR_X64_MMU_PF_WRITE));
        if (copied) assert(!memcmp(fixture.source, fixture.destination, copied));
        for (size_t byte = copied; byte < COPY_BYTES; ++byte) assert(fixture.destination[byte] == 0xa5);
        record_run(&fixture, &state, &result, status);
    }

    CopyFixture fixture;
    init_copy(&fixture);
    uint8_t code[2 * PAGE] = {0};
    code[PAGE - 1] = 0xf3; code[PAGE] = 0xa4;
    assert(skr_machine_map_ram(&fixture.base.machine, ALIAS_PA, code, sizeof code,
        SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(&fixture.base.machine, leaf_address(CODE_VA), ALIAS_PA | PTE_PRESENT);
    write64(&fixture.base.machine, leaf_address(STACK_VA0), (ALIAS_PA + PAGE) | PTE_PRESENT);
    preset_ad(&fixture);
    SkrX64SystemState state = movs_state(1, 0, SOURCE_VA, DESTINATION_VA, 17);
    state.rip = CODE_VA + PAGE - 1;
    SkrX64RunResult result;
    SkrX64RunStatus status = run_at(&fixture.base, state.rip, &state, 1, execution_mode, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(state.rip == CODE_VA + PAGE + 1 && !memcmp(fixture.source, fixture.destination, 17));
    record_run(&fixture, &state, &result, status);
}

static void code_and_table_aliases(void) {
    /* Mutate each paging level, all three leaf dependencies, and code NX.
     * Preset A/D bits ensure the dependency checks, not first-write fallback,
     * protect these cases. Source and destination use distinct guest pages. */
    for (unsigned row = 0; row < 8; ++row) {
        CopyFixture fixture;
        init_copy(&fixture);
        const uint64_t affected = row == 4 ? SOURCE_VA : row == 5 ? DESTINATION_VA : CODE_VA;
        const unsigned level = row < 3 ? row : 3;
        const size_t offset = row == 7 ? 0 : index_offset(affected, 39 - level * 9) + (row == 6 ? 7 : 0);
        if (row == 7) {
            assert(skr_machine_map_ram(&fixture.base.machine, ALIAS_PA, fixture.base.code, sizeof fixture.base.code,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            write64(&fixture.base.machine, leaf_address(DESTINATION_VA), ALIAS_PA | STACK_LEAF);
        } else {
            write64(&fixture.base.machine, leaf_address(DESTINATION_VA), (TABLE_PA + level * PAGE) | STACK_LEAF);
        }
        preset_ad(&fixture);
        fixture.base.code[0] = 0xf3; fixture.base.code[1] = 0xa4;
        fixture.source[0] = row == 6 ? 0x80 : row == 7 ? 0x90 : 0;
        SkrX64SystemState state = movs_state(1, 0, SOURCE_VA, DESTINATION_VA + offset, 2);
        state.rip = CODE_VA;
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
        assert(state.registers[1] == 1 && state.registers[6] == SOURCE_VA + 1);
        assert(state.registers[7] == DESTINATION_VA + offset + 1);
        if (row == 7) {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && state.rip == CODE_VA + 1);
            assert(fixture.base.code[0] == 0x90 && fixture.base.code[1] == 0xa4);
        } else {
            assert(status == SKR_X64_RUN_INTERRUPT_FAULT && !result.instructions && state.rip == CODE_VA);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
        }
        record_run(&fixture, &state, &result, status);
    }
}

static void ad_alias_reads(void) {
  for (unsigned row = 0; row < 2; ++row) {
    CopyFixture fixture;
    init_copy(&fixture);
    write64(&fixture.base.machine, leaf_address(SOURCE_VA), (TABLE_PA + 3 * PAGE) | STACK_LEAF);
    preset_ad(&fixture);
    const uint64_t entry = leaf_address(row ? DESTINATION_VA : SOURCE_VA);
    write64(&fixture.base.machine, entry, read_le(&fixture.base.machine, entry, 8) &
        ~(row ? PTE_ACCESSED | PTE_DIRTY : PTE_ACCESSED));
    const size_t offset = index_offset(SOURCE_VA, 12);
    SkrX64SystemState state = movs_state(1, 0, SOURCE_VA + offset, DESTINATION_VA, 64);
    SkrX64RunResult result;
    SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && !state.registers[1]);
    assert(fixture.destination[0] == (uint8_t)(STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
    assert(!memcmp(fixture.destination, fixture.base.tables + 3 * PAGE + offset, 64));
    record_run(&fixture, &state, &result, status);
  }
}

typedef struct Polls { CopyFixture *fixture; unsigned calls, mutate; } Polls;
static void route_copy(void *context, SkrX64Lapic *lapic) {
    Polls *polls = context;
    (void)lapic;
    if (++polls->calls == 3 && polls->mutate) polls->fixture->source[2] = 0x7e;
}
static int peek_copy(void *context, uint8_t *vector) {
    Polls *polls = context;
    ++polls->calls; *vector = 48; return 0;
}
static int accept_copy(void *context, unsigned vector) { (void)context; (void)vector; return 0; }
#ifdef SKR_LINUX_DIRECT_PROGRESS
static void observe_copy(void *context, const SkrX64RunResult *result, size_t loops) {
    Polls *polls = context;
    ++polls->calls;
    assert(loops == polls->calls && result->machine.registers[1] == 8 - (loops - 1));
}
#endif
static void callback_boundaries(void) {
    for (unsigned row = 0; row < 5; ++row) {
        CopyFixture fixture;
        init_copy(&fixture);
        preset_ad(&fixture);
        SkrX64SystemState state = movs_state(1, 0, SOURCE_VA, DESTINATION_VA, 8);
        Polls polls = {&fixture, 0, row == 1};
        const SkrX64InterruptSource source = {&polls, peek_copy, accept_copy};
        SkrX64SystemConfig system = {.idt = {.cs = BOOT_CS, .ss = BOOT_SS}, .lapic = &fixture.base.lapic};
        if (row < 2) { system.route_interrupts = route_copy; system.route_context = &polls; }
        if (row == 2 || row == 3) system.interrupt_source = &source;
        if (row == 2) state.rflags |= SKR_X64_INTERRUPT_RFLAGS_IF;
#ifdef SKR_LINUX_DIRECT_PROGRESS
        if (row == 4) {
            system.progress_observer = observe_copy; system.progress_context = &polls;
            system.progress_loop_interval = 1;
        }
#endif
        SkrX64RunResult result;
        SkrX64RunStatus status = skr_x64_run_system(&fixture.base.machine, &paging, &system,
            CODE_VA, sizeof fixture.base.code, &state, 1, execution_mode, &result);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 && !state.registers[1]);
        assert(!memcmp(fixture.source, fixture.destination, 8));
        if (row < 3) assert(polls.calls == 8);
        if (row == 3) assert(polls.calls == 0);
#ifdef SKR_LINUX_DIRECT_PROGRESS
        if (row == 4) assert(polls.calls == 8);
#endif
        record_run(&fixture, &state, &result, status);
    }
}

/* RCX=0 must skip data address translation entirely, including noncanonical
 * addresses and absent leaf mappings, irrespective of DF or operand width.
 * Keep the historical differential receipt digest unchanged. */
static void zero_count_inaccessible_operands(void) {
    for (unsigned width = 1; width <= 8; width *= 2)
    for (unsigned backward = 0; backward < 2; ++backward)
    for (unsigned noncanonical = 0; noncanonical < 2; ++noncanonical) {
        CopyFixture fixture;
        init_copy(&fixture);
        write64(&fixture.base.machine, leaf_address(SOURCE_VA), 0);
        write64(&fixture.base.machine, leaf_address(DESTINATION_VA), 0);
        const uint64_t src = noncanonical ? UINT64_C(0x0000800000000000) : SOURCE_VA;
        const uint64_t dst = noncanonical ? UINT64_C(0x0000800000001000) : DESTINATION_VA;
        SkrX64SystemState state = movs_state(width, backward, src, dst, 0);
        const uint64_t rip = state.rip, flags = state.rflags, cr2 = state.cr2;
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture.base, &state, 1, execution_mode, &result);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
        assert(state.rip == rip + (width == 1 || width == 4 ? 2 : 3));
        assert(!state.registers[1] && state.registers[6] == src && state.registers[7] == dst);
        assert(state.rflags == flags && state.cr2 == cr2 && !result.exception_entries);
        assert(!read_le(&fixture.base.machine, leaf_address(SOURCE_VA), 8));
        assert(!read_le(&fixture.base.machine, leaf_address(DESTINATION_VA), 8));
        for (size_t i = 0; i < COPY_BYTES; ++i) assert(fixture.destination[i] == 0xa5);
    }
    printf("MOVS zero count inaccessible operands: mode=%u cases=16 PASS\n", execution_mode);
}

static void suite(SkrX64RunMode mode) {
    execution_mode = mode;
    digest = UINT64_C(14695981039346656037); controls = native_controls = 0;
    widths_directions_segments_and_yields();
    overlaps_and_physical_aliases();
    shared_quantum();
    fault_and_retry();
    refused_and_short_windows();
    code_and_table_aliases();
    ad_alias_reads();
    callback_boundaries();
    zero_count_inaccessible_operands();
    printf("MOVS page semantics: mode=%u checkpoints=%u native=%u digest=%016llx PASS\n",
        mode, controls, native_controls, (unsigned long long)digest);
}

int main(int argc, char **argv) {
    suite(SKR_X64_RUN_REFERENCE);
    char actual[17];
    snprintf(actual, sizeof actual, "%016llx", (unsigned long long)digest);
    assert(argc <= 2 && (argc == 1 || !strcmp(actual, argv[1])));
#if defined(__aarch64__)
    const uint64_t reference_digest = digest;
    suite(SKR_X64_RUN_NATIVE);
    assert(digest == reference_digest);
#endif
    return 0;
}
