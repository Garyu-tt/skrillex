/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Flat System group 2. Reuse the MMU fixture and its empty #PF gate. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main exodus_shift_mmu_main
#include "x64_system_mmu_controls_regression.c"
#undef main

enum { SHL = 4, SHR = 5, SAR = 7 };
enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048,
       ARITH = CF | PF | AF | ZF | SF | OF };
enum CountSource { ONE, IMM8, CL };
enum Target { ACC, COUNT_REG, EXTENDED, HIGH_BYTE, SPL, DISP8, SIB, RIP_REL };

typedef struct {
    uint64_t value, rflags, defined;
} ShiftResult;

static const unsigned groups[] = {SHL, SHR, SAR};
static const uint64_t first_leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
static const uint64_t second_leaf = USER_DATA_PA | PTE_PRESENT | PTE_WRITE;
static const uint64_t mmio_page = USER_DATA_PA + PAGE_SIZE;

static uint64_t flag_mask(uint64_t defined) {
    static const unsigned positions[] = {
        [USIR_FLAG_CARRY] = CF, [USIR_FLAG_PARITY] = PF, [USIR_FLAG_AUXILIARY] = AF,
        [USIR_FLAG_ZERO] = ZF, [USIR_FLAG_SIGN] = SF, [USIR_FLAG_OVERFLOW] = OF
    };
    uint64_t mask = 0;
    for (unsigned i = 0; i < sizeof positions / sizeof positions[0]; ++i)
        if (defined & (UINT64_C(1) << i)) mask |= positions[i];
    return mask;
}

/* Shift one bit at a time. This also models arithmetic sign fill for counts
 * at or beyond the lane width without shifting a C value by its width. */
static ShiftResult model(unsigned group, unsigned bits, unsigned raw, uint64_t input,
                         uint64_t flags, uint64_t defined) {
    const unsigned n = raw & (bits == 64 ? 63u : 31u);
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    uint64_t x = input & mask;
    if (!n) return (ShiftResult){x, flags, defined};
    unsigned carry = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (group == SHL) {
            carry = !!(x & sign);
            x = (x << 1) & mask;
        } else {
            carry = x & 1u;
            x = (x >> 1) | (group == SAR ? x & sign : 0);
        }
    }
    unsigned parity = 1;
    for (unsigned i = 0; i < 8; ++i) parity ^= (unsigned)(x >> i) & 1u;
    const unsigned overflow = group == SHL ? !!((input ^ x) & sign) :
                              group == SHR && (input & sign);
    const unsigned result = carry | (parity * PF) | (!x * ZF) |
                            (!!(x & sign) * SF) | (overflow * OF);
    defined |= (UINT64_C(1) << USIR_FLAG_ZERO) | (UINT64_C(1) << USIR_FLAG_SIGN) |
               (UINT64_C(1) << USIR_FLAG_PARITY) | (UINT64_C(1) << USIR_FLAG_CARRY) |
               (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    defined &= ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    if (n != 1) defined &= ~(UINT64_C(1) << USIR_FLAG_OVERFLOW);
    if (n >= bits && group != SAR) defined &= ~(UINT64_C(1) << USIR_FLAG_CARRY);
    /* The System RFLAGS export writes zero for each undefined USIR bit. */
    flags = (flags & ~(uint64_t)ARITH) | (result & flag_mask(defined));
    return (ShiftResult){x, flags, defined};
}

static uint64_t merge_register(uint64_t old, uint64_t value, unsigned bits, unsigned lane) {
    if (bits >= 32) return value; /* Even a masked-zero dword count clears the high half. */
    const uint64_t mask = ((UINT64_C(1) << bits) - 1) << lane;
    return (old & ~mask) | (value << lane);
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* Seed OF by adding to AL, restore the remaining flags from AH, then snapshot
 * with LAHF/SETO. Fixed DX permits a real high-byte shift without a REX prefix.
 * The host's undefined flag values are deliberately ignored. */
#define HOST_SHIFT(op) \
    __asm__ volatile ("addb $1, %%al\n\tsahf\n\t" op "\n\tlahf\n\tseto %%al" \
                      : "+d"(actual), "+a"(status) : "c"(raw) : "cc")
#define HOST_CASE(group, op) \
    case group: \
        if (lane) HOST_SHIFT(op "b %%cl, %%dh"); \
        else if (bits == 8) HOST_SHIFT(op "b %%cl, %%dl"); \
        else if (bits == 16) HOST_SHIFT(op "w %%cl, %%dx"); \
        else if (bits == 32) HOST_SHIFT(op "l %%cl, %%edx"); \
        else HOST_SHIFT(op "q %%cl, %%rdx"); \
        break

static void check_host(unsigned group, unsigned bits, unsigned raw, unsigned lane,
                       uint64_t input, uint64_t flags, ShiftResult expected) {
    uint64_t actual = input;
    unsigned status = ((unsigned)flags & 255u) << 8 | (flags & OF ? 127u : 0u);
    switch (group) {
    HOST_CASE(SHL, "shl");
    HOST_CASE(SHR, "shr");
    HOST_CASE(SAR, "sar");
    default: assert(0);
    }
    const unsigned result = (status >> 8 & 255u) | ((status & 1u) * OF);
    assert(actual == merge_register(input, expected.value, bits, lane));
    assert(!((result ^ expected.rflags) & flag_mask(expected.defined)));
}
#undef HOST_CASE
#undef HOST_SHIFT

static void verify_model(void) {
    for (unsigned bits = 8; bits <= 64; bits *= 2) {
        const uint64_t sign = UINT64_C(1) << (bits - 1);
        const uint64_t inputs[] = {0, 1, sign, sign - 1, sign | 1, UINT64_MAX, INITIAL_DATA};
        for (unsigned i = 0; i < sizeof groups / sizeof groups[0]; ++i)
            for (unsigned raw = 0; raw < 256; ++raw)
                for (unsigned j = 0; j < sizeof inputs / sizeof inputs[0]; ++j) {
                    const uint64_t flags = j & 1 ? ARITH : 0;
                    const unsigned lane = bits == 8 && (j & 1) ? 8 : 0;
                    const uint64_t input = (inputs[j] << lane) | (lane ? 0xad : 0);
                    const ShiftResult expected = model(groups[i], bits, raw, input >> lane,
                                                       flags, SKR_X64_SYSTEM_DEFINED_FLAGS);
                    check_host(groups[i], bits, raw, lane, input, flags, expected);
                }
    }
    puts("System SHL/SHR/SAR portable model vs x86-64 hardware PASS (all CL values)");
}
#endif

static unsigned encode_shift(uint8_t *code, unsigned group, unsigned bits, enum CountSource source,
                             unsigned raw, enum Target target, uint64_t address,
                             SkrX64SystemState *state) {
    unsigned n = 0;
    const unsigned extension = target == EXTENDED ? 1 : target == SIB ? 3 : 0;
    const unsigned rex = (bits == 64 ? 8 : 0) | extension;
    if (bits == 16) code[n++] = 0x66;
    if (rex || target == SPL) code[n++] = (uint8_t)(0x40 | rex);
    const unsigned opcode = source == ONE ? 0xd0 : source == IMM8 ? 0xc0 : 0xd2;
    code[n++] = (uint8_t)(opcode + (bits != 8));
    const unsigned reg = group << 3;
    switch (target) {
    case ACC:       code[n++] = (uint8_t)(0xc0 | reg); break;
    case COUNT_REG: code[n++] = (uint8_t)(0xc1 | reg); break;
    case EXTENDED:  code[n++] = (uint8_t)(0xc3 | reg); break;
    case HIGH_BYTE: case SPL:
        assert(bits == 8);
        code[n++] = (uint8_t)(0xc4 | reg);
        break;
    case DISP8: /* [rsi+25] */
        state->registers[6] = address - 25;
        code[n++] = (uint8_t)(0x46 | reg);
        code[n++] = 25;
        break;
    case SIB: /* [r11+r9*4-32] */
        state->registers[11] = address + 20;
        state->registers[9] = 3;
        code[n++] = (uint8_t)(0x44 | reg);
        code[n++] = 0x8b;
        code[n++] = 0xe0;
        break;
    case RIP_REL: {
        code[n++] = (uint8_t)(0x05 | reg);
        const uint32_t disp = (uint32_t)(address - (state->rip + n + 4 + (source == IMM8)));
        for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
        break;
    }
    }
    if (source == IMM8) code[n++] = (uint8_t)raw;
    return n;
}

static void set_bytes(uint8_t *first, uint8_t *second, size_t offset, unsigned width,
                      uint64_t value) {
    for (unsigned i = 0; i < width; ++i, ++offset)
        (offset < PAGE_SIZE ? first : second)[offset % PAGE_SIZE] = (uint8_t)(value >> (8 * i));
}

/* Even a zero effective count is a memory RMW. Deny the last participating
 * page, verify that neither page has changed and retry with the real mapping. */
static void check_denials(Fixture *f, SkrX64SystemState *state, SkrX64RunMode mode,
                          uint64_t address, unsigned width, const uint8_t *data,
                          const uint8_t *user_data, const unsigned *calls) {
    const int split = address + width > USER_DATA_VA;
    const uint64_t page = split ? USER_DATA_VA : DATA_VA;
    const uint64_t target = split ? page : address;
    const uint64_t original = split ? second_leaf : first_leaf;
    const uint64_t leaves[] = {0, original & ~PTE_WRITE, mmio_page | PTE_PRESENT | PTE_WRITE};
    const SkrX64SystemState before = *state;
    for (unsigned i = 0; i < 3; ++i) {
        write64(&f->machine, leaf_address(page), leaves[i]);
        if (i < 2) {
            const unsigned error = SKR_X64_MMU_PF_WRITE | (i ? SKR_X64_MMU_PF_PRESENT : 0);
            assert(verify_page_fault(f, state, target, error, mode) == width);
        } else {
            SkrX64RunResult result;
            assert(run(f, &prepared, state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == width);
            assert(result.memory_address == target && !result.instructions && !result.mmio_accesses);
            assert(state->rip == before.rip && state->cr2 == target && state->rflags == before.rflags);
            assert(!memcmp(state->registers, before.registers, sizeof before.registers));
        }
        assert(state->defined_flags == before.defined_flags && !*calls);
        assert(!memcmp(f->data, data, PAGE_SIZE) && !memcmp(f->user_data, user_data, PAGE_SIZE));
        assert(read64(&f->machine, leaf_address(DATA_VA)) == (split ? first_leaf : leaves[i]));
        assert(read64(&f->machine, leaf_address(USER_DATA_VA)) == (split ? leaves[i] : second_leaf));
    }
    write64(&f->machine, leaf_address(page), original);
}

static void check_shift(SkrX64RunMode mode, unsigned group, unsigned bits, enum CountSource source,
                        unsigned raw, enum Target target, uint64_t value, size_t offset,
                        unsigned seed, int deny) {
    Fixture f;
    init_fixture(&f);
    const unsigned width = bits / 8;
    const int memory = target >= DISP8;
    const uint64_t address = DATA_VA + offset;
    const unsigned lane = target == HIGH_BYTE ? 8 : 0;
    const unsigned reg = target == COUNT_REG ? 1 : target == EXTENDED ? 11 : target == SPL ? 4 : 0;
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    write64(&f.machine, leaf_address(DATA_VA), first_leaf);
    write64(&f.machine, leaf_address(USER_DATA_VA), second_leaf);
    SkrX64SystemState state = initial_state(0, CODE_VA);
    state.rflags = ALU_INITIAL_RFLAGS;
    if (seed % 3 == 1) {
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        state.rflags &= ~(uint64_t)ARITH;
    } else if (seed % 3 == 2) {
        state.defined_flags = (UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
        state.rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | CF | OF;
    }
    state.registers[1] = DENIED_DATA;
    if (memory) set_bytes(f.data, f.user_data, offset, width, value);
    else state.registers[reg] = (INITIAL_DATA & ~(mask << lane)) | ((value & mask) << lane);
    if (source == CL)
        state.registers[1] = (state.registers[1] & ~UINT64_C(255)) | raw;
    const unsigned length = encode_shift(f.control, group, bits, source, raw, target, address, &state);
    const uint64_t input = memory ? value : state.registers[reg] >> lane;
    const ShiftResult expected = model(group, bits, raw, input, state.rflags, state.defined_flags);
    uint64_t registers[16];
    memcpy(registers, state.registers, sizeof registers);
    if (!memory) registers[reg] = merge_register(registers[reg], expected.value, bits, lane);
    uint8_t data[PAGE_SIZE], user_data[PAGE_SIZE];
    memcpy(data, f.data, PAGE_SIZE);
    memcpy(user_data, f.user_data, PAGE_SIZE);
    unsigned calls = 0;
    if (deny) {
        assert(memory);
        assert(skr_machine_map_mmio(&f.machine, mmio_page, PAGE_SIZE,
                    SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                    observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
        check_denials(&f, &state, mode, address, width, data, user_data, &calls);
    }
    if (memory) set_bytes(data, user_data, offset, width, expected.value);
    const uint64_t cr2 = state.cr2;
    SkrX64RunResult result;
    const SkrX64RunStatus status = run(&f, &prepared, &state, 1, mode, &result);
    const int wrong_registers = memcmp(registers, state.registers, sizeof registers);
    const int wrong_ram = memcmp(data, f.data, PAGE_SIZE) || memcmp(user_data, f.user_data, PAGE_SIZE);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || state.rflags != expected.rflags ||
        state.defined_flags != expected.defined || wrong_registers || wrong_ram) {
        fprintf(stderr, "shift group=%u bits=%u raw=%u target=%u offset=%zu input=%llx "
                "mode=%u status=%u flags=%llx/%llx defined=%llx/%llx code=",
                group, bits, raw, (unsigned)target, offset, (unsigned long long)input,
                (unsigned)mode, (unsigned)status, (unsigned long long)state.rflags,
                (unsigned long long)expected.rflags, (unsigned long long)state.defined_flags,
                (unsigned long long)expected.defined);
        for (unsigned i = 0; i < length; ++i) fprintf(stderr, "%02x", f.control[i]);
        fputc('\n', stderr);
    }
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(result.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
    assert(!calls && !result.mmio_accesses && state.rip == CODE_VA + length && state.cr2 == cr2);
    assert(result.memory_width == (memory ? width : 0));
    if (memory) assert(result.memory_address == address);
    assert(!wrong_registers && !wrong_ram);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined);
    const uint64_t ad = memory ? PTE_ACCESSED | PTE_DIRTY : 0;
    assert(read64(&f.machine, leaf_address(DATA_VA)) == (first_leaf | ad));
    assert(read64(&f.machine, leaf_address(USER_DATA_VA)) ==
           (second_leaf | (offset + width > PAGE_SIZE ? ad : 0)));
}

static void run_matrix(SkrX64RunMode mode) {
    unsigned executed = 0, faults = 0;
    for (unsigned bits = 8; bits <= 64; bits *= 2) {
        const uint64_t sign = UINT64_C(1) << (bits - 1);
        const uint64_t values[] = {0, 1, sign, sign - 1, UINT64_MAX, INITIAL_DATA};
        const unsigned counts[] = {1, 0, 2, bits - 1, bits, bits + 1, 31, 32, 33, 63, 64, 65, 255};
        for (unsigned g = 0; g < sizeof groups / sizeof groups[0]; ++g) {
            for (enum CountSource source = ONE; source <= CL; ++source) {
                for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; ++i) {
                    const unsigned raw = counts[i];
                    if (source == ONE && i) break;
                    int duplicate = 0;
                    for (unsigned j = 0; j < i; ++j) duplicate |= counts[j] == raw;
                    if (duplicate) continue;
                    for (enum Target target = ACC; target <= RIP_REL; ++target) {
                        if (bits != 8 && (target == HIGH_BYTE || target == SPL)) continue;
                        for (unsigned j = 0; j < sizeof values / sizeof values[0]; ++j) {
                            check_shift(mode, groups[g], bits, source, raw, target, values[j],
                                        DATA_OFFSET + j, j, 0);
                            ++executed;
                        }
                    }
                    /* Exercise a full-width access, every split, and masked zero. */
                    if (raw == 0 || raw == 1 || raw == bits || raw == 255) {
                        for (unsigned left = 1; left <= bits / 8; ++left) {
                            check_shift(mode, groups[g], bits, source, raw, SIB, INITIAL_DATA,
                                        PAGE_SIZE - left, left, 1);
                            ++executed;
                            faults += 3;
                        }
                    }
                }
            }
        }
    }
    printf("System SHL/SHR/SAR %s PASS (%u instructions, %u fault/MMIO)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", executed, faults);
}

int main(void) {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    verify_model();
#endif
    run_matrix(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        run_matrix(SKR_X64_RUN_NATIVE);
    return 0;
}
