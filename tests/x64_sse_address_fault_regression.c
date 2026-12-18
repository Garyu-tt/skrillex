/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main existing_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

typedef struct AddressForm { uint8_t mandatory, opcode, width, rex_w, conversion; } AddressForm;
static const AddressForm address_forms[] = {
    {0,0x58,16,0,0}, {0xf3,0x58,4,0,0}, {0x66,0x2e,8,0,0}, {0xf3,0x53,4,0,0},
    {0xf3,0x2a,4,0,1}, {0xf2,0x2a,8,1,1}, {0xf3,0x2c,4,0,1}, {0xf2,0x2c,8,1,1},
    {0,0x5a,8,0,1}, {0x66,0x5a,16,0,1}
};
static size_t address_code(uint8_t code[15], unsigned form, unsigned base, uint8_t segment,
                            unsigned lock, unsigned address32) {
    const AddressForm *f = &address_forms[form]; size_t n = 0;
    if (lock) code[n++] = 0xf0;
    if (segment) code[n++] = segment;
    if (address32) code[n++] = 0x67;
    if (f->mandatory) code[n++] = f->mandatory;
    code[n++] = (uint8_t)(0x40 | (f->rex_w << 3) | (base >> 3));
    code[n++] = 0x0f; code[n++] = f->opcode;
    code[n++] = (uint8_t)((base & 7u) | ((base & 7u) == 5u ? 0x40 : 0));
    if ((base & 7u) == 4u) code[n++] = 0x24;
    if ((base & 7u) == 5u) code[n++] = 0;
    return n;
}

#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
static const unsigned address_bases[] = {2,4,5,12,13};
static const uint8_t address_prefixes[] = {0,0x26,0x2e,0x36,0x3e,0x64,0x65};
static unsigned native_cases, refusal_cases, recovery_cases, priority_cases;
static unsigned address_vector(unsigned base, uint8_t prefix) {
    return (base == 4 || base == 5) && prefix != 0x64 && prefix != 0x65 ? 12 : 13;
}
static void address_gates(Fixture *f) {
    install_fault_gates(f);
    memcpy(f->meta + IDT_OFFSET + 12 * 16, f->meta + IDT_OFFSET + 13 * 16, 16);
}
static SkrX64RunStatus address_run(Fixture *f, SkrX64SystemState *s, int gates,
                                   size_t budget, SkrX64RunMode mode, SkrX64RunResult *r) {
    SkrX64SystemConfig c = config(f, gates); c.idt.cs = s->cs; c.idt.ss = s->ss;
    return skr_x64_run_system(&f->machine, &f->paging, &c, CODE_VA, sizeof f->code,
                              s, budget, mode, r);
}
static SkrX64SystemState address_initial(unsigned cpl) {
    SkrX64SystemState s = initial(); s.fx.mxcsr = 0x1fbf;
    if (!cpl) { s.cs = KERNEL_CS; s.ss = KERNEL_SS; s.registers[4] = STACK_VA + PAGE - 16; }
    return s;
}
static void operand_unchanged(const Fixture *f, const SkrX64SystemState *s,
                               const SkrX64SystemState *before) {
    assert(!memcmp(&s->fx, &before->fx, sizeof s->fx));
    assert(!memcmp(&s->x87, &before->x87, sizeof s->x87) && s->cr2 == before->cr2);
    assert(!f->mmio_calls && !(leaf(f, DATA_VA) & (PTE_A | PTE_D)) &&
           !(leaf(f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
    for (unsigned i = 0; i < sizeof f->data; ++i) assert(f->data[i] == 0xa5);
}

#if defined(__x86_64__)
#include <asm/prctl.h>
#include <signal.h>
#include <setjmp.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
static sigjmp_buf address_jump;
static volatile sig_atomic_t address_trap;
static uint64_t native_error, native_rax;
static uint32_t native_mxcsr;
static uint8_t native_xmm[16];
static void address_signal(int signal, siginfo_t *info, void *context) {
    (void)info; const ucontext_t *u = context;
    if (signal != SIGSEGV && signal != SIGBUS && signal != SIGILL) _Exit(7);
    address_trap = (sig_atomic_t)u->uc_mcontext.gregs[REG_TRAPNO];
    native_error = (uint64_t)u->uc_mcontext.gregs[REG_ERR];
    native_rax = (uint64_t)u->uc_mcontext.gregs[REG_RAX];
    native_mxcsr = u->uc_mcontext.fpregs->mxcsr;
    const uint8_t *xmm = (const uint8_t *)&u->uc_mcontext.fpregs->_xmm[0];
    for (unsigned i = 0; i < 16; ++i) native_xmm[i] = xmm[i];
    siglongjmp(address_jump, 1);
}
static void native_address(unsigned form, unsigned base, uint8_t prefix,
                            unsigned misaligned, uint64_t fs, uint64_t gs) {
    uint8_t code[64] = {0x0f,0xae,0x16,0xf3,0x0f,0x6f,0x46,0x10,0x48,0xb8};
    const uint64_t sentinel = UINT64_C(0x1122334455667788);
    put64(code + 10, sentinel); size_t n = 18;
    code[n++] = (uint8_t)(0x48 | (base >> 3)); code[n++] = 0x89;
    code[n++] = (uint8_t)(0xf8 | (base & 7u)); /* mov rdi,base */
    n += address_code(code + n, form, base, prefix, 0, 0);
    code[n++] = 0x0f; code[n++] = 0x0b; /* A fault is mandatory, even if the probe unexpectedly returns. */
    void *memory = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED); memcpy(memory, code, n);
    assert(!mprotect(memory, 4096, PROT_READ | PROT_EXEC));
    void (*operation)(uint64_t, const void *); assert(sizeof operation == sizeof memory);
    memcpy(&operation, &memory, sizeof operation);
    _Alignas(16) uint32_t input[8] = {0x003f,0,0,0,0x7f812345,0x76543210,0x12345678,0x89abcdef};
    uint32_t saved; __asm__ volatile("stmxcsr %0" : "=m"(saved));
    const volatile uint64_t operand = UINT64_C(0x0100000000000000) + misaligned -
        (prefix == 0x64 ? fs : prefix == 0x65 ? gs : 0);
    address_trap = 0;
    if (!sigsetjmp(address_jump, 1)) operation(operand, input);
    __asm__ volatile("ldmxcsr %0" :: "m"(saved));
    const unsigned expected = address_forms[form].width == 16 && misaligned ? 13 : address_vector(base, prefix);
    if ((unsigned)address_trap != expected)
        fprintf(stderr, "native address form=%u base=%u prefix=%02x offset=%u trap=%d expected=%u\n",
                form, base, prefix, misaligned, address_trap, expected);
    assert((unsigned)address_trap == expected && !native_error);
    assert(native_rax == sentinel && native_mxcsr == input[0] && !memcmp(native_xmm, input + 4, 16));
    assert(!munmap(memory, 4096)); ++native_cases;
}
static void native_addresses(void) {
    uint64_t fs, gs; assert(!syscall(SYS_arch_prctl, ARCH_GET_FS, &fs));
    assert(!syscall(SYS_arch_prctl, ARCH_GET_GS, &gs));
    void *stack = malloc(65536); assert(stack);
    stack_t alternate = {.ss_sp = stack, .ss_size = 65536}, old_stack;
    assert(!sigaltstack(&alternate, &old_stack));
    struct sigaction action = {.sa_sigaction = address_signal, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    struct sigaction previous[3]; const int signals[] = {SIGSEGV,SIGBUS,SIGILL};
    sigemptyset(&action.sa_mask);
    for (unsigned i = 0; i < 3; ++i) assert(!sigaction(signals[i], &action, &previous[i]));
    for (unsigned form = 0; form < sizeof address_forms / sizeof *address_forms; ++form)
        for (unsigned b = 0; b < sizeof address_bases / sizeof *address_bases; ++b)
            for (unsigned p = 0; p < sizeof address_prefixes; ++p)
                for (unsigned offset = 0; offset < 2; ++offset)
                    native_address(form, address_bases[b], address_prefixes[p], offset, fs, gs);
    for (unsigned i = 0; i < 3; ++i) assert(!sigaction(signals[i], &previous[i], NULL));
    assert(!sigaltstack(&old_stack, NULL)); free(stack);
    printf("SSE address actual AMD64: %u canonical-priority/segment controls PASS\n", native_cases);
}
#endif

static void refusal(unsigned form, unsigned base, uint8_t prefix, unsigned offset,
                     unsigned cpl, SkrX64RunMode mode) {
    Fixture f; init(&f); SkrX64SystemState s = address_initial(cpl);
    s.segment_bases.fs = 0x1230; s.segment_bases.gs = 0x4560;
    s.registers[base] = UINT64_C(0x0000800000000000) + offset -
        (prefix == 0x64 ? s.segment_bases.fs : prefix == 0x65 ? s.segment_bases.gs : 0);
    uint8_t code[15]; size_t n = address_code(code, form, base, prefix, 0, 0);
    const SkrX64SystemInstruction d = skr_x64_decode_system(code, n, s.rip);
    assert(d.opcode == (address_forms[form].conversion ? SKR_X64_SYSTEM_SSE_CONVERT_MEMORY : SKR_X64_SYSTEM_SSE_FLOAT_MEMORY));
    SkrX64RunResult r; const uint64_t pc = s.rip;
    assert(address_run(&f, &s, 0, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED); /* Warm fetch A bits. */
    s.rip = pc; memcpy(f.code + (size_t)(pc - CODE_VA), code, n);
    const SkrX64SystemState before = s; const Fixture memory_before = f;
    const SkrX64RunStatus status = address_run(&f, &s, 0, 1, mode, &r);
    if (status != SKR_X64_RUN_INTERRUPT_FAULT)
        fprintf(stderr, "guest address form=%u base=%u prefix=%02x cpl=%u status=%s vector=%u\n",
                form, base, prefix, cpl, skr_x64_run_status_name(status), r.interrupt_vector);
    const unsigned expected = address_forms[form].width == 16 && offset ? 13 : address_vector(base, prefix);
    assert(status == SKR_X64_RUN_INTERRUPT_FAULT && r.interrupt_vector == expected);
    assert(r.interrupt_status == SKR_X64_INTERRUPT_IDT_LIMIT && !r.instructions && !r.exception_entries);
    assert(r.memory_width == address_forms[form].width && r.memory_address == UINT64_C(0x0000800000000000) + offset);
    unchanged(&s, &before); assert(s.rip == before.rip && s.cs == before.cs && s.ss == before.ss);
    operand_unchanged(&f, &s, &before); assert(!memcmp(&f, &memory_before, sizeof f)); ++refusal_cases;
}

static void recovery(unsigned form, unsigned base, uint8_t prefix, unsigned cpl, SkrX64RunMode mode) {
    Fixture f; init(&f); address_gates(&f); SkrX64SystemState s = address_initial(cpl);
    s.registers[base] = UINT64_C(0x0000800000000000);
    uint8_t code[15]; const size_t n = address_code(code, form, base, prefix, 0, 0);
    memcpy(f.code + (size_t)(s.rip - CODE_VA), code, n);
    const uint8_t handler[] = {0x90,0x48,0x83,0x44,0x24,0x08,(uint8_t)n,0x48,0x83,0xc4,0x08,0x48,0xcf};
    memcpy(f.code + HANDLER_OFFSET, handler, sizeof handler);
    const SkrX64SystemState before = s; SkrX64RunResult r;
    assert(address_run(&f, &s, 1, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == address_vector(base, prefix));
    assert(s.rip == CODE_VA + HANDLER_OFFSET + 1 && s.cs == KERNEL_CS && s.ss == (cpl ? 0 : KERNEL_SS));
    const uint64_t top = cpl ? STACK_VA + PAGE - 16 : before.registers[4];
    const uint64_t frame = (top & ~UINT64_C(15)) - 48;
    const uint64_t expected[] = {0,before.rip,before.cs,before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF,before.registers[4],before.ss};
    assert(s.registers[4] == frame);
    for (unsigned i = 0; i < 6; ++i) assert(get64(f.stack + (size_t)(frame - STACK_VA) + i * 8) == expected[i]);
    for (unsigned i = 0; i < 16; ++i) if (i != 4) assert(s.registers[i] == before.registers[i]);
    operand_unchanged(&f, &s, &before);
    assert(address_run(&f, &s, 1, 3, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 3 && r.interrupt_returns == 1 && !r.exception_entries);
    assert(s.rip == before.rip + n && s.cs == before.cs && s.ss == before.ss);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(s.rflags == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
    operand_unchanged(&f, &s, &before);
    assert(address_run(&f, &s, 1, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(s.rip == before.rip + n + 1 && s.rflags == before.rflags && !r.exception_entries);
    operand_unchanged(&f, &s, &before); ++recovery_cases;
}

static void priorities(SkrX64RunMode mode) {
    for (unsigned form = 0; form < sizeof address_forms / sizeof *address_forms; ++form)
        for (unsigned problem = 0; problem < 7; ++problem) {
        Fixture f; init(&f); address_gates(&f); SkrX64SystemState s = address_initial(3);
        s.registers[5] = UINT64_C(0x0000800000000001);
        unsigned vector = 12;
        if (problem == 0) { f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; vector = 7; }
        if (problem == 1) { f.paging.cr0_extra_flags |= SKR_X64_CR0_EM | SKR_X64_CR0_TS; vector = 6; }
        if (problem == 2) { f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR; f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; vector = 6; }
        if (problem == 3) { f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; vector = 6; }
        if (problem == 4) { s.registers[5] = UINT64_C(0x00007fffffffffff); } /* Full span crosses canonical boundary. */
        if (problem == 5) { s.registers[5] = UINT64_MAX - 1; vector = 0; } /* Existing wrapped-span refusal. */
        if (problem == 6) { s.registers[5] = UINT64_C(0xffff7fffffffffff); }
        if (problem >= 4 && problem != 5 && address_forms[form].width == 16) vector = 13;
        uint8_t code[15]; size_t n = address_code(code, form, 5, 0, problem == 3, 0);
        memcpy(f.code + (size_t)(s.rip - CODE_VA), code, n); const SkrX64SystemState before = s;
        SkrX64RunResult r; const SkrX64RunStatus status = address_run(&f, &s, 1, 1, mode, &r);
        if (vector) assert(status == SKR_X64_RUN_HALTED && r.interrupt_vector == vector && r.exception_entries == 1 && r.instructions == 1);
        else assert(status == SKR_X64_RUN_MEMORY_FAULT && !r.instructions && !r.exception_entries);
        operand_unchanged(&f, &s, &before); ++priority_cases;
    }
    /* Address32 must zero-extend the effective address before the canonical test. */
    for (unsigned form = 0; form < sizeof address_forms / sizeof *address_forms; ++form) {
        Fixture f; init(&f); SkrX64SystemState s = address_initial(3);
        s.registers[2] = UINT64_C(0xdeadbeef00000000) | DATA_VA; memset(f.data, 0, 16);
        uint8_t code[15]; size_t n = address_code(code, form, 2, 0, 0, 1);
        memcpy(f.code + (size_t)(s.rip - CODE_VA), code, n); SkrX64RunResult r;
        assert(address_run(&f, &s, 0, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && !r.exception_entries && r.memory_address == DATA_VA);
        assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A); ++priority_cases;
    }
}
static void guest_addresses(SkrX64RunMode mode) {
    for (unsigned form = 0; form < sizeof address_forms / sizeof *address_forms; ++form)
        for (unsigned b = 0; b < sizeof address_bases / sizeof *address_bases; ++b)
            for (unsigned p = 0; p < sizeof address_prefixes; ++p)
                for (unsigned offset = 0; offset < 2; ++offset)
                    for (unsigned cpl = 0; cpl <= 3; cpl += 3)
                        refusal(form, address_bases[b], address_prefixes[p], offset, cpl, mode);
    for (unsigned form = 0; form < sizeof address_forms / sizeof *address_forms; ++form)
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        recovery(form, 2, 0x36, cpl, mode); recovery(form, 5, 0x3e, cpl, mode);
        recovery(form, 5, 0x64, cpl, mode);
    }
    priorities(mode);
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
    setvbuf(stdout, NULL, _IONBF, 0);
#if defined(__x86_64__)
    native_addresses();
#endif
    guest_addresses(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        guest_addresses(SKR_X64_RUN_NATIVE);
    printf("SSE address faults: native=%u atomic=%u recovery=%u priority=%u PASS\n",
           native_cases, refusal_cases, recovery_cases, priority_cases);
#else
    for (unsigned form = 0; form < sizeof address_forms / sizeof *address_forms; ++form) {
        uint8_t code[15]; const size_t n = address_code(code, form, 5, 0, 0, 0);
        assert(skr_x64_decode_system(code, n, WITNESS_PC).opcode == SKR_X64_SYSTEM_NONE);
    }
    puts("SSE address default decoder refusals: PASS");
#endif
    return 0;
}
