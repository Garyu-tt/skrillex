#include "x64_now_supported.h"
/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Guest transaction tests share only the memory/value fixture with the corpus. */
static const uint8_t *family_code(unsigned family) {
    return family == 0 ? code32 : family == 1 ? code64 : family == 2 ? code80 : store80;
}
static unsigned family_width(unsigned family) { return family == 0 ? 4 : family == 1 ? 8 : 10; }
static Raw80 special_value(unsigned family) {
    Raw80 raw = {{0}};
    if (family == 0) put64(raw.bytes, 0x7f800001);
    else if (family == 1) put64(raw.bytes, UINT64_C(0x7ff0000000000001));
    else { put64(raw.bytes, UINT64_C(0x0123456789abcdef)); raw.bytes[8] = 0x34; raw.bytes[9] = 0x92; }
    return raw;
}
static void fp_unchanged(const SkrX64SystemState *s, const SkrX64SystemState *before) {
    assert(!memcmp(&s->x87, &before->x87, sizeof s->x87));
    assert(!memcmp(&s->fx, &before->fx, sizeof s->fx));
}
enum { X87_IDT_OFFSET = 0x500 };
static SkrX64SystemConfig x87_config(Fixture *f) {
    install_fault_gates(f);
    const uint64_t handler = CODE_VA + HANDLER_OFFSET;
    const unsigned vectors[] = {7,12,13,14,16};
    for (unsigned i = 0; i < sizeof vectors / sizeof vectors[0]; ++i) {
        const unsigned vector = vectors[i];
        put64(f->meta + X87_IDT_OFFSET + vector * 16, (handler & 0xffff) | ((uint64_t)KERNEL_CS << 16) |
              (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32));
        put64(f->meta + X87_IDT_OFFSET + vector * 16 + 8, handler >> 32);
    }
    SkrX64SystemConfig c = config(f, 1);
    c.idt.idtr_base = META_VA + X87_IDT_OFFSET;
    c.idt.limit = 17 * 16 - 1;
    return c;
}
static SkrX64RunStatus run_with_gates(Fixture *f, SkrX64SystemState *s, const uint8_t *code,
                                      size_t size, size_t budget, SkrX64RunMode mode, SkrX64RunResult *r) {
    const SkrX64SystemConfig c = x87_config(f);
    memcpy(f->code + s->rip - CODE_VA, code, size);
    return skr_x64_run_system(&f->machine, &f->paging, &c, CODE_VA, sizeof f->code, s, budget, mode, r);
}
static void check_frame(const Fixture *f, const SkrX64SystemState *s,
                         const SkrX64SystemState *before, const SkrX64RunResult *r,
                         unsigned vector, uint64_t fault_rip, uint64_t error, size_t retired) {
    const unsigned has_code = vector == 12 || vector == 13 || vector == 14;
    assert(r->exception_entries == 1 && r->interrupt_vector == vector && r->instructions == retired);
    assert(s->cs == KERNEL_CS && s->rip == CODE_VA + HANDLER_OFFSET + 1 && s->halted);
    const size_t at = PAGE - 16 - (5 + has_code) * 8;
    if (has_code) assert(get64(f->stack + at) == error);
    const size_t frame = at + has_code * 8;
    assert(get64(f->stack + frame) == fault_rip && get64(f->stack + frame + 8) == USER_CS);
    assert(get64(f->stack + frame + 16) == (before->rflags | SKR_X64_INTERRUPT_RFLAGS_RF));
    assert(get64(f->stack + frame + 24) == before->registers[4] && get64(f->stack + frame + 32) == USER_SS);
    assert(f->stack[at - 1] == 0x5a && f->stack[frame + 40] == 0x5a);
    for (unsigned i = 0; i < 16; ++i) if (i != 4) assert(s->registers[i] == before->registers[i]);
    assert(!r->mmio_accesses && !f->mmio_calls);
}
static void memory_faults(SkrX64RunMode mode) {
    for (unsigned family = 0; family < 4; ++family)
    for (unsigned split = 1; split < family_width(family); ++split)
    for (unsigned full = 0; full < 2; ++full)
    for (unsigned unmasked = 0; unmasked < 2; ++unmasked)
    for (unsigned failure = 0; failure < 6; ++failure) {
        if ((failure == 2 || failure == 5) && family != 3) continue;
        Fixture f; init(&f);
        const Raw80 raw = special_value(family);
        SkrX64SystemState s = value_state(5, full, 0x37f ^ unmasked, &raw, family == 3);
        s.registers[2] = DATA_VA + PAGE - split;
        memcpy(f.data + PAGE - split, raw.bytes, 10);
        s.cr2 = UINT64_C(0xbadc0ffee);
        const SkrX64SystemState before = s;
        uint8_t memory[sizeof f.data]; memcpy(memory, f.data, sizeof memory);
        if (failure == 0) pte(&f, DATA_VA + PAGE, 0);
        if (failure == 1) pte(&f, DATA_VA + PAGE, leaf(&f, DATA_VA + PAGE) & ~PTE_U);
        if (failure == 2) pte(&f, DATA_VA + PAGE, leaf(&f, DATA_VA + PAGE) & ~PTE_W);
        if (failure == 3) pte(&f, DATA_VA + PAGE, UINT64_C(0x670000000) | PTE_P | PTE_U | PTE_W);
        if (failure == 4) pte(&f, DATA_VA + PAGE, MMIO_PA | PTE_P | PTE_U | PTE_W);
        if (failure == 5) {
            assert(skr_machine_map_ram(&f.machine, UINT64_C(0x670000000), f.data + PAGE, PAGE,
                                       SKR_MACHINE_READ) == SKR_MACHINE_OK);
            pte(&f, DATA_VA + PAGE, UINT64_C(0x670000000) | PTE_P | PTE_U | PTE_W);
        }
        SkrX64RunResult r;
        const SkrX64RunStatus status = run_with_gates(&f, &s, family_code(family), 2, 1, mode, &r);
        if (failure < 3) {
            const unsigned error = SKR_X64_MMU_PF_USER | (family == 3 ? SKR_X64_MMU_PF_WRITE : 0) |
                                   (failure ? SKR_X64_MMU_PF_PRESENT : 0);
            assert(status == SKR_X64_RUN_HALTED);
            check_frame(&f, &s, &before, &r, 14, before.rip, error, 1);
            assert(s.cr2 == DATA_VA + PAGE && r.mmu.page_fault_error == error);
        } else {
            assert(status == SKR_X64_RUN_MEMORY_FAULT && !r.instructions && !r.exception_entries);
            assert(s.rip == before.rip && s.cr2 == before.cr2);
            unchanged(&s, &before);
        }
        fp_unchanged(&s, &before);
        assert(!memcmp(f.data, memory, sizeof memory) && !r.mmio_accesses && !f.mmio_calls);
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && !(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        assert(r.memory_address == DATA_VA + PAGE && r.memory_width == family_width(family));
        ++control_cases;
    }
}
static void priority_faults(SkrX64RunMode mode) {
    for (unsigned family = 0; family < 4; ++family)
    for (unsigned bits = 1; bits < 8; ++bits)
    for (unsigned bad_address = 0; bad_address < 2; ++bad_address) {
        Fixture f; init(&f); const Raw80 raw = special_value(family);
        SkrX64SystemState s = value_state(3, family != 3, 0x37e, &raw, family == 3);
        if (bits & 1u) f.paging.cr0_extra_flags |= SKR_X64_CR0_EM;
        if (bits & 2u) f.paging.cr0_extra_flags |= SKR_X64_CR0_TS;
        if (bits & 4u) s.x87.status |= 0x8081;
        f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
        s.registers[2] = bad_address ? UINT64_C(0x800000000000) : DATA_VA;
        s.cr2 = UINT64_C(0xbadc0ffee);
        pte(&f, DATA_VA, MMIO_PA | PTE_P | PTE_U | PTE_W);
        const SkrX64SystemState before = s;
        SkrX64RunResult r;
        assert(run_with_gates(&f, &s, family_code(family), 2, 1, mode, &r) == SKR_X64_RUN_HALTED);
        check_frame(&f, &s, &before, &r, bits & 3u ? 7 : 16, before.rip, 0, 1);
        fp_unchanged(&s, &before);
        assert(s.cr2 == before.cr2 && !(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
        ++control_cases;
    }
}
/* Independent instruction encoder for base, SIB, RIP and segment cases. */
static size_t address_code(unsigned family, unsigned form, uint8_t out[16],
                             uint64_t address, SkrX64SystemState *s) {
    size_t n = 0;
    const unsigned group = family >= 2 ? family == 2 ? 0x28 : 0x38 : 0;
    if (form == 9 || form == 12 || form == 13) out[n++] = 0x64;
    if (form == 10) out[n++] = 0x65;
    if (form == 1) out[n++] = 0x4c; /* W and R do not change x87 width/group. */
    if (form == 2) out[n++] = 0x49;
    if (form == 5 || form == 6) out[n++] = 0x41;
    if (form == 7) out[n++] = 0x4f;
    if (form == 11) out[n++] = 0x42;
    out[n++] = family_code(family)[0];
    if (form == 3 || form == 5) {
        out[n++] = (uint8_t)(group | 4); out[n++] = 0x24;
        s->registers[form == 3 ? 4 : 12] = address;
    } else if (form == 4 || form == 6 || form == 10) {
        out[n++] = (uint8_t)(group | 0x45); out[n++] = 0xf9;
        s->registers[form == 6 ? 13 : 5] = address + 7;
        if (form == 10) { s->segment_bases.gs = 0x2000; s->registers[5] -= 0x2000; }
    } else if (form == 7) {
        out[n++] = (uint8_t)(group | 0x44); out[n++] = 0xac; out[n++] = 7;
        s->registers[12] = address - 19; s->registers[13] = 3;
    } else if (form == 8 || form == 11) {
        out[n++] = (uint8_t)(group | (form == 8 ? 5 : 4));
        if (form == 11) { out[n++] = 0x95; s->registers[10] = 3; }
        const uint32_t displacement = (uint32_t)(address - (form == 8 ? s->rip + n + 4 : 12));
        for (unsigned i = 0; i < 4; ++i) out[n++] = (uint8_t)(displacement >> (8u * i));
    } else {
        out[n++] = (uint8_t)(group | 2);
        s->registers[form == 2 ? 10 : 2] = address;
        if (form == 9 || form == 12 || form == 13) {
            s->segment_bases.fs = form == 12 ? UINT64_C(0xfffffffffffff000) : form == 13 ? UINT64_C(0x7fff00000000) : 0x1000;
            s->registers[2] -= s->segment_bases.fs;
        }
    }
    return n;
}
static void addresses(SkrX64RunMode mode) {
    for (unsigned family = 0; family < 4; ++family)
    for (unsigned form = 0; form < 14; ++form) {
        Fixture f; init(&f); const Raw80 raw = special_value(family);
        SkrX64SystemState s = value_state(6, family == 3, 0x37f, &raw, family == 3);
        s.ds = 0x43; s.fs = 0x53; s.gs = 0x63;
        const uint64_t address = DATA_VA + 0x101 + (form == 13 ? UINT64_C(0x7fff00000000) : 0);
        if (form == 13) {
            for (unsigned level = 0; level < 3; ++level)
                put64(f.tables + table_offset(level, address),
                      (TABLE_PA + (level + 1) * PAGE) | PTE_P | PTE_U | PTE_W);
            pte(&f, address, DATA_PA | PTE_P | PTE_U | PTE_W);
        }
        uint8_t code[16]; const size_t size = address_code(family, form, code, address, &s);
        Raw80 memory = raw; if (family == 3) memset(&memory, 0xa5, sizeof memory);
        memcpy(f.data + 0x101, memory.bytes, 10);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, code, size, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == before.rip + size && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers) && s.rflags == before.rflags);
        assert(s.x87.operand_offset == (uint32_t)address && s.fx.operand_high == (uint32_t)(address >> 32));
        const unsigned selector = form == 3 || form == 4 ? USER_SS : form == 10 ? before.gs :
                                  form == 9 || form == 12 || form == 13 ? before.fs : before.ds;
        assert(s.x87.operand_selector == selector);
        const SkrX64SystemInstruction decoded = skr_x64_decode_system(code, size, before.rip);
        assert(decoded.length == size && decoded.width == family_width(family));
        assert(s.x87.ip_selector_opcode == (decoded.immediate << 16 | USER_CS));
#if defined(__x86_64__)
        native_compare(&before, &s, memory, f.data + 0x101, family_width(family), family == 3);
#endif
        ++control_cases;
    }
    for (unsigned family = 0; family < 4; ++family)
    for (unsigned form = 0; form < 11; ++form) {
        Fixture f; init(&f); const Raw80 raw = special_value(family);
        SkrX64SystemState s = value_state(1, family != 3, 0x37e, &raw, family == 3);
        s.cr2 = UINT64_C(0xbadc0ffee);
        const uint64_t address = UINT64_C(0x800000000000) - (form == 0 ? 1 : 0);
        if (form == 8) continue; /* RIP-relative disp32 cannot reach this boundary. */
        uint8_t code[16]; const size_t size = address_code(family, form, code, address, &s);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run_with_gates(&f, &s, code, size, 1, mode, &r) == SKR_X64_RUN_HALTED);
        check_frame(&f, &s, &before, &r, form == 3 || form == 4 ? 12 : 13, before.rip, 0, 1);
        fp_unchanged(&s, &before);
        assert(s.cr2 == before.cr2 && !s.page_fault_active);
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && !(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        ++control_cases;
    }
}
static void deferred_faults(SkrX64RunMode mode) {
    for (unsigned kind = 0; kind < 6; ++kind)
    for (unsigned next_wait = 0; next_wait < 2; ++next_wait) {
        const unsigned family = kind < 2 ? kind : kind < 4 ? kind - 2 : kind == 4 ? 2 : 3;
        Fixture f; init(&f); Raw80 raw = special_value(family);
        if (kind == 2 || kind == 3) { memset(&raw, 0, sizeof raw); raw.bytes[0] = 1; }
        SkrX64SystemState s = value_state(4, kind == 4, kind == 2 || kind == 3 ? 0x37d : 0x37e, &raw, family == 3);
        s.registers[2] = DATA_VA + 0x101;
        s.registers[1] = DATA_VA + PAGE;
        pte(&f, DATA_VA + PAGE, MMIO_PA | PTE_P | PTE_U | PTE_W);
        memcpy(f.data + 0x101, raw.bytes, 10);
        const SkrX64SystemState before = s;
        uint8_t code[4]; memcpy(code, family_code(family), 2);
        code[2] = next_wait ? 0x9b : 0xdb; code[3] = 0x29;
        SkrX64RunResult r;
        assert(run_with_gates(&f, &s, code, next_wait ? 3 : 4, 3, mode, &r) == SKR_X64_RUN_HALTED);
        check_frame(&f, &s, &before, &r, 16, before.rip + 2, 0, 2);
        assert((s.x87.status & 0x8080u) == 0x8080u);
        const unsigned expected_top = kind == 2 || kind == 3 ? 3 : 4;
        assert(((s.x87.status >> 11) & 7u) == expected_top);
        assert(s.x87.ip_offset == before.rip && s.x87.operand_offset == before.registers[2]);
        assert(!(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        if (kind != 2 && kind != 3) {
            assert(s.x87.tag == before.x87.tag && !memcmp(s.x87.physical_registers,
                   before.x87.physical_registers, sizeof s.x87.physical_registers));
        }
        ++control_cases;
    }
}
static void decoder_boundaries(void) {
    const uint8_t prefixes[] = {0x66,0x67,0xf0,0xf2,0xf3};
    for (unsigned family = 0; family < 4; ++family) {
        for (unsigned p = 0; p < sizeof prefixes; ++p) {
            uint8_t code[3] = {prefixes[p], family_code(family)[0], family_code(family)[1]};
            if (!now_supported(code, 3)) assert(skr_x64_decode_system(code, 3, 0).opcode == SKR_X64_SYSTEM_NONE);
            ++control_cases;
        }
        SkrX64SystemState s = initial();
        for (unsigned form = 0; form < 14; ++form) {
            uint8_t code[16]; const size_t size = address_code(family, form, code, DATA_VA, &s);
            for (size_t truncated = 0; truncated < size; ++truncated) {
                const SkrX64SystemInstruction d = skr_x64_decode_system(code, truncated, 0);
                assert(d.opcode == SKR_X64_SYSTEM_NONE);
                ++control_cases;
            }
        }
    }
}
static void aliases(SkrX64RunMode mode) {
    /* A load from its own leaf PTE observes the transaction's pending A bit. */
    for (unsigned operation = 0; operation < 4; ++operation) {
        Fixture f; init(&f); const Raw80 raw = special_value(3);
        SkrX64SystemState s = value_state(2, operation == 1, operation == 3 ? 0x37e : 0x37f, &raw, operation != 0);
        const size_t slot = table_offset(3, DATA_VA);
        pte(&f, DATA_VA, (TABLE_PA + 3 * PAGE) | PTE_P | PTE_U | PTE_W);
        s.registers[2] = DATA_VA + slot % PAGE;
        uint8_t expected[10]; memcpy(expected, f.tables + slot, 10);
        if (operation == 0) expected[0] |= (uint8_t)PTE_A;
        if (operation == 1) memcpy(expected, raw.bytes, 10);
        if (operation == 2) { memset(expected, 0, 7); expected[7] = 0xc0; expected[8] = expected[9] = 0xff; }
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, operation ? store80 : code80, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == before.rip + 2 && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(f.tables + slot, expected, 10));
        if (!operation) assert(!memcmp(s.x87.physical_registers[1], expected, 10));
        if (operation == 3) {
            assert((s.x87.status & 0x8081) == 0x8081 && s.x87.tag == before.x87.tag);
            assert(((s.x87.status >> 11) & 7u) == 2);
        }
        ++control_cases;
    }
    /* Prime the old target translation, replace it through FSTP m80, and
     * revisit it in the same run. The second MOV must use the new bytes. */
    Fixture f; init(&f);
    const uint64_t writable_code = UINT64_C(0x670000000);
    assert(skr_machine_map_ram(&f.machine, writable_code, f.code, sizeof f.code,
           SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    pte(&f, CODE_VA, writable_code | PTE_P | PTE_U | PTE_W);
    const Raw80 replacement = {{0xb8,2,0,0,0,0xeb,0x39,0x90,0x90,0x90}};
    SkrX64SystemState s = value_state(6, 1, 0x37f, &replacement, 1);
    const size_t entry = WITNESS_PC - CODE_VA;
    f.code[entry] = 0xeb; f.code[entry + 1] = 0x1e;
    const uint8_t old[] = {0xb8,1,0,0,0,0xeb,9};
    memcpy(f.code + entry + 0x20, old, sizeof old);
    memcpy(f.code + entry + 0x30, store80, 2);
    f.code[entry + 0x32] = 0xeb; f.code[entry + 0x33] = 0xec;
    f.code[entry + 0x60] = 0x0f; f.code[entry + 0x61] = 0x0b;
    s.registers[2] = WITNESS_PC + 0x20;
    const SkrX64SystemConfig c = config(&f, 0); SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine, &f.paging, &c, CODE_VA, sizeof f.code, &s, 32, mode, &r) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(s.rip == WITNESS_PC + 0x60 && s.registers[0] == 2 && r.instructions == 7);
    assert(r.invalidated_blocks && !memcmp(f.code + entry + 0x20, replacement.bytes, 10));
    assert(((s.x87.status >> 11) & 7u) == 7 && (s.x87.tag & (3u << 12)) == (3u << 12));
    ++control_cases;
}
static void instruction_fetch(SkrX64RunMode mode) {
    for (unsigned family = 0; family < 4; ++family)
    for (unsigned form = 0; form < 2; ++form)
    for (unsigned split = 1; split < (form ? 5u : 2u); ++split)
    for (unsigned nx = 0; nx < 2; ++nx)
    for (unsigned pending = 0; pending < 3; ++pending) {
        Fixture f; init(&f); const Raw80 raw = special_value(family);
        SkrX64SystemState s = value_state(3, family == 3, 0x37f, &raw, family == 3);
        s.rip = CODE_VA + PAGE - split;
        if (pending == 1) f.paging.cr0_extra_flags |= SKR_X64_CR0_EM | SKR_X64_CR0_TS;
        if (pending == 2) { s.x87.control &= (uint16_t)~1u; s.x87.status |= 0x8081; }
        uint8_t code[16]; const size_t size = address_code(family, form ? 7 : 0, code, DATA_VA, &s);
        pte(&f, CODE_VA + PAGE, nx ? leaf(&f, CODE_VA + PAGE) | PTE_NX : 0);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, code, size, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!r.instructions && !r.exception_entries && s.rip == before.rip && s.cr2 == CODE_VA + PAGE);
        assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION |
                                         (nx ? SKR_X64_MMU_PF_PRESENT : 0)));
        unchanged(&s, &before); fp_unchanged(&s, &before);
        assert(!(leaf(&f, CODE_VA) & PTE_A) && !(leaf(&f, DATA_VA) & (PTE_A | PTE_D)));
        ++control_cases;
    }
    for (unsigned family = 0; family < 4; ++family) {
        Fixture f; init(&f); const Raw80 raw = special_value(family);
        SkrX64SystemState s = value_state(3, family == 3, 0x37f, &raw, family == 3);
        s.registers[2] = DATA_VA + 1;
        s.rflags |= UINT64_C(1) << 18;
        f.paging.cr0_extra_flags |= SKR_X64_CR0_AM;
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, family_code(family), 2, 0, mode, &r) == SKR_X64_RUN_INVALID_ARGUMENT);
        assert(!r.instructions && s.rip == before.rip); unchanged(&s, &before);
        ++control_cases;
    }
}
static void controls(SkrX64RunMode mode) {
    const unsigned long first = control_cases;
    memory_faults(mode); priority_faults(mode); addresses(mode); deferred_faults(mode);
    decoder_boundaries(); aliases(mode); instruction_fetch(mode);
    printf("x87 memory transaction/control %s PASS cases=%lu\n",
           mode == SKR_X64_RUN_NATIVE ? "native" : "reference", control_cases - first);
}
