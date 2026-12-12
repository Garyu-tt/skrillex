/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE_SIZE = 4096,
    BOOT_READ_OFFSET = 3,
    FAR_JUMP_OFFSET = 5,
    FAR_TARGET = 32,
    MOV_SS_OFFSET = 35,
    SHADOW_JUMP_OFFSET = 37,
    RESUME_OFFSET = 40,
    AFTER_HLT_OFFSET = 47,
    HANDLER_OFFSET = 64,
    HANDLER_ISR_OFFSET = 70,
    HANDLER_IRET_OFFSET = 86,
    STARTUP_CLEAR_OFFSET = 112,
    STARTUP_CLEAR_FS = STARTUP_CLEAR_OFFSET + 8,
    STARTUP_CLEAR_GS = STARTUP_CLEAR_OFFSET + 10,
    STARTUP_READBACK = STARTUP_CLEAR_OFFSET + 12,
    STARTUP_END = STARTUP_READBACK + 22,
    DATA_LOAD_OFFSET = 176,
    DATA_FS_LOAD = DATA_LOAD_OFFSET + 4,
    DATA_GS_LOAD = DATA_LOAD_OFFSET + 6,
    DATA_READBACK = DATA_LOAD_OFFSET + 8,
    DATA_END = DATA_READBACK + 15,
    IRET_DATA_LOAD = 224,
    IRET_DATA_MSR = IRET_DATA_LOAD + 8,
    IRET_DATA_RETURN = IRET_DATA_MSR + 2,
    IRET_DATA_USER = 256,
    IRET_DATA_END = IRET_DATA_USER + 18,
    BOOT_CS = 8,
    BOOT_SS = 16,
    GUEST_CS = 24,
    GUEST_SS = 32,
    IRQ_CS = 40,
    BAD_CS = 48,
    BAD_SS = 56,
    FS_DATA = 64,
    GS_DATA = 72,
    GDT_LIMIT = GS_DATA + 7,
    GDTR_OFFSET = 0x80,
    IRET_DATA_FRAME = 0xe00,
    POINTER_SPLIT = 5,
    STACK_OFFSET = 0xffb,
    FRAME_SIZE = 5 * 8,
    FRAME_OFFSET = (STACK_OFFSET & ~15u) - FRAME_SIZE,
    PF_FRAME_SIZE = FRAME_SIZE + 8,
    PF_FRAME_OFFSET = (STACK_OFFSET & ~15u) - PF_FRAME_SIZE,
    IRQ_VECTOR = 0x51,
    IRQ_BIT = 1u << (IRQ_VECTOR % 32),
    IRQ_ISR = SKR_X64_LAPIC_ISR + (IRQ_VECTOR / 32) * SKR_X64_LAPIC_REGISTER_STRIDE,
    IDT_LIMIT = IRQ_VECTOR * 16 + 15
};

#define CODE_VA UINT64_C(0x0000306600000000)
#define OPERAND_VA0 (CODE_VA + PAGE_SIZE)
#define OPERAND_VA1 (CODE_VA + 2 * PAGE_SIZE)
#define GDT_VA (CODE_VA + 3 * PAGE_SIZE)
#define IDT_VA (CODE_VA + 4 * PAGE_SIZE)
#define STACK_VA (CODE_VA + 5 * PAGE_SIZE)
#define LAPIC_VA (CODE_VA + 6 * PAGE_SIZE)
#define ALIAS_GDT_VA (CODE_VA + 7 * PAGE_SIZE)
#define ALIAS_GDT_OFFSET (PAGE_SIZE - GUEST_SS)
#define ALIAS_GDT_BASE (ALIAS_GDT_VA + ALIAS_GDT_OFFSET)

#define TABLE_PA UINT64_C(0x110000000)
#define CODE_PA UINT64_C(0x210000000)
#define OPERAND_PA0 UINT64_C(0x330000000)
#define OPERAND_PA1 UINT64_C(0x420000000)
#define GDT_PA UINT64_C(0x530000000)
#define IDT_PA UINT64_C(0x640000000)
#define STACK_PA UINT64_C(0x750000000)

#define PTE_PRESENT UINT64_C(1)
#define PTE_WRITE (UINT64_C(1) << 1)
#define PTE_USER (UINT64_C(1) << 2)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_NX (UINT64_C(1) << 63)
#define DESC_ACCESSED (UINT64_C(1) << 40)
#define DESC_PRESENT (UINT64_C(1) << 47)
#define DESC_DPL3 (UINT64_C(3) << 45)
#define CODE_DESCRIPTOR UINT64_C(0x00af9a000000ffff)
#define STACK_DESCRIPTOR UINT64_C(0x00cf92000000ffff)
#define INITIAL_RFLAGS (SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | \
                        UINT64_C(0x441))
#define SELECTOR_SOURCE_HIGH UINT64_C(0x91fe2635bd8c0000)
#define FS_DESCRIPTOR_BASE UINT32_C(0x9ac4be72)
#define GS_DESCRIPTOR_BASE UINT32_C(0xc9d728a1)

static const uint8_t guest_code[] = {
    0x0f, 0x01, 0x13,                    /* lgdt [rbx] */
    [BOOT_READ_OFFSET] = 0x8c, 0xcf,     /* mov edi,cs */
    [FAR_JUMP_OFFSET] = 0x48, 0xff, 0x2a, /* jmp far [rdx] */
    0xcc,
    [FAR_TARGET] = 0x49, 0x8c, 0xc9,     /* mov r9,cs */
    [MOV_SS_OFFSET] = 0x8e, 0xd0,        /* mov ss,ax */
    [SHADOW_JUMP_OFFSET] = 0xeb, 0x01, 0xcc,
    [RESUME_OFFSET] = 0x41, 0x8c, 0xca,  /* mov r10d,cs */
    0x49, 0x8c, 0xd3,                    /* mov r11,ss */
    0xf4,                                /* hlt */
    [HANDLER_OFFSET] = 0x49, 0x8c, 0xcc, /* mov r12,cs */
    0x41, 0x8c, 0xd5,                    /* mov r13d,ss */
    [HANDLER_ISR_OFFSET] = 0x45, 0x8b, 0xb0, (uint8_t)IRQ_ISR, (uint8_t)(IRQ_ISR >> 8), 0, 0,
    0x41, 0x89, 0x88, SKR_X64_LAPIC_EOI, 0, 0, 0, /* mov [r8+EOI],ecx */
    0x8e, 0xd6,                         /* mov ss,si */
    [HANDLER_IRET_OFFSET] = 0x48, 0xcf, /* iretq */
    [STARTUP_CLEAR_OFFSET] = 0x31, 0xc0, /* xor eax,eax */
    0x8e, 0xd8,                         /* mov ds,ax */
    0x8e, 0xc0,                         /* mov es,ax */
    0x8e, 0xd0,                         /* mov ss,ax */
    [STARTUP_CLEAR_FS] = 0x8e, 0xe0,     /* mov fs,ax */
    [STARTUP_CLEAR_GS] = 0x8e, 0xe8,     /* mov gs,ax */
    [STARTUP_READBACK] = 0x49, 0x8c, 0xd8, /* mov r8,ds */
    0x41, 0x8c, 0xc1,                    /* mov r9d,es */
    0x49, 0x8c, 0xd2,                    /* mov r10,ss */
    0x41, 0x8c, 0xe3,                    /* mov r11d,fs */
    0x49, 0x8c, 0xec,                    /* mov r12,gs */
    0x41, 0xbd, 0x42, 0x6f, 0x1a, 0xd9, /* mov r13d,0xd91a6f42 */
    0xf4,
    [DATA_LOAD_OFFSET] = 0x8e, 0xd8,     /* mov ds,ax */
    0x8e, 0xc2,                          /* mov es,dx */
    [DATA_FS_LOAD] = 0x8e, 0xe3,         /* mov fs,bx */
    [DATA_GS_LOAD] = 0x8e, 0xef,         /* mov gs,di */
    [DATA_READBACK] = 0x66, 0x41, 0x8c, 0xd8, /* mov r8w,ds */
    0x66, 0x49, 0x8c, 0xc1,             /* mov r9,es with both 66 and REX.W */
    0x41, 0x8c, 0xe2,                   /* mov r10d,fs */
    0x49, 0x8c, 0xeb,                   /* mov r11,gs */
    0xf4,
    [IRET_DATA_LOAD] = 0x8e, 0xd8,       /* mov ds,ax */
    0x8e, 0xc2,                          /* mov es,dx */
    0x8e, 0xe3,                          /* mov fs,bx */
    0x8e, 0xef,                          /* mov gs,di */
    [IRET_DATA_MSR] = 0x0f, 0x30,        /* wrmsr */
    [IRET_DATA_RETURN] = 0x48, 0xcf,     /* iretq */
    [IRET_DATA_USER] = 0x41, 0x8c, 0xd8, /* mov r8d,ds */
    0x41, 0x8c, 0xc1,                    /* mov r9d,es */
    0x41, 0x8c, 0xe2,                    /* mov r10d,fs */
    0x41, 0x8c, 0xeb,                    /* mov r11d,gs */
    0x41, 0xbd, 0x42, 0x6f, 0x1a, 0xd9, /* mov r13d,0xd91a6f42 */
    [IRET_DATA_END] = 0xcc
};

static const SkrX64MmuConfig paging = {
    .cr3 = TABLE_PA, .physical_address_bits = 48, .write_protect = 1, .nx_enabled = 1
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
    uint8_t tables[4 * PAGE_SIZE];
    uint8_t code[sizeof guest_code];
    uint8_t operands[2][PAGE_SIZE];
    uint8_t gdt[PAGE_SIZE];
    uint8_t idt[PAGE_SIZE];
    uint8_t stack[PAGE_SIZE];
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

static uint64_t data_descriptor(uint32_t base) {
    return STACK_DESCRIPTOR | ((uint64_t)(base & UINT32_C(0xffffff)) << 16) |
           ((uint64_t)(base >> 24) << 56);
}

static void allow_user_fetch(const SkrMachine *machine) {
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t address = TABLE_PA + level * PAGE_SIZE + index_offset(CODE_VA, 39 - 9 * level);
        write64(machine, address, read64(machine, address) | PTE_USER);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT | PTE_USER);
}

static void write_far_pointer(Fixture *fixture, uint64_t target, uint16_t selector) {
    uint8_t pointer[10];
    for (unsigned byte = 0; byte < 8; ++byte)
        pointer[byte] = (uint8_t)(target >> (byte * 8));
    pointer[8] = (uint8_t)selector;
    pointer[9] = (uint8_t)(selector >> 8);
    memcpy(fixture->operands[0] + PAGE_SIZE - POINTER_SPLIT, pointer, POINTER_SPLIT);
    memcpy(fixture->operands[1], pointer + POINTER_SPLIT, sizeof pointer - POINTER_SPLIT);
}

static void install_gate(const SkrMachine *machine, unsigned vector, uint16_t selector) {
    const uint64_t gate = IDT_PA + vector * 16;
    const uint64_t handler = CODE_VA + HANDLER_OFFSET;
    uint64_t low = (handler & UINT64_C(0xffff)) | ((uint64_t)selector << 16) |
                   (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    write64(machine, gate, low);
    write64(machine, gate + 8, handler >> 32);
}

static void init_fixture(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    memcpy(fixture->code, guest_code, sizeof guest_code);
    memset(fixture->stack + FRAME_OFFSET - 1, 0xa5, FRAME_SIZE + 2);
    fixture->stack[FRAME_OFFSET + FRAME_SIZE] = 0x5a;
    uint8_t *gdtr = fixture->operands[0] + GDTR_OFFSET;
    gdtr[0] = (uint8_t)GDT_LIMIT;
    gdtr[1] = (uint8_t)(GDT_LIMIT >> 8);
    for (unsigned byte = 0; byte < 8; ++byte)
        gdtr[2 + byte] = (uint8_t)(GDT_VA >> (byte * 8));
    write_far_pointer(fixture, CODE_VA + FAR_TARGET, BAD_CS);

    SkrMachine *machine = &fixture->machine;
    assert(skr_machine_map_ram(machine, TABLE_PA, fixture->tables, sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(machine, CODE_PA, fixture->code, sizeof fixture->code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    const uint64_t pages[] = {OPERAND_PA0, OPERAND_PA1, GDT_PA, IDT_PA, STACK_PA};
    uint8_t *buffers[] = {fixture->operands[0], fixture->operands[1], fixture->gdt,
                          fixture->idt, fixture->stack};
    for (size_t page = 0; page < sizeof pages / sizeof pages[0]; ++page)
        assert(skr_machine_map_ram(machine, pages[page], buffers[page], PAGE_SIZE,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture->lapic, machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR, 4,
                                SKR_X64_LAPIC_SOFTWARE_ENABLE | UINT64_C(0xff)) == SKR_MACHINE_OK);

    for (unsigned level = 0; level < 3; ++level) {
        uint64_t table = TABLE_PA + level * PAGE_SIZE;
        write64(machine, table + index_offset(CODE_VA, 39 - 9 * level),
                (table + PAGE_SIZE) | PTE_PRESENT | PTE_WRITE);
    }
    write64(machine, leaf_address(CODE_VA), CODE_PA | PTE_PRESENT);
    write64(machine, leaf_address(OPERAND_VA0), OPERAND_PA0 | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(OPERAND_VA1), OPERAND_PA1 | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(IDT_VA), IDT_PA | PTE_PRESENT | PTE_NX);
    write64(machine, leaf_address(STACK_VA), STACK_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(machine, leaf_address(LAPIC_VA), SKR_X64_LAPIC_BASE | PTE_PRESENT | PTE_WRITE | PTE_NX);

    write64(machine, GDT_PA + BOOT_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + BOOT_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + GUEST_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + GUEST_SS, STACK_DESCRIPTOR);
    write64(machine, GDT_PA + IRQ_CS, CODE_DESCRIPTOR);
    write64(machine, GDT_PA + BAD_CS, CODE_DESCRIPTOR & ~DESC_PRESENT);
    write64(machine, GDT_PA + BAD_SS, STACK_DESCRIPTOR & ~DESC_PRESENT);
    write64(machine, GDT_PA + FS_DATA, data_descriptor(FS_DESCRIPTOR_BASE));
    write64(machine, GDT_PA + GS_DATA, data_descriptor(GS_DESCRIPTOR_BASE));

    install_gate(machine, IRQ_VECTOR, IRQ_CS | 3);
}

static SkrX64RunStatus run(Fixture *fixture, SkrX64SystemState *state, size_t budget,
                           SkrX64RunMode mode, SkrX64RunResult *result) {
    const SkrX64SystemConfig config = {
        .idt = {.idtr_base = IDT_VA, .limit = IDT_LIMIT, .cs = BOOT_CS, .ss = BOOT_SS},
        .lapic = &fixture->lapic
    };
    return skr_x64_run_system(&fixture->machine, &paging, &config, CODE_VA, sizeof guest_code,
                              state, budget, mode, result);
}

static void verify_frame(const Fixture *fixture) {
    const uint64_t expected[] = {
        CODE_VA + RESUME_OFFSET, GUEST_CS, INITIAL_RFLAGS, STACK_VA + STACK_OFFSET, GUEST_SS
    };
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read64(&fixture->machine, STACK_PA + FRAME_OFFSET + slot * 8) == expected[slot]);
    assert(fixture->stack[FRAME_OFFSET - 1] == 0xa5);
    assert(fixture->stack[FRAME_OFFSET + FRAME_SIZE] == 0x5a);
}

static void verify_selector_rejected(const SkrX64RunResult *result, uint16_t selector) {
    assert(!result->instructions && !result->interrupt_entries && !result->exception_entries);
    assert(result->interrupt_status == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(result->interrupt.linear_address == GDT_VA + selector);
}

static void verify_segments(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t stack_top = STACK_VA + STACK_OFFSET;
    SkrX64SystemState state = {
        .registers = {
            [0] = SELECTOR_SOURCE_HIGH | BAD_SS, [2] = OPERAND_VA1 - POINTER_SPLIT,
            [3] = OPERAND_VA0 + GDTR_OFFSET, [4] = stack_top, [6] = BOOT_SS,
            [7] = UINT64_MAX, [8] = LAPIC_VA, [9] = UINT64_MAX, [10] = UINT64_MAX,
            [11] = UINT64_MAX, [12] = UINT64_MAX, [13] = UINT64_MAX
        },
        .rip = CODE_VA,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    SkrX64RunResult result;

    const size_t legacy_offsets[] = {BOOT_READ_OFFSET, FAR_JUMP_OFFSET, MOV_SS_OFFSET};
    for (size_t index = 0; index < sizeof legacy_offsets / sizeof legacy_offsets[0]; ++index) {
        const uint64_t entry = CODE_VA + legacy_offsets[index];
        assert(skr_x64_run_machine_paged(&fixture.machine, &paging, 0, CODE_VA, sizeof guest_code,
                                        entry, state.registers, 8, mode, &result) ==
               SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!result.instructions && result.guest_pc == entry);
    }

    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + FAR_JUMP_OFFSET);
    assert(state.gdtr_loaded && state.gdtr_base == GDT_VA && state.gdtr_limit == GDT_LIMIT);
    assert(state.segments_loaded && state.cs == BOOT_CS && state.ss == BOOT_SS);
    assert(state.registers[7] == BOOT_CS && state.rflags == INITIAL_RFLAGS);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_selector_rejected(&result, BAD_CS);
    assert(state.rip == CODE_VA + FAR_JUMP_OFFSET && state.cs == BOOT_CS && state.ss == BOOT_SS);
    assert(state.rflags == INITIAL_RFLAGS && state.registers[4] == stack_top);
    assert(read64(&fixture.machine, GDT_PA + BAD_CS) == (CODE_DESCRIPTOR & ~DESC_PRESENT));

    write_far_pointer(&fixture, CODE_VA + FAR_TARGET, GUEST_CS);
    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + MOV_SS_OFFSET);
    assert(state.cs == GUEST_CS && state.ss == BOOT_SS && state.registers[9] == GUEST_CS);
    assert(read64(&fixture.machine, GDT_PA + GUEST_CS) == (CODE_DESCRIPTOR | DESC_ACCESSED));
    assert(read64(&fixture.machine, leaf_address(OPERAND_VA0)) ==
           (OPERAND_PA0 | PTE_PRESENT | PTE_NX | PTE_ACCESSED));
    assert(read64(&fixture.machine, leaf_address(OPERAND_VA1)) ==
           (OPERAND_PA1 | PTE_PRESENT | PTE_NX | PTE_ACCESSED));

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_selector_rejected(&result, BAD_SS);
    assert(state.rip == CODE_VA + MOV_SS_OFFSET && state.cs == GUEST_CS && state.ss == BOOT_SS);
    assert(state.rflags == INITIAL_RFLAGS && !state.interrupt_shadow);
    assert(state.registers[0] == (SELECTOR_SOURCE_HIGH | BAD_SS));
    assert(read64(&fixture.machine, GDT_PA + BAD_SS) == (STACK_DESCRIPTOR & ~DESC_PRESENT));

    state.registers[0] = SELECTOR_SOURCE_HIGH | GUEST_SS;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + SHADOW_JUMP_OFFSET);
    assert(state.cs == GUEST_CS && state.ss == GUEST_SS && state.interrupt_shadow == 1);
    assert(state.registers[0] == (SELECTOR_SOURCE_HIGH | GUEST_SS));
    assert(state.rflags == INITIAL_RFLAGS && state.registers[4] == stack_top);
    assert(read64(&fixture.machine, GDT_PA + GUEST_SS) == (STACK_DESCRIPTOR | DESC_ACCESSED));
    assert(read64(&fixture.machine, GDT_PA + BOOT_SS) == STACK_DESCRIPTOR);

    uint8_t stack_before[FRAME_SIZE + 2], vector;
    memcpy(stack_before, fixture.stack + FRAME_OFFSET - 1, sizeof stack_before);
    assert(skr_x64_lapic_raise(&fixture.lapic, IRQ_VECTOR));
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && !result.interrupt_entries);
    assert(state.rip == CODE_VA + RESUME_OFFSET && !state.interrupt_shadow);
    assert(skr_x64_lapic_peek(&fixture.lapic, &vector) && vector == IRQ_VECTOR);
    assert(!memcmp(stack_before, fixture.stack + FRAME_OFFSET - 1, sizeof stack_before));
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);

    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && result.interrupt_entries == 1 && result.interrupt_vector == IRQ_VECTOR);
    assert(state.rip == CODE_VA + HANDLER_ISR_OFFSET && state.cs == IRQ_CS && state.ss == GUEST_SS);
    assert(state.registers[12] == IRQ_CS && state.registers[13] == GUEST_SS);
    assert(state.registers[4] == STACK_VA + FRAME_OFFSET);
    assert(state.rflags == (INITIAL_RFLAGS & ~SKR_X64_INTERRUPT_RFLAGS_IF));
    assert(read64(&fixture.machine, GDT_PA + IRQ_CS) == (CODE_DESCRIPTOR | DESC_ACCESSED));
    verify_frame(&fixture);

    /* The handler observes ISR, sends EOI, then changes SS before returning. */
    assert(run(&fixture, &state, 3, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 3 && result.mmio_accesses == 2 && state.registers[14] == IRQ_BIT);
    assert(state.rip == CODE_VA + HANDLER_IRET_OFFSET && state.cs == IRQ_CS && state.ss == BOOT_SS);
    assert(!(state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF) && state.interrupt_shadow == 1);
    assert(read64(&fixture.machine, GDT_PA + BOOT_SS) == (STACK_DESCRIPTOR | DESC_ACCESSED));

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1 && !result.interrupt_entries);
    assert(state.rip == CODE_VA + RESUME_OFFSET && state.cs == GUEST_CS && state.ss == GUEST_SS);
    assert(state.rflags == INITIAL_RFLAGS && state.registers[4] == stack_top && !state.interrupt_shadow);
    uint64_t isr;
    assert(skr_machine_read_le(&fixture.machine, SKR_X64_LAPIC_BASE + IRQ_ISR, 4, &isr) == SKR_MACHINE_OK);
    assert(!isr && !skr_x64_lapic_peek(&fixture.lapic, &vector));
    verify_frame(&fixture);

    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 3 && state.halted && state.rip == CODE_VA + AFTER_HLT_OFFSET);
    assert(state.registers[10] == GUEST_CS && state.registers[11] == GUEST_SS);
    assert(state.segments_loaded && state.cs == GUEST_CS && state.ss == GUEST_SS);
    assert(state.gdtr_loaded && state.gdtr_base == GDT_VA && state.rflags == INITIAL_RFLAGS);
}

static void verify_noncanonical_far_target(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t target = UINT64_C(0x0000800000000123);
    const uint64_t rip = CODE_VA + FAR_JUMP_OFFSET;
    write_far_pointer(&fixture, target, GUEST_CS);
    SkrX64SystemState state = {
        .registers = {[2] = OPERAND_VA1 - POINTER_SPLIT, [4] = STACK_VA + STACK_OFFSET},
        .rip = rip,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
        .cs = BOOT_CS, .ss = BOOT_SS, .segments_loaded = 1
    };
    const uint64_t original_leaf = read64(&fixture.machine, leaf_address(GDT_VA));
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(result.interrupt_status == SKR_X64_INTERRUPT_INVALID_FRAME);
    assert(result.interrupt.linear_address == target);
    assert(!result.instructions && !result.exception_entries && !result.interrupt_entries);
    assert(state.rip == rip && state.cs == BOOT_CS && state.ss == BOOT_SS);
    assert(state.rflags == INITIAL_RFLAGS && state.registers[4] == STACK_VA + STACK_OFFSET);
    assert(read64(&fixture.machine, GDT_PA + GUEST_CS) == CODE_DESCRIPTOR);
    assert(read64(&fixture.machine, leaf_address(GDT_VA)) == original_leaf);
}

static void verify_mov_ss_descriptor_page_fault(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const unsigned vector = SKR_X64_INTERRUPT_PAGE_FAULT_VECTOR;
    const uint64_t fault_address = ALIAS_GDT_BASE + GUEST_SS;
    const uint64_t fault_rip = CODE_VA + MOV_SS_OFFSET;
    const uint64_t stack_top = STACK_VA + STACK_OFFSET;
    write64(&fixture.machine, leaf_address(ALIAS_GDT_VA), GDT_PA | PTE_PRESENT | PTE_WRITE | PTE_NX);
    write64(&fixture.machine, GDT_PA + ALIAS_GDT_OFFSET + BOOT_CS, CODE_DESCRIPTOR);
    write64(&fixture.machine, GDT_PA + ALIAS_GDT_OFFSET + GUEST_CS, CODE_DESCRIPTOR);
    install_gate(&fixture.machine, vector, BOOT_CS);
    memset(fixture.stack + PF_FRAME_OFFSET - 1, 0xa5, PF_FRAME_SIZE + 2);
    fixture.stack[PF_FRAME_OFFSET + PF_FRAME_SIZE] = 0x5a;

    SkrX64SystemState state = {
        .registers = {[0] = SELECTOR_SOURCE_HIGH | GUEST_SS, [4] = stack_top, [12] = UINT64_MAX},
        .rip = fault_rip,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .gdtr_base = ALIAS_GDT_BASE, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
        .cs = GUEST_CS, .ss = BOOT_SS, .segments_loaded = 1
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.exception_entries == 1);
    assert(!result.interrupt_entries && !result.interrupt_returns && !result.mmio_accesses);
    assert(result.interrupt_vector == vector && result.interrupt_status == SKR_X64_INTERRUPT_OK);
    assert(result.mmu_status == SKR_X64_MMU_PAGE_FAULT && result.mmu.linear_address == fault_address);
    assert(result.mmu.page_fault_error == 0 && state.cr2 == fault_address && state.page_fault_active);
    assert(state.rip == CODE_VA + HANDLER_OFFSET + 3 && state.registers[12] == BOOT_CS);
    assert(state.cs == BOOT_CS && state.ss == BOOT_SS && !state.interrupt_shadow);
    assert(state.registers[4] == STACK_VA + PF_FRAME_OFFSET);
    assert(state.registers[0] == (SELECTOR_SOURCE_HIGH | GUEST_SS));
    assert(read64(&fixture.machine, leaf_address(fault_address)) == 0);
    assert(read64(&fixture.machine, GDT_PA + ALIAS_GDT_OFFSET + BOOT_CS) ==
           (CODE_DESCRIPTOR | DESC_ACCESSED));
    const uint64_t expected[] = {
        0, fault_rip, GUEST_CS, INITIAL_RFLAGS | SKR_X64_INTERRUPT_RFLAGS_RF, stack_top, BOOT_SS
    };
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot)
        assert(read64(&fixture.machine, STACK_PA + PF_FRAME_OFFSET + slot * 8) == expected[slot]);
    assert(fixture.stack[PF_FRAME_OFFSET - 1] == 0xa5);
    assert(fixture.stack[PF_FRAME_OFFSET + PF_FRAME_SIZE] == 0x5a);
}

static void verify_startup_segment_clearing(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const uint64_t stack_top = STACK_VA + STACK_OFFSET;
    const uint64_t flags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF |
                           UINT64_C(0x444);
    const uint64_t defined = SKR_X64_SYSTEM_DEFINED_FLAGS & ~(UINT64_C(1) << USIR_FLAG_AUXILIARY);
    SkrX64SystemState state = {
        .registers = {
            [0] = UINT64_MAX, [4] = stack_top, [8] = UINT64_MAX, [9] = UINT64_MAX,
            [10] = UINT64_MAX, [11] = UINT64_MAX, [12] = UINT64_MAX
        },
        .rip = CODE_VA + STARTUP_CLEAR_OFFSET,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = BOOT_CS, .ss = BOOT_SS, .segments_loaded = 1,
        .ds = GUEST_SS, .es = BOOT_SS, .fs = GUEST_SS, .gs = BOOT_SS,
        .segment_bases = {.fs = OPERAND_VA0, .gs = OPERAND_VA1, .kernel_gs = STACK_VA}
    };
    SkrX64RunResult result;

    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state.rip == CODE_VA + STARTUP_CLEAR_FS);
    assert(state.cs == BOOT_CS && !state.ds && !state.es && !state.ss);
    assert(state.fs == GUEST_SS && state.gs == BOOT_SS && state.interrupt_shadow == 1);
    assert(state.segment_bases.fs == OPERAND_VA0 && state.segment_bases.gs == OPERAND_VA1);
    assert(state.rflags == flags && state.defined_flags == defined);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + STARTUP_CLEAR_GS);
    assert(!state.fs && state.gs == BOOT_SS && !state.interrupt_shadow);
    assert(!state.segment_bases.fs && state.segment_bases.gs == OPERAND_VA1);
    assert(state.segment_bases.kernel_gs == STACK_VA);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + STARTUP_READBACK);
    assert(!state.ds && !state.es && !state.ss && !state.fs && !state.gs);
    assert(!state.segment_bases.fs && !state.segment_bases.gs && state.segment_bases.kernel_gs == STACK_VA);
    assert(state.rflags == flags && state.defined_flags == defined);

    assert(run(&fixture, &state, 8, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 7 && state.halted && state.rip == CODE_VA + STARTUP_END);
    for (unsigned reg = 8; reg <= 12; ++reg) assert(!state.registers[reg]);
    assert(state.registers[13] == UINT64_C(0xd91a6f42) && state.registers[4] == stack_top);
    assert(state.cs == BOOT_CS && state.rflags == flags && state.defined_flags == defined);
    assert(read64(&fixture.machine, GDT_PA + BOOT_SS) == STACK_DESCRIPTOR);
    assert(read64(&fixture.machine, GDT_PA + GUEST_SS) == STACK_DESCRIPTOR);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

static void verify_gdt_data_segments(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = {
        .registers = {
            [0] = SELECTOR_SOURCE_HIGH | BOOT_CS, [2] = GUEST_SS,
            [3] = BAD_SS, [4] = STACK_VA + STACK_OFFSET, [7] = GS_DATA,
            [8] = UINT64_MAX, [9] = UINT64_MAX, [10] = UINT64_MAX, [11] = UINT64_MAX
        },
        .rip = CODE_VA + DATA_LOAD_OFFSET,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
        .cs = BOOT_CS, .ss = BOOT_SS, .segments_loaded = 1,
        .segment_bases = {.fs = OPERAND_VA0, .gs = OPERAND_VA1, .kernel_gs = STACK_VA}
    };
    const SkrMachine *machine = &fixture.machine;
    SkrX64RunResult result;

    assert(run(&fixture, &state, 2, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 2 && state.rip == CODE_VA + DATA_FS_LOAD);
    assert(state.ds == BOOT_CS && state.es == GUEST_SS && !state.fs && !state.gs);
    assert(read64(machine, GDT_PA + BOOT_CS) == (CODE_DESCRIPTOR | DESC_ACCESSED));
    assert(read64(machine, GDT_PA + GUEST_SS) == (STACK_DESCRIPTOR | DESC_ACCESSED));

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_selector_rejected(&result, BAD_SS);
    assert(state.rip == CODE_VA + DATA_FS_LOAD && !state.fs && !state.interrupt_shadow);
    assert(state.segment_bases.fs == OPERAND_VA0 && state.rflags == INITIAL_RFLAGS);
    assert(read64(machine, GDT_PA + BAD_SS) == (STACK_DESCRIPTOR & ~DESC_PRESENT));

    state.registers[3] = FS_DATA;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + DATA_GS_LOAD && state.fs == FS_DATA);
    assert(state.segment_bases.fs == FS_DESCRIPTOR_BASE && state.segment_bases.gs == OPERAND_VA1);
    assert(read64(machine, GDT_PA + FS_DATA) == (data_descriptor(FS_DESCRIPTOR_BASE) | DESC_ACCESSED));

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + DATA_READBACK && state.gs == GS_DATA);
    assert(state.segment_bases.fs == FS_DESCRIPTOR_BASE && state.segment_bases.gs == GS_DESCRIPTOR_BASE);
    assert(state.segment_bases.kernel_gs == STACK_VA && !state.interrupt_shadow);
    assert(read64(machine, GDT_PA + GS_DATA) == (data_descriptor(GS_DESCRIPTOR_BASE) | DESC_ACCESSED));

    assert(run(&fixture, &state, 8, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 5 && state.rip == CODE_VA + DATA_END);
    assert(state.registers[8] == (UINT64_C(0xffffffffffff0000) | BOOT_CS));
    assert(state.registers[9] == GUEST_SS && state.registers[10] == FS_DATA && state.registers[11] == GS_DATA);
    assert(state.rflags == INITIAL_RFLAGS && state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
}

static void verify_user_data_selector_checks(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    allow_user_fetch(machine);
    write64(machine, GDT_PA + GUEST_CS, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + GUEST_SS, STACK_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + FS_DATA, data_descriptor(FS_DESCRIPTOR_BASE) | DESC_DPL3);
    SkrX64SystemState state = {
        .registers = {[3] = BOOT_SS | 3, [4] = STACK_VA + STACK_OFFSET},
        .rip = CODE_VA + DATA_FS_LOAD,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
        .cs = GUEST_CS | 3, .ss = GUEST_SS | 3, .segments_loaded = 1,
        .fs = GUEST_SS | 3,
        .segment_bases = {.fs = OPERAND_VA0, .gs = OPERAND_VA1, .kernel_gs = STACK_VA}
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    verify_selector_rejected(&result, BOOT_SS);
    assert(state.rip == CODE_VA + DATA_FS_LOAD && state.fs == (GUEST_SS | 3));
    assert(state.segment_bases.fs == OPERAND_VA0 && read64(machine, GDT_PA + BOOT_SS) == STACK_DESCRIPTOR);

    state.registers[3] = FS_DATA | 7; /* TI=1 names an unsupported LDT. */
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && result.interrupt_status == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(state.rip == CODE_VA + DATA_FS_LOAD && state.fs == (GUEST_SS | 3));

    state.registers[3] = FS_DATA | 3;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + DATA_GS_LOAD);
    assert(state.fs == (FS_DATA | 3) && state.segment_bases.fs == FS_DESCRIPTOR_BASE);
    assert(state.cs == (GUEST_CS | 3) && state.ss == (GUEST_SS | 3));
    assert(read64(machine, GDT_PA + FS_DATA) ==
           (data_descriptor(FS_DESCRIPTOR_BASE) | DESC_DPL3 | DESC_ACCESSED));
    assert(!state.interrupt_shadow && state.rflags == INITIAL_RFLAGS);
}

static void verify_null_selector_rpl(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    SkrX64SystemState state = {
        .registers = {[0] = 1, [2] = 2, [3] = 3, [4] = STACK_VA + STACK_OFFSET, [7] = 1},
        .rip = CODE_VA + DATA_LOAD_OFFSET,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .cs = BOOT_CS, .ss = BOOT_SS, .segments_loaded = 1,
        .segment_bases = {.fs = OPERAND_VA0, .gs = OPERAND_VA1, .kernel_gs = STACK_VA}
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state.rip == CODE_VA + DATA_READBACK);
    assert(state.ds == 1 && state.es == 2 && state.fs == 3 && state.gs == 1);
    assert(!state.segment_bases.fs && !state.segment_bases.gs && state.segment_bases.kernel_gs == STACK_VA);
    assert(state.ss == BOOT_SS && !state.interrupt_shadow && state.rflags == INITIAL_RFLAGS);

    state.rip = CODE_VA + MOV_SS_OFFSET;
    state.registers[0] = 3;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(!result.instructions && result.interrupt_status == SKR_X64_INTERRUPT_INVALID_DESCRIPTOR);
    assert(state.rip == CODE_VA + MOV_SS_OFFSET && state.ss == BOOT_SS && !state.interrupt_shadow);
}

static void verify_iret_clears_supervisor_data_selectors(SkrX64RunMode mode) {
    Fixture fixture;
    init_fixture(&fixture);
    const SkrMachine *machine = &fixture.machine;
    const uint64_t user_rsp = OPERAND_VA1 + 0xff0;
    const uint64_t gs_msr_base = OPERAND_VA1 + 0x123;
    const unsigned supervisor_segments = (1u << 3) | (1u << 4);
    allow_user_fetch(machine);
    write64(machine, leaf_address(OPERAND_VA1), OPERAND_PA1 | PTE_PRESENT | PTE_WRITE | PTE_NX | PTE_USER);
    write64(machine, GDT_PA + GUEST_CS, CODE_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + GUEST_SS, STACK_DESCRIPTOR | DESC_DPL3);
    write64(machine, GDT_PA + GS_DATA, data_descriptor(GS_DESCRIPTOR_BASE) | DESC_DPL3);
    const uint64_t frame[] = {CODE_VA + IRET_DATA_USER, GUEST_CS | 3, INITIAL_RFLAGS, user_rsp, GUEST_SS | 3};
    for (size_t slot = 0; slot < sizeof frame / sizeof frame[0]; ++slot)
        write64(machine, STACK_PA + IRET_DATA_FRAME + slot * 8, frame[slot]);

    SkrX64SystemState state = {
        .registers = {
            [0] = FS_DATA, [2] = GS_DATA | 3, [3] = FS_DATA, [4] = STACK_VA + IRET_DATA_FRAME,
            [7] = 3, [8] = UINT64_MAX, [9] = UINT64_MAX, [10] = UINT64_MAX, [11] = UINT64_MAX
        },
        .rip = CODE_VA + IRET_DATA_LOAD,
        .rflags = INITIAL_RFLAGS,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .gdtr_base = GDT_VA, .gdtr_limit = GDT_LIMIT, .gdtr_loaded = 1,
        .cs = BOOT_CS, .ss = BOOT_SS, .segments_loaded = 1,
        .segment_bases = {.fs = OPERAND_VA0, .gs = OPERAND_VA1, .kernel_gs = STACK_VA}
    };
    SkrX64RunResult result;
    assert(run(&fixture, &state, 4, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 4 && state.rip == CODE_VA + IRET_DATA_MSR);
    assert(state.ds == FS_DATA && state.es == (GS_DATA | 3) && state.fs == FS_DATA && state.gs == 3);
    assert(state.supervisor_data_segments == supervisor_segments);
    assert(state.segment_bases.fs == FS_DESCRIPTOR_BASE && !state.segment_bases.gs);

    /* IRETQ uses the privileges cached by MOV even if the table has changed. */
    write64(machine, GDT_PA + FS_DATA, data_descriptor(FS_DESCRIPTOR_BASE) | DESC_DPL3 | DESC_ACCESSED);
    write64(machine, GDT_PA + GS_DATA, data_descriptor(GS_DESCRIPTOR_BASE) | DESC_ACCESSED);
    state.registers[0] = (uint32_t)gs_msr_base;
    state.registers[1] = SKR_X64_MSR_GS_BASE;
    state.registers[2] = gs_msr_base >> 32;
    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && state.rip == CODE_VA + IRET_DATA_RETURN);
    assert(state.gs == 3 && state.segment_bases.gs == gs_msr_base);
    assert(state.supervisor_data_segments == supervisor_segments);

    assert(run(&fixture, &state, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 1 && result.interrupt_returns == 1);
    assert(state.rip == CODE_VA + IRET_DATA_USER && state.registers[4] == user_rsp);
    assert(state.cs == (GUEST_CS | 3) && state.ss == (GUEST_SS | 3));
    assert(!state.ds && state.es == (GS_DATA | 3) && !state.fs && !state.gs);
    assert(state.segment_bases.fs == FS_DESCRIPTOR_BASE && state.segment_bases.gs == gs_msr_base);
    assert(state.segment_bases.kernel_gs == STACK_VA);

    assert(run(&fixture, &state, 5, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions == 5 && state.rip == CODE_VA + IRET_DATA_END);
    assert(!state.registers[8] && state.registers[9] == (GS_DATA | 3));
    assert(!state.registers[10] && !state.registers[11] && state.registers[13] == UINT64_C(0xd91a6f42));
    assert(state.segment_bases.fs == FS_DESCRIPTOR_BASE && state.segment_bases.gs == gs_msr_base);
    assert(state.rflags == INITIAL_RFLAGS);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks > 0);
}

int main(void) {
    verify_segments(SKR_X64_RUN_REFERENCE);
    verify_noncanonical_far_target(SKR_X64_RUN_REFERENCE);
    verify_mov_ss_descriptor_page_fault(SKR_X64_RUN_REFERENCE);
    verify_startup_segment_clearing(SKR_X64_RUN_REFERENCE);
    verify_gdt_data_segments(SKR_X64_RUN_REFERENCE);
    verify_user_data_selector_checks(SKR_X64_RUN_REFERENCE);
    verify_null_selector_rpl(SKR_X64_RUN_REFERENCE);
    verify_iret_clears_supervisor_data_selectors(SKR_X64_RUN_REFERENCE);
    puts("AMD64 system -> USIR -> guest CS and SS, LAPIC and IRETQ: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_segments(SKR_X64_RUN_NATIVE);
        verify_noncanonical_far_target(SKR_X64_RUN_NATIVE);
        verify_mov_ss_descriptor_page_fault(SKR_X64_RUN_NATIVE);
        verify_startup_segment_clearing(SKR_X64_RUN_NATIVE);
        verify_gdt_data_segments(SKR_X64_RUN_NATIVE);
        verify_user_data_selector_checks(SKR_X64_RUN_NATIVE);
        verify_null_selector_rpl(SKR_X64_RUN_NATIVE);
        verify_iret_clears_supervisor_data_selectors(SKR_X64_RUN_NATIVE);
        puts("AMD64 system -> AArch64 -> guest CS and SS, LAPIC and IRETQ: PASS");
    }
    puts("AMD64 segment selectors, startup loads and IRETQ data selector invalidation: PASS");
    return 0;
}
