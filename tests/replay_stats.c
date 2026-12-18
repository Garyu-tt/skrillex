/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_system.h"
#ifdef SKR_X64_NATIVE_FIXED_CACHE
#include "../source/x64_native_fixed_cache.h"
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ENTRY = 0x10000, RAM_BYTES = 0x200000, ITERATIONS = 6000, MAX_SLICES = 8 };
typedef struct Fixture {
    uint8_t *ram;
    SkrMachine machine;
    ReplayDevices devices;
} Fixture;
typedef struct RawObservation {
    uint64_t retired, calls, rip, native_blocks, cache_hits;
    SkrX64RunStatus status;
} RawObservation;
typedef struct Capture {
    ReplayStatistics reports[MAX_SLICES + 1];
    RawObservation progress[MAX_SLICES];
    size_t count, progress_count;
} Capture;

static int output(void *context, uint8_t byte) {
    (void)context; (void)byte; assert(!"pure loop must not write a port"); return 0;
}
static void put64(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8 * i));
}
static void init(Fixture *fixture, int unsupported) {
    *fixture = (Fixture){0};
    fixture->ram = calloc(1, RAM_BYTES); assert(fixture->ram);
    assert(skr_machine_map_ram(&fixture->machine, 0, fixture->ram, RAM_BYTES,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    put64(fixture->ram + 0x1000, 0x2003); put64(fixture->ram + 0x2000, 0x3003);
    put64(fixture->ram + 0x3000, 0x83);
    put64(fixture->ram + 0x7010, UINT64_C(0x00af9b000000ffff));
    put64(fixture->ram + 0x7018, UINT64_C(0x00cf93000000ffff));
    /* MOV ECX,6000; INC EAX; DEC ECX; JNZ loop; HLT (or UD2). */
    const uint8_t code[] = {0xb9,0x70,0x17,0,0,0xff,0xc0,0xff,0xc9,0x75,0xfa,0xf4,0};
    memcpy(fixture->ram + ENTRY, code, sizeof code);
    if (unsupported) {
        fixture->ram[ENTRY + 11] = 0x0f;
        fixture->ram[ENTRY + 12] = 0x0b;
    }
    assert(replay_devices_init(&fixture->devices, output, NULL));
}
static SkrX64RunMode mode(void) {
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    return SKR_X64_RUN_NATIVE;
#else
    return SKR_X64_RUN_REFERENCE;
#endif
}
static SkrX64SystemState initial_state(void) {
    return (SkrX64SystemState){.registers = {[4] = 0x8f000, [6] = 0x90000},
        .rip = ENTRY, .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
}
/* An independent sequence of real core calls supplies the expected raw sums.
 * It does not use the adapter's accumulator or mock any execution result. */
static size_t direct_results(int unsupported, RawObservation *observations,
                             SkrX64SystemState *final_state) {
    Fixture fixture; init(&fixture, unsupported);
    const SkrX64MmuConfig paging = replay_paging(0);
    const SkrX64InterruptSource interrupt_source =
        skr_x64_pic8259_source(&fixture.devices.pic);
    const SkrX64SystemConfig system = {.idt = {.cs = 16, .ss = 24,
        .gdtr_base = 0x7000, .gdtr_limit = 31, .gdtr_loaded = 1},
        .interrupt_source = &interrupt_source};
    SkrX64SystemState state = initial_state();
    uint64_t total = 0, blocks = 0, hits = 0;
    size_t count = 0;
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
#endif
    for (; count < MAX_SLICES;) {
        SkrX64RunResult result = {0};
#ifdef SKR_X64_NATIVE_FIXED_CACHE
        SkrX64RunStatus status = skr_x64_fixed_session_run(&session,
            &fixture.machine, &paging, &system, 0, (size_t)(UINT64_C(1) << 47),
            &state, SKR_LINUX_REPLAY_SLICE, &result);
#else
        SkrX64RunStatus status = skr_x64_run_system(&fixture.machine, &paging,
            &system, 0, (size_t)(UINT64_C(1) << 47), &state,
            SKR_LINUX_REPLAY_SLICE, mode(), &result);
#endif
        total += result.instructions; blocks += result.native_blocks;
        hits += result.cache_hits;
        observations[count] = (RawObservation){total, count + 1, state.rip,
                                              blocks, hits, status};
        ++count;
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED) break;
    }
#ifdef SKR_X64_NATIVE_FIXED_CACHE
    assert(skr_x64_fixed_session_end(&session));
#endif
    if (count != 3 || total != (uint64_t)ITERATIONS * 3 + (unsupported ? 1 : 2))
        fprintf(stderr, "direct fixture unsupported=%d calls=%zu retired=%llu status=%u rip=%llx eax=%llu ecx=%llu\n",
            unsupported, count, (unsigned long long)total,
            (unsigned)observations[count - 1].status, (unsigned long long)state.rip,
            (unsigned long long)state.registers[0], (unsigned long long)state.registers[1]);
    assert(count == 3 && total == (uint64_t)ITERATIONS * 3 + (unsupported ? 1 : 2));
    assert(observations[count - 1].status ==
           (unsupported ? SKR_X64_RUN_UNSUPPORTED_GUEST : SKR_X64_RUN_HALTED));
    assert(hits && state.registers[0] == ITERATIONS && !state.registers[1]);
    if (mode() == SKR_X64_RUN_NATIVE) assert(blocks);
    else assert(!blocks);
    *final_state = state;
    free(fixture.ram);
    return count;
}
static void capture_stats(void *context, const ReplayStatistics *stats) {
    Capture *capture = context; assert(capture->count < MAX_SLICES + 1);
    capture->reports[capture->count++] = *stats;
}
static void capture_progress(void *context, uint64_t retired, uint64_t calls,
                             uint64_t rip) {
    Capture *capture = context; assert(capture->progress_count < MAX_SLICES);
    capture->progress[capture->progress_count++] = (RawObservation){
        .retired = retired, .calls = calls, .rip = rip};
}
static void compare(const ReplayStatistics *actual, const RawObservation *expected,
                    unsigned final) {
    assert(actual->retired == expected->retired && actual->calls == expected->calls &&
        actual->results == expected->calls && actual->rip == expected->rip &&
        actual->native_blocks == expected->native_blocks &&
        actual->cache_hits == expected->cache_hits && actual->status == expected->status &&
        actual->final == final && !actual->overflow && !actual->accounting_fault);
}
static void execution_case(int unsupported, unsigned interval, int enabled) {
    RawObservation expected[MAX_SLICES] = {0}; SkrX64SystemState state;
    size_t count = direct_results(unsupported, expected, &state);
    Fixture fixture; init(&fixture, unsupported); Capture capture = {0};
    ReplayConfig config = {.entry = ENTRY, .budget = 30000, .max_calls = MAX_SLICES,
        .interval = interval, .mode = mode(), .progress = capture_progress,
        .context = &capture, .statistics = enabled ? capture_stats : NULL,
        .statistics_context = &capture};
    ReplayExecution actual;
    assert(replay_execute(&fixture.machine, &fixture.devices, &config, &actual));
    assert(actual.calls == count && actual.retired == expected[count - 1].retired &&
        actual.status == expected[count - 1].status && !actual.accounting_fault);
    assert(!memcmp(actual.state.registers, state.registers, sizeof state.registers) &&
        actual.state.rip == state.rip && actual.state.rflags == state.rflags &&
        actual.state.defined_flags == state.defined_flags && actual.state.halted == state.halted);
    assert(capture.progress_count == (interval ? count : 0));
    for (size_t i = 0; i < capture.progress_count; ++i) {
        assert(capture.progress[i].retired == expected[i].retired &&
               capture.progress[i].calls == expected[i].calls &&
               capture.progress[i].rip == expected[i].rip);
    }
    if (enabled) {
        assert(capture.count == (interval ? count + 1 : 1));
        if (interval) for (size_t i = 0; i < count; ++i)
            compare(&capture.reports[i], &expected[i], 0);
        compare(&capture.reports[capture.count - 1], &expected[count - 1], 1);
        compare(&actual.statistics, &expected[count - 1], 1);
    } else {
        assert(!capture.count && !actual.statistics.results &&
               !actual.statistics.native_blocks && !actual.statistics.cache_hits);
    }
    free(fixture.ram);
}
static void numeric_edges(void) {
    ReplayStatistics stats = {.results = UINT64_MAX, .native_blocks = UINT64_MAX - 2,
                              .cache_hits = UINT64_MAX - 4};
    SkrX64RunResult result = {.native_blocks = 3, .cache_hits = 4};
    replay_stats_accumulate(&stats, &result);
    assert(stats.results == UINT64_MAX && stats.native_blocks == UINT64_MAX &&
           stats.cache_hits == UINT64_MAX && stats.overflow);
    result = (SkrX64RunResult){0}; replay_stats_accumulate(&stats, &result);
    assert(stats.results == UINT64_MAX && stats.native_blocks == UINT64_MAX &&
           stats.cache_hits == UINT64_MAX && stats.overflow);
    uint64_t ns = 123;
    assert(replay_stats_elapsed(10, 900000000, 11, 0, &ns) && ns == 100000000);
    assert(replay_stats_elapsed(10, 0, 10, 0, &ns) && ns == 0);
    assert(replay_stats_elapsed(0, 0, UINT64_MAX / 1000000000,
        UINT64_MAX % 1000000000, &ns) && ns == UINT64_MAX);
    ns = 123;
    assert(!replay_stats_elapsed(10, 1, 10, 0, &ns) && ns == 123);
    assert(!replay_stats_elapsed(11, 0, 10, 0, &ns) && ns == 123);
    assert(!replay_stats_elapsed(0, 1000000000, 1, 0, &ns) && ns == 123);
    assert(!replay_stats_elapsed(0, 0, 1, 1000000000, &ns) && ns == 123);
    assert(!replay_stats_elapsed(0, 0, UINT64_MAX, 0, &ns) && ns == 123);
}
int main(void) {
    numeric_edges();
    execution_case(0, 1, 1); execution_case(1, 1, 1);
    execution_case(0, 0, 1); execution_case(0, 1, 0);
    printf("Replay statistics: real %s multi-slice raw sums, progress/final coherence, error/default and numeric bounds PASS\n",
           mode() == SKR_X64_RUN_NATIVE ? "native fixed-cache" : "reference");
    return 0;
}
