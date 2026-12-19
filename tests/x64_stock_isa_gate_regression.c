/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the paged fixture for an actual CPL3 CPUID readback. */
#define main related_cpuid_regression_main
#include "x64_system_cpuid_regression.c"
#undef main
#include "skrillex/x64_cpuid.h"
#include "fixtures/p1_ubuntu_isa_gate.h"
#include <inttypes.h>

#define STOCK_BIAS UINT64_C(0x0000700000000000)
enum { STOCK_CODE = 0x19000, STOCK_CODE_BYTES = 0xa400,
       STOCK_DATA = 0x37000, STOCK_DATA_BYTES = 4096,
       STOCK_CLASSIFIER = 0x190b5, STOCK_CLASSIFIED = 0x190ca,
       STOCK_LEVEL = 0x37c68, STOCK_GATE = 0x2268a,
       STOCK_ACCEPT = 0x2269d, STOCK_REJECT = 0x23334 };
#define BASELINE_MASK UINT32_C(0x07808101)

static uint32_t guest_cpuid_edx(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state(3, 0);
    state.registers[0] = 1;
    state.registers[1] = 0;
    SkrX64RunResult result;
    assert(run(&fixture, &full_paging, &state, 1, mode, &result)
           == SKR_X64_RUN_BUDGET_EXHAUSTED);
    const SkrX64CpuidResult expected = skr_x64_cpuid(&full_paging, 1, 0);
    assert(state.registers[0] == expected.eax && state.registers[3] == expected.ebx &&
           state.registers[1] == expected.ecx && state.registers[2] == expected.edx);
    assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);
    return (uint32_t)state.registers[2];
}

static uint32_t stock_level(uint32_t raw_edx, uint32_t usable_edx,
                            SkrX64RunMode mode) {
    SkrMachine machine = {0};
    uint8_t code[STOCK_CODE_BYTES] = {0}, data[STOCK_DATA_BYTES], expected[STOCK_DATA_BYTES];
    memset(data, 0xa5, sizeof data);
    memcpy(code + STOCK_CLASSIFIER - STOCK_CODE, ubuntu_isa_classifier,
           sizeof ubuntu_isa_classifier);
    assert(skr_machine_map_ram(&machine, STOCK_BIAS + STOCK_CODE, code, sizeof code,
           SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, STOCK_BIAS + STOCK_DATA, data, sizeof data,
           SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    memcpy(expected, data, sizeof data);
    /* At this original inlined get_isa_level boundary EAX is usable leaf1 EDX,
     * R15D is raw leaf1 EDX and R9D is usable leaf1 ECX. Higher levels are absent.
     * FPU is read from the raw mask; every other baseline bit uses active state. */
    uint64_t regs[16] = {[0] = usable_edx, [15] = raw_edx};
    const size_t budget = (usable_edx & 0x8100u) != 0x8100u ? 6 :
                          !(raw_edx & 1u) ? 9 : 14;
    SkrX64RunResult result;
    assert(skr_x64_run_machine(&machine, STOCK_BIAS + STOCK_CODE, sizeof code,
           STOCK_BIAS + STOCK_CLASSIFIER, regs, budget, mode, &result)
           == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == budget && result.guest_pc == STOCK_BIAS + STOCK_CLASSIFIED);
    assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);
    uint64_t actual;
    assert(skr_machine_read_le(&machine, STOCK_BIAS + STOCK_LEVEL, 4, &actual) == SKR_MACHINE_OK);
    const uint32_t expected_level = (raw_edx & 1u) &&
        (usable_edx & (BASELINE_MASK & ~1u)) == (BASELINE_MASK & ~1u);
    assert(actual == expected_level);
    for (unsigned byte = 0; byte < 4; ++byte)
        expected[STOCK_LEVEL - STOCK_DATA + byte] = (uint8_t)(expected_level >> (byte * 8));
    assert(!memcmp(data, expected, sizeof data));
    return (uint32_t)actual;
}

static void stock_gate(uint32_t level, uint32_t needed, SkrX64RunMode mode) {
    SkrMachine machine = {0};
    uint8_t code[STOCK_CODE_BYTES] = {0}, link_map[1024] = {0}, before[1024];
    memcpy(code + STOCK_GATE - STOCK_CODE, ubuntu_isa_rejection, sizeof ubuntu_isa_rejection);
    for (unsigned byte = 0; byte < 4; ++byte)
        link_map[0x360 + byte] = (uint8_t)(needed >> (byte * 8));
    memcpy(before, link_map, sizeof before);
    assert(skr_machine_map_ram(&machine, STOCK_BIAS + STOCK_CODE, code, sizeof code,
           SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, STOCK_BIAS + STOCK_DATA, link_map, sizeof link_map,
           SKR_MACHINE_READ) == SKR_MACHINE_OK);
    const uint64_t regs[16] = {[2] = STOCK_BIAS + STOCK_DATA, [7] = level};
    SkrX64RunResult result;
    assert(skr_x64_run_machine(&machine, STOCK_BIAS + STOCK_CODE, sizeof code,
           STOCK_BIAS + STOCK_GATE, regs, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    const int rejected = (needed & ~level) != 0;
    assert(result.instructions == 4 && result.guest_pc == STOCK_BIAS +
           (rejected ? STOCK_REJECT : STOCK_ACCEPT));
    assert(!memcmp(link_map, before, sizeof before));
    assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);
}

static void check(SkrX64RunMode mode) {
    const uint32_t observed = guest_cpuid_edx(mode);
    const uint32_t level = stock_level(observed, observed, mode);
    stock_gate(level, 1, mode); /* Exact GNU_PROPERTY_X86_ISA_1_NEEDED from original libc. */
    printf("{\"witness\":\"Ubuntu 2.39-0ubuntu8.8 original loader ISA gate\","
           "\"mode\":%u,\"cpuid_1_edx\":\"%08" PRIx32 "\",\"isa_1\":%u,"
           "\"libc_needed\":1,\"rejected\":%s}\n", (unsigned)mode, observed, level,
           level & 1u ? "false" : "true");
    /* Counterfactual masks exist only in this isolated instruction fixture.
     * They do not change production CPUID or claim these ISAs are implemented. */
    static const unsigned bits[] = {0, 8, 15, 23, 24, 25, 26};
    for (unsigned mask = 0; mask < 128; ++mask) {
        uint32_t edx = 0;
        for (unsigned i = 0; i < 7; ++i)
            if (mask & (1u << i)) edx |= UINT32_C(1) << bits[i];
        const uint32_t synthetic = stock_level(edx, edx, mode);
        stock_gate(synthetic, 0, mode);
        stock_gate(synthetic, 1, mode);
        stock_gate(synthetic, 3, mode);
    }
    /* FPU follows raw CPUID while the remaining bits follow usable features. */
    assert(stock_level(BASELINE_MASK, BASELINE_MASK & ~1u, mode) == 1);
    assert(stock_level(BASELINE_MASK & ~1u, BASELINE_MASK, mode) == 0);
    assert(stock_level(BASELINE_MASK, BASELINE_MASK & ~(UINT32_C(1) << 26), mode) == 0);
    printf("Original stock ISA classifier: 128 feature combinations, 384 property branches, "
           "raw/usable controls and actual CPL3 CPUID readback: PASS (mode=%u)\n", (unsigned)mode);
}

int main(void) {
    check(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        check(SKR_X64_RUN_NATIVE);
    return 0;
}
