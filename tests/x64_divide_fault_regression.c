/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the existing #DE path through a real paged IDT/GDT/TSS and
 * guest IRET. The AMD64 oracle deliberately executes faulting divisions. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main original_system_privilege_regression_main
#include "x64_system_privilege_regression.c"
#undef main

typedef struct DivideInput {
    unsigned bits, is_signed, fault;
    uint64_t low, high, divisor, quotient;
} DivideInput;

static unsigned guest_cases;

static DivideInput divide_input(unsigned bits, unsigned sample) {
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    DivideInput in = {.bits = bits, .fault = 1};
    switch (sample) {
    case 0: in.low = 19; break;                         /* DIV by zero. */
    case 1: in.low = 19; in.is_signed = 1; break;       /* IDIV by zero. */
    case 2: in.high = 1; in.divisor = 1; break;         /* Unsigned overflow. */
    case 3: /* Positive 2^(bits-1) does not fit the signed quotient. */
            in.low = sign; in.divisor = 1; in.is_signed = 1; break;
    case 4: /* Sign-extended minimum single-width value divided by -1. */
            in.low = sign; in.high = mask; in.divisor = mask; in.is_signed = 1; break;
    case 5: /* One below the signed minimum, divided by +1. */
            in.low = sign - 1; in.high = mask; in.divisor = 1; in.is_signed = 1; break;
    case 6: /* Minimum double-width dividend divided by -1, including 128 bits. */
            in.high = sign; in.divisor = mask; in.is_signed = 1; break;
    case 7: in.low = sign; in.high = mask; in.divisor = 1;
            in.is_signed = 1; in.fault = 0; in.quotient = sign; break;
    case 8: in.low = sign - 1; in.divisor = 1;
            in.is_signed = 1; in.fault = 0; in.quotient = sign - 1; break;
    case 9: in.low = mask; in.divisor = 1; in.fault = 0; in.quotient = mask; break;
    default: assert(0);
    }
    return in;
}

static void divide_registers(uint64_t *r, DivideInput in) {
    const uint64_t mask = UINT64_MAX >> (64 - in.bits);
    r[0] = (UINT64_C(0xbad0c0de98760000) & ~mask) | in.low;
    r[2] = (UINT64_C(0x12587a4be3c27b00) & ~mask) | in.high;
    r[1] = (UINT64_C(0xfedcba9876543200) & ~mask) | in.divisor;
    if (in.bits == 8) r[0] = (r[0] & ~UINT64_C(0xff00)) | (in.high << 8);
}

static void verify_quotient(const uint64_t *r, const uint64_t *before, DivideInput in) {
    const uint64_t preserve = in.bits == 8 || in.bits == 16 ? ~UINT64_C(0xffff) : 0;
    assert(r[0] == ((before[0] & preserve) | in.quotient));
    assert(r[2] == (in.bits == 8 ? before[2] : before[2] & preserve));
    assert(r[1] == before[1]);
}

static unsigned encode_divide(uint8_t *code, DivideInput in, unsigned memory) {
    unsigned n = 0;
    if (in.bits == 16) code[n++] = 0x66;
    if (in.bits == 64) code[n++] = 0x48;
    code[n++] = in.bits == 8 ? 0xf6 : 0xf7;
    code[n++] = (uint8_t)((memory ? 0x37 : 0xf1) | (in.is_signed ? 8 : 0));
    return n;
}

#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <stdlib.h>
#include <ucontext.h>

static volatile sig_atomic_t native_faults, native_bits, native_signed, native_memory;
static unsigned native_cases, native_fault_total;

static void native_de(int signal_number, siginfo_t *info, void *context) {
    (void)info;
    ucontext_t *uc = context;
    const uint8_t *pc = (const uint8_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    unsigned n = 0;
    if (signal_number != SIGFPE || uc->uc_mcontext.gregs[REG_TRAPNO] != 0 ||
        uc->uc_mcontext.gregs[REG_ERR]) _Exit(91);
    if (native_bits == 16 && pc[n++] != 0x66) _Exit(92);
    if (native_bits == 64 && pc[n++] != 0x48) _Exit(93);
    if (pc[n++] != (native_bits == 8 ? 0xf6 : 0xf7) ||
        pc[n++] != ((native_memory ? 0x37 : 0xf1) | (native_signed ? 8 : 0))) _Exit(94);
    ++native_faults;
    /* Skip exactly the faulting DIV/IDIV, preserving the signal frame's
     * accumulator pair and divisor for comparison after signal return. */
    uc->uc_mcontext.gregs[REG_RIP] += n;
}

static void verify_native_oracle(void) {
    struct sigaction action = {.sa_sigaction = native_de, .sa_flags = SA_SIGINFO}, previous;
    assert(!sigemptyset(&action.sa_mask));
    assert(!sigaction(SIGFPE, &action, &previous));
    for (unsigned bits = 8; bits <= 64; bits *= 2) {
        for (unsigned sample = 0; sample < 10; ++sample) {
            for (unsigned memory = 0; memory < 2; ++memory) {
                const DivideInput in = divide_input(bits, sample);
                uint64_t regs[3];
                divide_registers(regs, in);
                const uint64_t before[3] = {regs[0], regs[1], regs[2]};
                uint64_t a = regs[0], c = regs[1], d = regs[2];
                const uint64_t operand = in.divisor;
                native_bits = (sig_atomic_t)bits;
                native_signed = (sig_atomic_t)in.is_signed;
                native_memory = (sig_atomic_t)memory;
                native_faults = 0;
#define HOST_OP(name, reg) do { \
    if (memory) __asm__ volatile(name " (%%rdi)" : "+a"(a), "+c"(c), "+d"(d) \
                               : "D"(&operand) : "cc", "memory"); \
    else __asm__ volatile(name " " reg : "+a"(a), "+c"(c), "+d"(d) : : "cc"); \
} while (0)
#define HOST_WIDTH(width, suffix, reg) case width: \
    if (in.is_signed) { HOST_OP("idiv" suffix, reg); } \
    else { HOST_OP("div" suffix, reg); } \
    break
                switch (bits) {
                HOST_WIDTH(8, "b", "%%cl");
                HOST_WIDTH(16, "w", "%%cx");
                HOST_WIDTH(32, "l", "%%ecx");
                HOST_WIDTH(64, "q", "%%rcx");
                default: assert(0);
                }
#undef HOST_WIDTH
#undef HOST_OP
                regs[0] = a; regs[1] = c; regs[2] = d;
                assert(native_faults == (sig_atomic_t)in.fault);
                native_fault_total += (unsigned)native_faults;
                if (in.fault) assert(!memcmp(regs, before, sizeof regs));
                else verify_quotient(regs, before, in);
                assert(operand == in.divisor);
                ++native_cases;
            }
        }
    }
    assert(!sigaction(SIGFPE, &previous, NULL));
    printf("Native AMD64 DIV/IDIV oracle: cases=%u faults=%u vector=0 error=0 preserved operands PASS\n",
           native_cases, native_fault_total);
}
#else
static void verify_native_oracle(void) { }
#endif

#define DIVIDE_CR2 UINT64_C(0x123456789abc)

static SkrX64SystemState divide_state(unsigned cpl, unsigned enabled, DivideInput in) {
    SkrX64SystemState s = {
        .rip = cpl ? USER_CODE_VA : KERNEL_CODE_VA + SOURCE_PROGRAM_OFFSET,
        .rflags = (USER_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF) |
                  (enabled ? SKR_X64_INTERRUPT_RFLAGS_IF : 0),
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS : KERNEL_CS, .ss = cpl ? USER_SS : KERNEL_SS,
        .segments_loaded = 1, .cr2 = DIVIDE_CR2
    };
    for (unsigned r = 0; r < 16; ++r) s.registers[r] = UINT64_C(0xabc0000000000000) | r;
    divide_registers(s.registers, in);
    s.registers[4] = cpl ? USER_STACK_VA + USER_STACK_OFFSET :
                           KERNEL_STACK_VA + KERNEL_STACK_OFFSET;
    s.registers[7] = USER_DATA_VA + DATA_OFFSET;
    s.registers[10] = cpl ? USER_CODE_VA + USER_RESUME_OFFSET :
                            KERNEL_CODE_VA + SOURCE_NOP_OFFSET;
    return s;
}

static unsigned prepare_divide(Fixture *f, unsigned cpl, DivideInput in, unsigned memory) {
    init_fixture(f);
    uint8_t *code = cpl ? f->user : f->kernel + SOURCE_PROGRAM_OFFSET;
    const unsigned length = encode_divide(code, in, memory);
    write64(&f->machine, USER_DATA_PA + DATA_OFFSET, in.divisor);
    /* NOP; MOV [RSP],R10; IRETQ. Preserve the operands and skip the
     * fault in the saved frame, as a guest exception handler may do. */
    const uint8_t handler[] = {0x90, 0x4c, 0x89, 0x14, 0x24, 0x48, 0xcf};
    memcpy(f->kernel + SOURCE_HANDLER_OFFSET, handler, sizeof handler);
    install_gate(&f->machine, 0, KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET);
    return length;
}

static void verify_delivery(unsigned cpl, unsigned enabled, DivideInput in, unsigned memory,
                            unsigned unmapped_user_stack, SkrX64RunMode mode) {
    Fixture f;
    const unsigned length = prepare_divide(&f, cpl, in, memory);
    if (unmapped_user_stack) write64(&f.machine, leaf_address(USER_STACK_VA), 0);
    SkrX64SystemState s = divide_state(cpl, enabled, in), before = s;
    uint8_t user_stack_before[PAGE_SIZE];
    memcpy(user_stack_before, f.user_stack, sizeof user_stack_before);
    set_stack_guards(&f, IRQ_FRAME_OFFSET, IRQ_FRAME_SIZE);
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && !r.interrupt_entries && !r.mmio_accesses);
    assert(s.cr2 == DIVIDE_CR2 && !s.halted && !s.interrupt_shadow && !s.page_fault_active);
    if (in.fault) {
        /* Only the handler NOP retires; the faulting instruction does not. */
        assert(r.exception_entries == 1 && r.interrupt_vector == 0 &&
               r.interrupt_status == SKR_X64_INTERRUPT_OK);
        assert(s.rip == KERNEL_CODE_VA + SOURCE_HANDLER_OFFSET + 1);
        assert(s.cs == KERNEL_CS && s.ss == (cpl ? 0 : KERNEL_SS));
        assert(s.rflags == (before.rflags & ~SKR_X64_INTERRUPT_RFLAGS_IF));
        assert(s.defined_flags == before.defined_flags);
        assert(s.registers[4] == KERNEL_STACK_VA + IRQ_FRAME_OFFSET);
        for (unsigned reg = 0; reg < 16; ++reg)
            if (reg != 4) assert(s.registers[reg] == before.registers[reg]);
        const uint64_t frame[] = {before.rip, before.cs,
            before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF, before.registers[4], before.ss};
        verify_frame(&f, IRQ_FRAME_OFFSET, frame, sizeof frame / sizeof frame[0]);
        assert(run(&f, &s, 2, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 2 && r.interrupt_returns == 1 && !r.exception_entries);
        assert(s.rip == before.registers[10] && s.cs == before.cs && s.ss == before.ss);
        assert(s.rflags == (before.rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(s.defined_flags == before.defined_flags && s.cr2 == before.cr2);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers));
        assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && !r.exception_entries && s.rflags == before.rflags);
        if (cpl) assert(s.registers[9] == RESUME_MARK);
        else assert(s.rip == before.registers[10] + 1);
    } else {
        assert(!r.exception_entries && s.rip == before.rip + length);
        verify_quotient(s.registers, before.registers, in);
        assert(s.cs == before.cs && s.ss == before.ss && s.registers[4] == before.registers[4]);
    }
    assert(!memcmp(user_stack_before, f.user_stack, sizeof user_stack_before));
    assert(read64(&f.machine, USER_DATA_PA + DATA_OFFSET) == in.divisor);
    if (unmapped_user_stack) assert(!read64(&f.machine, leaf_address(USER_STACK_VA)));
    ++guest_cases;
}

static void verify_atomic_refusal(unsigned cpl, DivideInput in, SkrX64RunMode mode) {
    Fixture f;
    prepare_divide(&f, cpl, in, 0);
    write64(&f.machine, IDT_PA, 0);
    SkrX64SystemState s = divide_state(cpl, 1, in), before = s;
    SkrX64MmuResult fetch;
    assert(skr_x64_mmu_touch(&f.machine, &paging, s.rip,
                            SKR_X64_MMU_EXECUTE, cpl, &fetch) == SKR_X64_MMU_OK);
    uint8_t stack[PAGE_SIZE], gdt[PAGE_SIZE], tables[sizeof f.tables];
    memcpy(stack, f.kernel_stack, sizeof stack);
    memcpy(gdt, f.gdt, sizeof gdt);
    memcpy(tables, f.tables, sizeof tables);
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!r.instructions && !r.exception_entries && r.interrupt_vector == 0 &&
           r.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(s.rip == before.rip && s.rflags == before.rflags && s.cr2 == before.cr2);
    assert(s.defined_flags == before.defined_flags && s.cs == before.cs && s.ss == before.ss);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(!memcmp(stack, f.kernel_stack, sizeof stack));
    assert(!memcmp(gdt, f.gdt, sizeof gdt));
    assert(!memcmp(tables, f.tables, sizeof tables));
    ++guest_cases;
}

static void verify_memory_priority(unsigned cpl, DivideInput in, SkrX64RunMode mode) {
    Fixture f;
    prepare_divide(&f, cpl, in, 1);
    write64(&f.machine, leaf_address(USER_DATA_VA), 0);
    SkrX64SystemState s = divide_state(cpl, 1, in), before = s;
    SkrX64RunResult r;
    assert(run(&f, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && r.exception_entries == 1 && r.interrupt_vector == 14);
    assert(s.cr2 == before.registers[7] && s.rip == KERNEL_CODE_VA + PF_HANDLER_OFFSET + 4);
    assert(s.registers[0] == before.registers[0] && s.registers[1] == before.registers[1] &&
           s.registers[2] == before.registers[2]);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET + 8) == before.rip);
    assert(read64(&f.machine, KERNEL_STACK_PA + PF_FRAME_OFFSET) == (cpl ? SKR_X64_MMU_PF_USER : 0));
    ++guest_cases;
}

static void verify_mode(SkrX64RunMode mode) {
    const unsigned start = guest_cases;
    for (unsigned bits = 8; bits <= 64; bits *= 2) {
        for (unsigned sample = 0; sample < 10; ++sample) {
            const DivideInput in = divide_input(bits, sample);
            for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
                for (unsigned memory = 0; memory < 2; ++memory)
                    for (unsigned enabled = 0; enabled < 2; ++enabled)
                        for (unsigned unmapped = 0; unmapped <= (cpl ? 1u : 0u); ++unmapped)
                            verify_delivery(cpl, enabled, in, memory, unmapped, mode);
                if (in.fault) verify_atomic_refusal(cpl, in, mode);
                if (sample == 1 || sample == 4) verify_memory_priority(cpl, in, mode);
            }
        }
    }
    printf("DIV/IDIV #DE mode=%u cases=%u: CPL0/CPL3 TSS IRET, precise frame, unchanged operands, PF priority PASS\n",
           (unsigned)mode, guest_cases - start);
}

int main(void) {
    verify_native_oracle();
    verify_mode(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        verify_mode(SKR_X64_RUN_NATIVE);
    return 0;
}
