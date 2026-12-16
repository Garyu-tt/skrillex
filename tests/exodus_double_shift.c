/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Flat System SHLD/SHRD with an independent bit-serial reference. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main exodus_double_shift_fixture_main
#include "x64_system_mmu_controls_regression.c"
#undef main

enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048,
       ARITH = CF | PF | AF | ZF | SF | OF };
enum Form { EXTENDED, SAME, DEST_CL, SRC_CL, RIP_REL, SIB, ADDR_ALIAS, MEM_CL, FORMS };
typedef struct Expected {
    uint64_t value, flags, defined, check_flags;
    int check_value;
} Expected;

static Expected model(unsigned bits, unsigned right, unsigned raw, uint64_t dst,
                      uint64_t src, uint64_t flags, uint64_t defined) {
    const unsigned n = raw & (bits == 64 ? 63u : 31u);
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    uint64_t x = dst & mask, y = src & mask;
    if (!n) return (Expected){x, flags, defined, UINT64_MAX, 1};
    flags &= ~(uint64_t)ARITH;
    if (n > bits) {
        /* Only a 16-bit operand can reach this case. All arithmetic flags
         * and the result lane are undefined, including CF. */
        return (Expected){0, flags, defined & (UINT64_C(1) << USIR_FLAG_DIRECTION),
                          ~(uint64_t)ARITH, 0};
    }
    unsigned carry = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (right) {
            carry = x & 1u;
            x = (x >> 1) | ((y & 1u) ? sign : 0);
            y >>= 1;
        } else {
            carry = !!(x & sign);
            x = ((x << 1) & mask) | !!(y & sign);
            y = (y << 1) & mask;
        }
    }
    unsigned parity = 1;
    for (unsigned i = 0; i < 8; ++i) parity ^= (x >> i) & 1u;
    flags |= carry | parity * PF | (!x * ZF) | (!!(x & sign) * SF);
    defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    uint64_t check = ~(uint64_t)AF;
    if (n == 1) {
        if ((x ^ dst) & sign) flags |= OF;
    } else {
        check &= ~(uint64_t)OF;
        defined &= ~(UINT64_C(1) << USIR_FLAG_OVERFLOW);
    }
    return (Expected){x, flags, defined, check, 1};
}

static uint64_t merge(uint64_t old, uint64_t value, unsigned bits, int memory) {
    /* A dword register write clears the high half even at masked count zero. */
    const uint64_t mask = UINT64_MAX >> (64 - bits);
    return (bits == 32 && !memory ? 0 : old & ~mask) | value;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* Use the host CL form for all 256 counts. Both guest encodings are then
 * checked against the same portable model, including count 16 on words. */
#define HOST(op) \
    __asm__ volatile ("addb $1, %%al\n\tsahf\n\t" op "\n\tlahf\n\tseto %%al" \
                      : "+d"(actual), "+a"(status) : "c"(raw), "S"(src) : "cc")
#define HOST_SIZE(op) do { \
    if (bits == 16) HOST(op "w %%cl, %%si, %%dx"); \
    else if (bits == 32) HOST(op "l %%cl, %%esi, %%edx"); \
    else HOST(op "q %%cl, %%rsi, %%rdx"); \
} while (0)

static void oracle(unsigned bits, unsigned right, unsigned raw, uint64_t dst,
                   uint64_t src, uint64_t flags, Expected expected) {
    uint64_t actual = dst;
    unsigned status = ((unsigned)flags & 255u) << 8 | (flags & OF ? 127u : 0u);
    if (right) HOST_SIZE("shrd");
    else HOST_SIZE("shld");
    unsigned observed = ((status >> 8) & 0xd5) | ((status & 1u) * OF);
    assert(!((observed ^ expected.flags) & ARITH & expected.check_flags));
    if (expected.check_value) assert(actual == merge(dst, expected.value, bits, 0));
}
#undef HOST_SIZE
#undef HOST

static void verify_model(void) {
    for (unsigned bits = 16; bits <= 64; bits *= 2)
        for (unsigned right = 0; right < 2; ++right)
            for (unsigned raw = 0; raw < 256; ++raw)
                for (unsigned seed = 0; seed < 2; ++seed) {
                    uint64_t dst = seed ? INITIAL_DATA : ~INITIAL_DATA;
                    uint64_t src = seed ? STORED_DATA : ~STORED_DATA;
                    unsigned flags = seed ? ARITH : 0;
                    oracle(bits, right, raw, dst, src, flags,
                           model(bits, right, raw, dst, src, flags,
                                 SKR_X64_SYSTEM_DEFINED_FLAGS));
                }
    puts("SHLD/SHRD bit-serial model vs AMD64 hardware, all CL counts: PASS");
}
#endif

/* REX.R/X/B select r10, r9 and r11 in the scaled form. */
static const unsigned source[FORMS] = {10, 7, 2, 1, 6, 10, 7, 1};
static const unsigned destination[FORMS] = {11, 7, 1, 0};

static unsigned encode(uint8_t *code, unsigned bits, unsigned right, unsigned cl,
                       unsigned raw, enum Form form, uint64_t address, SkrX64SystemState *s) {
    static const uint8_t modrm[FORMS] = {0xd3, 0xff, 0xd1, 0xc8, 0x35, 0x54, 0x3f, 0x0b};
    const unsigned rex = (bits == 64 ? 8 : 0) | (form == SIB ? 7 : form == EXTENDED ? 5 : 0);
    unsigned n = 0;
    if (bits == 16) code[n++] = 0x66;
    if (rex) code[n++] = (uint8_t)(0x40 | rex);
    code[n++] = 0x0f;
    code[n++] = (uint8_t)(0xa4 | (right << 3) | cl);
    code[n++] = modrm[form];
    if (form == RIP_REL) {
        const uint32_t disp = (uint32_t)(address - (s->rip + n + 4 + !cl));
        for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
    } else if (form == SIB) {
        s->registers[11] = address + 20;
        s->registers[9] = 3;
        code[n++] = 0x8b;
        code[n++] = 0xe0;
    } else if (form == ADDR_ALIAS) s->registers[7] = address;
    else if (form == MEM_CL) s->registers[3] = address;
    if (cl) s->registers[1] = (s->registers[1] & ~UINT64_C(255)) | raw;
    else code[n++] = (uint8_t)raw;
    return n;
}

static const uint64_t leaf0 = DATA_PA | PTE_PRESENT | PTE_WRITE;
static const uint64_t leaf1 = USER_DATA_PA | PTE_PRESENT | PTE_WRITE;

static void deny_last_page(Fixture *f, SkrX64RunMode mode, SkrX64SystemState initial,
                           uint64_t address, unsigned bytes, unsigned *calls) {
    const uint64_t mmio = UINT64_C(0x860000000);
    const int split = address + bytes > USER_DATA_VA;
    const uint64_t page = split ? USER_DATA_VA : DATA_VA;
    const uint64_t target = split ? page : address;
    const uint64_t leaf = split ? leaf1 : leaf0;
    const uint64_t denied[] = {0, leaf & ~PTE_WRITE, mmio | PTE_PRESENT | PTE_WRITE};
    assert(skr_machine_map_mmio(&f->machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    uint8_t a[PAGE_SIZE], b[PAGE_SIZE];
    memcpy(a, f->data, sizeof a);
    memcpy(b, f->user_data, sizeof b);
    for (unsigned i = 0; i < 3; ++i) {
        SkrX64SystemState s = initial;
        write64(&f->machine, leaf_address(page), denied[i]);
        if (i < 2) {
            unsigned error = SKR_X64_MMU_PF_WRITE | (i ? SKR_X64_MMU_PF_PRESENT : 0);
            assert(verify_page_fault(f, &s, target, error, mode) == bytes);
        } else {
            SkrX64RunResult r;
            assert(run(f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_MEMORY_FAULT);
            assert(r.memory_status == SKR_MACHINE_NOT_RAM && r.memory_width == bytes);
            assert(r.memory_address == target && !r.instructions && !r.mmio_accesses);
            assert(s.rip == initial.rip && s.rflags == initial.rflags);
            assert(!memcmp(s.registers, initial.registers, sizeof s.registers));
        }
        assert(!*calls && s.defined_flags == initial.defined_flags);
        assert(!memcmp(a, f->data, sizeof a) && !memcmp(b, f->user_data, sizeof b));
        assert(read64(&f->machine, leaf_address(DATA_VA)) == (split ? leaf0 : denied[i]));
        assert(read64(&f->machine, leaf_address(USER_DATA_VA)) == (split ? denied[i] : leaf1));
    }
    write64(&f->machine, leaf_address(page), leaf);
}

static void check(SkrX64RunMode mode, unsigned bits, unsigned right, unsigned cl,
                  unsigned raw, enum Form form, unsigned seed) {
    Fixture f;
    init_fixture(&f);
    write64(&f.machine, leaf_address(DATA_VA), leaf0);
    write64(&f.machine, leaf_address(USER_DATA_VA), leaf1);
    const unsigned bytes = bits / 8;
    const int memory = form >= RIP_REL;
    const uint64_t address = form == SIB ? USER_DATA_VA - bytes / 2 : DATA_VA + DATA_OFFSET;
    const unsigned reg = destination[form];
    const uint64_t dst = seed == 0 ? INITIAL_DATA : seed == 1 ? ~INITIAL_DATA : 0;
    const uint64_t src = seed == 0 ? STORED_DATA : seed == 1 ? ~STORED_DATA : 0;
    SkrX64SystemState s = initial_state(0, CODE_VA);
    s.rflags = ALU_INITIAL_RFLAGS;
    if (seed == 1) {
        s.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        s.rflags &= ~(uint64_t)ARITH;
    }
    s.registers[source[form]] = src;
    if (!memory) s.registers[reg] = dst;
    uint8_t *lane[8];
    for (unsigned i = 0; i < 8; ++i) {
        uint64_t at = address + i;
        lane[i] = at < USER_DATA_VA ? f.data + (at - DATA_VA) : f.user_data + (at - USER_DATA_VA);
        *lane[i] = (uint8_t)(dst >> (8 * i));
    }
    unsigned size = encode(f.control, bits, right, cl, raw, form, address, &s);
    uint64_t old = memory ? dst : s.registers[reg];
    Expected e = model(bits, right, raw, old, s.registers[source[form]], s.rflags, s.defined_flags);
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    oracle(bits, right, raw, old, s.registers[source[form]], s.rflags, e);
#endif
    unsigned calls = 0;
    if (memory && !seed && raw <= 1) deny_last_page(&f, mode, s, address, bytes, &calls);
    uint64_t regs[16];
    memcpy(regs, s.registers, sizeof regs);
    uint64_t stored = dst;
    if (memory) stored = merge(dst, e.value, bits, 1);
    else regs[reg] = merge(old, e.value, bits, 0);
    SkrX64RunResult r;
    SkrX64RunStatus status = run(&f, &prepared, &s, 1, mode, &r);
    uint64_t observed = 0;
    for (unsigned i = 0; i < 8; ++i) observed |= (uint64_t)*lane[i] << (8 * i);
    const uint64_t ignored = e.check_value ? 0 : UINT64_C(0xffff);
    int wrong_regs = 0;
    for (unsigned i = 0; i < 16; ++i) {
        uint64_t skip = !memory && i == reg ? ignored : 0;
        if ((regs[i] ^ s.registers[i]) & ~skip) wrong_regs = 1;
    }
    int wrong_memory = ((observed ^ stored) & ~(memory ? ignored : 0)) != 0;
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || ((s.rflags ^ e.flags) & e.check_flags) ||
        s.defined_flags != e.defined || wrong_regs || wrong_memory)
        fprintf(stderr, "SH%s bits=%u %s=%u form=%u seed=%u mode=%d status=%d "
                        "flags=%llx/%llx defined=%llx/%llx\n",
                right ? "RD" : "LD", bits, cl ? "CL" : "imm", raw, (unsigned)form, seed,
                (int)mode, (int)status, (unsigned long long)s.rflags, (unsigned long long)e.flags,
                (unsigned long long)s.defined_flags, (unsigned long long)e.defined);
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == CODE_VA + size && s.cr2 == INITIAL_CR2 && !r.mmio_accesses && !calls);
    assert(r.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
    assert(r.memory_width == (memory ? bytes : 0));
    if (memory) assert(r.memory_address == address);
    assert(!((s.rflags ^ e.flags) & e.check_flags) && s.defined_flags == e.defined);
    assert(!wrong_regs && !wrong_memory);
    uint64_t ad = memory ? PTE_ACCESSED | PTE_DIRTY : 0;
    assert(read64(&f.machine, leaf_address(DATA_VA)) == (leaf0 | ad));
    assert(read64(&f.machine, leaf_address(USER_DATA_VA)) == (leaf1 | (form == SIB ? ad : 0)));
}

static void matrix(SkrX64RunMode mode) {
    const unsigned counts[] = {0, 1, 2, 7, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 255};
    unsigned cases = 0;
    for (unsigned bits = 16; bits <= 64; bits *= 2)
        for (unsigned right = 0; right < 2; ++right)
            for (unsigned cl = 0; cl < 2; ++cl)
                for (enum Form form = EXTENDED; form < FORMS; ++form)
                    for (size_t i = 0; i < sizeof counts / sizeof counts[0]; ++i)
                        for (unsigned seed = 0; seed < 3; ++seed) {
                            check(mode, bits, right, cl, counts[i], form, seed);
                            ++cases;
                        }
    printf("System SHLD/SHRD %s: %u cases, register aliases, split RAM and faults PASS\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", cases);
}

int main(void) {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    verify_model();
#endif
    matrix(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        matrix(SKR_X64_RUN_NATIVE);
    return 0;
}
