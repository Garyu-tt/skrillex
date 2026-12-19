/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_cpuid_regression_main
#include "x64_system_cpuid_regression.c"
#undef main

/* The broad CPUID fixture has unrelated legacy INT3-sentinel expectations
 * under TRACK_OS_XMM. Reuse its actual TSC/provider controls without changing
 * those old cases or treating them as a clock qualification. */
static void clock_mode(SkrX64RunMode mode) {
    Fixture fixture; init_fixture(&fixture);
    const uint64_t seeds[] = {0, UINT64_C(0x12345678fffffffe), UINT64_MAX - 1};
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) for (unsigned i = 0; i < 3; ++i) {
        SkrX64SystemState split = initial_state(cpl, TSC_SEQUENCE);
        split.tsc = seeds[i]; const SkrX64SystemState before = split;
        SkrX64RunResult result;
        assert(run(&fixture, &full_paging, &split, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && split.tsc == seeds[i] + 1);
        assert(split.registers[0] == (uint32_t)seeds[i] && split.registers[2] == seeds[i] >> 32);
        assert(run(&fixture, &full_paging, &split, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 2 && split.tsc == seeds[i] + 3);
        SkrX64SystemState together = before;
        assert(run(&fixture, &full_paging, &together, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 3 && together.tsc == split.tsc);
        assert(!memcmp(together.registers, split.registers, sizeof split.registers));
        verify_control_state(&before, &split); verify_control_state(&before, &together);
    }
    init_fixture(&fixture); verify_external_tsc(&fixture, mode);
    printf("TSC clock %s: deterministic partition/wrap and precise provider controls PASS\n",
           mode == SKR_X64_RUN_NATIVE ? "native" : "reference");
}
int main(void) {
    clock_mode(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        clock_mode(SKR_X64_RUN_NATIVE);
    return 0;
}
