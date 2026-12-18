/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main existing_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "skrillex/x86_softfloat.h"
#include <math.h>
#include <stdlib.h>

static size_t approximation_code(uint8_t code[15], unsigned square, unsigned scalar,
                                 unsigned destination, unsigned source, unsigned memory, unsigned rex_w) {
    size_t n = 0;
    if (scalar) code[n++] = 0xf3;
    code[n++] = (uint8_t)(0x40u | rex_w * 8u | (destination >> 3) * 4u | (source >> 3));
    code[n++] = 0x0f; code[n++] = square ? 0x52 : 0x53;
    code[n++] = (uint8_t)((memory ? 0 : 0xc0) | (destination & 7u) * 8u | (source & 7u));
    return n;
}

#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
static uint64_t hardware_cases, api_cases, guest_cases, fault_cases;
static long double max_native_error, max_backend_error;
static uint32_t bits32(const void *p) { uint32_t x; memcpy(&x, p, 4); return x; }
static long double real32(uint32_t x) { float f; memcpy(&f, &x, 4); return (long double)f; }
static SkrX86FloatOperation operation(unsigned square) {
    return square ? SKR_X86_FLOAT_RECIPROCAL_SQRT : SKR_X86_FLOAT_RECIPROCAL;
}

static void contract(uint32_t input, uint32_t output, unsigned square, int native) {
    const uint32_t magnitude = input & 0x7fffffffu, sign = input & 0x80000000u;
    if (magnitude > 0x7f800000u) { assert(output == (input | 0x00400000u)); return; }
    if (magnitude < 0x00800000u) { assert(output == (sign | 0x7f800000u)); return; }
    if (square && sign) { assert(output == 0xffc00000u); return; }
    if (magnitude == 0x7f800000u) { assert(output == sign); return; }
    /* A native reciprocal can flush in the explicitly implementation-dependent
     * transition interval. Do not equate that vendor choice with exact RN. */
    if (output == sign) {
        assert(!square && magnitude >= 0x7e7fe800u);
        if (!native) assert(magnitude > 0x7e800000u);
        return;
    }
    assert((output & 0x80000000u) == sign);
    assert((output & 0x7f800000u) && (output & 0x7f800000u) != 0x7f800000u);
    const long double x = real32(input);
    const long double exact = square ? 1.0L / sqrtl(x) : 1.0L / x;
    const long double error = fabsl((real32(output) - exact) / exact);
    assert(error <= 0x1.8p-12L);
    if (native) { if (error > max_native_error) max_native_error = error; }
    else {
        assert(error <= 0x1.00001p-23L);
        if (error > max_backend_error) max_backend_error = error;
    }
}

static uint32_t backend(unsigned square, uint32_t input, uint32_t control) {
    SkrX86FloatResult masked = {0, 9}, unmasked = {0, 9};
    assert(skr_x86_float32_masked(operation(square), input, 0xdeadbeef, control, &masked) == SKR_X86_FLOAT_OK);
    assert(skr_x86_float32_mxcsr(operation(square), input, 0x12345678, control, &unmasked) == SKR_X86_FLOAT_OK);
    assert(masked.bits == unmasked.bits && !masked.exceptions && !unmasked.exceptions);
    contract(input, (uint32_t)masked.bits, square, 0); ++api_cases;
    return (uint32_t)masked.bits;
}

#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>
typedef struct Hardware { uint32_t words[4], mxcsr; } Hardware;
#define NATIVE_APPROX(insn) do { \
    if (memory) { \
        __asm__ volatile("stmxcsr %[saved]; ldmxcsr %[control]; movdqu %[left],%%xmm0; " \
            insn " (%[right]),%%xmm0; movdqu %%xmm0,%[out]; stmxcsr %[after]; ldmxcsr %[saved]" \
            : [saved] "=m"(saved), [out] "=m"(out.words), [after] "=m"(out.mxcsr) \
            : [control] "m"(control), [left] "m"(*(const uint32_t (*)[4])left), [right] "r"(right) \
            : "xmm0", "memory"); \
    } else { \
        __asm__ volatile("stmxcsr %[saved]; ldmxcsr %[control]; movdqu %[left],%%xmm0; movdqu %[right],%%xmm1; " \
            insn " %%xmm1,%%xmm0; movdqu %%xmm0,%[out]; stmxcsr %[after]; ldmxcsr %[saved]" \
            : [saved] "=m"(saved), [out] "=m"(out.words), [after] "=m"(out.mxcsr) \
            : [control] "m"(control), [left] "m"(*(const uint32_t (*)[4])left), [right] "m"(*(const uint32_t (*)[4])right) \
            : "xmm0", "xmm1", "memory"); \
    } \
} while (0)
static Hardware hardware(unsigned square, unsigned scalar, const uint32_t left[4],
                         const uint32_t right[4], uint32_t control, unsigned memory) {
    uint32_t saved; Hardware out;
    switch (square * 2 + scalar) {
    case 0: NATIVE_APPROX("rcpps"); break;
    case 1: NATIVE_APPROX("rcpss"); break;
    case 2: NATIVE_APPROX("rsqrtps"); break;
    case 3: NATIVE_APPROX("rsqrtss"); break;
    default: abort();
    }
    assert(out.mxcsr == control);
    for (unsigned i = 0; i < (scalar ? 1u : 4u); ++i) contract(right[i], out.words[i], square, 1);
    if (scalar) assert(!memcmp(out.words + 1, left + 1, 12));
    ++hardware_cases; return out;
}

static sigjmp_buf native_jump;
static volatile sig_atomic_t native_trap;
static Hardware native_fault_state;
static void native_fault(int signal, siginfo_t *info, void *context) {
    (void)info;
    ucontext_t *u = context;
    if (signal != SIGSEGV && signal != SIGILL) _Exit(4);
    native_trap = (sig_atomic_t)u->uc_mcontext.gregs[REG_TRAPNO];
    native_fault_state.mxcsr = u->uc_mcontext.fpregs->mxcsr;
    const uint8_t *from = (const uint8_t *)&u->uc_mcontext.fpregs->_xmm[0];
    uint8_t *to = (uint8_t *)native_fault_state.words;
    for (unsigned i = 0; i < 16; ++i) to[i] = from[i];
    siglongjmp(native_jump, 1);
}
#define NATIVE_MEMORY(insn) __asm__ volatile( \
    "ldmxcsr %[control]; movdqu %[left],%%xmm0; " insn " (%[right]),%%xmm0; " \
    "movdqu %%xmm0,%[out]; stmxcsr %[after]" \
    : [out] "=m"(native_fault_state.words), [after] "=m"(native_fault_state.mxcsr) \
    : [control] "m"(control), [left] "m"(*(const uint32_t (*)[4])left), [right] "r"(right) \
    : "xmm0", "memory")
static unsigned native_memory(unsigned form, const uint32_t left[4], const void *right) {
    const uint32_t control = 0x003f; uint32_t saved;
    __asm__ volatile("stmxcsr %0" : "=m"(saved));
    native_trap = 0;
    if (!sigsetjmp(native_jump, 1)) switch (form) {
    case 0: NATIVE_MEMORY("rcpps"); break;
    case 1: NATIVE_MEMORY("rcpss"); break;
    case 2: NATIVE_MEMORY("rsqrtps"); break;
    case 3: NATIVE_MEMORY("rsqrtss"); break;
    case 4: NATIVE_MEMORY(".byte 0xf0; rcpps"); break;
    case 5: NATIVE_MEMORY(".byte 0xf0; rcpss"); break;
    case 6: NATIVE_MEMORY(".byte 0xf0; rsqrtps"); break;
    case 7: NATIVE_MEMORY(".byte 0xf0; rsqrtss"); break;
    default: abort();
    }
    __asm__ volatile("ldmxcsr %0" :: "m"(saved));
    assert(native_fault_state.mxcsr == control);
    if (native_trap) assert(!memcmp(native_fault_state.words, left, 16));
    else if (form & 1u) assert(!memcmp(native_fault_state.words + 1, left + 1, 12));
    return (unsigned)native_trap;
}
static void native_memory_controls(void) {
    const long pagesize = sysconf(_SC_PAGESIZE); assert(pagesize >= 4096);
    const size_t page = (size_t)pagesize;
    uint8_t *memory = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED); memset(memory, 0x3f, page);
    assert(!mprotect(memory + page, page, PROT_NONE));
    struct sigaction action = {.sa_sigaction = native_fault, .sa_flags = SA_SIGINFO}, old_segv, old_ill;
    sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGSEGV, &action, &old_segv) && !sigaction(SIGILL, &action, &old_ill));
    const uint32_t left[4] = {0x11223344,0x55667788,0x99aabbcc,0xddeeff00};
    for (unsigned form = 0; form < 4; ++form) for (unsigned problem = 0; problem < 6; ++problem) {
        const unsigned scalar = form & 1u;
        const void *address = memory + page - (scalar ? 4 : 16); unsigned expected = 0;
        if (problem == 1) { address = memory + 1; expected = scalar ? 0 : 13; }
        if (problem == 2) { address = memory + page; expected = 14; }
        if (problem == 3) { address = memory + page - 2; expected = scalar ? 14 : 13; }
        if (problem == 4) { address = memory + page; expected = 6; }
        if (problem == 5) { address = (const void *)(uintptr_t)UINT64_C(0x0100000000000000); expected = 13; }
        assert(native_memory(form + (problem == 4 ? 4 : 0), left, address) == expected);
        if (!expected) for (unsigned lane = 0; lane < (scalar ? 1u : 4u); ++lane)
            contract(bits32((const uint8_t *)address + lane * 4), native_fault_state.words[lane], form >> 1, 1);
        ++hardware_cases;
    }
    assert(!sigaction(SIGSEGV, &old_segv, NULL) && !sigaction(SIGILL, &old_ill, NULL));
    assert(!munmap(memory, page * 2));
}
#endif

static void guest(SkrX64RunMode mode, unsigned square, unsigned scalar, const uint32_t inputs[4],
                  uint32_t control, unsigned destination, unsigned source, unsigned memory, unsigned rex_w) {
    Fixture f; init(&f); SkrX64SystemState s = initial();
    s.fx.mxcsr = control;
    if (memory) { s.registers[source] = DATA_VA; memcpy(f.data, inputs, 16); }
    else memcpy(s.fx.xmm[source], inputs, 16);
    const SkrX64SystemState before = s;
    uint8_t expected[16]; memcpy(expected, s.fx.xmm[destination], 16);
    for (unsigned i = 0; i < (scalar ? 1u : 4u); ++i) {
        uint32_t value = backend(square, inputs[i], control); memcpy(expected + i * 4, &value, 4);
    }
    uint8_t code[15]; const size_t n = approximation_code(code, square, scalar, destination, source, memory, rex_w);
    const SkrX64SystemInstruction decoded = skr_x64_decode_system(code, n, s.rip);
    assert(decoded.opcode == (memory ? SKR_X64_SYSTEM_SSE_FLOAT_MEMORY : SKR_X64_SYSTEM_SSE_FLOAT_REGISTER));
    assert(decoded.length == n && decoded.width == 4);
    SkrX64RunResult r; assert(run(&f, &s, code, n, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && !r.exception_entries && !r.mmio_accesses);
    assert(s.rip == before.rip + n && s.rflags == before.rflags);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers));
    assert(!memcmp(s.fx.xmm[destination], expected, 16));
    struct SkrX64DiagnosticFx expected_fx = before.fx; memcpy(expected_fx.xmm[destination], expected, 16);
    assert(!memcmp(&s.fx, &expected_fx, sizeof s.fx));
    assert(!memcmp(&s.x87, &before.x87, sizeof s.x87));
    if (memory) assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A && !memcmp(f.data, inputs, 16));
    else assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
    ++guest_cases;
}

static const uint32_t edges[] = {
    0,0x80000000,1,0x80000001,0x007fffff,0x807fffff,0x00800000,0x80800000,
    0x00800001,0x80800001,0x3f800000,0xbf800000,0x3f800001,0x3f7fffff,
    0x40000000,0x40800000,0xc0800000,0x7e7fe7ff,0x7e7fe800,0x7e7fe801,
    0x7e7fffff,0x7e800000,0x7e800001,0x7e800c00,0x7e800c01,0x7e800c02,
    0xfe7fffff,0xfe800000,0xfe800001,0x7f7fffff,0xff7fffff,
    0x7f800000,0xff800000,0x7f800001,0xff800001,0x7fbfffff,0xffbfffff,
    0x7fc00000,0xffc00000,0x7fc12345,0xffc12345,0x7fffffff,0xffffffff
};
static uint32_t random32(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static void numbers(SkrX64RunMode mode, int with_hardware) {
    uint32_t corpus[4096]; size_t count = 0;
    for (size_t i = 0; i < sizeof edges / sizeof *edges; ++i) corpus[count++] = edges[i];
    const uint32_t mantissas[] = {0,0x400000,0x7fffff};
    for (unsigned e = 1; e < 255; ++e) for (unsigned m = 0; m < 3; ++m)
        for (unsigned sign = 0; sign < 2; ++sign) corpus[count++] = sign * 0x80000000u | e << 23 | mantissas[m];
    uint32_t seed = 0x2160cafe;
    for (unsigned i = 0; i < 1024; ++i) corpus[count++] = random32(&seed);
    while (count % 4) corpus[count++] = 0x3f800000;
    assert(count <= sizeof corpus / sizeof *corpus);
    for (size_t at = 0; at < count; at += 4) {
        _Alignas(16) uint32_t input[4]; memcpy(input, corpus + at, 16);
        const uint32_t control = 0x1fbfu | ((at / 4) & 3u) << 13 |
            (((at / 16) & 1u) << 6) | (((at / 32) & 1u) << 15);
        for (unsigned square = 0; square < 2; ++square) for (unsigned scalar = 0; scalar < 2; ++scalar) {
#if defined(__x86_64__)
            if (with_hardware) {
                const uint32_t left[4] = {0xdeadbeef,0x7f812345,0x12345678,0x87654321};
                hardware(square, scalar, left, input, control, (unsigned)(at / 4) & 1u);
            }
#else
            (void)with_hardware;
#endif
            guest(mode, square, scalar, input, control, (unsigned)(at / 4) & 15u,
                  (unsigned)(at / 16) & 1u ? 10 : 9, (unsigned)(at / 4) & 1u, (unsigned)(at / 8) & 1u);
        }
    }
}

static void controls(SkrX64RunMode mode, int with_hardware) {
    for (unsigned masks = 0; masks < 64; ++masks) for (unsigned rc = 0; rc < 4; ++rc)
        for (unsigned daz = 0; daz < 2; ++daz) for (unsigned ftz = 0; ftz < 2; ++ftz)
            for (unsigned sticky = 0; sticky < 2; ++sticky) {
        const uint32_t control = masks << 7 | rc << 13 | daz << 6 | ftz << 15 | (sticky ? 0x3fu : 0);
        _Alignas(16) uint32_t input[4] = {0x7f812345,0x80000001,0x80000000,0xc0800000};
        if (sticky) { input[1] = 0x3f812345; input[3] = 0x7e800000; }
        for (unsigned square = 0; square < 2; ++square) for (unsigned scalar = 0; scalar < 2; ++scalar) {
#if defined(__x86_64__)
            if (with_hardware) {
                const uint32_t left[4] = {0x11223344,0x7f812345,0x55667788,0x99aabbcc};
                hardware(square, scalar, left, input, control, masks & 1u);
            }
#else
            (void)with_hardware;
#endif
            guest(mode, square, scalar, input, control, 0, masks & 1u ? 2 : 1, masks & 1u, rc & 1u);
        }
    }
    const uint32_t input[4] = {0x40000000,0xbf800000,0x7f812345,0x80000001};
    for (unsigned square = 0; square < 2; ++square) for (unsigned scalar = 0; scalar < 2; ++scalar)
        for (unsigned d = 0; d < 16; ++d) for (unsigned s = 0; s < 16; ++s)
            guest(mode, square, scalar, input, 0x003f, d, s, 0, (d ^ s) & 1u);
    for (unsigned square = 0; square < 2; ++square) {
        SkrX86FloatResult out = {0xfeed,0xbeef}, before = out;
        assert(skr_x86_float32_mxcsr(operation(square), 0, 0, 0x10000, &out) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        assert(!memcmp(&out, &before, sizeof out));
        assert(skr_x86_float32_masked(operation(square), 0, 0, 0, NULL) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        assert(skr_x86_float64_mxcsr(operation(square), 0, 0, 0x1f80, &out) == SKR_X86_FLOAT_INVALID_ARGUMENT);
        assert(!memcmp(&out, &before, sizeof out));
    }
}

static void memory_controls(SkrX64RunMode mode) {
    for (unsigned square = 0; square < 2; ++square) for (unsigned scalar = 0; scalar < 2; ++scalar)
        for (unsigned addressing = 0; addressing < 6; ++addressing) {
        Fixture f; init(&f); SkrX64SystemState s = initial(); s.fx.mxcsr = 0;
        uint8_t code[15]; size_t n = 0, offset = scalar ? PAGE - 4 : PAGE - 16;
        const uint32_t input[4] = {0x40000000,0x7f812345,0x80000000,0xbf800000};
        if (addressing == 0) code[n++] = 0x64;
        if (addressing == 1) code[n++] = 0x65;
        if (addressing == 2) code[n++] = 0x67;
        if (addressing == 3) { code[n++] = 0x44; if (scalar) code[n++] = 0xf3; else code[n++] = 0x3e; }
        if (scalar) code[n++] = 0xf3;
        code[n++] = 0x0f; code[n++] = square ? 0x52 : 0x53;
        if (addressing == 4) {
            code[n++] = 0x05;
            const uint32_t displacement = (uint32_t)(DATA_VA + offset - (s.rip + n + 4));
            memcpy(code + n, &displacement, 4); n += 4;
        } else if (addressing == 5) {
            code[n++] = 0x44; code[n++] = 0x8a; code[n++] = 7;
            s.registers[2] = DATA_VA + offset - 7 - 12; s.registers[1] = 3;
        } else {
            code[n++] = 0x02; s.registers[2] = DATA_VA + offset;
            if (addressing < 2) {
                if (!addressing) s.segment_bases.fs = DATA_VA; else s.segment_bases.gs = DATA_VA;
                s.registers[2] = offset;
            }
            if (addressing == 2) s.registers[2] |= UINT64_C(0xaabbccdd00000000);
        }
        memcpy(f.data + offset, input, scalar ? 4 : 16); pte(&f, DATA_VA + PAGE, 0);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, code, n, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && r.memory_width == (scalar ? 4 : 16) && r.memory_address == DATA_VA + offset);
        assert(s.fx.mxcsr == before.fx.mxcsr && !memcmp(s.fx.xmm[0] + (scalar ? 4 : 16), before.fx.xmm[0] + (scalar ? 4 : 16), scalar ? 12 : 0));
        for (unsigned i = 0; i < (scalar ? 1u : 4u); ++i) assert(bits32(s.fx.xmm[0] + i * 4) == backend(square, input[i], 0));
        assert((leaf(&f, DATA_VA) & (PTE_A | PTE_D)) == PTE_A && !leaf(&f, DATA_VA + PAGE));
        ++guest_cases;
    }
    for (unsigned square = 0; square < 2; ++square) for (unsigned scalar = 0; scalar < 2; ++scalar)
        for (unsigned problem = 0; problem < 9; ++problem) {
        Fixture f; init(&f); install_fault_gates(&f); SkrX64SystemState s = initial();
        s.fx.mxcsr = 0x003f; s.registers[2] = DATA_VA;
        uint8_t code[15]; size_t n = approximation_code(code, square, scalar, 0, 2, 1, 0);
        unsigned vector = 0;
        if (problem == 0) { f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; pte(&f, DATA_VA, 0); vector = 7; }
        if (problem == 1) { f.paging.cr0_extra_flags |= SKR_X64_CR0_EM | SKR_X64_CR0_TS; vector = 6; }
        if (problem == 2) { f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR; f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; vector = 6; }
        if (problem == 3) { memmove(code + 1, code, n++); code[0] = 0xf0; f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; vector = 6; }
        if (problem == 4) { pte(&f, DATA_VA, 0); vector = 14; }
        if (problem == 5) { pte(&f, DATA_VA, MMIO_PA | PTE_P | PTE_U | PTE_NX); }
        /* Existing shared SSE_FLOAT noncanonical handling is fail-closed,
         * not delivered #GP. Retain that limit explicitly; native below
         * establishes the architectural result instead of hiding the gap. */
        if (problem == 6) { s.registers[2] = UINT64_C(0x0000800000000000); }
        if (problem == 7) {
            s.registers[2] += scalar ? PAGE - 2 : 1; pte(&f, DATA_VA + PAGE, 0);
            vector = scalar ? 14 : 13;
        }
        if (problem == 8) { s.registers[2] += 1; pte(&f, DATA_VA, 0); f.paging.cr0_extra_flags |= SKR_X64_CR0_TS; vector = 7; }
        const SkrX64SystemState before = s; SkrX64RunResult r;
        SkrX64RunStatus status = run(&f, &s, code, n, 1, mode, &r);
        assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED && !r.mmio_accesses && !f.mmio_calls);
        if (vector == 6 || vector == 7 || vector == 13) {
            if (status != SKR_X64_RUN_HALTED || r.interrupt_vector != vector || r.exception_entries != 1 || r.instructions != 1)
                fprintf(stderr, "approx fault square=%u scalar=%u problem=%u status=%s vector=%u entries=%"PRIu64" retired=%"PRIu64" rip=%"PRIx64"\n",
                    square, scalar, problem, skr_x64_run_status_name(status), r.interrupt_vector, r.exception_entries, r.instructions, s.rip);
            assert(status == SKR_X64_RUN_HALTED && r.interrupt_vector == vector && r.exception_entries == 1 && r.instructions == 1);
            const size_t frame = PAGE - 16 - 5 * 8 - (vector == 13 ? 8 : 0);
            assert(get64(f.stack + frame + (vector == 13 ? 8 : 0)) == before.rip);
            if (vector == 13) assert(get64(f.stack + frame) == 0);
        } else {
            assert(!r.instructions && !r.exception_entries);
            if (vector == 14) assert(r.interrupt_vector == 14);
            if (problem == 6) assert(status == SKR_X64_RUN_MEMORY_FAULT &&
                r.memory_status == SKR_MACHINE_RANGE && r.memory_address == before.registers[2] && s.rip == before.rip);
        }
        assert(!memcmp(&s.fx, &before.fx, sizeof s.fx) && !memcmp(&s.x87, &before.x87, sizeof s.x87));
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && !(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        if (vector != 14) assert(s.cr2 == before.cr2);
        ++fault_cases;
    }
    for (unsigned square = 0; square < 2; ++square) for (unsigned prefix = 0; prefix < 2; ++prefix) {
        const uint8_t invalid[] = {prefix ? 0xf2 : 0x66, 0x0f, square ? 0x52 : 0x53, 0xc1};
        assert(skr_x64_decode_system(invalid, sizeof invalid, WITNESS_PC).opcode == SKR_X64_SYSTEM_NONE);
    }
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
#if defined(__x86_64__)
    _Alignas(16) uint8_t fx[512]; __asm__ volatile("fxsave64 %0" : "=m"(fx));
    assert(bits32(fx + 28) & 0x40u);
    native_memory_controls();
#endif
    numbers(SKR_X64_RUN_REFERENCE, 1); controls(SKR_X64_RUN_REFERENCE, 1); memory_controls(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        numbers(SKR_X64_RUN_NATIVE, 0); controls(SKR_X64_RUN_NATIVE, 0); memory_controls(SKR_X64_RUN_NATIVE);
    }
    printf("Legacy RCP/RSQRT: hardware=%"PRIu64" API=%"PRIu64" guest=%"PRIu64" faults=%"PRIu64" PASS\n",
           hardware_cases, api_cases, guest_cases, fault_cases);
    printf("Relative-error maxima native=%.12Lg backend=%.12Lg; architectural bound=0.0003662109375\n",
           max_native_error, max_backend_error);
#else
    for (unsigned square = 0; square < 2; ++square) for (unsigned scalar = 0; scalar < 2; ++scalar)
        for (unsigned memory = 0; memory < 2; ++memory) {
        uint8_t code[15]; size_t n = approximation_code(code, square, scalar, 0, 1, memory, 0);
        assert(skr_x64_decode_system(code, n, WITNESS_PC).opcode == SKR_X64_SYSTEM_NONE);
    }
    puts("Legacy RCP/RSQRT default profile refusals: PASS");
#endif
    return 0;
}
