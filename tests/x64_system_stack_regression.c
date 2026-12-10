/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
#include "skrillex/pe64_image.h"
#include "skrillex/efi_pages.h"
#include "pe64_fixture.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE = 4096,
    PUSH_IMM8 = 0,
    CALL = 10,
    CALL_RETURN = 15,
    FAR_RETURN = 20,
    SUBROUTINE = 0x40,
    NEAR_RETURN = SUBROUTINE + 4,
    TARGET = 0x60,
    TARGET_END = TARGET + 10,
    PF_HANDLER = 0x80,
    PF_HANDLER_END = PF_HANDLER + 5,
    BACKWARD_CALL = 0x90,
    BACKWARD_RETURN = BACKWARD_CALL + 5,
    POP_R8 = 0x98,
    POP_RSP = POP_R8 + 2,
    MOVS_BYTE = 0xa0,
    MOVS_WORD = 0xa4,
    MOVS_DWORD = 0xa8,
    MOVS_QWORD = 0xac,
    REP_MOVS_BYTE = 0xb0,
    REP_MOVS_QWORD = 0xb4,
    REP_MOVS_WORD = 0xc0,
    REP_MOVS_DWORD = 0xc4,
    MOVS_FS = 0xb8,
    MOVS_GS = 0xbc,
    POPFQ = 0xc8,
    JMP_RAX = 0xcc,
    JMP_R11 = 0xd0,
    JMP_TARGET = 0xd8,
    STOS_BYTE = 0xdc,
    STOS_WORD = 0xe0,
    STOS_DWORD = 0xe4,
    STOS_QWORD = 0xe8,
    REP_STOS_BYTE = 0xec,
    REP_STOS_WORD = 0xf0,
    REP_STOS_DWORD = 0xf4,
    REP_STOS_QWORD = 0xf8,
    INDIRECT_CALL_REGISTER = 0x100,
    INDIRECT_CALL_STACK = 0x108,
    INDIRECT_CALL_OVERLAP = 0x110,
    INDIRECT_CALL_MEMORY = 0x118,
    INDIRECT_CALL_RIP = 0x120,
    LEAVE_QWORD = 0x128,
    LEAVE_WORD = 0x12c,
    PUSHFQ = 0x130,
    PUSHF = 0x134,
    IDIV_R12D = 0x138,
    IDIV_EAX = 0x13c,
    IDIV_EDX = 0x140,
    DE_HANDLER = 0x144,
    DE_IRETQ = DE_HANDLER + 6,
    INDIRECT_JUMP_RIP = 0x150,
    INDIRECT_JUMP_SIB = 0x158,
    INDIRECT_JUMP_BASE = 0x160,
    DIV_RDI = 0x168,
    DIV_RAX = 0x16c,
    DIV_RDX = 0x170,
    DIV_DE_HANDLER = 0x174,
    DIV_DE_IRETQ = DIV_DE_HANDLER + 5,
    DIV_R12 = 0x17c,
    DIV_R14D = 0x180,
    IMUL_RSI = 0x184,
    IMUL_RAX = 0x188,
    IMUL_RDX = 0x18c,
    IMUL_R14 = 0x190,
    MUL_RDX = 0x194,
    MUL_RAX = 0x198,
    MUL_R14 = 0x19c,
    IDIV_MEMORY = 0x1a0,
    EFI_CALL = 0x1b0,
    EFI_GET_MEMORY_MAP = 0x1c0,
    BOOT_CS = 8,
    BOOT_SS = 16,
    TARGET_CS = 24,
    USER_CS = 32,
    USER_SS = 40,
    GDT_LIMIT = USER_SS + 7,
    PF_VECTOR = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR,
    IDT_LIMIT = PF_VECTOR * 16 + 15,
    PF_FRAME_BYTES = 6 * 8
};

#define CODE_VA UINT64_C(0x0000306900000000)
#define STACK_VA0 (CODE_VA + PAGE)
#define STACK_VA1 (CODE_VA + 2 * PAGE)
#define STACK_GUARD (CODE_VA + 3 * PAGE)
#define GDT_VA0 (CODE_VA + 4 * PAGE)
#define GDT_VA1 (CODE_VA + 5 * PAGE)
#define GDT_BASE (GDT_VA1 - TARGET_CS)
#define IDT_VA (CODE_VA + 6 * PAGE)

#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x220000000)
#define STACK_PA0 UINT64_C(0x330000000)
#define STACK_PA1 UINT64_C(0x480000000)
#define GDT_PA0 UINT64_C(0x550000000)
#define GDT_PA1 UINT64_C(0x660000000)
#define IDT_PA UINT64_C(0x770000000)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
#define STACK_LEAF (PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX)
#define GDT_LEAF (PTE_PRESENT | PTE_WRITE | PTE_NX)
#define CODE_DESC UINT64_C(0x00af9a000000ffff)
#define DATA_DESC UINT64_C(0x00cf92000000ffff)
#define DESC_ACCESSED (UINT64_C(1) << 40)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define SELECTOR_WORD (UINT64_C(0x9ba687e105f40000) | TARGET_CS)
#define PUSHED_REGISTER UINT64_C(0x196be22f45fd007c)
#define SENTINEL UINT64_C(0xa5a5a5a5a5a5a5a5)
#define RFLAGS_DF (UINT64_C(1) << 10)
#define RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | UINT64_C(0x441))

static const uint8_t guest_code[] = {
    [PUSH_IMM8] = 0x6a, 0x80,                       /* push -128 */
    0x68, 0, 0, 0, 0x80,                            /* push sign-extended 0x80000000 */
    0x41, 0x50,                                     /* push r8 */
    0x54,                                           /* push rsp */
    [CALL] = 0xe8, SUBROUTINE - CALL_RETURN, 0, 0, 0, /* call subroutine */
    [CALL_RETURN] = 0x48, 0x8d, 0x64, 0x24, 0x20,   /* lea rsp,[rsp+32] */
    [FAR_RETURN] = 0x48, 0xcb,                       /* retfq */
    0xcc,
    [SUBROUTINE] = 0x4c, 0x8b, 0x14, 0x24,          /* mov r10,[rsp] */
    [NEAR_RETURN] = 0xc3,                           /* ret */
    0xcc,
    [TARGET] = 0x41, 0x8c, 0xcb,                    /* mov r11d,cs */
    0x41, 0xb9, 0x42, 0x6f, 0x1a, 0xd9,             /* mov r9d,0xd91a6f42 */
    0xf4,                                           /* hlt */
    [TARGET_END] = 0xcc,
    [PF_HANDLER] = 0x4c, 0x8b, 0x24, 0x24,          /* mov r12,[rsp] */
    0xf4,                                           /* hlt */
    [PF_HANDLER_END] = 0xcc,
    [BACKWARD_CALL] = 0xe8, 0xab, 0xff, 0xff, 0xff, /* call subroutine with negative rel32 */
    [BACKWARD_RETURN] = 0xcc,
    [POP_R8] = 0x41, 0x58,
    [POP_RSP] = 0x5c,
    0xcc,
    [MOVS_BYTE] = 0xa4,
    [MOVS_WORD] = 0x66, 0xa5,
    [MOVS_DWORD] = 0xa5,
    [MOVS_QWORD] = 0x48, 0xa5,
    [REP_MOVS_BYTE] = 0xf3, 0xa4,
    [REP_MOVS_QWORD] = 0xf3, 0x48, 0xa5,
    [REP_MOVS_WORD] = 0xf3, 0x66, 0xa5,
    [REP_MOVS_DWORD] = 0xf3, 0xa5,
    [MOVS_FS] = 0x64, 0xa4,
    [MOVS_GS] = 0x65, 0xa4,
    [POPFQ] = 0x9d,
    [JMP_RAX] = 0xff, 0xe0,
    [JMP_R11] = 0x41, 0xff, 0xe3,
    [JMP_TARGET] = 0x90,
    0xcc,
    [STOS_BYTE] = 0xaa,
    [STOS_WORD] = 0x66, 0xab,
    [STOS_DWORD] = 0xab,
    [STOS_QWORD] = 0x48, 0xab,
    [REP_STOS_BYTE] = 0xf3, 0xaa,
    [REP_STOS_WORD] = 0xf3, 0x66, 0xab,
    [REP_STOS_DWORD] = 0xf3, 0xab,
    [REP_STOS_QWORD] = 0xf3, 0x48, 0xab,
    0xcc,
    [INDIRECT_CALL_REGISTER] = 0x41, 0xff, 0xd3,                   /* call r11 */
    0xcc,
    [INDIRECT_CALL_STACK] = 0xff, 0x14, 0x24,                     /* call [rsp] */
    0xcc,
    [INDIRECT_CALL_OVERLAP] = 0xff, 0x54, 0x24, 0xf8,              /* call [rsp-8] */
    0xcc,
    [INDIRECT_CALL_MEMORY] = 0xff, 0x13,                          /* call [rbx] */
    0xcc,
    [INDIRECT_CALL_RIP] = 0xff, 0x15, 0xda, 0x1f, 0, 0,            /* call [STACK_VA1+0x100] */
    0xcc,
    [LEAVE_QWORD] = 0xc9,
    0xcc,
    [LEAVE_WORD] = 0x66, 0xc9,
    0xcc,
    [PUSHFQ] = 0x9c,
    0xcc,
    [PUSHF] = 0x66, 0x9c,
    0xcc,
    [IDIV_R12D] = 0x41, 0xf7, 0xfc,
    0xcc,
    [IDIV_EAX] = 0xf7, 0xf8,
    0xcc,
    [IDIV_EDX] = 0xf7, 0xfa,
    0xcc,
    [DE_HANDLER] = 0x41, 0xbc, 5, 0, 0, 0,         /* mov r12d,5 */
    [DE_IRETQ] = 0x48, 0xcf,
    [INDIRECT_JUMP_RIP] = 0xff, 0x25, 0xaa, 0x1f, 0, 0,            /* jmp [STACK_VA1+0x100] */
    [INDIRECT_JUMP_SIB] = 0x43, 0xff, 0x64, 0xd5, 0x04,            /* jmp [r13+r10*8+4] */
    [INDIRECT_JUMP_BASE] = 0xff, 0x23,                             /* jmp [rbx] */
    [DIV_RDI] = 0x48, 0xf7, 0xf7,                                 /* div rdi */
    0xcc,
    [DIV_RAX] = 0x48, 0xf7, 0xf0,                                 /* div rax */
    0xcc,
    [DIV_RDX] = 0x48, 0xf7, 0xf2,                                 /* div rdx */
    0xcc,
    [DIV_DE_HANDLER] = 0xbf, 5, 0, 0, 0,                          /* mov edi,5 */
    [DIV_DE_IRETQ] = 0x48, 0xcf,
    [DIV_R12] = 0x49, 0xf7, 0xf4,                                 /* div r12 */
    [DIV_R14D] = 0x41, 0xf7, 0xf6,                                /* Linux DIV R14D. */
    [IMUL_RSI] = 0x48, 0xf7, 0xee,                                /* Linux IMUL RSI. */
    [IMUL_RAX] = 0x48, 0xf7, 0xe8,
    [IMUL_RDX] = 0x48, 0xf7, 0xea,
    [IMUL_R14] = 0x49, 0xf7, 0xee,
    [MUL_RDX] = 0x48, 0xf7, 0xe2,                                  /* Linux MUL RDX. */
    [MUL_RAX] = 0x48, 0xf7, 0xe0,
    [MUL_R14] = 0x49, 0xf7, 0xe6,
    [IDIV_MEMORY] = 0xf7, 0x7d, 0xc8,                           /* Linux IDIV [RBP-0x38]. */
    [EFI_CALL] = 0x48, 0x8b, 0x5b, 96, /* mov rbx,[rbx+96]: SystemTable->BootServices */
    0xff, 0x53, 56, /* call [rbx+56]: GetMemoryMap */
    [EFI_GET_MEMORY_MAP] =
    0x48, 0x8b, 0x01, /* mov    rax,QWORD PTR [rcx] */
    0x41, 0xba, 0x28, 0x00, 0x00, 0x00, /* mov    r10d,0x28 */
    0x4c, 0x89, 0x11, /* mov    QWORD PTR [rcx],r10 */
    0x4c, 0x39, 0xd0, /* cmp    rax,r10 */
    0x72, 0x42, /* jb     short_buffer */
    0x41, 0xba, 0x07, 0x00, 0x00, 0x00, /* mov    r10d,0x7 */
    0x4c, 0x89, 0x12, /* mov    QWORD PTR [rdx],r10 */
    0x41, 0xba, 0x00, 0x00, 0x04, 0x00, /* mov    r10d,0x40000 */
    0x4c, 0x89, 0x52, 0x08, /* mov    QWORD PTR [rdx+0x8],r10 */
    0x31, 0xc0, /* xor    eax,eax */
    0x48, 0x89, 0x42, 0x10, /* mov    QWORD PTR [rdx+0x10],rax */
    0x41, 0xba, 0x01, 0x00, 0x00, 0x00, /* mov    r10d,0x1 */
    0x4c, 0x89, 0x52, 0x18, /* mov    QWORD PTR [rdx+0x18],r10 */
    0x48, 0x89, 0x42, 0x20, /* mov    QWORD PTR [rdx+0x20],rax */
    0x4d, 0x89, 0x10, /* mov    QWORD PTR [r8],r10 */
    0x41, 0xba, 0x28, 0x00, 0x00, 0x00, /* mov    r10d,0x28 */
    0x4d, 0x89, 0x11, /* mov    QWORD PTR [r9],r10 */
    0x4c, 0x8b, 0x54, 0x24, 0x28, /* mov    r10,QWORD PTR [rsp+0x28] */
    0x41, 0xbb, 0x01, 0x00, 0x00, 0x00, /* mov    r11d,0x1 */
    0x45, 0x89, 0x1a, /* mov    DWORD PTR [r10],r11d */
    0xc3, /* ret */
    0x48, 0xb8, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, /* movabs rax,0x8000000000000005 */
    0xc3, /* ret */
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t code[sizeof guest_code];
    uint8_t tables[4 * PAGE];
    uint8_t stack[2][PAGE];
    uint8_t gdt[2][PAGE];
    uint8_t idt[PAGE];
} Fixture;

static void write64(const SkrMachine *machine, uint64_t address, uint64_t value) {
    assert(skr_machine_write_le(machine, address, 8, value) == SKR_MACHINE_OK);
}

static uint64_t read_le(const SkrMachine *machine, uint64_t address, size_t width) {
    uint64_t value;
    assert(skr_machine_read_le(machine, address, width, &value) == SKR_MACHINE_OK);
    return value;
}

static size_t index_offset(uint64_t linear, unsigned shift) {
    return (size_t)((linear >> shift) & UINT64_C(0x1ff)) * 8;
}

static uint64_t leaf_address(uint64_t linear) {
    return TABLE_PA + 3 * PAGE + index_offset(linear, 12);
}

static void map_page_table_path(const SkrMachine *machine, uint64_t address) {
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE;
        write64(machine, table + index_offset(address, 39 - 9 * level),
                (table + PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    }
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    memset(fixture->stack, 0xa5, sizeof fixture->stack);
    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {STACK_PA0, STACK_PA1, GDT_PA0, GDT_PA1, IDT_PA};
    uint8_t *buffers[] = {fixture->stack[0], fixture->stack[1], fixture->gdt[0], fixture->gdt[1], fixture->idt};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);

    map_page_table_path(machine, CODE_VA);
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
    write64(machine, leaf_address(STACK_VA0), STACK_PA0 | STACK_LEAF);
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    write64(machine, leaf_address(GDT_VA0), GDT_PA0 | GDT_LEAF);
    write64(machine, leaf_address(GDT_VA1), GDT_PA1 | GDT_LEAF);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, GDT_PA0 + PAGE - TARGET_CS + BOOT_CS, CODE_DESC | DESC_ACCESSED);
    write64(machine, GDT_PA0 + PAGE - TARGET_CS + BOOT_SS, DATA_DESC | DESC_ACCESSED);
    write64(machine, GDT_PA1, CODE_DESC);
    write64(machine, GDT_PA1 + USER_CS - TARGET_CS, CODE_DESC | DESC_DPL3 | DESC_ACCESSED);
    write64(machine, GDT_PA1 + USER_SS - TARGET_CS, DATA_DESC | DESC_DPL3 | DESC_ACCESSED);
}

static SkrX64SystemState initial_state(uint64_t rip, uint64_t rsp, unsigned cpl) {
    return (SkrX64SystemState){
        .registers = {[4] = rsp, [8] = PUSHED_REGISTER, [11] = UINT64_MAX, [12] = UINT64_MAX},
        .rip = rip, .rflags = RFLAGS, .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = cpl ? USER_CS | 3 : BOOT_CS, .ss = cpl ? USER_SS | 3 : BOOT_SS, .segments_loaded = 1
    };
}

static SkrX64RunStatus run_window(Fixture *fixture, uint64_t code_start, size_t code_size, SkrX64SystemState *state,
                              size_t budget, SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig system = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = BOOT_CS, .ss = BOOT_SS,
                .gdtr_base = GDT_BASE, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1},
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &system, code_start, code_size,
                               state, budget, mode, result);
}

static SkrX64RunStatus run_at(Fixture *fixture, uint64_t code_start, SkrX64SystemState *state,
                              size_t budget, SkrX64RunMode mode, SkrX64RunResult *result) {
    return run_window(fixture, code_start, sizeof guest_code, state, budget, mode, result);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    return run_at(fixture, CODE_VA, state, budget, mode, result);
}

/* UEFI 2.10, sections 2.3.4 and 7.2.3. A fixed, one-page synthetic map. */
static void verify_efi_get_memory_map(void) {
    enum { SIZE = 128, KEY = 136, STRIDE = 144, VERSION = 152, MAP = 160 };
    Fixture fixture;
    init_fixture(&fixture);
    uint8_t free_page[PAGE] = {0};
    SkrMachine *machine = &fixture.machine;
    assert(skr_machine_map_ram(machine, 0x40000, free_page, PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(machine, STACK_PA0 + 512 + 96, STACK_VA0);
    write64(machine, STACK_PA0 + 56, CODE_VA + EFI_GET_MEMORY_MAP);
    const uint64_t rsp = STACK_VA1 + 128;
    write64(machine, STACK_PA1 + 128 + 32, STACK_VA0 + VERSION); /* fifth argument before CALL */
    write64(machine, STACK_PA0 + SIZE, 39);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        SkrX64SystemState state = initial_state(CODE_VA + EFI_CALL, rsp, 3);
        state.registers[3] = STACK_VA0 + 512; /* caller retains its system table in RBX */
        state.registers[1] = STACK_VA0 + SIZE;
        state.registers[2] = STACK_VA0 + MAP;
        state.registers[8] = STACK_VA0 + KEY;
        state.registers[9] = STACK_VA0 + STRIDE;
        SkrX64RunResult result;
        for (unsigned step = 0; state.rip != CODE_VA + EFI_CALL + 7; ++step) {
            assert(step < 32);
            assert(run(&fixture, &state, 1, SKR_X64_RUN_REFERENCE, &result) ==
                   SKR_X64_RUN_BUDGET_EXHAUSTED);
        }
        assert(state.registers[4] == rsp && read_le(machine, STACK_PA0 + SIZE, 8) == 40);
        if (attempt == 0) {
            assert(state.registers[0] == UINT64_C(0x8000000000000005)); /* EFI_BUFFER_TOO_SMALL */
            for (unsigned i = 0; i < 40; ++i) assert(fixture.stack[0][MAP + i] == 0xa5);
        } else {
            assert(state.registers[0] == 0 && read_le(machine, STACK_PA0 + KEY, 8) == 1);
            assert(read_le(machine, STACK_PA0 + STRIDE, 8) == 40);
            assert(read_le(machine, STACK_PA0 + VERSION, 4) == 1);
            assert(read_le(machine, STACK_PA0 + VERSION + 4, 4) == UINT32_C(0xa5a5a5a5));
            assert(read_le(machine, STACK_PA0 + MAP, 4) == 7); /* EfiConventionalMemory */
            assert(read_le(machine, STACK_PA0 + MAP + 8, 8) == 0x40000);
            assert(read_le(machine, STACK_PA0 + MAP + 16, 8) == 0);
            assert(read_le(machine, STACK_PA0 + MAP + 24, 8) == 1);
            assert(read_le(machine, STACK_PA0 + MAP + 32, 8) == 0);
            assert(fixture.stack[0][MAP + 40] == 0xa5);
        }
    }
}

static void verify_efi_pe_map_roundtrip(void) {
    static const uint8_t application[] = {
        0x53, /* push   rbx */
        0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00, /* sub    rsp,0x80 */
        0x48, 0x8b, 0x5a, 0x60, /* mov    rbx,QWORD PTR [rdx+0x60] */
        0xb8, 0x00, 0x00, 0x01, 0x00, /* mov    eax,0x10000 */
        0x48, 0x39, 0xc1, /* cmp    rcx,rax */
        0x0f, 0x85, 0x06, 0x01, 0x00, 0x00, /* jne    120 <fail> */
        0xb8, 0x27, 0x00, 0x00, 0x00, /* mov    eax,0x27 */
        0x48, 0x89, 0x44, 0x24, 0x28, /* mov    QWORD PTR [rsp+0x28],rax */
        0x48, 0x8d, 0x4c, 0x24, 0x28, /* lea    rcx,[rsp+0x28] */
        0x48, 0x8d, 0x54, 0x24, 0x48, /* lea    rdx,[rsp+0x48] */
        0x4c, 0x8d, 0x44, 0x24, 0x30, /* lea    r8,[rsp+0x30] */
        0x4c, 0x8d, 0x4c, 0x24, 0x38, /* lea    r9,[rsp+0x38] */
        0x48, 0x8d, 0x44, 0x24, 0x40, /* lea    rax,[rsp+0x40] */
        0x48, 0x89, 0x44, 0x24, 0x20, /* mov    QWORD PTR [rsp+0x20],rax */
        0xff, 0x53, 0x38, /* call   QWORD PTR [rbx+0x38] */
        0x49, 0xba, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, /* movabs r10,0x8000000000000005 */
        0x4c, 0x39, 0xd0, /* cmp    rax,r10 */
        0x0f, 0x85, 0xc8, 0x00, 0x00, 0x00, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x28, /* mov    r10,QWORD PTR [rsp+0x28] */
        0xb8, 0x28, 0x00, 0x00, 0x00, /* mov    eax,0x28 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x0f, 0x85, 0xb5, 0x00, 0x00, 0x00, /* jne    120 <fail> */
        0x48, 0x8d, 0x4c, 0x24, 0x28, /* lea    rcx,[rsp+0x28] */
        0x48, 0x8d, 0x54, 0x24, 0x48, /* lea    rdx,[rsp+0x48] */
        0x4c, 0x8d, 0x44, 0x24, 0x30, /* lea    r8,[rsp+0x30] */
        0x4c, 0x8d, 0x4c, 0x24, 0x38, /* lea    r9,[rsp+0x38] */
        0x48, 0x8d, 0x44, 0x24, 0x40, /* lea    rax,[rsp+0x40] */
        0x48, 0x89, 0x44, 0x24, 0x20, /* mov    QWORD PTR [rsp+0x20],rax */
        0xff, 0x53, 0x38, /* call   QWORD PTR [rbx+0x38] */
        0x48, 0x85, 0xc0, /* test   rax,rax */
        0x0f, 0x85, 0x8b, 0x00, 0x00, 0x00, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x28, /* mov    r10,QWORD PTR [rsp+0x28] */
        0xb8, 0x28, 0x00, 0x00, 0x00, /* mov    eax,0x28 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x7c, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x30, /* mov    r10,QWORD PTR [rsp+0x30] */
        0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    eax,0x1 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x6d, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x38, /* mov    r10,QWORD PTR [rsp+0x38] */
        0xb8, 0x28, 0x00, 0x00, 0x00, /* mov    eax,0x28 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x5e, /* jne    120 <fail> */
        0x44, 0x8b, 0x54, 0x24, 0x40, /* mov    r10d,DWORD PTR [rsp+0x40] */
        0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    eax,0x1 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x4f, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x48, /* mov    r10,QWORD PTR [rsp+0x48] */
        0xb8, 0x07, 0x00, 0x00, 0x00, /* mov    eax,0x7 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x40, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x50, /* mov    r10,QWORD PTR [rsp+0x50] */
        0xb8, 0x00, 0x00, 0x04, 0x00, /* mov    eax,0x40000 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x31, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x58, /* mov    r10,QWORD PTR [rsp+0x58] */
        0xb8, 0x00, 0x00, 0x00, 0x00, /* mov    eax,0x0 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x22, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x60, /* mov    r10,QWORD PTR [rsp+0x60] */
        0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    eax,0x1 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x13, /* jne    120 <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x68, /* mov    r10,QWORD PTR [rsp+0x68] */
        0xb8, 0x00, 0x00, 0x00, 0x00, /* mov    eax,0x0 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x04, /* jne    120 <fail> */
        0x31, 0xc0, /* xor    eax,eax */
        0xeb, 0x05, /* jmp    125 <done> */
        0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    eax,0x1 */
        0x48, 0x81, 0xc4, 0x80, 0x00, 0x00, 0x00, /* add    rsp,0x80 */
        0x5b, /* pop    rbx */
        0xc3, /* ret */
    };
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    uint8_t file[1024], conventional_ram[PAGE] = {0};
    make_pe_image(file, application, sizeof application, CODE_VA + 0x10000, 10);
    SkrPe64Image image = {0};
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_OK);
    const uint64_t app_pa = CODE_PA + PAGE;
    assert(skr_machine_map_ram(machine, app_pa, image.sections[0].bytes, image.code_size,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(machine, leaf_address(image.code_start), app_pa | PTE_PRESENT | PTE_USER);
    assert(skr_machine_map_ram(machine, 0x40000, conventional_ram, PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(machine, STACK_PA0 + 512 + 96, STACK_VA0);
    write64(machine, STACK_PA0 + 56, CODE_VA + EFI_GET_MEMORY_MAP);
    const uint64_t entry_rsp = STACK_VA1 + 520;
    const uint64_t return_pc = CODE_VA + EFI_CALL + 7;
    write64(machine, STACK_PA1 + 520, return_pc);
    SkrX64SystemState state = initial_state(image.entry, entry_rsp, 3);
    state.registers[1] = 0x10000;
    state.registers[2] = STACK_VA0 + 512;
    unsigned calls = 0;
    for (unsigned step = 0; state.rip != return_pc; ++step) {
        assert(step < 180);
        if (state.rip == CODE_VA + EFI_GET_MEMORY_MAP) ++calls;
        SkrX64RunResult result;
        assert(run_window(&fixture, CODE_VA, image.code_start + image.code_size - CODE_VA,
                          &state, 1, SKR_X64_RUN_REFERENCE, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    }
    assert(calls == 2 && state.registers[0] == 0 && state.registers[4] == entry_rsp + 8);
    skr_pe64_free(&image);
}

static void verify_efi_page_errors(void) {
    SkrMachine machine = {0};
    SkrEfiPages pages = {0};
    uint8_t ram[2 * PAGE], outputs[256] = {0};
    const uint64_t base = 0x40000, out = 0x80000;
    assert(skr_machine_map_ram(&machine, out, outputs, sizeof outputs,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_efi_pages_map(&pages, &machine, out, ram, 2) == SKR_MACHINE_OVERLAP);
    assert(!pages.count && !pages.key);
    assert(skr_efi_pages_map(&pages, &machine, base, ram, 2) == SKR_MACHINE_OK);
    assert(skr_efi_allocate_pages(&pages, 0, 2, 1, out) == 0);
    assert(read_le(&machine, out, 8) == base && pages.key == 2);
    write64(&machine, out + 8, 40);
    assert(skr_efi_get_memory_map(&pages, out+8, 0, 0, 0, 0) == UINT64_C(0x8000000000000005));
    assert(read_le(&machine, out+8, 8) == 80);
    assert(skr_efi_get_memory_map(&pages, out+8, out+64, out+16, out+24, out+32) == 0);
    assert(read_le(&machine, out+64, 4) == 2 && read_le(&machine, out+104, 4) == 7);
    assert(read_le(&machine, out+112, 8) == base+PAGE);
    /* Each output pair must be disjoint when there is enough capacity.
       A rejected call must not modify even the size field or map key. */
    const uint64_t destinations[] = {out+8, out+64, out+16, out+24, out+32};
    const size_t widths[] = {8, 80, 8, 8, 4};
    uint8_t map_before[sizeof outputs];
    memcpy(map_before, outputs, sizeof map_before);
    for (unsigned i = 0; i < 5; ++i) {
        for (unsigned j = i+1; j < 5; ++j) {
            for (unsigned partial = 0; partial < 2; ++partial) {
                uint64_t p[5];
                memcpy(p, destinations, sizeof p);
                p[j] = p[i] + (partial ? widths[i]-1 : 0);
                assert(skr_efi_get_memory_map(&pages,p[0],p[1],p[2],p[3],p[4]) ==
                       UINT64_C(0x8000000000000002));
                assert(!memcmp(map_before,outputs,sizeof map_before) && pages.key == 2);
                assert(pages.allocated[0] && !pages.allocated[1]);
            }
        }
    }
    uint64_t args[16] = {[1] = out+8, [2] = out+64, [8] = out+16, [9] = out+24};
    args[4] = UINT64_MAX - 39;
    assert(skr_efi_call_page_service(&pages, SKR_EFI_GET_MEMORY_MAP_SLOT, args) ==
           UINT64_C(0x8000000000000002));
    args[4] = out + sizeof outputs;
    assert(skr_efi_call_page_service(&pages, SKR_EFI_GET_MEMORY_MAP_SLOT, args) ==
           UINT64_C(0x8000000000000002));
    assert(skr_efi_call_page_service(&pages, 0, args) == UINT64_C(0x8000000000000003));
    uint8_t before[sizeof outputs];
    memcpy(before, outputs, sizeof before);
    assert(skr_efi_allocate_pages(&pages, 0, 2, 2, out) == UINT64_C(0x8000000000000009));
    assert(skr_efi_allocate_pages(&pages, 1, 2, 1, out) == UINT64_C(0x8000000000000009));
    assert(skr_efi_allocate_pages(&pages, 2, 2, 1, out) == UINT64_C(0x8000000000000003));
    assert(skr_efi_free_pages(&pages, base, 2) == UINT64_C(0x800000000000000e));
    assert(skr_efi_get_memory_map(&pages, out+8, out+64, out+16, out+24, out+32) == 0);
    assert(!memcmp(before, outputs, sizeof before) && pages.key == 2);
    assert(skr_efi_free_pages(&pages, base, 1) == 0);
    assert(skr_efi_get_memory_map(&pages, out+8, out+64, out+16, out+24, out+32) == 0);
    assert(read_le(&machine, out+8, 8) == 40 && read_le(&machine, out+16, 8) == 3);
    assert(read_le(&machine, out+64, 4) == 7 && read_le(&machine, out+88, 8) == 2);
}

static void verify_efi_boundary_backing(void) {
    const uint64_t base = 0x1ff000;
    uint8_t ram[2*PAGE] = {0};
    SkrMachine machine = {0};
    SkrEfiPages pages = {0};
    assert(skr_efi_pages_map(&pages,&machine,base,ram,2) == SKR_MACHINE_OK);
    write64(&machine,base+PAGE-8,11);
    write64(&machine,base+PAGE,22);
    assert(ram[PAGE-8] == 11 && ram[PAGE] == 22);
}
static void verify_exact_code_pages(void) {
    static uint8_t ram[64 * PAGE];
    uint8_t outputs[256] = {0};
    SkrMachine machine = {0};
    SkrEfiPages pages = {0};
    const uint64_t base = 0x100000, start = base + 7 * PAGE, out = 0x80000;
    assert(skr_machine_map_ram(&machine,out,outputs,sizeof outputs,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_efi_pages_map(&pages,&machine,base,ram,64) == SKR_MACHINE_OK);
    write64(&machine,out,start);
    assert(skr_efi_allocate_pages(&pages,2,1,57,out) == 0);
    assert(read_le(&machine,out,8) == start && pages.key == 2);
    write64(&machine,out+8,80);
    assert(skr_efi_get_memory_map(&pages,out+8,out+64,out+16,out+24,out+32) == 0);
    assert(read_le(&machine,out+64,4) == 7 && read_le(&machine,out+88,8) == 7);
    assert(read_le(&machine,out+104,4) == 1 && read_le(&machine,out+112,8) == start);
    assert(read_le(&machine,out+128,8) == 57);
    uint8_t snapshot[80];
    memcpy(snapshot,outputs+64,sizeof snapshot);
    const uint64_t addresses[] = {start+1, base-PAGE, start-PAGE, base+63*PAGE, UINT64_MAX-PAGE+1};
    for (size_t i = 0; i < sizeof addresses / sizeof addresses[0]; ++i) {
        write64(&machine,out,addresses[i]);
        uint64_t status = skr_efi_allocate_pages(&pages,2,1,2,out);
        assert(status == (i ? UINT64_C(0x800000000000000e) : UINT64_C(0x8000000000000002)));
        assert(read_le(&machine,out,8) == addresses[i] && pages.key == 2);
        assert(skr_efi_get_memory_map(&pages,out+8,out+64,out+16,out+24,out+32) == 0);
        assert(!memcmp(snapshot,outputs+64,sizeof snapshot));
    }
    write64(&machine,out,base);
    assert(skr_efi_allocate_pages(&pages,2,1,7,out) == 0);
    assert(skr_efi_get_memory_map(&pages,out+8,out+64,out+16,out+24,out+32) == 0);
    assert(read_le(&machine,out+8,8) == 40 && read_le(&machine,out+16,8) == 3);
    assert(read_le(&machine,out+64,4) == 1 && read_le(&machine,out+88,8) == 64);
    assert(skr_efi_free_pages(&pages,base,64) == 0);
    assert(skr_efi_get_memory_map(&pages,out+8,out+64,out+16,out+24,out+32) == 0);
    assert(read_le(&machine,out+64,4) == 7 && read_le(&machine,out+88,8) == 64);
    assert(pages.key == 4);
}

static void verify_registered_efi_pages(const char *export_path) {
    static const uint8_t application[] = {
        0x53, /* push   rbx */
        0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00, /* sub    rsp,0x80 */
        0x48, 0x8b, 0x5a, 0x60, /* mov    rbx,QWORD PTR [rdx+0x60] */
        0xb8, 0x28, 0x00, 0x00, 0x00, /* mov    eax,0x28 */
        0x48, 0x89, 0x44, 0x24, 0x28, /* mov    QWORD PTR [rsp+0x28],rax */
        0x48, 0x8d, 0x4c, 0x24, 0x28, /* lea    rcx,[rsp+0x28] */
        0x48, 0x8d, 0x54, 0x24, 0x48, /* lea    rdx,[rsp+0x48] */
        0x4c, 0x8d, 0x44, 0x24, 0x30, /* lea    r8,[rsp+0x30] */
        0x4c, 0x8d, 0x4c, 0x24, 0x38, /* lea    r9,[rsp+0x38] */
        0x48, 0x8d, 0x44, 0x24, 0x40, /* lea    rax,[rsp+0x40] */
        0x48, 0x89, 0x44, 0x24, 0x20, /* mov    QWORD PTR [rsp+0x20],rax */
        0xff, 0x53, 0x38, /* call   QWORD PTR [rbx+0x38] */
        0x48, 0x85, 0xc0, /* test   rax,rax */
        0x0f, 0x85, 0x1d, 0x01, 0x00, 0x00, /* jne    15d <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x48, /* mov    r10,QWORD PTR [rsp+0x48] */
        0xb8, 0x07, 0x00, 0x00, 0x00, /* mov    eax,0x7 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x0f, 0x85, 0x0a, 0x01, 0x00, 0x00, /* jne    15d <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x30, /* mov    r10,QWORD PTR [rsp+0x30] */
        0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    eax,0x1 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x0f, 0x85, 0xf7, 0x00, 0x00, 0x00, /* jne    15d <fail> */
        0x31, 0xc9, /* xor    ecx,ecx */
        0xba, 0x02, 0x00, 0x00, 0x00, /* mov    edx,0x2 */
        0x41, 0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    r8d,0x1 */
        0x4c, 0x8d, 0x4c, 0x24, 0x70, /* lea    r9,[rsp+0x70] */
        0xff, 0x53, 0x28, /* call   QWORD PTR [rbx+0x28] */
        0x48, 0x85, 0xc0, /* test   rax,rax */
        0x0f, 0x85, 0xd9, 0x00, 0x00, 0x00, /* jne    15d <fail> */
        0x48, 0x8b, 0x54, 0x24, 0x70, /* mov    rdx,QWORD PTR [rsp+0x70] */
        0xb8, 0x78, 0x56, 0x34, 0x12, /* mov    eax,0x12345678 */
        0x48, 0x89, 0x02, /* mov    QWORD PTR [rdx],rax */
        0x4c, 0x8b, 0x12, /* mov    r10,QWORD PTR [rdx] */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x0f, 0x85, 0xc0, 0x00, 0x00, 0x00, /* jne    15d <fail> */
        0xb8, 0x28, 0x00, 0x00, 0x00, /* mov    eax,0x28 */
        0x48, 0x89, 0x44, 0x24, 0x28, /* mov    QWORD PTR [rsp+0x28],rax */
        0x48, 0x8d, 0x4c, 0x24, 0x28, /* lea    rcx,[rsp+0x28] */
        0x48, 0x8d, 0x54, 0x24, 0x48, /* lea    rdx,[rsp+0x48] */
        0x4c, 0x8d, 0x44, 0x24, 0x30, /* lea    r8,[rsp+0x30] */
        0x4c, 0x8d, 0x4c, 0x24, 0x38, /* lea    r9,[rsp+0x38] */
        0x48, 0x8d, 0x44, 0x24, 0x40, /* lea    rax,[rsp+0x40] */
        0x48, 0x89, 0x44, 0x24, 0x20, /* mov    QWORD PTR [rsp+0x20],rax */
        0xff, 0x53, 0x38, /* call   QWORD PTR [rbx+0x38] */
        0x48, 0x85, 0xc0, /* test   rax,rax */
        0x0f, 0x85, 0x8c, 0x00, 0x00, 0x00, /* jne    15d <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x48, /* mov    r10,QWORD PTR [rsp+0x48] */
        0xb8, 0x02, 0x00, 0x00, 0x00, /* mov    eax,0x2 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x7d, /* jne    15d <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x30, /* mov    r10,QWORD PTR [rsp+0x30] */
        0xb8, 0x02, 0x00, 0x00, 0x00, /* mov    eax,0x2 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x6e, /* jne    15d <fail> */
        0x48, 0x8b, 0x4c, 0x24, 0x70, /* mov    rcx,QWORD PTR [rsp+0x70] */
        0x48, 0x8b, 0x44, 0x24, 0x50, /* mov    rax,QWORD PTR [rsp+0x50] */
        0x48, 0x39, 0xc8, /* cmp    rax,rcx */
        0x75, 0x5f, /* jne    15d <fail> */
        0xba, 0x01, 0x00, 0x00, 0x00, /* mov    edx,0x1 */
        0xff, 0x53, 0x30, /* call   QWORD PTR [rbx+0x30] */
        0x48, 0x85, 0xc0, /* test   rax,rax */
        0x75, 0x52, /* jne    15d <fail> */
        0xb8, 0x28, 0x00, 0x00, 0x00, /* mov    eax,0x28 */
        0x48, 0x89, 0x44, 0x24, 0x28, /* mov    QWORD PTR [rsp+0x28],rax */
        0x48, 0x8d, 0x4c, 0x24, 0x28, /* lea    rcx,[rsp+0x28] */
        0x48, 0x8d, 0x54, 0x24, 0x48, /* lea    rdx,[rsp+0x48] */
        0x4c, 0x8d, 0x44, 0x24, 0x30, /* lea    r8,[rsp+0x30] */
        0x4c, 0x8d, 0x4c, 0x24, 0x38, /* lea    r9,[rsp+0x38] */
        0x48, 0x8d, 0x44, 0x24, 0x40, /* lea    rax,[rsp+0x40] */
        0x48, 0x89, 0x44, 0x24, 0x20, /* mov    QWORD PTR [rsp+0x20],rax */
        0xff, 0x53, 0x38, /* call   QWORD PTR [rbx+0x38] */
        0x48, 0x85, 0xc0, /* test   rax,rax */
        0x75, 0x22, /* jne    15d <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x48, /* mov    r10,QWORD PTR [rsp+0x48] */
        0xb8, 0x07, 0x00, 0x00, 0x00, /* mov    eax,0x7 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x13, /* jne    15d <fail> */
        0x4c, 0x8b, 0x54, 0x24, 0x30, /* mov    r10,QWORD PTR [rsp+0x30] */
        0xb8, 0x03, 0x00, 0x00, 0x00, /* mov    eax,0x3 */
        0x49, 0x39, 0xc2, /* cmp    r10,rax */
        0x75, 0x04, /* jne    15d <fail> */
        0x31, 0xc0, /* xor    eax,eax */
        0xeb, 0x05, /* jmp    162 <done> */
        0xb8, 0x01, 0x00, 0x00, 0x00, /* mov    eax,0x1 */
        0x48, 0x81, 0xc4, 0x80, 0x00, 0x00, 0x00, /* add    rsp,0x80 */
        0x5b, /* pop    rbx */
        0xc3, /* ret */
    };
    uint8_t file[1024];
    make_pe_image(file, application, sizeof application, export_path ? 0x10000 : CODE_VA + 0x10000, 10);
    if (export_path) {
        FILE *out = fopen(export_path, "wbx");
        assert(out && fwrite(file, 1, sizeof file, out) == sizeof file);
        assert(fclose(out) == 0);
        return;
    }
    Fixture fixture;
    init_fixture(&fixture);
    SkrMachine *machine = &fixture.machine;
    const uint64_t arena = CODE_VA + 0x18000, stack = arena + PAGE;
    uint8_t ram[PAGE], stack_bytes[PAGE] = {0};
    SkrEfiPages pages = {0};
    assert(skr_efi_pages_map(&pages, machine, arena, ram, 1) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, stack, stack_bytes, PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    write64(machine, leaf_address(arena), arena | STACK_LEAF);
    write64(machine, leaf_address(stack), stack | STACK_LEAF);
    SkrPe64Image image = {0};
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_OK);
    assert(skr_machine_map_ram(machine, CODE_PA + PAGE, image.sections[0].bytes, image.code_size,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(machine, leaf_address(image.code_start), (CODE_PA + PAGE) | PTE_PRESENT | PTE_USER);

    /* Test dispatcher: intercept three service addresses and let each guest RET execute. */
    const unsigned thunk = EFI_CALL + 8;
    memset(fixture.code + thunk, 0xc3, 3);
    for (unsigned i = 0; i < 3; ++i) write64(machine, stack + 40 + 8*i, CODE_VA + thunk + i);
    write64(machine, stack + 512 + 96, stack);
    uint64_t entry_rsp = stack + PAGE - 40, return_pc = CODE_VA + EFI_CALL + 7;
    write64(machine, entry_rsp, return_pc);
    SkrX64SystemState state = initial_state(image.entry, entry_rsp, 3);
    state.registers[1] = 0x10000;
    state.registers[2] = stack + 512;
    unsigned calls[3] = {0};
    for (unsigned step = 0; state.rip != return_pc; ++step) {
        assert(step < 200);
        uint64_t *r = state.registers;
        if (state.rip >= CODE_VA + thunk && state.rip < CODE_VA + thunk + 3) {
            unsigned service = (unsigned)(state.rip - CODE_VA - thunk);
            ++calls[service];
            r[0] = skr_efi_call_page_service(&pages, SKR_EFI_ALLOCATE_PAGES_SLOT + 8 * service, r);
        }
        SkrX64RunResult result;
        assert(run_window(&fixture, CODE_VA, image.code_start + image.code_size - CODE_VA,
                          &state, 1, SKR_X64_RUN_REFERENCE, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    }
    assert(calls[0] == 1 && calls[1] == 1 && calls[2] == 3);
    assert(state.registers[0] == 0 && state.registers[4] == entry_rsp + 8);
    assert(read_le(machine, arena, 8) == 0x12345678);
    skr_pe64_free(&image);
}

static void verify_push_call_and_return(SkrX64RunMode mode, unsigned cpl) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t start_rsp = STACK_GUARD - 16;
    const uint64_t stack_frame = STACK_PA1 + PAGE - 16;
    write64(machine, stack_frame, CODE_VA + TARGET);
    write64(machine, stack_frame + 8, SELECTOR_WORD);
    SkrX64SystemState state = initial_state(CODE_VA, start_rsp, cpl);
    SkrX64RunResult result;

    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state.rip == CODE_VA + CALL);
    assert(state.registers[4] == start_rsp - 32 && state.rflags == RFLAGS);
    assert(state.registers[8] == PUSHED_REGISTER);
    assert(read_le(machine, stack_frame - 8, 8) == UINT64_C(0xffffffffffffff80));
    assert(read_le(machine, stack_frame - 16, 8) == UINT64_C(0xffffffff80000000));
    assert(read_le(machine, stack_frame - 24, 8) == PUSHED_REGISTER);
    assert(read_le(machine, stack_frame - 32, 8) == start_rsp - 24);
    assert(read_le(machine, stack_frame - 40, 8) == SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + SUBROUTINE);
    assert(state.registers[4] == start_rsp - 40 && state.rflags == RFLAGS);
    assert(read_le(machine, stack_frame - 40, 8) == CODE_VA + CALL_RETURN);
    assert(read_le(machine, stack_frame - 48, 8) == SENTINEL);

    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + CALL_RETURN);
    assert(state.registers[10] == CODE_VA + CALL_RETURN);
    assert(state.registers[4] == start_rsp - 32 && state.rflags == RFLAGS);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    if (cpl) {
        assert(state.cs == (USER_CS | 3) && state.ss == (USER_SS | 3));
        return;
    }

    /* No mapping follows the two far return qwords. The selector's high bits are ignored. */
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == 0);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + TARGET);
    assert(state.cs == TARGET_CS && state.ss == BOOT_SS);
    assert(state.registers[4] == STACK_GUARD && state.rflags == RFLAGS);
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    assert(read_le(machine, stack_frame, 8) == CODE_VA + TARGET);
    assert(read_le(machine, stack_frame + 8, 8) == SELECTOR_WORD);
    assert(read_le(machine, GDT_PA1, 8) == (CODE_DESC | DESC_ACCESSED));
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == (GDT_PA1 | GDT_LEAF | PTE_ACCESSED | PTE_DIRTY));

    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 3 && state.rip == CODE_VA + TARGET_END && state.halted);
    assert(state.registers[11] == TARGET_CS && state.registers[9] == UINT64_C(0xd91a6f42));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_unhandled_fault(const SkrX64SystemState *state, const SkrX64RunResult *result,
                                   uint64_t rip, uint64_t rsp, uint64_t address, uint32_t error) {
    assert(!result->instructions && !result->exception_entries && !result->interrupt_entries);
    assert(result->interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result->interrupt_vector == PF_VECTOR);
    assert(result->mmu_status == SKR_X64_MMU_PAGE_FAULT && result->mmu.linear_address == address);
    assert(result->mmu.page_fault_error == error && state->cr2 == address);
    assert(state->rip == rip && state->registers[4] == rsp && state->rflags == RFLAGS);
    assert(state->cs == BOOT_CS && state->ss == BOOT_SS && !state->page_fault_active);
    assert(state->defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
}

static void verify_push_call_write_faults(SkrX64RunMode mode) {
    const struct { unsigned instruction, target; uint64_t value; } cases[] = {
        {PUSH_IMM8, 2, UINT64_C(0xffffffffffffff80)}, {CALL, SUBROUTINE, CODE_VA + CALL_RETURN}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        const uint64_t rsp = STACK_VA1 + 4;
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        SkrX64RunResult result;
        for (unsigned present = 0; present <= 1; ++present) {
            const uint64_t second_entry = present ? STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) : 0;
            write64(machine, leaf_address(STACK_VA1), second_entry);
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1,
                                   SKR_X64_MMU_PF_WRITE | (present ? SKR_X64_MMU_PF_PRESENT : 0));
            assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) == second_entry);
            assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
            assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
        }

        write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == CODE_VA + cases[sample].target);
        assert(state.registers[4] == rsp - 8 && state.rflags == RFLAGS);
        uint64_t value = read_le(machine, STACK_PA0 + PAGE - 4, 4) | (read_le(machine, STACK_PA1, 4) << 32);
        assert(value == cases[sample].value);
        assert(read_le(machine, STACK_PA0 + PAGE - 8, 4) == (uint32_t)SENTINEL);
        assert(read_le(machine, STACK_PA1 + 4, 4) == (uint32_t)SENTINEL);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
               (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
               (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
    }
}

static void verify_noncanonical_near_targets(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t target = UINT64_C(0x0000800000000000);
    const uint64_t edge = target - PAGE;
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t stack_slot = STACK_PA0 + 0x400;
    /* A positive rel32 from the last canonical page reaches the hole. */
    const uint8_t call[] = {0xe8, 0xfb, 0x0f, 0, 0};
    memcpy(fixture.code, call, sizeof call);
    map_page_table_path(machine, edge);
    write64(machine, leaf_address(edge), CODE_PA | PTE_PRESENT);
    write64(machine, stack_slot, target);
    const struct { uint64_t code_start, rip; } cases[] = {{edge, edge}, {CODE_VA, CODE_VA + NEAR_RETURN}};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        SkrX64SystemState state = initial_state(cases[sample].rip, rsp, 0);
        SkrX64RunResult result;
        assert(run_at(&fixture, cases[sample].code_start, &state, 1, mode, &result) ==
               SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && result.memory_status == SKR_MACHINE_RANGE);
        assert(result.memory_address == target && state.rip == cases[sample].rip);
        assert(state.registers[4] == rsp && state.rflags == RFLAGS);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(machine, stack_slot - 8, 8) == SENTINEL);
        assert(read_le(machine, stack_slot, 8) == target);
    }
}

static void verify_backward_call(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rsp = STACK_VA0 + 0x400;
    SkrX64SystemState state = initial_state(CODE_VA + BACKWARD_CALL, rsp, 0);
    SkrX64RunResult result;

    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && state.rip == CODE_VA + BACKWARD_RETURN);
    assert(state.registers[4] == rsp && state.rflags == RFLAGS);
    assert(state.registers[10] == CODE_VA + BACKWARD_RETURN);
    assert(read_le(&fixture.machine, STACK_PA0 + 0x400 - 8, 8) == CODE_VA + BACKWARD_RETURN);
}

static void verify_far_return_stack_read_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + FAR_RETURN, rsp = STACK_VA1 - 8;
    write64(machine, STACK_PA0 + PAGE - 8, CODE_VA + TARGET);
    write64(machine, STACK_PA1, SELECTOR_WORD);
    write64(machine, leaf_address(STACK_VA1), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    SkrX64RunResult result;

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1, 0);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == 0);
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == (GDT_PA1 | GDT_LEAF));
    assert(read_le(machine, GDT_PA1, 8) == CODE_DESC);

    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | (STACK_LEAF & ~PTE_WRITE));
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + TARGET && state.cs == TARGET_CS);
    assert(state.registers[4] == rsp + 16 && state.rflags == RFLAGS && state.ss == BOOT_SS);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) | PTE_ACCESSED));
    assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == CODE_VA + TARGET);
    assert(read_le(machine, STACK_PA1, 8) == SELECTOR_WORD);
}

static void verify_far_return_descriptor_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const size_t frame_start = 0x500;
    const uint64_t fault_rip = CODE_VA + FAR_RETURN, rsp = STACK_VA0 + frame_start;
    write64(machine, STACK_PA0 + frame_start, CODE_VA + TARGET);
    write64(machine, STACK_PA0 + frame_start + 8, SELECTOR_WORD);
    write64(machine, leaf_address(GDT_VA1), 0);
    SkrX64SystemState state = initial_state(fault_rip, rsp, 0);
    SkrX64RunResult result;

    /* An invalid gate permits checking the faulting instruction's rollback directly. */
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, fault_rip, rsp, GDT_VA1, 0);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == 0);
    assert(read_le(machine, GDT_PA1, 8) == CODE_DESC);

    const uint64_t read_only = GDT_PA1 | (GDT_LEAF & ~PTE_WRITE);
    write64(machine, leaf_address(GDT_VA1), read_only);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, fault_rip, rsp, GDT_VA1, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(read_le(machine, leaf_address(GDT_VA1), 8) == read_only);
    assert(read_le(machine, GDT_PA1, 8) == CODE_DESC);
    write64(machine, leaf_address(GDT_VA1), 0);

    const uint64_t handler = CODE_VA + PF_HANDLER;
    const uint64_t gate_low = (handler & 0xffff) | ((uint64_t)BOOT_CS << 16) |
                              (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, IDT_PA + 16 * PF_VECTOR, gate_low);
    write64(machine, IDT_PA + 16 * PF_VECTOR + 8, handler >> 32);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && result.exception_entries == 1 && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == GDT_VA1);
    assert(result.mmu.page_fault_error == 0 && state.cr2 == GDT_VA1);
    assert(state.halted && state.page_fault_active && state.rip == CODE_VA + PF_HANDLER_END);
    assert(state.cs == BOOT_CS && state.ss == BOOT_SS && state.registers[12] == 0);
    const uint64_t frame = STACK_PA0 + frame_start - PF_FRAME_BYTES;
    const uint64_t expected[] = {0, fault_rip, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    assert(state.registers[4] == rsp - PF_FRAME_BYTES);
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read_le(machine, frame + slot * 8, 8) == expected[slot]);
    assert(read_le(machine, frame - 8, 8) == SENTINEL);
    assert(read_le(machine, STACK_PA0 + frame_start, 8) == CODE_VA + TARGET);
    assert(read_le(machine, STACK_PA0 + frame_start + 8, 8) == SELECTOR_WORD);
}

static void verify_signed_dword_division(SkrX64RunMode mode) {
    static const struct {
        unsigned offset, length;
        uint64_t dividend;
        uint32_t divisor, quotient, remainder;
    } cases[] = {
        {IDIV_R12D, 3, 19, 5, 3, 4},
        {IDIV_R12D, 3, (uint64_t)-19, 5, (uint32_t)-3, (uint32_t)-4},
        {IDIV_R12D, 3, 19, (uint32_t)-5, (uint32_t)-3, 4},
        {IDIV_R12D, 3, (uint64_t)-19, (uint32_t)-5, 3, (uint32_t)-4},
        {IDIV_R12D, 3, 0, UINT32_C(0x80000000), 0, 0},
        {IDIV_R12D, 3, UINT64_C(0x80000000), (uint32_t)-1, UINT32_C(0x80000000), 0},
        {IDIV_R12D, 3, UINT64_C(0x00000000fffffffe), 2, INT32_MAX, 0},
        {IDIV_R12D, 3, UINT64_C(0x4000000000000000), UINT32_C(0x80000000), UINT32_C(0x80000000), 0},
        {IDIV_EAX, 2, 7, 7, 1, 0},
        {IDIV_EDX, 2, UINT64_MAX, (uint32_t)-1, 1, 0}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
            const uint64_t rip = CODE_VA + cases[i].offset;
            SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, cpl);
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.registers[0] = (uint32_t)cases[i].dividend | UINT64_C(0x1234567800000000);
            state.registers[2] = (cases[i].dividend >> 32) | UINT64_C(0x8765432100000000);
            state.registers[12] = cases[i].divisor | UINT64_C(0xdeadbeef00000000);
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = cases[i].quotient;
            expected[2] = cases[i].remainder;

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries);
            assert(state.rip == rip + cases[i].length);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == (RFLAGS & (RFLAGS_DF | SKR_X64_INTERRUPT_RFLAGS_IF |
                                             SKR_X64_INTERRUPT_RFLAGS_FIXED)));
            assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
        }
    }
}

static void verify_signed_memory_dword_division(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + IDIV_MEMORY, address = STACK_VA1 - 2;
    const uint64_t first = STACK_PA0 | (STACK_LEAF & ~PTE_WRITE);
    const uint64_t second = STACK_PA1 | (STACK_LEAF & ~PTE_WRITE);
    const uint64_t low_slot = STACK_PA0 + PAGE - 8;
    const uint64_t sentinel = UINT64_C(0x0005a5a5a5a5a5a5);
    const uint64_t high_slot = UINT64_C(0x5a5a5a5a5a5a0000);
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    write64(machine, low_slot, sentinel);
    write64(machine, STACK_PA1, high_slot);
    write64(machine, leaf_address(STACK_VA0), first);
    write64(machine, leaf_address(STACK_VA1), 0);
    SkrX64SystemState initial = initial_state(rip, STACK_VA0 + 0x100, 0);
    initial.registers[0] = UINT64_C(0xaabbccdfffffffed); /* -19 in EDX:EAX. */
    initial.registers[2] = UINT64_MAX;
    initial.registers[5] = address + 0x38;
    SkrX64SystemState state = initial;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_vector == SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR && !result.instructions);
    assert(result.mmu.linear_address == STACK_VA1 && result.mmu.page_fault_error == 0);
    assert(state.rip == rip && state.cr2 == STACK_VA1 && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == first);

    write64(machine, leaf_address(STACK_VA1), second);
    state = initial;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3);
    assert(result.memory_address == address && result.memory_width == 4);
    assert(state.registers[0] == UINT32_C(0xfffffffd) && state.registers[2] == UINT32_C(0xfffffffc));
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (first | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (second | PTE_ACCESSED));
    assert(read_le(machine, low_slot, 8) == sentinel && read_le(machine, STACK_PA1, 8) == high_slot);

    write64(machine, low_slot, sentinel & UINT64_C(0x0000ffffffffffff));
    state = initial;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR && !result.instructions);
    assert(state.rip == rip && state.cr2 == initial.cr2 && state.defined_flags == initial.defined_flags);
    assert(!memcmp(state.registers, initial.registers, sizeof state.registers));
}

static void verify_unsigned_qword_division(SkrX64RunMode mode) {
    static const uint8_t linux_div_rdi[] = {0x48, 0xf7, 0xf7};
    static const struct {
        unsigned offset, divisor_register;
        uint64_t high, low, divisor, quotient, remainder;
    } cases[] = {
        {DIV_RDI, 7, 0, 100, 9, 11, 1},
        {DIV_RDI, 7, 1, 0, 3, UINT64_C(0x5555555555555555), 1},
        {DIV_RDI, 7, UINT64_C(0x123456789abcdef0), UINT64_C(0xfedcba9876543210),
         UINT64_C(0xf0f0f0f0f0f0f0f0), UINT64_C(0x13579be02468ace0),
         UINT64_C(0x2020202020202010)},
        {DIV_RDI, 7, UINT64_C(0x8000000000000000), UINT64_C(0xfedcba9876543210),
         UINT64_C(0x8000000000000001), UINT64_MAX, UINT64_C(0x7edcba9876543211)},
        {DIV_RAX, 0, 0, UINT64_C(0x9b437611eadda268), UINT64_C(0x9b437611eadda268),
         1, 0},
        {DIV_R12, 12, 0, 123, 10, 12, 3}
    };
    assert(!memcmp(guest_code + DIV_RDI, linux_div_rdi, sizeof linux_div_rdi));
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint64_t rip = CODE_VA + cases[sample].offset;
            SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, cpl);
            if (sample & 1) state.rflags &= ~RFLAGS_DF;
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.registers[0] = cases[sample].low;
            state.registers[2] = cases[sample].high;
            state.registers[cases[sample].divisor_register] = cases[sample].divisor;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = cases[sample].quotient;
            expected[2] = cases[sample].remainder;
            const uint64_t expected_rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED |
                                             SKR_X64_INTERRUPT_RFLAGS_IF |
                                             (state.rflags & RFLAGS_DF);

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries);
            assert(state.rip == rip + 3 && result.guest_pc == state.rip);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == expected_rflags);
            assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
        }
    }
}

static void verify_qword_multiplication(SkrX64RunMode mode) {
    const struct { unsigned offset, reg; uint64_t a, b, low, high; int overflow; } cases[] = {
        {IMUL_RSI, 6, UINT64_C(0x20c49ba5e353f7cf), UINT64_C(0x000000000012355b),
         UINT64_C(0x4bc6a7ef9db4f195), UINT64_C(0x00000000000254a7), 1},
        {IMUL_RSI, 6, UINT64_C(0x0000000000000000), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000000), 0},
        {IMUL_RSI, 6, UINT64_C(0x7fffffffffffffff), UINT64_C(0x0000000000000002),
         UINT64_C(0xfffffffffffffffe), UINT64_C(0x0000000000000000), 1},
        {IMUL_RSI, 6, UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000001),
         UINT64_C(0x8000000000000000), UINT64_C(0xffffffffffffffff), 0},
        {IMUL_RSI, 6, UINT64_C(0x8000000000000000), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000000), 1},
        {IMUL_RAX, 0, UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000),
         UINT64_C(0x0000000000000000), UINT64_C(0x4000000000000000), 1},
        {IMUL_RAX, 0, UINT64_C(0xffffffffffffffff), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000001), UINT64_C(0x0000000000000000), 0},
        {IMUL_RDX, 2, UINT64_C(0xffffffffffffffff), UINT64_C(0x0000000000000003),
         UINT64_C(0xfffffffffffffffd), UINT64_C(0xffffffffffffffff), 0},
        {IMUL_R14, 14, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000001),
         UINT64_C(0xffffffffffffffff), UINT64_C(0xc000000000000000), 1},
        {IMUL_R14, 14, UINT64_C(0x123456789abcdef0), UINT64_C(0xfedcba9876543210),
         UINT64_C(0x236d88fe5618cf00), UINT64_C(0xffeb49923cc09532), 1},
        {MUL_RDX, 2, UINT64_C(0x28f5c28f5c28f5c3), UINT64_C(0x00000000a7db6f80),
         UINT64_C(0x0000000049db6e80), UINT64_C(0x000000001adb6e00), 1},
        {MUL_RDX, 2, UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000001),
         UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000000), 0},
        {MUL_RDX, 2, UINT64_C(0x8000000000000000), UINT64_C(0x0000000000000002),
         UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000001), 1},
        {MUL_RAX, 0, UINT64_C(0xffffffffffffffff), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000001), UINT64_C(0xfffffffffffffffe), 1},
        {MUL_R14, 14, UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000001),
         UINT64_C(0xffffffffffffffff), UINT64_C(0x3fffffffffffffff), 1},
        {MUL_R14, 14, UINT64_C(0x0000000000000000), UINT64_C(0xffffffffffffffff),
         UINT64_C(0x0000000000000000), UINT64_C(0x0000000000000000), 0},
    };
    const uint64_t defined = (UINT64_C(1) << USIR_FLAG_CARRY) |
                             (UINT64_C(1) << USIR_FLAG_OVERFLOW) |
                             (UINT64_C(1) << USIR_FLAG_DIRECTION);
    Fixture fixture;
    init_fixture(&fixture);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            const uint64_t rip = CODE_VA + cases[sample].offset;
            SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, cpl);
            state.registers[0] = cases[sample].a;
            state.registers[cases[sample].reg] = cases[sample].b;
            uint64_t expected[16];
            memcpy(expected, state.registers, sizeof expected);
            expected[0] = cases[sample].low;
            expected[2] = cases[sample].high;
            const uint64_t fixed = state.rflags & (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | RFLAGS_DF);
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.rflags == (fixed | (cases[sample].overflow ? UINT64_C(0x801) : 0)));
            assert(state.defined_flags == defined);
        }
    }
}

static void verify_unsigned_dword_division(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + DIV_R14D;
    const uint64_t dirty_high = UINT64_C(0xaabbccdd00000000);
    const struct { uint32_t high, low, divisor, quotient, remainder; int fault; } cases[] = {
        {0, 1, 1, 1, 0, 0}, /* Linux checkpoint. */
        {1, 0, 3, UINT32_C(0x55555555), 1, 0},
        {0, UINT32_MAX, 2, UINT32_C(0x7fffffff), 1, 0},
        {UINT32_MAX - 1, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX - 1, 0},
        {0, 17, 0, 0, 0, 1},
        {1, 0, 1, 0, 0, 1}
    };
    Fixture fixture;
    init_fixture(&fixture);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        SkrX64SystemState state = initial_state(rip, STACK_GUARD - 16, 0);
        state.registers[0] = dirty_high | cases[sample].low;
        state.registers[2] = dirty_high | cases[sample].high;
        state.registers[14] = dirty_high | cases[sample].divisor;
        state.cr2 = UINT64_C(0x1002000);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        if (cases[sample].fault) {
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && !result.exception_entries);
            assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
            assert(state.rip == rip && state.cr2 == before.cr2 && state.rflags == before.rflags);
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        } else {
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
            uint64_t expected[16];
            memcpy(expected, before.registers, sizeof expected);
            expected[0] = cases[sample].quotient;
            expected[2] = cases[sample].remainder;
            assert(!memcmp(state.registers, expected, sizeof expected));
            assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));
        }
    }
}

static void set_divide_error_gate(Fixture *fixture, uint64_t handler) {
    const uint64_t low = (handler & 0xffff) | ((uint64_t)BOOT_CS << 16) |
                         (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(&fixture->machine, IDT_PA, low);
    write64(&fixture->machine, IDT_PA + 8, handler >> 32);
}

static void verify_divide_error_and_retry(SkrX64RunMode mode) {
    static const struct { uint64_t dividend; uint32_t divisor; } faults[] = {
        {19, 0},
        {UINT64_C(0x80000000), 1},
        {UINT64_C(0xffffffff7fffffff), 1},
        {UINT64_C(0x8000000000000000), (uint32_t)-1}
    };
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = CODE_VA + IDIV_R12D;
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t cr2 = UINT64_C(0x1002000);
    const uint64_t frame = STACK_PA0 + 0x100 - 5 * sizeof(uint64_t);
    SkrX64RunResult result;
    for (size_t i = 0; i < sizeof faults / sizeof faults[0]; ++i) {
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        state.registers[0] = (uint32_t)faults[i].dividend;
        state.registers[2] = (uint32_t)(faults[i].dividend >> 32);
        state.registers[12] = faults[i].divisor;
        state.cr2 = cr2;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries);
        assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
        assert(state.rip == rip && state.cr2 == cr2 && state.rflags == before.rflags &&
               state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(&fixture.machine, frame, 8) == SENTINEL);
    }

    set_divide_error_gate(&fixture, CODE_VA + DE_HANDLER);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[0] = 19;
    state.registers[12] = 0;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + DE_IRETQ && state.cr2 == cr2 && state.registers[0] == 19 &&
           state.registers[2] == 0 && state.registers[12] == 5 && state.registers[4] == rsp - 40);
    const uint64_t saved[] = {rip, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    for (size_t slot = 0; slot < sizeof saved / sizeof saved[0]; ++slot)
        assert(read_le(&fixture.machine, frame + slot * 8, 8) == saved[slot]);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.interrupt_returns == 1 && state.rip == rip && state.registers[4] == rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
    assert(state.registers[0] == 3 && state.registers[2] == 4 && state.cr2 == cr2);

    set_divide_error_gate(&fixture, rip);
    state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[12] = 0;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_DIVIDE_FAULT);
    assert(!result.instructions && result.exception_entries == 1 && state.rip == rip);
    assert(state.registers[4] == rsp - 40 && state.cr2 == cr2);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);
}

static void verify_unsigned_qword_divide_error_and_retry(SkrX64RunMode mode) {
    static const struct {
        unsigned offset, divisor_register;
        uint64_t high, low, divisor;
    } faults[] = {
        {DIV_RDI, 7, 0, 19, 0},
        {DIV_RDI, 7, 5, UINT64_MAX, 5},
        {DIV_RDI, 7, 6, 0, 5},
        {DIV_RAX, 0, 0, 0, 0},
        {DIV_RDX, 2, 0, UINT64_MAX, 0},
        {DIV_RDX, 2, 1, UINT64_MAX, 1}
    };
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t frame = STACK_PA0 + 0x100 - 5 * sizeof(uint64_t);
    const uint64_t cr2 = UINT64_C(0x1002000);
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        for (size_t sample = 0; sample < sizeof faults / sizeof faults[0]; ++sample) {
            const uint64_t rip = CODE_VA + faults[sample].offset;
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
            state.registers[0] = faults[sample].low;
            state.registers[2] = faults[sample].high;
            state.registers[faults[sample].divisor_register] = faults[sample].divisor;
            state.cr2 = cr2;
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && !result.exception_entries);
            assert(result.interrupt_vector == SKR_X64_INTERRUPT_DIVIDE_ERROR_VECTOR);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
            assert(state.rip == rip && state.cr2 == cr2 && state.rflags == before.rflags);
            assert(state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read_le(&fixture.machine, frame, 8) == SENTINEL);
        }
    }

    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = CODE_VA + DIV_RDI;
    set_divide_error_gate(&fixture, CODE_VA + DIV_DE_HANDLER);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[0] = 19;
    state.registers[2] = 0;
    state.registers[7] = 0;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(state.rip == CODE_VA + DIV_DE_IRETQ && state.cr2 == cr2);
    assert(state.registers[0] == 19 && state.registers[2] == 0 && state.registers[7] == 5);
    assert(state.registers[4] == rsp - 40);
    const uint64_t saved[] = {rip, BOOT_CS, RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, rsp, BOOT_SS};
    for (size_t slot = 0; slot < sizeof saved / sizeof saved[0]; ++slot)
        assert(read_le(&fixture.machine, frame + slot * 8, 8) == saved[slot]);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.interrupt_returns == 1 && state.rip == rip && state.registers[4] == rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.exception_entries && state.rip == rip + 3);
    assert(state.registers[0] == 3 && state.registers[2] == 4 && state.registers[7] == 5);
    assert(state.rflags == (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                            RFLAGS_DF));
    assert(state.defined_flags == (UINT64_C(1) << USIR_FLAG_DIRECTION));

    set_divide_error_gate(&fixture, rip);
    state = initial_state(rip, rsp, 0);
    state.cr2 = cr2;
    state.registers[0] = 19;
    state.registers[2] = 0;
    state.registers[7] = 0;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_DIVIDE_FAULT);
    assert(!result.instructions && result.exception_entries == 1 && state.rip == rip);
    assert(state.registers[0] == 19 && state.registers[2] == 0 && state.registers[7] == 0);
    assert(state.registers[4] == rsp - 40 && state.cr2 == cr2);
    assert(read_le(&fixture.machine, frame - 8, 8) == SENTINEL);
}

static void verify_pop_register(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t replacement_rsp = STACK_VA0 + 0x110;
    const uint64_t rsp = STACK_VA1 - 4;
    SkrX64SystemState state = initial_state(CODE_VA + POP_R8, rsp, 0);
    SkrX64RunResult result;
    write64(&fixture.machine, leaf_address(STACK_VA1), 0);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, CODE_VA + POP_R8, rsp, STACK_VA1, 0);
    assert(state.registers[8] == PUSHED_REGISTER && result.memory_width == 8);

    write64(&fixture.machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    write64(&fixture.machine, STACK_PA1 + 4, replacement_rsp);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + POP_RSP);
    assert(state.registers[8] == SENTINEL && state.registers[4] == rsp + 8);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + POP_RSP + 1);
    assert(state.registers[4] == replacement_rsp && state.rflags == RFLAGS);
}

static void verify_popfq_privilege(SkrX64RunMode mode) {
    const uint64_t arithmetic_and_df[] = {UINT64_C(0x894), UINT64_C(0x441)};
    const uint64_t rip = CODE_VA + POPFQ;
    const uint64_t rsp = STACK_VA0 + 0x110;
    const uint64_t slot = STACK_PA0 + 0x110;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof arithmetic_and_df / sizeof arithmetic_and_df[0]; ++sample) {
            Fixture fixture;
            init_fixture(&fixture);
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            const uint64_t requested_if = sample ? SKR_X64_INTERRUPT_RFLAGS_IF : 0;
            const uint64_t initial_if = requested_if ^ SKR_X64_INTERRUPT_RFLAGS_IF;
            state.rflags = (state.rflags & ~SKR_X64_INTERRUPT_RFLAGS_IF) | initial_if |
                           SKR_X64_INTERRUPT_RFLAGS_RF;
            state.defined_flags = 0;
            const uint64_t requested = arithmetic_and_df[sample] | requested_if |
                                       SKR_X64_INTERRUPT_RFLAGS_RF | (cpl ? UINT64_C(0x3000) : 0);
            write64(&fixture.machine, slot, requested);
            uint64_t expected_registers[16];
            memcpy(expected_registers, state.registers, sizeof expected_registers);
            expected_registers[4] += 8;

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + 1);
            assert(state.rflags == (arithmetic_and_df[sample] | SKR_X64_INTERRUPT_RFLAGS_FIXED |
                                    (cpl ? initial_if : requested_if)));
            assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            assert(!memcmp(state.registers, expected_registers, sizeof expected_registers));
            assert(read_le(&fixture.machine, slot, 8) == requested);
            assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
        }
    }
}

static void verify_popfq_precise_faults(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + POPFQ;
    const uint64_t rsp = STACK_VA1 - 4;
    const uint64_t requested = UINT64_C(0xc0); /* SF | ZF, with bit 1 absent. */
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    assert(skr_machine_write_le(machine, STACK_PA0 + PAGE - 4, 4, requested) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, STACK_PA1, 4, 0) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_VA1), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1, 0);
    assert(result.memory_width == 8 && result.memory_address == STACK_VA1);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
    assert(!read_le(machine, leaf_address(STACK_VA1), 8));

    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 1 && state.registers[4] == rsp + 8);
    assert(state.rflags == (requested | SKR_X64_INTERRUPT_RFLAGS_FIXED));
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == requested && !read_le(machine, STACK_PA1, 4));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED));

    /* Unsupported mode bits fail after reading the complete qword and before making it visible. */
    const unsigned unavailable_bits[] = {8, 14, 18, 21, 12, 13}; /* TF, NT, AC, ID, IOPL */
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        const size_t count = cpl ? 4 : sizeof unavailable_bits / sizeof unavailable_bits[0];
        for (size_t sample = 0; sample < count; ++sample) {
            init_fixture(&fixture);
            const uint64_t slot_offset = 0x120;
            uint64_t value = UINT64_C(1) << unavailable_bits[sample];
            write64(machine, STACK_PA0 + slot_offset, value);
            state = initial_state(rip, STACK_VA0 + slot_offset, cpl);
            const SkrX64SystemState before = state;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_UNSUPPORTED_GUEST);
            assert(!result.instructions && result.guest_pc == rip && state.rip == rip);
            assert(result.ir_status == USIR_STATUS_UNSUPPORTED && result.stop_opcode == 0x9d);
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(read_le(machine, STACK_PA0 + slot_offset, 8) == value);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        }
    }
}

static void verify_register_jump(SkrX64RunMode mode) {
    const struct { unsigned instruction, reg, cpl; } cases[] = {
        {JMP_RAX, 0, 0}, {JMP_R11, 11, 3}
    };
    const uint64_t rsp = STACK_VA0 + 0x100;
    const uint64_t target = CODE_VA + JMP_TARGET;
    const uint64_t noncanonical = UINT64_C(0x0000800000000000);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        SkrX64SystemState state = initial_state(rip, rsp, cases[sample].cpl);
        state.registers[cases[sample].reg] = target;
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target + 1);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

        state = before;
        state.registers[cases[sample].reg] = noncanonical;
        before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && state.rip == rip);
        assert(result.memory_status == SKR_MACHINE_RANGE && result.memory_address == noncanonical);
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(&fixture.machine, STACK_PA0 + 0xf8, 8) == SENTINEL);
    }
}

static void verify_register_jump_deferred_fetch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const size_t jump_length = 3;
    const uint64_t target = CODE_VA + PAGE;
    const uint64_t rip = target - jump_length;
    const uint64_t rsp = STACK_VA1 + 0x100;
    assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - jump_length,
                               fixture.code + JMP_R11, jump_length,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(target), 0);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.registers[11] = target;
    SkrX64RunResult result;
    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && state.registers[4] == rsp);
    assert(state.rflags == RFLAGS && !state.cr2);

    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, target, rsp, target, SKR_X64_MMU_PF_INSTRUCTION);
    assert(state.registers[11] == target);
    assert(read_le(&fixture.machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
}

static void verify_indirect_jump_memory(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + INDIRECT_JUMP_RIP;
    const uint64_t target = CODE_VA + JMP_TARGET;
    const uint64_t rsp = STACK_VA0 + 0x400;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        write64(machine, STACK_PA1 + 0x100, target);
        const uint64_t pointer_leaf = (STACK_PA1 | STACK_LEAF) & ~PTE_WRITE;
        write64(machine, leaf_address(STACK_VA1), pointer_leaf);
        write64(machine, leaf_address(STACK_VA0), 0);

        SkrX64SystemState state = initial_state(rip, rsp, cpl);
        state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(result.memory_address == STACK_VA1 + 0x100 && result.memory_width == 8);
        assert(state.cs == before.cs && state.ss == before.ss);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (pointer_leaf | PTE_ACCESSED));
        assert(!read_le(machine, leaf_address(STACK_VA0), 8));
        assert(read_le(machine, STACK_PA1 + 0x100, 8) == target);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);

        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target + 1);
        if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
    }

    SkrX64RunResult result;
    assert(skr_x64_run_code(guest_code + INDIRECT_JUMP_RIP, 6, rip, rip, 1, mode, &result) ==
           SKR_X64_RUN_UNSUPPORTED_GUEST);
    assert(!result.instructions && result.guest_pc == rip);
}

static void verify_indirect_jump_precise_faults(SkrX64RunMode mode) {
    const uint64_t rip = CODE_VA + INDIRECT_JUMP_SIB;
    const uint64_t target = CODE_VA + JMP_TARGET;
    const uint64_t noncanonical = UINT64_C(0x0000800089abcdef);
    const uint64_t pointer = STACK_VA1 - 4;
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t first_slot = STACK_PA0 + PAGE - 4;
    const uint64_t low_leaf = (STACK_PA0 | STACK_LEAF) & ~PTE_WRITE;
    const uint64_t high_leaf = (STACK_PA1 | STACK_LEAF) & ~PTE_WRITE;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        const uint64_t denied = cpl ? high_leaf & ~PTE_USER : 0;
        const uint32_t error = cpl ? SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER : 0;
        write64(machine, leaf_address(STACK_VA0), low_leaf);
        write64(machine, leaf_address(STACK_VA1), denied);
        assert(skr_machine_write_le(machine, first_slot, 4, (uint32_t)noncanonical) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, STACK_PA1, 4, noncanonical >> 32) == SKR_MACHINE_OK);
        SkrX64SystemState state = initial_state(rip, rsp, cpl);
        state.registers[10] = 3;
        state.registers[13] = pointer - 28;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;

        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries && state.rip == rip);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == error);
        assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
        assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == low_leaf);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == denied);

        write64(machine, leaf_address(STACK_VA1), high_leaf);
        state = before;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && state.rip == rip && !state.cr2);
        assert(result.memory_status == SKR_MACHINE_RANGE && result.memory_address == noncanonical);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == low_leaf);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == high_leaf);
        assert(read_le(machine, first_slot, 4) == (uint32_t)noncanonical);
        assert(read_le(machine, STACK_PA1, 4) == noncanonical >> 32);

        assert(skr_machine_write_le(machine, first_slot, 4, (uint32_t)target) == SKR_MACHINE_OK);
        assert(skr_machine_write_le(machine, STACK_PA1, 4, target >> 32) == SKR_MACHINE_OK);
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target);
        assert(result.memory_address == pointer && result.memory_width == 8);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (low_leaf | PTE_ACCESSED));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (high_leaf | PTE_ACCESSED));
        assert(read_le(machine, first_slot, 4) == (uint32_t)target);
        assert(read_le(machine, STACK_PA1, 4) == target >> 32);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);
    }
}

static void verify_indirect_jump_deferred_fetch(SkrX64RunMode mode) {
    const size_t jump_length = 2;
    const uint64_t target = STACK_VA0;
    const uint64_t rip = target - jump_length;
    const uint64_t rsp = STACK_GUARD + 0x100;
    const uint64_t target_leaf = STACK_PA0 | STACK_LEAF;
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        Fixture fixture;
        init_fixture(&fixture);
        const SkrMachine *machine = &fixture.machine;
        assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - jump_length,
                                   fixture.code + INDIRECT_JUMP_BASE, jump_length,
                                   SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
        write64(machine, STACK_PA1 + 0x100, target);
        SkrX64SystemState state = initial_state(rip, rsp, cpl);
        state.registers[3] = STACK_VA1 + 0x100;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;

        assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == target && !state.cr2);
        assert(read_le(machine, leaf_address(target), 8) == target_leaf);
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED));

        assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!result.instructions && !result.exception_entries && state.rip == target);
        assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
        assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == target);
        const uint32_t error = SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION |
                               (cpl ? SKR_X64_MMU_PF_USER : 0);
        assert(result.mmu.linear_address == target && result.mmu.page_fault_error == error);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(read_le(machine, leaf_address(target), 8) == target_leaf);
        assert(read_le(machine, STACK_PA1 + 0x100, 8) == target);
    }
}

static void verify_indirect_call_round_trip(SkrX64RunMode mode) {
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t return_slot = STACK_PA0 + 0x3f8;
    const uint64_t target = CODE_VA + SUBROUTINE;
    const struct { unsigned instruction, length; uint64_t pointer_slot; } cases[] = {
        {INDIRECT_CALL_REGISTER, 3, 0},
        {INDIRECT_CALL_STACK, 3, STACK_PA0 + 0x400},
        {INDIRECT_CALL_OVERLAP, 4, STACK_PA0 + 0x3f8},
        {INDIRECT_CALL_RIP, 6, STACK_PA1 + 0x100}
    };
    for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
        for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
            Fixture fixture;
            init_fixture(&fixture);
            const SkrMachine *machine = &fixture.machine;
            const uint64_t rip = CODE_VA + cases[sample].instruction;
            const uint64_t return_pc = rip + cases[sample].length;
            const uint64_t slot = cases[sample].pointer_slot;
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            if (slot) write64(machine, slot, target);
            else state.registers[11] = target;
            const uint16_t cs = state.cs, ss = state.ss;
            uint64_t registers[16];
            memcpy(registers, state.registers, sizeof registers);
            SkrX64RunResult result;

            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == target && state.cs == cs && state.ss == ss);
            assert(state.rflags == RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
            registers[4] = rsp - 8;
            assert(!memcmp(state.registers, registers, sizeof registers));
            assert(read_le(machine, return_slot, 8) == return_pc);
            assert(read_le(machine, return_slot - 8, 8) == SENTINEL);
            if (slot && slot != return_slot) assert(read_le(machine, slot, 8) == target);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
            if (cases[sample].instruction == INDIRECT_CALL_RIP)
                assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF | PTE_ACCESSED));

            assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 2 && state.rip == return_pc && state.rflags == RFLAGS);
            registers[4] = rsp;
            registers[10] = return_pc; /* The subroutine observed its pushed return address. */
            assert(!memcmp(state.registers, registers, sizeof registers));
            if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
        }
    }
}

static void verify_indirect_call_precise_faults(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + INDIRECT_CALL_MEMORY;
    const uint64_t rsp = STACK_VA0 + 0x400;
    const uint64_t target = CODE_VA + SUBROUTINE;
    const uint64_t noncanonical = UINT64_C(0x0000800000000000);
    const uint64_t pointer = GDT_VA0 + 0x100;
    const uint64_t stack0_leaf = STACK_PA0 | STACK_LEAF;
    const uint64_t stack1_leaf = STACK_PA1 | STACK_LEAF;
    const uint64_t source_leaf = GDT_PA0 | GDT_LEAF;
    write64(machine, GDT_PA0 + 0x100, noncanonical);
    SkrX64SystemState state;
    SkrX64RunResult result;

    for (unsigned memory = 0; memory <= 1; ++memory) {
        const uint64_t entry = memory ? rip : CODE_VA + INDIRECT_CALL_REGISTER;
        state = initial_state(entry, rsp, 0);
        state.registers[3] = pointer;
        state.registers[11] = noncanonical;
        const SkrX64SystemState before = state;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_EXECUTION_FAILED);
        assert(!result.instructions && !result.exception_entries && state.rip == entry);
        assert(result.memory_status == SKR_MACHINE_RANGE && result.memory_address == noncanonical);
        assert(state.rflags == RFLAGS && !memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(machine, leaf_address(GDT_VA0), 8) == source_leaf);
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);
    }

    state = initial_state(rip, rsp, 0);
    state.registers[3] = STACK_VA1 - 4;
    write64(machine, leaf_address(STACK_VA1), 0);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, rsp, STACK_VA1, 0);
    assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);

    write64(machine, GDT_PA0 + 0x100, target);
    state = initial_state(rip, rsp, 3);
    state.registers[3] = pointer;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && !result.instructions);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && state.cr2 == pointer);
    assert(result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER));
    assert(state.rip == rip && state.registers[4] == rsp && state.rflags == RFLAGS);
    assert(read_le(machine, leaf_address(GDT_VA0), 8) == source_leaf);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);

    const uint64_t split_rsp = STACK_VA1 + 4;
    state = initial_state(rip, split_rsp, 0);
    state.registers[3] = pointer;
    write64(machine, leaf_address(STACK_VA1), stack1_leaf & ~PTE_WRITE);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, rip, split_rsp, STACK_VA1, SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_WRITE);
    assert(result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(read_le(machine, leaf_address(GDT_VA0), 8) == source_leaf);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == stack0_leaf);
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (stack1_leaf & ~PTE_WRITE));
    assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);

    write64(machine, leaf_address(STACK_VA1), stack1_leaf);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && state.registers[4] == split_rsp - 8);
    assert(read_le(machine, leaf_address(GDT_VA0), 8) == (source_leaf | PTE_ACCESSED));
    assert(read_le(machine, leaf_address(STACK_VA0), 8) == (stack0_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read_le(machine, leaf_address(STACK_VA1), 8) == (stack1_leaf | PTE_ACCESSED | PTE_DIRTY));
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)(rip + 2));
    assert(read_le(machine, STACK_PA1, 4) == ((rip + 2) >> 32));
}

static void verify_indirect_call_deferred_fetch(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t target = CODE_VA + PAGE;
    const uint64_t rip = target - 16;
    const uint64_t rsp = STACK_VA0 + 0x400;
    assert(skr_machine_map_ram(&fixture.machine, CODE_PA + PAGE - 16,
                               fixture.code + INDIRECT_CALL_STACK, 16,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    write64(machine, STACK_PA0 + 0x400, target);
    SkrX64SystemState state = initial_state(rip, rsp, 0);
    SkrX64RunResult result;

    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && state.registers[4] == rsp - 8);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == rip + 3);
    assert(run_at(&fixture, rip, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_unhandled_fault(&state, &result, target, rsp - 8, target,
                           SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION);
    assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == rip + 3);
}

static int observe_stack_mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t size) {
    (void)offset;
    unsigned *calls = context;
    ++*calls;
    memset(bytes, 0, size);
    return 1;
}

static int observe_stack_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    (void)offset;
    (void)bytes;
    (void)size;
    unsigned *calls = context;
    ++*calls;
    return 1;
}

static void verify_indirect_call_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + INDIRECT_CALL_MEMORY;
    const uint64_t physical = UINT64_C(0x870000000);
    const uint64_t mmio = STACK_GUARD + 0x400;
    const uint64_t target = CODE_VA + SUBROUTINE;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                                &calls, observe_stack_mmio_read,
                                observe_stack_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    write64(machine, STACK_PA1 + 0x400, target);
    for (unsigned source_is_mmio = 0; source_is_mmio <= 1; ++source_is_mmio) {
        uint64_t rsp = source_is_mmio ? STACK_VA0 + 0x400 : mmio + 8;
        SkrX64SystemState state = initial_state(rip, rsp, 0);
        state.registers[3] = source_is_mmio ? mmio : STACK_VA1 + 0x400;
        const SkrX64SystemState before = state;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == mmio);
        assert(result.memory_width == 8 && !result.instructions && !result.mmio_accesses && !calls);
        assert(state.rip == rip && state.rflags == RFLAGS && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
        assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
        assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
        assert(read_le(machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
        assert(read_le(machine, STACK_PA0 + 0x3f8, 8) == SENTINEL);
        assert(read_le(machine, STACK_PA1 + 0x400, 8) == target);
    }
}

static void verify_indirect_jump_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t rip = CODE_VA + INDIRECT_JUMP_BASE;
    const uint64_t physical = UINT64_C(0x870000000);
    const uint64_t mmio = STACK_GUARD + 0x400;
    const uint64_t target = CODE_VA + JMP_TARGET;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
                               &calls, observe_stack_mmio_read, observe_stack_mmio_write) ==
           SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    write64(machine, STACK_PA1 + 0x400, target);
    SkrX64SystemState state = initial_state(rip, mmio + 8, 0);
    state.registers[3] = mmio;
    SkrX64SystemState before = state;
    SkrX64RunResult result;

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == mmio);
    assert(result.memory_width == 8 && !result.instructions && !result.mmio_accesses && !calls);
    assert(state.rip == rip && !memcmp(state.registers, before.registers, sizeof state.registers));
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));

    state.registers[3] = STACK_VA1 + 0x400;
    before = state;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == target && !result.mmio_accesses && !calls);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
    assert(read_le(machine, STACK_PA1 + 0x400, 8) == target);
}

static void verify_application_indirect_call_boundary(SkrX64RunMode mode) {
    const unsigned entries[] = {INDIRECT_CALL_REGISTER, INDIRECT_CALL_STACK};
    for (size_t sample = 0; sample < sizeof entries / sizeof entries[0]; ++sample) {
        SkrX64RunResult result;
        assert(skr_x64_run_code(guest_code + entries[sample], 3, CODE_VA, CODE_VA, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && !result.machine.registers[4] && result.guest_pc == CODE_VA);
    }
}

static void verify_leave_split_fault_and_retry(SkrX64RunMode mode) {
    const struct { unsigned opcode, length, width; uint64_t value; } cases[] = {
        {LEAVE_QWORD, 1, 8, UINT64_C(0x5bc25fa3cc7e90e4)},
        {LEAVE_WORD, 2, 2, UINT64_C(0xb17e)}
    };
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint64_t rip = CODE_VA + cases[sample].opcode;
        const unsigned width = cases[sample].width;
        const unsigned fragment = width / 2;
        const unsigned shift = 8 * fragment;
        const uint64_t first_slot = STACK_PA0 + PAGE - fragment;
        const uint64_t value = cases[sample].value;
        const uint64_t rbp = STACK_VA1 - fragment;
        const uint64_t rsp = STACK_VA0 + 0x830;
        const uint64_t readable = STACK_PA1 | (STACK_LEAF & ~PTE_WRITE);
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            Fixture fixture;
            init_fixture(&fixture);
            const SkrMachine *machine = &fixture.machine;
            const uint64_t denied = cpl ? readable & ~PTE_USER : 0;
            const uint32_t error = cpl ? SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_USER : 0;
            assert(skr_machine_write_le(machine, first_slot, fragment, value) == SKR_MACHINE_OK);
            assert(skr_machine_write_le(machine, STACK_PA1, fragment, value >> shift) == SKR_MACHINE_OK);
            write64(machine, leaf_address(STACK_VA1), denied);

            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            state.registers[5] = rbp;
            state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
            const SkrX64SystemState before = state;
            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!result.instructions && !result.exception_entries && state.rip == rip);
            assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
            assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == error);
            assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
            assert(result.memory_address == STACK_VA1 && result.memory_width == width);
            assert(!memcmp(state.registers, before.registers, sizeof state.registers));
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) == denied);

            write64(machine, leaf_address(STACK_VA1), readable);
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
            assert(state.registers[4] == rbp + width);
            assert(state.registers[5] == (width == 2 ? (rbp & ~UINT64_C(0xffff)) | value : value));
            assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
            assert(state.cs == before.cs && state.ss == before.ss);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF | PTE_ACCESSED));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) == (readable | PTE_ACCESSED));
            assert((read_le(machine, first_slot, fragment) | (read_le(machine, STACK_PA1, fragment) << shift)) == value);
            assert(read_le(machine, first_slot - 1, 1) == 0xa5 && read_le(machine, STACK_PA1 + fragment, 1) == 0xa5);
        }

        SkrX64RunResult result;
        const uint8_t *entry = guest_code + cases[sample].opcode;
        assert(skr_x64_run_code(entry, cases[sample].length, rip, rip, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == rip);
    }
}

static void verify_leave_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t physical = UINT64_C(0x890000000);
    const uint64_t mmio = STACK_GUARD + 0x100;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_READ,
                                &calls, observe_stack_mmio_read, NULL) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    const uint64_t rip = CODE_VA + LEAVE_QWORD;
    SkrX64SystemState state = initial_state(rip, STACK_VA0 + 0x180, 0);
    state.registers[5] = mmio;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !result.mmio_accesses && !calls && state.rip == rip);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == mmio && result.memory_width == 8);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
}

static void verify_pushf_split_faults_and_retry(SkrX64RunMode mode) {
    const struct { unsigned opcode, length, width; } cases[] = {{PUSHFQ, 1, 8}, {PUSHF, 2, 2}};
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        const uint64_t rip = CODE_VA + cases[sample].opcode;
        const unsigned width = cases[sample].width;
        const unsigned fragment = width / 2;
        const uint64_t rsp = STACK_VA1 + fragment;
        for (unsigned cpl = 0; cpl <= 3; cpl += 3) {
            Fixture fixture;
            init_fixture(&fixture);
            const SkrMachine *machine = &fixture.machine;
            SkrX64SystemState state = initial_state(rip, rsp, cpl);
            state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
            state.defined_flags &= ~(UINT64_C(1) << USIR_FLAG_PARITY);
            const SkrX64SystemState before = state;
            SkrX64RunResult result;

            for (unsigned present = 0; present <= 1; ++present) {
                const uint64_t denied = present ? STACK_PA1 | (STACK_LEAF & ~PTE_WRITE) : 0;
                const uint32_t error = SKR_X64_MMU_PF_WRITE | (cpl ? SKR_X64_MMU_PF_USER : 0) |
                                       (present ? SKR_X64_MMU_PF_PRESENT : 0);
                write64(machine, leaf_address(STACK_VA1), denied);
                assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
                assert(!result.instructions && !result.exception_entries && state.rip == rip);
                assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE && result.interrupt_vector == PF_VECTOR);
                assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == error);
                assert(state.cr2 == STACK_VA1 && result.mmu.linear_address == STACK_VA1);
                assert(result.memory_address == STACK_VA1 && result.memory_width == width);
                assert(!memcmp(state.registers, before.registers, sizeof state.registers));
                assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
                assert(state.cs == before.cs && state.ss == before.ss && !state.page_fault_active);
                assert(read_le(machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));
                assert(read_le(machine, leaf_address(STACK_VA1), 8) == denied);
                assert(read_le(machine, STACK_PA0 + PAGE - 8, 8) == SENTINEL);
                assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
            }

            write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
            uint64_t expected_registers[16];
            memcpy(expected_registers, before.registers, sizeof expected_registers);
            expected_registers[4] = rsp - width;
            assert(!memcmp(state.registers, expected_registers, sizeof state.registers));
            assert(state.rflags == RFLAGS && state.defined_flags == before.defined_flags);
            assert(state.cs == before.cs && state.ss == before.ss && state.cr2 == STACK_VA1);
            const uint64_t first_slot = STACK_PA0 + PAGE - fragment;
            const uint64_t saved = read_le(machine, first_slot, fragment) |
                                   (read_le(machine, STACK_PA1, fragment) << (fragment * 8));
            assert(saved == RFLAGS);
            assert(read_le(machine, first_slot - 1, 1) == 0xa5);
            assert(read_le(machine, STACK_PA1 + fragment, 1) == 0xa5);
            assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
            assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
                   (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
        }

        SkrX64RunResult result;
        const uint8_t *entry = guest_code + cases[sample].opcode;
        assert(skr_x64_run_code(entry, cases[sample].length, rip, rip, 1, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == rip);
    }
}

static void verify_pushf_ram_only(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t physical = UINT64_C(0x890000000);
    const uint64_t mmio = STACK_GUARD + 0x180;
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, physical, PAGE, SKR_MACHINE_WRITE,
                                &calls, NULL, observe_stack_mmio_write) == SKR_MACHINE_OK);
    write64(machine, leaf_address(STACK_GUARD), physical | STACK_LEAF);
    const uint64_t rip = CODE_VA + PUSHFQ;
    SkrX64SystemState state = initial_state(rip, mmio + 8, 0);
    state.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(!result.instructions && !result.mmio_accesses && !calls && state.rip == rip);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.mmu_status == SKR_X64_MMU_OK);
    assert(result.memory_address == mmio && result.memory_width == 8);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(machine, leaf_address(STACK_GUARD), 8) == (physical | STACK_LEAF));
}

static void verify_movs_widths_and_segments(SkrX64RunMode mode) {
    const struct { unsigned instruction, length, width; uint64_t base; unsigned count; } cases[] = {
        {MOVS_BYTE, 1, 1, 0, 0}, {MOVS_WORD, 2, 2, 0, 0},
        {MOVS_DWORD, 1, 4, 0, 0}, {MOVS_QWORD, 2, 8, 0, 0},
        {MOVS_FS, 2, 1, GDT_VA0, 0}, {MOVS_GS, 2, 1, GDT_VA1, 0},
        {REP_MOVS_WORD, 3, 2, 0, 2}, {REP_MOVS_DWORD, 2, 4, 0, 2}
    };
    const size_t offset = 0x100;
    const uint64_t source_value = UINT64_C(0x9b437611eadda268);
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        Fixture fixture;
        init_fixture(&fixture);
        write64(&fixture.machine, GDT_PA0 + offset, source_value ^ 0xffu);
        write64(&fixture.machine, GDT_PA1 + offset, source_value);
        uint64_t source = cases[sample].base ? offset : GDT_VA1 + offset;
        uint64_t destination = STACK_VA0 + offset;
        const uint64_t rip = CODE_VA + cases[sample].instruction;
        SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
        state.rflags &= ~RFLAGS_DF;
        state.segment_bases.fs = GDT_VA0;
        state.segment_bases.gs = GDT_VA1;
        state.registers[1] = cases[sample].count;
        state.registers[6] = source;
        state.registers[7] = destination;
        SkrX64RunResult result;
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
        unsigned copied = cases[sample].width * (cases[sample].count ? cases[sample].count : 1);
        assert(state.registers[1] == 0 && state.registers[6] == source + copied);
        assert(state.registers[7] == destination + copied && state.rflags == (RFLAGS & ~RFLAGS_DF));
        uint64_t expected = cases[sample].base == GDT_VA0 ? source_value ^ 0xffu : source_value;
        uint64_t mask = UINT64_MAX >> (64 - 8 * copied);
        assert(read_le(&fixture.machine, STACK_PA0 + offset, 8) == ((expected & mask) | (SENTINEL & ~mask)));
    }
}

static void verify_rep_movs_direction_and_zero_count(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const size_t offset = 0x100;
    const uint64_t buffer = STACK_VA0 + offset;
    const uint64_t rip = CODE_VA + REP_MOVS_BYTE;
    const uint8_t input[] = {0x13, 0x28, 0x37, 0x4b, 0x56};
    const uint8_t copied[] = {0x4b, 0x4b, 0x4b, 0x4b, 0x56};
    memcpy(fixture.stack[0] + offset, input, sizeof input);
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.registers[1] = 3;
    state.registers[6] = buffer + 3;
    state.registers[7] = buffer + 2;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2 && state.rflags == RFLAGS);
    assert(state.registers[1] == 0 && state.registers[6] == buffer && state.registers[7] == buffer - 1);
    assert(!memcmp(fixture.stack[0] + offset, copied, sizeof copied));

    const uint64_t source = UINT64_C(0x0000800000000000);
    const uint64_t destination = UINT64_C(0xffff7fffffffffff);
    state = initial_state(rip, STACK_VA1, 0);
    state.registers[6] = source;
    state.registers[7] = destination;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2 && state.rflags == RFLAGS);
    assert(!state.cr2 && state.registers[1] == 0 && state.registers[6] == source && state.registers[7] == destination);
}

static void verify_rep_movs_split_fault_and_resume(SkrX64RunMode mode) {
    const uint64_t first = UINT64_C(0x1020304050607080);
    const uint64_t second = UINT64_C(0xf1e2d3c4b5a69788);
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t source = GDT_VA1 + 0x100;
    const uint64_t destination = STACK_VA1 - 12;
    const uint64_t rip = CODE_VA + REP_MOVS_QWORD;
    write64(machine, GDT_PA1 + 0x100, first);
    write64(machine, GDT_PA1 + 0x108, second);
    write64(machine, leaf_address(STACK_VA1), 0);

    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[1] = 2;
    state.registers[6] = source;
    state.registers[7] = destination;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.instructions == 0 && state.rip == rip && state.rflags == (RFLAGS & ~RFLAGS_DF));
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu.page_fault_error == SKR_X64_MMU_PF_WRITE && state.cr2 == STACK_VA1);
    assert(result.mmu.linear_address == STACK_VA1 && result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(state.registers[1] == 1 && state.registers[6] == source + 8 && state.registers[7] == destination + 8);
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);

    write64(machine, GDT_PA1 + 0x100, 0);
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3 && state.rflags == (RFLAGS & ~RFLAGS_DF));
    assert(state.registers[1] == 0 && state.registers[6] == source + 16 && state.registers[7] == destination + 16);
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)second);
    assert(read_le(machine, STACK_PA1, 4) == second >> 32);
    assert(read_le(machine, STACK_PA1 + 4, 4) == (uint32_t)SENTINEL);
}

static void verify_rep_movs_work_quantum(SkrX64RunMode mode) {
    enum { QUANTUM = 1024, START = 0x100 };
    Fixture fixture;
    init_fixture(&fixture);
    memset(fixture.gdt[1] + START, 0x3c, QUANTUM + 1);
    const uint64_t rip = CODE_VA + REP_MOVS_BYTE;
    const uint64_t source = GDT_VA1 + START;
    const uint64_t destination = STACK_VA0 + START;
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[1] = QUANTUM + 1;
    state.registers[6] = source;
    state.registers[7] = destination;

    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 0 && state.rip == rip);
    assert(state.registers[1] == 1 && state.registers[6] == source + QUANTUM);
    assert(state.registers[7] == destination + QUANTUM);
    assert(!memcmp(fixture.gdt[1] + START, fixture.stack[0] + START, QUANTUM));
    assert(fixture.stack[0][START + QUANTUM] == 0xa5);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2);
    assert(state.registers[1] == 0 && state.registers[6] == source + QUANTUM + 1);
    assert(state.registers[7] == destination + QUANTUM + 1 && fixture.stack[0][START + QUANTUM] == 0x3c);
}

static void verify_stos_widths_and_direction(SkrX64RunMode mode) {
    const struct { unsigned instruction, length, width, repeat; } cases[] = {
        {STOS_BYTE, 1, 1, 0}, {STOS_WORD, 2, 2, 0}, {STOS_DWORD, 1, 4, 0}, {STOS_QWORD, 2, 8, 0},
        {REP_STOS_BYTE, 2, 1, 1}, {REP_STOS_WORD, 3, 2, 1},
        {REP_STOS_DWORD, 2, 4, 1}, {REP_STOS_QWORD, 3, 8, 1}
    };
    const uint64_t accumulator = UINT64_C(0x1765423bfc9ea86d);
    const uint64_t unused_rsi = UINT64_C(0x0000800000000000);
    const size_t start = 0x100;
    for (size_t sample = 0; sample < sizeof cases / sizeof cases[0]; ++sample) {
        for (unsigned backward = 0; backward <= 1; ++backward) {
            Fixture fixture;
            init_fixture(&fixture);
            unsigned width = cases[sample].width;
            size_t offset = start + (backward ? width : 0);
            const uint64_t rip = CODE_VA + cases[sample].instruction;
            SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
            if (!backward) state.rflags &= ~RFLAGS_DF;
            state.registers[0] = accumulator;
            state.registers[1] = cases[sample].repeat ? 2 : width == 1 ? 0 : UINT64_C(0xff00123456780000);
            state.registers[6] = unused_rsi;
            state.registers[7] = STACK_VA0 + offset;
            SkrX64SystemState expected = state;
            const size_t elements = cases[sample].repeat ? 2 : 1;
            const size_t written = elements * width;
            expected.registers[7] = STACK_VA0 + (backward ? offset - written : offset + written);
            if (cases[sample].repeat) expected.registers[1] = 0;
            uint8_t bytes[2 * 8 + 2];
            memset(bytes, 0xa5, sizeof bytes);
            for (size_t element = 0; element < elements; ++element) {
                size_t index = backward ? offset - element * width : offset + element * width;
                for (unsigned byte = 0; byte < width; ++byte)
                    bytes[index - start + 1 + byte] = (uint8_t)(accumulator >> (byte * 8));
            }

            SkrX64RunResult result;
            assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(result.instructions == 1 && state.rip == rip + cases[sample].length);
            assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
            assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
            assert(!memcmp(fixture.stack[0] + start - 1, bytes, sizeof bytes));
            assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) ==
                   (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
            assert(read_le(&fixture.machine, leaf_address(STACK_VA1), 8) == (STACK_PA1 | STACK_LEAF));
        }
    }
}

static void verify_rep_stos_split_fault_and_resume(SkrX64RunMode mode) {
    const uint64_t first = UINT64_C(0x1020304050607080);
    const uint64_t second = UINT64_C(0xf1e2d3c4b5a69788);
    const uint64_t rip = CODE_VA + REP_STOS_QWORD;
    const uint64_t rsp = STACK_VA1 + 0x100;
    const uint64_t destination = STACK_VA1 - 12;
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    write64(machine, leaf_address(STACK_VA1), 0);

    SkrX64SystemState state = initial_state(rip, rsp, 0);
    state.rflags &= ~RFLAGS_DF;
    state.registers[0] = first;
    state.registers[1] = 2;
    state.registers[6] = UINT64_C(0x0000800000000000);
    state.registers[7] = destination;
    SkrX64SystemState expected = state;
    expected.registers[1] = 1;
    expected.registers[7] += 8;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && !result.exception_entries && result.interrupt_vector == PF_VECTOR);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.page_fault_error == SKR_X64_MMU_PF_WRITE);
    assert(result.mmu.linear_address == STACK_VA1 && result.memory_address == STACK_VA1 && result.memory_width == 8);
    assert(state.cr2 == STACK_VA1 && state.rip == rip && state.rflags == expected.rflags);
    assert(state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)SENTINEL);
    assert(read_le(machine, STACK_PA1, 8) == SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA0), 8) ==
           (STACK_PA0 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
    assert(!read_le(machine, leaf_address(STACK_VA1), 8));

    /* A different accumulator distinguishes the resumed element from the committed one. */
    state.registers[0] = second;
    expected.registers[0] = second;
    expected.registers[1] = 0;
    expected.registers[7] += 8;
    write64(machine, leaf_address(STACK_VA1), STACK_PA1 | STACK_LEAF);
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 3 && state.rflags == expected.rflags);
    assert(state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(read_le(machine, STACK_PA0 + PAGE - 12, 8) == first);
    assert(read_le(machine, STACK_PA0 + PAGE - 4, 4) == (uint32_t)second);
    assert(read_le(machine, STACK_PA1, 4) == second >> 32);
    assert(read_le(machine, STACK_PA1 + 4, 4) == (uint32_t)SENTINEL);
    assert(read_le(machine, leaf_address(STACK_VA1), 8) ==
           (STACK_PA1 | STACK_LEAF | PTE_ACCESSED | PTE_DIRTY));
}

static void verify_rep_stos_zero_count_and_quantum(SkrX64RunMode mode) {
    enum { QUANTUM = 1024, START = 0x100 };
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t rip = CODE_VA + REP_STOS_BYTE;
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.registers[0] = UINT64_C(0x1765423bfc9ea86d);
    state.registers[6] = UINT64_C(0x0000800000000000);
    state.registers[7] = UINT64_C(0xffff7fffffffffff);
    SkrX64SystemState expected = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2 && !state.cr2);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    assert(read_le(&fixture.machine, leaf_address(STACK_VA0), 8) == (STACK_PA0 | STACK_LEAF));

    state.rip = rip;
    state.rflags &= ~RFLAGS_DF;
    state.registers[1] = QUANTUM + 1;
    state.registers[7] = STACK_VA0 + START;
    expected = state;
    expected.registers[1] = 1;
    expected.registers[7] += QUANTUM;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!result.instructions && state.rip == rip);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    uint8_t bytes[QUANTUM + 2];
    memset(bytes, 0x6d, QUANTUM);
    bytes[QUANTUM] = bytes[QUANTUM + 1] = 0xa5;
    assert(!memcmp(fixture.stack[0] + START, bytes, sizeof bytes));

    expected.registers[1] = 0;
    ++expected.registers[7];
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == rip + 2);
    assert(state.rflags == expected.rflags && state.defined_flags == expected.defined_flags);
    assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    bytes[QUANTUM] = 0x6d;
    assert(!memcmp(fixture.stack[0] + START, bytes, sizeof bytes));
}

static int observe_stos_mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    (void)offset;
    (void)bytes;
    (void)size;
    ++*(unsigned *)context;
    return 1;
}

static void verify_stos_ram_only(SkrX64RunMode mode) {
    const uint64_t mmio_pa = UINT64_C(0x880000000);
    Fixture fixture;
    init_fixture(&fixture);
    unsigned calls = 0;
    assert(skr_machine_map_mmio(&fixture.machine, mmio_pa, PAGE, SKR_MACHINE_WRITE,
                                &calls, NULL, observe_stos_mmio_write) == SKR_MACHINE_OK);
    write64(&fixture.machine, leaf_address(STACK_GUARD), mmio_pa | STACK_LEAF);
    const uint64_t rip = CODE_VA + STOS_BYTE;
    SkrX64SystemState state = initial_state(rip, STACK_VA1, 0);
    state.registers[0] = 0x6d;
    state.registers[1] = 7;
    state.registers[6] = UINT64_C(0x0000800000000000);
    state.registers[7] = STACK_GUARD;
    const SkrX64SystemState before = state;
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && result.memory_address == STACK_GUARD);
    assert(result.memory_width == 1 && result.mmu_status == SKR_X64_MMU_OK);
    assert(!calls && !result.mmio_accesses && !result.instructions && state.rip == rip);
    assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
    assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    assert(read_le(&fixture.machine, leaf_address(STACK_GUARD), 8) == (mmio_pa | STACK_LEAF));
}

static void verify_application_ret_stays_terminal(SkrX64RunMode mode) {
    const uint8_t near_ret[] = {0xc3};
    SkrX64RunResult result;
    assert(skr_x64_run_code(near_ret, sizeof near_ret, CODE_VA, CODE_VA, 1, mode, &result) == SKR_X64_RUN_OK);
    assert(result.instructions == 1 && result.guest_pc == CODE_VA + sizeof near_ret);
    assert(result.machine.registers[4] == 0);
}

static void verify_moffs32(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t address = STACK_VA1 + 1;
    fixture.code[0] = 0xa3;
    for (unsigned i = 0; i < 8; ++i)
        fixture.code[1+i] = (uint8_t)(address >> (8*i));
    memcpy(fixture.code+9, fixture.code, 9);
    fixture.code[9] = 0xa1;
    SkrX64SystemState state = initial_state(CODE_VA, STACK_VA1, 3);
    state.registers[0] = UINT64_C(0xfedcba9887654321);
    SkrX64SystemState expected = state;
    SkrX64RunResult result;
    for (unsigned step = 0; step < 2; ++step) {
        assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.instructions == 1);
        expected.rip += 9;
        if (step == 1) expected.registers[0] = UINT64_C(0x87654321);
        assert(state.rip == expected.rip && state.rflags == expected.rflags);
        assert(state.defined_flags == expected.defined_flags);
        assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
        assert(read_le(&fixture.machine, STACK_PA1, 8) == UINT64_C(0xa5a5a587654321a5));
    }
}

static void verify_moffs64(SkrX64RunMode mode) {
    for (unsigned missing = 0; missing <= 1; ++missing) {
        Fixture fixture;
        init_fixture(&fixture);
        uint64_t address = (missing ? STACK_GUARD : STACK_VA1) - 4;
        fixture.code[0] = 0x48;
        fixture.code[1] = 0xa1;
        for (unsigned i = 0; i < 8; ++i)
            fixture.code[2+i] = (uint8_t)(address >> (8*i));
        write64(&fixture.machine, STACK_PA0 + PAGE - 8, UINT64_C(0x7654321000000000));
        write64(&fixture.machine, STACK_PA1, UINT64_C(0xfedcba98));
        SkrX64SystemState state = initial_state(CODE_VA, STACK_VA1, 3);
        state.registers[0] = SENTINEL;
        SkrX64SystemState expected = state;
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture, &state, 1, mode, &result);
        if (missing) {
            assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 0);
            assert(result.mmu.linear_address == STACK_GUARD);
        } else {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
            expected.rip += 10;
            expected.registers[0] = UINT64_C(0xfedcba9876543210);
        }
        assert(state.rip == expected.rip && state.rflags == expected.rflags);
        assert(state.defined_flags == expected.defined_flags);
        assert(!memcmp(state.registers, expected.registers, sizeof state.registers));
    }
}

static void verify_moffs64_store(SkrX64RunMode mode) {
    for (unsigned readonly = 0; readonly <= 1; ++readonly) {
        Fixture fixture;
        init_fixture(&fixture);
        uint64_t address = STACK_VA1 - 4;
        fixture.code[0] = 0x48;
        fixture.code[1] = 0xa3;
        for (unsigned i = 0; i < 8; ++i)
            fixture.code[2+i] = (uint8_t)(address >> (8*i));
        if (readonly)
            write64(&fixture.machine, leaf_address(STACK_VA1), STACK_PA1 | (STACK_LEAF & ~PTE_WRITE));
        SkrX64SystemState state = initial_state(CODE_VA, STACK_VA1, 3);
        state.registers[0] = UINT64_C(0xfedcba9876543210);
        SkrX64SystemState before = state;
        SkrX64RunResult result;
        SkrX64RunStatus status = run(&fixture, &state, 1, mode, &result);
        if (readonly) {
            assert(status != SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 0);
            assert(result.mmu.linear_address == STACK_VA1 && result.mmu.page_fault_error == 7);
            assert(state.rip == before.rip);
            assert(read_le(&fixture.machine, STACK_PA0+PAGE-4, 4) == UINT32_C(0xa5a5a5a5));
            assert(read_le(&fixture.machine, STACK_PA1, 4) == UINT32_C(0xa5a5a5a5));
        } else {
            assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == 1);
            assert(state.rip == before.rip + 10);
            assert(read_le(&fixture.machine, STACK_PA0+PAGE-4, 4) == UINT32_C(0x76543210));
            assert(read_le(&fixture.machine, STACK_PA1, 4) == UINT32_C(0xfedcba98));
        }
        assert(state.rflags == before.rflags && state.defined_flags == before.defined_flags);
        assert(!memcmp(state.registers, before.registers, sizeof state.registers));
    }
}

static void verify_stack(SkrX64RunMode mode) {
    verify_moffs32(mode);
    verify_moffs64(mode);
    verify_moffs64_store(mode);
    verify_push_call_and_return(mode, 0);
    verify_push_call_and_return(mode, 3);
    verify_push_call_write_faults(mode);
    verify_backward_call(mode);
    verify_noncanonical_near_targets(mode);
    verify_far_return_stack_read_fault(mode);
    verify_far_return_descriptor_fault(mode);
    verify_pop_register(mode);
    verify_popfq_privilege(mode);
    verify_popfq_precise_faults(mode);
    verify_register_jump(mode);
    verify_register_jump_deferred_fetch(mode);
    verify_indirect_jump_memory(mode);
    verify_indirect_jump_precise_faults(mode);
    verify_indirect_jump_deferred_fetch(mode);
    verify_indirect_jump_ram_only(mode);
    verify_indirect_call_round_trip(mode);
    verify_indirect_call_precise_faults(mode);
    verify_indirect_call_deferred_fetch(mode);
    verify_indirect_call_ram_only(mode);
    verify_application_indirect_call_boundary(mode);
    verify_leave_split_fault_and_retry(mode);
    verify_leave_ram_only(mode);
    verify_pushf_split_faults_and_retry(mode);
    verify_pushf_ram_only(mode);
    verify_signed_dword_division(mode);
    verify_divide_error_and_retry(mode);
    verify_unsigned_qword_division(mode);
    verify_qword_multiplication(mode);
    verify_unsigned_dword_division(mode);
    verify_signed_memory_dword_division(mode);
    verify_unsigned_qword_divide_error_and_retry(mode);
    verify_movs_widths_and_segments(mode);
    verify_rep_movs_direction_and_zero_count(mode);
    verify_rep_movs_split_fault_and_resume(mode);
    verify_rep_movs_work_quantum(mode);
    verify_stos_widths_and_direction(mode);
    verify_rep_stos_split_fault_and_resume(mode);
    verify_rep_stos_zero_count_and_quantum(mode);
    verify_stos_ram_only(mode);
    verify_application_ret_stays_terminal(mode);
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1],"--write-efi-page-probe")) {
        verify_registered_efi_pages(argv[2]);
        return 0;
    }
    if (argc != 1) return 2;
    verify_efi_page_errors();
    verify_efi_boundary_backing();
    verify_exact_code_pages();
    verify_registered_efi_pages(NULL);
    puts("EFI page registry: guest allocation, RAM access, maps and release: PASS");
    verify_efi_pe_map_roundtrip();
    puts("AMD64 PE32+ EFI guest: GetMemoryMap retry and descriptor verification: PASS");
    verify_efi_get_memory_map();
    puts("AMD64 EFI GetMemoryMap: short buffer and one RAM descriptor: PASS");
    verify_stack(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> stack transfers, MOVS and precise faults: PASS");
    puts("AMD64 system -> USIR -> POPFQ privilege and register JMP: PASS");
    puts("AMD64 system -> USIR -> indirect memory JMP and precise faults: PASS");
    puts("AMD64 system -> USIR -> indirect CALL, restart and deferred fetch: PASS");
    puts("AMD64 system -> USIR -> LEAVE widths and precise stack faults: PASS");
    puts("AMD64 system -> USIR -> PUSHFQ/PUSHF flags and precise stack faults: PASS");
    puts("AMD64 system -> USIR -> signed dword division and precise divide error: PASS");
    puts("AMD64 system -> USIR -> unsigned qword division and precise divide error: PASS");
    puts("AMD64 qword MUL/IMUL full products, source aliases and flags: PASS");
    puts("AMD64 system -> USIR -> unsigned dword division and precise divide error: PASS");
    puts("AMD64 signed memory dword IDIV with precise read and divide faults: PASS");
    puts("AMD64 system -> USIR -> STOS widths, restart and work quantum: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_stack(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> stack transfers, MOVS and precise faults: PASS");
        puts("AMD64 system -> AArch64 -> POPFQ privilege and register JMP: PASS");
        puts("AMD64 system -> AArch64 -> indirect memory JMP and precise faults: PASS");
        puts("AMD64 system -> AArch64 -> indirect CALL, restart and deferred fetch: PASS");
        puts("AMD64 system -> AArch64 -> LEAVE widths and precise stack faults: PASS");
        puts("AMD64 system -> AArch64 -> PUSHFQ/PUSHF flags and precise stack faults: PASS");
        puts("AMD64 system -> AArch64 -> signed dword division and precise divide error: PASS");
        puts("AMD64 system -> AArch64 -> unsigned qword division and precise divide error: PASS");
        puts("AMD64 system -> AArch64 -> STOS widths, restart and work quantum: PASS");
    }
    return 0;
}
