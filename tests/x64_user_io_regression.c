/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Only an absent TSS I/O bitmap is admitted for diagnostic user #GP.
 * A present bitmap remains outside the CPL0-only port-bus contract. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main original_system_privilege_regression_main
#include "x64_system_privilege_regression.c"
#undef main

typedef struct IoCase { uint8_t code[3]; unsigned length, width, out, immediate; } IoCase;
static const IoCase io_cases[] = {
    {{0xec}, 1, 1, 0, 0}, {{0x66, 0xed}, 2, 2, 0, 0}, {{0xed}, 1, 4, 0, 0},
    {{0xee}, 1, 1, 1, 0}, {{0x66, 0xef}, 2, 2, 1, 0}, {{0xef}, 1, 4, 1, 0},
    {{0xe4, 0x80}, 2, 1, 0, 1}, {{0x66, 0xe5, 0x80}, 3, 2, 0, 1}, {{0xe5, 0x80}, 2, 4, 0, 1},
    {{0xe6, 0x80}, 2, 1, 1, 1}, {{0x66, 0xe7, 0x80}, 3, 2, 1, 1}, {{0xe7, 0x80}, 2, 4, 1, 1}
};

typedef struct IoTrace { unsigned calls, width, out; uint16_t port; uint32_t value; } IoTrace;
static unsigned io_checks;
#define IO_CR2 UINT64_C(0x123456789abc)
#define IO_READ UINT32_C(0x9172ab35)

static SkrMachineStatus io_callback(void *context, uint16_t port, unsigned width,
                                     unsigned out, uint32_t *value) {
    IoTrace *trace = context;
    ++trace->calls; trace->width = width; trace->out = out; trace->port = port;
    trace->value = *value;
    if (!out) *value = IO_READ;
    return SKR_MACHINE_OK;
}

static SkrX64RunStatus io_run(Fixture *f, SkrX64SystemState *s, size_t budget,
                              SkrX64RunMode mode, IoTrace *trace, SkrX64RunResult *r) {
    const SkrX64SystemConfig config = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS,
                .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
                .tr = {.base = TSS_BASE, .limit = TSS_LIMIT, .selector = TSS_SELECTOR}},
        .lapic = &f->lapic, .port_io = io_callback, .port_io_context = trace
    };
    return skr_x64_run_system(&f->machine, &paging, &config, KERNEL_CODE_VA,
                              PAGE_SIZE + sizeof user_code, s, budget, mode, r);
}

static SkrX64SystemState io_state(unsigned cpl, unsigned enabled) {
    SkrX64SystemState s = {
        .rip = cpl ? USER_CODE_VA : KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET,
        .rflags = (USER_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF) |
                  (enabled ? SKR_X64_INTERRUPT_RFLAGS_IF : 0),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS, .segments_loaded = 1,
        .cs = cpl ? USER_CS : KERNEL_CS, .ss = cpl ? USER_SS : KERNEL_SS, .cr2 = IO_CR2,
        .tr = {.base = TSS_BASE, .limit = TSS_LIMIT, .selector = TSS_SELECTOR}
    };
    for (unsigned i = 0; i < 16; ++i) s.registers[i] = UINT64_C(0x12589abc76543210) | i;
    s.registers[2] = UINT64_C(0xfedcba9876540cf8);
    s.registers[4] = cpl ? USER_STACK_VA + USER_STACK_OFFSET :
                           KERNEL_STACK_VA + KERNEL_STACK_OFFSET;
    s.registers[10] = USER_CODE_VA + USER_RESUME_OFFSET;
    return s;
}

static void prepare_io(Fixture *f, const IoCase *test, uint16_t map_base) {
    init_fixture(f);
    memcpy(f->user, test->code, test->length);
    memcpy(f->kernel + SOURCE_PROGRAM_OFFSET, test->code, test->length);
    assert(skr_machine_write_le(&f->machine, TSS_PA + TSS_OFFSET + 0x66, 2, map_base) == SKR_MACHINE_OK);
    /* NOP; MOV [RSP+8],R10; LEA RSP,[RSP+8]; IRETQ. */
    const uint8_t handler[] = {0x90, 0x4c, 0x89, 0x54, 0x24, 8,
                              0x48, 0x8d, 0x64, 0x24, 8, 0x48, 0xcf};
    memcpy(f->kernel + SOURCE_HANDLER_OFFSET, handler, sizeof handler);
    install_gate(&f->machine, 13, KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET);
}

static void unchanged_io_state(const SkrX64SystemState *s, const SkrX64SystemState *before) {
    assert(s->rip == before->rip && s->rflags == before->rflags && s->defined_flags == before->defined_flags);
    assert(s->cs == before->cs && s->ss == before->ss && s->cr2 == before->cr2);
    assert(!memcmp(s->registers, before->registers, sizeof s->registers));
    assert(!s->halted && !s->interrupt_shadow);
}

static void verify_absent_map(const IoCase *test, uint16_t map_base, unsigned enabled,
                               unsigned unmapped_user_stack, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, map_base);
    if (unmapped_user_stack) write64(&f.machine, leaf_address(USER_STACK_VA), 0);
    SkrX64SystemState s = io_state(3, enabled), before = s;
    set_stack_guards(&f, PF_FRAME_OFFSET, PF_FRAME_SIZE);
    uint8_t user_stack[PAGE_SIZE]; memcpy(user_stack, f.user_stack, sizeof user_stack);
    IoTrace trace = {0}; SkrX64RunResult r;
    const SkrX64RunStatus status = io_run(&f, &s, 1, mode, &trace, &r);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr, "absent-map IN/OUT witness: status=%s retired=%zu exceptions=%zu io_calls=%u\n",
                skr_x64_run_status_name(status), r.instructions, r.exception_entries, trace.calls);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 13 &&
           r.interrupt_status == SKR_X64_INTERRUPT_OK);
    assert(s.rip == KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET + 1 && s.cs == KERNEL_CS && !s.ss);
    assert(s.registers[4] == KERNEL_STACK_VA + PF_FRAME_OFFSET && s.cr2 == before.cr2);
    assert(s.rflags == (before.rflags & ~SKR_X64_INTERRUPT_RFLAGS_IF) &&
           s.defined_flags == before.defined_flags);
    for (unsigned reg = 0; reg < 16; ++reg)
        if (reg != 4) assert(s.registers[reg] == before.registers[reg]);
    const uint64_t frame[] = {0, before.rip, before.cs,
        before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF, before.registers[4], before.ss};
    verify_frame(&f, PF_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
    assert(!trace.calls && !r.port_io_accesses && !r.mmio_accesses);
    assert(io_run(&f, &s, 3, mode, &trace, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 3 && r.interrupt_returns == 1 && !r.exception_entries);
    assert(s.rip == before.registers[10] && s.cs == before.cs && s.ss == before.ss);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(s.rflags == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(io_run(&f, &s, 1, mode, &trace, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && !r.exception_entries && s.registers[9] == RESUME_MARK);
    assert(s.rflags == before.rflags && s.cr2 == before.cr2);
#else
    assert(status == SKR_X64_RUN_PRIVILEGE_FAULT && !r.instructions && !r.exception_entries);
    unchanged_io_state(&s, &before);
#endif
    assert(!trace.calls && !r.port_io_accesses && !r.mmio_accesses);
    assert(!memcmp(user_stack, f.user_stack, sizeof user_stack));
    if (unmapped_user_stack) assert(!read64(&f.machine, leaf_address(USER_STACK_VA)));
    ++io_checks;
}

static void verify_present_map_refusal(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x80);
    SkrX64SystemState s = io_state(3, 1); s.tr.limit = 0x400;
    const SkrX64SystemState before = s;
    /* Both selected ports have zero permission bits inside this map. This
     * profile does not implement that permitted CPL3 bus transaction. */
    const unsigned port = test->immediate ? 0x80 : 0xcf8;
    assert(!read64(&f.machine, TSS_PA + TSS_OFFSET + 0x80 + port / 8));
    IoTrace trace = {0}; SkrX64RunResult r;
    assert(io_run(&f, &s, 1, mode, &trace, &r) == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!trace.calls && !r.instructions && !r.exception_entries && !r.port_io_accesses);
    unchanged_io_state(&s, &before);
    ++io_checks;
}

static void verify_missing_gate(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x68);
    write64(&f.machine, IDT_PA + 13 * 16, 0);
    SkrX64SystemState s = io_state(3, 1), before = s;
    SkrX64MmuResult touch;
    assert(skr_x64_mmu_touch(&f.machine, &paging, s.rip, SKR_X64_MMU_EXECUTE, 3, &touch) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_touch(&f.machine, &paging, TSS_BASE + 0x66, SKR_X64_MMU_READ, 0, &touch) == SKR_X64_MMU_OK);
    uint8_t stack[PAGE_SIZE], gdt[PAGE_SIZE], tables[sizeof f.tables];
    memcpy(stack, f.kernel_stack, sizeof stack); memcpy(gdt, f.gdt, sizeof gdt);
    memcpy(tables, f.tables, sizeof tables);
    IoTrace trace = {0}; SkrX64RunResult r;
    const SkrX64RunStatus status = io_run(&f, &s, 1, mode, &trace, &r);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    assert(status == SKR_X64_RUN_INTERRUPT_FAULT && r.interrupt_vector == 13 &&
           r.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
#else
    assert(status == SKR_X64_RUN_PRIVILEGE_FAULT);
#endif
    assert(!r.instructions && !r.exception_entries && !trace.calls && !r.port_io_accesses);
    unchanged_io_state(&s, &before);
    assert(!memcmp(stack, f.kernel_stack, sizeof stack) && !memcmp(gdt, f.gdt, sizeof gdt));
    assert(!memcmp(tables, f.tables, sizeof tables));
    ++io_checks;
}

static void verify_tss_fetch_priority(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x68);
    SkrX64SystemState s = io_state(3, 1);
    /* RSP0 stays readable, but the second I/O-map-base byte is absent.
     * The #PF frame uses the independently mapped boot stack. */
    s.tr.base = TSS_VA + PAGE_SIZE - 0x67;
    write64(&f.machine, TSS_PA + PAGE_SIZE - 0x67 + 4, BOOT_STACK_VA + KERNEL_STACK_OFFSET);
    f.tss[PAGE_SIZE - 1] = 0x68;
    write64(&f.machine, leaf_address(KERNEL_STACK_VA), 0);
    const SkrX64SystemState before = s;
    IoTrace trace = {0}; SkrX64RunResult r;
    const SkrX64RunStatus status = io_run(&f, &s, 1, mode, &trace, &r);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1 &&
           r.exception_entries == 1 && r.interrupt_vector == 14);
    assert(s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4 && s.cr2 == KERNEL_STACK_VA);
    assert(s.registers[4] == BOOT_STACK_VA + PF_FRAME_OFFSET);
    assert(read64(&f.machine, BOOT_STACK_PA + PF_FRAME_OFFSET) == 0); /* Supervisor read. */
    assert(read64(&f.machine, BOOT_STACK_PA + PF_FRAME_OFFSET + 8) == before.rip);
    assert(s.registers[0] == before.registers[0] && s.registers[2] == before.registers[2]);
#else
    assert(status == SKR_X64_RUN_PRIVILEGE_FAULT && !r.instructions && !r.exception_entries);
    unchanged_io_state(&s, &before);
#endif
    assert(!trace.calls && !r.port_io_accesses && !r.mmio_accesses);
    ++io_checks;
}

static void verify_instruction_fetch_priority(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x68);
    write64(&f.machine, leaf_address(USER_CODE_VA), 0);
    SkrX64SystemState s = io_state(3, 1);
    IoTrace trace = {0}; SkrX64RunResult r;
    assert(io_run(&f, &s, 1, mode, &trace, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 14);
    assert(s.cr2 == USER_CODE_VA && !trace.calls && !r.port_io_accesses);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET) ==
           (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION));
    ++io_checks;
}

static void verify_kernel_io(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x68);
    write64(&f.machine, leaf_address(TSS_VA), 0); /* CPL0 must not inspect the bitmap. */
    SkrX64SystemState s = io_state(0, 1), before = s;
    IoTrace trace = {0}; SkrX64RunResult r;
    assert(io_run(&f, &s, 1, mode, &trace, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && !r.exception_entries && r.port_io_accesses == 1 && trace.calls == 1);
    assert(trace.width == test->width && trace.out == test->out &&
           trace.port == (test->immediate ? 0x80 : 0xcf8));
    const uint64_t mask = UINT32_MAX >> (32 - test->width * 8);
    if (test->out) assert(trace.value == (before.registers[0] & mask) && s.registers[0] == before.registers[0]);
    else assert(s.registers[0] == ((test->width == 4 ? 0 : before.registers[0] & ~mask) | (IO_READ & mask)));
    assert(s.rip == before.rip + test->length && s.rflags == before.rflags);
    ++io_checks;
}

static void verify_short_tss_limit(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x68);
    write64(&f.machine, leaf_address(TSS_VA), 0);
    SkrX64SystemState s = io_state(3, 1); s.tr.limit = 0x66;
    const SkrX64SystemState before = s;
    IoTrace trace = {0}; SkrX64RunResult r;
    assert(io_run(&f, &s, 1, mode, &trace, &r) == SKR_X64_RUN_PRIVILEGE_FAULT);
    assert(!r.instructions && !r.exception_entries && !trace.calls && !r.port_io_accesses);
    unchanged_io_state(&s, &before);
    ++io_checks;
}

static int tss_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    (void)offset; (void)bytes; (void)size;
    ++*(unsigned *)context;
    return 0;
}

static void verify_tss_mmio_refusal(const IoCase *test, SkrX64RunMode mode) {
    Fixture f; prepare_io(&f, test, 0x68);
    unsigned mmio_calls = 0;
    const uint64_t mmio = UINT64_C(0xc10000000);
    assert(skr_machine_map_mmio(&f.machine, mmio, PAGE_SIZE, SKR_MACHINE_READ,
                                &mmio_calls, tss_mmio_read, NULL) == SKR_MACHINE_OK);
    write64(&f.machine, leaf_address(TSS_VA), mmio | PTE_PRESENT | PTE_NX);
    SkrX64SystemState s = io_state(3, 1), before = s;
    IoTrace trace = {0}; SkrX64RunResult r;
    const SkrX64RunStatus status = io_run(&f, &s, 1, mode, &trace, &r);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    assert(status == SKR_X64_RUN_MEMORY_FAULT && r.memory_status == SKR_MACHINE_NOT_RAM);
#else
    assert(status == SKR_X64_RUN_PRIVILEGE_FAULT);
#endif
    assert(!mmio_calls && !trace.calls && !r.instructions && !r.exception_entries && !r.port_io_accesses);
    unchanged_io_state(&s, &before);
    ++io_checks;
}

static void verify_mode(SkrX64RunMode mode) {
    const unsigned start = io_checks;
    const uint16_t absent[] = {TSS_LIMIT, TSS_LIMIT + 1, UINT16_MAX};
    for (size_t i = 0; i < sizeof io_cases / sizeof io_cases[0]; ++i) {
        const IoCase *test = &io_cases[i];
        for (size_t map = 0; map < sizeof absent / sizeof absent[0]; ++map)
            for (unsigned enabled = 0; enabled < 2; ++enabled)
                for (unsigned unmapped = 0; unmapped < 2; ++unmapped)
                    verify_absent_map(test, absent[map], enabled, unmapped, mode);
        verify_present_map_refusal(test, mode); verify_missing_gate(test, mode);
        verify_tss_fetch_priority(test, mode); verify_instruction_fetch_priority(test, mode);
        verify_kernel_io(test, mode); verify_short_tss_limit(test, mode); verify_tss_mmio_refusal(test, mode);
    }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    const char *profile = "diagnostic absent-map #GP";
#else
    const char *profile = "default refusal";
#endif
    printf("IN/OUT %s mode=%u cases=%u: precise IRET, no user port effects, present-map refusal, fetch priority, CPL0 PASS\n",
           profile, (unsigned)mode, io_checks - start);
}

int main(void) {
    verify_mode(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        verify_mode(SKR_X64_RUN_NATIVE);
    return 0;
}
