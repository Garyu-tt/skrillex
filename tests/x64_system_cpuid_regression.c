/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_aot.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    BRANCH_OFFSET = 16,
    BRANCH_END = 36,
    INVLPG_WARMUP = 48,
    INVLPG_OFFSET = 51,
    BAD_INVLPG = 56,
    LOCKED_CPUID = 64,
    PREFIXED_INVLPG = 72,
    REX_INVLPG_WARMUP = 80,
    REX_INVLPG = 83,
    TSC_SEQUENCE = 96,
    TSC_READ_MSR = 104,
    TSC_WRITE_MSR = 108,
    TSC_LOOP = 112,
    BSWAP_PROBE = 144,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    USER_CS_INDEX = 24,
    USER_SS_INDEX = 32,
    USER_CS = USER_CS_INDEX | 3,
    USER_SS = USER_SS_INDEX | 3,
    GDT_LIMIT = USER_SS_INDEX + 7
};

#define CODE_VA UINT64_C(0x0000306600000000)
#define GDT_VA (CODE_VA + PAGE_SIZE)
#define DATA_VA (CODE_VA + 2 * PAGE_SIZE)
#define UNMAPPED_VA (CODE_VA + 3 * PAGE_SIZE)
#define TABLE_PA UINT64_C(0x11000000)
#define CODE_PA UINT64_C(0x21000000)
#define GDT_PA UINT64_C(0x33000000)
#define UNBACKED_PA UINT64_C(0x42000000)
#define NONCANONICAL UINT64_C(0x0000800000000123)
#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0xcd5))
#define HIGH_REGISTER UINT64_C(0x91fe263500000000)
#define INITIAL_CR2 UINT64_C(0x1234abcde)
#define CPUID_TSC (UINT32_C(1) << 4)
#define CPUID_MSR (UINT32_C(1) << 5)
#define CPUID_PAE (UINT32_C(1) << 6)
#define CPUID_CX8 (UINT32_C(1) << 8)
#define CPUID_PGE (UINT32_C(1) << 13)
#define CPUID_CMOV (UINT32_C(1) << 15)
#define CPUID_SYSCALL (UINT32_C(1) << 11)
#define CPUID_NX (UINT32_C(1) << 20)
#define CPUID_1G (UINT32_C(1) << 26)
#define CPUID_LM (UINT32_C(1) << 29)
#define PRESENT_MARK UINT64_C(0xd91a6f42)
#define MISSING_MARK UINT64_C(0x5ca7ed13)

static const uint8_t guest_code[] = {
    0x0f, 0xa2,                         /* cpuid */
    0xcc,
    [BRANCH_OFFSET] = 0x0f, 0xa2,      /* cpuid */
    0x21, 0xf2,                         /* and edx,esi */
    0x75, 0x08,                         /* jnz to the feature-present path */
    0x41, 0xb8, 0x13, 0xed, 0xa7, 0x5c, /* mov r8d,MISSING_MARK */
    0xeb, 0x06,
    0x41, 0xb8, 0x42, 0x6f, 0x1a, 0xd9, /* mov r8d,PRESENT_MARK */
    [BRANCH_END] = 0xcc,
    [INVLPG_WARMUP] = 0x90, 0xeb, 0x00, /* nop; jmp to INVLPG */
    [INVLPG_OFFSET] = 0x0f, 0x01, 0x3b, /* invlpg [rbx] */
    0xcc,
    [BAD_INVLPG] = 0x0f, 0x01, 0xfb,    /* /7 with a register operand */
    [LOCKED_CPUID] = 0xf0, 0x0f, 0xa2,
    [PREFIXED_INVLPG] = 0x66, 0x0f, 0x01, 0x3b,
    [REX_INVLPG_WARMUP] = 0x90, 0xeb, 0x00,
    [REX_INVLPG] = 0x41, 0x0f, 0x01, 0x3b, /* invlpg [r11] */
    [TSC_SEQUENCE] = 0x0f, 0x31, 0x90, 0x0f, 0x31, 0xcc,
    [TSC_READ_MSR] = 0x0f, 0x32, 0xcc,
    [TSC_WRITE_MSR] = 0x0f, 0x30, 0xcc,
    [TSC_LOOP] = 0x90, 0xeb, 0xfd,      /* nop; loop without a TSC access */
    [BSWAP_PROBE + 7] = 0xcc
};

static const SkrX64MmuConfig full_paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1,
    .nx_enabled = 1, .allow_1g_pages = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t code[sizeof guest_code];
    uint8_t gdt[PAGE_SIZE];
} Fixture;

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t linear) {
    return TABLE_PA + 3 * PAGE_SIZE + index_offset(linear, 12);
}

static void write64(const SkrMachine *machine, uint64_t address, uint64_t value) {
    assert(skr_machine_write_le(machine, address, 8, value) == SKR_MACHINE_OK);
}

static uint64_t read64(const SkrMachine *machine, uint64_t address) {
    uint64_t value;
    assert(skr_machine_read_le(machine, address, 8, &value) == SKR_MACHINE_OK);
    return value;
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, GDT_PA, fixture->gdt, sizeof fixture->gdt,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE);
    /* Its PTE exists, but no host RAM backs the translated data page. */
    write64(machine, leaf_address(DATA_VA), UNBACKED_PA | PTE_PRESENT);
    write64(machine, GDT_PA + KERNEL_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + KERNEL_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + USER_CS_INDEX, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + USER_SS_INDEX, STACK_DESCRIPTOR | DESC_DPL3);
}

static SkrX64RunStatus run_clock(Fixture *fixture, const SkrX64MmuConfig *paging,
                           SkrX64SystemState *state, size_t budget, SkrX64RunMode mode,
                           SkrX64RunResult *result, const SkrX64TscClock *clock) {
    const SkrX64SystemConfig config = {
        .idt = {
            .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1
        },
        .lapic = &fixture->lapic, .tsc_clock = clock
    };
    return skr_x64_run_system(&fixture->machine, paging, &config, CODE_VA,
                              sizeof guest_code, state, budget, mode, result);
}

static SkrX64RunStatus run(Fixture *fixture, const SkrX64MmuConfig *paging,
                           SkrX64SystemState *state, size_t budget, SkrX64RunMode mode,
                           SkrX64RunResult *result) {
    return run_clock(fixture, paging, state, budget, mode, result, NULL);
}

static SkrX64SystemState initial_state(unsigned cpl, size_t offset) {
    SkrX64SystemState state = {
        .rip = CODE_VA + offset,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS : KERNEL_CS,
        .ss = cpl ? USER_SS : KERNEL_SS,
        .segments_loaded = 1,
        .cr2 = INITIAL_CR2,
        .segment_bases = {.fs = DATA_VA, .gs = GDT_VA, .kernel_gs = UNMAPPED_VA}
    };
    for (size_t reg = 0; reg < sizeof state.registers / sizeof state.registers[0]; ++reg)
        state.registers[reg] = HIGH_REGISTER | reg;
    state.registers[4] = DATA_VA + 0xff0;
    return state;
}

static void verify_control_state(const SkrX64SystemState *before, const SkrX64SystemState *after) {
    assert(after->rflags == before->rflags && after->defined_flags == before->defined_flags);
    assert(after->cs == before->cs && after->ss == before->ss && after->cr2 == before->cr2);
    assert(after->segment_bases.fs == before->segment_bases.fs);
    assert(after->segment_bases.gs == before->segment_bases.gs);
    assert(after->segment_bases.kernel_gs == before->segment_bases.kernel_gs);
    assert(!after->interrupt_shadow && !after->halted);
}

typedef struct Query {
    uint32_t leaf;
    uint32_t subleaf;
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
} Query;

static void verify_leaf(Fixture *fixture, const SkrX64MmuConfig *paging, unsigned cpl,
                        Query query, SkrX64RunMode mode) {
    SkrX64SystemState state = initial_state(cpl, 0);
    state.registers[0] = HIGH_REGISTER | query.leaf;
    state.registers[1] = HIGH_REGISTER | query.subleaf;
    SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(fixture, paging, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + 2 && result.guest_pc == state.rip);
    assert(!result.interrupt_entries && !result.exception_entries && !result.mmio_accesses);
    assert(state.registers[0] == query.eax && state.registers[3] == query.ebx);
    assert(state.registers[1] == query.ecx && state.registers[2] == query.edx);
    assert(!memcmp(before.registers + 4, state.registers + 4, 12 * sizeof state.registers[0]));
    verify_control_state(&before, &state);
}

static void verify_cpuid_leaves(Fixture *fixture, unsigned cpl, SkrX64RunMode mode) {
    const Query queries[] = {
#ifdef SKR_DIAGNOSTIC_PROBE_AMD64_V1
        {0, UINT32_MAX, 7, UINT32_C(0x756e6547), UINT32_C(0x6c65746e), UINT32_C(0x49656e69)},
        {1, 17, UINT32_C(0x600), 0, 0, UINT32_C(0x0780a171)},
#else
        {0, UINT32_MAX, 7, UINT32_C(0x69726b53), UINT32_C(0x21555043), UINT32_C(0x78656c6c)},
#if defined(SKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87) && defined(SKR_DIAGNOSTIC_TRACK_OS_XMM)
        {1, 17, UINT32_C(0x600), 0, 0, UINT32_C(0xa171)},
#else
        {1, 17, UINT32_C(0x600), 0, 0, CPUID_TSC | CPUID_MSR | CPUID_PAE | CPUID_CX8 | CPUID_PGE | CPUID_CMOV},
#endif
#endif
        {.leaf = 2},
        {.leaf = 7},
        {.leaf = 7, .subleaf = UINT32_MAX},
        {.leaf = 8},
        {.leaf = UINT32_C(0x80000000), .subleaf = 5, .eax = UINT32_C(0x80000008)},
        {.leaf = UINT32_C(0x80000002)},
        {.leaf = UINT32_C(0x80000009)},
        {.leaf = UINT32_MAX, .subleaf = 3}
    };
    for (size_t index = 0; index < sizeof queries / sizeof queries[0]; ++index)
        verify_leaf(fixture, &full_paging, cpl, queries[index], mode);

    const unsigned widths[] = {32, 36, 48, 52};
    for (size_t index = 0; index < sizeof widths / sizeof widths[0]; ++index) {
        SkrX64MmuConfig paging = full_paging;
        paging.physical_address_bits = widths[index];
        paging.nx_enabled = (index & 1u) != 0;
        paging.allow_1g_pages = (index & 2u) != 0;
        const uint32_t edx = CPUID_SYSCALL | CPUID_LM | (paging.nx_enabled ? CPUID_NX : 0u) |
                             (paging.allow_1g_pages ? CPUID_1G : 0u);
        verify_leaf(fixture, &paging, cpl,
                    (Query){.leaf = UINT32_C(0x80000001), .subleaf = UINT32_MAX, .edx = edx}, mode);
        verify_leaf(fixture, &paging, cpl,
                    (Query){.leaf = UINT32_C(0x80000008), .subleaf = 7,
                            .eax = (48u << 8) | widths[index]}, mode);
    }
}

static void verify_feature_branch(Fixture *fixture, unsigned cpl, SkrX64RunMode mode) {
    const uint32_t features[] = {CPUID_MSR, UINT32_C(1) << 26}; /* MSR and profile-dependent SSE2. */
#ifdef SKR_DIAGNOSTIC_PROBE_AMD64_V1
    const uint64_t expected[] = {PRESENT_MARK, PRESENT_MARK};
    const uint64_t masked[] = {CPUID_MSR, UINT32_C(1) << 26};
#else
    const uint64_t expected[] = {PRESENT_MARK, MISSING_MARK};
    const uint64_t masked[] = {CPUID_MSR, 0};
#endif
    for (size_t choice = 0; choice < sizeof features / sizeof features[0]; ++choice) {
        SkrX64SystemState state = initial_state(cpl, BRANCH_OFFSET);
        state.registers[0] = HIGH_REGISTER | 1;
        state.registers[6] = HIGH_REGISTER | features[choice];
        SkrX64RunResult result;
        /* Stop before INT3, whose architectural delivery is enabled by the
         * diagnostic CPU. The feature branch itself is the observation. */
        const size_t budget = masked[choice] ? 4 : 5;
        assert(run(fixture, &full_paging, &state, budget, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(state.rip == CODE_VA + BRANCH_END && result.instructions == budget);
        assert(!result.exception_entries && !result.interrupt_entries);
        assert(state.registers[8] == expected[choice]);
        assert(state.registers[2] == masked[choice]);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static void verify_invlpg(Fixture *fixture, SkrX64RunMode mode) {
    const uint64_t targets[] = {DATA_VA + 0x40, UNMAPPED_VA, NONCANONICAL};
    const SkrMachine *machine = &fixture->machine;
    for (size_t index = 0; index < sizeof targets / sizeof targets[0]; ++index) {
        SkrX64SystemState state = initial_state(0, INVLPG_WARMUP);
        state.registers[3] = targets[index];
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(fixture, &full_paging, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 3 && state.rip == CODE_VA + INVLPG_OFFSET + 3);
        assert(!result.exception_entries && !result.mmio_accesses && result.mmu_status == SKR_X64_MMU_OK);
        assert(!memcmp(before.registers, state.registers, sizeof before.registers));
        verify_control_state(&before, &state);
        assert(read64(machine, leaf_address(DATA_VA)) == (UNBACKED_PA | PTE_PRESENT));
        assert(!read64(machine, leaf_address(UNMAPPED_VA)));
        if (mode == SKR_X64_RUN_NATIVE) {
            assert(result.native_blocks > 0);
            assert((result.invalidated_blocks != 0) == (targets[index] != NONCANONICAL));
        }
    }

    SkrX64SystemState rex = initial_state(0, REX_INVLPG_WARMUP);
    rex.registers[3] = NONCANONICAL;
    rex.registers[11] = DATA_VA + 0x40;
    SkrX64RunResult rex_result;
    assert(run(fixture, &full_paging, &rex, 3, mode, &rex_result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(rex_result.instructions == 3 && rex.rip == CODE_VA + REX_INVLPG + 4);
    assert(!rex_result.exception_entries && read64(machine, leaf_address(DATA_VA)) ==
           (UNBACKED_PA | PTE_PRESENT));
    if (mode == SKR_X64_RUN_NATIVE) assert(rex_result.invalidated_blocks > 0);

    SkrX64SystemState state = initial_state(3, INVLPG_OFFSET);
    state.registers[3] = DATA_VA;
    SkrX64SystemState before = state;
    SkrX64RunResult result;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    /* IDTR has a zero limit: privilege delivery must fail atomically. */
    assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_vector == 13 &&
           result.interrupt_status == SKR_X64_INTERRUPT_IDT_LIMIT);
#else
    assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_PRIVILEGE_FAULT);
#endif
    assert(!result.instructions && !result.invalidated_blocks && !result.exception_entries);
    assert(state.rip == before.rip && !memcmp(before.registers, state.registers, sizeof before.registers));
    verify_control_state(&before, &state);
}

static void verify_public_and_encoding_boundaries(Fixture *fixture, SkrX64RunMode mode) {
    const size_t system_offsets[] = {0, INVLPG_OFFSET};
    for (size_t index = 0; index < sizeof system_offsets / sizeof system_offsets[0]; ++index) {
        const size_t offset = system_offsets[index];
        const uint64_t rip = CODE_VA + offset;
        SkrX64RunResult result;
        assert(skr_x64_run_code(guest_code, sizeof guest_code, CODE_VA, rip, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == rip);
        assert(skr_x64_run_machine_paged(&fixture->machine, &full_paging, 0, CODE_VA,
                                        sizeof guest_code, rip, NULL, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == rip);
        size_t size = 0;
        assert(skr_x64_aot_build(guest_code + offset, sizeof guest_code - offset, rip, NULL, 0, &size) ==
               SKR_X64_AOT_UNSUPPORTED_GUEST);
    }

    const size_t invalid_offsets[] = {BAD_INVLPG, LOCKED_CPUID, PREFIXED_INVLPG};
    for (size_t index = 0; index < sizeof invalid_offsets / sizeof invalid_offsets[0]; ++index) {
        SkrX64SystemState state = initial_state(0, invalid_offsets[index]);
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == before.rip);
        assert(!memcmp(before.registers, state.registers, sizeof before.registers));
        verify_control_state(&before, &state);
    }
}

static void verify_tsc(Fixture *fixture, SkrX64RunMode mode) {
    const uint64_t starts[] = {0, UINT64_C(0x12345678fffffffe), UINT64_MAX - 1};
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
            SkrX64SystemState state = initial_state(cpl, TSC_SEQUENCE);
            state.tsc = starts[i];
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.tsc == starts[i] + 1);
            assert(state.registers[0] == (uint32_t)starts[i] && state.registers[2] == starts[i] >> 32);
            assert(state.registers[1] == before.registers[1] && state.registers[3] == before.registers[3]);
            assert(!memcmp(state.registers+4, before.registers+4, 12*sizeof(uint64_t)));
            verify_control_state(&before, &state);
            assert(run(fixture, &full_paging, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            const uint64_t second = starts[i] + 2;
            assert(result.instructions == 2 && state.tsc == starts[i] + 3);
            assert(state.registers[0] == (uint32_t)second && state.registers[2] == second >> 32);
            verify_control_state(&before, &state);
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
            /* The sentinel is INT3, already decoded in this profile. Its
             * missing IDT entry must refuse delivery without retirement. */
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(result.interrupt_vector == 3 && result.interrupt_status == SKR_X64_INTERRUPT_IDT_LIMIT);
#else
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
#endif
            assert(!result.instructions && state.tsc == starts[i] + 3);
            /* Same sequence must be independent of the instruction budget partition. */
            SkrX64SystemState combined = before;
            assert(run(fixture, &full_paging, &combined, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(combined.tsc == state.tsc && !memcmp(combined.registers,state.registers,sizeof state.registers));
        }
        SkrX64SystemState state = initial_state(cpl, TSC_WRITE_MSR);
        state.registers[1] = SKR_X64_MSR_TSC;
        state.registers[0] = UINT32_C(0xfffffffe);
        state.registers[2] = UINT32_C(0x12345678);
        const uint64_t written = UINT64_C(0x12345678fffffffe);
        SkrX64RunResult result;
        if (cpl) {
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(result.interrupt_vector == 13);
            assert(!result.instructions && !state.tsc);
        } else {
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(state.tsc == written + 1);
        }
        state.rip = CODE_VA + TSC_READ_MSR;
        if (cpl) {
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(result.interrupt_vector == 13);
            assert(!result.instructions && !state.tsc);
        } else {
            assert(run(fixture, &full_paging, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(state.registers[0] == (uint32_t)(written + 1) && state.registers[2] == (written + 1) >> 32);
            assert(state.tsc == written + 2);
        }
    }
}

typedef struct TestClock {
    uint64_t ticks, offset;
    unsigned reads, writes, fail_read, fail_write;
} TestClock;

static int clock_read(void *context, uint64_t *value) {
    TestClock *clock = context;
    if (++clock->reads == clock->fail_read) return 0;
    *value = clock->ticks + clock->offset;
    return 1;
}

static int clock_write(void *context, uint64_t value) {
    TestClock *clock = context;
    ++clock->writes;
    if (clock->fail_write) return 0;
    clock->offset = value - clock->ticks;
    return 1;
}

static void verify_external_tsc(Fixture *fixture, SkrX64RunMode mode) {
    TestClock clock = {.ticks = UINT64_C(0x1234567800000003)};
    SkrX64TscClock provider = {.read = clock_read, .write = clock_write, .context = &clock};
    SkrX64RunResult result;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        SkrX64SystemState state = initial_state(cpl, TSC_SEQUENCE);
        assert(run_clock(fixture, &full_paging, &state, 1, mode, &result, &provider) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.tsc == clock.ticks);
        assert(state.registers[0] == (uint32_t)clock.ticks && state.registers[2] == clock.ticks >> 32);
        clock.ticks += 10;
        assert(run_clock(fixture, &full_paging, &state, 2, mode, &result, &provider) ==
               SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 2 && state.tsc == clock.ticks);
        assert(state.registers[0] == (uint32_t)clock.ticks && state.registers[2] == clock.ticks >> 32);
    }
    SkrX64SystemState state = initial_state(0, TSC_WRITE_MSR);
    state.registers[1] = SKR_X64_MSR_TSC;
    state.registers[0] = UINT32_MAX - 2u;
    state.registers[2] = UINT32_MAX;
    assert(run_clock(fixture, &full_paging, &state, 1, mode, &result, &provider) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.tsc == UINT64_MAX - 2 && clock.writes == 1);
    clock.ticks += 4;
    state.rip = CODE_VA + TSC_READ_MSR;
    assert(run_clock(fixture, &full_paging, &state, 1, mode, &result, &provider) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.tsc == 1 && state.registers[0] == 1 && !state.registers[2]);

    /* Host failures are precise stops, never guest #GP or invented retirement. */
    clock.reads = 0; clock.fail_read = 1;
    state = initial_state(0, TSC_SEQUENCE); state.tsc = 77;
    const SkrX64SystemState before = state;
    assert(run_clock(fixture, &full_paging, &state, 1, mode, &result, &provider) == SKR_X64_RUN_CLOCK_FAULT);
    assert(!result.instructions && !result.exception_entries && state.rip == before.rip && state.tsc == 77);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(clock.reads == 1);

    clock.fail_read = 0; clock.fail_write = 1;
    const uint64_t offset = clock.offset;
    state = initial_state(0, TSC_WRITE_MSR); state.registers[1] = SKR_X64_MSR_TSC;
    assert(run_clock(fixture, &full_paging, &state, 1, mode, &result, &provider) == SKR_X64_RUN_CLOCK_FAULT);
    assert(!result.instructions && !result.exception_entries && clock.offset == offset);

    clock.fail_write = 0; clock.reads = 0; clock.fail_read = 2;
    state = initial_state(0, TSC_LOOP);
    assert(run_clock(fixture, &full_paging, &state, 4096, mode, &result, &provider) == SKR_X64_RUN_CLOCK_FAULT);
    assert(result.instructions && result.instructions < 4096 && !result.exception_entries && clock.reads == 2);

    provider.write = NULL;
    state = initial_state(0, TSC_SEQUENCE);
    assert(run_clock(fixture, &full_paging, &state, 1, mode, &result, &provider) == SKR_X64_RUN_INVALID_ARGUMENT);
    assert(!result.instructions);
    puts("Optional TSC clock: reads, offset/wrap, periodic sync and precise provider failures: PASS");
}

/* Compare the guest-visible outcome to the corresponding unprefixed
 * instruction, including privilege rejection and the resume address. */
static void verify_implicit_prefixes(Fixture *fixture, SkrX64RunMode mode) {
    const uint8_t opcodes[] = {0xa2, 0x31, 0x32, 0x30};
    uint8_t *slot = fixture->code + LOCKED_CPUID;
    for (size_t op = 0; op < sizeof opcodes; ++op) {
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            SkrX64SystemState initial = initial_state(cpl, LOCKED_CPUID);
            initial.registers[0] = HIGH_REGISTER | 1;
            initial.registers[1] = HIGH_REGISTER | SKR_X64_MSR_TSC;
            initial.tsc = UINT64_C(0x123456789abcdef0);
            slot[0] = 0x0f;
            slot[1] = opcodes[op];
            SkrX64SystemState baseline = initial;
            SkrX64RunResult reference;
            SkrX64RunStatus status = run(fixture, &full_paging, &baseline, 1, mode, &reference);
            assert(status == ((cpl && op >= 2) ? SKR_X64_RUN_INTERRUPT_FAULT :
                                                   SKR_X64_RUN_BUDGET_EXHAUSTED));
            if (cpl && op >= 2) assert(reference.interrupt_vector == 13);
            for (unsigned ov = 0; ov <= 1; ++ov) {
                for (unsigned rex = 0x3f; rex <= 0x4f; ++rex) {
                    size_t n = 0;
                    if (ov) slot[n++] = 0x66;
                    if (rex >= 0x40) slot[n++] = (uint8_t)rex;
                    slot[n] = 0x0f;
                    slot[n + 1] = opcodes[op];
                    SkrX64SystemState state = initial;
                    SkrX64RunResult actual;
                    assert(run(fixture, &full_paging, &state, 1, mode, &actual) == status);
                    if (cpl && op >= 2) assert(actual.interrupt_vector == 13);
                    assert(actual.instructions == reference.instructions);
                    assert(state.rip == baseline.rip + (reference.instructions ? n : 0));
                    assert(state.tsc == baseline.tsc);
                    assert(!memcmp(state.registers, baseline.registers, sizeof state.registers));
                    verify_control_state(&baseline, &state);
                }
            }
        }
    }
}

static void verify_prefetcht0(Fixture *fixture, SkrX64RunMode mode) {
    static const struct {
        uint8_t bytes[8];
        unsigned length;
        int accept;
    } cases[] = {
        {{0x0f, 0x18, 0x0a}, 3, 1},
        {{0x0f, 0x18, 0x4a, 0x40}, 4, 1},
        {{0x0f, 0x18, 0x8c, 0x94, 0x00, 0x10, 0x00, 0x00}, 8, 1},
        {{0x0f, 0x18, 0xc8}, 3, 1}, /* register form of a hint is a NOP */
        {{0x0f, 0x18, 0x02}, 3, 1}, /* PREFETCHNTA: every hint /0-/3 since G14 */
        {{0xf0, 0x0f, 0x18, 0x0a}, 4, 0}
    };
    uint8_t *slot = fixture->code + LOCKED_CPUID;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        memcpy(slot, cases[i].bytes, cases[i].length);
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            SkrX64SystemState state = initial_state(cpl, LOCKED_CPUID);
            state.registers[2] = NONCANONICAL;
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(fixture, &full_paging, &state, 1, mode, &result) ==
                   (cases[i].accept ? SKR_X64_RUN_BUDGET_EXHAUSTED : SKR_X64_RUN_UNSUPPORTED_GUEST));
            assert(result.instructions == (size_t)cases[i].accept);
            assert(state.rip == before.rip + (cases[i].accept ? cases[i].length : 0u));
            assert(!result.memory_width);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            verify_control_state(&before, &state);
        }
    }
    puts("AMD64 PREFETCHT0 length and no guest memory access: PASS");
}

/* Byte-at-a-time oracle kept independent of the staged mask/shift lowering. */
static uint64_t expected_bswap(uint64_t input, unsigned width) {
    uint64_t output = 0;
    for (unsigned byte = 0; byte < width / 8; ++byte)
        output = (output << 8) | ((input >> (byte * 8)) & UINT64_C(0xff));
    return output;
}

static void verify_bswap(Fixture *fixture, SkrX64RunMode mode) {
    static const uint64_t inputs[] = {
        UINT64_C(0xf10123b5476789ea), 0, UINT64_MAX,
        UINT64_C(0x8000000000000001), UINT64_C(0x0102040810204080),
        UINT64_C(0xffffffff00000000), UINT64_C(0x00000000ffffffff),
        UINT64_C(0xaa55aa55aa55aa55)
    };
    static const struct {
        uint64_t input;
        uint64_t dword;
        uint64_t qword;
    } witness = {
        UINT64_C(0xf10123b5476789ea),
        UINT64_C(0x00000000ea896747),
        UINT64_C(0xea896747b52301f1)
    };
    unsigned accepted = 0;
    unsigned rejected16 = 0;
    unsigned rejected_lock = 0;
    unsigned exact_witnesses = 0;

    assert(inputs[0] == witness.input);
    assert(expected_bswap(witness.input, 32) == witness.dword);
    assert(expected_bswap(witness.input, 64) == witness.qword);

    /* No REX plus every 40..4f prefix: B selects the bank, W selects the
     * width, and R/X are ignored. REX.W takes precedence over 66. */
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (unsigned prefix = 0; prefix <= 16; ++prefix) {
            const unsigned rex = prefix ? 0x40 + prefix - 1 : 0;
            for (unsigned override = 0; override <= 1; ++override) {
                for (unsigned low = 0; low < 8; ++low) {
                    uint8_t *code = fixture->code + BSWAP_PROBE;
                    memset(code, 0xcc, 8);
                    size_t length = 0;
                    if (override) code[length++] = 0x66;
                    if (rex) code[length++] = (uint8_t)rex;
                    code[length++] = 0x0f;
                    code[length++] = (uint8_t)(0xc8 + low);
                    const unsigned dest = low + 8 * (rex & 1u);
                    const unsigned wide = (rex & 8u) != 0;
                    const unsigned accept = !override || wide;

                    if (accept) {
                        for (size_t sample = 0;
                             sample < sizeof inputs / sizeof inputs[0];
                             ++sample) {
                            const unsigned width = wide ? 64 : 32;
                            const uint64_t expected = sample == 0
                                ? (wide ? witness.qword : witness.dword)
                                : expected_bswap(inputs[sample], width);
                            if (sample == 0)
                                assert(expected == expected_bswap(inputs[sample], width));
                            if (!cpl && !override && rex == 0x48 && low == 6 && !sample) {
                                assert(length == 3 && code[0] == 0x48 &&
                                       code[1] == 0x0f && code[2] == 0xce);
                                assert(expected == witness.qword);
                                ++exact_witnesses;
                            }

                            SkrX64SystemState state = initial_state(cpl, BSWAP_PROBE);
                            state.registers[dest] = inputs[sample];
                            state.tsc = UINT64_C(0x123456789ab) + sample;
                            if (cpl) state.rflags ^= UINT64_C(0x8d5);
                            const SkrX64SystemState before = state;
                            SkrX64RunResult result;
                            assert(run(fixture, &full_paging, &state, 1, mode,
                                       &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                            assert(result.instructions == 1 &&
                                   state.rip == before.rip + length &&
                                   result.guest_pc == state.rip);
                            assert(state.tsc == before.tsc + 1);
                            assert(!result.memory_width && !result.mmio_accesses &&
                                   !result.interrupt_entries && !result.exception_entries);
                            for (unsigned reg = 0; reg < 16; ++reg)
                                assert(state.registers[reg] ==
                                       (reg == dest ? expected : before.registers[reg]));
                            verify_control_state(&before, &state);
                            if (mode == SKR_X64_RUN_NATIVE)
                                assert(result.native_blocks == 1);
                        }
                        ++accepted;
                    } else {
                        SkrX64SystemState state = initial_state(cpl, BSWAP_PROBE);
                        state.registers[dest] = witness.input;
                        state.tsc = UINT64_C(0xfedcba9876543210);
                        if (cpl) state.rflags ^= UINT64_C(0x8d5);
                        const SkrX64SystemState before = state;
                        SkrX64RunResult result;
                        assert(run(fixture, &full_paging, &state, 1, mode,
                                   &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
                        assert(!result.instructions && state.rip == before.rip &&
                               result.guest_pc == before.rip &&
                               state.tsc == before.tsc);
                        assert(!result.memory_width && !result.mmio_accesses &&
                               !result.interrupt_entries && !result.exception_entries &&
                               !result.native_blocks);
                        assert(!memcmp(state.registers, before.registers,
                                       sizeof state.registers));
                        verify_control_state(&before, &state);
                        ++rejected16;
                    }
                }
            }
        }
    }

    /* LOCK is invalid for every otherwise supported r32/r64 encoding,
     * including the 66+REX.W spelling. Refusal must be transactional. */
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (unsigned prefix = 0; prefix <= 16; ++prefix) {
            const unsigned rex = prefix ? 0x40 + prefix - 1 : 0;
            const unsigned wide = (rex & 8u) != 0;
            for (unsigned override = 0; override <= wide; ++override) {
                for (unsigned low = 0; low < 8; ++low) {
                    uint8_t *code = fixture->code + BSWAP_PROBE;
                    memset(code, 0xcc, 8);
                    size_t length = 0;
                    code[length++] = 0xf0;
                    if (override) code[length++] = 0x66;
                    if (rex) code[length++] = (uint8_t)rex;
                    code[length++] = 0x0f;
                    code[length++] = (uint8_t)(0xc8 + low);
                    const unsigned dest = low + 8 * (rex & 1u);
                    SkrX64SystemState state = initial_state(cpl, BSWAP_PROBE);
                    state.registers[dest] = witness.input;
                    state.tsc = UINT64_C(0xfedcba9876543210);
                    if (cpl) state.rflags ^= UINT64_C(0x8d5);
                    const SkrX64SystemState before = state;
                    SkrX64RunResult result;
                    assert(run(fixture, &full_paging, &state, 1, mode,
                               &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
                    assert(!result.instructions && state.rip == before.rip &&
                           result.guest_pc == before.rip &&
                           state.tsc == before.tsc);
                    assert(!result.memory_width && !result.mmio_accesses &&
                           !result.interrupt_entries && !result.exception_entries &&
                           !result.native_blocks);
                    assert(!memcmp(state.registers, before.registers,
                                   sizeof state.registers));
                    verify_control_state(&before, &state);
                    ++rejected_lock;
                }
            }
        }
    }

    assert(accepted == 400 && rejected16 == 144 && rejected_lock == 400);
    assert(exact_witnesses == 1);
    puts("AMD64 BSWAP: 400 encodings x 8 values, 144 operand16 and 400 LOCK refusals: PASS");
}

static void verify_all(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    verify_cpuid_leaves(&fixture, 0, mode);
    verify_cpuid_leaves(&fixture, 3, mode);
    verify_feature_branch(&fixture, 0, mode);
    verify_feature_branch(&fixture, 3, mode);
    verify_invlpg(&fixture, mode);
    verify_tsc(&fixture, mode);
    verify_external_tsc(&fixture, mode);
    verify_public_and_encoding_boundaries(&fixture, mode);
    verify_implicit_prefixes(&fixture, mode);
    verify_prefetcht0(&fixture, mode);
    verify_bswap(&fixture, mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest CPUID feature branch and INVLPG: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest CPUID feature branch and INVLPG: PASS");
    }
    return 0;
}
