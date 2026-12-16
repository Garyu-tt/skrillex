/* SPDX-License-Identifier: GPL-3.0-or-later */
/* System-mode memory CMPXCHG without LOCK. Reuse the paged CPU fixture. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main exodus_mmu_controls_main
#include "x64_system_mmu_controls_regression.c"
#undef main

enum Form { BASE, SCALED, RIP_REL, HIGH_AH, REX_SPL };

static unsigned encode(uint8_t *code, SkrX64SystemState *s, unsigned width,
                       unsigned prefix, enum Form form, uint64_t *source) {
    s->segment_bases.fs = 0x1000;
    s->segment_bases.gs = 0x10000;
    const uint64_t base = prefix == 0x64 ? s->segment_bases.fs :
                          prefix == 0x65 ? s->segment_bases.gs : 0;
    const uint64_t offset = DATA_VA + DATA_OFFSET - base;
    unsigned n = 0;
    if (prefix) code[n++] = (uint8_t)prefix;
    if (width == 2) code[n++] = 0x66;
    unsigned rex = (width == 8 ? 8 : 0) | (form == SCALED ? 7 : 0);
    if (rex || form == REX_SPL || (form == RIP_REL && width == 1))
        code[n++] = (uint8_t)(0x40 | rex); /* SIL instead of DH in the byte RIP form */
    code[n++] = 0x0f;
    code[n++] = width == 1 ? 0xb0 : 0xb1;
    *source = STORED_DATA;
    switch (form) {
    case BASE: /* [rdi], rcx */
        s->registers[7] = offset;
        s->registers[1] = *source;
        code[n++] = 0x0f;
        break;
    case SCALED: /* [r11+r9*4-32], r10 */
        s->registers[11] = offset + 20;
        s->registers[9] = 3;
        s->registers[10] = *source;
        code[n++] = 0x54;
        code[n++] = 0x8b;
        code[n++] = 0xe0;
        break;
    case RIP_REL: { /* [rip+disp32], rsi */
        s->registers[6] = *source;
        code[n++] = 0x35;
        uint32_t disp = (uint32_t)(offset - (s->rip + n + 4));
        for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(disp >> (8 * i));
        break;
    }
    case HIGH_AH: case REX_SPL: /* same ModR/M; REX selects SPL instead of AH */
        assert(width == 1);
        s->registers[6] = offset;
        s->registers[4] = *source;
        if (form == HIGH_AH) *source = s->registers[0] >> 8;
        code[n++] = 0x26;
        break;
    }
    return n;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
/* Save all 64 bits of RAX before LAHF and SETO overwrite AX. */
#define HOST_CMPXCHG(op) \
    __asm__ volatile (op " %3, %0\n\tmovq %%rax, %2\n\tlahf\n\tseto %%al" \
                      : "+m"(memory), "+a"(acc), "=r"(after) : "r"(src) : "cc")
static void check_host(unsigned width, uint64_t acc, uint64_t memory, uint64_t source,
                       uint64_t next_acc, uint64_t next_memory, unsigned flags) {
    uint64_t after;
    switch (width) {
    case 1: { uint8_t src = (uint8_t)source; HOST_CMPXCHG("cmpxchgb"); break; }
    case 2: { uint16_t src = (uint16_t)source; HOST_CMPXCHG("cmpxchgw"); break; }
    case 4: { uint32_t src = (uint32_t)source; HOST_CMPXCHG("cmpxchgl"); break; }
    default: { uint64_t src = source; HOST_CMPXCHG("cmpxchgq"); break; }
    }
    assert(after == next_acc && memory == next_memory);
    assert((((acc >> 8) & 0xd5) | ((acc & 1) << 11)) == flags);
}
#undef HOST_CMPXCHG
#endif

static unsigned check_form(SkrX64RunMode mode, unsigned width, unsigned prefix, enum Form form) {
    const uint64_t mask = UINT64_MAX >> (64 - 8 * width), sign = (mask >> 1) + 1;
    const uint64_t leaf = DATA_PA | PTE_PRESENT, slot = DATA_PA + DATA_OFFSET;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct { uint64_t acc, prior; unsigned flags; } samples[] = {
        {0x33, 0x33, 0x44}, {0, 1, 0x95}, {sign - 1, sign, 0x885},
        {sign, 1, width == 1 ? 0x810 : 0x814}
    };
    Fixture f;
    init_fixture(&f);
    for (unsigned i = 0; i < sizeof samples / sizeof samples[0]; ++i) {
        const uint64_t acc = (UINT64_C(0xdeadbeef8123e500) & ~mask) | samples[i].acc;
        const uint64_t memory = (INITIAL_DATA & ~mask) | samples[i].prior;
        SkrX64SystemState s = initial_state(0, CODE_VA);
        s.rflags = ALU_INITIAL_RFLAGS;
        s.registers[0] = acc;
        uint64_t source;
        unsigned length = encode(f.control, &s, width, prefix, form, &source);
        write64(&f.machine, slot, memory);
        write64(&f.machine, slot + 8, DENIED_DATA);
        /* Even a mismatch must request write permission before changing RAX. */
        if (i == 1) {
            write64(&f.machine, leaf_address(DATA_VA), leaf);
            SkrX64SystemState denied = s;
            assert(verify_page_fault(&f, &denied, DATA_VA + DATA_OFFSET,
                        SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT, mode) == width);
            assert(read64(&f.machine, slot) == memory);
            assert(read64(&f.machine, leaf_address(DATA_VA)) == leaf);
        }
        write64(&f.machine, leaf_address(DATA_VA), leaf | PTE_WRITE);
        uint64_t expected[16];
        memcpy(expected, s.registers, sizeof expected);
        int equal = samples[i].acc == samples[i].prior;
        if (!equal) expected[0] = (width < 4 ? acc & ~mask : 0) | samples[i].prior;
        uint64_t stored = equal ? (memory & ~mask) | (source & mask) : memory;
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
        check_host(width, acc, memory, source, expected[0], stored, samples[i].flags);
#endif
        SkrX64RunResult r;
        SkrX64RunStatus status = run(&f, &prepared, &s, 1, mode, &r);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || s.registers[0] != expected[0] ||
            s.rflags != (preserved | samples[i].flags) || read64(&f.machine, slot) != stored)
            fprintf(stderr, "CMPXCHG width=%u prefix=%02x form=%d sample=%u status=%d\n",
                    width, prefix, (int)form, i, (int)status);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == CODE_VA + length);
        assert(r.memory_address == DATA_VA + DATA_OFFSET && r.memory_width == width);
        assert(!memcmp(s.registers, expected, sizeof expected));
        assert(s.rflags == (preserved | samples[i].flags));
        assert(s.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(&f.machine, slot) == stored && read64(&f.machine, slot + 8) == DENIED_DATA);
        assert(read64(&f.machine, leaf_address(DATA_VA)) ==
               (leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks == 1);
    }
    return sizeof samples / sizeof samples[0];
}

static void matrix(SkrX64RunMode mode) {
    const unsigned prefixes[] = {0, 0x64, 0x65};
    unsigned cases = 0;
    for (unsigned p = 0; p < sizeof prefixes / sizeof prefixes[0]; ++p)
        for (unsigned width = 1; width <= 8; width *= 2)
            for (enum Form form = BASE; form <= (width == 1 ? REX_SPL : RIP_REL); ++form)
                cases += check_form(mode, width, prefixes[p], form);
    printf("System CMPXCHG without LOCK %s PASS (%u cases, 8/16/32/64, flat/FS/GS, write faults)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", cases);
}

int main(void) {
    matrix(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        matrix(SKR_X64_RUN_NATIVE);
    return 0;
}
