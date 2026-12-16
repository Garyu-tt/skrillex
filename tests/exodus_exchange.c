/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serialized System runner, one vCPU. No cross-CPU atomicity claim. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main exchange_mmu_controls_main
#include "x64_system_mmu_controls_regression.c"
#undef main

static uint64_t mask_for(unsigned bytes) {
    return UINT64_MAX >> (64 - 8 * bytes);
}

static uint64_t lane(uint64_t old, unsigned bytes, unsigned shift, uint64_t value) {
    const uint64_t mask = mask_for(bytes);
    const uint64_t keep = bytes >= 4 ? 0 : ~(mask << shift);
    return (old & keep) | ((value & mask) << shift);
}

static uint64_t exchange_value(SkrX64SystemState *want, unsigned add, unsigned bytes,
                               uint64_t dest, uint64_t src) {
    const uint64_t mask = mask_for(bytes), sign = (mask >> 1) + 1;
    dest &= mask;
    src &= mask;
    if (!add) return src;
    const uint64_t value = (dest + src) & mask;
    uint64_t flags = (want->rflags & ~UINT64_C(0x8d5)) | 4;
    for (unsigned i = 0; i < 8; ++i)
        if (value & (1u << i)) flags ^= 4;
    if (value < dest) flags |= 1;
    if ((src & 15) + (dest & 15) > 15) flags |= 16;
    if (!value) flags |= 64;
    if (value & sign) flags |= 128;
    if (~(src ^ dest) & (dest ^ value) & sign) flags |= 2048;
    want->rflags = flags;
    want->defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS;
    return value;
}

static unsigned opcode(uint8_t *p, unsigned bytes, unsigned add) {
    if (add) {
        p[0] = 0x0f;
        p[1] = bytes == 1 ? 0xc0 : 0xc1;
        return 2;
    }
    p[0] = bytes == 1 ? 0x86 : 0x87;
    return 1;
}

static void execute(Fixture *f, SkrX64RunMode mode, SkrX64SystemState state,
                    const SkrX64SystemState *want, unsigned size, uint64_t address, unsigned bytes) {
    SkrX64RunResult result;
    const SkrX64RunStatus status = run(f, &prepared, &state, 1, mode, &result);
    if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || state.rflags != want->rflags ||
        memcmp(state.registers, want->registers, sizeof state.registers)) {
        fprintf(stderr, "mode %u status %u instruction", (unsigned)mode, (unsigned)status);
        for (unsigned i = 0; i < size; ++i) fprintf(stderr, " %02x", f->control[i]);
        fputc('\n', stderr);
    }
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
    assert(state.rip == CODE_VA + size && state.cr2 == want->cr2 && !result.mmio_accesses);
    assert(state.rflags == want->rflags && state.defined_flags == want->defined_flags);
    assert(!memcmp(state.registers, want->registers, sizeof state.registers));
    assert(result.memory_width == bytes && (!bytes || result.memory_address == address));
    assert(result.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
}

static void registers(SkrX64RunMode mode, unsigned bytes, unsigned add, unsigned rm, unsigned reg,
                      int legacy_byte, int compact) {
    Fixture f;
    init_fixture(&f);
    const unsigned rex = (bytes == 8 ? 8 : 0) | ((reg >> 3) << 2) | (rm >> 3);
    unsigned n = 0;
    if (bytes == 2) f.control[n++] = 0x66;
    if (rex || (bytes == 1 && !legacy_byte)) f.control[n++] = (uint8_t)(0x40 | rex);
    if (compact) f.control[n++] = (uint8_t)(0x90 | (rm & 7));
    else {
        n += opcode(f.control + n, bytes, add);
        f.control[n++] = (uint8_t)(0xc0 | ((reg & 7) << 3) | (rm & 7));
    }
    SkrX64SystemState state = initial_state(0, CODE_VA);
    for (unsigned i = 0; i < 16; ++i)
        state.registers[i] = UINT64_C(0x8123cdef7f80ff55) + i * UINT64_C(0x17645d1829378bd3);
    state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_OVERFLOW);
    SkrX64SystemState want = state;
    const unsigned a = legacy_byte && rm >= 4 ? 8 : 0;
    const unsigned b = legacy_byte && reg >= 4 ? 8 : 0;
    if (a) rm -= 4;
    if (b) reg -= 4;
    if (!compact || rm) {
        const uint64_t old = state.registers[rm] >> a;
        const uint64_t value = exchange_value(&want, add, bytes, old, state.registers[reg] >> b);
        want.registers[reg] = lane(want.registers[reg], bytes, b, old);
        want.registers[rm] = lane(want.registers[rm], bytes, a, value);
    }
    execute(&f, mode, state, &want, n, 0, 0);
}

static void check_denied(Fixture *f, SkrX64RunMode mode, SkrX64SystemState state, uint64_t address,
                         unsigned bytes, unsigned *calls) {
    const uint64_t target = address + bytes > USER_DATA_VA ? USER_DATA_VA : address;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t first = read64(&f->machine, leaf_address(DATA_VA));
    const uint64_t second = read64(&f->machine, leaf_address(USER_DATA_VA));
    const uint64_t saved = read64(&f->machine, leaf_address(target));
    assert(skr_machine_map_mmio(&f->machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    uint8_t data[PAGE_SIZE], user[PAGE_SIZE];
    memcpy(data, f->data, PAGE_SIZE);
    memcpy(user, f->user_data, PAGE_SIZE);
    const uint64_t leaves[] = {0, saved & ~PTE_WRITE, mmio | PTE_PRESENT | PTE_WRITE};
    const SkrX64SystemState before = state;
    for (unsigned i = 0; i < 3; ++i) {
        write64(&f->machine, leaf_address(target), leaves[i]);
        if (i == 2) {
            SkrX64RunResult result;
            assert(run(f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == bytes);
            assert(result.memory_address == target && !result.instructions && !result.mmio_accesses);
            assert(state.rip == before.rip && state.cr2 == target && state.rflags == before.rflags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        } else {
            const unsigned error = SKR_X64_MMU_PF_WRITE | (i ? SKR_X64_MMU_PF_PRESENT : 0);
            assert(verify_page_fault(f, &state, target, error, mode) == bytes);
        }
        assert(!*calls && state.defined_flags == before.defined_flags);
        assert(!memcmp(data, f->data, PAGE_SIZE) && !memcmp(user, f->user_data, PAGE_SIZE));
        assert(read64(&f->machine, leaf_address(target)) == leaves[i]);
        if (target == USER_DATA_VA) assert(read64(&f->machine, leaf_address(DATA_VA)) == first);
        else assert(read64(&f->machine, leaf_address(USER_DATA_VA)) == second);
    }
    write64(&f->machine, leaf_address(target), saved);
}

enum Form { RIP, ALIAS, HIGH_BYTE, SPL, FS_INDEX, GS_INDEX };
static void memory(SkrX64RunMode mode, unsigned bytes, unsigned add, unsigned locked,
                   enum Form form, unsigned left) {
    Fixture f;
    init_fixture(&f);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT | PTE_WRITE;
    write64(&f.machine, leaf_address(DATA_VA), first);
    write64(&f.machine, leaf_address(USER_DATA_VA), second);
    const uint64_t address = USER_DATA_VA - left;
    SkrX64SystemState state = initial_state(0, CODE_VA);
    state.rflags = ALU_INITIAL_RFLAGS;
    state.segment_bases.fs = UINT64_C(0x8000);
    state.segment_bases.gs = UINT64_C(0x5000);
    unsigned n = 0;
    if (locked && form != GS_INDEX) f.control[n++] = 0xf0;
    if (bytes == 2) f.control[n++] = 0x66;
    if (form == FS_INDEX || form == GS_INDEX) f.control[n++] = form == FS_INDEX ? 0x64 : 0x65;
    if (locked && form == GS_INDEX) f.control[n++] = 0xf0;
    const unsigned extension[] = {0, 5, 0, 1, 7, 7};
    const unsigned rex = (bytes == 8 ? 8 : 0) | extension[form];
    if (rex || (bytes == 1 && form == RIP)) f.control[n++] = (uint8_t)(0x40 | rex);
    n += opcode(f.control + n, bytes, add);
    unsigned reg = 0, shift = 0;
    switch (form) {
    case RIP: { /* [rip+disp32], rdi */
        reg = 7;
        state.registers[reg] = UINT64_MAX;
        f.control[n++] = 0x3d;
        const uint32_t disp = (uint32_t)(address - CODE_VA - n - 4);
        for (unsigned i = 0; i < 4; ++i) f.control[n++] = (uint8_t)(disp >> (8 * i));
        break;
    }
    case ALIAS: /* [r11], r11 */
        reg = 11;
        state.registers[reg] = address;
        f.control[n++] = 0x1b;
        break;
    case HIGH_BYTE: /* [rax], ah */
        shift = 8;
        state.registers[0] = address;
        f.control[n++] = 0x20;
        break;
    case SPL: /* [r12], spl */
        reg = 4;
        state.registers[12] = address;
        f.control[n++] = 0x24;
        f.control[n++] = 0x24;
        break;
    case FS_INDEX: case GS_INDEX: /* fs/gs:[r11+r9*4-32], r10 */
        reg = 10;
        state.registers[reg] = 1;
        state.registers[9] = 3;
        state.registers[11] = address + 20 -
            (form == FS_INDEX ? state.segment_bases.fs : state.segment_bases.gs);
        f.control[n++] = 0x54;
        f.control[n++] = 0x8b;
        f.control[n++] = 0xe0;
        break;
    }
    const uint64_t old = form == FS_INDEX ? mask_for(bytes) >> 1 : INITIAL_DATA;
    uint8_t data[PAGE_SIZE], user[PAGE_SIZE];
    memcpy(data, f.data, PAGE_SIZE);
    memcpy(user, f.user_data, PAGE_SIZE);
    SkrX64SystemState want = state;
    const uint64_t value = exchange_value(&want, add, bytes, old, state.registers[reg] >> shift);
    want.registers[reg] = lane(want.registers[reg], bytes, shift, old);
    for (unsigned i = 0; i < bytes; ++i) {
        const size_t offset = (PAGE_SIZE - left + i) % PAGE_SIZE;
        (i < left ? f.data : f.user_data)[offset] = (uint8_t)(old >> (8 * i));
        (i < left ? data : user)[offset] = (uint8_t)(value >> (8 * i));
    }
    unsigned calls = 0;
    check_denied(&f, mode, state, address, bytes, &calls);
    execute(&f, mode, state, &want, n, address, bytes);
    assert(!calls && !memcmp(data, f.data, PAGE_SIZE) && !memcmp(user, f.user_data, PAGE_SIZE));
    const uint64_t ad = PTE_ACCESSED | PTE_DIRTY;
    assert(read64(&f.machine, leaf_address(DATA_VA)) == (first | ad));
    assert(read64(&f.machine, leaf_address(USER_DATA_VA)) == (second | (left < bytes ? ad : 0)));
}

static void check_limits(void) {
    static const struct { uint8_t code[6]; size_t size; } rejected[] = {
        {{0xf0, 0x86, 0xc4}, 3}, {{0xf0, 0x48, 0x87, 0xc7}, 4}, {{0x66, 0xf0, 0x87, 0xc1}, 4},
        {{0xf0, 0x91}, 2}, {{0xf0, 0x41, 0x90}, 3}, {{0xf0, 0x0f, 0xc0, 0xe0}, 4},
        {{0xf0, 0x48, 0x0f, 0xc1, 0xc7}, 5}, {{0x64, 0x87, 0xd3}, 3},
        {{0x65, 0x0f, 0xc1, 0xd3}, 4}, {{0xf3, 0x87, 0x07}, 3}, {{0x67, 0x86, 0x03}, 3}
    };
    static const struct { uint8_t code[8]; size_t size; } valid[] = {
        {{0x41, 0x90}, 2}, {{0x66, 0x41, 0x90}, 3}, {{0x66, 0x48, 0x90}, 3},
        {{0x86, 0xe0}, 2}, {{0x48, 0x87, 0x05, 0x62, 0xc9, 0xf6, 0xff}, 7},
        {{0xf0, 0x64, 0x48, 0x0f, 0xc1, 0x07}, 6}, {{0x0f, 0xc0, 0x07}, 3}
    };
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult r;
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        assert(skr_x64_lift_system_block(rejected[i].code, rejected[i].size, CODE_VA, 1,
                                         &program, &r) == USIR_STATUS_UNSUPPORTED);
        assert(!r.needs_more && !r.instruction_count && !program.instruction_count);
    }
    for (size_t i = 0; i < sizeof valid / sizeof valid[0]; ++i) {
        for (size_t n = 1; n < valid[i].size; ++n) {
            assert(skr_x64_lift_system_block(valid[i].code, n, CODE_VA, 1,
                                             &program, &r) == USIR_STATUS_UNSUPPORTED);
            assert(r.needs_more && !r.instruction_count && !program.instruction_count);
        }
        assert(skr_x64_lift_system_block(valid[i].code, valid[i].size, CODE_VA, 1,
                                         &program, &r) == USIR_STATUS_OK);
        assert(r.instruction_count == 1 && r.bytes_consumed == valid[i].size);
        assert(skr_x64_lift_block(valid[i].code, valid[i].size, CODE_VA,
                                  &program, &r) == USIR_STATUS_UNSUPPORTED);
    }
    usir_program_free(&program);
}

static void check_all(SkrX64RunMode mode) {
    unsigned regs = 0, ram = 0;
    for (unsigned bytes = 1; bytes <= 8; bytes *= 2) {
        for (unsigned add = 0; add <= 1; ++add) {
            for (unsigned rm = 0; rm < 16; ++rm) {
                if (!add && bytes != 1) {
                    registers(mode, bytes, 0, rm, 0, 0, 1);
                    ++regs;
                }
                for (unsigned reg = 0; reg < 16; ++reg) {
                    registers(mode, bytes, add, rm, reg, 0, 0);
                    ++regs;
                    if (bytes == 1 && rm < 8 && reg < 8) {
                        registers(mode, bytes, add, rm, reg, 1, 0);
                        ++regs;
                    }
                }
            }
            for (unsigned lock = 0; lock <= 1; ++lock) {
                for (enum Form form = RIP; form <= GS_INDEX; ++form) {
                    if (bytes != 1 && (form == HIGH_BYTE || form == SPL)) continue;
                    for (unsigned left = 1; left <= bytes; ++left) {
                        memory(mode, bytes, add, lock, form, left);
                        ++ram;
                    }
                }
            }
        }
    }
    printf("System XCHG/XADD %s PASS (%u register, %u RAM, %u fault/MMIO)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", regs, ram, ram * 3);
}

int main(void) {
    check_limits();
    check_all(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        check_all(SKR_X64_RUN_NATIVE);
    return 0;
}
