/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One physical instruction, with the original user RIP and no target fetch. */
#define main stack_test_main
#include "../../../tests/x64_system_stack_regression.c"
#undef main

int main(void) {
    const uint64_t pc = UINT64_C(0x7017dc2bf65b);
    const uint64_t pa = UINT64_C(0x880000000);
    const uint8_t bytes[] = {0x66,0x66,0x48,0xe8,0xad,0x10,0x5a,0xfc};
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t page[PAGE] = {0};
    memcpy(page + (pc & (PAGE - 1)), bytes, sizeof bytes);
    assert(skr_machine_map_ram(&fixture.machine, pa, page, PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    map_page_table_path(&fixture.machine, pc);
    write64(&fixture.machine, leaf_address(pc), pa | PTE_PRESENT | PTE_USER);
    SkrX64SystemState state = initial_state(pc, STACK_VA0 + 0x400, 3);
    SkrX64RunResult result;
    SkrX64RunStatus status = run_at(&fixture, pc, &state, 1, SKR_X64_RUN_REFERENCE, &result);
    printf("unsupported=%d retired=%" PRIu64 " rip=%016" PRIx64 " stack_bytes=%u top=%016" PRIx64 "\n",
           status == SKR_X64_RUN_UNSUPPORTED_GUEST, (uint64_t)result.instructions, state.rip,
           (unsigned)result.memory_width, read_le(&fixture.machine, STACK_PA0 + 0x3f8, 8));
    return !(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1 &&
             state.rip == UINT64_C(0x7017d8860710) && state.registers[4] == STACK_VA0 + 0x3f8 &&
             read_le(&fixture.machine, STACK_PA0 + 0x3f8, 8) == pc + sizeof bytes);
}
