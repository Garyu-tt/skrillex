/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Existing decoded MOV CR and INVLPG must fault through the guest IDT at
 * CPL3 in TRACK_OS_XMM. RDMSR/WRMSR are unchanged, always-enabled controls. */
#define main original_system_privilege_regression_main
#include "x64_system_privilege_regression.c"
#undef main

#include <stdlib.h>

typedef struct PrivilegedCase {
    const char *name;
    uint8_t bytes[3];
    unsigned length;
    unsigned msr;
} PrivilegedCase;

static const PrivilegedCase cases[] = {
    {"MOV rbx,CR0", {0x0f, 0x20, 0xc3}, 3, 0},
    {"MOV rbx,CR2", {0x0f, 0x20, 0xd3}, 3, 0},
    {"MOV rbx,CR3", {0x0f, 0x20, 0xdb}, 3, 0},
    {"MOV rbx,CR4", {0x0f, 0x20, 0xe3}, 3, 0},
    {"MOV CR0,rbx", {0x0f, 0x22, 0xc3}, 3, 0},
    {"MOV CR3,rbx", {0x0f, 0x22, 0xdb}, 3, 0},
    {"MOV CR4,rbx", {0x0f, 0x22, 0xe3}, 3, 0},
    {"INVLPG [rbx]", {0x0f, 0x01, 0x3b}, 3, 0},
    {"RDMSR", {0x0f, 0x32, 0}, 2, 1},
    {"WRMSR", {0x0f, 0x30, 0}, 2, 1}
};

#define PRESERVED_CR2 UINT64_C(0x123456789abc)
#define CASE_COUNT (sizeof cases / sizeof cases[0])

static int delivers(const PrivilegedCase *test) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    (void)test;
    return 1;
#else
    return test->msr;
#endif
}

#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>

static volatile sig_atomic_t oracle_faults;
static volatile sig_atomic_t oracle_length;
static const uint8_t *oracle_pc;

static void native_gp(int number, siginfo_t *info, void *context) {
    (void)info;
    ucontext_t *uc = context;
    if (number != SIGSEGV || (uintptr_t)uc->uc_mcontext.gregs[REG_RIP] != (uintptr_t)oracle_pc ||
        uc->uc_mcontext.gregs[REG_TRAPNO] != 13 || uc->uc_mcontext.gregs[REG_ERR] != 0)
        _Exit(99);
    ++oracle_faults;
    uc->uc_mcontext.gregs[REG_RIP] += oracle_length;
}

static void verify_native_oracle(void) {
    const long page = sysconf(_SC_PAGESIZE);
    assert(page >= 4096);
    uint8_t *code = mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(code != MAP_FAILED);
    /* Preserve the ABI's RBX; all ten valid encodings must #GP before they
     * can read/write registers or invalidate anything. No guest emulation. */
    for (size_t i = 0; i < CASE_COUNT; ++i) {
        uint8_t *p = code + i * 32;
        const uint8_t begin[] = {0x53, 0x48, 0xbb, 0xff, 0xff, 0xff, 0xff,
                                0xff, 0xff, 0xff, 0xff};
        memcpy(p, begin, sizeof begin);
        memcpy(p + sizeof begin, cases[i].bytes, cases[i].length);
        p[sizeof begin + cases[i].length] = 0x5b;
        p[sizeof begin + cases[i].length + 1] = 0xc3;
    }
    assert(mprotect(code, (size_t)page, PROT_READ | PROT_EXEC) == 0);
    struct sigaction action = {.sa_sigaction = native_gp, .sa_flags = SA_SIGINFO};
    struct sigaction previous;
    assert(sigemptyset(&action.sa_mask) == 0);
    assert(sigaction(SIGSEGV, &action, &previous) == 0);
    for (size_t i = 0; i < CASE_COUNT; ++i) {
        const uint8_t *entry = code + i * 32;
        void (*call)(void);
        _Static_assert(sizeof call == sizeof entry, "Linux AMD64 function pointer size");
        memcpy(&call, &entry, sizeof call);
        oracle_pc = entry + 11;
        oracle_length = (sig_atomic_t)cases[i].length;
        call();
    }
    assert(sigaction(SIGSEGV, &previous, NULL) == 0);
    assert(munmap(code, (size_t)page) == 0);
    assert(oracle_faults == (sig_atomic_t)CASE_COUNT);
    puts("CPL3 native AMD64 MOV CR/INVLPG/RDMSR/WRMSR: 10 vector 13, error 0 faults PASS");
    fflush(stdout);
}
#else
static void verify_native_oracle(void) { }
#endif

static SkrX64SystemState user_state(unsigned enabled, uint64_t operand) {
    return (SkrX64SystemState){
        .registers = {[0] = USER_CODE_VA + USER_RESUME_OFFSET, [1] = 8,
                      [2] = UINT64_C(0x4321), [3] = operand,
                      [4] = USER_STACK_VA + USER_STACK_OFFSET,
                      [9] = UINT64_MAX, [13] = UINT64_MAX, [14] = UINT64_MAX},
        .rip = USER_CODE_VA,
        .rflags = (USER_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF) |
                  (enabled ? SKR_X64_INTERRUPT_RFLAGS_IF : 0),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = USER_CS, .ss = USER_SS, .segments_loaded = 1,
        .cr2 = PRESERVED_CR2, .cr3 = TABLE_PA, .cr3_loaded = 1,
        .write_protect = 1, .nx_enabled = 1, .mmu_controls_loaded = 1,
        .cr4 = skr_x64_mmu_read_cr4(&paging), .cr4_loaded = 1
    };
}

static void prepare(Fixture *f, const PrivilegedCase *test, int gate) {
    init_fixture(f);
    memcpy(f->user, test->bytes, test->length);
    if (gate) install_gate(&f->machine, 13u, KERNEL_CODE_VA + PF_HANDLER_OFFSET);
}

static void controls_unchanged(const SkrX64SystemState *s, const SkrX64SystemState *before,
                               const SkrX64RunResult *r) {
    assert(s->cr2 == before->cr2 && s->cr3 == before->cr3 && s->cr4 == before->cr4);
    assert(s->cr0_extra_flags == before->cr0_extra_flags);
    assert(s->write_protect == before->write_protect && s->nx_enabled == before->nx_enabled);
    assert(!s->halted && !s->interrupt_shadow && !s->page_fault_active);
    assert(!r->mmio_accesses && !r->cr3_writes && !r->port_io_accesses);
}

static void verify_delivery(const PrivilegedCase *test, unsigned enabled,
                            unsigned unmapped_stack, uint64_t operand, SkrX64RunMode mode) {
    Fixture f;
    prepare(&f, test, 1);
    if (unmapped_stack) write64(&f.machine, leaf_address(USER_STACK_VA), 0);
    SkrX64SystemState s = user_state(enabled, operand), before = s;
    uint8_t stack_before[PAGE_SIZE], data_before[PAGE_SIZE];
    memcpy(stack_before, f.user_stack, sizeof stack_before);
    memcpy(data_before, f.user_data, sizeof data_before);
    set_stack_guards(&f, PF_FRAME_OFFSET, PF_FRAME_SIZE);
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, 1, mode, &r);
    controls_unchanged(&s, &before, &r);
    if (delivers(test)) {
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
        /* Faulting instruction does not retire; only real handler MOV r13,CR2 does. */
        assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 13);
        assert(r.interrupt_status == SKR_X64_INTERRUPT_OK && !r.interrupt_entries);
        assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4);
        assert(s.cs == KERNEL_CS && !s.ss && !(s.rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
        assert(s.registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET);
        assert(s.registers[13] == PRESERVED_CR2);
        for (size_t i = 0; i < 16; ++i)
            if (i != 4 && i != 13) assert(s.registers[i] == before.registers[i]);
        const uint64_t frame[] = {0, before.rip, USER_CS,
            before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF, before.registers[4], USER_SS};
        verify_frame(&f, PF_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
        assert(run(&f, &s, 4, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 4 && r.interrupt_returns == 1 && !r.exception_entries);
        assert(s.rip == USER_CODE_VA + USER_RESUME_OFFSET && s.cs == USER_CS && s.ss == USER_SS);
        assert(s.registers[4] == before.registers[4] && s.registers[14] == 0);
        assert(s.rflags == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(run(&f, &s, 2, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 2 && !r.exception_entries && s.registers[9] == RESUME_MARK);
        if (mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks > 0);
        assert(s.rflags == before.rflags);
        controls_unchanged(&s, &before, &r);
    } else {
        assert(status == SKR_X64_RUN_PRIVILEGE_FAULT && !r.instructions && !r.exception_entries);
        assert(s.rip == before.rip && s.rflags == before.rflags);
        assert(s.cs == before.cs && s.ss == before.ss);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    }
    assert(!memcmp(stack_before, f.user_stack, sizeof stack_before));
    assert(!memcmp(data_before, f.user_data, sizeof data_before));
    if (unmapped_stack) assert(read64(&f.machine, leaf_address(USER_STACK_VA)) == 0);
}

static void verify_missing_gate(const PrivilegedCase *test, SkrX64RunMode mode) {
    Fixture f;
    prepare(&f, test, 0);
    SkrX64SystemState s = user_state(1, UINT64_MAX), before = s;
    SkrX64MmuResult fetch;
    assert(skr_x64_mmu_touch(&f.machine, &paging, s.rip,
                            SKR_X64_MMU_EXECUTE, 3, &fetch) == SKR_X64_MMU_OK);
    uint8_t stack_before[PAGE_SIZE], gdt_before[PAGE_SIZE], tables_before[sizeof f.tables];
    memcpy(stack_before, f.kernel_stack, sizeof stack_before);
    memcpy(gdt_before, f.gdt, sizeof gdt_before);
    memcpy(tables_before, f.tables, sizeof tables_before);
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, 1, mode, &r);
    if (delivers(test)) {
        assert(status == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector == 13 && r.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    } else assert(status == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!r.instructions && !r.exception_entries && !r.interrupt_returns);
    controls_unchanged(&s, &before, &r);
    assert(s.rip == before.rip && s.rflags == before.rflags && s.defined_flags == before.defined_flags);
    assert(s.cs == before.cs && s.ss == before.ss);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(!memcmp(stack_before, f.kernel_stack, sizeof stack_before));
    assert(!memcmp(gdt_before, f.gdt, sizeof gdt_before));
    assert(!memcmp(tables_before, f.tables, sizeof tables_before));
}


static void verify_unmapped_kernel_stack(const PrivilegedCase *test, SkrX64RunMode mode) {
    Fixture f;
    prepare(&f, test, 1);
    set_stack_guards(&f, PF_FRAME_OFFSET, PF_FRAME_SIZE);
    const uint64_t leaf = leaf_address(KERNEL_STACK_VA);
    const uint64_t mapping = read64(&f.machine, leaf);
    write64(&f.machine, leaf, 0);
    SkrX64SystemState s = user_state(1, UINT64_MAX), before = s;
    uint8_t stack_before[PAGE_SIZE], user_before[PAGE_SIZE], data_before[PAGE_SIZE], gdt_before[PAGE_SIZE];
    memcpy(stack_before, f.kernel_stack, sizeof stack_before);
    memcpy(user_before, f.user_stack, sizeof user_before);
    memcpy(data_before, f.user_data, sizeof data_before);
    memcpy(gdt_before, f.gdt, sizeof gdt_before);
    SkrX64RunResult r;
    const SkrX64RunStatus status = run(&f, &s, 1, mode, &r);
    if (delivers(test)) {
        assert(status == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector == 13 && r.interrupt_status == SKR_X64_INTERRUPT_PAGE_FAULT);
    } else assert(status == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!r.instructions && !r.exception_entries && !r.interrupt_returns);
    controls_unchanged(&s, &before, &r);
    assert(s.rip == before.rip && s.rflags == before.rflags && s.defined_flags == before.defined_flags);
    assert(s.cs == before.cs && s.ss == before.ss);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(!memcmp(stack_before, f.kernel_stack, sizeof stack_before));
    assert(!memcmp(user_before, f.user_stack, sizeof user_before));
    assert(!memcmp(data_before, f.user_data, sizeof data_before));
    assert(!memcmp(gdt_before, f.gdt, sizeof gdt_before));
    assert(read64(&f.machine, leaf) == 0);
    write64(&f.machine, leaf, mapping);
    if (delivers(test)) {
        assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 13);
        assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4 && s.cr2 == PRESERVED_CR2);
        assert(s.registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET);
        const uint64_t frame[] = {0, before.rip, USER_CS,
            before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF, before.registers[4], USER_SS};
        verify_frame(&f, PF_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
        assert(run(&f, &s, 4, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 4 && r.interrupt_returns == 1 && !r.exception_entries);
        assert(s.rip == USER_CODE_VA + USER_RESUME_OFFSET && s.cs == USER_CS && s.ss == USER_SS);
        assert(s.registers[4] == before.registers[4]);
    } else {
        assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_PRIVILEGE_FAULT);
        assert(!r.instructions && !r.exception_entries && s.rip == before.rip);
    }
}

static void verify_fetch_priority(const PrivilegedCase *test, SkrX64RunMode mode) {
    Fixture f;
    prepare(&f, test, 1);
    write64(&f.machine, leaf_address(USER_CODE_VA), 0);
    SkrX64SystemState s = user_state(1, UINT64_MAX);
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 14);
    assert(s.cr2 == USER_CODE_VA && s.page_fault_active);
    assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET) ==
           (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION));
}

static int witness(void) {
    unsigned mismatches = 0;
    for (size_t i = 0; i < CASE_COUNT; ++i) {
        Fixture f;
        prepare(&f, &cases[i], 1);
        SkrX64SystemState s = user_state(1, UINT64_MAX);
        SkrX64RunResult r;
        const SkrX64RunStatus status = run(&f, &s, 1, SKR_X64_RUN_REFERENCE, &r);
        const int good = delivers(&cases[i])
            ? status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.exception_entries == 1 &&
              r.interrupt_vector == 13 && s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4
            : status == SKR_X64_RUN_PRIVILEGE_FAULT && !r.instructions && !r.exception_entries;
        mismatches += !good;
        printf("%s: status=%d retired=%zu exceptions=%zu vector=%u expected=%s %s\n",
               cases[i].name, (int)status, r.instructions, r.exception_entries,
               r.interrupt_vector, delivers(&cases[i]) ? "guest-GP" : "default-refusal",
               good ? "PASS" : "FAIL");
    }
    printf("Privileged fault witness: %u/10 mismatches\n", mismatches);
    return mismatches ? 1 : 0;
}

static void verify_cases(SkrX64RunMode mode) {
    for (size_t i = 0; i < CASE_COUNT; ++i) {
        for (unsigned enabled = 0; enabled < 2; ++enabled)
            for (unsigned unmapped = 0; unmapped < 2; ++unmapped)
                verify_delivery(&cases[i], enabled, unmapped, UINT64_MAX, mode);
        verify_missing_gate(&cases[i], mode);
        verify_unmapped_kernel_stack(&cases[i], mode);
        verify_fetch_priority(&cases[i], mode);
    }
    /* INVLPG is an address operand, never a data load: neither unmapped
     * canonical nor noncanonical addresses may take a data #PF before #GP. */
    verify_delivery(&cases[7], 1, 0, USER_CODE_VA + 15 * PAGE_SIZE, mode);
    verify_delivery(&cases[7], 1, 0, UINT64_C(0x0000800000000000), mode);
}

int main(int argc, char **argv) {
    verify_native_oracle();
    if (argc == 2 && !strcmp(argv[1], "--witness")) return witness();
    assert(argc == 1);
    verify_cases(SKR_X64_RUN_REFERENCE);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    puts("CPL3 privileged reference: MOV CR/INVLPG #GP recovery, MSR controls, atomic refusal, fetch priority PASS");
#else
    puts("CPL3 privileged reference: default MOV CR/INVLPG refusal, MSR delivery, fetch priority unchanged PASS");
#endif
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_cases(SKR_X64_RUN_NATIVE);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        puts("CPL3 privileged native: MOV CR/INVLPG #GP recovery, MSR controls, atomic refusal, fetch priority PASS");
#else
        puts("CPL3 privileged native: default MOV CR/INVLPG refusal, MSR delivery, fetch priority unchanged PASS");
#endif
    }
    return 0;
}
