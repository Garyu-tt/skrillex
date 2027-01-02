/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PARITY_RAM_BYTES = 0x200000,
    PARITY_PML4 = 0x1000,
    PARITY_PDPT = 0x2000,
    PARITY_PD = 0x3000,
    PARITY_CODE = 0x10000
};

typedef struct ParityFixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    SkrX64SystemConfig system;
    SkrX64MmuConfig paging;
    SkrX64SystemState state;
    uint8_t ram[PARITY_RAM_BYTES];
} ParityFixture;

typedef struct ProgressTranscript {
    size_t count;
    size_t last_instructions;
    size_t last_loops;
} ProgressTranscript;

static ParityFixture parity_plain;
static ParityFixture parity_observed;

static void put64(uint8_t *bytes, size_t offset, uint64_t value) {
    for (unsigned byte = 0; byte < 8; ++byte)
        bytes[offset + byte] = (uint8_t)(value >> (8u * byte));
}

static void parity_observer(void *opaque, const SkrX64RunResult *result,
                            size_t loop_iterations) {
    ProgressTranscript *transcript = opaque;
    assert(result->instructions >= transcript->last_instructions);
    assert(loop_iterations > transcript->last_loops);
    transcript->last_instructions = result->instructions;
    transcript->last_loops = loop_iterations;
    ++transcript->count;
}

static void init_parity_fixture(ParityFixture *fixture,
                                ProgressTranscript *transcript) {
    memset(fixture, 0, sizeof *fixture);
    put64(fixture->ram, PARITY_PML4, PARITY_PDPT | UINT64_C(3));
    put64(fixture->ram, PARITY_PDPT, PARITY_PD | UINT64_C(3));
    put64(fixture->ram, PARITY_PD, UINT64_C(0x83));
    memset(fixture->ram + PARITY_CODE, 0x90, 32);
    fixture->ram[PARITY_CODE + 32] = 0xf4;
    assert(skr_machine_map_ram(
        &fixture->machine, 0, fixture->ram, sizeof fixture->ram,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) ==
        SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(
        &fixture->lapic, &fixture->machine, SKR_X64_LAPIC_BASE) ==
        SKR_MACHINE_OK);
    fixture->paging = (SkrX64MmuConfig) {
        .cr3 = PARITY_PML4,
        .physical_address_bits = 32,
        .write_protect = 1
    };
    fixture->system = (SkrX64SystemConfig) {
        .idt = {.cs = 8, .ss = 16},
        .lapic = &fixture->lapic,
        .progress_observer = transcript ? parity_observer : NULL,
        .progress_context = transcript,
        .progress_instruction_interval = 8,
        .progress_loop_interval = 1
    };
    fixture->state = (SkrX64SystemState) {
        .rip = PARITY_CODE,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
}

static void runner_observer_parity(void) {
    ProgressTranscript transcript = {0};
    init_parity_fixture(&parity_plain, NULL);
    init_parity_fixture(&parity_observed, &transcript);
    SkrX64RunResult plain_result = {0};
    SkrX64RunResult observed_result = {0};
    const SkrX64RunStatus plain_status = skr_x64_run_system(
        &parity_plain.machine, &parity_plain.paging, &parity_plain.system,
        PARITY_CODE, 0x1000, &parity_plain.state, 64,
        SKR_X64_RUN_REFERENCE, &plain_result);
    const SkrX64RunStatus observed_status = skr_x64_run_system(
        &parity_observed.machine, &parity_observed.paging,
        &parity_observed.system, PARITY_CODE, 0x1000,
        &parity_observed.state, 64, SKR_X64_RUN_REFERENCE, &observed_result);
    assert(plain_status == observed_status);
    assert(plain_status == SKR_X64_RUN_HALTED);
    assert(transcript.count > 0);
    assert(!memcmp(&plain_result, &observed_result, sizeof plain_result));
    assert(!memcmp(&parity_plain.state, &parity_observed.state,
                   sizeof parity_plain.state));
    assert(!memcmp(parity_plain.ram, parity_observed.ram,
                   sizeof parity_plain.ram));
}

static SkrLinuxDirectProgress sample_progress(void) {
    return (SkrLinuxDirectProgress) {
        .phase = SKR_LINUX_DIRECT_PROGRESS_RUNNER_RETURN,
        .runner_status = SKR_X64_RUN_BUDGET_EXHAUSTED,
        .retired = 8192,
        .runner_calls = 3,
        .heartbeat = 9,
        .rip = UINT64_C(0xffff800001020304)
    };
}

int main(void) {
    runner_observer_parity();
    uint32_t first[SKR_LINUX_DIRECT_PROGRESS_WORDS];
    uint32_t second[SKR_LINUX_DIRECT_PROGRESS_WORDS];
    SkrLinuxDirectProgress progress = sample_progress();
    skr_linux_direct_progress_encode(first, 7, &progress);
    assert(skr_linux_direct_progress_valid(first));
    assert(first[0] == SKR_LINUX_DIRECT_PROGRESS_MAGIC);
    assert(first[1] == 7);
    assert((first[2] & 0xff) == SKR_LINUX_DIRECT_PROGRESS_RUNNER_RETURN);
    assert((first[2] >> 8) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(first[3] == 8192);
    assert(first[4] == (UINT32_C(3) << 16 | 9));
    assert(first[5] == UINT32_C(0x01020304));
    assert(first[6] == UINT32_C(0xffff8000));

    progress.runner_calls = UINT16_MAX;
    skr_linux_direct_progress_encode(first, 8, &progress);
    assert(skr_linux_direct_progress_valid(first));
    assert(first[4] >> 16 == UINT16_MAX);
    progress.runner_calls = UINT16_MAX + UINT32_C(1);
    skr_linux_direct_progress_encode(first, 9, &progress);
    assert(skr_linux_direct_progress_valid(first));
    assert(first[4] >> 16 == UINT16_MAX);
    progress.runner_calls = SKR_LINUX_DIRECT_INSTRUCTION_BUDGET;
    skr_linux_direct_progress_encode(first, 10, &progress);
    assert(skr_linux_direct_progress_valid(first));
    assert(first[4] >> 16 == UINT16_MAX);
    progress.runner_calls = 3;
    skr_linux_direct_progress_encode(first, 7, &progress);
    assert(skr_linux_direct_progress_valid(first));

    for (unsigned word = 0; word < SKR_LINUX_DIRECT_PROGRESS_WORDS; ++word) {
        memcpy(second, first, sizeof second);
        second[word] ^= 1;
        assert(!skr_linux_direct_progress_valid(second));
    }

    ++progress.heartbeat;
    progress.retired += 8192;
    skr_linux_direct_progress_encode(second, 8, &progress);
    assert(skr_linux_direct_progress_valid(second));
    assert(skr_linux_direct_progress_newer(first, second));
    assert(!skr_linux_direct_progress_newer(second, first));
    assert(!skr_linux_direct_progress_newer(first, first));

    skr_linux_direct_progress_encode(first, UINT32_MAX, &progress);
    skr_linux_direct_progress_encode(second, 1, &progress);
    assert(skr_linux_direct_progress_newer(first, second));

    skr_linux_direct_progress_encode(first, 0, &progress);
    for (unsigned word = 0; word < SKR_LINUX_DIRECT_PROGRESS_WORDS; ++word)
        assert(first[word] == 0);

    SkrX64ProgressSchedule retired_schedule = {0};
    assert(!skr_x64_progress_due(&retired_schedule, 8191, 1, 8192, 1024));
    assert(skr_x64_progress_due(&retired_schedule, 8192, 2, 8192, 1024));
    assert(!skr_x64_progress_due(&retired_schedule, 16383, 3, 8192, 1024));
    assert(skr_x64_progress_due(&retired_schedule, 16384, 4, 8192, 1024));

    SkrX64ProgressSchedule loop_schedule = {0};
    assert(!skr_x64_progress_due(&loop_schedule, 0, 1023, 8192, 1024));
    assert(skr_x64_progress_due(&loop_schedule, 0, 1024, 8192, 1024));
    assert(!skr_x64_progress_due(&loop_schedule, 0, 2047, 8192, 1024));
    assert(skr_x64_progress_due(&loop_schedule, 0, 2048, 8192, 1024));

    assert(skr_linux_direct_progress_return_due(
        534000, 1, SKR_X64_RUN_BUDGET_EXHAUSTED));
    assert(!skr_linux_direct_progress_return_due(
        1, 255, SKR_X64_RUN_BUDGET_EXHAUSTED));
    assert(skr_linux_direct_progress_return_due(
        1, 256, SKR_X64_RUN_BUDGET_EXHAUSTED));
    assert(skr_linux_direct_progress_return_due(
        1, 257, SKR_X64_RUN_INVALID_PC));

    /* The v2 ABI must continue to reject the v3-only phase range. */
    progress.phase = SKR_LINUX_DIRECT_PROGRESS_ICACHE_FAILED + 1;
    skr_linux_direct_progress_encode(first, 11, &progress);
    for (unsigned word = 0; word < SKR_LINUX_DIRECT_PROGRESS_WORDS; ++word)
        assert(first[word] == 0);

    SkrX64ProgressSchedule regressing_instructions = {
        .last_instructions = 100, .last_loop_iterations = 20
    };
    assert(!skr_x64_progress_due(
        &regressing_instructions, 99, 21, 1, 1));
    assert(regressing_instructions.last_instructions == 100);
    assert(regressing_instructions.last_loop_iterations == 20);

    SkrX64ProgressSchedule regressing_loops = {
        .last_instructions = 100, .last_loop_iterations = 20
    };
    assert(!skr_x64_progress_due(
        &regressing_loops, 101, 19, 1, 1));
    assert(regressing_loops.last_instructions == 100);
    assert(regressing_loops.last_loop_iterations == 20);

    SkrX64ProgressSchedule maximum_counters = {
        .last_instructions = (size_t)-2,
        .last_loop_iterations = (size_t)-2
    };
    assert(skr_x64_progress_due(
        &maximum_counters, (size_t)-1, (size_t)-1, 1, 1));
    assert(maximum_counters.last_instructions == (size_t)-1);
    assert(maximum_counters.last_loop_iterations == (size_t)-1);
    assert(!skr_x64_progress_due(
        &maximum_counters, 0, 0, 1, 1));
    assert(maximum_counters.last_instructions == (size_t)-1);
    assert(maximum_counters.last_loop_iterations == (size_t)-1);

    puts("Linux direct progress journal and dual runner cadence: PASS");
    return 0;
}
