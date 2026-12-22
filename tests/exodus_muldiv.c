/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the System stack fixture, including its real #DE gate and IRETQ. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main exodus_stack_regression_main
#include "x64_system_stack_regression.c"
#undef main
#include "../source/x64_lift_internal.h"

enum { MUL = 4, IMUL, DIV, IDIV };
enum { AH = 16, CH, DH, BH, RIP_SOURCE, SIB_SOURCE, FS_SOURCE, GS_SOURCE, SOURCE_COUNT };

typedef struct { uint64_t high, low, source; } Input;
typedef struct { uint64_t ax, dx; int overflow, de; } Expected;

/* GCC/Clang host and AArch64 test builds have full 128-bit arithmetic.
 * The reference computes the mathematical double-width result directly. */
__extension__ typedef unsigned __int128 U128;
__extension__ typedef __int128 I128;

static I128 signed_value(U128 value, unsigned bits) {
    const U128 sign = (U128)1 << (bits - 1);
    if (value & sign) return -1 - (I128)(~value & (sign - 1));
    return (I128)(value & (sign - 1));
}

static Expected oracle(unsigned group, unsigned bits, uint64_t ax, uint64_t dx, uint64_t operand) {
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    const I128 bound = (I128)1 << (bits - 1);
    const uint64_t a = ax & mask, b = operand & mask;
    const U128 dividend = bits == 8 ? (uint16_t)ax : ((U128)(dx & mask) << bits) | a;
    uint64_t low, high;
    int overflow = 0;
    if (group == MUL || group == IMUL) {
        U128 product;
        if (group == MUL) {
            product = (U128)a * b;
            overflow = product > mask;
        } else {
            const I128 p = signed_value(a, bits) * signed_value(b, bits);
            overflow = p < -bound || p >= bound;
            product = (U128)p;
        }
        low = (uint64_t)product & mask;
        high = (uint64_t)(product >> bits) & mask;
    } else if (!b) {
        return (Expected){.de = 1};
    } else if (group == DIV) {
        const U128 q = dividend / b;
        if (q > mask) return (Expected){.de = 1};
        low = (uint64_t)q;
        high = (uint64_t)(dividend % b);
    } else {
        const I128 x = signed_value(dividend, 2 * bits);
        const I128 y = signed_value(b, bits);
        /* Also catches INT128_MIN / -1 before evaluating the C expression. */
        if (y == -1 && x <= -bound) return (Expected){.de = 1};
        const I128 q = x / y;
        if (q < -bound || q >= bound) return (Expected){.de = 1};
        low = (uint64_t)q & mask;
        high = (uint64_t)(x % y) & mask;
    }
    if (bits == 8)
        return (Expected){(ax & ~UINT64_C(0xffff)) | (high << 8) | low, dx, overflow, 0};
    const uint64_t preserve = bits == 16 ? ~mask : 0;
    return (Expected){(ax & preserve) | low, (dx & preserve) | high, overflow, 0};
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* Execute only representable divisions on the host. The register pair and
 * the operand are independent snapshots, even for guest RAX/RDX aliases. */
static void check_host(unsigned group, unsigned bits, uint64_t ax, uint64_t dx,
                       uint64_t operand, Expected expected) {
    unsigned char carry, overflow;
#define HOST_OP(name) \
    __asm__ volatile (name " %4\n\tsetc %2\n\tseto %3" \
                      : "+a"(ax), "+d"(dx), "=qm"(carry), "=qm"(overflow) : "m"(operand) : "cc")
#define HOST_CASE(id, name) \
    case id: \
        if (bits == 8) HOST_OP(name "b"); \
        else if (bits == 16) HOST_OP(name "w"); \
        else if (bits == 32) HOST_OP(name "l"); \
        else HOST_OP(name "q"); \
        break
    switch (group) {
    HOST_CASE(MUL, "mul");
    HOST_CASE(IMUL, "imul");
    HOST_CASE(DIV, "div");
    HOST_CASE(IDIV, "idiv");
    default: assert(0); return;
    }
#undef HOST_CASE
#undef HOST_OP
    assert(ax == expected.ax && dx == expected.dx);
    if (group == MUL || group == IMUL)
        assert(carry == expected.overflow && overflow == expected.overflow);
}
#endif

static unsigned encode(uint8_t *code, unsigned group, unsigned bits, unsigned source,
                       uint64_t pc, uint64_t address) {
    unsigned n = 0;
    if (source == FS_SOURCE) code[n++] = 0x64;
    if (source == GS_SOURCE) code[n++] = 0x65;
    if (bits == 16) code[n++] = 0x66;
    unsigned rex = bits == 64 ? 0x48 : 0;
    if (source >= SIB_SOURCE) rex |= 0x43;
    else if (source < AH && source >= 8) rex |= 0x41;
    else if (bits == 8 && source >= 4 && source < 8) rex |= 0x40;
    if (rex) code[n++] = (uint8_t)rex;
    code[n++] = bits == 8 ? 0xf6 : 0xf7;
    const unsigned op = group << 3;
    if (source == RIP_SOURCE) {
        code[n++] = (uint8_t)(op | 5);
        const uint32_t disp = (uint32_t)(address - (pc + n + 4));
        for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
    } else if (source >= SIB_SOURCE) { /* [r11+r9*4-32] */
        code[n++] = (uint8_t)(op | 0x44);
        code[n++] = 0x8b;
        code[n++] = 0xe0;
    } else {
        const unsigned rm = source < AH ? source & 7 : source - AH + 4;
        code[n++] = (uint8_t)(0xc0 | op | rm);
    }
    return n;
}

static uint64_t prepare_inputs(Fixture *fixture, SkrX64SystemState *state, unsigned bits,
                               unsigned source, Input in, uint64_t address) {
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    uint64_t *r = state->registers;
    r[0] = (UINT64_C(0xbad0c0de98760000) & ~mask) | (in.low & mask);
    r[2] = (UINT64_C(0x12587a4be3c27b00) & ~mask) | (in.high & mask);
    if (bits == 8) r[0] |= (in.high & 255) << 8;
    if (source >= RIP_SOURCE) {
        state->segment_bases.fs = UINT64_C(0x8120);
        state->segment_bases.gs = UINT64_C(0x2240);
        r[11] = address + 20;
        if (source == FS_SOURCE) r[11] -= state->segment_bases.fs;
        if (source == GS_SOURCE) r[11] -= state->segment_bases.gs;
        r[9] = 3;
        for (unsigned i = 0; i < bits / 8; ++i) {
            const size_t offset = (size_t)(address - STACK_VA0 + i);
            fixture->stack[offset / PAGE][offset % PAGE] = (uint8_t)(in.source >> (8 * i));
        }
        return in.source;
    }
    if (source >= AH) {
        const unsigned reg = source - AH;
        if (reg != 0) r[reg] = ((in.source & 255) << 8) | 0x6f;
        return (r[reg] >> 8) & 255;
    }
    if (source != 0 && (bits == 8 || source != 2))
        r[source] = (UINT64_C(0xfedcba9876543200) & ~mask) | (in.source & mask);
    return r[source];
}

static void unchanged(const SkrX64SystemState *state, const SkrX64SystemState *prior) {
    assert(!memcmp(state->registers, prior->registers, sizeof state->registers));
    assert(state->rip == prior->rip && state->rflags == prior->rflags);
    assert(state->defined_flags == prior->defined_flags && state->tsc == prior->tsc);
}

static void check_access_faults(Fixture *f, SkrX64RunMode mode, SkrX64SystemState *state,
                                uint64_t address, unsigned bytes, unsigned *calls) {
    const uint64_t mmio = UINT64_C(0x870000000);
    assert(skr_machine_map_mmio(&f->machine, mmio, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               calls, observe_stack_mmio_read, observe_stack_mmio_write) == SKR_MACHINE_OK);
    const uint64_t fault = address + bytes > STACK_VA1 ? STACK_VA1 : address;
    const uint64_t first = read_le(&f->machine, leaf_address(STACK_VA0), 8);
    const uint64_t saved = read_le(&f->machine, leaf_address(fault), 8);
    const SkrX64SystemState prior = *state;
    for (unsigned device = 0; device < 2; ++device) {
        const uint64_t entry = device ? mmio | PTE_PRESENT | PTE_USER : 0;
        write64(&f->machine, leaf_address(fault), entry);
        SkrX64RunResult result;
        const SkrX64RunStatus status = run(f, state, 1, mode, &result);
        if (device) {
            assert(status == SKR_X64_RUN_MEMORY_FAULT && result.memory_status == SKR_MACHINE_NOT_RAM);
        } else {
            assert(status == SKR_X64_RUN_INTERRUPT_FAULT && result.interrupt_vector == PF_VECTOR);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
            assert(result.mmu.linear_address == fault && !result.mmu.page_fault_error);
        }
        assert(state->cr2 == fault && !result.instructions && !result.exception_entries);
        assert(result.memory_address == fault && result.memory_width == bytes);
        assert(!*calls && !result.mmio_accesses);
        unchanged(state, &prior);
        assert(read_le(&f->machine, leaf_address(fault), 8) == entry);
        if (fault == STACK_VA1) assert(read_le(&f->machine, leaf_address(STACK_VA0), 8) == first);
    }
    write64(&f->machine, leaf_address(fault), saved);
}

typedef struct { unsigned retired, divide_errors, denied; } Counts;

static void check_case(SkrX64RunMode mode, unsigned group, unsigned bits, unsigned source,
                       Input in, unsigned cpl, unsigned left, Counts *counts) {
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned bytes = bits / 8;
    const int memory = source >= RIP_SOURCE;
    const uint64_t address = left ? STACK_VA1 - left : STACK_VA0 + 0x52;
    const int split = address + bytes > STACK_VA1;
    const uint64_t first = STACK_PA0 | (STACK_LEAF & ~PTE_WRITE);
    const uint64_t second = STACK_PA1 | (STACK_LEAF & ~PTE_WRITE);
    write64(&fixture.machine, leaf_address(STACK_VA0), first);
    write64(&fixture.machine, leaf_address(STACK_VA1), second);
    SkrX64SystemState state = initial_state(CODE_VA, STACK_GUARD - 16, cpl);
    state.cr2 = UINT64_C(0x1289abcd);
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF | UINT64_C(0x8d5);
    if (cpl) state.rflags &= ~RFLAGS_DF;
    const unsigned length = encode(fixture.code, group, bits, source, state.rip, address);
    const uint64_t operand = prepare_inputs(&fixture, &state, bits, source, in, address);
    const Expected expected = oracle(group, bits, state.registers[0], state.registers[2], operand);
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    if (!expected.de)
        check_host(group, bits, state.registers[0], state.registers[2], operand, expected);
#endif
    uint8_t data[sizeof fixture.stack];
    memcpy(data, fixture.stack, sizeof data);
    unsigned calls = 0;
    if (left) {
        check_access_faults(&fixture, mode, &state, address, bytes, &calls);
        counts->denied += 2;
    }
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    const SkrX64RunStatus status = run(&fixture, &state, 1, mode, &result);
    const SkrX64RunStatus wanted = expected.de ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_BUDGET_EXHAUSTED;
    if (status != wanted || (!expected.de && (state.registers[0] != expected.ax ||
                                              state.registers[2] != expected.dx)))
        fprintf(stderr, "group=%u width=%u source=%u cpl=%u RDX:RAX=%llx:%llx op=%llx "
                "status=%u expected=%u\n", group, bits, source, cpl,
                (unsigned long long)before.registers[2], (unsigned long long)before.registers[0],
                (unsigned long long)operand, (unsigned)status, (unsigned)wanted);
    assert(status == wanted && !result.exception_entries && !calls && !result.mmio_accesses);
    assert(state.cr2 == before.cr2 && !memcmp(data, fixture.stack, sizeof data));
    assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) == (first | (memory ? PTE_ACCESSED : 0)));
    assert(read_le(&fixture.machine, leaf_address(STACK_VA1), 8) == (second | (split ? PTE_ACCESSED : 0)));
    if (memory) assert(result.memory_address == address && result.memory_width == bytes);
    if (expected.de) {
        assert(!result.instructions && result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
        unchanged(&state, &before);
        ++counts->divide_errors;
        return;
    }
    assert(result.instructions == 1 && state.rip == before.rip + length && state.tsc == before.tsc + 1);
    uint64_t registers[16];
    memcpy(registers, before.registers, sizeof registers);
    registers[0] = expected.ax;
    registers[2] = expected.dx;
    assert(!memcmp(state.registers, registers, sizeof registers));
    uint64_t defined = UINT64_C(1) << USIR_FLAG_DIRECTION;
    if (group == MUL || group == IMUL)
        defined |= (UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    const uint64_t fixed = before.rflags & (SKR_X64_INTERRUPT_RFLAGS_FIXED |
                                            SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF);
    assert(state.rflags == (fixed | (expected.overflow ? UINT64_C(0x801) : 0)));
    assert(state.defined_flags == defined);
    ++counts->retired;
}

/* A real handler replaces the divisor, IRETQ retries the same instruction.
 * If the handler instead faults immediately, only one frame may be pushed. */
static void check_de_delivery(SkrX64RunMode mode, unsigned group, unsigned bits) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t frame = STACK_PA0 + 0x100 - 40;
    const unsigned length = encode(fixture.code, group, bits, 12, CODE_VA, 0);
    SkrX64SystemState initial = initial_state(CODE_VA, rsp, 0);
    initial.registers[0] = 19;
    initial.registers[12] = 0;
    initial.cr2 = UINT64_C(0x12345678);
    set_divide_error_gate(&fixture, CODE_VA + DE_HANDLER);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + DE_IRETQ && state.cr2 == initial.cr2);
    assert(state.registers[0] == 19 && state.registers[2] == 0 && state.registers[12] == 5);
    assert(state.registers[4] == rsp - 40);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    const uint64_t saved[] = {CODE_VA, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    for (size_t i = 0; i < sizeof saved / sizeof saved[0]; ++i)
        assert(read_le(&fixture.machine, frame + 8 * i, 8) == saved[i]);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.interrupt_returns == 1 && state.rip == CODE_VA && state.registers[4] == rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries && state.rip == CODE_VA + length);
    assert(state.registers[0] == (bits == 8 ? 0x403u : 3u) && state.registers[2] == (bits == 8 ? 0u : 4u));

    set_divide_error_gate(&fixture, CODE_VA);
    state = initial;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_DIVIDE_FAULT);
    assert(!result.instructions && result.exception_entries == 1 && state.rip == CODE_VA);
    assert(state.registers[4] == rsp - 40 && state.cr2 == initial.cr2);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);
}

static unsigned check_decode(unsigned group, unsigned bits) {
    const unsigned sources[] = {12, RIP_SOURCE, SIB_SOURCE, FS_SOURCE, GS_SOURCE};
    const uint8_t prefixes[] = {0xf0, 0xf2, 0xf3, 0x67, 0x64, 0x65};
    uint8_t code[16];
    unsigned rejected = 0;
    for (size_t i = 0; i < sizeof sources / sizeof sources[0]; ++i) {
        const unsigned source = sources[i];
        const unsigned size = encode(code + 1, group, bits, source, CODE_VA, STACK_VA0);
        for (unsigned n = 1; n < size; ++n) {
            const SkrX64SystemInstruction short_read = skr_x64_decode_system(code + 1, n, CODE_VA);
            assert(short_read.incomplete && short_read.opcode == SKR_X64_SYSTEM_NONE);
        }
        const SkrX64SystemInstruction full = skr_x64_decode_system(code + 1, size, CODE_VA);
        assert(!full.incomplete && full.length == size && full.width == bits / 8);
        assert(full.opcode == (group >= DIV ? SKR_X64_SYSTEM_DIVIDE : SKR_X64_SYSTEM_MULTIPLY));
        assert(full.signed_operand == (group & 1));
        for (size_t j = 0; j < sizeof prefixes; ++j) {
            if (source >= RIP_SOURCE && (prefixes[j] == 0x64 || prefixes[j] == 0x65)) continue;
            code[0] = prefixes[j];
            const SkrX64SystemInstruction bad = skr_x64_decode_system(code, size + 1, CODE_VA);
            if (prefixes[j] == 0x67 && source != 12) { /* 32-bit addressing of a memory operand. */
                assert(!bad.incomplete && bad.opcode == full.opcode);
                continue;
            }
            assert(!bad.incomplete && bad.opcode == SKR_X64_SYSTEM_NONE);
            ++rejected;
        }
    }
    return rejected;
}

static uint64_t sample_value(uint64_t *seed) {
    *seed ^= *seed << 13;
    *seed ^= *seed >> 7;
    *seed ^= *seed << 17;
    return *seed;
}

static void run_matrix(SkrX64RunMode mode) {
    Counts counts = {0};
    unsigned rejected = 0;
    uint64_t seed = UINT64_C(0x62953ca5b3f612f7);
    for (unsigned group = MUL; group <= IDIV; ++group) {
        for (unsigned bits = 8; bits <= 64; bits *= 2) {
            rejected += check_decode(group, bits);
            const uint64_t sign = UINT64_C(1) << (bits - 1);
            const uint64_t mask = UINT64_MAX >> (64 - bits);
            const Input edges[] = {
                {0, 0, 0}, {0, 19, 0}, {0, 19, 5}, {mask, (uint64_t)-19, 5},
                {0, 19, (uint64_t)-5}, {mask, (uint64_t)-19, (uint64_t)-5},
                {0, sign, 1}, {0, sign, mask}, {mask, sign, mask}, {sign, 0, mask},
                {0, sign - 1, 2}, {0, mask, mask}, {mask, mask, mask},
                {0, sign, sign}, {1, 0, 3}, {sign, mask, sign + 1}, {1, 0, 1}
            };
            for (unsigned source = 0; source < SOURCE_COUNT; ++source) {
                if (source >= AH && source <= BH && bits != 8) continue;
                for (unsigned j = 0; j < 48; ++j) {
                    Input in;
                    if (j < sizeof edges / sizeof edges[0]) in = edges[j];
                    else {
                        in.high = (j & 2) ? sample_value(&seed) : 0;
                        in.low = sample_value(&seed);
                        in.source = sample_value(&seed);
                    }
                    check_case(mode, group, bits, source, in, (j & 1) ? 3 : 0, 0, &counts);
                }
            }
            /* A missing or MMIO second page wins even if the divisor is zero.
             * Restore the mapping and retry both a valid and a zero operand. */
            for (unsigned left = 1; left <= bits / 8; ++left) {
                check_case(mode, group, bits, RIP_SOURCE, (Input){0, 19, 0}, 0, left, &counts);
                check_case(mode, group, bits, SIB_SOURCE, (Input){0, 19, 5}, 0, left, &counts);
                check_case(mode, group, bits, FS_SOURCE, (Input){0, 19, 0}, 0, left, &counts);
                check_case(mode, group, bits, GS_SOURCE, (Input){0, 19, 5}, 0, left, &counts);
            }
            if (group >= DIV) check_de_delivery(mode, group, bits);
        }
    }
    printf("System MUL/IMUL/DIV/IDIV %s PASS (%u retired, %u #DE, %u #PF/MMIO, "
           "%u prefix rejections, #DE retry and bound)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", counts.retired,
           counts.divide_errors, counts.denied, rejected);
}

int main(void) {
    run_matrix(SKR_X64_RUN_REFERENCE);
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    puts("x86-64 group 3 results and defined flags vs 128-bit arithmetic PASS");
#endif
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        run_matrix(SKR_X64_RUN_NATIVE);
    return 0;
}
