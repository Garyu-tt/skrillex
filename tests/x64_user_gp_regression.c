/* SPDX-License-Identifier: GPL-3.0-or-later */
/* CPL3 CLI/STI/HLT must enter the guest #GP handler in the diagnostic
 * IOPL=0 profile. Reuse the real paged GDT/IDT/TSS/IRET fixture. */
#define main original_system_privilege_regression_main
#include "x64_system_privilege_regression.c"
#undef main

#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <stdlib.h>
#include <ucontext.h>

static volatile sig_atomic_t native_faults;
static volatile sig_atomic_t native_opcode;

static void native_gp(int signal_number, siginfo_t *info, void *context) {
    (void)info;
    ucontext_t *uc = context;
    const uint8_t *pc = (const uint8_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    if (signal_number != SIGSEGV || *pc != native_opcode ||
        uc->uc_mcontext.gregs[REG_TRAPNO] != 13 || uc->uc_mcontext.gregs[REG_ERR])
        _Exit(99);
    ++native_faults;
    uc->uc_mcontext.gregs[REG_RIP] += 1;
}

static void verify_native_oracle(void) {
    struct sigaction action = {.sa_sigaction = native_gp, .sa_flags = SA_SIGINFO};
    struct sigaction previous;
    assert(sigemptyset(&action.sa_mask) == 0);
    assert(sigaction(SIGSEGV, &action, &previous) == 0);
    native_opcode = 0xfa;
    __asm__ volatile("cli" ::: "memory");
    native_opcode = 0xfb;
    __asm__ volatile("sti" ::: "memory");
    native_opcode = 0xf4;
    __asm__ volatile("hlt" ::: "memory");
    assert(sigaction(SIGSEGV, &previous, NULL) == 0);
    assert(native_faults == 3);
    puts("CPL3 native x86-64 CLI/STI/HLT: vector 13, error 0 PASS");
}
#else
static void verify_native_oracle(void) { }
#endif

#define PRESERVED_CR2 UINT64_C(0x123456789abc)

static SkrX64SystemState user_state(unsigned enabled) {
    return (SkrX64SystemState){
        .registers = {[0] = USER_CODE_VA + USER_RESUME_OFFSET,
                      [1] = 8, [4] = USER_STACK_VA + USER_STACK_OFFSET,
                      [9] = UINT64_MAX, [13] = UINT64_MAX, [14] = UINT64_MAX},
        .rip = USER_CODE_VA + USER_CLI_OFFSET,
        .rflags = (USER_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF) |
                  (enabled ? SKR_X64_INTERRUPT_RFLAGS_IF : 0),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = USER_CS, .ss = USER_SS, .segments_loaded = 1,
        .cr2 = PRESERVED_CR2
    };
}

static void verify_delivery(uint8_t opcode, unsigned enabled,
                            unsigned unmapped_user_stack, SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    f.user[USER_CLI_OFFSET] = opcode;
    install_gate(&f.machine, 13u, KERNEL_CODE_VA + PF_HANDLER_OFFSET);
    if (unmapped_user_stack) write64(&f.machine, leaf_address(USER_STACK_VA), 0);
    SkrX64SystemState s = user_state(enabled);
    const SkrX64SystemState before = s;
    set_stack_guards(&f, PF_FRAME_OFFSET, PF_FRAME_SIZE);
    uint8_t user_stack_before[PAGE_SIZE];
    memcpy(user_stack_before, f.user_stack, sizeof user_stack_before);
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, 1, mode, &r);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
    /* The privileged opcode does not retire. Only MOV r13,CR2 in the
     * actual handler uses the instruction budget. */
    assert(r.instructions == 1 && r.exception_entries == 1);
    assert(r.interrupt_vector == 13 && r.interrupt_status == SKR_X64_INTERRUPT_OK);
    assert(!r.interrupt_entries && !r.mmio_accesses && !s.halted && !s.interrupt_shadow);
    assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4);
    assert(s.cs == KERNEL_CS && !s.ss && !(s.rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
    assert(s.registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET);
    assert(s.cr2 == PRESERVED_CR2 && s.registers[13] == PRESERVED_CR2);
    assert(!s.page_fault_active && !s.page_fault_no_progress);
    const uint64_t frame[] = {0, before.rip, USER_CS,
        before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF, before.registers[4], USER_SS};
    verify_frame(&f, PF_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
    /* Error-code read, saved-RIP edit, stack adjustment and IRET execute
     * as guest instructions, then user code proves the return usable. */
    assert(run(&f, &s, 4, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 4 && r.interrupt_returns == 1 && !r.exception_entries);
    assert(s.rip == USER_CODE_VA + USER_RESUME_OFFSET);
    assert(s.cs == USER_CS && s.ss == USER_SS && s.registers[4] == before.registers[4]);
    assert(s.rflags == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(s.registers[14] == 0 && s.cr2 == PRESERVED_CR2 && !s.halted && !s.interrupt_shadow);
    assert(run(&f, &s, 2, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 2 && !r.exception_entries && s.registers[9] == RESUME_MARK);
    assert(s.rflags == before.rflags && s.cr2 == PRESERVED_CR2);
#else
    assert(status == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!r.instructions && !r.exception_entries && !r.mmio_accesses);
    assert(s.rip == before.rip && s.rflags == before.rflags && s.cr2 == before.cr2);
    assert(s.cs == before.cs && s.ss == before.ss && !s.halted && !s.interrupt_shadow);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
#endif
    assert(!memcmp(user_stack_before, f.user_stack, sizeof user_stack_before));
    if (unmapped_user_stack) assert(read64(&f.machine, leaf_address(USER_STACK_VA)) == 0);
}

static void verify_missing_gate(uint8_t opcode, SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    f.user[USER_CLI_OFFSET] = opcode;
    SkrX64SystemState s = user_state(1);
    const SkrX64SystemState before = s;
    SkrX64MmuResult fetch;
    assert(skr_x64_mmu_touch(&f.machine, &paging, s.rip,
                            SKR_X64_MMU_EXECUTE, 3, &fetch) == SKR_X64_MMU_OK);
    uint8_t stack_before[PAGE_SIZE], gdt_before[PAGE_SIZE], tables_before[sizeof f.tables];
    memcpy(stack_before, f.kernel_stack, sizeof stack_before);
    memcpy(gdt_before, f.gdt, sizeof gdt_before);
    memcpy(tables_before, f.tables, sizeof tables_before);
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, 1, mode, &r);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    assert(status == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(r.interrupt_vector == 13 && r.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
#else
    assert(status == SKR_X64_RUN_PRIVILEGE_FAULT);
#endif
    assert(!r.instructions && !r.exception_entries && !r.mmio_accesses && !r.interrupt_returns);
    assert(s.rip == before.rip && s.rflags == before.rflags && s.cr2 == before.cr2);
    assert(s.cs == before.cs && s.ss == before.ss && !s.halted && !s.interrupt_shadow);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(!memcmp(stack_before, f.kernel_stack, sizeof stack_before));
    assert(!memcmp(gdt_before, f.gdt, sizeof gdt_before));
    assert(!memcmp(tables_before, f.tables, sizeof tables_before));
}

static void verify_fetch_priority(uint8_t opcode, SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    f.user[USER_CLI_OFFSET] = opcode;
    install_gate(&f.machine, 13u, KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET);
    write64(&f.machine, leaf_address(USER_CODE_VA), 0);
    SkrX64SystemState s = user_state(1);
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 14);
    assert(s.cr2 == USER_CODE_VA + USER_CLI_OFFSET && s.page_fault_active);
    assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4 && !s.halted);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET) ==
           (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION));
}

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static void verify_unmapped_kernel_stack(uint8_t opcode, SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    f.user[USER_CLI_OFFSET] = opcode;
    install_gate(&f.machine, 13u, KERNEL_CODE_VA + PF_HANDLER_OFFSET);
    const uint64_t leaf = leaf_address(KERNEL_STACK_VA);
    const uint64_t mapping = read64(&f.machine, leaf);
    write64(&f.machine, leaf, 0);
    SkrX64SystemState s = user_state(1);
    const SkrX64SystemState before = s;
    uint8_t stack_before[PAGE_SIZE], user_before[PAGE_SIZE], gdt_before[PAGE_SIZE];
    memcpy(stack_before, f.kernel_stack, sizeof stack_before);
    memcpy(user_before, f.user_stack, sizeof user_before);
    memcpy(gdt_before, f.gdt, sizeof gdt_before);
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(r.interrupt_vector == 13 && r.interrupt_status == SKR_X64_INTERRUPT_PAGE_FAULT);
    assert(!r.instructions && !r.exception_entries && !r.interrupt_returns && !r.mmio_accesses);
    assert(s.rip == before.rip && s.rflags == before.rflags && s.cr2 == before.cr2);
    assert(s.cs == before.cs && s.ss == before.ss && !s.halted && !s.interrupt_shadow);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(!memcmp(stack_before, f.kernel_stack, sizeof stack_before));
    assert(!memcmp(user_before, f.user_stack, sizeof user_before));
    assert(!memcmp(gdt_before, f.gdt, sizeof gdt_before));
    assert(read64(&f.machine, leaf) == 0);
    write64(&f.machine, leaf, mapping);
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 13);
    assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4 && s.cr2 == PRESERVED_CR2);
    assert(s.registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET) == 0);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET + 8) == before.rip);
}

static void verify_nested_msr_guard(uint8_t opcode, SkrX64RunMode mode) {
    Fixture f;
    init_fixture(&f);
    f.user[USER_CLI_OFFSET] = opcode;
    install_gate(&f.machine, 13u, KERNEL_CODE_VA + PF_HANDLER_OFFSET);
    f.kernel[PF_HANDLER_OFFSET] = 0x0f;
    f.kernel[PF_HANDLER_OFFSET + 1] = 0x32; /* Immediately faulting RDMSR. */
    SkrX64SystemState s = user_state(1);
    s.registers[1] = UINT64_C(0x2badca11);
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!r.instructions && r.exception_entries == 1 && r.interrupt_vector == 13);
    assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET);
    assert(s.registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET);
    assert(s.cs == KERNEL_CS && !s.ss && s.cr2 == PRESERVED_CR2);
    assert(!s.halted && !s.interrupt_shadow && !s.page_fault_active);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET) == 0);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET + 8) ==
           USER_CODE_VA + USER_CLI_OFFSET);
}
#endif

static void verify_user_gp(SkrX64RunMode mode) {
    const uint8_t opcodes[] = {0xfa, 0xfb, 0xf4};
    for (size_t i = 0; i < sizeof opcodes; ++i) {
        for (unsigned enabled = 0; enabled < 2; ++enabled)
            for (unsigned unmapped = 0; unmapped < 2; ++unmapped)
                verify_delivery(opcodes[i], enabled, unmapped, mode);
        verify_missing_gate(opcodes[i], mode);
        verify_fetch_priority(opcodes[i], mode);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        verify_nested_msr_guard(opcodes[i], mode);
        verify_unmapped_kernel_stack(opcodes[i], mode);
#endif
    }
}

int main(void) {
    verify_native_oracle();
    verify_user_gp(SKR_X64_RUN_REFERENCE);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    puts("CPL3 CLI/STI/HLT reference: precise #GP recovery, atomic refusal, fetch priority PASS");
#else
    puts("CPL3 CLI/STI/HLT reference: default refusal and fetch priority unchanged PASS");
#endif
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_user_gp(SKR_X64_RUN_NATIVE);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        puts("CPL3 CLI/STI/HLT native: precise #GP recovery, atomic refusal, fetch priority PASS");
#else
        puts("CPL3 CLI/STI/HLT native: default refusal and fetch priority unchanged PASS");
#endif
    }
    return 0;
}
