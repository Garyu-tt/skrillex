/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Flat System integer ALU matrix. Keep the same checked mappings,
 * interrupt gates and MMIO observers as the System regression. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main exodus_mmu_controls_main
#include "x64_system_mmu_controls_regression.c"
#undef main

enum { ADD = 0x01, OR = 0x09, ADC = 0x11, SBB = 0x19, AND = 0x21, SUB = 0x29, XOR = 0x31, CMP = 0x39 };
enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048,
       ARITH_FLAGS = CF | PF | AF | ZF | SF | OF };
typedef struct {
    uint64_t value;
    unsigned flags;
} Expected;

static Expected portable_alu(unsigned op, unsigned width, uint64_t a, uint64_t b, unsigned cf) {
    const uint64_t mask = UINT64_MAX >> (64 - 8 * width);
    const unsigned carry = (op == ADC || op == SBB) && cf;
    const uint64_t sign = (mask >> 1) + 1;
    a &= mask;
    b &= mask;
    uint64_t x;
    unsigned flags = 0;
    switch (op) {
    case ADD: case ADC:
        x = (a + b + carry) & mask;
        if (x < a || (carry && x == a)) flags |= CF;
        if ((a & 15) + (b & 15) + carry > 15) flags |= AF;
        if (~(a ^ b) & (a ^ x) & sign) flags |= OF;
        break;
    case SUB: case SBB: case CMP:
        x = (a - b - carry) & mask;
        if (a < b || (carry && a == b)) flags |= CF;
        if ((a & 15) < (b & 15) + carry) flags |= AF;
        if ((a ^ b) & (a ^ x) & sign) flags |= OF;
        break;
    case AND: x = a & b; break;
    case OR:  x = a | b; break;
    default: assert(op == XOR); x = a ^ b; break;
    }
    if (!x) flags |= ZF;
    if (x & sign) flags |= SF;
    flags |= PF;
    for (unsigned i = 0; i < 8; ++i)
        if (x & (1u << i)) flags ^= PF;
    return (Expected){op == CMP ? a : x, flags};
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* LAHF snapshots SF/ZF/AF/PF/CF without disturbing OF or touching the red zone. */
#define HOST_OP(mnemonic, dst, src) \
    __asm__ volatile ("btl $0, %3\n\t" mnemonic " %2, %0\n\tlahf\n\tseto %%al" \
                      : "+m"(dst), "=&a"(status) : "r"(src), "r"(cf) : "cc")
#define HOST_CASE(opcode, mnemonic) \
    case opcode: \
        if (width == 1) HOST_OP(mnemonic "b", byte, (uint8_t)b); \
        else if (width == 2) HOST_OP(mnemonic "w", word, (uint16_t)b); \
        else if (width == 4) HOST_OP(mnemonic "l", lo, (uint32_t)b); \
        else HOST_OP(mnemonic "q", a, b); \
        break

static Expected host_alu(unsigned op, unsigned width, uint64_t a, uint64_t b, unsigned cf) {
    uint8_t byte = (uint8_t)a;
    uint16_t word = (uint16_t)a;
    uint32_t lo = (uint32_t)a;
    uint16_t status;
    switch (op) {
    HOST_CASE(ADD, "add");
    HOST_CASE(OR, "or");
    HOST_CASE(ADC, "adc");
    HOST_CASE(SBB, "sbb");
    HOST_CASE(AND, "and");
    HOST_CASE(SUB, "sub");
    HOST_CASE(XOR, "xor");
    HOST_CASE(CMP, "cmp");
    default: assert(0); return (Expected){0};
    }
    const unsigned flags = ((status >> 8) & (CF | PF | AF | ZF | SF)) | ((status & 1) * OF);
    return (Expected){width == 1 ? byte : width == 2 ? word : width == 4 ? lo : a, flags};
}
#undef HOST_CASE
#undef HOST_OP
#endif

enum Path { MEM_DST, MEM_SRC, IMM_MEM, IMM_MEM8, IMM_REG, IMM_REG8, ACC, REG_DST, REG_SRC, PATH_COUNT };
enum Form { BASE, EXTENDED, SCALED, RIP_REL, NO_INDEX, ALIAS, HIGH_BYTE, FORM_COUNT };
enum Prefix { LOCK = 1, FS = 2, GS = 4, SEGMENT_FIRST = 8 };

static unsigned encode_alu(uint8_t *code, unsigned op, unsigned width, enum Form form, int reverse,
                           SkrX64SystemState *state, uint64_t address, uint64_t source) {
    static const uint8_t rex[] = {0, 5, 7, 0, 1, 0, 0};
    unsigned n = 0;
    const unsigned prefix = rex[form] | (width == 8 ? 8 : 0);
    if (width == 2) code[n++] = 0x66;
    if (prefix) code[n++] = (uint8_t)(0x40 | prefix);
    code[n++] = (uint8_t)(op - (width == 1) + 2 * reverse);
    switch (form) {
    case BASE: /* [rsi], rax (includes Linux 48 21 06) */
        state->registers[6] = address;
        state->registers[0] = source;
        code[n++] = 0x06;
        break;
    case EXTENDED: /* [r13-512], r14 */
        state->registers[13] = address + 512;
        state->registers[14] = source;
        code[n++] = 0xb5;
        code[n++] = 0;
        code[n++] = 0xfe;
        code[n++] = 0xff;
        code[n++] = 0xff;
        break;
    case SCALED: /* [r11+r9*4-32], r10 */
        state->registers[11] = address + 20;
        state->registers[9] = 3;
        state->registers[10] = source;
        code[n++] = 0x54;
        code[n++] = 0x8b;
        code[n++] = 0xe0;
        break;
    case RIP_REL: { /* [rip+disp32], rdx */
        state->registers[2] = source;
        code[n++] = 0x15;
        const uint32_t disp = (uint32_t)(address - (state->rip + n + 4));
        for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
        break;
    }
    case NO_INDEX: /* [r12], rsp */
        state->registers[12] = address;
        state->registers[4] = source;
        code[n++] = 0x24;
        code[n++] = 0x24;
        break;
    case ALIAS: /* [rax], rax */
        state->registers[0] = address;
        code[n++] = 0;
        break;
    case HIGH_BYTE: /* [rsi], ah */
        assert(width == 1);
        state->registers[6] = address;
        state->registers[0] = (source << 8) | 0xcb;
        code[n++] = 0x26;
        break;
    default: assert(0);
    }
    return n;
}

/* For group 1 use RIP-relative memory so the displacement must include the
 * trailing immediate. Register forms use r11 to exercise REX.B. */
static unsigned encode_other(uint8_t *code, unsigned op, unsigned width, enum Path path,
                             SkrX64SystemState *state, uint64_t address, uint64_t prior,
                             uint64_t *source) {
    const int memory = path == IMM_MEM || path == IMM_MEM8;
    const int small = path == IMM_MEM8 || path == IMM_REG8;
    const int reg_pair = path == REG_DST || path == REG_SRC;
    unsigned n = 0;
    if (width == 2) code[n++] = 0x66;
    const unsigned rex = (width == 8 ? 8 : 0) | (reg_pair ? 5 : memory || path == ACC ? 0 : 1);
    if (rex) code[n++] = (uint8_t)(0x40 | rex);
    if (reg_pair) {
        state->registers[11] = prior;
        state->registers[10] = *source;
        code[n++] = (uint8_t)(op - (width == 1) + 2 * (path == REG_SRC));
        code[n++] = path == REG_SRC ? 0xda : 0xd3;
        return n;
    }
    const unsigned bytes = small ? 1 : width < 4 ? width : 4;
    if (path == ACC) {
        state->registers[0] = prior;
        code[n++] = (uint8_t)(op + 4 - (width == 1));
    } else {
        code[n++] = width == 1 ? 0x80 : small ? 0x83 : 0x81;
        code[n++] = (uint8_t)((op & 0x38) | (memory ? 0x05 : 0xc3));
        if (memory) {
            const uint32_t disp = (uint32_t)(address - (state->rip + n + 4 + bytes));
            for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
        } else state->registers[11] = prior;
    }
    for (unsigned i = 0; i < bytes; ++i) code[n++] = (uint8_t)(*source >> (8 * i));
    const uint64_t mask = (UINT64_C(1) << (8 * bytes)) - 1;
    *source &= mask;
    if (*source > mask / 2) *source |= ~mask;
    return n;
}

static const uint64_t first_leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
static const uint64_t second_leaf = USER_DATA_PA | PTE_PRESENT | PTE_WRITE;

static unsigned check_denials(Fixture *f, SkrX64RunMode mode, SkrX64SystemState *state,
                              uint64_t address, unsigned width, unsigned *calls, int store) {
    const uint64_t page = address + width > USER_DATA_VA ? USER_DATA_VA : DATA_VA;
    const uint64_t target = page == DATA_VA ? address : page;
    const uint64_t first = read64(&f->machine, leaf_address(DATA_VA));
    const uint64_t second = read64(&f->machine, leaf_address(USER_DATA_VA));
    const uint64_t original = page == DATA_VA ? first : second;
    const uint64_t mmio = UINT64_C(0x860000000);
    assert(skr_machine_map_mmio(&f->machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    const uint64_t leaves[] = {0, original & ~PTE_WRITE, mmio | PTE_PRESENT | PTE_WRITE};
    uint8_t data[PAGE_SIZE], user_data[PAGE_SIZE];
    memcpy(data, f->data, PAGE_SIZE);
    memcpy(user_data, f->user_data, PAGE_SIZE);
    const SkrX64SystemState before = *state;
    for (unsigned i = 0; i < 3; ++i) {
        if (i == 1 && !store) continue;
        write64(&f->machine, leaf_address(page), leaves[i]);
        if (i < 2) {
            const unsigned error = (store ? SKR_X64_MMU_PF_WRITE : 0) | (i ? SKR_X64_MMU_PF_PRESENT : 0);
            assert(verify_page_fault(f, state, target, error, mode) == width);
        } else {
            SkrX64RunResult result;
            assert(run(f, &prepared, state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == width);
            assert(result.memory_address == target && !result.instructions && !result.mmio_accesses);
            assert(state->rip == before.rip && state->rflags == before.rflags && state->cr2 == target);
            assert(!memcmp(state->registers, before.registers, sizeof state->registers));
        }
        assert(!*calls && state->defined_flags == before.defined_flags);
        assert(!memcmp(data, f->data, PAGE_SIZE) && !memcmp(user_data, f->user_data, PAGE_SIZE));
        assert(read64(&f->machine, leaf_address(DATA_VA)) == (page == DATA_VA ? leaves[i] : first));
        assert(read64(&f->machine, leaf_address(USER_DATA_VA)) ==
               (page == USER_DATA_VA ? leaves[i] : second));
    }
    write64(&f->machine, leaf_address(page), original);
    return store ? 3 : 2;
}

static void set_operand(uint8_t *first, uint8_t *second, size_t offset, unsigned width,
                        uint64_t value) {
    for (unsigned i = 0; i < width; ++i, ++offset)
        (offset < PAGE_SIZE ? first : second)[offset % PAGE_SIZE] = (uint8_t)(value >> (8 * i));
}

static unsigned check_alu(SkrX64RunMode mode, unsigned op, unsigned width, enum Path path, enum Form form,
                          size_t offset, uint64_t prior, uint64_t source, unsigned cf, int deny,
                          unsigned prefixes) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t address = DATA_VA + offset;
    const int split = offset + width > PAGE_SIZE;
    const int memory = path == MEM_DST || path == MEM_SRC || path == IMM_MEM || path == IMM_MEM8;
    const int store = memory && path != MEM_SRC && op != CMP;
    const uint64_t first = store ? first_leaf : first_leaf & ~PTE_WRITE;
    const uint64_t second = store ? second_leaf : second_leaf & ~PTE_WRITE;
    write64(&fixture.machine, leaf_address(DATA_VA), first);
    write64(&fixture.machine, leaf_address(USER_DATA_VA), second);
    set_operand(fixture.data, fixture.user_data, offset, width, path == MEM_SRC ? source : prior);
    SkrX64SystemState state = initial_state(0, CODE_VA);
    state.segment_bases.fs = PAGE_SIZE * 7;
    state.segment_bases.gs = PAGE_SIZE * 13;
    const uint64_t base = prefixes & FS ? state.segment_bases.fs :
                          prefixes & GS ? state.segment_bases.gs : 0;
    const uint64_t effective = address - base;
    if (form == ALIAS) {
        if (path == MEM_SRC) prior = effective;
        else source = effective;
    }
    unsigned n = 0;
    if ((prefixes & LOCK) && !(prefixes & SEGMENT_FIRST)) fixture.control[n++] = 0xf0;
    if (prefixes & FS) fixture.control[n++] = 0x64;
    if (prefixes & GS) fixture.control[n++] = 0x65;
    if (prefixes & SEGMENT_FIRST) fixture.control[n++] = 0xf0;
    state.rflags = ALU_INITIAL_RFLAGS;
    if (offset & 1) {
        state.rflags &= ~(uint64_t)ARITH_FLAGS;
        state.defined_flags = (UINT64_C(1) << USIR_FLAG_DIRECTION) | (UINT64_C(1) << USIR_FLAG_CARRY);
    }
    state.rflags = (state.rflags & ~(uint64_t)CF) | cf;
    /* RIP-relative displacements include all prefixes and any immediate. */
    state.rip += n;
    const unsigned length = n + (path == MEM_SRC || path == MEM_DST
        ? encode_alu(fixture.control + n, op, width, form, path == MEM_SRC, &state, effective,
                     path == MEM_SRC ? prior : source)
        : encode_other(fixture.control + n, op, width, path, &state, effective, prior, &source));
    state.rip -= n;
    const Expected expected = portable_alu(op, width, prior, source, cf);
    const int arithmetic = op == ADD || op == SUB || op == ADC || op == SBB || op == CMP;
    const uint64_t ignore = arithmetic ? 0 : AF;
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    const Expected hardware = host_alu(op, width, prior, source, cf);
    assert(hardware.value == expected.value && (hardware.flags & ~ignore) == expected.flags);
#endif
    uint8_t data[PAGE_SIZE], user_data[PAGE_SIZE];
    memcpy(data, fixture.data, PAGE_SIZE);
    memcpy(user_data, fixture.user_data, PAGE_SIZE);
    if (store) set_operand(data, user_data, offset, width, expected.value);
    uint64_t registers[16];
    memcpy(registers, state.registers, sizeof registers);
    if (!store && op != CMP) {
        static const unsigned destinations[] = {0, 14, 10, 2, 4, 0, 0};
        const unsigned reg = path == MEM_SRC ? destinations[form] : path == ACC ? 0 : 11;
        const unsigned shift = form == HIGH_BYTE ? 8 : 0;
        const uint64_t preserve = width >= 4 ? 0 : ~(((UINT64_C(1) << (width * 8)) - 1) << shift);
        registers[reg] = (registers[reg] & preserve) | (expected.value << shift);
    }

    unsigned calls = 0;
    const unsigned faults = deny ? check_denials(&fixture, mode, &state, address, width, &calls, store) : 0;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    const SkrX64RunStatus status = run(&fixture, &prepared, &state, 1, mode, &result);
    const uint64_t flags = (before.rflags & ~(uint64_t)ARITH_FLAGS) | expected.flags;
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS &
        ~(arithmetic ? 0 : UINT64_C(1) << USIR_FLAG_AUXILIARY);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || (state.rflags & ~ignore) != flags ||
        state.defined_flags != defined || memcmp(registers, state.registers, sizeof registers) ||
        memcmp(data, fixture.data, PAGE_SIZE) ||
        memcmp(user_data, fixture.user_data, PAGE_SIZE))
        fprintf(stderr, "mode=%u prefixes=%x opcode=%02x width=%u path=%u form=%u offset=%zu cf=%u dst=%llx src=%llx "
                "status=%u flags=%llx expected=%llx\n", (unsigned)mode, prefixes, op, width, (unsigned)path,
                (unsigned)form, offset, cf, (unsigned long long)prior, (unsigned long long)source, (unsigned)status,
                (unsigned long long)state.rflags, (unsigned long long)flags);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(result.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
    if (memory) assert(result.memory_address == address && result.memory_width == width);
    assert(!calls && !result.mmio_accesses && state.rip == CODE_VA + length && state.cr2 == before.cr2);
    assert(state.segment_bases.fs == before.segment_bases.fs && state.segment_bases.gs == before.segment_bases.gs);
    assert(!memcmp(state.registers, registers, sizeof registers));
    assert((state.rflags & ~ignore) == flags && state.defined_flags == defined);
    assert(!memcmp(data, fixture.data, PAGE_SIZE) && !memcmp(user_data, fixture.user_data, PAGE_SIZE));
    const uint64_t ad = memory ? PTE_ACCESSED | (store ? PTE_DIRTY : 0) : 0;
    assert(read64(&fixture.machine, leaf_address(DATA_VA)) == (first | ad));
    assert(read64(&fixture.machine, leaf_address(USER_DATA_VA)) == (second | (split ? ad : 0)));
    return faults;
}

static unsigned check_prefixes(SkrX64RunMode mode, unsigned op, unsigned width) {
    /* Invalid repeat/address prefixes, LOCK on a read or a register, and
     * segment overrides without a memory operand must all stop before I/O. */
    static const struct { uint8_t prefix; enum Path path; } cases[] = {
        {0xf2, MEM_DST}, {0xf3, MEM_DST}, {0x67, MEM_DST},
        {0xf0, MEM_SRC}, {0xf0, REG_DST}, {0xf0, REG_SRC}, {0xf0, IMM_REG},
        {0xf0, IMM_REG8}, {0xf0, MEM_DST}, {0xf0, IMM_MEM}, {0xf0, IMM_MEM8},
        {0x64, REG_DST}, {0x65, REG_SRC}, {0x64, IMM_REG}, {0x65, IMM_REG8}
    };
    unsigned count = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const uint8_t prefix = cases[i].prefix;
        const enum Path path = cases[i].path;
        if (width == 1 && (path == IMM_REG8 || path == IMM_MEM8)) continue;
        if (prefix == 0xf0 && op != CMP &&
            (path == MEM_DST || path == IMM_MEM || path == IMM_MEM8)) continue;
        Fixture fixture;
        init_fixture(&fixture);
        write64(&fixture.machine, leaf_address(DATA_VA), first_leaf);
        SkrX64SystemState state = initial_state(0, CODE_VA);
        fixture.control[0] = prefix;
        uint64_t operand = STORED_DATA;
        ++state.rip;
        if (path == MEM_DST || path == MEM_SRC)
            encode_alu(fixture.control + 1, op, width, BASE, path == MEM_SRC,
                       &state, DATA_VA + DATA_OFFSET, operand);
        else
            encode_other(fixture.control + 1, op, width, path, &state,
                         DATA_VA + DATA_OFFSET, INITIAL_DATA, &operand);
        --state.rip;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        if (prefix == 0x67 && path == MEM_DST) { /* 32-bit addressing is implemented (hardware-checked). */
            (void)run(&fixture, &prepared, &state, 1, mode, &result);
            /* The base register is above 4 GiB, so the truncated address faults. */
            assert(!result.instructions && state.cr2 == (uint32_t)(DATA_VA + DATA_OFFSET));
            continue;
        }
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == prefix && state.rip == before.rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(&fixture.machine, leaf_address(DATA_VA)) == first_leaf);
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
        ++count;
    }
    return count;
}

static uint64_t next_input(uint64_t *seed) {
    *seed ^= *seed << 13;
    *seed ^= *seed >> 7;
    *seed ^= *seed << 17;
    return *seed;
}

static void run_matrix(SkrX64RunMode mode) {
    static const unsigned ops[] = {ADD, OR, ADC, SBB, AND, SUB, XOR, CMP};
    uint64_t seed = UINT64_C(0xd167ac34b8f26055);
    unsigned success = 0, fault = 0, rejected = 0;
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; ++i) {
        const unsigned op = ops[i];
        for (unsigned width = 1; width <= 8; width *= 2) {
            const uint64_t sign = UINT64_C(1) << (8 * width - 1);
            const uint64_t edges[][2] = {
                {0, 0}, {0, 1}, {UINT64_MAX, 1}, {sign - 1, 1}, {sign, 1}, {sign, sign},
                {15, 1}, {16, 1}, {UINT64_MAX, UINT64_MAX}, {0, UINT64_C(0xffffffff00000000)},
                {1, 0x80}, {0, 0x7f}, {1, UINT32_C(0x80000000)}, {0, UINT32_C(0x7fffffff)}
            };
            for (enum Path path = MEM_DST; path < PATH_COUNT; ++path) {
                if (width == 1 && (path == IMM_MEM8 || path == IMM_REG8)) continue;
                const int modrm = path == MEM_DST || path == MEM_SRC;
                for (enum Form form = BASE; form < FORM_COUNT; ++form) {
                    if (!modrm && form != BASE) continue;
                    if (form == HIGH_BYTE && width != 1) continue;
                    for (unsigned j = 0; j < 24; ++j) {
                        const int edge = j < sizeof edges / sizeof edges[0];
                        const uint64_t a = edge ? edges[j][0] : next_input(&seed);
                        const uint64_t b = edge ? edges[j][1] : next_input(&seed);
                        check_alu(mode, op, width, path, form, DATA_OFFSET + j, a, b, j & 1, 0, 0);
                        ++success;
                        if (op == ADC || op == SBB) {
                            check_alu(mode, op, width, path, form, DATA_OFFSET + j, a, b, !(j & 1), 0, 0);
                            ++success;
                        }
                    }
                }
                if (!modrm && path != IMM_MEM && path != IMM_MEM8) continue;
                /* Fault, MMIO and successful retry on each split, plus one aligned access. */
                for (unsigned left = 1; left <= width; ++left) {
                    fault += check_alu(mode, op, width, path, modrm ? SCALED : BASE,
                                       PAGE_SIZE - left, INITIAL_DATA, STORED_DATA, 1, 1, 0);
                    ++success;
                }
                static const unsigned prefixes[] = {
                    FS, GS, LOCK, LOCK | FS, LOCK | GS,
                    LOCK | FS | SEGMENT_FIRST, LOCK | GS | SEGMENT_FIRST
                };
                for (size_t p = 0; p < sizeof prefixes / sizeof prefixes[0]; ++p) {
                    const unsigned prefix = prefixes[p];
                    if ((prefix & LOCK) && (op == CMP || path == MEM_SRC)) continue;
                    /* Check high-byte lanes, extended registers, scaled and RIP
                     * addressing with nonzero segment bases and both carry inputs. */
                    for (enum Form form = BASE; form < FORM_COUNT; ++form) {
                        if (!modrm && form != BASE) continue;
                        if (form == HIGH_BYTE && width != 1) continue;
                        for (unsigned cf = 0; cf <= 1; ++cf) {
                            check_alu(mode, op, width, path, form, DATA_OFFSET + cf,
                                      cf ? UINT64_MAX : sign, cf ? 0x80 : STORED_DATA, cf, 0, prefix);
                            ++success;
                        }
                    }
                    for (unsigned left = 1; left <= width; ++left) {
                        fault += check_alu(mode, op, width, path, modrm ? SCALED : BASE,
                                           PAGE_SIZE - left, INITIAL_DATA, STORED_DATA, 1, 1, prefix);
                        ++success;
                    }
                }
            }
            rejected += check_prefixes(mode, op, width);
        }
    }
    printf("System integer ALU %s PASS (%u instructions, %u fault/MMIO, %u rejected prefixes)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", success, fault, rejected);
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
static void check_host_rotate(unsigned width, unsigned right, unsigned cl, uint64_t value,
                              uint64_t expected, unsigned carry, unsigned overflow) {
    unsigned char c, o;
#define ROTATE(op) \
    __asm__ volatile (op "\n\tsetc %1\n\tseto %2" : "+r"(value), "=qm"(c), "=qm"(o) : "c"(cl) : "cc")
    if (width == 32) {
        if (right) ROTATE("rorl %%cl, %k0");
        else ROTATE("roll %%cl, %k0");
    } else {
        if (right) ROTATE("rorq %%cl, %q0");
        else ROTATE("rolq %%cl, %q0");
    }
#undef ROTATE
    const unsigned n = cl & (width - 1);
    assert(value == expected && (!n || c == carry) && (n != 1 || o == overflow));
}
#endif

static void check_rotate_counts(Fixture *fixture, SkrX64RunMode mode,
                                unsigned width, unsigned right, unsigned dest) {
    unsigned size = 0;
    if (width == 64 || dest >= 8)
        fixture->control[size++] = (uint8_t)((width == 64 ? 0x48 : 0x40) | (dest >> 3));
    fixture->control[size++] = 0xd3;
    fixture->control[size++] = (uint8_t)(0xc0 | (right << 3) | (dest & 7));
    const uint64_t mask = width == 64 ? UINT64_MAX : UINT32_MAX;
    const uint64_t cf = UINT64_C(1) << USIR_FLAG_CARRY;
    const uint64_t of = UINT64_C(1) << USIR_FLAG_OVERFLOW;
    for (unsigned cl = 0; cl < 256; ++cl) {
        const unsigned n = cl & (width - 1);
        for (unsigned f = 0; f < 4; ++f) {
            SkrX64SystemState state = initial_state(0, CODE_VA);
            state.rflags = (ALU_INITIAL_RFLAGS & ~(uint64_t)(CF | OF)) |
                           ((f & 1) ? CF : 0) | ((f & 2) ? OF : 0);
            /* Concrete System frames export undefined flags as zero. */
            if (f == 0) state.defined_flags &= ~(cf | of);
            state.registers[dest] = f & 1 ? UINT64_C(0x9381726384762345) : UINT64_C(0x47182ab03768ef02);
            state.registers[1] = (state.registers[dest] & ~UINT64_C(255)) | cl;
            const SkrX64SystemState before = state;
            const uint64_t old = state.registers[dest] & mask;
            const unsigned distance = right ? width - n : n;
            const uint64_t value = n ? ((old << distance) | (old >> (width - distance))) & mask : old;
            const unsigned carry = (unsigned)((value >> (right ? width - 1 : 0)) & 1);
            const unsigned overflow = (unsigned)((old ^ value) >> (width - 1));
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
            check_host_rotate(width, right, cl, before.registers[dest], value, carry, overflow);
#endif
            SkrX64RunResult result;
            assert(run(fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == CODE_VA + size && !result.memory_width);
            assert(result.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
            for (unsigned r = 0; r < 16; ++r)
                assert(state.registers[r] == (r == dest ? value : before.registers[r]));
            assert(!((state.rflags ^ before.rflags) & ~(uint64_t)(CF | OF)));
            if (!n) {
                assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            } else {
                assert((state.rflags & CF) == carry);
                if (n == 1) assert(!!(state.rflags & OF) == overflow);
                const uint64_t defined = before.defined_flags | cf;
                assert(state.defined_flags == (n == 1 ? defined | of : defined & ~of));
            }
        }
    }
}

static void run_rotate_matrix(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    static const unsigned dests[] = {0, 1, 12};
    for (unsigned width = 32; width <= 64; width *= 2)
        for (unsigned right = 0; right <= 1; ++right)
            for (size_t i = 0; i < sizeof dests / sizeof dests[0]; ++i)
                check_rotate_counts(&fixture, mode, width, right, dests[i]);
    printf("System ROL/ROR CL %s PASS (32/64, all CL counts, RCX alias, preserved flags)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference");
}

int main(void) {
    run_matrix(SKR_X64_RUN_REFERENCE);
    run_rotate_matrix(SKR_X64_RUN_REFERENCE);
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    puts("Integer ALU x86-64 hardware oracle vs portable C PASS");
#endif
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        run_matrix(SKR_X64_RUN_NATIVE);
        run_rotate_matrix(SKR_X64_RUN_NATIVE);
    }
    return 0;
}
