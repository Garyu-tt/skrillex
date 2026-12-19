/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small transaction/control suite: no repetition of the numerical oracle. */
static SkrX64SystemState arithmetic_state(void) {
    SkrX64SystemState s = initial();
    s.x87.status = 3u << 11;
    set_value(&s, 3, edges[2]);
    set_value(&s, 4, edges[2]);
    s.ds = 0x23;
    return s;
}

static void no_fp_change(const SkrX64SystemState *s, const SkrX64SystemState *before) {
    unchanged(s, before);
    assert(!memcmp(&s->fx, &before->fx, sizeof s->fx));
}

static void arithmetic_controls(SkrX64RunMode mode) {
    static const uint8_t opcodes[][2] = {
        {0xd8,0xc1}, {0xd8,0x02}, {0xd9,0xfc}, {0xdb,0xf1}, {0xdc,0x02},
        {0xdf,0x02}, {0xdb,0x1a}, {0xd9,0x12},
        {0xd9,0xc1}, {0xda,0xc1}, {0xdd,0xc1}, {0xd9,0xeb}, {0xd9,0xf4}, {0xd9,0xfd},
        {0xd9,0xf5}, {0xd9,0xf8}
    };
    /* A complete LOCK instruction raises #UD before #NM/#MF/address checks.
     * Without LOCK, #NM precedes pending #MF, which precedes operand reads. */
    for (unsigned op = 0; op < sizeof opcodes / sizeof opcodes[0]; ++op)
    for (unsigned fault = 0; fault < 4; ++fault) {
        Fixture f; init(&f);
        SkrX64SystemState s = arithmetic_state();
        uint8_t code[3]; const unsigned locked = fault == 0;
        if (locked) code[0] = 0xf0;
        memcpy(code + locked, opcodes[op], 2);
        s.registers[2] = UINT64_C(0x800000000000);
        s.x87.control &= (uint16_t)~1u;
        s.x87.status |= 0x8081u;
        if (fault < 3) f.paging.cr0_extra_flags |= fault == 2 ? SKR_X64_CR0_TS : SKR_X64_CR0_EM;
        const SkrX64SystemState before = s;
        SkrX64RunResult r;
        assert(run(&f, &s, code, 2 + locked, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector == (locked ? 6u : fault < 3 ? 7u : 16u));
        assert(!r.instructions && !r.exception_entries && s.rip == before.rip);
        no_fp_change(&s, &before);
        assert(!r.mmio_accesses && !f.mmio_calls);
        ++controls;
    }
    static const uint8_t memory_ops[][3] = {{0xd8,0x02,4}, {0xdc,0x02,8}, {0xda,0x02,4}, {0xde,0x02,2}};
    for (unsigned op = 0; op < sizeof memory_ops / sizeof memory_ops[0]; ++op)
    for (unsigned failure = 0; failure < 3; ++failure) {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        s.registers[2] = DATA_VA + PAGE - memory_ops[op][2] + 1;
        s.x87.tag = 0xffff; /* Operand fault must not commit stack underflow. */
        if (failure == 0) pte(&f, DATA_VA + PAGE, 0);
        if (failure == 1) pte(&f, DATA_VA + PAGE, leaf(&f, DATA_VA + PAGE) & ~PTE_U);
        if (failure == 2) pte(&f, DATA_VA + PAGE, MMIO_PA | PTE_P | PTE_U | PTE_W);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        const SkrX64RunStatus status = run(&f, &s, memory_ops[op], 2, 0, mode, &r);
        assert(status == (failure < 2 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
        assert(!r.instructions && s.rip == before.rip && !r.mmio_accesses && !f.mmio_calls);
        no_fp_change(&s, &before);
        assert(!(leaf(&f, DATA_VA) & (PTE_A | PTE_D)) && !(leaf(&f, DATA_VA + PAGE) & (PTE_A | PTE_D)));
        if (failure < 2) assert(s.cr2 == DATA_VA + PAGE && r.mmu.page_fault_error ==
            (SKR_X64_MMU_PF_USER | (failure ? SKR_X64_MMU_PF_PRESENT : 0)));
        ++controls;
    }
    /* REX, address-size wrapping, FS, RIP, and stack default segments. */
    for (unsigned form = 0; form < 7; ++form) {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        const uint64_t address = DATA_VA + 0x101;
        uint8_t code[8]; size_t size = 0;
        if (form == 1) code[size++] = 0x4d;
        if (form == 2) code[size++] = 0x67;
        if (form == 3) code[size++] = 0x64;
        code[size++] = 0xd8;
        if (form == 4) {
            code[size++] = 5;
            const uint32_t displacement = (uint32_t)(address - s.rip - size - 4);
            for (unsigned i = 0; i < 4; ++i) code[size++] = (uint8_t)(displacement >> (8u * i));
        } else if (form == 5) {
            code[size++] = 4; code[size++] = 0x24; s.registers[4] = address;
        } else if (form == 6) {
            code[size++] = 0x45; code[size++] = 0xf9; s.registers[5] = address + 7;
        } else {
            code[size++] = 2;
            s.registers[form == 1 ? 10 : 2] = address;
            if (form == 2) s.registers[2] |= UINT64_C(0x1234567800000000);
            if (form == 3) { s.segment_bases.fs = 0x2000; s.fs = 0x53; s.registers[2] -= 0x2000; }
        }
        put64(f.data + 0x101, 0x3f800000);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, code, size, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == before.rip + size && r.memory_address == address && r.memory_width == 4);
        assert(get64(s.x87.physical_registers[3]) == UINT64_C(0x8000000000000000));
        assert(s.x87.physical_registers[3][8] == 0 && s.x87.physical_registers[3][9] == 0x40);
        assert(s.x87.operand_selector == (form >= 5 ? before.ss : form == 3 ? before.fs : before.ds));
        assert(s.x87.operand_offset == address && !s.fx.operand_high);
        assert((leaf(&f, address) & (PTE_A | PTE_D)) == PTE_A && !f.mmio_calls);
        for (size_t truncated = 0; truncated < size; ++truncated)
            assert(skr_x64_decode_system(code, truncated, before.rip).opcode == SKR_X64_SYSTEM_NONE);
        ++controls;
    }
    for (unsigned stack = 0; stack < 2; ++stack) {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        const uint8_t code[] = {0xdc, stack ? 0x45 : 0x42, 0};
        s.registers[stack ? 5 : 2] = UINT64_C(0x800000000000) - 1;
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector == (stack ? 12u : 13u) && !r.instructions);
        no_fp_change(&s, &before); ++controls;
    }
    /* The decoder must finish reading LOCK's operand bytes before #UD. */
    for (unsigned present = 0; present < 2; ++present) {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        const uint8_t code[] = {0xf0,0xd8,0x82,0,0,0,0};
        s.rip = CODE_VA + PAGE - 3;
        s.registers[2] = UINT64_C(0x800000000000);
        f.paging.cr0_extra_flags |= SKR_X64_CR0_TS;
        pte(&f, CODE_VA + PAGE, present ? leaf(&f, CODE_VA + PAGE) | PTE_NX : 0);
        const SkrX64SystemState before = s; SkrX64RunResult r;
        assert(run(&f, &s, code, sizeof code, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(s.cr2 == CODE_VA + PAGE && r.mmu.page_fault_error ==
            (SKR_X64_MMU_PF_USER | SKR_X64_MMU_PF_INSTRUCTION | (present ? SKR_X64_MMU_PF_PRESENT : 0)));
        assert(!r.instructions && s.rip == before.rip); no_fp_change(&s, &before); ++controls;
    }
    /* Unmasked divide-by-zero retires once; the next waiting x87 raises #MF. */
    {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        set_value(&s, 4, edges[0]); s.x87.control &= (uint16_t)~4u;
        const SkrX64SystemState before = s; SkrX64RunResult r;
        const uint8_t divide[] = {0xd8,0xf1}, round[] = {0xd9,0xfc};
        assert(run(&f, &s, divide, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert((s.x87.status & 0x8084u) == 0x8084u && s.x87.tag == before.x87.tag);
        assert(!memcmp(s.x87.physical_registers, before.x87.physical_registers, sizeof s.x87.physical_registers));
        const SkrX64SystemState pending = s;
        assert(run(&f, &s, round, 2, 0, mode, &r) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector == 16 && !r.instructions && s.rip == pending.rip);
        no_fp_change(&s, &pending); ++controls;
    }
    /* FCOMI also defines OF/SF/AF, even when invalid suppresses CF/PF/ZF. */
    for (unsigned invalid = 0; invalid < 2; ++invalid) {
        Fixture f; init(&f); SkrX64SystemState s = arithmetic_state();
        s.rflags |= 0x8d5u;
        if (invalid) { set_value(&s, 3, edges[15]); s.x87.control &= (uint16_t)~1u; }
        const uint64_t before_flags = s.rflags;
        const uint8_t code[] = {0xdb,0xf1}; SkrX64RunResult r;
        assert(run(&f, &s, code, 2, 0, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(s.rflags == ((before_flags & ~UINT64_C(0x8d5)) | (invalid ? 0x45u : 0x40u)));
        ++controls;
    }
}
