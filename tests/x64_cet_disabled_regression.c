/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the paged CPL0/CPL3 fixture, not its instruction implementation. */
#define main related_cpuid_regression_main
#include "x64_now_supported.h"
#include "x64_system_cpuid_regression.c"
#undef main
#include "../source/x64_lift_internal.h"
#include "skrillex/x64_cpuid.h"
#include <inttypes.h>

/* Unchanged Ubuntu ld-linux-x86-64.so.2 file/VA 0x26051..0x2605e.
 * ELF SHA256 cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81.
 * A candidate for the redacted F3 stop, not yet live mapping attribution. */
static const uint8_t stock_tail[] = {
    0x31,0xc0,                         /* xor eax,eax */
    0xf3,0x48,0x0f,0x1e,0xc8,         /* rdsspq rax */
    0x48,0x89,0x47,0x58,              /* mov [rdi+0x58],rax */
    0x31,0xc0,0xc3                    /* xor eax,eax; ret */
};

static int stock_witness(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t data[PAGE_SIZE], expected[PAGE_SIZE];
    memset(data, 0xa5, sizeof data);
    assert(skr_machine_map_ram(&fixture.machine, UNBACKED_PA, data, sizeof data,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(DATA_VA),
            UNBACKED_PA | PTE_PRESENT | PTE_WRITE | PTE_USER);
    memcpy(fixture.code + LOCKED_CPUID, stock_tail, sizeof stock_tail);
    SkrX64SystemState state = initial_state(3, LOCKED_CPUID);
    state.registers[4] = DATA_VA + 0x200;
    state.registers[7] = DATA_VA + 0x100;
    const uint64_t return_pc = CODE_VA + LOCKED_CPUID + sizeof stock_tail;
    write64(&fixture.machine, UNBACKED_PA + 0x200, return_pc);
    memcpy(expected, data, sizeof data);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    SkrX64RunStatus status = run(&fixture, &full_paging, &state, 5, mode, &result);
    assert(!result.mmio_accesses && !result.exception_entries && !result.interrupt_entries);
    uint64_t registers[16];
    memcpy(registers, before.registers, sizeof registers);
    registers[0] = 0;
    assert(state.rflags == ((before.rflags & ~UINT64_C(0x8d5)) | UINT64_C(0x44)));
    assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS &
                                   ~(UINT64_C(1) << USIR_FLAG_AUXILIARY)));
    if (status == SKR_X64_RUN_UNSUPPORTED_GUEST) {
        assert(result.instructions == 1 && state.rip == CODE_VA + LOCKED_CPUID + 2);
        assert(result.stop_opcode == 0xf3);
    } else {
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 5);
        assert(state.rip == return_pc);
        registers[4] += 8;
        memset(expected + 0x158, 0, 8);
    }
    assert(!memcmp(state.registers, registers, sizeof registers));
    assert(!memcmp(data, expected, sizeof data));
    assert(state.tsc == before.tsc + result.instructions);
    printf("{\"witness\":\"original Ubuntu ld.so 0x26051\",\"mode\":%u,"
           "\"status\":\"%s\",\"retired\":%zu,\"rip\":\"%016" PRIx64 "\","
           "\"opcode\":%u,\"saved_ssp\":\"%016" PRIx64 "\"}\n",
           (unsigned)mode, skr_x64_run_status_name(status), result.instructions,
           state.rip, result.stop_opcode, read64(&fixture.machine, UNBACKED_PA + 0x158));
    return status == SKR_X64_RUN_BUDGET_EXHAUSTED;
}

static void check_nop(Fixture *fixture, const uint8_t *code, size_t size,
                      unsigned cpl, unsigned flag_pattern, SkrX64RunMode mode) {
    memset(fixture->code + LOCKED_CPUID, 0xcc, 16);
    memcpy(fixture->code + LOCKED_CPUID, code, size);
    SkrX64SystemState state = initial_state(cpl, LOCKED_CPUID);
    if (flag_pattern) state.rflags ^= UINT64_C(0xcd5);
    state.tsc = UINT64_C(0x1234567887654321);
    /* No register, including an unbacked/noncanonical RSP, is a memory operand. */
    state.registers[4] = NONCANONICAL;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == before.rip + size);
    assert(result.guest_pc == state.rip && state.tsc == before.tsc + 1);
    assert(!result.memory_width && !result.mmio_accesses && !result.exception_entries &&
           !result.interrupt_entries);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    verify_control_state(&before, &state);
    assert(read64(&fixture->machine, leaf_address(DATA_VA)) == (UNBACKED_PA | PTE_PRESENT));
    assert(!read64(&fixture->machine, leaf_address(UNMAPPED_VA)));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks);
}

static void check_flat_and_truncated(UsirProgram *program, const uint8_t *code,
                                     size_t size) {
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(code, size, CODE_VA, program, &lift) == USIR_STATUS_OK);
    assert(lift.end == SKR_X64_LIFT_INPUT_END && lift.instruction_count == 1 &&
           lift.bytes_consumed == size && lift.fallthrough_pc == CODE_VA + size);
    UsirMachine machine = {.flags = UINT64_C(0x55), .defined_flags = UINT64_C(0x65)};
    for (unsigned i = 0; i < 32; ++i) machine.registers[i] = HIGH_REGISTER | i;
    const UsirMachine before = machine;
    assert(usir_execute(program, &machine, NULL) == USIR_STATUS_OK);
    assert(!memcmp(machine.registers, before.registers, sizeof machine.registers));
    assert(machine.flags == before.flags && machine.defined_flags == before.defined_flags);
    assert(machine.next_pc == CODE_VA + size);
    for (size_t cut = 1; cut < size; ++cut) {
        assert(skr_x64_lift_block(code, cut, CODE_VA, program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !lift.bytes_consumed);
        assert(!program->instruction_count && !program->value_count);
    }
}

static void check_boundaries(Fixture *fixture, UsirProgram *program, SkrX64RunMode mode) {
    static const struct { uint8_t code[8]; size_t size; } invalid[] = {
        {{0xf0,0xf3,0x48,0x0f,0x1e,0xc8},6}, /* LOCK */
        {{0xf2,0x48,0x0f,0x1e,0xc8},5},
        {{0x48,0x0f,0x1e,0xc8},4},           /* no mandatory F3 */
        {{0xf3,0x0f,0x1e,0x08},4},          /* memory /1 */
        {{0xf3,0x0f,0x1e,0x48,0x01},5},
        {{0xf3,0x0f,0x1e,0x88,0,0,0,0},8},
        {{0xf3,0x0f,0x1e,0xc0},4},          /* register /0 */
        {{0xf3,0x0f,0x1e,0xd0},4},          /* register /2 */
        {{0xf3,0x48,0x0f,0x1e,0xf8},5},    /* register /7 */
        {{0xf3,0x66,0x0f,0x1e,0xc8},5},    /* unimplemented prefix forms */
        {{0xf3,0x67,0x0f,0x1e,0xc8},5},
        {{0xf3,0x64,0x0f,0x1e,0xc8},5},
        {{0xf3,0x65,0x0f,0x1e,0xc8},5},
        {{0xf3,0x3e,0x0f,0x1e,0xc8},5},
        {{0xf3,0x40,0x48,0x0f,0x1e,0xc8},6}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        SkrX64LiftResult lift;
        assert(skr_x64_lift_block(invalid[i].code, invalid[i].size, CODE_VA, program,
                                  &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !lift.bytes_consumed);
        if (now_supported(invalid[i].code, invalid[i].size)) continue;
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            memset(fixture->code + LOCKED_CPUID, 0xcc, 16);
            memcpy(fixture->code + LOCKED_CPUID, invalid[i].code, invalid[i].size);
            SkrX64SystemState state = initial_state(cpl, LOCKED_CPUID), before = state;
            SkrX64RunResult result;
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
            assert(!result.instructions && state.rip == before.rip && state.tsc == before.tsc);
            assert(!result.memory_width && !result.mmio_accesses && !result.exception_entries);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            verify_control_state(&before, &state);
        }
    }
    /* The existing ENDBR64 compatibility NOP remains accepted. */
    const uint8_t endbr64[] = {0xf3,0x0f,0x1e,0xfa};
    check_nop(fixture, endbr64, sizeof endbr64, 3, 0, mode);
}

static void verify_cet_disabled(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrX64CpuidResult cpuid = skr_x64_cpuid(&full_paging, 7, 0);
    assert(!cpuid.eax && !cpuid.ebx && !cpuid.ecx && !cpuid.edx);
    SkrX64MmuConfig changed = full_paging, before = changed;
    assert(skr_x64_mmu_load_cr4(&changed, skr_x64_mmu_read_cr4(&changed) | (UINT64_C(1) << 23))
           == SKR_X64_MMU_INVALID_CONFIG);
    assert(!memcmp(&changed, &before, sizeof changed));
    verify_leaf(&fixture, &full_paging, 0, (Query){.leaf = 7}, mode);
    verify_leaf(&fixture, &full_paging, 3, (Query){.leaf = 7}, mode);
    UsirProgram program;
    usir_program_init(&program);
    unsigned forms = 0, executions = 0;
    for (unsigned prefix = 0; prefix <= 16; ++prefix) {
        for (unsigned low = 0; low < 8; ++low) {
            uint8_t bytes[5]; size_t n = 0;
            bytes[n++] = 0xf3;
            if (prefix) bytes[n++] = (uint8_t)(0x40 + prefix - 1);
            bytes[n++] = 0x0f; bytes[n++] = 0x1e; bytes[n++] = (uint8_t)(0xc8 + low);
            check_flat_and_truncated(&program, bytes, n);
            ++forms;
            for (unsigned cpl = 0; cpl <= 3; cpl += 3)
                for (unsigned flags = 0; flags < 2; ++flags) {
                    check_nop(&fixture, bytes, n, cpl, flags, mode);
                    ++executions;
                }
        }
    }
    check_boundaries(&fixture, &program, mode);
    usir_program_free(&program);
    assert(forms == 136 && executions == 544);
    assert(stock_witness(mode));
    printf("CET disabled: 136 RDSSPD/Q forms, 544 CPL/flags controls, truncation/refusal and original loader tail: PASS (mode=%u)\n",
           (unsigned)mode);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--stock-witness"))
        return stock_witness(SKR_X64_RUN_REFERENCE) ? 0 : 3;
    assert(argc == 1);
    verify_cet_disabled(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        verify_cet_disabled(SKR_X64_RUN_NATIVE);
    return 0;
}
