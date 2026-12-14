/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_lift.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    CR0_WRITE_OFFSET = 4,
    CR0_READBACK_OFFSET = 7,
    WRITE_ALLOWED_OFFSET = 11,
    CR0_READ_WP_OFFSET = 18,
    WRITE_DENIED_OFFSET = 22,
    EFER_FIRST_READ = 64,
    EFER_WRITE = 66,
    EFER_SECOND_READ = 68,
    CPUID_OFFSET = 70,
    CR4_READ = 80,
    CR4_WRITE = 84,
    CR4_READ_RSP = 88,
    AND_BYTE_AL = 0x100,
    AND_BYTE_AH = 0x104,
    AND_BYTE_SPL = 0x108,
    AND_BYTE_R8B = 0x10c,
    AND_BYTE_MEMORY = 0x110,
    SBB_WORD_MEMORY = 0x118,
    ARITHMETIC_RIP_ADD = 0x120,
    ARITHMETIC_RIP_LENGTH = 7,
    ARITHMETIC_RIP_SUB = ARITHMETIC_RIP_ADD + ARITHMETIC_RIP_LENGTH,
    CR4_LINUX_READ = 0x140,
    CR4_LINUX_BTS = CR4_LINUX_READ + 3,
    CR4_LINUX_WRITE = CR4_LINUX_BTS + 4,
    CR4_LINUX_READBACK = CR4_LINUX_WRITE + 3,
    CR0_FWAIT = 0x160,
    INC_MEMORY_QWORD = 0x168,
    DEC_MEMORY_QWORD = 0x16c,
    LOCK_CMPXCHG = 0x170,
    LOCK_CMPXCHG_ACCUMULATOR = 0x178,
    LOCK_CMPXCHG_SOURCE_POINTER = 0x180,
    LOCK_INC_DWORD = 0x188,
    LOCK_DEC_DWORD = 0x190,
    LOCK_INC_QWORD = 0x198,
    LOCK_DEC_QWORD = 0x1a0,
    OR_BYTE_MEMORY = 0x1a8,
    SETCC_MEMORY = 0x1b0,
    LOCK_OR_BYTE_MEMORY = 0x1b8,
    BT_MEMORY = 0x1c0,
    BTS_MEMORY = 0x1c8,
    AND_DWORD_RIP = 0x1d0,
    ADD_WORD_MEMORY = 0x1d8,
    ADD_WORD_MEMORY_LENGTH = 4,
    ADC_SEED_CMP = 0x1e0,
    ADC_ESI = ADC_SEED_CMP + 3,
    ADC_EXTENDED = 0x1e8,
    LOCK_CMPXCHG_DWORD = 0x1f0,
    LOCK_CMPXCHG_DWORD_EXTENDED = 0x1f4,
    LOCK_CMPXCHG_DWORD_ALIAS = 0x1fa,
    BOOT_ENTRY_OFFSET = 0x200,
    INC_MEMORY_RIP = 0x481,
    DEC_MEMORY_RIP = 0x4af,
    BOOT_CS = 0x10,
    BOOT_DS = 0x18,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    USER_CS_INDEX = 24,
    USER_SS_INDEX = 32,
    USER_CS = USER_CS_INDEX | 3,
    USER_SS = USER_SS_INDEX | 3,
    GDT_LIMIT = USER_SS_INDEX + 7,
    PF_VECTOR = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR,
    IDT_LIMIT = PF_VECTOR * 16 + 15,
    DATA_OFFSET = 0x38
};

#define CODE_VA UINT64_C(0x0000306600000000)
#define NX_VA (CODE_VA + PAGE_SIZE)
#define GDT_VA (CODE_VA + 2 * PAGE_SIZE)
#define IDT_VA (CODE_VA + 3 * PAGE_SIZE)
#define DATA_VA (CODE_VA + 4 * PAGE_SIZE)
#define USER_DATA_VA (CODE_VA + 5 * PAGE_SIZE)
#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x210000000)
#define NX_PA UINT64_C(0x330000000)
#define GDT_PA UINT64_C(0x420000000)
#define IDT_PA UINT64_C(0x530000000)
#define DATA_PA UINT64_C(0x640000000)
#define USER_DATA_PA UINT64_C(0x750000000)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define CR0_BASE (SKR_X64_CR0_PE | SKR_X64_CR0_ET | SKR_X64_CR0_NE | SKR_X64_CR0_PG)
#define EFER_BASE (SKR_X64_EFER_LME | SKR_X64_EFER_LMA | SKR_X64_EFER_SCE)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0x441))
#define RFLAGS_DF (UINT64_C(1) << 10)
#define ALU_INITIAL_RFLAGS (INITIAL_RFLAGS | UINT64_C(0x894))
#define INITIAL_CR2 UINT64_C(0x1234abcde)
#define INITIAL_DATA UINT64_C(0xc5124a68f0b37e95)
#define STORED_DATA UINT64_C(0x4c18e2b960f37da5)
#define DENIED_DATA UINT64_C(0xfedcb5127a0e8693)
#define CODE_MARK UINT64_C(0x44332211)
#define CPUID_NX (UINT64_C(1) << 20)

static const uint8_t control_code[] = {
    0x41, 0x0f, 0x20, 0xc0,                   /* mov r8,cr0 */
    [CR0_WRITE_OFFSET] = 0x0f, 0x22, 0xc0,    /* mov cr0,rax */
    [CR0_READBACK_OFFSET] = 0x41, 0x0f, 0x20, 0xc1, /* mov r9,cr0 */
    [WRITE_ALLOWED_OFFSET] = 0x48, 0x89, 0x13, /* mov [rbx],rdx */
    0x41, 0x0f, 0x22, 0xc2,                   /* mov cr0,r10 */
    [CR0_READ_WP_OFFSET] = 0x41, 0x0f, 0x20, 0xc3, /* mov r11,cr0 */
    [WRITE_DENIED_OFFSET] = 0x48, 0x89, 0x33, /* mov [rbx],rsi */
    0xf4,
    [EFER_FIRST_READ] = 0x0f, 0x32,
    [EFER_WRITE] = 0x0f, 0x30,
    [EFER_SECOND_READ] = 0x0f, 0x32,
    [CPUID_OFFSET] = 0x0f, 0xa2,
    [CR4_READ] = 0x41, 0x0f, 0x20, 0xe0,       /* mov r8,cr4 */
    [CR4_WRITE] = 0x41, 0x0f, 0x22, 0xe1,      /* mov cr4,r9 */
    [CR4_READ_RSP] = 0x0f, 0x20, 0xe4,         /* mov rsp,cr4 */
    [AND_BYTE_AL] = 0x80, 0xe0, 3,              /* and al,3 */
    [AND_BYTE_AH] = 0x80, 0xe4, 0x80,           /* and ah,0x80 */
    [AND_BYTE_SPL] = 0x40, 0x80, 0xe4, 0x80,    /* and spl,0x80 */
    [AND_BYTE_R8B] = 0x41, 0x80, 0xe0, 1,       /* and r8b,1 */
    [AND_BYTE_MEMORY] = 0x80, 0x23, 0x82,       /* and byte [rbx],0x82 */
    [SBB_WORD_MEMORY] = 0x66, 0x83, 0x1b, 1,    /* sbb word [rbx],1 */
    [ARITHMETIC_RIP_ADD] = 0x83, 0x05, 0, 0, 0, 0, 1, /* add dword [rip+disp32],1 */
    [ARITHMETIC_RIP_SUB] = 0x83, 0x2d, 0, 0, 0, 0, 1, /* sub dword [rip+disp32],1 */
    [CR4_LINUX_READ] = 0x0f, 0x20, 0xe1,      /* mov rcx,cr4 */
    [CR4_LINUX_BTS] = 0x0f, 0xba, 0xe9, 4,    /* bts ecx,4 */
    [CR4_LINUX_WRITE] = 0x0f, 0x22, 0xe1,     /* mov cr4,rcx */
    [CR4_LINUX_READBACK] = 0x0f, 0x20, 0xe0,  /* mov rax,cr4 */
    [CR0_FWAIT] = 0x9b,
    [INC_MEMORY_QWORD] = 0x48, 0xff, 0x03,    /* inc qword [rbx] */
    [DEC_MEMORY_QWORD] = 0x48, 0xff, 0x0b,    /* dec qword [rbx] */
    [LOCK_CMPXCHG] = 0xf0, 0x48, 0x0f, 0xb1, 0x13, /* lock cmpxchg [rbx],rdx */
    [LOCK_CMPXCHG_ACCUMULATOR] = 0xf0, 0x48, 0x0f, 0xb1, 0x00, /* lock cmpxchg [rax],rax */
    [LOCK_CMPXCHG_SOURCE_POINTER] = 0xf0, 0x4d, 0x0f, 0xb1, 0x1b, /* lock cmpxchg [r11],r11 */
    [LOCK_INC_DWORD] = 0xf0, 0xff, 0x43, 0x58, /* lock inc dword [rbx+0x58] */
    [LOCK_DEC_DWORD] = 0xf0, 0xff, 0x4b, 0x58, /* lock dec dword [rbx+0x58] */
    [LOCK_INC_QWORD] = 0xf0, 0x48, 0xff, 0x03, /* lock inc qword [rbx] */
    [LOCK_DEC_QWORD] = 0xf0, 0x48, 0xff, 0x0b, /* lock dec qword [rbx] */
    [AND_DWORD_RIP] = 0x83, 0x25, 0x33, 0x50, 0xc4, 0xff, 0xfe, /* and dword [rip-0x3bafcd],-2 */
    [ADD_WORD_MEMORY] = 0x66, 0x01, 0x58, 0x10, /* add word [rax+0x10],bx */
    [ADC_SEED_CMP] = 0x83, 0xf8, 0x01, /* cmp eax,1 */
    [ADC_ESI] = 0x83, 0xd6, 0x00,      /* adc esi,0 */
    [ADC_EXTENDED] = 0x41, 0x83, 0xd0, 0x80, /* adc r8d,-128 */
    [LOCK_CMPXCHG_DWORD] = 0xf0, 0x0f, 0xb1, 0x17, /* lock cmpxchg [rdi],edx */
    [LOCK_CMPXCHG_DWORD_EXTENDED] = 0xf0, 0x45, 0x0f, 0xb1, 0x17, /* lock cmpxchg [r15],r10d */
    [LOCK_CMPXCHG_DWORD_ALIAS] = 0xf0, 0x0f, 0xb1, 0x00, /* lock cmpxchg [rax],eax */
    [BOOT_ENTRY_OFFSET] = 0xfc, 0xfa, 0xf4,    /* cld; cli; hlt */
    [INC_MEMORY_RIP] = 0xff, 0x05, 0x79, 0x3b, 0x0f, 0x00, /* inc dword [rip+0xf3b79] */
    [DEC_MEMORY_RIP] = 0xff, 0x0d, 0x4b, 0x3b, 0x0f, 0x00  /* dec dword [rip+0xf3b4b] */
};

static const uint8_t target_code[] = {0xb8, 0x11, 0x22, 0x33, 0x44, 0xf4};

static const SkrX64MmuConfig prepared = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t control[sizeof control_code];
    uint8_t target[sizeof target_code];
    uint8_t gdt[PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
    uint8_t data[PAGE_SIZE];
    uint8_t user_data[PAGE_SIZE];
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
    memcpy(fixture->control, control_code, sizeof control_code);
    memcpy(fixture->target, target_code, sizeof target_code);
    memset(fixture->data, 0xa5, sizeof fixture->data);
    memset(fixture->user_data, 0x5a, sizeof fixture->user_data);
    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->control, sizeof fixture->control,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, NX_PA, fixture->target, sizeof fixture->target,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {GDT_PA, IDT_PA, DATA_PA, USER_DATA_PA};
    uint8_t *buffers[] = {fixture->gdt, fixture->idt, fixture->data, fixture->user_data};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(NX_VA), NX_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT);
    write64(machine, leaf_address(DATA_VA), DATA_PA | PTE_PRESENT);
    write64(machine, leaf_address(USER_DATA_VA), USER_DATA_PA | PTE_PRESENT | PTE_USER);

    write64(machine, GDT_PA + KERNEL_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + KERNEL_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + USER_CS_INDEX, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + USER_SS_INDEX, STACK_DESCRIPTOR | DESC_DPL3);
    write64(machine, DATA_PA + DATA_OFFSET, INITIAL_DATA);
    write64(machine, USER_DATA_PA + DATA_OFFSET, INITIAL_DATA);
}

static SkrX64RunStatus run(Fixture *fixture, const SkrX64MmuConfig *paging,
                           SkrX64SystemState *state, size_t budget, SkrX64RunMode mode,
                           SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {
            .idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = KERNEL_CS, .ss = KERNEL_SS,
            .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1
        },
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, paging, &config, CODE_VA,
                              PAGE_SIZE + sizeof target_code, state, budget, mode, result);
}

static SkrX64SystemState initial_state(unsigned cpl, uint64_t rip) {
    const uint64_t data = cpl ? USER_DATA_VA : DATA_VA;
    return (SkrX64SystemState){
        .registers = {[0] = CR0_BASE, [2] = STORED_DATA, [3] = data + DATA_OFFSET,
                      [4] = data + 0xff0, [6] = DENIED_DATA, [10] = CR0_BASE | SKR_X64_CR0_WP},
        .rip = rip,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS : KERNEL_CS, .ss = cpl ? USER_SS : KERNEL_SS, .segments_loaded = 1,
        .cr2 = INITIAL_CR2,
        .syscall = {.sce = 1}
    };
}

static unsigned verify_page_fault(Fixture *fixture, SkrX64SystemState *state, uint64_t address,
                                  uint32_t error, SkrX64RunMode mode) {
    SkrX64SystemState before = *state;
    SkrX64RunResult result;
    /* A deliberately empty gate stops delivery while retaining the original #PF. */
    assert(run(fixture, &prepared, state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.exception_entries && result.interrupt_vector == PF_VECTOR);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == address);
    assert(result.mmu.page_fault_error == error && result.memory_address == address);
    assert(state->rip == before.rip && state->cr2 == address && !state->page_fault_active);
    assert(state->cs == before.cs && state->ss == before.ss && state->rflags == before.rflags);
    assert(!memcmp(before.registers, state->registers, sizeof before.registers));
    return result.memory_width;
}

static void verify_write_protect(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    SkrX64SystemState state = initial_state(0, CODE_VA);
    SkrX64RunResult result;

    assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CR0_READBACK_OFFSET);
    assert(state.registers[8] == (CR0_BASE | SKR_X64_CR0_WP));
    assert(state.mmu_controls_loaded && !state.write_protect && state.nx_enabled);

    /* Each call still receives the original WP=1 configuration. */
    assert(run(&fixture, &prepared, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state.rip == CODE_VA + CR0_READ_WP_OFFSET);
    assert(state.registers[9] == CR0_BASE && state.write_protect && state.nx_enabled);
    assert(read64(machine, DATA_PA + DATA_OFFSET) == STORED_DATA);
    assert(read64(machine, leaf_address(DATA_VA)) == (DATA_PA | PTE_PRESENT | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + WRITE_DENIED_OFFSET);
    assert(state.registers[11] == (CR0_BASE | SKR_X64_CR0_WP));
    const uint64_t leaf = DATA_PA | PTE_PRESENT;
    write64(machine, leaf_address(DATA_VA), leaf);
    uint8_t before[PAGE_SIZE];
    memcpy(before, fixture.data, sizeof before);
    verify_page_fault(&fixture, &state, DATA_VA + DATA_OFFSET,
                      SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode);
    assert(state.write_protect && state.nx_enabled);
    assert(!memcmp(before, fixture.data, sizeof before));
    assert(read64(machine, leaf_address(DATA_VA)) == leaf);
}

static void verify_cr0_mp_am_startup(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64RunResult result;
    const uint64_t linux_startup = UINT64_C(0x80050033);
    SkrX64SystemState state = initial_state(0, CODE_VA);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR0_WRITE_OFFSET);
    assert(state.registers[8] == (CR0_BASE | SKR_X64_CR0_WP) && !state.cr0_extra_flags);

    state.registers[0] = linux_startup;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR0_READBACK_OFFSET);
    assert(state.mmu_controls_loaded && state.write_protect && state.nx_enabled);
    assert(state.cr0_extra_flags == SKR_X64_CR0_EXTRA_FLAGS);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[9] == linux_startup);
    assert(state.cr0_extra_flags == SKR_X64_CR0_EXTRA_FLAGS);

    state.rip = CODE_VA + CR0_WRITE_OFFSET;
    state.registers[0] = CR0_BASE | (UINT64_C(1) << 3); /* CR0.TS */
    const SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(!result.instructions && result.mmu_status == SKR_X64_MMU_INVALID_CONFIG);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
    assert(state.defined_flags == before.defined_flags && state.write_protect == before.write_protect);
    assert(state.cr0_extra_flags == before.cr0_extra_flags && state.nx_enabled == before.nx_enabled);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));

    state.rip = CODE_VA + CR0_FWAIT;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && state.rip == CODE_VA + CR0_FWAIT && result.stop_opcode == 0x9b);
    assert(state.cr0_extra_flags == SKR_X64_CR0_EXTRA_FLAGS && state.write_protect);
}

static void verify_cr0_extra_flags_seed(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64RunResult result;
    SkrX64MmuConfig seeded = prepared;
    seeded.write_protect = 0;
    seeded.cr0_extra_flags = SKR_X64_CR0_AM;
    SkrX64SystemState state = initial_state(0, CODE_VA);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[8] == (CR0_BASE | SKR_X64_CR0_AM));
    assert(state.mmu_controls_loaded && !state.write_protect && state.cr0_extra_flags == SKR_X64_CR0_AM);

    state = initial_state(3, CODE_VA + WRITE_ALLOWED_OFFSET);
    state.registers[3] = USER_DATA_VA + DATA_OFFSET + 1;
    uint64_t user_entry = USER_DATA_PA | PTE_PRESENT | PTE_USER | PTE_WRITE;
    write64(&fixture.machine, leaf_address(USER_DATA_VA), user_entry);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.cr0_extra_flags == SKR_X64_CR0_AM);
    assert(result.memory_address == USER_DATA_VA + DATA_OFFSET + 1 && result.memory_width == 8);
    assert(read64(&fixture.machine, USER_DATA_PA + DATA_OFFSET + 1) == STORED_DATA);
    assert(read64(&fixture.machine, leaf_address(USER_DATA_VA)) ==
           (user_entry | PTE_ACCESSED | PTE_DIRTY));
    state.rip = CODE_VA + WRITE_ALLOWED_OFFSET;
    state.rflags |= UINT64_C(1) << 18; /* RFLAGS.AC is outside the profile. */
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
    assert(!result.instructions && state.rip == CODE_VA + WRITE_ALLOWED_OFFSET);

    seeded.cr0_extra_flags = SKR_X64_CR0_WP;
    state = initial_state(0, CODE_VA);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
    assert(!result.instructions && result.mmu_status == SKR_X64_MMU_INVALID_CONFIG);
    assert(!state.mmu_controls_loaded && state.rip == CODE_VA);

    state.mmu_controls_loaded = 1;
    state.cr0_extra_flags = SKR_X64_CR0_WP;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
    assert(!result.instructions && result.mmu_status == SKR_X64_MMU_INVALID_CONFIG);
    assert(state.rip == CODE_VA && state.cr0_extra_flags == SKR_X64_CR0_WP);
}

static void verify_user_cannot_bypass_write_protect(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = initial_state(3, CODE_VA + WRITE_ALLOWED_OFFSET);
    state.mmu_controls_loaded = 1;
    state.nx_enabled = 1;
    uint8_t before[PAGE_SIZE];
    memcpy(before, fixture.user_data, sizeof before);
    verify_page_fault(&fixture, &state, USER_DATA_VA + DATA_OFFSET,
                      SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_USER, mode);
    assert(!state.write_protect && state.nx_enabled);
    assert(!memcmp(before, fixture.user_data, sizeof before));
    assert(read64(&fixture.machine, leaf_address(USER_DATA_VA)) ==
           (USER_DATA_PA | PTE_PRESENT | PTE_USER));

    const uint64_t entries[] = {CODE_VA, CODE_VA + CR0_WRITE_OFFSET};
    for (size_t index = 0; index < sizeof entries / sizeof entries[0]; ++index) {
        state.rip = entries[index];
        const SkrX64SystemState old = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_PRIVILEGE_FAULT);
        assert(!result.instructions && state.rip == old.rip && state.rflags == old.rflags);
        assert(!state.write_protect && !memcmp(old.registers, state.registers, sizeof state.registers));
    }
}

static void assert_byte_logic_flags(const SkrX64SystemState *state, uint64_t arithmetic) {
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    assert((state->rflags & ~UINT64_C(0x10)) == (preserved | arithmetic));
    assert(state->defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY)));
}

static void verify_cs_padded_register_xor(SkrX64RunMode mode) {
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    const uint64_t prior = UINT64_C(0xffeeddcc45678193);
    const struct {
        unsigned prefixes, rex, opcode, modrm, dest;
        uint64_t value, flags;
    } cases[] = {
        {3, 0, 0x31, 0xc0, 0, 0, 0x44},             /* Linux XOR EAX,EAX. */
        {13, 0, 0x31, 0xc0, 0, 0, 0x44},            /* 15 bytes. */
        {12, 0x4d, 0x33, 0xe4, 12, 0, 0x44},        /* 15 bytes with REX.W/R/B. */
        {1, 0, 0x30, 0xe0, 0, UINT64_C(0xffeeddcc45678112), 0x04}, /* XOR AL,AH. */
        {2, 0, 0x32, 0xe0, 0, UINT64_C(0xffeeddcc45671293), 0x04} /* XOR AH,AL. */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64RunResult result;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        size_t length = cases[sample].prefixes;
        memset(fixture.control, 0x2e, length);
        if (cases[sample].rex) fixture.control[length++] = (uint8_t)cases[sample].rex;
        fixture.control[length++] = (uint8_t)cases[sample].opcode;
        fixture.control[length++] = (uint8_t)cases[sample].modrm;
        SkrX64SystemState state = initial_state(0, CODE_VA);
        state.rflags = ALU_INITIAL_RFLAGS;
        state.registers[cases[sample].dest] = prior;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].dest] = cases[sample].value;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length && !result.memory_width);
        assert(state.rflags == (preserved | cases[sample].flags) && state.defined_flags == defined);
        assert(!memcmp(state.registers, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    static const struct { uint8_t bytes[4]; size_t length; } rejected[] = {
        {{0x2e, 0x31, 0x03}, 3},       /* XOR with memory. */
        {{0x2e, 0x2e, 0x90}, 3},       /* Another opcode. */
        {{0x2e, 0x66, 0x31, 0xc0}, 4}, /* Other legacy prefixes. */
        {{0x2e, 0x64, 0x31, 0xc0}, 4},
        {{0x2e, 0xf0, 0x31, 0xc0}, 4},
        {{0xf0, 0x2e, 0x31, 0xc0}, 4},
        {{0x48, 0x2e, 0x31, 0xc0}, 4}  /* REX before CS. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0] + 2; ++sample) {
        if (sample < sizeof rejected / sizeof rejected[0]) {
            memcpy(fixture.control, rejected[sample].bytes, rejected[sample].length);
        } else {
            memset(fixture.control, 0x2e, 14);
            if (sample == sizeof rejected / sizeof rejected[0] + 1) fixture.control[13] = 0x48;
            fixture.control[14] = 0x31;
            fixture.control[15] = 0xc0;
        }
        SkrX64SystemState state = initial_state(0, CODE_VA);
        const SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == fixture.control[0] && state.rip == CODE_VA);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(!(read64(&fixture.machine, leaf_address(DATA_VA)) & (PTE_ACCESSED | PTE_DIRTY)));
    }

    const uint64_t head_pa = CODE_PA + PAGE_SIZE;
    const uint64_t tail_pa = NX_PA + PAGE_SIZE;
    uint8_t head[PAGE_SIZE] = {[PAGE_SIZE - 2] = 0x2e, [PAGE_SIZE - 1] = 0x2e};
    uint8_t tail[] = {0x2e, 0x31, 0xc0, 0xf4};
    assert(skr_machine_map_ram(&fixture.machine, head_pa, head, sizeof head,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture.machine, tail_pa, tail, sizeof tail,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t head_leaf = head_pa | PTE_PRESENT;
    const uint64_t tail_leaf = tail_pa | PTE_PRESENT;
    write64(&fixture.machine, leaf_address(CODE_VA), head_leaf);
    write64(&fixture.machine, leaf_address(NX_VA), tail_leaf | PTE_NX);
    const uint64_t entry = NX_VA - 2;
    SkrX64SystemState state = initial_state(0, entry);
    state.registers[0] = prior;
    assert(verify_page_fault(&fixture, &state, NX_VA,
                             SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION, mode) == 1);
    assert(read64(&fixture.machine, leaf_address(CODE_VA)) == head_leaf);
    assert(read64(&fixture.machine, leaf_address(NX_VA)) == (tail_leaf | PTE_NX));

    write64(&fixture.machine, leaf_address(NX_VA), tail_leaf);
    const SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == entry + 5 && !state.halted && !result.memory_width);
    assert(!state.registers[0]);
    assert(!memcmp(state.registers + 1, before.registers + 1, 15 * sizeof state.registers[0]));
    assert(state.rflags == (preserved | UINT64_C(0x44)) && state.defined_flags == defined);
    assert(read64(&fixture.machine, leaf_address(CODE_VA)) == (head_leaf | PTE_ACCESSED));
    assert(read64(&fixture.machine, leaf_address(NX_VA)) == (tail_leaf | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 1 && state.rip == entry + 6 && state.halted);
}

static void verify_byte_and_registers(SkrX64RunMode mode) {
    const struct { unsigned instruction, length, reg; uint64_t value, flags; } cases[] = {
        {AND_BYTE_AL, 3, 0, UINT64_C(0x1122334455667f03), 0x04},
        {AND_BYTE_AH, 3, 0, UINT64_C(0x1122334455660083), 0x44},
        {AND_BYTE_SPL, 4, 4, DATA_VA + 0xf80, 0x80},
        {AND_BYTE_R8B, 4, 8, UINT64_C(0x8192a3b4c5d6e701), 0}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        SkrX64SystemState state = initial_state(sample % 2 ? 3 : 0, rip);
        state.registers[0] = UINT64_C(0x1122334455667f83);
        state.registers[4] = (state.registers[4] & ~UINT64_C(0xff)) | 0x95;
        state.registers[8] = UINT64_C(0x8192a3b4c5d6e783);
        state.rflags = ALU_INITIAL_RFLAGS;
        uint64_t registers[16];
        memcpy(registers, state.registers, sizeof registers);
        registers[cases[sample].reg] = cases[sample].value;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(!memcmp(state.registers, registers, sizeof registers));
        assert_byte_logic_flags(&state, cases[sample].flags);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static void verify_system_qword_rol_cl(SkrX64RunMode mode) {
    const unsigned destinations[] = {0, 1, 12};
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t unchanged = UINT64_C(0x6d6);
    Fixture fixture;
    init_fixture(&fixture);
    for (size_t k = 0; k < sizeof destinations / sizeof destinations[0]; ++k) {
        const unsigned dest = destinations[k];
        const uint8_t code[] = {(uint8_t)(0x48 | (dest >> 3)), 0xd3,
                                (uint8_t)(0xc0 | (dest & 7u))};
        memcpy(fixture.control + AND_BYTE_MEMORY, code, sizeof code);
        for (unsigned cl = 0; cl < 256; ++cl) {
            const unsigned n = cl & 63u;
            for (unsigned f = 0; f < 4; ++f) {
                SkrX64SystemState initial = initial_state(0, rip);
                initial.rflags = (ALU_INITIAL_RFLAGS & ~UINT64_C(0x841)) |
                                 (f & 1u) | ((f & 2u) ? UINT64_C(0x800) : 0) |
                                 ((cl & 1u) ? UINT64_C(0x40) : 0);
                initial.registers[dest] = (f & 1u) ? UINT64_C(0x9381726384762345) :
                                                    UINT64_C(0x47182ab03768ef02);
                initial.registers[1] = (initial.registers[dest] & ~UINT64_C(255)) | cl;
                const uint64_t old = initial.registers[dest];
                const uint64_t expected = n ? (old << n) | (old >> (64u - n)) : old;
                SkrX64SystemState state = initial;
                SkrX64RunResult result;
                assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == rip + sizeof code &&
                       !result.memory_width);
                for (unsigned reg = 0; reg < 16; ++reg)
                    assert(state.registers[reg] == (reg == dest ? expected : initial.registers[reg]));
                assert((state.rflags & unchanged) == (initial.rflags & unchanged));
                assert((state.rflags & 1u) == ((n ? expected : initial.rflags) & 1u));
                if (!n) assert((state.rflags & UINT64_C(0x800)) ==
                               (initial.rflags & UINT64_C(0x800)));
                if (n == 1) assert(((state.rflags >> 11) & 1u) == ((expected >> 63) ^ (expected & 1u)));
                assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS &
                       ~(n > 1 ? UINT64_C(1) << USIR_FLAG_OVERFLOW : 0)));
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
}

static void verify_system_qword_bts_register(SkrX64RunMode mode) {
    const uint64_t indices[] = {0, 1, 31, 32, 62, 63, 64, 127, 128, UINT64_MAX};
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t data = UINT64_C(0xa5c3e2f010203040);
    const uint64_t undefined =
        (UINT64_C(1) << USIR_FLAG_PARITY) | (UINT64_C(1) << USIR_FLAG_AUXILIARY) |
        (UINT64_C(1) << USIR_FLAG_SIGN) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned dst = 0; dst < 16; ++dst) {
        const unsigned idx = (dst + 9u) & 15u;
        for (size_t i = 0; i < sizeof indices / sizeof indices[0]; ++i) {
            const uint64_t bit = UINT64_C(1) << (indices[i] & 63u);
            const uint8_t code[] = {
                (uint8_t)(0x48 | (dst >> 3) | ((idx >> 3) << 2)),
                0x0f, 0xab, (uint8_t)(0xc0 | ((idx & 7u) << 3) | (dst & 7u))
            };
            memcpy(fixture.control + AND_BYTE_MEMORY, code, sizeof code);
            for (unsigned set = 0; set < 2; ++set) {
                SkrX64SystemState initial = initial_state(0, rip);
                initial.rflags = ALU_INITIAL_RFLAGS | UINT64_C(0x40) | (set ? 0 : 1u);
                initial.registers[idx] = indices[i];
                initial.registers[dst] = set ? data | bit : data & ~bit;
                SkrX64SystemState state = initial;
                SkrX64RunResult result;
                assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == rip + sizeof code &&
                       !result.memory_width);
                for (unsigned reg = 0; reg < 16; ++reg)
                    assert(state.registers[reg] == (reg == dst ? data | bit : initial.registers[reg]));
                assert((state.rflags & UINT64_C(0x643)) ==
                       ((initial.rflags & UINT64_C(0x642)) | set));
                assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~undefined));
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
    const uint8_t same[] = {0x4d, 0x0f, 0xab, 0xc9}; /* BTS R9,R9 */
    memcpy(fixture.control + AND_BYTE_MEMORY, same, sizeof same);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[9] = 65;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[9] == 67 && !(state.rflags & 1u));
}

static void verify_system_qword_btr_immediate(SkrX64RunMode mode) {
    const uint8_t indices[] = {0, 1, 31, 32, 62, 63, 64, 127, 128, 255};
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t data = UINT64_C(0xa5c3e2f010203040);
    const uint64_t undefined =
        (UINT64_C(1) << USIR_FLAG_PARITY) | (UINT64_C(1) << USIR_FLAG_AUXILIARY) |
        (UINT64_C(1) << USIR_FLAG_SIGN) | (UINT64_C(1) << USIR_FLAG_OVERFLOW);
    const uint64_t carry = UINT64_C(1);
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned reg = 0; reg < 16; ++reg) {
        for (size_t i = 0; i < sizeof indices / sizeof indices[0]; ++i) {
            const uint64_t bit = UINT64_C(1) << (indices[i] & 63u);
            const uint8_t code[] = {(uint8_t)(0x48 | (reg >> 3)), 0x0f, 0xba,
                                    (uint8_t)(0xf0 | (reg & 7u)), indices[i]};
            memcpy(fixture.control + AND_BYTE_MEMORY, code, sizeof code);
            for (unsigned set = 0; set < 2; ++set) {
                SkrX64SystemState initial = initial_state(0, rip);
                initial.rflags = ALU_INITIAL_RFLAGS | UINT64_C(0x40) | (set ? 0 : carry);
                initial.registers[reg] = set ? data | bit : data & ~bit;
                SkrX64SystemState state = initial;
                SkrX64RunResult result;
                assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
                       SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == rip + sizeof code &&
                       !result.memory_width);
                for (unsigned r = 0; r < 16; ++r)
                    assert(state.registers[r] == (r == reg ? data & ~bit : initial.registers[r]));
                /* ZF and non-arithmetic state survive; CF reports the old bit. */
                assert((state.rflags & UINT64_C(0x643)) ==
                       ((initial.rflags & UINT64_C(0x642)) | (set ? carry : 0)));
                assert(state.defined_flags == (SKR_X64_SYSTEM_DEFINED_FLAGS & ~undefined));
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
}

static void verify_system_legacy_byte_add(SkrX64RunMode mode) {
    static const uint8_t patterns[][8] = {
        {0x7f,0x01,0x80,0xff,0x0f,0x10,0x00,0x80},
        {0xff,0x01,0x7f,0x80,0x01,0xff,0x10,0x0f},
        {0x80,0x80,0x00,0x7f,0xff,0x01,0x80,0xff},
        {0x00,0x00,0xff,0x01,0x80,0x7f,0x01,0x7f},
    };
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned sample = 0; sample < sizeof patterns / sizeof patterns[0]; ++sample) {
        SkrX64SystemState initial = initial_state(0, rip);
        initial.rflags = ALU_INITIAL_RFLAGS;
        for (unsigned r = 0; r < 4; ++r)
            initial.registers[r] = UINT64_C(0x1122334455660000) | patterns[sample][r] |
                                   ((uint64_t)patterns[sample][r + 4] << 8);
        for (unsigned src = 0; src < 8; ++src) {
            for (unsigned dst = 0; dst < 8; ++dst) {
                const uint8_t code[] = {0x00, (uint8_t)(0xc0 | (src << 3) | dst)};
                memcpy(fixture.control + AND_BYTE_MEMORY, code, sizeof code);
                const unsigned left = patterns[sample][dst];
                const unsigned right = patterns[sample][src];
                const unsigned sum = left + right, value = sum & 0xff;
                const unsigned shift = dst < 4 ? 0 : 8;
                unsigned odd = 0;
                for (unsigned n = 0; n < 8; ++n) odd ^= (value >> n) & 1;
                const uint64_t flags = (sum > 0xff ? 1u : 0u) | (!odd ? 4u : 0u) |
                    ((left ^ right ^ value) & 0x10) | (!value ? 0x40u : 0u) |
                    (value & 0x80) | ((~(left ^ right) & (left ^ value) & 0x80) ? 0x800u : 0u);
                SkrX64SystemState state = initial;
                SkrX64RunResult result;
                assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(result.instructions == 1 && state.rip == rip + sizeof code && !result.memory_width);
                for (unsigned r = 0; r < 16; ++r)
                    assert(state.registers[r] == (r == (dst & 3)
                        ? (initial.registers[r] & ~(UINT64_C(0xff) << shift)) | ((uint64_t)value << shift)
                        : initial.registers[r]));
                assert(state.rflags == (preserved | flags) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
                if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
            }
        }
    }
}

static void verify_word_register_and_imm8(SkrX64RunMode mode) {
    static const struct {
        uint8_t code[5];
        unsigned length, reg;
        uint64_t initial, expected, flags;
    } cases[] = {
        {{0x66, 0x83, 0xe0, 0x40}, 4, 0, UINT64_C(0x112233445566ffff),
         UINT64_C(0x1122334455660040), 0},
        {{0x66, 0x83, 0xe0, 0x40}, 4, 0, UINT64_C(0x1122334455668001),
         UINT64_C(0x1122334455660000), 0x44},
        {{0x66, 0x41, 0x83, 0xe0, 0x80}, 5, 8, UINT64_C(0xfedcba9876548081),
         UINT64_C(0xfedcba9876548080), 0x80},
    };
    const unsigned offset = AND_BYTE_MEMORY;
    const uint64_t rip = CODE_VA + offset;
    for (size_t n = 0; n < sizeof cases / sizeof cases[0]; ++n) {
        Fixture fixture;
        init_fixture(&fixture);
        memcpy(fixture.control + offset, cases[n].code, cases[n].length);
        SkrX64SystemState state = initial_state(n % 2 ? 3 : 0, rip);
        state.rflags = ALU_INITIAL_RFLAGS;
        state.registers[cases[n].reg] = cases[n].initial;
        uint64_t registers[16];
        memcpy(registers, state.registers, sizeof registers);
        registers[cases[n].reg] = cases[n].expected;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[n].length);
        assert(!memcmp(state.registers, registers, sizeof registers));
        assert_byte_logic_flags(&state, cases[n].flags);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static void verify_system_word_move_immediate(SkrX64RunMode mode) {
    static const uint16_t values[] = {0, 0x2400, 0x8000, 0xffff};
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState initial = initial_state(0, rip);
    for (unsigned reg = 0; reg < 16; ++reg)
        initial.registers[reg] = UINT64_C(0x112233445566a5a5) + ((uint64_t)reg << 32);
    initial.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned reg = 0; reg < 16; ++reg) {
        for (unsigned i = 0; i < sizeof values / sizeof values[0]; ++i) {
            uint8_t code[5] = {0x66};
            unsigned length = 1;
            if (reg >= 8) code[length++] = 0x41;
            code[length++] = (uint8_t)(0xb8 + (reg & 7u));
            code[length++] = (uint8_t)values[i];
            code[length++] = (uint8_t)(values[i] >> 8);
            memcpy(fixture.control + AND_BYTE_MEMORY, code, length);
            SkrX64SystemState state = initial;
            SkrX64RunResult result;
            assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + length && !result.memory_width);
            for (unsigned which = 0; which < 16; ++which)
                assert(state.registers[which] == (which == reg
                    ? (initial.registers[which] & ~UINT64_C(0xffff)) | values[i]
                    : initial.registers[which]));
            assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }
}

static void verify_byte_and_ram(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t address = DATA_VA + PAGE_SIZE - 1;
    const uint64_t read_only = DATA_PA | PTE_PRESENT;
    write64(machine, leaf_address(USER_DATA_VA), 0);
    fixture.data[PAGE_SIZE - 1] = 0xb3;
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[3] = address;
    state.rflags = ALU_INITIAL_RFLAGS;

    unsigned fault_width = verify_page_fault(&fixture, &state, address,
                                             SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode);
    assert(fault_width == 1);
    assert(state.rflags == ALU_INITIAL_RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, leaf_address(DATA_VA)) == read_only && !memcmp(fixture.data, expected, sizeof expected));

    uint64_t registers[16];
    memcpy(registers, state.registers, sizeof registers);
    const uint64_t writable = read_only | PTE_WRITE;
    write64(machine, leaf_address(DATA_VA), writable);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3 && result.memory_width == 1);
    assert(!memcmp(state.registers, registers, sizeof registers));
    assert_byte_logic_flags(&state, 0x84);
    expected[PAGE_SIZE - 1] = 0x82;
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(DATA_VA)) == (writable | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == 0 && fixture.user_data[0] == 0x5a);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_byte_shr_one_ram(SkrX64RunMode mode) {
    static const uint8_t code[] = {0xd0, 0x6e, 0x19};
    const uint64_t address = DATA_VA + PAGE_SIZE - 1;
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t read_only = DATA_PA | PTE_PRESENT;
    const uint64_t writable = read_only | PTE_WRITE;
    const struct { uint8_t before, after; uint64_t flags; } cases[] = {
        {0x81, 0x40, 0x801}, {0x01, 0x00, 0x45}, {0xb0, 0x58, 0x800}
    };
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + AND_BYTE_MEMORY, code, sizeof code);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    write64(machine, leaf_address(DATA_VA), read_only);
    fixture.data[PAGE_SIZE - 1] = cases[0].before;
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);
    SkrX64SystemState before = initial_state(0, rip);
    before.registers[6] = address - 0x19;
    before.rflags = ALU_INITIAL_RFLAGS;
    SkrX64SystemState state = before;
    assert(verify_page_fault(&fixture, &state, address,
                             SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode) == 1);
    assert(state.defined_flags == before.defined_flags);
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(DATA_VA)) == read_only);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        fixture.data[PAGE_SIZE - 1] = cases[i].before;
        write64(machine, leaf_address(DATA_VA), writable);
        state = before;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof code);
        assert(result.memory_width == 1 && result.memory_address == address);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert_byte_logic_flags(&state, cases[i].flags);
        expected[PAGE_SIZE - 1] = cases[i].after;
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(DATA_VA)) == (writable | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == 0 && fixture.user_data[0] == 0x5a);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static int observe_and_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    unsigned *calls = context;
    (void)offset;
    ++*calls;
    memset(bytes, 0xb3, size);
    return 1;
}

static int observe_and_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    unsigned *calls = context;
    (void)offset;
    (void)bytes;
    (void)size;
    ++*calls;
    return 1;
}

static void verify_byte_and_mmio(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    const uint64_t physical = UINT64_C(0x860000000);
    const uint64_t leaf = physical | PTE_PRESENT | PTE_WRITE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, physical, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), leaf);
    SkrX64SystemState state = initial_state(0, CODE_VA + AND_BYTE_MEMORY);
    state.rflags = ALU_INITIAL_RFLAGS;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;

    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == DATA_VA + DATA_OFFSET && result.memory_width == 1);
    assert(!result.instructions && !result.mmio_accesses && !calls && state.rip == before.rip);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags && state.cr2 == before.cr2);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == leaf && read64(machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
}

static void verify_register_xor_memory(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t target = DATA_VA + DATA_OFFSET;
    const uint64_t source = UINT64_C(0xaabbccdd6b08e642);
    const uint64_t prior = UINT64_C(0x112233446b08e647);
    const uint64_t leaf = DATA_PA | PTE_PRESENT;
    const struct { uint8_t bytes[4]; unsigned size, width; uint64_t value, flags; } cases[] = {
        {{0x33, 0x42, 0xe0}, 3, 4, UINT64_C(5), 0x04}, /* Linux XOR EAX,[RDX-0x20]. */
        {{0x48, 0x33, 0x42, 0xe0}, 4, 8, UINT64_C(0xbb99ff9900000005), 0x84}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    write64(machine, DATA_PA + DATA_OFFSET, source);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        memcpy(fixture.control + AND_BYTE_MEMORY, cases[sample].bytes, cases[sample].size);
        SkrX64SystemState initial = initial_state(0, rip);
        initial.registers[0] = prior;
        initial.registers[2] = target + 0x20;
        initial.rflags = ALU_INITIAL_RFLAGS;
        SkrX64SystemState state = initial;
        write64(machine, leaf_address(DATA_VA), 0);
        assert(verify_page_fault(&fixture, &state, target, 0, mode) == cases[sample].width);
        assert(read64(machine, DATA_PA + DATA_OFFSET) == source);
        state = initial;
        write64(machine, leaf_address(DATA_VA), leaf);
        uint64_t expected[16];
        memcpy(expected, initial.registers, sizeof expected);
        expected[0] = cases[sample].value;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].size);
        assert(result.memory_address == target && result.memory_width == cases[sample].width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert_byte_logic_flags(&state, cases[sample].flags);
        assert(read64(machine, DATA_PA + DATA_OFFSET) == source);
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_register_byte_and_memory(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t target = DATA_VA + PAGE_SIZE - 1;
    const uint64_t leaf = DATA_PA | PTE_PRESENT; /* Read-only source. */
    const uint64_t prior = UINT64_C(0xa1b2c3d4e5f6ff87);
    uint8_t rip_relative[] = {0x22, 0x15, 0, 0, 0, 0}; /* AND DL,[RIP+disp32], Linux form. */
    uint32_t displacement = (uint32_t)(target - (rip + sizeof rip_relative));
    for (unsigned index = 0; index < 4; ++index)
        rip_relative[2 + index] = (uint8_t)(displacement >> (index * 8));
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    fixture.data[PAGE_SIZE - 1] = 0x82;
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, PAGE_SIZE);
    memcpy(fixture.control + AND_BYTE_MEMORY, rip_relative, sizeof rip_relative);
    write64(machine, leaf_address(DATA_VA), 0);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[2] = prior;
    initial.rflags = ALU_INITIAL_RFLAGS;
    SkrX64SystemState state = initial;
    assert(verify_page_fault(&fixture, &state, target, 0, mode) == 1);
    assert(state.defined_flags == initial.defined_flags && !memcmp(fixture.data, expected, PAGE_SIZE));

    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), device_leaf);
    state = initial;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == target);
    assert(!result.instructions && !calls && !result.mmio_accesses && state.rip == rip);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == device_leaf);

    const uint8_t high_byte[] = {0x22, 0x26}; /* AND AH,[RSI]. */
    const uint8_t extended[] = {0x44, 0x22, 0x06}; /* AND R8B,[RSI]. */
    const struct { const uint8_t *code; size_t length; unsigned reg; uint64_t value; } cases[] = {
        {rip_relative, sizeof rip_relative, 2, (prior & ~UINT64_C(0xff)) | 0x82},
        {high_byte, sizeof high_byte, 0, (prior & ~UINT64_C(0xff00)) | 0x8200},
        {extended, sizeof extended, 8, (prior & ~UINT64_C(0xff)) | 0x82}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        memcpy(fixture.control + AND_BYTE_MEMORY, cases[sample].code, cases[sample].length);
        write64(machine, leaf_address(DATA_VA), leaf);
        state = initial;
        state.registers[6] = target;
        state.registers[cases[sample].reg] = prior;
        uint64_t registers[16];
        memcpy(registers, state.registers, sizeof registers);
        registers[cases[sample].reg] = cases[sample].value;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(result.memory_width == 1 && result.memory_address == target && !result.mmio_accesses);
        assert(!memcmp(state.registers, registers, sizeof registers));
        assert_byte_logic_flags(&state, 0x84);
        assert(!memcmp(fixture.data, expected, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == 0);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_memory_byte_register_or(SkrX64RunMode mode) {
    const uint64_t seed = UINT64_C(0x1122334455660000);
    const uint64_t rip = CODE_VA + OR_BYTE_MEMORY;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_USER;
    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT | PTE_WRITE;
    const struct {
        uint8_t bytes[4];
        unsigned length, source, base, offset, old_byte, new_byte;
        uint64_t source_value, flags;
    } cases[] = {
        {{0x08, 0x01}, 2, 0, 1, DATA_OFFSET, 0, 0, 0, 0x44}, /* Linux OR [RCX],AL */
        {{0x08, 0x23}, 2, 0, 3, DATA_OFFSET, 3, 0x83, seed | 0x8061, 0x80}, /* AH */
        {{0x08, 0x29}, 2, 1, 1, DATA_OFFSET, 3, 0x43, 0, 0}, /* CH and RCX share a GPR. */
        {{0x40, 0x08, 0x23}, 3, 4, 3, DATA_OFFSET, 1, 0x81, DATA_VA + 0xf80, 0x84}, /* SPL */
        {{0x41, 0x08, 0x01}, 3, 0, 9, DATA_OFFSET, 2, 3, seed | 1, 4}, /* REX.B */
        {{0x66, 0x4d, 0x08, 0x02}, 4, 8, 10, PAGE_SIZE - 1, 2, 0xc2, seed | 0xc0, 0x80}
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    SkrX64RunResult result;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        memcpy(fixture.control + OR_BYTE_MEMORY, cases[sample].bytes, cases[sample].length);
        const unsigned offset = cases[sample].offset;
        const uint64_t address = DATA_VA + offset;
        fixture.data[offset] = (uint8_t)cases[sample].old_byte;
        uint8_t expected[PAGE_SIZE];
        memcpy(expected, fixture.data, sizeof expected);
        SkrX64SystemState state = initial_state(0, rip);
        state.rflags = ALU_INITIAL_RFLAGS;
        state.registers[cases[sample].source] = cases[sample].source_value;
        state.registers[cases[sample].base] = address;
        const SkrX64SystemState before = state;
        if (sample == 0) {
            write64(machine, leaf_address(DATA_VA), leaf);
            assert(verify_page_fault(&fixture, &state, address,
                                     SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode) == 1);
            assert(state.defined_flags == before.defined_flags);
            assert(read64(machine, leaf_address(DATA_VA)) == leaf && !memcmp(fixture.data, expected, sizeof expected));

            state = before;
            write64(machine, leaf_address(DATA_VA), device_leaf);
            assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
            assert(result.memory_address == address && result.memory_width == 1);
            assert(!result.instructions && !calls && !result.mmio_accesses && state.rip == rip);
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read64(machine, leaf_address(DATA_VA)) == device_leaf);
            assert(!memcmp(fixture.data, expected, sizeof expected));
        }
        state = before;
        write64(machine, leaf_address(DATA_VA), leaf | PTE_WRITE);
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(result.memory_address == address && result.memory_width == 1);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert_byte_logic_flags(&state, cases[sample].flags);
        expected[offset] = (uint8_t)cases[sample].new_byte;
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == 0 && fixture.user_data[0] == 0x5a);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint8_t application[] = {0x08, 0x01, 0xc3}; /* OR [RCX],AL; RET */
    memcpy(fixture.control + OR_BYTE_MEMORY, application, sizeof application);
    uint64_t registers[16] = {[0] = seed | 2, [1] = DATA_VA + DATA_OFFSET};
    fixture.data[DATA_OFFSET] = 0;
    assert(skr_x64_run_machine_paged(machine, &prepared, 3, CODE_VA,
                                     sizeof fixture.control, rip, registers, 2, mode,
                                     &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 2 && result.guest_pc == rip + sizeof application);
    assert(fixture.data[DATA_OFFSET] == 2 && result.memory_width == 1);
    assert(!memcmp(result.machine.registers, registers, sizeof registers));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks >= 1);

    const uint8_t rejected[][3] = {{0xf0, 0x08, 0xc1}, {0x0a, 0x01}, {0xf0, 0x08, 0x01}};
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + OR_BYTE_MEMORY, rejected[sample], sizeof rejected[sample]);
        SkrX64SystemState state = initial_state(0, rip);
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip && fixture.data[DATA_OFFSET] == 2);
    }
}

static void verify_memory_rex_dword_or(SkrX64RunMode mode) {
    const uint8_t replay[] = {0x41, 0x09, 0x44, 0x24, 0x28}; /* OR [R12+0x28],EAX */
    const uint64_t rip = CODE_VA + OR_BYTE_MEMORY;
    const uint64_t address = DATA_VA + DATA_OFFSET, slot = DATA_PA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t before = UINT64_C(0xfedcba9800000001);
    const uint64_t after = before | UINT64_C(0x80000002);
    const uint64_t canary = UINT64_C(0x1122334455667788);
    Fixture f;
    init_fixture(&f);
    SkrMachine *m = &f.machine;
    for (unsigned k = 0; k <= 8; ++k) {
        const unsigned rex = k == 8 ? 0 : k;
        const uint8_t indexed[] = {(uint8_t)(0x40 | rex), 0x09, 0x54, 0x4c, 0x28};
        memcpy(f.control + OR_BYTE_MEMORY, k == 8 ? replay : indexed, sizeof replay);
        write64(m, leaf_address(DATA_VA), leaf);
        write64(m, slot, before);
        write64(m, slot + 8, canary);
        SkrX64SystemState initial = initial_state(0, rip);
        initial.rflags = ALU_INITIAL_RFLAGS;
        const unsigned base = k == 8 || (rex & 1u) ? 12u : 4u;
        const unsigned index = rex & 2u ? 9u : 1u;
        const unsigned data = k == 8 ? 0u : (rex & 4u ? 10u : 2u);
        initial.registers[base] = address - 0x28;
        if (k != 8) {
            initial.registers[index] = 3;
            initial.registers[base] -= 2 * initial.registers[index];
        }
        initial.registers[data] = UINT64_C(0x9876321180000002);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof replay &&
               result.memory_address == address && result.memory_width == 4);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(read64(m, slot) == after && read64(m, slot + 8) == canary);
        assert_byte_logic_flags(&state, 0x84);
        assert(read64(m, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    /* The exact R12 encoding must preserve both pages before the write preflight succeeds. */
    memcpy(f.control + OR_BYTE_MEMORY, replay, sizeof replay);
    const uint64_t split = USER_DATA_VA - 2;
    const uint64_t low = UINT64_C(0x0001a5a5a5a5a5a5), high = UINT64_C(0x5a5a5a5a5a5a0004);
    const uint64_t low_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t high_leaf = USER_DATA_PA | PTE_PRESENT;
    write64(m, leaf_address(DATA_VA), leaf);
    write64(m, leaf_address(USER_DATA_VA), high_leaf);
    write64(m, low_slot, low);
    write64(m, USER_DATA_PA, high);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[12] = split - 0x28;
    initial.registers[0] = UINT64_C(0x9badbfff80010002);
    initial.rflags = ALU_INITIAL_RFLAGS;
    SkrX64SystemState state = initial;
    assert(verify_page_fault(&f, &state, USER_DATA_VA, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE,
                             mode) == 4);
    assert(state.defined_flags == initial.defined_flags);
    assert(read64(m, low_slot) == low && read64(m, USER_DATA_PA) == high);
    assert(read64(m, leaf_address(DATA_VA)) == leaf);
    assert(read64(m, leaf_address(USER_DATA_VA)) == high_leaf);

    write64(m, leaf_address(USER_DATA_VA), high_leaf | PTE_WRITE);
    state = initial;
    SkrX64RunResult result;
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.memory_address == split &&
           result.memory_width == 4 && state.rip == rip + sizeof replay);
    assert(read64(m, low_slot) == UINT64_C(0x0003a5a5a5a5a5a5));
    assert(read64(m, USER_DATA_PA) == UINT64_C(0x5a5a5a5a5a5a8005));
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert_byte_logic_flags(&state, 0x84);
}

static void verify_memory_flat_dword_or(SkrX64RunMode mode) {
    const uint8_t opcode[] = {0x09, 0x08}; /* OR [RAX],ECX */
    const uint64_t rip = CODE_VA + OR_BYTE_MEMORY;
    const uint64_t split = USER_DATA_VA - 2;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t low = UINT64_C(0x0001a5a5a5a5a5a5);
    const uint64_t high = UINT64_C(0x5a5a5a5a5a5a0004);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT | PTE_WRITE;
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    Fixture f;
    init_fixture(&f);
    SkrMachine *m = &f.machine;
    memcpy(f.control + OR_BYTE_MEMORY, opcode, sizeof opcode);
    write64(m, leaf_address(DATA_VA), first);
    write64(m, first_slot, low);
    write64(m, USER_DATA_PA, high);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[0] = split;
    initial.registers[1] = UINT64_C(0xbadc0ffe80010002);
    initial.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(m, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        assert(verify_page_fault(&f, &state, USER_DATA_VA, error, mode) == 4);
        assert(state.defined_flags == initial.defined_flags);
        assert(read64(m, first_slot) == low && read64(m, USER_DATA_PA) == high);
        assert(read64(m, leaf_address(DATA_VA)) == first);
        assert(read64(m, leaf_address(USER_DATA_VA)) == denied);
    }

    unsigned calls = 0;
    assert(skr_machine_map_mmio(m, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(m, leaf_address(USER_DATA_VA), device_leaf);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == USER_DATA_VA);
    assert(result.memory_width == 4 && !result.instructions && !calls && !result.mmio_accesses);
    assert(state.rip == rip && state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read64(m, first_slot) == low && read64(m, USER_DATA_PA) == high);
    assert(read64(m, leaf_address(DATA_VA)) == first);
    assert(read64(m, leaf_address(USER_DATA_VA)) == device_leaf);

    write64(m, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    state = initial;
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof opcode);
    assert(result.memory_address == split && result.memory_width == 4);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert_byte_logic_flags(&state, 0x84);
    assert(state.defined_flags == defined);
    assert(read64(m, first_slot) == UINT64_C(0x0003a5a5a5a5a5a5));
    assert(read64(m, USER_DATA_PA) == UINT64_C(0x5a5a5a5a5a5a8005));
    assert(read64(m, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(m, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint64_t slot = DATA_PA + DATA_OFFSET;
    const uint64_t untouched = UINT64_C(0xe7e7e7e700000000);
    state = initial;
    state.registers[0] = DATA_VA + DATA_OFFSET;
    state.registers[1] = UINT64_C(0xbadc0ffe00000000);
    write64(m, slot, untouched);
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.memory_width == 4 && read64(m, slot) == untouched);
    assert_byte_logic_flags(&state, 0x44);
}

static void verify_memory_qword_register_logic(SkrX64RunMode mode, int is_and) {
    const uint8_t opcode[] = {0x48, is_and ? 0x21 : 0x09, 0x06}; /* OR/AND [RSI],RAX. */
    const uint64_t rip = CODE_VA + OR_BYTE_MEMORY;
    const unsigned offset = PAGE_SIZE - 4;
    const uint64_t address = DATA_VA + offset;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT | PTE_WRITE;
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + OR_BYTE_MEMORY, opcode, sizeof opcode);
    memset(fixture.data, 0xa5, PAGE_SIZE);
    memset(fixture.user_data, 0x5a, PAGE_SIZE);
    memset(fixture.data + offset, 0, 4);
    memset(fixture.user_data, 0, 4);
    fixture.data[offset] = is_and ? 5 : 4;
    if (is_and) fixture.user_data[3] = 0x43;
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[0] = UINT64_C(0x8000000000000001);
    initial.registers[6] = address;
    initial.rflags = ALU_INITIAL_RFLAGS;
    uint8_t low[PAGE_SIZE], high[PAGE_SIZE];
    memcpy(low, fixture.data, PAGE_SIZE);
    memcpy(high, fixture.user_data, PAGE_SIZE);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), first);
    for (unsigned present = 0; present < 2; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(machine, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA,
                                 SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0), mode) == 8);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }
    write64(machine, leaf_address(USER_DATA_VA), device_leaf);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == USER_DATA_VA);
    assert(!result.instructions && !calls && !result.mmio_accesses && state.rip == rip);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == device_leaf);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    state = initial;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof opcode);
    assert(result.memory_address == address && result.memory_width == 8);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert_byte_logic_flags(&state, is_and ? 0 : 0x84); /* AND=1; OR sets SF and PF. */
    low[offset] = is_and ? 1 : 5;
    high[3] = is_and ? 0 : 0x80;
    assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    /* LOCK memory forms remain outside these qualified register-source operations. */
    const uint8_t rejected[][4] = {{0xf0, 0x09, 0x06, 0}, {0xf0, 0x48, 0x09, 0x06}};
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + OR_BYTE_MEMORY, rejected[sample], sizeof rejected[sample]);
        state = initial;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip && state.rflags == initial.rflags);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    }
}

static void verify_memory_byte_immediate_xor(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x60;
    const uint64_t rip = CODE_VA + offset;
    const uint8_t linux_code[] = {0x41, 0x80, 0x74, 0x24, 0x50, 0x06}; /* XOR byte [R12+0x50],6. */
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const struct {
        unsigned slot;
        uint8_t before, after;
        unsigned flags;
    } cases[] = {
        {DATA_OFFSET, 0x04, 0x02, 0x00},
        {PAGE_SIZE - 1, 0x06, 0x00, 0x44},
        {PAGE_SIZE - 1, 0x87, 0x81, 0x84}
    };
    memcpy(fixture.control + offset, linux_code, sizeof linux_code);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned slot = cases[sample].slot;
        const uint64_t address = DATA_VA + slot;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[12] = address - 0x50;
        state.rflags = ALU_INITIAL_RFLAGS;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        const SkrX64SystemState before = state;
        fixture.data[slot] = cases[sample].before;
        expected[slot] = cases[sample].after;
        write64(machine, leaf_address(DATA_VA), leaf);
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof linux_code);
        assert(result.memory_address == address && result.memory_width == 1);
        assert_byte_logic_flags(&state, cases[sample].flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == 0 && fixture.user_data[0] == 0x5a);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint64_t boundary = USER_DATA_VA - 1;
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[12] = boundary - 0x50;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? leaf & ~PTE_WRITE : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, boundary, error, mode) == 1);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == denied);
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), mmio_leaf);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 1);
    assert(result.memory_address == boundary && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(DATA_VA)) == mmio_leaf);

    const uint8_t rejected[][7] = {
        {0xf0, 0x41, 0x80, 0x74, 0x24, 0x50, 0x06}, /* LOCK. */
        {0x66, 0x41, 0x80, 0x74, 0x24, 0x50, 0x06}, /* Operand-size prefix. */
        {0x64, 0x41, 0x80, 0x74, 0x24, 0x50, 0x06}, /* FS. */
        {0x65, 0x41, 0x80, 0x74, 0x24, 0x50, 0x06}  /* GS. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + offset, rejected[sample], sizeof rejected[sample]);
        state = before;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!calls && !result.mmio_accesses && read64(machine, leaf_address(DATA_VA)) == mmio_leaf);
    }
}

static void verify_memory_byte_immediate_add(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x70;
    const uint64_t rip = CODE_VA + offset;
    const uint8_t linux_code[] = {0x41, 0x80, 0x44, 0x24, 0x05, 0x01}; /* ADD byte [R12+5],1. */
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const unsigned slot = PAGE_SIZE - 1;
    const uint64_t address = DATA_VA + slot;
    const struct { uint8_t before, after; unsigned flags; } cases[] = {
        {0x00, 0x01, 0x000}, {0xff, 0x00, 0x055}, {0x7f, 0x80, 0x890}, {0x0f, 0x10, 0x010}
    };
    memcpy(fixture.control + offset, linux_code, sizeof linux_code);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    SkrX64SystemState original = initial_state(0, rip);
    original.registers[12] = address - 5;
    original.rflags = ALU_INITIAL_RFLAGS;
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        SkrX64SystemState state = original;
        if (sample == 0) state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        fixture.data[slot] = cases[sample].before;
        expected[slot] = cases[sample].after;
        write64(machine, leaf_address(DATA_VA), leaf);
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof linux_code);
        assert(result.memory_address == address && result.memory_width == 1);
        assert(state.rflags == (fixed | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, original.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == 0 && fixture.user_data[0] == 0x5a);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    SkrX64SystemState state = original;
    write64(machine, leaf_address(DATA_VA), leaf & ~PTE_WRITE);
    assert(verify_page_fault(&fixture, &state, address, SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT,
                             mode) == 1);
    assert(state.defined_flags == original.defined_flags);
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(DATA_VA)) == (leaf & ~PTE_WRITE));

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), mmio_leaf);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_address == address && result.memory_width == 1 && result.memory_status == SKR_MACHINE_NOT_RAM);
    assert(!result.instructions && state.rip == rip && state.rflags == original.rflags &&
           state.defined_flags == original.defined_flags);
    assert(!memcmp(state.registers, original.registers, sizeof state.registers));
    assert(!calls && !result.mmio_accesses && read64(machine, leaf_address(DATA_VA)) == mmio_leaf);
    assert(!memcmp(fixture.data, expected, sizeof expected));

    const uint8_t rejected[][7] = {
        {0xf0, 0x41, 0x80, 0x44, 0x24, 0x05, 0x01}, /* LOCK. */
        {0x66, 0x41, 0x80, 0x44, 0x24, 0x05, 0x01}, /* Operand-size prefix. */
        {0x65, 0x41, 0x80, 0x44, 0x24, 0x05, 0x01}, /* GS. */
        {0x80, 0xc0, 0x01}                          /* Register destination. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + offset, rejected[sample], sizeof rejected[sample]);
        state = original;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == rip);
        assert(state.rflags == original.rflags && state.defined_flags == original.defined_flags);
        assert(!memcmp(state.registers, original.registers, sizeof state.registers));
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!calls && !result.mmio_accesses && read64(machine, leaf_address(DATA_VA)) == mmio_leaf);
    }
}

static void verify_locked_memory_byte_or(SkrX64RunMode mode) {
    const uint64_t linux_rip = UINT64_C(0xffffffff837d0351);
    const uint64_t linux_target = UINT64_C(0xffffffff8377c7bf);
    const uint8_t linux_code[] = {0xf0, 0x80, 0x0d, 0x66, 0xc4, 0xfa, 0xff, 0x02};
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    for (unsigned level = 0; level < 3; ++level) {
        const unsigned shift = 39 - 9 * level;
        const uint64_t table = TABLE_PA + level * PAGE_SIZE;
        const uint64_t entry = (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE;
        write64(machine, table + index_offset(linux_rip, shift), entry);
        write64(machine, table + index_offset(linux_target, shift), entry);
    }
    write64(machine, leaf_address(linux_rip), CODE_PA | PTE_PRESENT);
    write64(machine, leaf_address(linux_target), DATA_PA | PTE_PRESENT | PTE_WRITE);
    memcpy(fixture.control + (linux_rip & (PAGE_SIZE - 1)), linux_code, sizeof linux_code);
    const unsigned linux_offset = linux_target & (PAGE_SIZE - 1);
    fixture.data[linux_offset] = 0;
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);
    const SkrX64SystemConfig config = {
        .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS}, .lapic = &fixture.lapic
    };
    SkrX64SystemState state = initial_state(0, linux_rip);
    state.rflags = ALU_INITIAL_RFLAGS;
    const SkrX64SystemState linux_before = state;
    SkrX64RunResult result;
    assert(skr_x64_run_system(machine, &prepared, &config, linux_rip, sizeof linux_code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == linux_rip + sizeof linux_code);
    assert(result.memory_address == linux_target && result.memory_width == 1);
    assert(!memcmp(state.registers, linux_before.registers, sizeof state.registers));
    assert_byte_logic_flags(&state, 0);
    expected[linux_offset] = 2;
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(linux_target)) == (DATA_PA | PTE_PRESENT | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    uint8_t page_end_code[] = {0xf0, 0x41, 0x80, 0x4b, 0xfe, 0};
    const uint64_t rip = CODE_VA + LOCK_OR_BYTE_MEMORY;
    const uint64_t address = DATA_VA + PAGE_SIZE - 1;
    const uint64_t leaf = DATA_PA | PTE_PRESENT;
    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT | PTE_WRITE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    for (unsigned negative = 0; negative <= 1; ++negative) {
        page_end_code[5] = negative ? 0x80 : 0;
        memcpy(fixture.control + LOCK_OR_BYTE_MEMORY, page_end_code, sizeof page_end_code);
        fixture.data[PAGE_SIZE - 1] = negative ? 1 : 0;
        memcpy(expected, fixture.data, sizeof expected);
        state = initial_state(0, rip);
        state.rflags = ALU_INITIAL_RFLAGS;
        state.registers[11] = address + 2;
        const SkrX64SystemState before = state;
        if (!negative) {
            write64(machine, leaf_address(DATA_VA), leaf);
            assert(verify_page_fault(&fixture, &state, address,
                                     SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode) == 1);
            assert(state.defined_flags == before.defined_flags);
            assert(read64(machine, leaf_address(DATA_VA)) == leaf && !memcmp(fixture.data, expected, sizeof expected));

            state = before;
            write64(machine, leaf_address(DATA_VA), device_leaf);
            assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
            assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
            assert(result.memory_address == address && result.memory_width == 1);
            assert(!result.instructions && !calls && !result.mmio_accesses && state.rip == rip);
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read64(machine, leaf_address(DATA_VA)) == device_leaf && !memcmp(fixture.data, expected, sizeof expected));
        }
        state = before;
        write64(machine, leaf_address(DATA_VA), leaf | PTE_WRITE);
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof page_end_code);
        assert(result.memory_address == address && result.memory_width == 1);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert_byte_logic_flags(&state, negative ? 0x84 : 0x44);
        expected[PAGE_SIZE - 1] = negative ? 0x81 : 0;
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == 0 && fixture.user_data[0] == 0x5a);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    state = initial_state(0, rip);
    assert(skr_x64_run_machine_paged(machine, &prepared, 0, CODE_VA, sizeof fixture.control,
                                     rip, state.registers, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && !memcmp(fixture.data, expected, sizeof expected));
    const uint8_t rejected[][4] = {
        {0xf0, 0x80, 0xc8, 1}, /* Register destination. */
        {0xf0, 0x80, 0x33, 1}, /* LOCK XOR byte. */
        {0xf0, 0x83, 0x0b, 1}  /* LOCK OR dword. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + LOCK_OR_BYTE_MEMORY, rejected[sample], sizeof rejected[sample]);
        state = initial_state(0, rip);
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip && !memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_memory_bit_test(SkrX64RunMode mode) {
    const uint64_t linux_rip = UINT64_C(0xffffffff81273793);
    const uint64_t linux_target = UINT64_C(0xffffffff8377c7e0);
    const uint8_t linux_code[] = {0x48, 0x0f, 0xa3, 0x1d, 0x15, 0x90, 0x50, 0x02};
    const uint64_t bit_flags = (UINT64_C(1) << USIR_FLAG_CARRY) |
                               (UINT64_C(1) << USIR_FLAG_ZERO) |
                               (UINT64_C(1) << USIR_FLAG_DIRECTION);
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    uint8_t exact_code[PAGE_SIZE] = {0};
    uint8_t exact_data[PAGE_SIZE];
    memcpy(exact_code + (linux_rip & (PAGE_SIZE - 1)), linux_code, sizeof linux_code);
    memset(exact_data, 0x5a, sizeof exact_data);
    memset(exact_data + (linux_target & (PAGE_SIZE - 1)), 0, 8);
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, exact_data, sizeof expected);
    const uint64_t code_pa = UINT64_C(0x880000000), data_pa = UINT64_C(0x890000000);
    assert(skr_machine_map_ram(machine, code_pa, exact_code, sizeof exact_code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, data_pa, exact_data, sizeof exact_data, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    for (unsigned level = 0; level < 3; ++level) {
        const unsigned shift = 39 - 9 * level;
        const uint64_t table = TABLE_PA + level * PAGE_SIZE;
        const uint64_t entry = (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE;
        write64(machine, table + index_offset(linux_rip, shift), entry);
        write64(machine, table + index_offset(linux_target, shift), entry);
    }
    write64(machine, leaf_address(linux_rip), code_pa | PTE_PRESENT);
    write64(machine, leaf_address(linux_target), data_pa | PTE_PRESENT);
    const SkrX64SystemConfig config = {
        .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS}, .lapic = &fixture.lapic
    };
    SkrX64SystemState state = initial_state(0, linux_rip);
    state.registers[3] = 0x191;
    state.rflags = 0x93;
    const SkrX64SystemState linux_before = state;
    SkrX64RunResult result;
    assert(skr_x64_run_system(machine, &prepared, &config, linux_rip, sizeof linux_code,
                              &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == linux_rip + sizeof linux_code);
    assert(result.memory_address == linux_target && result.memory_width == 8);
    assert(!memcmp(state.registers, linux_before.registers, sizeof state.registers));
    assert(state.rflags == SKR_X64_INTERRUPT_RFLAGS_FIXED && state.defined_flags == bit_flags);
    assert(!memcmp(exact_data, expected, sizeof expected));
    assert(read64(machine, leaf_address(linux_target)) == (data_pa | PTE_PRESENT | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint64_t first = DATA_PA | PTE_PRESENT;
    const uint64_t rip = CODE_VA + BT_MEMORY;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint8_t base_code[] = {0x4d, 0x0f, 0xa3, 0x5d, 0}; /* BT QWORD PTR [R13],R11 */
    memcpy(fixture.control + BT_MEMORY, base_code, sizeof base_code);
    write64(machine, DATA_PA + DATA_OFFSET, UINT64_C(0x8000000000000001));
    memcpy(expected, fixture.data, sizeof expected);
    const struct { uint64_t index, base_delta, carry; } cases[] = {
        {64, UINT64_C(0) - 8, 1}, {65, UINT64_C(0) - 8, 0},
        {UINT64_MAX, 8, 1}, {UINT64_MAX - 63, 8, 1},
        {UINT64_MAX - 64, 16, 1}, {UINT64_MAX - 65, 16, 0}
    };
    const uint64_t preserved = INITIAL_RFLAGS & ~UINT64_C(1);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        write64(machine, leaf_address(DATA_VA), first);
        state = initial_state(0, rip);
        state.rflags = (ALU_INITIAL_RFLAGS & ~UINT64_C(1)) | !cases[sample].carry;
        state.registers[11] = cases[sample].index;
        state.registers[13] = address + cases[sample].base_delta;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof base_code);
        assert(result.memory_address == address && result.memory_width == 8);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == (preserved | cases[sample].carry) && state.defined_flags == bit_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ,
                                &calls, observe_and_mmio_read, NULL) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), device_leaf);
    state = initial_state(0, rip);
    state.rflags = ALU_INITIAL_RFLAGS;
    state.registers[11] = UINT64_MAX;
    state.registers[13] = address + 8;
    const SkrX64SystemState before_device = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == address && result.memory_width == 8 && !result.instructions);
    assert(!result.mmio_accesses && !calls && state.rip == rip);
    assert(state.rflags == before_device.rflags && state.defined_flags == before_device.defined_flags);
    assert(!memcmp(state.registers, before_device.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == device_leaf);
    assert(!memcmp(fixture.data, expected, sizeof expected));

    const uint64_t next_page = USER_DATA_VA;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    write64(machine, leaf_address(DATA_VA), first);
    write64(machine, leaf_address(next_page), 0);
    state = before_device;
    state.registers[13] = next_page + 4; /* Bit offset -1 selects a qword starting 8 bytes earlier. */
    state.rflags &= ~UINT64_C(1);
    fixture.user_data[3] = 0x80;
    uint8_t expected_second[PAGE_SIZE];
    memcpy(expected_second, fixture.user_data, sizeof expected_second);
    const SkrX64SystemState before_fault = state;
    assert(verify_page_fault(&fixture, &state, next_page, 0, mode) == 8);
    assert(state.defined_flags == before_fault.defined_flags);
    assert(read64(machine, leaf_address(DATA_VA)) == first && read64(machine, leaf_address(next_page)) == 0);
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(!memcmp(fixture.user_data, expected_second, sizeof expected_second));
    write64(machine, leaf_address(next_page), second);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof base_code);
    assert(result.memory_address == next_page - 4 && result.memory_width == 8);
    assert(state.rflags == (preserved | 1) && state.defined_flags == bit_flags);
    assert(!memcmp(state.registers, before_fault.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(!memcmp(fixture.user_data, expected_second, sizeof expected_second));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED));
    assert(read64(machine, leaf_address(next_page)) == (second | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    /* #399 admits dword BT. The bit string uses EAX, not the high half of RAX. */
    const uint8_t bt32[] = {0x0f, 0xa3, 0x03}; /* BT DWORD PTR [RBX],EAX. */
    memcpy(fixture.control + BT_MEMORY, bt32, sizeof bt32);
    write64(machine, leaf_address(DATA_VA), first);
    state = initial_state(0, rip);
    state.rflags = ALU_INITIAL_RFLAGS & ~UINT64_C(1);
    state.registers[0] = UINT64_C(0x123456780000003f);
    state.registers[3] = address;
    const SkrX64SystemState before32 = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof bt32);
    assert(result.memory_address == address + 4 && result.memory_width == 4);
    assert(state.rflags == (preserved | 1) && state.defined_flags == bit_flags);
    assert(!memcmp(state.registers, before32.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint8_t bt_register[] = {0x48, 0x0f, 0xa3, 0xc3}; /* BT RBX,RAX. */
    memcpy(fixture.control + BT_MEMORY, bt_register, sizeof bt_register);
    state = initial_state(0, rip);
    state.rflags = ALU_INITIAL_RFLAGS & ~UINT64_C(1);
    state.registers[0] = 5;
    state.registers[3] = UINT64_C(1) << 5;
    const SkrX64SystemState before_register = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
           SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 &&
           state.rip == rip + sizeof bt_register);
    assert(state.rflags == (preserved | 1) &&
           state.defined_flags == bit_flags);
    assert(!memcmp(state.registers, before_register.registers,
                   sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const struct {
        uint8_t code[5];
        size_t length;
    } rejected[] = {
        {{0xf0, 0x48, 0x0f, 0xa3, 0x03}, 5}, /* LOCK memory BT. */
        {{0x0f, 0xa3, 0xc3}, 3},             /* Dword register BT. */
        {{0x66, 0x0f, 0xa3, 0xc3}, 4},       /* Word register BT. */
        {{0xf0, 0x48, 0x0f, 0xa3, 0xc3}, 5} /* LOCK register BT. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memset(fixture.control + BT_MEMORY, 0xcc,
               sizeof rejected[sample].code);
        memcpy(fixture.control + BT_MEMORY, rejected[sample].code,
               rejected[sample].length);
        state = initial_state(0, rip);
        assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip &&
               !memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_memory_bit_immediate_set(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + BTS_MEMORY, address = USER_DATA_VA - 4;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t defined = (UINT64_C(1) << USIR_FLAG_CARRY) |
                             (UINT64_C(1) << USIR_FLAG_ZERO) |
                             (UINT64_C(1) << USIR_FLAG_DIRECTION);
    uint8_t opcode[] = {0x48, 0x0f, 0xba, 0x2a, 0x0d}; /* Linux BTS QWORD PTR [RDX],13. */
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + BTS_MEMORY, opcode, sizeof opcode);
    memset(fixture.data, 0, PAGE_SIZE);
    memset(fixture.user_data, 0x5a, PAGE_SIZE);
    uint8_t low[PAGE_SIZE], high[PAGE_SIZE];
    memcpy(low, fixture.data, PAGE_SIZE);
    memcpy(high, fixture.user_data, PAGE_SIZE);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[2] = address;
    initial.rflags = ALU_INITIAL_RFLAGS | UINT64_C(0x40);
    write64(machine, leaf_address(DATA_VA), first);
    for (unsigned present = 0; present < 2; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(machine, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA,
                                 SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0), mode) == 8);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }
    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    for (unsigned already_set = 0; already_set < 2; ++already_set) {
        if (already_set) {
            opcode[4] = 0xcd; /* High immediate bits do not move the memory operand. */
            memcpy(fixture.control + BTS_MEMORY, opcode, sizeof opcode);
        }
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof opcode);
        assert(result.memory_address == address && result.memory_width == 8);
        assert((state.rflags & UINT64_C(0x643)) == ((initial.rflags & UINT64_C(0x642)) | already_set));
        assert(state.defined_flags == defined);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        low[PAGE_SIZE - 3] = 0x20;
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_memory_bit_set(SkrX64RunMode mode) {
    const uint64_t linux_rip = UINT64_C(0xffffffff812737c4);
    const uint64_t linux_target = UINT64_C(0xffffffff83403cc8);
    const uint8_t linux_code[] = {0x48, 0x0f, 0xab, 0x9d, 0x78, 0xff, 0xff, 0xff};
    const uint64_t bit_flags = (UINT64_C(1) << USIR_FLAG_CARRY) |
                               (UINT64_C(1) << USIR_FLAG_ZERO) |
                               (UINT64_C(1) << USIR_FLAG_DIRECTION);
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    uint8_t exact_code[PAGE_SIZE] = {0};
    memcpy(exact_code + (linux_rip & (PAGE_SIZE - 1)), linux_code, sizeof linux_code);
    const uint64_t code_pa = UINT64_C(0x880000000);
    assert(skr_machine_map_ram(machine, code_pa, exact_code, sizeof exact_code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    for (unsigned level = 0; level < 3; ++level) {
        const unsigned shift = 39 - 9 * level;
        const uint64_t table = TABLE_PA + level * PAGE_SIZE;
        const uint64_t entry = (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE;
        write64(machine, table + index_offset(linux_rip, shift), entry);
        write64(machine, table + index_offset(linux_target, shift), entry);
    }
    const uint64_t writable = PTE_PRESENT | PTE_WRITE;
    write64(machine, leaf_address(linux_rip), code_pa | PTE_PRESENT);
    write64(machine, leaf_address(linux_target), DATA_PA | writable);
    const unsigned offset = linux_target & (PAGE_SIZE - 1);
    memset(fixture.data + offset, 0, 8);
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);
    expected[offset + 2] = 2;
    const SkrX64SystemConfig config = {
        .idt = {.cs = KERNEL_CS, .ss = KERNEL_SS}, .lapic = &fixture.lapic
    };
    SkrX64SystemState initial = initial_state(0, linux_rip);
    initial.registers[3] = 0x191;
    initial.registers[5] = UINT64_C(0xffffffff83403d20);
    initial.rflags = 0x46;
    SkrX64RunResult result;
    for (unsigned old_bit = 0; old_bit <= 1; ++old_bit) {
        SkrX64SystemState state = initial;
        assert(skr_x64_run_system(machine, &prepared, &config, linux_rip, sizeof linux_code,
                                  &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == linux_rip + sizeof linux_code);
        assert(result.memory_address == linux_target && result.memory_width == 8);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (UINT64_C(0x42) | old_bit) && state.defined_flags == bit_flags);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(read64(machine, leaf_address(linux_target)) == (DATA_PA | writable | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint64_t rip = CODE_VA + BTS_MEMORY;
    const uint64_t first = DATA_PA | writable;
    const uint64_t second = USER_DATA_PA | writable;
    const uint64_t next_page = USER_DATA_VA;
    const uint8_t base_code[] = {0x4d, 0x0f, 0xab, 0x5d, 0}; /* BTS QWORD PTR [R13],R11 */
    memcpy(fixture.control + BTS_MEMORY, base_code, sizeof base_code);
    write64(machine, leaf_address(DATA_VA), first);
    fixture.user_data[3] = 0x80;
    uint8_t expected_second[PAGE_SIZE];
    memcpy(expected_second, fixture.user_data, sizeof expected_second);
    initial = initial_state(0, rip);
    initial.rflags = ALU_INITIAL_RFLAGS & ~UINT64_C(1);
    initial.registers[11] = UINT64_MAX;
    initial.registers[13] = next_page + 4; /* Bit offset -1 starts the selected qword at next_page-4. */
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second & ~PTE_WRITE : 0;
        write64(machine, leaf_address(next_page), denied);
        SkrX64SystemState state = initial;
        assert(verify_page_fault(&fixture, &state, next_page,
                                 SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0), mode) == 8);
        /* Even an already-set bit requires a writable qword. */
        assert(state.defined_flags == initial.defined_flags);
        assert(read64(machine, leaf_address(DATA_VA)) == first && read64(machine, leaf_address(next_page)) == denied);
        assert(!memcmp(fixture.data, expected, sizeof expected));
        assert(!memcmp(fixture.user_data, expected_second, sizeof expected_second));
    }

    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | writable;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(next_page), device_leaf);
    SkrX64SystemState state = initial;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == next_page && result.memory_width == 8 && !result.instructions);
    assert(!result.mmio_accesses && !calls && state.rip == rip);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first && read64(machine, leaf_address(next_page)) == device_leaf);
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(!memcmp(fixture.user_data, expected_second, sizeof expected_second));

    write64(machine, leaf_address(next_page), second);
    state = initial;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof base_code);
    assert(result.memory_address == next_page - 4 && result.memory_width == 8);
    assert(state.rflags == INITIAL_RFLAGS && state.defined_flags == bit_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(!memcmp(fixture.user_data, expected_second, sizeof expected_second));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(next_page)) == (second | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    /* #399 admits unlocked dword BTS and BTR; the locked forms still refuse. */
    const uint64_t address32 = DATA_VA + DATA_OFFSET;
    uint8_t expected32[PAGE_SIZE];
    const uint8_t prior_byte = fixture.data[DATA_OFFSET + 7];
    fixture.data[DATA_OFFSET + 7] &= 0x7f;
    memcpy(expected32, fixture.data, sizeof expected32);
    for (unsigned clear = 0; clear <= 1; ++clear) {
        const uint8_t op32[] = {0x0f, clear ? 0xb3 : 0xab, 0x03};
        memcpy(fixture.control + BTS_MEMORY, op32, sizeof op32);
        write64(machine, leaf_address(DATA_VA), first);
        state = initial_state(0, rip);
        state.rflags = (ALU_INITIAL_RFLAGS & ~UINT64_C(1)) | !clear;
        state.registers[0] = UINT64_C(0x123456780000003f);
        state.registers[3] = address32;
        const SkrX64SystemState before32 = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof op32);
        assert(result.memory_address == address32 + 4 && result.memory_width == 4);
        assert((state.rflags & ~UINT64_C(0x894)) == ((INITIAL_RFLAGS & ~UINT64_C(1)) | clear));
        assert(state.defined_flags == bit_flags);
        assert(!memcmp(state.registers, before32.registers, sizeof state.registers));
        expected32[DATA_OFFSET + 7] ^= 0x80;
        assert(!memcmp(fixture.data, expected32, sizeof expected32));
        assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    fixture.data[DATA_OFFSET + 7] = prior_byte;

    const uint8_t rejected[][5] = {
        {0x0f, 0xab, 0xc3},       /* Dword register destination. */
        {0xf0, 0x0f, 0xab, 0x03}, /* LOCK dword BTS. */
        {0xf0, 0x0f, 0xb3, 0x03}  /* LOCK dword BTR. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + BTS_MEMORY, rejected[sample], sizeof rejected[sample]);
        state = initial;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && state.rip == rip && !memcmp(fixture.data, expected, sizeof expected));
    }
}

static void verify_memory_setcc(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + SETCC_MEMORY;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT;
    const uint64_t zf = UINT64_C(0x40);
    const uint8_t linux_code[] = {0x0f, 0x94, 0x45, 0x9f}; /* SETE BYTE PTR [RBP-0x61] */
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + SETCC_MEMORY, linux_code, sizeof linux_code);
    fixture.data[DATA_OFFSET] = 0xff;
    uint8_t expected[PAGE_SIZE];
    memcpy(expected, fixture.data, sizeof expected);

    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[5] = address + 0x61;
    initial.rflags = ALU_INITIAL_RFLAGS;
    SkrX64SystemState state = initial;
    write64(machine, leaf_address(DATA_VA), leaf);
    assert(verify_page_fault(&fixture, &state, address,
                             SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode) == 1);
    assert(state.defined_flags == initial.defined_flags);
    assert(read64(machine, leaf_address(DATA_VA)) == leaf && !memcmp(fixture.data, expected, sizeof expected));

    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t device_leaf = device | PTE_PRESENT | PTE_WRITE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(machine, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), device_leaf);
    SkrX64RunResult result;
    for (unsigned set = 0; set <= 1; ++set) {
        state = initial;
        if (!set) state.rflags &= ~zf;
        const uint64_t flags = state.rflags;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
        assert(result.memory_address == address && result.memory_width == 1);
        assert(!result.instructions && !calls && !result.mmio_accesses && state.rip == rip);
        assert(state.rflags == flags && state.defined_flags == initial.defined_flags && state.cr2 == initial.cr2);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(read64(machine, leaf_address(DATA_VA)) == device_leaf);
        assert(!memcmp(fixture.data, expected, sizeof expected));
    }

    const uint64_t writable = leaf | PTE_WRITE;
    write64(machine, leaf_address(DATA_VA), writable);
    state = initial;
    state.rflags &= ~zf;
    state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_ZERO);
    const SkrX64SystemState undefined = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(result.ir_status == USIR_STATUS_UNDEFINED_VALUE && !result.instructions && state.rip == rip);
    assert(state.rflags == undefined.rflags && state.defined_flags == undefined.defined_flags);
    assert(!memcmp(state.registers, undefined.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == writable && !memcmp(fixture.data, expected, sizeof expected));

    state = initial;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof linux_code);
    assert(result.memory_address == address && result.memory_width == 1);
    assert(state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    expected[DATA_OFFSET] = 1;
    assert(!memcmp(fixture.data, expected, sizeof expected));
    assert(read64(machine, leaf_address(DATA_VA)) == (writable | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint64_t write_only_pa = UINT64_C(0x870000000);
    uint8_t write_only[PAGE_SIZE];
    memset(write_only, 0xa5, sizeof write_only);
    assert(skr_machine_map_ram(machine, write_only_pa, write_only, sizeof write_only,
                               SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    uint64_t unreadable;
    assert(skr_machine_read_le(machine, write_only_pa + DATA_OFFSET, 1, &unreadable) == SKR_MACHINE_PERMISSION);
    write64(machine, leaf_address(DATA_VA), write_only_pa | PTE_PRESENT | PTE_WRITE);
    state = initial;
    state.rflags &= ~zf;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof linux_code && result.memory_width == 1);
    assert(state.rflags == (initial.rflags & ~zf) && state.defined_flags == initial.defined_flags);
    for (size_t byte = 0; byte < sizeof write_only; ++byte) assert(write_only[byte] == (byte == DATA_OFFSET ? 0 : 0xa5));
    assert(read64(machine, leaf_address(DATA_VA)) ==
           (write_only_pa | PTE_PRESENT | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    /* Verify every predicate through a SIB address using all three REX extensions. */
    uint8_t sib_code[] = {0x4f, 0x0f, 0x90, 0x5c, 0x9d, 0xf0}; /* [R13+R11*4-16], ignored ModRM.reg */
    write64(machine, leaf_address(DATA_VA), writable);
    for (unsigned bits = 0; bits < 32; ++bits) {
        const unsigned carry = bits & 1u;
        const unsigned parity = (bits >> 1) & 1u;
        const unsigned zero = (bits >> 2) & 1u;
        const unsigned sign = (bits >> 3) & 1u;
        const unsigned overflow = bits >> 4;
        const unsigned conditions[] = {
            overflow, !overflow, carry, !carry, zero, !zero, carry || zero, !carry && !zero,
            sign, !sign, parity, !parity, sign != overflow, sign == overflow,
            zero || sign != overflow, !zero && sign == overflow
        };
        const uint64_t flags = (ALU_INITIAL_RFLAGS & ~UINT64_C(0x8c5)) |
                               carry | parity * UINT64_C(0x04) | zero * zf |
                               sign * UINT64_C(0x80) | overflow * UINT64_C(0x800);
        for (size_t condition = 0; condition < sizeof conditions / sizeof conditions[0]; ++condition) {
            sib_code[2] = (uint8_t)(0x90 + condition);
            memcpy(fixture.control + SETCC_MEMORY, sib_code, sizeof sib_code);
            fixture.data[DATA_OFFSET] = 0xff;
            state = initial;
            state.rflags = flags;
            state.registers[11] = 5;
            state.registers[13] = address - 4;
            uint64_t registers[16];
            memcpy(registers, state.registers, sizeof registers);
            assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + sizeof sib_code);
            assert(result.memory_address == address && result.memory_width == 1);
            assert(state.rflags == flags && state.defined_flags == initial.defined_flags);
            assert(!memcmp(state.registers, registers, sizeof registers));
            expected[DATA_OFFSET] = (uint8_t)conditions[condition];
            assert(!memcmp(fixture.data, expected, sizeof expected));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    uint8_t rip_code[] = {0x0f, 0x95, 0x05, 0, 0, 0, 0}; /* SETNE to the last byte of a page. */
    const uint64_t end = DATA_VA + PAGE_SIZE - 1;
    const uint32_t displacement = (uint32_t)(end - rip - sizeof rip_code);
    for (unsigned byte = 0; byte < 4; ++byte) rip_code[3 + byte] = (uint8_t)(displacement >> (8u * byte));
    memcpy(fixture.control + SETCC_MEMORY, rip_code, sizeof rip_code);
    write64(machine, leaf_address(USER_DATA_VA), 0);
    state = initial;
    state.rflags &= ~zf;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof rip_code);
    assert(result.memory_address == end && result.memory_width == 1);
    assert(state.rflags == (initial.rflags & ~zf) && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    expected[PAGE_SIZE - 1] = 1;
    assert(!memcmp(fixture.data, expected, sizeof expected) && fixture.user_data[0] == 0x5a);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == 0);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_split_word_sbb(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + SBB_WORD_MEMORY;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT | PTE_USER;
    write64(machine, leaf_address(DATA_VA), first);
    fixture.data[PAGE_SIZE - 1] = 0;
    fixture.user_data[0] = 1;
    uint8_t expected[2][PAGE_SIZE];
    memcpy(expected[0], fixture.data, PAGE_SIZE);
    memcpy(expected[1], fixture.user_data, PAGE_SIZE);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[3] = USER_DATA_VA - 1;
    state.rflags = ALU_INITIAL_RFLAGS;
    const SkrX64SystemState before = state;

    unsigned fault_width = verify_page_fault(&fixture, &state, USER_DATA_VA,
                                             SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode);
    assert(fault_width == 2 && state.defined_flags == before.defined_flags);
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == second);
    assert(!memcmp(fixture.data, expected[0], PAGE_SIZE) && !memcmp(fixture.user_data, expected[1], PAGE_SIZE));

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 4 && result.memory_width == 2);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF | 0x10));
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    /* 0x0100 - 1 - CF changes one byte on each physical page. */
    expected[0][PAGE_SIZE - 1] = 0xfe;
    expected[1][0] = 0;
    assert(!memcmp(fixture.data, expected[0], PAGE_SIZE) && !memcmp(fixture.user_data, expected[1], PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_rip_relative_immediate_add_sub(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint64_t upper = UINT64_C(0x82c4a53900000000);
    const uint64_t read_only = DATA_PA | PTE_PRESENT;
    const uint64_t writable = read_only | PTE_WRITE;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    uint64_t value = upper | UINT32_MAX;
    write64(machine, DATA_PA + DATA_OFFSET, value);
    SkrX64SystemState state = initial_state(0, CODE_VA + ARITHMETIC_RIP_ADD);
    state.registers[3] = DATA_VA + 0x200;
    state.rflags = ALU_INITIAL_RFLAGS;
    const uint64_t expected_values[] = {upper, upper | UINT32_MAX};
    const uint64_t expected_flags[] = {UINT64_C(0x55), UINT64_C(0x95)};

    for (size_t step = 0; step < sizeof expected_values / sizeof expected_values[0]; ++step) {
        const uint64_t next = state.rip + ARITHMETIC_RIP_LENGTH;
        const uint32_t displacement = (uint32_t)(address - next);
        uint8_t *encoded = fixture.control + (state.rip - CODE_VA) + 2;
        for (unsigned byte = 0; byte < 4; ++byte) encoded[byte] = (uint8_t)(displacement >> (byte * 8));

        write64(machine, leaf_address(DATA_VA), read_only);
        const SkrX64SystemState before = state;
        unsigned fault_width = verify_page_fault(&fixture, &state, address,
                                                 SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE, mode);
        assert(fault_width == 4 && state.defined_flags == before.defined_flags);
        assert(read64(machine, DATA_PA + DATA_OFFSET) == value && read64(machine, leaf_address(DATA_VA)) == read_only);

        write64(machine, leaf_address(DATA_VA), writable);
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == next);
        assert(result.memory_address == address && result.memory_width == 4);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == (preserved | expected_flags[step]) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        value = expected_values[step];
        assert(read64(machine, DATA_PA + DATA_OFFSET) == value);
        assert(read64(machine, leaf_address(DATA_VA)) == (writable | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }
}

static void verify_rip_relative_memory_and_immediate_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + AND_DWORD_RIP;
    const uint64_t next = rip + ARITHMETIC_RIP_LENGTH;
    const uint64_t address = next - UINT64_C(0x3bafcd);
    const uint64_t slot = DATA_PA + (address & (PAGE_SIZE - 1));
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    const uint64_t sentinel = UINT64_C(0x82c4a53900000000);
    const struct { uint32_t prior, value; uint64_t flags; } cases[] = {
        {0x80000001, 0x80000000, 0x84},
        {0x00000001, 0x00000000, 0x44},
        {0xe5ff0057, 0xe5ff0056, 0x84},
        {0x123456ca, 0x123456ca, 0x04}
    };
    /* The original negative displacement lands in the preceding 1 GiB interval. */
    write64(machine, TABLE_PA + PAGE_SIZE + index_offset(address, 30),
            (TABLE_PA + 2 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE);
    write64(machine, TABLE_PA + 2 * PAGE_SIZE + index_offset(address, 21),
            (TABLE_PA + 3 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        write64(machine, leaf_address(address), leaf);
        write64(machine, slot, sentinel | cases[sample].prior);
        SkrX64SystemState state = initial_state(0, rip);
        state.rflags = ALU_INITIAL_RFLAGS;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == next);
        assert(result.memory_address == address && result.memory_width == 4);
        assert(state.rflags == (preserved | cases[sample].flags) && state.defined_flags == defined);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, slot) == (sentinel | cases[sample].value));
        assert(read64(machine, leaf_address(address)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    uint8_t *code = fixture.control + AND_DWORD_RIP;
    memmove(code + 1, code, ARITHMETIC_RIP_LENGTH);
    for (unsigned sample = 0; sample < 2; ++sample) {
        code[0] = sample ? 0xf0 : 0x66;
        SkrX64SystemState state = initial_state(0, rip);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == code[0] && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, slot) == (sentinel | UINT32_C(0x123456ca)));
    }
}

static void verify_split_memory_and_immediate_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + AND_DWORD_RIP;
    const uint64_t next = rip + ARITHMETIC_RIP_LENGTH;
    const uint64_t split = USER_DATA_VA - 2;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0x0001a5a5a5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5a5a5a8005);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    const uint32_t displacement = (uint32_t)(split - next);
    for (unsigned byte = 0; byte < 4; ++byte)
        fixture.control[AND_DWORD_RIP + 2 + byte] = (uint8_t)(displacement >> (byte * 8));
    write64(machine, leaf_address(DATA_VA), first);
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    SkrX64SystemState state = initial_state(0, rip);
    state.rflags = ALU_INITIAL_RFLAGS;
    const SkrX64SystemState before = state;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 4);
        assert(state.defined_flags == before.defined_flags);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 4);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == next);
    assert(result.memory_address == split && result.memory_width == 4);
    assert(state.rflags == (preserved | UINT64_C(0x84)) && state.defined_flags == defined);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot) == UINT64_C(0x0000a5a5a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_word_memory_register_add(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + ADD_WORD_MEMORY;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint64_t slot = DATA_PA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t sentinel = UINT64_C(0xcfd137a9c0000000);
    const struct { uint16_t prior, source, value; uint64_t flags; } cases[] = {
        {0x0037, 0x0006, 0x003d, 0x000}, /* Linux printk text length. */
        {0xffff, 0x0001, 0x0000, 0x055},
        {0x7fff, 0x0001, 0x8000, 0x894},
        {0x8000, 0x8000, 0x0000, 0x845},
        {0x00ff, 0x0001, 0x0100, 0x014}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, slot, sentinel | cases[sample].prior);
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = address - 0x10;
        state.registers[3] = UINT64_C(0xab12345678900000) | cases[sample].source;
        state.rflags = ALU_INITIAL_RFLAGS;
        if (sample & 1u) state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + ADD_WORD_MEMORY_LENGTH);
        assert(result.memory_address == address && result.memory_width == 2);
        assert(state.rflags == (preserved | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, slot) == (sentinel | cases[sample].value));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    fixture.control[ADD_WORD_MEMORY + 2] = 0xd8; /* ADD AX,BX is outside this form. */
    SkrX64SystemState state = initial_state(0, rip);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.stop_opcode == 0x66 && state.rip == rip);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, slot) == (sentinel | UINT16_C(0x0100)));
}

static void verify_split_word_memory_register_add(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + ADD_WORD_MEMORY;
    const uint64_t split = USER_DATA_VA - 1;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0xffa5a5a5a5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5a5a5a5a7f);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    write64(machine, leaf_address(DATA_VA), first);
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = split - 0x10;
    state.registers[3] = UINT64_C(0xab12345678900001);
    state.rflags = ALU_INITIAL_RFLAGS;
    const SkrX64SystemState before = state;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 2);
        assert(state.defined_flags == before.defined_flags);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 2);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + ADD_WORD_MEMORY_LENGTH);
    assert(result.memory_address == split && result.memory_width == 2);
    assert(state.rflags == (preserved | UINT64_C(0x894)) && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot) == UINT64_C(0x00a5a5a5a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a5a5a5a80));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_locked_memory_add_immediate(SkrX64RunMode mode) {
    const uint64_t address = USER_DATA_VA - 2;
    const uint64_t rip = CODE_VA + ADD_WORD_MEMORY;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    uint8_t opcode[] = {0xf0, 0x83, 0x44, 0x24, 0xfc, 0}; /* Linux LOCK ADD [RSP-4],0. */
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + ADD_WORD_MEMORY, opcode, sizeof opcode);
    fixture.data[PAGE_SIZE - 2] = 0x44;
    fixture.data[PAGE_SIZE - 1] = 0x33;
    fixture.user_data[0] = 0x22;
    fixture.user_data[1] = 0x11;
    uint8_t low[PAGE_SIZE], high[PAGE_SIZE];
    memcpy(low, fixture.data, PAGE_SIZE);
    memcpy(high, fixture.user_data, PAGE_SIZE);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[4] = address + 4;
    initial.rflags = ALU_INITIAL_RFLAGS;
    write64(machine, leaf_address(DATA_VA), first);
    for (unsigned present = 0; present < 2; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(machine, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA,
                                 SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0), mode) == 4);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }
    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    for (unsigned value = 0; value < 2; ++value) {
        opcode[5] = (uint8_t)value;
        memcpy(fixture.control + ADD_WORD_MEMORY, opcode, sizeof opcode);
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof opcode);
        assert(result.memory_address == address && result.memory_width == 4);
        assert(state.rflags == (preserved | (value ? 0 : UINT64_C(4))));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        low[PAGE_SIZE - 2] = (uint8_t)(0x44 + value);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
    const uint8_t reg_form[] = {0xf0, 0x83, 0xc0, 0}; /* LOCK ADD EAX,0 is illegal. */
    memcpy(fixture.control + ADD_WORD_MEMORY, reg_form, sizeof reg_form);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && state.rip == rip && state.rflags == initial.rflags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
}

static void verify_locked_qword_add_imm8(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + ADD_WORD_MEMORY;
    const uint64_t split = USER_DATA_VA - 4;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t low = UINT64_C(0xffffffff11223344);
    const uint64_t high = UINT64_C(0x556677887fffffff);
    const uint64_t device = UINT64_C(0x860000000);
    const uint64_t leaf = device | PTE_PRESENT | PTE_WRITE;
    const uint64_t preserve = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    uint8_t code[] = {0xf0, 0x48, 0x83, 0x47, 0x48, 0x01};
    Fixture f;
    init_fixture(&f);
    SkrMachine *m = &f.machine;
    memcpy(f.control + ADD_WORD_MEMORY, code, sizeof code);
    write64(m, leaf_address(DATA_VA), first);
    write64(m, first_slot, low);
    write64(m, USER_DATA_PA, high);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[7] = split - 0x48;
    initial.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(m, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        const uint32_t fault = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        assert(verify_page_fault(&f, &state, USER_DATA_VA, fault, mode) == 8);
        assert(state.defined_flags == initial.defined_flags);
        assert(read64(m, first_slot) == low && read64(m, USER_DATA_PA) == high);
        assert(read64(m, leaf_address(DATA_VA)) == first);
        assert(read64(m, leaf_address(USER_DATA_VA)) == denied);
    }
    unsigned calls = 0;
    assert(skr_machine_map_mmio(m, device, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(m, leaf_address(USER_DATA_VA), leaf);
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8 &&
           result.memory_address == USER_DATA_VA && !result.instructions && !calls && !result.mmio_accesses);
    assert(state.rip == rip && state.rflags == initial.rflags && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read64(m, first_slot) == low && read64(m, USER_DATA_PA) == high);
    assert(read64(m, leaf_address(DATA_VA)) == first && read64(m, leaf_address(USER_DATA_VA)) == leaf);

    write64(m, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    state = initial;
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof code &&
           result.memory_address == split && result.memory_width == 8);
    assert(state.rflags == (preserve | UINT64_C(0x894)) &&
           state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read64(m, first_slot) == UINT64_C(0x0000000011223344));
    assert(read64(m, USER_DATA_PA) == UINT64_C(0x5566778880000000));
    assert(read64(m, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(m, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const struct { uint8_t imm; uint64_t before, after, flags; } cases[] = {
        {0xff, 1, 0, 0x55},
        {0x80, 0x7f, UINT64_MAX, 0x84}
    };
    const uint64_t canary = UINT64_C(0xa5a5123487ffeedd);
    write64(m, DATA_PA + DATA_OFFSET + 8, canary);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        code[5] = cases[i].imm;
        memcpy(f.control + ADD_WORD_MEMORY, code, sizeof code);
        write64(m, DATA_PA + DATA_OFFSET, cases[i].before);
        state = initial;
        state.registers[7] = DATA_VA + DATA_OFFSET - 0x48;
        const SkrX64SystemState before = state;
        assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof code && result.memory_width == 8);
        assert(result.memory_address == DATA_VA + DATA_OFFSET);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == (preserve | cases[i].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(m, DATA_PA + DATA_OFFSET) == cases[i].after);
        assert(read64(m, DATA_PA + DATA_OFFSET + 8) == canary);
    }
}

static void verify_rip_word_and_imm16(SkrX64RunMode mode) {
    uint8_t code[] = {0x66, 0x81, 0x25, 0, 0, 0, 0, 0, 0x40};
    const uint64_t rip = CODE_VA + ADD_WORD_MEMORY;
    const uint64_t address = USER_DATA_VA - 1;
    const uint32_t displacement = (uint32_t)(address - (rip + sizeof code));
    const uint64_t low_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t low_initial = UINT64_C(0xffa5a5a5a5a5a5a5);
    const uint64_t high_initial = UINT64_C(0x5a5a5a5a5a5a5a7f);
    const uint64_t low_leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t high_leaf = USER_DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t logical_flags = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    for (unsigned i = 0; i < 4; ++i)
        code[3 + i] = (uint8_t)(displacement >> (8 * i));
    memcpy(fixture.control + ADD_WORD_MEMORY, code, sizeof code);
    write64(machine, leaf_address(DATA_VA), low_leaf);
    write64(machine, low_slot, low_initial);
    write64(machine, USER_DATA_PA, high_initial);
    SkrX64SystemState before = initial_state(0, rip);
    before.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present < 2; ++present) {
        const uint64_t denied = present ? high_leaf : 0;
        write64(machine, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = before;
        const uint32_t fault = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, fault, mode) == 2);
        assert(state.defined_flags == before.defined_flags);
        assert(read64(machine, low_slot) == low_initial && read64(machine, USER_DATA_PA) == high_initial);
        assert(read64(machine, leaf_address(DATA_VA)) == low_leaf);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }
    for (unsigned nonzero = 0; nonzero < 2; ++nonzero) {
        code[8] = nonzero ? 0x40 : 0;
        memcpy(fixture.control + ADD_WORD_MEMORY, code, sizeof code);
        write64(machine, leaf_address(DATA_VA), low_leaf);
        write64(machine, leaf_address(USER_DATA_VA), high_leaf | PTE_WRITE);
        write64(machine, low_slot, low_initial);
        write64(machine, USER_DATA_PA, high_initial);
        SkrX64SystemState state = before;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof code);
        assert(result.memory_address == address && result.memory_width == 2 && !result.mmio_accesses);
        assert(state.rflags == (preserved | (nonzero ? UINT64_C(4) : UINT64_C(0x44))));
        assert(state.defined_flags == logical_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, low_slot) == UINT64_C(0x00a5a5a5a5a5a5a5));
        assert(read64(machine, USER_DATA_PA) == (UINT64_C(0x5a5a5a5a5a5a5a00) | code[8]));
        assert(read64(machine, leaf_address(DATA_VA)) == (low_leaf | PTE_ACCESSED | PTE_DIRTY));
        assert(read64(machine, leaf_address(USER_DATA_VA)) == (high_leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_unlocked_qword_add_imm32(SkrX64RunMode mode) {
    uint8_t code[] = {0x49, 0x81, 0x46, 0x08, 0x00, 0x20, 0x00, 0x00};
    const uint64_t rip = CODE_VA + ADD_WORD_MEMORY;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t old[] = {UINT64_C(0x7ffffffffffff000), 1};
    const uint64_t expected[] = {UINT64_C(0x8000000000001000), 0};
    const uint64_t flags[] = {UINT64_C(0x884), UINT64_C(0x55)};
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + ADD_WORD_MEMORY, code, sizeof code);
    write64(machine, leaf_address(DATA_VA), leaf);
    write64(machine, DATA_PA + DATA_OFFSET, old[0]);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[14] = address - 8;
    initial.rflags = ALU_INITIAL_RFLAGS;
    SkrX64SystemState state = initial;
    assert(verify_page_fault(&fixture, &state, address,
                            SKR_X64_MMU_PF_WRITE | SKR_X64_MMU_PF_PRESENT, mode) == 8);
    assert(state.defined_flags == initial.defined_flags);
    assert(read64(machine, DATA_PA + DATA_OFFSET) == old[0]);
    assert(read64(machine, leaf_address(DATA_VA)) == leaf);
    for (size_t i = 0; i < sizeof old / sizeof old[0]; ++i) {
        if (i) memset(code + 4, 0xff, 4); /* The immediate is signed. */
        memcpy(fixture.control + ADD_WORD_MEMORY, code, sizeof code);
        write64(machine, DATA_PA + DATA_OFFSET, old[i]);
        write64(machine, leaf_address(DATA_VA), leaf | PTE_WRITE);
        state = initial;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof code);
        assert(result.memory_address == address && result.memory_width == 8);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(state.rflags == (preserved | flags[i]));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, DATA_PA + DATA_OFFSET) == expected[i]);
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_locked_memory_register_add(SkrX64RunMode mode) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x45; /* Align the unchanged RIP-relative target. */
    const uint64_t rip = CODE_VA + offset;
    const uint8_t linux_code[] = {0xf0, 0x48, 0x01, 0x3d, 0x5b, 0xbe, 0x81, 0x02};
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t address = rip + sizeof linux_code + UINT64_C(0x0281be5b);
    const uint64_t slot = DATA_PA + (address & (PAGE_SIZE - 1));
    memcpy(fixture.control + offset, linux_code, sizeof linux_code);
    write64(machine, TABLE_PA + 2 * PAGE_SIZE + index_offset(address, 21),
            (TABLE_PA + 3 * PAGE_SIZE) | PTE_PRESENT | PTE_WRITE);
    write64(machine, leaf_address(address), leaf);
    write64(machine, slot, 0);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[7] = 0x200;
    state.rflags = ALU_INITIAL_RFLAGS;
    state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
    SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof linux_code);
    assert(result.memory_address == address && result.memory_width == 8);
    assert(state.rflags == (fixed | UINT64_C(0x04)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, slot) == 0x200);
    assert(read64(machine, slot - 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
    assert(read64(machine, slot + 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
    assert(read64(machine, leaf_address(address)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint8_t dword[] = {0xf0, 0x45, 0x01, 0x17}; /* LOCK ADD [R15],R10D. */
    memcpy(fixture.control + offset, dword, sizeof dword);
    write64(machine, leaf_address(DATA_VA), leaf);
    write64(machine, DATA_PA + DATA_OFFSET, UINT64_C(0xaabbccdd7fffffff));
    state = initial_state(0, rip);
    state.registers[10] = UINT64_C(0x1122334400000001);
    state.registers[15] = DATA_VA + DATA_OFFSET;
    before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof dword);
    assert(result.memory_address == DATA_VA + DATA_OFFSET && result.memory_width == 4);
    assert(state.rflags == (fixed | UINT64_C(0x894)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, DATA_PA + DATA_OFFSET) == UINT64_C(0xaabbccdd80000000));
    assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

    const uint8_t rejected[][5] = {
        {0xf0, 0x48, 0x01, 0xd0},       /* Register destination. */
        {0xf0, 0x66, 0x01, 0x13},       /* Word memory ADD. */
        {0xf0, 0x64, 0x48, 0x01, 0x13}, /* FS prefix. */
        {0xf0, 0x48, 0x03, 0x13},       /* Register destination with memory source. */
        {0xf0, 0x00, 0x13},             /* Byte memory ADD. */
        {0xf0, 0x48, 0x83, 0x2b, 0x01}  /* Immediate memory SUB remains unsupported with LOCK. */
    };
    write64(machine, leaf_address(DATA_VA), leaf);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + offset, rejected[sample], sizeof rejected[sample]);
        state = initial_state(0, rip);
        before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == UINT64_C(0xaabbccdd80000000));
        assert(read64(machine, leaf_address(DATA_VA)) == leaf);
    }
}

static void verify_split_locked_memory_register_add(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x40;
    const uint64_t rip = CODE_VA + offset;
    const uint8_t bytes[] = {0xf0, 0x48, 0x01, 0x13}; /* LOCK ADD [RBX],RDX. */
    memcpy(fixture.control + offset, bytes, sizeof bytes);
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0xffffffffa5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5affffffff);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    write64(machine, leaf_address(DATA_VA), first);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[3] = USER_DATA_VA - 4;
    state.registers[2] = 1;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof bytes);
    assert(result.memory_address == USER_DATA_VA - 4 && result.memory_width == 8);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    assert(state.rflags == (fixed | UINT64_C(0x55)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot) == UINT64_C(0x00000000a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a00000000));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_memory_adc_immediate_dword(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + ADC_EXTENDED;
    const uint64_t address = USER_DATA_VA - 2;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint8_t opcode[] = {0x83, 0x95, 0x04, 0xff, 0xff, 0xff, 0x00}; /* Linux ADC [RBP-0xfc],0. */
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + ADC_EXTENDED, opcode, sizeof opcode);
    memset(fixture.data, 0xff, PAGE_SIZE);
    memset(fixture.user_data, 0x5a, PAGE_SIZE);
    fixture.user_data[0] = fixture.user_data[1] = 0xff;
    uint8_t low[PAGE_SIZE], high[PAGE_SIZE];
    memcpy(low, fixture.data, PAGE_SIZE);
    memcpy(high, fixture.user_data, PAGE_SIZE);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[5] = address + 0xfc;
    initial.rflags = preserved | UINT64_C(1);
    write64(machine, leaf_address(DATA_VA), first);
    for (unsigned present = 0; present < 2; ++present) {
        const uint64_t denied = present ? second : 0;
        write64(machine, leaf_address(USER_DATA_VA), denied);
        SkrX64SystemState state = initial;
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA,
                                 SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0), mode) == 4);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
    }
    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64SystemState state = initial;
    state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_CARRY);
    const uint64_t defined = state.defined_flags;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(result.ir_status == USIR_STATUS_UNDEFINED_VALUE && !result.instructions && state.rip == rip);
    assert(state.rflags == (initial.rflags & ~UINT64_C(1)) && state.defined_flags == defined);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE));

    state = initial;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof opcode);
    assert(result.memory_address == address && result.memory_width == 4);
    assert(state.rflags == (preserved | UINT64_C(0x55)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    low[PAGE_SIZE - 2] = low[PAGE_SIZE - 1] = high[0] = high[1] = 0;
    assert(!memcmp(fixture.data, low, PAGE_SIZE) && !memcmp(fixture.user_data, high, PAGE_SIZE));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_register_adc_immediate_dword(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t upper = UINT64_C(0xcfd137a900000000);
    const uint64_t preserved = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t carry_and_direction = (UINT64_C(1) << USIR_FLAG_CARRY) |
                                         (UINT64_C(1) << USIR_FLAG_DIRECTION);
    const struct { uint32_t prior, value; uint8_t immediate, carry; uint64_t flags; } cases[] = {
        {2, 2, 0, 0, 0x000}, /* Linux ADC ESI,0 with CF clear. */
        {2, 3, 0, 1, 0x004},
        {UINT32_MAX, 0, 0, 1, 0x055},
        {UINT32_MAX, 0, 1, 0, 0x055},
        {UINT32_C(0x7fffffff), UINT32_C(0x80000000), 0, 1, 0x894},
        {0, UINT32_MAX, 0xff, 0, 0x084},
        {0, 0, 0xff, 1, 0x055},
        {UINT32_MAX, UINT32_MAX, 0xff, 1, 0x095},
        {UINT32_C(0x80000000), UINT32_C(0x7fffffff), 0xff, 0, 0x805},
        {15, 16, 0, 1, 0x010}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        fixture.control[ADC_ESI + 2] = cases[sample].immediate;
        const uint64_t rip = CODE_VA + ADC_ESI;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[6] = upper | cases[sample].prior;
        state.rflags = (ALU_INITIAL_RFLAGS & ~UINT64_C(1)) | cases[sample].carry;
        if (sample & 1u) state.defined_flags = carry_and_direction;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[6] = cases[sample].value;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + 3 && !result.memory_width);
        assert(state.rflags == (preserved | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    fixture.control[ADC_ESI + 2] = 0;
    for (unsigned carry = 0; carry <= 1; ++carry) {
        SkrX64SystemState state = initial_state(0, CODE_VA + ADC_SEED_CMP);
        state.registers[0] = 1 - carry;
        state.registers[6] = upper | 2;
        state.rflags = preserved | !carry; /* CMP supplies the opposite CF. */
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[6] = 2 + carry;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 2 && state.rip == CODE_VA + ADC_ESI + 3);
        assert(state.rflags == (preserved | (carry ? UINT64_C(4) : 0)));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    SkrX64SystemState state = initial_state(0, CODE_VA + ADC_EXTENDED);
    state.registers[8] = upper | 0x80;
    state.rflags = preserved;
    uint64_t expected[16];
    memcpy(expected, state.registers, sizeof expected);
    expected[8] = 0;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + ADC_EXTENDED + 4);
    assert(state.rflags == (preserved | UINT64_C(0x45)));
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(!memcmp(state.registers, expected, sizeof expected));

    /* #407 covers the unlocked widths, immediate sizes and accumulator
       forms in the x64-paged ADC/SBB matrix. LOCK remains unsupported. */
    static const uint8_t rejected[][4] = {
        {0xf0, 0x83, 0x10, 0x00},       /* Locked memory ADC. */
        {0xf0, 0x83, 0xd6, 0x00}        /* Locked register ADC. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + ADC_EXTENDED, rejected[sample], sizeof rejected[sample]);
        state = initial_state(0, CODE_VA + ADC_EXTENDED);
        state.registers[0] = DATA_VA + DATA_OFFSET;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == before.rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
    }
}

static void set_efer_operand(SkrX64SystemState *state, uint64_t value) {
    state->registers[0] = (uint32_t)value | UINT64_C(0x91fe263500000000);
    state->registers[1] = SKR_X64_MSR_EFER;
    state->registers[2] = (value >> 32) | UINT64_C(0x7654321000000000);
}

static void verify_accumulator_al_or_immediate(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct {
        uint8_t bytes[3];
        size_t length;
        uint64_t input, initial_flags, output, flags;
    } cases[] = {
        {{0x0c, 0x80}, 2, 0, SKR_X64_INTERRUPT_RFLAGS_FIXED, 0x80, 0x82}, /* Linux OR AL,0x80. */
        {{0x0c, 0x80}, 2, upper | 0x3201, fixed, upper | 0x3281, fixed | 0x84},
        {{0x0c, 0x80}, 2, upper | 0x3201, ALU_INITIAL_RFLAGS, upper | 0x3281, fixed | 0x84},
        {{0x0c, 0}, 2, upper | 0x7f00, ALU_INITIAL_RFLAGS, upper | 0x7f00, fixed | 0x44},
        {{0x4d, 0x0c, 0x03}, 3, upper | 0x7510, ALU_INITIAL_RFLAGS, upper | 0x7513, fixed}
    };
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x10;
    const uint64_t rip = CODE_VA + offset;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const size_t length = cases[sample].length;
        memcpy(fixture.control + offset, cases[sample].bytes, length);
        fixture.control[offset + length] = 0xf4;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = cases[sample].input;
        state.registers[8] = UINT64_C(0xabcd1234567890ef);
        state.rflags = cases[sample].initial_flags;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[0] = cases[sample].output;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & ~UINT64_C(0x10)) == cases[sample].flags);
        assert(state.defined_flags == defined);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block(cases[0].bytes, 1, rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
    assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    const uint8_t rejected[][3] = {
        {0xf0, 0x0c, 0x80}, /* LOCK on the implicit register. */
        {0x64, 0x0c, 0x80}, /* FS prefix. */
        {0x66, 0x0c, 0x80}  /* Operand-size prefix outside this profile. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample], sizeof rejected[sample], rip, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_register_bit_scan(SkrX64RunMode mode) {
    const uint64_t upper = UINT64_C(0xffeeddcc45670000);
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t zero = UINT64_C(1) << 6;
    const struct {
        uint8_t bytes[6];
        unsigned length, destination, source;
        uint64_t input, old_destination, result, flags;
    } cases[] = {
        {{0xf3, 0x48, 0x0f, 0xbc, 0xc9}, 5, 1, 1, 1, 1, 0, 0}, /* Linux BSF RCX,RCX. */
        {{0x48, 0x0f, 0xbc, 0xc2}, 4, 0, 2, UINT64_C(0x8000002000000000), upper, 37, 0},
        {{0x4d, 0x0f, 0xbc, 0xf8}, 4, 15, 8, UINT64_C(0x8000000000000000), upper, 63, 0},
        {{0xf3, 0x48, 0x0f, 0xbc, 0xc2}, 5, 0, 2, 0, upper | 7, upper | 7, zero},
        {{0x0f, 0xbc, 0xc2}, 3, 0, 2, UINT64_C(0xdeadbeef80000000), upper, 31, 0},
        {{0xf3, 0x0f, 0xbc, 0xc2}, 4, 0, 2, UINT64_C(0xdeadbeef00000000),
         upper | 3, upper | 3, zero}, /* Zero input in EDX preserves the full RAX. */
        {{0x66, 0x0f, 0xbc, 0xca}, 4, 1, 2, UINT64_C(0x1234567887658000), upper | 5, upper | 15, 0},
        {{0xf3, 0x66, 0x44, 0x0f, 0xbc, 0xc2}, 6, 8, 2, 0x8108, upper | 9, upper | 3, 0},
        {{0x66, 0x0f, 0xbc, 0xc9}, 4, 1, 1, upper, upper, upper, zero},
        {{0x48, 0x0f, 0xbd, 0xc9}, 4, 1, 1, 1, 1, 0, 0}, /* Linux BSR RCX,RCX. */
        {{0x48, 0x0f, 0xbd, 0xc2}, 4, 0, 2, UINT64_C(0x8000002000000001), upper, 63, 0},
        {{0x4d, 0x0f, 0xbd, 0xf8}, 4, 15, 8, UINT64_C(0x0000100000000001), upper, 44, 0},
        {{0x0f, 0xbd, 0xc2}, 3, 0, 2, UINT64_C(0xdeadbeef00800001), upper, 23, 0},
        {{0x0f, 0xbd, 0xc2}, 3, 0, 2, UINT64_C(0xdeadbeef00000000), upper | 7, upper | 7, zero},
        {{0x66, 0x0f, 0xbd, 0xca}, 4, 1, 2, UINT64_C(0x1234567887658001), upper | 5, upper | 15, 0},
        {{0x66, 0x0f, 0xbd, 0xc9}, 4, 1, 1, upper, upper, upper, zero}
    };
    const uint64_t zero_defined = UINT64_C(1) << USIR_FLAG_ZERO;
    const uint64_t direction_defined = UINT64_C(1) << USIR_FLAG_DIRECTION;
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x30;
    const uint64_t rip = CODE_VA + offset;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const unsigned length = cases[sample].length;
        memcpy(fixture.control + offset, cases[sample].bytes, length);
        fixture.control[offset + length] = 0xf4;
        SkrX64SystemState state = initial_state(0, rip);
        const unsigned source = cases[sample].source;
        const unsigned dest = cases[sample].destination;
        state.registers[dest] = cases[sample].old_destination;
        state.registers[source] = cases[sample].input;
        state.rflags = sample ? ALU_INITIAL_RFLAGS : SKR_X64_INTERRUPT_RFLAGS_FIXED;
        state.defined_flags = (sample & 1u) ? direction_defined : SKR_X64_SYSTEM_DEFINED_FLAGS;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[dest] = cases[sample].result;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + length && !result.memory_width);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & (fixed | zero)) ==
               ((sample ? fixed : SKR_X64_INTERRUPT_RFLAGS_FIXED) | cases[sample].flags));
        assert(state.defined_flags == (zero_defined | direction_defined));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
    UsirProgram program;
    usir_program_init(&program);
    SkrX64LiftResult lift;
    for (size_t length = 1; length < cases[0].length; ++length) {
        assert(skr_x64_lift_block(cases[0].bytes, length, rip, &program, &lift) == USIR_STATUS_UNSUPPORTED);
        assert(lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    const uint8_t rejected[][5] = {
        {0x0f, 0xbc, 0x02},              /* Memory source. */
        {0x48, 0x0f, 0xbd, 0x02},        /* Memory BSR remains outside this profile. */
        {0xf3, 0x48, 0x0f, 0xbc, 0x02},  /* F3 does not admit memory. */
        {0xf0, 0x48, 0x0f, 0xbc, 0xc9},  /* LOCK on a register. */
        {0x64, 0x48, 0x0f, 0xbc, 0xc9},  /* FS prefix. */
        {0xf3, 0x48, 0x0f, 0xbd, 0xc9},  /* F3 outside BSF and existing recognized forms. */
        {0xf3, 0x0f, 0x1e, 0xfb}        /* ENDBR32 remains outside the AMD64 profile. */
    };
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        assert(skr_x64_lift_block(rejected[sample], sizeof rejected[sample], rip, &program, &lift) ==
               USIR_STATUS_UNSUPPORTED);
        assert(!lift.needs_more && !lift.instruction_count && !program.instruction_count);
    }
    usir_program_free(&program);
}

static void verify_memory_dword_bsr(SkrX64RunMode mode) {
    const uint8_t code[] = {0x0f, 0xbd, 0x7d, 0xb8}; /* BSR EDI,[RBP-0x48]. */
    const uint64_t rip = CODE_VA + AND_BYTE_MEMORY;
    const uint64_t target = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT;
    const uint64_t old_dest = UINT64_C(0x1234567812345678);
    const uint64_t zero_flag = UINT64_C(1) << 6;
    const uint64_t defined = (UINT64_C(1) << USIR_FLAG_DIRECTION) |
                             (UINT64_C(1) << USIR_FLAG_ZERO);
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    memcpy(fixture.control + AND_BYTE_MEMORY, code, sizeof code);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.registers[5] = target + 0x48;
    initial.registers[7] = old_dest;
    initial.rflags = ALU_INITIAL_RFLAGS;
    SkrX64SystemState state = initial;
    write64(machine, leaf_address(DATA_VA), 0);
    assert(verify_page_fault(&fixture, &state, target, 0, mode) == 4);
    assert(state.defined_flags == initial.defined_flags);

    const uint64_t cases[] = {UINT64_C(0xaabbccdd80000001), UINT64_C(0xaabbccdd00000000),
                              UINT64_C(0xaabbccdd00000001)};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const int is_zero = i == 1;
        write64(machine, DATA_PA + DATA_OFFSET, cases[i]);
        write64(machine, leaf_address(DATA_VA), leaf);
        state = initial;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[7] = is_zero ? old_dest : i == 0 ? 31 : 0;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof code);
        assert(result.memory_address == target && result.memory_width == 4);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert((state.rflags & zero_flag) == (is_zero ? zero_flag : 0));
        assert((state.rflags & RFLAGS_DF) && state.defined_flags == defined);
        assert(read64(machine, DATA_PA + DATA_OFFSET) == cases[i]);
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
}

static void verify_rip_relative_memory_inc_dec(SkrX64RunMode mode) {
    const uint64_t pointer = CODE_VA + 0xf4000;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t initial = UINT64_C(0xff80492a7fffffff);
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t carry = UINT64_C(1) << USIR_FLAG_CARRY;
    for (unsigned carry_defined = 0; carry_defined <= 1; ++carry_defined) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        write64(machine, leaf_address(pointer), leaf);
        write64(machine, DATA_PA, initial);
        SkrX64SystemState state = initial_state(0, CODE_VA + INC_MEMORY_RIP);
        if (!carry_defined) state.defined_flags &= ~carry;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + INC_MEMORY_RIP + 6);
        assert(result.memory_address == pointer && result.memory_width == 4);
        assert(state.rflags == (flags_base | carry_defined | UINT64_C(0x894)));
        assert(state.defined_flags == before.defined_flags && (result.machine.flags & carry));
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA) == UINT64_C(0xff80492a80000000));
        assert(read64(machine, leaf_address(pointer)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);

        state.rip = CODE_VA + DEC_MEMORY_RIP;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + DEC_MEMORY_RIP + 6);
        assert(result.memory_address == pointer && result.memory_width == 4);
        assert(state.rflags == (flags_base | carry_defined | UINT64_C(0x814)));
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA) == initial);
        assert(read64(machine, DATA_PA + 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
    }
}

static void verify_split_memory_inc_dec(SkrX64RunMode mode, unsigned locked) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 4;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF | 1;
    write64(machine, leaf_address(DATA_VA), first);
    assert(skr_machine_write_le(machine, first_slot, 4, 0) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, USER_DATA_PA, 4, UINT32_C(0x80000000)) == SKR_MACHINE_OK);
    const uint64_t dec_rip = CODE_VA + (locked ? LOCK_DEC_QWORD : DEC_MEMORY_QWORD);
    const uint64_t inc_rip = CODE_VA + (locked ? LOCK_INC_QWORD : INC_MEMORY_QWORD);
    SkrX64SystemState state = initial_state(0, dec_rip);
    state.registers[3] = USER_DATA_VA - 4;
    const SkrX64SystemState before = state;

    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == before.defined_flags);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot - 4) == UINT32_C(0xa5a5a5a5));
        assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a80000000));
    }

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == dec_rip + 3 + locked);
    assert(result.memory_address == USER_DATA_VA - 4 && result.memory_width == 8);
    assert(state.rflags == (flags_base | UINT64_C(0x814)) && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, first_slot - 4) == UINT64_C(0xffffffffa5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a7fffffff));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state.rip = inc_rip;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == inc_rip + 3 + locked);
    assert(state.rflags == (flags_base | UINT64_C(0x894)) && state.defined_flags == before.defined_flags);
    assert(read64(machine, first_slot - 4) == UINT32_C(0xa5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a80000000));
}

static void verify_memory_inc_dec_aliases(SkrX64RunMode mode, unsigned locked) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t leaf_page = TABLE_PA + 3 * PAGE_SIZE;
    const uint64_t alias_leaf = leaf_page | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t leaf_address_pa = leaf_address(NX_VA);
    const uint64_t inc_rip = CODE_VA + (locked ? LOCK_INC_QWORD : INC_MEMORY_QWORD);
    write64(machine, leaf_address_pa, alias_leaf);
    SkrX64SystemState state = initial_state(0, inc_rip);
    state.registers[3] = NX_VA + (leaf_address_pa - leaf_page);
    SkrX64RunResult result;

    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == inc_rip + 3 + locked && result.memory_width == 8);
    assert(read64(machine, leaf_address_pa) == ((alias_leaf | PTE_ACCESSED | PTE_DIRTY) + 1));
    assert(state.rflags & 1);

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_and_mmio_read, observe_and_mmio_write) ==
           SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), mmio_leaf);
    state = initial_state(0, CODE_VA + (locked ? LOCK_DEC_QWORD : DEC_MEMORY_QWORD));
    const SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
    assert(result.memory_address == DATA_VA + DATA_OFFSET && !result.instructions);
    assert(!result.mmio_accesses && !calls && read64(machine, leaf_address(DATA_VA)) == mmio_leaf);
    assert(state.rip == before.rip && state.rflags == before.rflags);
    assert(state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
}

static void verify_locked_memory_inc_dec(SkrX64RunMode mode) {
    const uint64_t pointer = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t value = UINT64_C(0xff80492a7fffffff);
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t carry = UINT64_C(1) << USIR_FLAG_CARRY;
    const struct { unsigned incoming, defined; } carry_cases[] = {{0, 1}, {1, 1}, {1, 0}};
    const unsigned offsets[] = {LOCK_INC_DWORD, LOCK_DEC_DWORD};
    const uint64_t expected_values[] = {UINT64_C(0xff80492a80000000), value};
    const uint64_t expected_flags[] = {UINT64_C(0x894), UINT64_C(0x814)};

    for (size_t sample = 0; sample < sizeof carry_cases / sizeof carry_cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, value);
        SkrX64SystemState state = initial_state(0, CODE_VA + LOCK_INC_DWORD);
        state.registers[3] = pointer - 0x58;
        state.rflags = flags_base | carry_cases[sample].incoming;
        if (!carry_cases[sample].defined) state.defined_flags &= ~carry;
        const SkrX64SystemState before = state;
        const unsigned visible_carry = carry_cases[sample].incoming & carry_cases[sample].defined;

        for (size_t step = 0; step < sizeof offsets / sizeof offsets[0]; ++step) {
            const uint64_t rip = CODE_VA + offsets[step];
            state.rip = rip;
            SkrX64RunResult result;
            assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + 4);
            assert(result.memory_address == pointer && result.memory_width == 4);
            assert(state.rflags == (flags_base | visible_carry | expected_flags[step]));
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read64(machine, DATA_PA + DATA_OFFSET) == expected_values[step]);
            assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
        }
    }

    static const uint8_t rejected[][5] = {
        {0xf0, 0xff, 0xc3},              /* register INC */
        {0xf0, 0x48, 0xff, 0xcb},        /* register DEC */
        {0xf0, 0xff, 0x13},              /* memory CALL */
        {0xf0, 0xff, 0x23},              /* memory JMP */
        {0xf0, 0xff, 0x33},              /* memory PUSH */
        {0xf0, 0x66, 0xff, 0x03},        /* word INC */
        {0xf0, 0x64, 0xff, 0x03},        /* FS override */
        {0xf0, 0x66, 0x0f, 0xb1, 0x13}  /* word CMPXCHG */
    };
    Fixture fixture;
    init_fixture(&fixture);
    write64(&fixture.machine, leaf_address(DATA_VA), leaf);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + LOCK_INC_DWORD, rejected[sample], sizeof rejected[sample]);
        const uint64_t rip = CODE_VA + LOCK_INC_DWORD;
        SkrX64SystemState state = initial_state(0, rip);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == INITIAL_DATA);
        assert(read64(&fixture.machine, leaf_address(DATA_VA)) == leaf);
    }

    verify_split_memory_inc_dec(mode, 1);
    verify_memory_inc_dec_aliases(mode, 1);
}

static void verify_gs_byte_cmpxchg(SkrX64RunMode mode) {
    for (unsigned kind = 0; kind < 4; ++kind) {
        Fixture fixture;
        init_fixture(&fixture);
        uint8_t cl[] = {0x65, 0x0f, 0xb0, 0x0f}; /* cmpxchg gs:[rdi],cl */
        uint8_t ah[] = {0x65, 0x0f, 0xb0, 0x27}; /* cmpxchg gs:[rdi],ah */
        uint8_t r9[] = {0x65, 0x44, 0x0f, 0xb0, 0x0f}; /* cmpxchg gs:[rdi],r9b */
        const uint8_t *code = kind == 2 ? ah : kind == 3 ? r9 : cl;
        const size_t length = kind == 3 ? sizeof r9 : sizeof cl;
        memcpy(fixture.control, code, length);
        write64(&fixture.machine, leaf_address(DATA_VA), DATA_PA | PTE_PRESENT | PTE_WRITE);
        const uint64_t memory = UINT64_C(0x1966345895f2aa01);
        write64(&fixture.machine, DATA_PA + DATA_OFFSET, memory);

        SkrX64SystemState state = initial_state(0, CODE_VA);
        state.segment_bases.gs = DATA_VA;
        state.registers[7] = DATA_OFFSET;
        state.registers[1] = 0x71;
        state.registers[9] = 0xa9;
        state.registers[0] = UINT64_C(0x8b4a79123712e901) - (kind == 1);
        const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
        SkrX64RunResult result;
        const SkrX64RunStatus status = run(&fixture, &prepared, &state, 1, mode, &result);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED)
            fprintf(stderr, "GS byte CMPXCHG case %u: %s (native=%u ir=%u)\n",
                    kind, skr_x64_run_status_name(status), (unsigned)result.native_status,
                    (unsigned)result.ir_status);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + length);
        assert(result.memory_address == DATA_VA + DATA_OFFSET && result.memory_width == 1);
        assert(state.registers[0] == UINT64_C(0x8b4a79123712e901));
        assert(state.registers[1] == 0x71 && state.registers[7] == DATA_OFFSET && state.registers[9] == 0xa9);
        assert(state.rflags == (flags_base | (kind == 1 ? 0x95u : 0x44u)));
        const uint64_t byte = kind == 0 ? 0x71 : kind == 1 ? 1 : kind == 2 ? 0xe9 : 0xa9;
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == ((memory & ~UINT64_C(0xff)) | byte));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }
    puts("AMD64 System GS byte CMPXCHG, lanes and flags: PASS");
}

static void verify_gs_qword_cmpxchg(SkrX64RunMode mode) {
    const uint8_t exact[] = {0x65, 0x48, 0x0f, 0xb1, 0x35, 0xa2, 0x7e, 0xbd, 0x7e};
    const uint64_t rip = CODE_VA + OR_BYTE_MEMORY;
    const uint64_t offset = rip + sizeof exact + UINT64_C(0x7ebd7ea2);
    const uint64_t addr = DATA_VA + DATA_OFFSET, slot = DATA_PA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t canary = UINT64_C(0x1122334455667788);
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct { uint64_t acc, prior, flags; } cases[] = {
        {UINT64_C(0xfedcba9876543210), UINT64_C(0xfedcba9876543210), 0x44u},
        {UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000000), 0x885u},
        {0, 1, 0x95u},
        /* Independent x86-64 CMPXCHGQ flag oracles: reverse signed overflow,
           odd parity, cross-dword borrow and a full-width sign bit. */
        {UINT64_C(0x8000000000000000), 1, 0x814u},
        {2, 1, 0},
        {UINT64_C(0x100000000), 1, 0x14u},
        {UINT64_C(0x8000000000000001), 1, 0x84u}
    };
    Fixture f;
    init_fixture(&f);
    SkrMachine *m = &f.machine;
    memcpy(f.control + OR_BYTE_MEMORY, exact, sizeof exact);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        write64(m, leaf_address(DATA_VA), leaf);
        write64(m, slot, cases[i].prior);
        write64(m, slot + 8, canary);
        SkrX64SystemState initial = initial_state(0, rip);
        initial.segment_bases.gs = addr - offset;
        initial.registers[0] = cases[i].acc;
        initial.registers[6] = STORED_DATA;
        uint64_t expected[16];
        memcpy(expected, initial.registers, sizeof expected);
        expected[0] = cases[i].prior;
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + sizeof exact &&
               result.memory_address == addr && result.memory_width == 8);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(state.rflags == (flags_base | cases[i].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(m, slot) == (i ? cases[i].prior : STORED_DATA) && read64(m, slot + 8) == canary);
        assert(read64(m, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint64_t split = USER_DATA_VA - 4, lo = DATA_PA + PAGE_SIZE - 8;
    const uint64_t lo_prior = UINT64_C(0x76543211a5a5a5a5), hi_prior = UINT64_C(0x5a5a5a5afedcba98);
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    write64(m, leaf_address(DATA_VA), leaf);
    write64(m, leaf_address(USER_DATA_VA), second);
    write64(m, lo, lo_prior);
    write64(m, USER_DATA_PA, hi_prior);
    SkrX64SystemState initial = initial_state(0, rip);
    initial.segment_bases.gs = split - offset;
    initial.registers[0] = UINT64_C(0xfedcba9876543210); /* mismatch must preflight a write */
    initial.registers[6] = STORED_DATA;
    SkrX64SystemState state = initial;
    assert(verify_page_fault(&f, &state, USER_DATA_VA, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE,
                             mode) == 8);
    assert(read64(m, lo) == lo_prior && read64(m, USER_DATA_PA) == hi_prior);
    assert(read64(m, leaf_address(DATA_VA)) == leaf &&
           read64(m, leaf_address(USER_DATA_VA)) == second);
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(m, mmio, PAGE_SIZE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(m, leaf_address(USER_DATA_VA), mmio_leaf);
    state = initial;
    SkrX64RunResult result;
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == USER_DATA_VA &&
           result.memory_width == 8 && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == rip && state.rflags == initial.rflags &&
           state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read64(m, lo) == lo_prior && read64(m, USER_DATA_PA) == hi_prior);
    assert(read64(m, leaf_address(DATA_VA)) == leaf &&
           read64(m, leaf_address(USER_DATA_VA)) == mmio_leaf);

    write64(m, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    state = initial;
    state.registers[0] = UINT64_C(0xfedcba9876543211);
    assert(run(&f, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.memory_address == split && result.memory_width == 8);
    assert(state.registers[0] == UINT64_C(0xfedcba9876543211));
    assert(read64(m, lo) == ((STORED_DATA << 32) | (lo_prior & UINT64_C(0xffffffff))));
    assert(read64(m, USER_DATA_PA) == ((hi_prior & UINT64_C(0xffffffff00000000)) | (STORED_DATA >> 32)));
    assert(read64(m, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY) &&
           read64(m, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    puts("AMD64 System GS RIP-relative qword CMPXCHG, exact replay and fault preflight: PASS");
}

static void verify_locked_cmpxchg_memory(SkrX64RunMode mode) {
    const uint64_t pointer = DATA_VA + DATA_OFFSET;
    const uint64_t other = USER_DATA_VA + DATA_OFFSET;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct {
        unsigned offset;
        uint64_t accumulator, prior, next_accumulator, stored, flags;
    } cases[] = {
        {LOCK_CMPXCHG, 0, 0, 0, STORED_DATA, 0x44},
        {LOCK_CMPXCHG, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000000),
                       UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), 0x885},
        {LOCK_CMPXCHG_ACCUMULATOR, pointer, other, other, other, 0x85},
        {LOCK_CMPXCHG_ACCUMULATOR, pointer, pointer, pointer, pointer, 0x44},
        {LOCK_CMPXCHG_SOURCE_POINTER, 1, 1, 1, pointer, 0x44}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, cases[sample].prior);
        const uint64_t rip = CODE_VA + cases[sample].offset;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = cases[sample].accumulator;
        state.registers[11] = pointer;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[0] = cases[sample].next_accumulator;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + 5);
        assert(result.memory_address == pointer && result.memory_width == 8);
        assert(state.rflags == (flags_base | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == cases[sample].stored);
        assert(read64(machine, USER_DATA_PA + DATA_OFFSET) == INITIAL_DATA);
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    Fixture fixture;
    init_fixture(&fixture);
    fixture.control[LOCK_CMPXCHG + 4] = 0xd3; /* LOCK with a register destination. */
    SkrX64SystemState state = initial_state(0, CODE_VA + LOCK_CMPXCHG);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == CODE_VA + LOCK_CMPXCHG);
}

static void verify_locked_cmpxchg_dword_memory(SkrX64RunMode mode) {
    const uint64_t pointer = DATA_VA + DATA_OFFSET;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const uint64_t upper = UINT64_C(0xffeeddcc00000000);
    const uint64_t sentinel = UINT64_C(0x1122334400000000);
    const uint32_t aliased_low = (uint32_t)pointer + PAGE_SIZE;
    const struct {
        unsigned offset, length;
        uint64_t accumulator, source, next_accumulator;
        uint32_t prior, stored;
        uint64_t flags;
    } cases[] = {
        {LOCK_CMPXCHG_DWORD, 4, 0, 0xff, 0, 0, 0xff, 0x44}, /* Linux lock acquisition. */
        {LOCK_CMPXCHG_DWORD, 4, upper | 0x33, UINT64_C(0x8877665544556677), upper | 0x33,
                               0x33, 0x44556677, 0x44},
        {LOCK_CMPXCHG_DWORD, 4, upper | UINT32_C(0x7fffffff), STORED_DATA, UINT32_C(0x80000000),
                               UINT32_C(0x80000000), UINT32_C(0x80000000), 0x885},
        {LOCK_CMPXCHG_DWORD, 4, upper, STORED_DATA, 1, 1, 1, 0x95},
        {LOCK_CMPXCHG_DWORD_EXTENDED, 5, upper | 2, UINT64_C(0xaabbccddfed54321), upper | 2,
                                        2, UINT32_C(0xfed54321), 0x44},
        {LOCK_CMPXCHG_DWORD_ALIAS, 4, pointer, 0, aliased_low, aliased_low, aliased_low, 0x85}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, sentinel | cases[sample].prior);
        const uint64_t rip = CODE_VA + cases[sample].offset;
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[0] = cases[sample].accumulator;
        state.registers[2] = cases[sample].source;
        state.registers[7] = pointer;
        state.registers[10] = cases[sample].source;
        state.registers[15] = pointer;
        state.rflags = ALU_INITIAL_RFLAGS;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[0] = cases[sample].next_accumulator;
        SkrX64RunResult result;

        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(result.memory_address == pointer && result.memory_width == 4);
        assert(state.rflags == (flags_base | cases[sample].flags));
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == (sentinel | cases[sample].stored));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    Fixture fixture;
    init_fixture(&fixture);
    fixture.control[LOCK_CMPXCHG_DWORD + 3] = 0xd7; /* LOCK with a register destination. */
    SkrX64SystemState state = initial_state(0, CODE_VA + LOCK_CMPXCHG_DWORD);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.stop_opcode == 0xf0 && state.rip == CODE_VA + LOCK_CMPXCHG_DWORD);
}

static void verify_locked_cmpxchg_dword_split(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0x0000a5a5a5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5a5a5a8000);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t rip = CODE_VA + LOCK_CMPXCHG_DWORD;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    write64(machine, leaf_address(DATA_VA), first);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = UINT64_C(0xcfd137a97fffffff);
    state.registers[2] = UINT64_C(0x11aaf1b2c70854e9);
    state.registers[7] = USER_DATA_VA - 2;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t fault = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, fault, mode) == 4);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 4);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 4 && state.registers[0] == UINT32_C(0x80000000));
    assert(state.rflags == (flags_base | UINT64_C(0x885)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state.rip = rip;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 4 && state.registers[0] == UINT32_C(0x80000000));
    assert(state.rflags == (flags_base | UINT64_C(0x44)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot) == UINT64_C(0x54e9a5a5a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a5a5ac708));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_locked_memory_xadd(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x50;
    const uint64_t rip = CODE_VA + offset;
    const uint64_t address = DATA_VA + DATA_OFFSET;
    const uint64_t leaf = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    const struct {
        uint8_t bytes[5];
        unsigned length, width, base, source;
        uint64_t input, prior, output, replaced, flags;
    } cases[] = {
        {{0xf0, 0x48, 0x0f, 0xc1, 0x07}, 5, 8, 7, 0, UINT64_MAX, 1, 0, 1, 0x55}, /* Linux. */
        {{0xf0, 0x45, 0x0f, 0xc1, 0x17}, 5, 4, 15, 10, UINT64_C(0x8877665500000001),
         UINT64_C(0xaabbccdd7fffffff), UINT64_C(0xaabbccdd80000000), UINT32_C(0x7fffffff), 0x894},
        {{0xf0, 0x48, 0x0f, 0xc1, 0x00}, 5, 8, 0, 0, address, 1, address + 1, 1, 0x04}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        memcpy(fixture.control + offset, cases[sample].bytes, cases[sample].length);
        write64(machine, leaf_address(DATA_VA), leaf);
        write64(machine, DATA_PA + DATA_OFFSET, cases[sample].prior);
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[cases[sample].base] = address;
        state.registers[cases[sample].source] = cases[sample].input;
        state.rflags = ALU_INITIAL_RFLAGS;
        state.defined_flags = UINT64_C(1) << USIR_FLAG_DIRECTION;
        uint64_t expected[16];
        memcpy(expected, state.registers, sizeof expected);
        expected[cases[sample].source] = cases[sample].replaced;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        assert(result.memory_address == address && result.memory_width == cases[sample].width);
        assert(state.rflags == (fixed | cases[sample].flags) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(!memcmp(state.registers, expected, sizeof expected));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == cases[sample].output);
        assert(read64(machine, DATA_PA + DATA_OFFSET + 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
        assert(read64(machine, leaf_address(DATA_VA)) == (leaf | PTE_ACCESSED | PTE_DIRTY));
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
    }

    const uint8_t rejected[][6] = {
        {0xf0, 0x48, 0x0f, 0xc1, 0xc7},       /* LOCK register destination. */
        {0xf0, 0x66, 0x0f, 0xc1, 0x07},       /* Word memory destination. */
        {0xf0, 0x0f, 0xc0, 0x07},             /* Byte memory destination. */
        {0xf0, 0x64, 0x48, 0x0f, 0xc1, 0x07}, /* FS override. */
        {0x48, 0x0f, 0xc1, 0x07}              /* Unlocked XADD outside this profile. */
    };
    write64(machine, leaf_address(DATA_VA), leaf);
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        memcpy(fixture.control + offset, rejected[sample], sizeof rejected[sample]);
        SkrX64SystemState state = initial_state(0, rip);
        state.registers[7] = address;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.stop_opcode == rejected[sample][0] && state.rip == rip);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read64(machine, DATA_PA + DATA_OFFSET) == address + 1);
        assert(read64(machine, leaf_address(DATA_VA)) == leaf);
    }
}

static void verify_split_locked_memory_xadd(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const unsigned offset = BOOT_ENTRY_OFFSET + 0x50;
    const uint8_t bytes[] = {0xf0, 0x48, 0x0f, 0xc1, 0x07};
    memcpy(fixture.control + offset, bytes, sizeof bytes);
    const uint64_t rip = CODE_VA + offset;
    const uint64_t split = USER_DATA_VA - 4;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 8;
    const uint64_t first_value = UINT64_C(0x00000001a5a5a5a5);
    const uint64_t second_value = UINT64_C(0x5a5a5a5a00000000);
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    write64(machine, first_slot, first_value);
    write64(machine, USER_DATA_PA, second_value);
    write64(machine, leaf_address(DATA_VA), first);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[7] = split;
    state.registers[0] = UINT64_MAX;
    state.rflags = ALU_INITIAL_RFLAGS;
    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);
    }

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    SkrX64RunResult result;
    const SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
    assert(result.memory_address == USER_DATA_VA && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == first);
    assert(read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
    assert(read64(machine, first_slot) == first_value && read64(machine, USER_DATA_PA) == second_value);

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + sizeof bytes);
    assert(result.memory_address == split && result.memory_width == 8 && state.registers[0] == 1);
    assert(!memcmp(state.registers + 1, before.registers + 1, sizeof state.registers - sizeof(uint64_t)));
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    assert(state.rflags == (fixed | UINT64_C(0x55)) && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot) == UINT64_C(0x00000000a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == second_value);
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks == 1);
}

static void verify_locked_cmpxchg_split(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t first_slot = DATA_PA + PAGE_SIZE - 4;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    const uint64_t second = USER_DATA_PA | PTE_PRESENT;
    const uint64_t rip = CODE_VA + LOCK_CMPXCHG;
    const uint64_t flags_base = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF;
    write64(machine, leaf_address(DATA_VA), first);
    assert(skr_machine_write_le(machine, first_slot, 4, 1) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, USER_DATA_PA, 4, 0) == SKR_MACHINE_OK);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = 0;
    state.registers[3] = USER_DATA_VA - 4;

    for (unsigned present = 0; present <= 1; ++present) {
        const uint64_t denied = present ? second : 0;
        const uint32_t error = SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0);
        write64(machine, leaf_address(USER_DATA_VA), denied);
        /* Even a comparison that would fail requires a writable destination. */
        assert(verify_page_fault(&fixture, &state, USER_DATA_VA, error, mode) == 8);
        assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, leaf_address(USER_DATA_VA)) == denied);
        assert(read64(machine, first_slot - 4) == UINT64_C(0x00000001a5a5a5a5));
        assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a00000000));
    }

    write64(machine, leaf_address(USER_DATA_VA), second | PTE_WRITE);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 5 && state.registers[0] == 1);
    assert(state.rflags == (flags_base | UINT64_C(0x95)) &&
           state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read64(machine, first_slot - 4) == UINT64_C(0x00000001a5a5a5a5));
    assert(read64(machine, USER_DATA_PA) == UINT64_C(0x5a5a5a5a00000000));
    assert(read64(machine, leaf_address(DATA_VA)) == (first | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address(USER_DATA_VA)) == (second | PTE_WRITE | PTE_ACCESSED | PTE_DIRTY));

    state.rip = rip;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 5 && state.registers[0] == 1);
    assert(state.rflags == (flags_base | UINT64_C(0x44)));
    assert(read64(machine, first_slot - 4) == ((uint64_t)(uint32_t)STORED_DATA << 32 | UINT32_C(0xa5a5a5a5)));
    assert(read64(machine, USER_DATA_PA) == (UINT64_C(0x5a5a5a5a00000000) | (STORED_DATA >> 32)));
}

static void verify_locked_cmpxchg_alias_and_mmio(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t leaf_page = TABLE_PA + 3 * PAGE_SIZE;
    const uint64_t alias_leaf = leaf_page | PTE_PRESENT | PTE_WRITE | PTE_NX;
    const uint64_t leaf_address_pa = leaf_address(NX_VA);
    const uint64_t rip = CODE_VA + LOCK_CMPXCHG;
    write64(machine, leaf_address_pa, alias_leaf);
    SkrX64SystemState state = initial_state(0, rip);
    state.registers[0] = alias_leaf | PTE_ACCESSED | PTE_DIRTY;
    state.registers[2] = alias_leaf & ~PTE_PRESENT;
    state.registers[3] = NX_VA + (leaf_address_pa - leaf_page);
    SkrX64RunResult result;

    /* Compare sees pending A/D on its own PTE, then the explicit store replaces them. */
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 5 && (state.rflags & UINT64_C(0x40)));
    assert(state.registers[0] == (alias_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read64(machine, leaf_address_pa) == (alias_leaf & ~PTE_PRESENT));

    unsigned calls = 0;
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t mmio_leaf = mmio | PTE_PRESENT | PTE_WRITE;
    const uint64_t first = DATA_PA | PTE_PRESENT | PTE_WRITE;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) ==
           SKR_MACHINE_OK);
    write64(machine, leaf_address(DATA_VA), first);
    write64(machine, leaf_address(USER_DATA_VA), mmio_leaf);
    for (unsigned split = 0; split <= 1; ++split) {
        state = initial_state(0, rip);
        state.registers[3] = USER_DATA_VA - split * 4;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_width == 8);
        assert(result.memory_address == USER_DATA_VA && !result.instructions);
        assert(!result.mmio_accesses && !calls && read64(machine, leaf_address(USER_DATA_VA)) == mmio_leaf);
        assert(read64(machine, leaf_address(DATA_VA)) == first);
        assert(read64(machine, DATA_PA + PAGE_SIZE - 8) == UINT64_C(0xa5a5a5a5a5a5a5a5));
        assert(state.rip == before.rip && state.rflags == before.rflags);
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }
}


static void verify_gs_byte_cmpxchg_faults(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint8_t code[] = {0x65, 0x0f, 0xb0, 0x0f};
    memcpy(fixture.control, code, sizeof code);
    const uint64_t leaf = leaf_address(DATA_VA);
    const uint64_t mmio = UINT64_C(0x860000000);
    const uint64_t memory = UINT64_C(0x1966345895f2aa01);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, mmio, PAGE_SIZE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE, &calls,
                               observe_and_mmio_read, observe_and_mmio_write) ==
           SKR_MACHINE_OK);
    write64(&fixture.machine, DATA_PA + DATA_OFFSET, memory);
    SkrX64SystemState initial = initial_state(0, CODE_VA);
    initial.segment_bases.gs = DATA_VA;
    initial.registers[7] = DATA_OFFSET;
    initial.registers[1] = 0x71;
    initial.registers[0] = UINT64_C(0x8b4a79123712e900); /* mismatch still requires write */
    const uint64_t denied[] = {0, DATA_PA | PTE_PRESENT,
                                mmio | PTE_PRESENT | PTE_WRITE};
    for (size_t n = 0; n < sizeof denied / sizeof denied[0]; ++n) {
        SkrX64SystemState state = initial;
        SkrX64RunResult result;
        write64(&fixture.machine, leaf, denied[n]);
        assert(run(&fixture, &prepared, &state, 1, mode, &result) ==
               (n == 2 ? SKR_X64_RUN_MEMORY_FAULT : SKR_X64_RUN_INTERRUPT_FAULT));
        if (n == 2) {
            assert(result.memory_status == SKR_MACHINE_NOT_RAM);
        } else {
            assert(state.cr2 == DATA_VA + DATA_OFFSET);
            assert(result.mmu.page_fault_error ==
                   (SKR_X64_MMU_PF_WRITE | (n ? SKR_X64_MMU_PF_PRESENT : 0)));
        }
        assert(result.memory_address == DATA_VA + DATA_OFFSET && result.memory_width == 1);
        assert(!result.instructions && !result.mmio_accesses && !calls);
        assert(state.rip == initial.rip && state.rflags == initial.rflags);
        assert(state.defined_flags == initial.defined_flags);
        assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
        assert(read64(&fixture.machine, leaf) == denied[n]);
        assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == memory);
    }
    write64(&fixture.machine, leaf, DATA_PA | PTE_PRESENT | PTE_WRITE);
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &initial, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(initial.registers[0] == UINT64_C(0x8b4a79123712e901));
    assert(read64(&fixture.machine, DATA_PA + DATA_OFFSET) == memory && !calls);
    puts("AMD64 System GS byte CMPXCHG, transactional faults and RAM-only retry: PASS");
}

static void verify_guest_nxe(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t nx_leaf = NX_PA | PTE_PRESENT | PTE_NX;
    SkrX64SystemState state = initial_state(0, NX_VA);
    SkrX64RunResult result;

    verify_page_fault(&fixture, &state, NX_VA,
                      SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION, mode);
    assert(state.mmu_controls_loaded && state.nx_enabled && state.write_protect);
    assert(read64(machine, leaf_address(NX_VA)) == nx_leaf);

    state.rip = CODE_VA + EFER_FIRST_READ;
    set_efer_operand(&state, 0);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + EFER_WRITE);
    assert(state.registers[0] == (EFER_BASE | SKR_X64_EFER_NXE) && !state.registers[2]);

    set_efer_operand(&state, EFER_BASE);
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + EFER_SECOND_READ);
    assert(!state.nx_enabled && state.write_protect && state.syscall.sce);

    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CPUID_OFFSET);
    assert(state.registers[0] == EFER_BASE && !state.registers[2] && !state.nx_enabled);
    state.registers[0] = UINT32_C(0x80000001);
    state.registers[1] = 0;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && (state.registers[2] & CPUID_NX) && !state.nx_enabled);

    state.rip = NX_VA;
    verify_page_fault(&fixture, &state, NX_VA,
                      SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_RESERVED, mode);
    assert(!state.nx_enabled && read64(machine, leaf_address(NX_VA)) == nx_leaf);

    state.rip = CODE_VA + EFER_WRITE;
    set_efer_operand(&state, EFER_BASE | SKR_X64_EFER_NXE);
    assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CPUID_OFFSET);
    assert(state.nx_enabled && state.write_protect && state.syscall.sce);
    assert(state.registers[0] == (EFER_BASE | SKR_X64_EFER_NXE) && !state.registers[2]);

    write64(machine, leaf_address(NX_VA), nx_leaf & ~PTE_NX);
    state.rip = NX_VA;
    assert(run(&fixture, &prepared, &state, 4, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.exception_entries && state.halted);
    assert(state.rip == NX_VA + sizeof target_code && state.registers[0] == CODE_MARK);
    assert(read64(machine, leaf_address(NX_VA)) == (NX_PA | PTE_PRESENT | PTE_ACCESSED));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_invalid_controls(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64RunResult result;
    SkrX64SystemState state = initial_state(0, CODE_VA + CR0_WRITE_OFFSET);
    const uint64_t invalid_cr0[] = {CR0_BASE | (UINT64_C(1) << 30), CR0_BASE & ~SKR_X64_CR0_PG};
    for (size_t index = 0; index < sizeof invalid_cr0 / sizeof invalid_cr0[0]; ++index) {
        state.registers[0] = invalid_cr0[index];
        SkrX64SystemState before = state;
        assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && result.mmu_status == SKR_X64_MMU_INVALID_CONFIG);
        assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
        assert(state.write_protect && state.nx_enabled);
        assert(state.defined_flags == before.defined_flags);
        assert(!memcmp(before.registers, state.registers, sizeof before.registers));
    }

    state.rip = CODE_VA + EFER_WRITE;
    set_efer_operand(&state, SKR_X64_EFER_LMA); /* A rejected LME change leaves SCE and NXE set. */
    SkrX64SystemState before = state;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
    assert(!result.instructions && result.syscall_status == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
    assert(state.syscall.sce && state.nx_enabled && state.write_protect);
    assert(!memcmp(before.registers, state.registers, sizeof before.registers));

    SkrX64MmuConfig no_nx = prepared;
    no_nx.nx_enabled = 0;
    no_nx.write_protect = 0;
    state = initial_state(0, CODE_VA);
    assert(run(&fixture, &no_nx, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[8] == CR0_BASE);
    assert(state.mmu_controls_loaded && !state.nx_enabled && !state.write_protect);
    state.rip = CODE_VA + EFER_WRITE;
    set_efer_operand(&state, EFER_BASE | SKR_X64_EFER_NXE);
    before = state;
    assert(run(&fixture, &no_nx, &state, 1, mode, &result) == SKR_X64_RUN_SYSCALL_FAULT);
    assert(!result.instructions && result.syscall_status == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(state.rip == before.rip && state.rflags == before.rflags && state.cr2 == before.cr2);
    assert(state.syscall.sce && !state.nx_enabled && !state.write_protect);
    assert(!memcmp(before.registers, state.registers, sizeof before.registers));
}

static void verify_linux_boot_entry(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    assert(skr_machine_map_ram(machine, CODE_VA, fixture.control, sizeof fixture.control,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    memset(fixture.data, 0, sizeof fixture.data); /* synthetic boot parameters */
    assert(skr_machine_map_ram(machine, DATA_VA, fixture.data, sizeof fixture.data,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(machine, leaf_address(CODE_VA), CODE_VA | PTE_PRESENT);
    write64(machine, leaf_address(DATA_VA), DATA_VA | PTE_PRESENT | PTE_WRITE);
    write64(machine, GDT_PA + BOOT_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + BOOT_DS, STACK_DESCRIPTOR);

    const uint64_t entry = CODE_VA + BOOT_ENTRY_OFFSET;
    SkrX64SystemState state = initial_state(0, entry);
    state.cs = BOOT_CS;
    state.ss = BOOT_DS;
    state.registers[6] = DATA_VA;
    state.rflags = (state.rflags & ~SKR_X64_INTERRUPT_RFLAGS_IF) | RFLAGS_DF;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &prepared, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == entry + 1);
    assert(result.native_blocks == (size_t)(mode == SKR_X64_RUN_NATIVE));
    assert(state.rflags == (before.rflags & ~RFLAGS_DF) && state.defined_flags == before.defined_flags);
    assert(state.registers[6] == DATA_VA);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.cs == BOOT_CS && state.ss == BOOT_DS && !state.halted);

    assert(run(&fixture, &prepared, &state, 2, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && state.rip == entry + 3 && state.halted);
    assert(state.rflags == (before.rflags & ~RFLAGS_DF) && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read64(machine, leaf_address(DATA_VA)) == (DATA_VA | PTE_PRESENT | PTE_WRITE));
}

static void verify_cr4_dispatch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuConfig seeded = prepared;
    seeded.cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PGE;
    SkrX64SystemState state = initial_state(0, CODE_VA + CR4_READ);
    state.registers[9] = SKR_X64_CR4_PAE;
    SkrX64RunResult result;

    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(state.cr4_loaded && state.cr4 == seeded.cr4 && state.registers[8] == seeded.cr4);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR4_WRITE);
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(state.rflags == (INITIAL_RFLAGS & ~UINT64_C(0x41)));

    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR4_READ_RSP);
    assert(seeded.cr4 == (SKR_X64_CR4_PAE | SKR_X64_CR4_PGE) && state.cr4 == SKR_X64_CR4_PAE);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.registers[4] == SKR_X64_CR4_PAE);

    const uint64_t rejected[] = {0, SKR_X64_CR4_PGE, SKR_X64_CR4_PSE, UINT64_C(0x1060),
                                 SKR_X64_CR4_PAE | (UINT64_C(1) << 17)};
    for (size_t sample = 0; sample < sizeof rejected / sizeof rejected[0]; ++sample) {
        state = initial_state(0, CODE_VA + CR4_WRITE);
        state.registers[9] = rejected[sample];
        const SkrX64SystemState before = state;
        assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(result.mmu_status == SKR_X64_MMU_INVALID_CONFIG && !result.instructions);
        assert(state.rip == before.rip && state.cr4 == seeded.cr4);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }

    const unsigned privileged[] = {CR4_READ, CR4_WRITE};
    for (size_t sample = 0; sample < sizeof privileged / sizeof privileged[0]; ++sample) {
        state = initial_state(3, CODE_VA + privileged[sample]);
        const SkrX64SystemState before = state;
        assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_PRIVILEGE_FAULT);
        assert(!result.instructions && state.rip == before.rip && state.cr4 == seeded.cr4);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }

    state = initial_state(0, CODE_VA + CR4_READ);
    state.cr4_loaded = 1;
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
    assert(result.mmu_status == SKR_X64_MMU_INVALID_CONFIG && !result.instructions && state.cr4 == 0);
    state.cr4_loaded = 2;
    state.cr4 = SKR_X64_CR4_PAE;
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_INVALID_ARGUMENT);
}

static void verify_cr4_pse_startup(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64MmuConfig seeded = prepared;
    seeded.cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PGE;
    const uint64_t expected = seeded.cr4 | SKR_X64_CR4_PSE;
    SkrX64SystemState state = initial_state(0, CODE_VA + CR4_LINUX_READ);
    SkrX64RunResult result;

    assert(run(&fixture, &seeded, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CR4_LINUX_WRITE);
    assert(state.registers[1] == expected && state.cr4_loaded && state.cr4 == seeded.cr4);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + CR4_LINUX_READBACK);
    assert(state.cr4 == expected && seeded.cr4 == (SKR_X64_CR4_PAE | SKR_X64_CR4_PGE));
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.cr4 == expected && state.registers[0] == expected);

    state = initial_state(0, CODE_VA + CR4_LINUX_READBACK);
    assert(run(&fixture, &seeded, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.cr4 == seeded.cr4 && state.registers[0] == seeded.cr4);
}

static void verify_all(SkrX64RunMode mode) {
    verify_write_protect(mode);
    verify_cr0_mp_am_startup(mode);
    verify_cr0_extra_flags_seed(mode);
    verify_user_cannot_bypass_write_protect(mode);
    verify_cs_padded_register_xor(mode);
    verify_byte_and_registers(mode);
    verify_system_legacy_byte_add(mode);
    verify_system_qword_btr_immediate(mode);
    verify_system_qword_bts_register(mode);
    verify_system_qword_rol_cl(mode);
    verify_word_register_and_imm8(mode);
    verify_byte_and_ram(mode);
    verify_system_word_move_immediate(mode);
    verify_byte_shr_one_ram(mode);
    verify_byte_and_mmio(mode);
    verify_register_xor_memory(mode);
    verify_register_byte_and_memory(mode);
    verify_memory_byte_register_or(mode);
    verify_memory_byte_immediate_xor(mode);
    verify_memory_byte_immediate_add(mode);
    verify_memory_flat_dword_or(mode);
    verify_memory_rex_dword_or(mode);
    verify_memory_qword_register_logic(mode, 0);
    verify_memory_qword_register_logic(mode, 1);
    verify_locked_memory_byte_or(mode);
    verify_memory_bit_test(mode);
    verify_memory_bit_immediate_set(mode);
    verify_memory_bit_set(mode);
    verify_memory_setcc(mode);
    verify_split_word_sbb(mode);
    verify_rip_relative_immediate_add_sub(mode);
    verify_rip_relative_memory_and_immediate_dword(mode);
    verify_split_memory_and_immediate_dword(mode);
    verify_word_memory_register_add(mode);
    verify_split_word_memory_register_add(mode);
    verify_locked_memory_add_immediate(mode);
    verify_locked_qword_add_imm8(mode);
    verify_unlocked_qword_add_imm32(mode);
    verify_rip_word_and_imm16(mode);
    verify_locked_memory_register_add(mode);
    verify_split_locked_memory_register_add(mode);
    verify_register_adc_immediate_dword(mode);
    verify_memory_adc_immediate_dword(mode);
    verify_accumulator_al_or_immediate(mode);
    verify_register_bit_scan(mode);
    verify_memory_dword_bsr(mode);
    verify_rip_relative_memory_inc_dec(mode);
    verify_split_memory_inc_dec(mode, 0);
    verify_memory_inc_dec_aliases(mode, 0);
    verify_locked_memory_inc_dec(mode);
    verify_locked_cmpxchg_memory(mode);
    verify_gs_byte_cmpxchg(mode);
    verify_gs_qword_cmpxchg(mode);
    verify_gs_byte_cmpxchg_faults(mode);
    verify_locked_cmpxchg_dword_memory(mode);
    verify_locked_cmpxchg_dword_split(mode);
    verify_locked_memory_xadd(mode);
    verify_split_locked_memory_xadd(mode);
    verify_locked_cmpxchg_split(mode);
    verify_locked_cmpxchg_alias_and_mmio(mode);
    verify_guest_nxe(mode);
    verify_invalid_controls(mode);
    verify_linux_boot_entry(mode);
    verify_cr4_dispatch(mode);
    verify_cr4_pse_startup(mode);
}

int main(void) {
    verify_all(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest CR0.WP and EFER.NXE: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_all(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest CR0.WP and EFER.NXE: PASS");
    }
    puts("AMD64 kernel entry +0x200 CLD/CLI/HLT: PASS");
    puts("AMD64 System CR0.MP/AM Linux write, readback and persistence: PASS");
    puts("AMD64 System CR4 readback, persistence and precise rejections: PASS");
    puts("AMD64 CS-prefixed register XOR, instruction length and split fetch: PASS");
    puts("AMD64 byte AND immediate, precise RAM RMW and MMIO suppression: PASS");
    puts("AMD64 byte SHR by one, flags and checked single-byte write: PASS");
    puts("AMD64 System MOV imm16: all 16 lanes and flags preserved: PASS");
    puts("AMD64 System RIP-relative word AND: split RAM and precise refusal: PASS");
    puts("AMD64 System legacy byte ADD: 256 register/flags cases: PASS");
    puts("AMD64 System qword BTR immediate: 320 bit/flags cases: PASS");
    puts("AMD64 System qword BTS register: 320 bit/flags cases and alias: PASS");
    puts("AMD64 System qword ROL CL: 3072 bit/flag cases and alias: PASS");
    puts("AMD64 System flat dword OR: split RAM, precise faults and no MMIO: PASS");
    puts("AMD64 System REX dword OR: B/R/X selectors, pinned R12 form and checked split RAM: PASS");
    puts("AMD64 System LOCK ADD qword imm8: sign extension, checked split RAM and no MMIO: PASS");
    puts("AMD64 byte AND from read-only RAM, flags and partial register preservation: PASS");
    puts("AMD64 register XOR from checked read-only RAM, flags and precise faults: PASS");
    puts("AMD64 byte register OR, precise RAM RMW and MMIO suppression: PASS");
    puts("AMD64 byte memory immediate XOR, exact RAM write, flags and faults: PASS");
    puts("AMD64 byte memory immediate ADD, exact RAM write and arithmetic flags: PASS");
    puts("AMD64 OR/AND qword register to RAM, flags and precise split writes: PASS");
    puts("AMD64 serialized LOCK OR byte immediate, precise RAM RMW and flags: PASS");
    puts("AMD64 checked RAM BT bit-string offsets, flags and split read faults: PASS");
    puts("AMD64 checked RAM BTS without LOCK, signed offsets and split write faults: PASS");
    puts("AMD64 immediate qword RAM BTS, modulo bit offset and precise split writes: PASS");
    puts("AMD64 checked RAM SETcc predicates, write-only backing and precise faults: PASS");
    puts("AMD64 split-page word SBB and precise write rejection: PASS");
    puts("AMD64 RIP-relative immediate RAM ADD/SUB and precise write rejection: PASS");
    puts("AMD64 dword immediate AND, RIP-relative addressing and precise writes: PASS");
    puts("AMD64 word register ADD to RAM, flags and precise split writes: PASS");
    puts("AMD64 serialized LOCK ADD register to dword/qword RAM, flags and split faults: PASS");
    puts("AMD64 serialized LOCK ADD imm8 to dword RAM, including no-op write: PASS");
    puts("AMD64 unlocked qword ADD imm32 sign extension, flags and checked RAM: PASS");
    puts("AMD64 dword register ADC immediate, carry input and arithmetic flags: PASS");
    puts("AMD64 memory dword ADC, carry validity and precise split writes: PASS");
    puts("AMD64 accumulator OR AL,imm8, partial register and logical flags: PASS");
    puts("AMD64 register BSF/BSR widths, BMI1-disabled F3 fallback and defined flags: PASS");
    puts("AMD64 dword BSR from checked read-only RAM and precise faults: PASS");
    puts("AMD64 memory INC/DEC carry, split writes, PTE aliases and MMIO: PASS");
    puts("AMD64 serialized LOCK INC/DEC, carry, split faults and MMIO: PASS");
    puts("AMD64 serialized LOCK CMPXCHG qword, flags, split faults and aliases: PASS");
    puts("AMD64 serialized LOCK CMPXCHG dword, RAX and exact split writes: PASS");
    puts("AMD64 serialized LOCK XADD memory, register exchange, flags and split faults: PASS");
    return 0;
}
