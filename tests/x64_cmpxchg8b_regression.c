/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the actual paged System Mode fixture, not a mock MMU. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main existing_mmu_controls_main
#include "x64_system_mmu_controls_regression.c"
#undef main
#include "skrillex/x64_cpuid.h"

_Static_assert(sizeof(SkrX64MemoryAccess) == 32, "address32 consumes existing plan padding");

enum PairForm { PAIR_BASE, PAIR_SCALED, PAIR_RIP, PAIR_RAX, PAIR_RDX,
                PAIR_RBX, PAIR_RCX, PAIR_ABSOLUTE, PAIR_FORMS };

static void low_alias(Fixture *f) {
    for (unsigned level = 0; level < 3; ++level)
        write64(&f->machine, TABLE_PA + level * PAGE_SIZE,
                (TABLE_PA + (level + 1) * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
}

static unsigned pair_encode(uint8_t *code, SkrX64SystemState *s,
                             enum PairForm form, unsigned segment, unsigned addr32,
                             unsigned locked, unsigned operand16, unsigned unaligned,
                             uint64_t *linear) {
    const uint64_t high = CODE_VA;
    const uint64_t flat = (addr32 || form == PAIR_ABSOLUTE) ? (uint32_t)DATA_VA : DATA_VA;
    *linear = (segment ? DATA_VA : flat) + DATA_OFFSET + unaligned;
    const uint64_t segment_base = segment ?
        ((addr32 || form == PAIR_ABSOLUTE ? high : 0) + (segment == 0x64 ? 0x1000 : 0x2000)) : 0;
    s->segment_bases.fs = segment_base;
    s->segment_bases.gs = segment_base;
    const uint64_t offset = *linear - segment_base;
    const uint64_t pointer = addr32 ? UINT64_C(0xbadbeef000000000) | (uint32_t)offset : offset;
    unsigned n = 0;
    if (locked) code[n++] = 0xf0;
    if (segment) code[n++] = (uint8_t)segment;
    if (operand16) code[n++] = 0x66;
    if (addr32) code[n++] = 0x67;
    if (form == PAIR_SCALED) code[n++] = 0x47; /* REX.R ignored, REX.X/B extend SIB. */
    code[n++] = 0x0f; code[n++] = 0xc7;
    if (form == PAIR_SCALED) {
        code[n++] = 0x4c; code[n++] = 0x8b; code[n++] = 0xe0;
        s->registers[11] = pointer + 20;
        s->registers[9] = addr32 ? UINT64_C(0xfedcbafe00000003) : 3;
    } else if (form == PAIR_RIP || form == PAIR_ABSOLUTE) {
        code[n++] = form == PAIR_RIP ? 0x0d : 0x0c;
        if (form == PAIR_ABSOLUTE) code[n++] = 0x25;
        uint32_t displacement = (uint32_t)(form == PAIR_RIP ? offset - (s->rip + n + 4) : offset);
        for (unsigned i = 0; i < 4; ++i) code[n++] = (uint8_t)(displacement >> (8 * i));
    } else {
        unsigned reg = form == PAIR_RAX ? 0 : form == PAIR_RDX ? 2 :
                       form == PAIR_RBX ? 3 : form == PAIR_RCX ? 1 : 7;
        code[n++] = (uint8_t)(8 | reg);
        s->registers[reg] = pointer;
    }
    assert(n <= 15);
    return n;
}

static uint64_t pair_value(uint64_t high, uint64_t low) {
    return (uint64_t)(uint32_t)high << 32 | (uint32_t)low;
}

static unsigned pair_matrix(SkrX64RunMode mode) {
    const unsigned segments[] = {0, 0x64, 0x65};
    unsigned cases = 0;
    for (enum PairForm form = 0; form < PAIR_FORMS; ++form)
    for (unsigned seg = 0; seg < 3; ++seg)
    for (unsigned addr32 = 0; addr32 < 2; ++addr32)
    for (unsigned locked = 0; locked < 2; ++locked)
    for (unsigned operand16 = 0; operand16 < 2; ++operand16)
    for (unsigned cpl = 0; cpl <= 3; cpl += 3)
    for (unsigned match = 0; match < 2; ++match) {
        Fixture f;
        init_fixture(&f); low_alias(&f);
        const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE | PTE_USER;
        write64(&f.machine, leaf_address(DATA_VA), leaf);
        SkrX64SystemState s = initial_state(cpl, CODE_VA);
        s.registers[0] = UINT64_C(0xfedcba9887654321);
        s.registers[2] = UINT64_C(0x0123456712345678);
        s.registers[3] = UINT64_C(0x8899aabb00112233);
        s.registers[1] = UINT64_C(0xaabbccdd44556677);
        const unsigned fbits = cases >> 1; /* Both outcomes for every flag pattern. */
        s.rflags = UINT64_C(0x602) | (fbits & 1u) | ((uint64_t)(fbits >> 1) & 1u) << 2 |
            ((uint64_t)(fbits >> 2) & 1u) << 4 | ((uint64_t)(fbits >> 3) & 1u) << 6 |
            ((uint64_t)(fbits >> 4) & 1u) << 7 | ((uint64_t)(fbits >> 5) & 1u) << 11;
        uint64_t linear;
        const unsigned unaligned = cases & 7u;
        unsigned length = pair_encode(f.control, &s, form, segments[seg], addr32,
                                       locked, operand16, unaligned, &linear);
        const uint64_t slot = DATA_PA + DATA_OFFSET + unaligned;
        uint64_t prior = pair_value(s.registers[2], s.registers[0]);
        if (!match) prior ^= UINT64_C(0x8000000000000001);
        const uint64_t stored = match ? pair_value(s.registers[1], s.registers[3]) : prior;
        write64(&f.machine, slot, prior);
        uint8_t expected_memory[PAGE_SIZE];
        memcpy(expected_memory, f.data, sizeof expected_memory);
        for (unsigned i = 0; i < 8; ++i) expected_memory[DATA_OFFSET + unaligned + i] = (uint8_t)(stored >> (8 * i));
        uint64_t expected[16]; memcpy(expected, s.registers, sizeof expected);
        if (!match) { expected[0] = (uint32_t)prior; expected[2] = (uint32_t)(prior >> 32); }
        const uint64_t flags = (s.rflags & ~UINT64_C(0x40)) | (match ? UINT64_C(0x40) : 0);
        SkrX64RunResult r;
        SkrX64RunStatus status = run(&f, &prepared, &s, 1, mode, &r);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
            fprintf(stderr, "CMPXCHG8B form=%u seg=%u address32=%u lock=%u cpl=%u status=%d\n",
                    form, seg, addr32, locked, cpl, status);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == CODE_VA + length && r.memory_width == 8);
        assert(r.memory_address == linear && !r.mmio_accesses);
        assert(!memcmp(s.registers, expected, sizeof expected));
        assert(s.rflags == flags && s.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(f.data, expected_memory, sizeof f.data));
        assert(read64(&f.machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks == 1);
        ++cases;
    }
    return cases;
}

static unsigned pair_faults(SkrX64RunMode mode) {
    unsigned cases = 0;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3)
    for (unsigned locked = 0; locked < 2; ++locked)
    for (unsigned match = 0; match < 2; ++match)
    for (unsigned split = 1; split < 8; ++split)
    for (unsigned denied = 0; denied < 3; ++denied) {
        if (!cpl && denied == 2) continue;
        Fixture f; init_fixture(&f);
        const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE | PTE_USER;
        const uint64_t second = !denied ? 0 : USER_DATA_PA | PTE_PRESENT |
                                (denied == 1 ? PTE_USER : PTE_WRITE);
        write64(&f.machine, leaf_address(DATA_VA), first);
        write64(&f.machine, leaf_address(USER_DATA_VA), second);
        SkrX64SystemState s = initial_state(cpl, CODE_VA);
        const uint8_t code[] = {0xf0, 0x0f, 0xc7, 0x0f};
        memcpy(f.control, code + !locked, sizeof code - !locked);
        s.registers[7] = USER_DATA_VA - split;
        uint8_t prior_bytes[8];
        memcpy(prior_bytes, f.data + PAGE_SIZE - split, split);
        memcpy(prior_bytes + split, f.user_data, 8 - split);
        uint64_t prior = 0;
        for (unsigned i = 0; i < 8; ++i) prior |= (uint64_t)prior_bytes[i] << (8 * i);
        s.registers[0] = UINT64_C(0xdeadbeef00000000) | ((uint32_t)prior ^ !match);
        s.registers[2] = UINT64_C(0xcafefeed00000000) | (uint32_t)(prior >> 32);
        uint8_t data_before[PAGE_SIZE], user_before[PAGE_SIZE];
        memcpy(data_before, f.data, PAGE_SIZE); memcpy(user_before, f.user_data, PAGE_SIZE);
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (denied ? SKR_X64_MMU_PF_PRESENT : 0) |
                               (cpl ? SKR_X64_MMU_PF_USER : 0);
        assert(verify_page_fault(&f, &s, USER_DATA_VA, error, mode) == 8);
        assert(s.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(f.data, data_before, PAGE_SIZE) && !memcmp(f.user_data, user_before, PAGE_SIZE));
        assert(read64(&f.machine, leaf_address(DATA_VA)) == first);
        assert(read64(&f.machine, leaf_address(USER_DATA_VA)) == second);
        ++cases;
    }
    return cases;
}

static void pair_alias_and_mmio(SkrX64RunMode mode) {
    Fixture f; init_fixture(&f);
    const uint8_t code[] = {0xf0, 0x0f, 0xc7, 0x0f};
    memcpy(f.control, code, sizeof code);
    const uint64_t leaf_page = TABLE_PA + 3 * PAGE_SIZE;
    const uint64_t leaf = leaf_page | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t slot = leaf_address(NX_VA);
    write64(&f.machine, slot, leaf);
    SkrX64SystemState s = initial_state(0, CODE_VA);
    const uint64_t expected = leaf | PTE_ACCESSED | PTE_DIRTY;
    s.registers[0] = UINT64_C(0xdeadbeef00000000) | (uint32_t)expected;
    s.registers[2] = UINT64_C(0xbaddecaf00000000) | (uint32_t)(expected >> 32);
    s.registers[3] = (uint32_t)(leaf & ~PTE_PRESENT);
    s.registers[1] = (uint32_t)(leaf >> 32);
    s.registers[7] = NX_VA + slot - leaf_page;
    const uint64_t a = s.registers[0], d = s.registers[2];
    SkrX64RunResult r;
    assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 1 && (s.rflags & 0x40));
    assert(s.registers[0] == a && s.registers[2] == d);
    assert(read64(&f.machine, slot) == (leaf & ~PTE_PRESENT));

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000), mapped = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&f.machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
           &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(&f.machine, leaf_address(USER_DATA_VA), mapped);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    write64(&f.machine, leaf_address(DATA_VA), first);
    for (unsigned split = 0; split < 8; ++split) {
        s = initial_state(0, CODE_VA); s.registers[7] = USER_DATA_VA - split;
        SkrX64SystemState before = s;
        assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_MEMORY_FAULT);
        assert(r.memory_status == SKR_MACHINE_NOT_RAM && !r.instructions && !calls && !r.mmio_accesses);
        assert(r.memory_width == 8 && r.memory_address == USER_DATA_VA);
        assert(!memcmp(s.registers, before.registers, sizeof s.registers));
        assert(s.rflags == before.rflags && s.rip == before.rip && s.defined_flags == before.defined_flags);
        assert(read64(&f.machine, leaf_address(DATA_VA)) == first);
        assert(read64(&f.machine, leaf_address(USER_DATA_VA)) == mapped);
    }
}

static void pair_prefixes_and_defined_flags(SkrX64RunMode mode) {
    static const struct { uint8_t bytes[8]; unsigned length; } encodings[] = {
        {{0xf2, 0x0f, 0xc7, 0x0f}, 4}, {{0xf3, 0x0f, 0xc7, 0x0f}, 4},
        {{0x26, 0x0f, 0xc7, 0x0f}, 4}, {{0x2e, 0x0f, 0xc7, 0x0f}, 4},
        {{0x36, 0x0f, 0xc7, 0x0f}, 4}, {{0x3e, 0x0f, 0xc7, 0x0f}, 4},
        {{0x44, 0x0f, 0xc7, 0x0f}, 4}, {{0x48, 0x66, 0x0f, 0xc7, 0x0f}, 5},
        {{0x66, 0x66, 0xf0, 0x0f, 0xc7, 0x0f}, 6}
    };
    for (unsigned i = 0; i < sizeof encodings / sizeof encodings[0]; ++i)
    for (unsigned match = 0; match < 2; ++match) {
        Fixture f; init_fixture(&f);
        memcpy(f.control, encodings[i].bytes, encodings[i].length);
        write64(&f.machine, leaf_address(DATA_VA), DATA_PA | PTE_PRESENT | PTE_WRITE);
        SkrX64SystemState s = initial_state(0, CODE_VA);
        s.registers[7] = DATA_VA + DATA_OFFSET;
        s.registers[0] = UINT64_C(0xdeadbeef00000000) | ((uint32_t)INITIAL_DATA ^ !match);
        s.registers[2] = UINT64_C(0xbaddecaf00000000) | (uint32_t)(INITIAL_DATA >> 32);
        const uint64_t a = s.registers[0], d = s.registers[2];
        s.rflags = UINT64_C(0x203);
        s.defined_flags = UINT64_C(1) << USIR_FLAG_CARRY;
        SkrX64RunResult r;
        assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == CODE_VA + encodings[i].length);
        assert(s.registers[0] == (match ? a : (uint32_t)INITIAL_DATA));
        assert(s.registers[2] == (match ? d : (uint32_t)(INITIAL_DATA >> 32)));
        assert(s.rflags == (UINT64_C(0x203) | (match ? 0x40 : 0)));
        assert(s.defined_flags == ((UINT64_C(1) << USIR_FLAG_CARRY) | (UINT64_C(1) << USIR_FLAG_ZERO)));
    }
}

static void pair_write_permissions(SkrX64RunMode mode) {
    const uint8_t code[] = {0xf0, 0x0f, 0xc7, 0x0f};
    for (unsigned cpl = 0; cpl <= 3; cpl += 3)
    for (unsigned protected = 0; protected < 2; ++protected)
    for (unsigned match = 0; match < 2; ++match) {
        Fixture f; init_fixture(&f); memcpy(f.control, code, sizeof code);
        const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_USER;
        write64(&f.machine, leaf_address(DATA_VA), leaf);
        SkrX64SystemState s = initial_state(cpl, CODE_VA);
        s.registers[7] = DATA_VA + DATA_OFFSET;
        s.registers[0] = UINT64_C(0xdeadbeef00000000) | ((uint32_t)INITIAL_DATA ^ !match);
        s.registers[2] = UINT64_C(0xbaddecaf00000000) | (uint32_t)(INITIAL_DATA >> 32);
        const SkrX64SystemState before = s;
        SkrX64MmuConfig paging = prepared; paging.write_protect = protected;
        SkrX64RunResult r;
        const SkrX64RunStatus status = run(&f, &paging, &s, 1, mode, &r);
        if (protected || cpl) {
            assert(status == SKR_X64_RUN_INTERRUPT_FAULT && !r.instructions);
            assert(r.mmu_status == SKR_X64_MMU_PAGE_FAULT && r.memory_width == 8);
            assert(r.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE |
                                              (cpl ? SKR_X64_MMU_PF_USER : 0)));
            assert(s.rip == before.rip && s.rflags == before.rflags);
            assert(!memcmp(s.registers, before.registers, sizeof s.registers));
            assert(read64(&f.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
            assert(read64(&f.machine, leaf_address(DATA_VA)) == leaf);
        } else {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
            assert(read64(&f.machine, DATA_PA + DATA_OFFSET) ==
                   (match ? pair_value(before.registers[1], before.registers[3]) : INITIAL_DATA));
            assert(read64(&f.machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        }
    }
    Fixture f; init_fixture(&f); memcpy(f.control, code, sizeof code);
    uint8_t write_only[PAGE_SIZE]; memset(write_only, 0xa5, sizeof write_only);
    const uint64_t backing = UINT64_C(0x860010000), leaf = backing | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_ram(&f.machine, backing, write_only, sizeof write_only, SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(&f.machine, leaf_address(DATA_VA), leaf);
    SkrX64SystemState s = initial_state(0, CODE_VA); s.registers[7] = DATA_VA;
    const SkrX64SystemState before = s;
    SkrX64RunResult r;
    assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_MEMORY_FAULT);
    assert(r.memory_status == SKR_MACHINE_PERMISSION && !r.instructions && r.memory_width == 8);
    assert(!memcmp(s.registers, before.registers, sizeof s.registers) && s.rflags == before.rflags);
    assert(read64(&f.machine, leaf_address(DATA_VA)) == leaf);
    for (unsigned i = 0; i < sizeof write_only; ++i) assert(write_only[i] == 0xa5);
}

static void pair_address32_boundary(SkrX64RunMode mode) {
    Fixture f; init_fixture(&f); low_alias(&f);
    const uint8_t code[] = {0x67, 0x0f, 0xc7, 0x0f};
    memcpy(f.control, code, sizeof code);
    /* Alias the two final/initial PTEs around 4 GiB, keeping instruction fetch
     * on slot 1. Operand bytes cross 4 GiB; they do not individually wrap. */
    for (unsigned index = 3; index <= 4; ++index)
        write64(&f.machine, TABLE_PA + PAGE_SIZE + index * 8,
                (TABLE_PA + 2 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    write64(&f.machine, TABLE_PA + 2 * PAGE_SIZE + 511 * 8,
            (TABLE_PA + 3 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE | PTE_USER;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT | PTE_WRITE | PTE_USER;
    write64(&f.machine, TABLE_PA + 3 * PAGE_SIZE + 511 * 8, first);
    write64(&f.machine, TABLE_PA + 3 * PAGE_SIZE, 0);
    write64(&f.machine, leaf_address(NX_VA), CODE_PA | PTE_PRESENT | PTE_USER);
    SkrX64SystemState s = initial_state(3, NX_VA);
    s.registers[7] = UINT64_C(0xbadbeefffffffffc);
    s.registers[0] = UINT64_C(0xfeedfacea5a5a5a5); s.registers[2] = UINT64_C(0xdeadbeef5a5a5a5a);
    s.registers[1] = UINT64_C(0x8877665544332211); s.registers[3] = UINT64_C(0xffeeddcc12345678);
    assert(verify_page_fault(&f, &s, UINT64_C(0x100000000), SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER, mode) == 8);
    assert(read64(&f.machine, DATA_PA + PAGE_SIZE - 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
    assert(read64(&f.machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a5a5a5a5a));
    assert(read64(&f.machine, TABLE_PA + 3 * PAGE_SIZE + 511 * 8) == first);
    write64(&f.machine, TABLE_PA + 3 * PAGE_SIZE, second);
    SkrX64RunResult r;
    assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(s.rip == NX_VA + sizeof code && r.memory_address == UINT64_C(0xfffffffc));
    assert(s.rflags & 0x40);
    assert(read64(&f.machine, DATA_PA + PAGE_SIZE - 8) == UINT64_C(0x12345678a5a5a5a5));
    assert(read64(&f.machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a44332211));
}

static void pair_fetch_and_code_alias(SkrX64RunMode mode) {
    Fixture f; init_fixture(&f);
    uint8_t head[PAGE_SIZE] = {0}, tail[PAGE_SIZE] = {0};
    head[PAGE_SIZE - 2] = 0xf0; head[PAGE_SIZE - 1] = 0x0f;
    tail[0] = 0xc7; tail[1] = 0x0f;
    const uint64_t first = (CODE_PA + PAGE_SIZE) | PTE_PRESENT;
    const uint64_t second = (NX_PA + PAGE_SIZE) | PTE_PRESENT;
    assert(skr_machine_map_ram(&f.machine, CODE_PA + PAGE_SIZE, head, sizeof head,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f.machine, NX_PA + PAGE_SIZE, tail, sizeof tail,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(&f.machine, leaf_address(CODE_VA), first);
    write64(&f.machine, leaf_address(NX_VA), second | PTE_NX);
    write64(&f.machine, leaf_address(DATA_VA), DATA_PA | PTE_PRESENT | PTE_WRITE);
    SkrX64SystemState s = initial_state(0, NX_VA - 2);
    s.registers[7] = DATA_VA + DATA_OFFSET;
    const uint64_t original_flags = s.rflags;
    assert(verify_page_fault(&f, &s, NX_VA, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION, mode) == 1);
    assert(read64(&f.machine, leaf_address(CODE_VA)) == first);
    assert(read64(&f.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA && s.rflags == original_flags);
    write64(&f.machine, leaf_address(NX_VA), second);
    SkrX64RunResult r;
    assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions == 1);
    assert(s.rip == NX_VA + 2);

    init_fixture(&f);
    const uint8_t modify[] = {0x66,0x66,0x66,0x66,0x66,0x0f,0xc7,0x0f};
    memcpy(f.control, modify, sizeof modify); memset(f.control + 8, 0xcc, 8);
    const uint64_t alias = CODE_PA + PAGE_SIZE;
    assert(skr_machine_map_ram(&f.machine, alias, f.control, sizeof f.control,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(&f.machine, leaf_address(DATA_VA), alias | PTE_PRESENT | PTE_WRITE);
    s = initial_state(0, CODE_VA); s.registers[7] = DATA_VA + 8;
    s.registers[0] = s.registers[2] = UINT64_C(0xcccccccc);
    s.registers[1] = s.registers[3] = UINT64_C(0x90909090);
    assert(run(&f, &prepared, &s, 2, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 2 && s.rip == CODE_VA + 9 && (s.rflags & 0x40));
    for (unsigned i = 8; i < 16; ++i) assert(f.control[i] == 0x90);
}

static void pair_cpuid(SkrX64RunMode mode) {
    uint32_t expected = UINT32_C(0xa170);
#if defined(SKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87) && defined(SKR_DIAGNOSTIC_TRACK_OS_XMM)
    expected |= 1u; /* Preserve the pre-existing explicit diagnostic profile. */
#endif
    const SkrX64CpuidResult identity = skr_x64_cpuid(&prepared, 1, 0);
    assert(identity.eax == 0x600 && !identity.ebx && !identity.ecx && identity.edx == expected);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture f; init_fixture(&f);
        f.control[0] = 0x0f; f.control[1] = 0xa2;
        SkrX64SystemState s = initial_state(cpl, CODE_VA);
        s.registers[0] = 1; s.registers[1] = 0;
        const uint64_t flags = s.rflags;
        SkrX64RunResult r;
        assert(run(&f, &prepared, &s, 1, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions == 1 && s.rip == CODE_VA + 2 && s.rflags == flags);
        assert(s.registers[0] == 0x600 && !s.registers[3] && !s.registers[1] && s.registers[2] == expected);
    }
}

static void pair_cached_loop(SkrX64RunMode mode) {
    Fixture f; init_fixture(&f);
    const uint8_t loop[] = {0xf0, 0x0f, 0xc7, 0x0f, 0xeb, 0xfa};
    memcpy(f.control, loop, sizeof loop);
    write64(&f.machine, leaf_address(DATA_VA), DATA_PA | PTE_PRESENT | PTE_WRITE);
    SkrX64SystemState s = initial_state(0, CODE_VA);
    s.registers[7] = DATA_VA + DATA_OFFSET;
    s.registers[0] = UINT64_C(0xdeadbeef00000000) | (uint32_t)INITIAL_DATA;
    s.registers[2] = UINT64_C(0xbaddecaf00000000) | (uint32_t)(INITIAL_DATA >> 32);
    s.registers[1] = UINT64_C(0xffeeddcc44332211);
    s.registers[3] = UINT64_C(0x6655443387654321);
    SkrX64RunResult r;
    assert(run(&f, &prepared, &s, 200, mode, &r) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions == 200 && s.rip == CODE_VA && (s.rflags & 0x40));
    assert(s.registers[0] == UINT64_C(0x87654321) && s.registers[2] == UINT64_C(0x44332211));
    assert(read64(&f.machine, DATA_PA + DATA_OFFSET) == UINT64_C(0x4433221187654321));
    if (mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks == 200 && r.cache_hits > 0);
}

static void pair_decode_controls(void) {
    UsirProgram program;
    UsirInstruction instructions[128]; UsirType values[256];
    assert(usir_program_init_borrowed(&program, instructions, 128, values, 255) == USIR_STATUS_OK);
    SkrX64LiftResult lift;
    const uint8_t full[] = {0xf0, 0x65, 0x66, 0x67, 0x47, 0x0f, 0xc7, 0x8c, 0x8b, 1, 2, 3, 4};
    for (unsigned n = 1; n < sizeof full; ++n) {
        assert(skr_x64_lift_system_block(full, n, CODE_VA, 1, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !lift.bytes_consumed);
    }
    assert(skr_x64_lift_system_block(full, sizeof full, CODE_VA, 1, &program, &lift) == USIR_STATUS_OK);
    assert(lift.bytes_consumed == sizeof full && lift.memory_access.width == 8);
    assert(lift.memory_access.is_read_modify_write && lift.memory_access.is_store && lift.memory_access.is_ram_only);
    /* No change to the standalone application profile. */
    assert(skr_x64_lift_block(full + 5, sizeof full - 5, CODE_VA, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    const struct { uint8_t bytes[5]; unsigned size; } invalid[] = {
        {{0x0f, 0xc7, 0xc8}, 3}, {{0xf0, 0x0f, 0xc7, 0xc8}, 4},
        {{0x0f, 0xc7, 0x07}, 3}, {{0x0f, 0xc7, 0x17}, 3},
        {{0x48, 0x0f, 0xc7, 0x0f}, 4}, {{0x66, 0x48, 0x0f, 0xc7, 0x0f}, 5}
    };
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(skr_x64_lift_system_block(invalid[i].bytes, invalid[i].size, CODE_VA, 1,
                                        &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(!lift.instruction_count && !lift.bytes_consumed && !lift.needs_more);
    }
    uint8_t max[16]; memset(max, 0x66, sizeof max);
    memcpy(max + 12, full + 5, 3); max[14] = 0x0f;
    assert(skr_x64_lift_system_block(max, 15, CODE_VA, 1, &program, &lift) == USIR_STATUS_OK);
    assert(lift.bytes_consumed == 15);
    memset(max, 0x66, sizeof max); max[13] = 0x0f; max[14] = 0xc7; max[15] = 0x0f;
    assert(skr_x64_lift_system_block(max, sizeof max, CODE_VA, 1, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(!lift.instruction_count && !lift.needs_more);
    usir_program_free(&program);
}

static void check(SkrX64RunMode mode) {
    unsigned matrix = pair_matrix(mode), faults = pair_faults(mode);
    pair_alias_and_mmio(mode);
    pair_prefixes_and_defined_flags(mode);
    pair_write_permissions(mode);
    pair_address32_boundary(mode);
    pair_fetch_and_code_alias(mode);
    pair_cpuid(mode);
    pair_cached_loop(mode);
    printf("AMD64 CMPXCHG8B %s: PASS (%u matrix, %u split permission faults; PTE alias and zero MMIO callbacks)\n",
           mode == SKR_X64_RUN_NATIVE ? "AArch64" : "reference", matrix, faults);
    puts("CMPXCHG8B prefix/definedness, CPL/WP, physical read permission, 4GiB operand boundary, NX split fetch and code alias: PASS");
}

int main(void) {
    check(SKR_X64_RUN_REFERENCE);
    pair_decode_controls();
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        check(SKR_X64_RUN_NATIVE);
    return 0;
}
