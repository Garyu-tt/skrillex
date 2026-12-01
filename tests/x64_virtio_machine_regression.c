/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_mmio.h"
#include "skrillex/x64_interrupt.h"
#include "skrillex/x64_lapic.h"
#include "skrillex/x64_mmu.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define CODE_BASE UINT64_C(0x140000000)
#define RAM_BASE UINT64_C(0x100000000)
#define MMIO_BASE UINT64_C(0x200000000)
#define TABLE_BASE UINT64_C(0x280000000)
#define CODE_LINEAR UINT64_C(0x50000000)
#define RAM_LINEAR UINT64_C(0x50001000)
#define MMIO_LINEAR UINT64_C(0x50002000)
#define LAPIC_LINEAR UINT64_C(0x50003000)
#define PTE_PRESENT UINT64_C(1)
#define PTE_RW (UINT64_C(1) << 1)
#define PTE_ACCESSED (UINT64_C(1) << 5)
#define PTE_DIRTY (UINT64_C(1) << 6)
#define PTE_NX (UINT64_C(1) << 63)
enum { DESC=0, AVAIL=0x100, USED=0x200, REQUEST=0x300, OUTPUT=0x400, STATUS=0x600 };
enum {
    PAGE_SIZE = 4096,
    IDT_OFFSET = 0x700,
    STACK_OFFSET = 0xffb,
    KERNEL_CS = 8,
    KERNEL_SS = 16,
    IRQ_VECTOR = 0x51,
    IRQ_BANK = (IRQ_VECTOR / 32) * SKR_X64_LAPIC_REGISTER_STRIDE,
    IRQ_BIT = 1u << (IRQ_VECTOR % 32),
    IRQ_GATE = IDT_OFFSET + IRQ_VECTOR * 16,
    IRQ_FRAME_SIZE = 5 * 8,
    IRQ_FRAME_OFFSET = (STACK_OFFSET & ~15u) - IRQ_FRAME_SIZE
};

typedef enum GuestProfile { GUEST_FLAT, GUEST_PAGED, GUEST_SYSTEM } GuestProfile;

typedef struct Program {
    uint8_t bytes[2048];
    size_t size;
    size_t instructions;
    size_t pending_offset;
    size_t in_service_offset;
    size_t sti_offset;
    size_t resume_offset;
    size_t handler_offset;
} Program;

static void emit(Program *program, uint64_t value, unsigned width) {
    assert(width <= sizeof program->bytes - program->size);
    for (unsigned byte = 0; byte < width; ++byte) {
        program->bytes[program->size++] = (uint8_t)value;
        value >>= 8;
    }
}

static void set_rbx(Program *program, uint64_t address) {
    emit(program, 0xbb48, 2); /* movabs rbx,imm64 */
    emit(program, address, 8);
    ++program->instructions;
}

static void write32(Program *program, uint32_t offset, uint32_t value) {
    emit(program, 0xb8, 1); /* mov eax,imm32 */
    emit(program, value, 4);
    emit(program, 0x8389, 2); /* mov [rbx+disp32],eax */
    emit(program, offset, 4);
    program->instructions += 2;
}

static void read32(Program *program, uint32_t offset, unsigned reg) {
    assert(reg < 16);
    if (reg >= 8) emit(program, 0x44, 1);
    emit(program, 0x8b, 1); /* mov r32,[rbx+disp32] */
    emit(program, 0x83 | ((reg & 7) << 3), 1);
    emit(program, offset, 4);
    ++program->instructions;
}

static void write_address(Program *program, uint32_t offset, uint64_t value) {
    write32(program, offset, (uint32_t)value);
    write32(program, offset + 4, (uint32_t)(value >> 32));
}

static void descriptor(Program *program, unsigned index, uint64_t addr,
                       uint32_t len, uint16_t flags, uint16_t next) {
    uint32_t offset = DESC + index * 16;
    write_address(program, offset, addr);
    write32(program, offset + 8, len);
    write32(program, offset + 12, (uint32_t)flags | (uint32_t)next << 16);
}

static void acknowledge_irq(Program *program) {
    write32(program, 0x64, 1); /* InterruptACK */
    read32(program, 0x60, 13);
}

static void finish_request(Program *program, uint64_t ram_linear, uint8_t stop) {
    set_rbx(program, ram_linear);
    read32(program, USED + 8, 15);
    read32(program, STATUS, 0);
    emit(program, stop, 1);
}

static void build_guest(Program *program, GuestProfile profile, size_t *setup_instructions) {
    int paged = profile != GUEST_FLAT;
    uint64_t ram_linear = paged ? RAM_LINEAR : RAM_BASE;
    uint64_t mmio_linear = paged ? MMIO_LINEAR : MMIO_BASE;
    if (paged) {
        set_rbx(program, LAPIC_LINEAR);
        write32(program, SKR_X64_LAPIC_SVR, SKR_X64_LAPIC_SOFTWARE_ENABLE | 0xff);
    }
    set_rbx(program, ram_linear);
    descriptor(program, 0, RAM_BASE + REQUEST, 16, 1, 1);
    descriptor(program, 1, RAM_BASE + OUTPUT, 512, 3, 2);
    descriptor(program, 2, RAM_BASE + STATUS, 1, 2, 0);
    write32(program, REQUEST, 0); /* VIRTIO_BLK_T_IN */
    write32(program, REQUEST + 8, 1); /* sector one */

    set_rbx(program, mmio_linear);
    read32(program, 0x00, 8);  /* MagicValue */
    read32(program, 0x04, 9);  /* Version */
    read32(program, 0x08, 10); /* DeviceID */
    write32(program, 0x70, 1); /* ACKNOWLEDGE */
    write32(program, 0x70, 3); /* DRIVER */
    write32(program, 0x24, 1); /* DriverFeaturesSel */
    write32(program, 0x20, 1); /* VERSION_1 */
    write32(program, 0x24, 0);
    write32(program, 0x20, 32); /* BLK_F_RO */
    write32(program, 0x70, 11); /* FEATURES_OK */
    write32(program, 0x30, 0);  /* QueueSel */
    read32(program, 0x34, 11);  /* QueueNumMax */
    write32(program, 0x38, 8);  /* QueueNum */
    write_address(program, 0x80, RAM_BASE + DESC);
    write_address(program, 0x90, RAM_BASE + AVAIL);
    write_address(program, 0xa0, RAM_BASE + USED);
    write32(program, 0x44, 1);  /* QueueReady */
    write32(program, 0x70, 15); /* DRIVER_OK */
    read32(program, 0x100, 14); /* capacity */

    set_rbx(program, ram_linear);
    write32(program, AVAIL, UINT32_C(1) << 16); /* flags=0, idx=1, head=0 */
    set_rbx(program, mmio_linear);
    write32(program, 0x50, 0); /* QueueNotify */
    read32(program, 0x60, 12); /* InterruptStatus */
    if (profile == GUEST_FLAT) {
        acknowledge_irq(program);
        finish_request(program, ram_linear, 0xc3);
        return;
    }
    if (profile == GUEST_PAGED) {
        emit(program, 0xc3, 1);
        program->pending_offset = program->size;
        set_rbx(program, LAPIC_LINEAR);
        read32(program, SKR_X64_LAPIC_IRR + IRQ_BANK, 4);
        read32(program, SKR_X64_LAPIC_ISR + IRQ_BANK, 5);
        emit(program, 0xc3, 1);
        program->in_service_offset = program->size;
        set_rbx(program, LAPIC_LINEAR);
        read32(program, SKR_X64_LAPIC_IRR + IRQ_BANK, 4);
        read32(program, SKR_X64_LAPIC_ISR + IRQ_BANK, 5);
        set_rbx(program, mmio_linear);
        acknowledge_irq(program);
        set_rbx(program, LAPIC_LINEAR);
        write32(program, SKR_X64_LAPIC_EOI, 0);
        read32(program, SKR_X64_LAPIC_ISR + IRQ_BANK, 6);
        finish_request(program, ram_linear, 0xc3);
        return;
    }

    set_rbx(program, LAPIC_LINEAR);
    read32(program, SKR_X64_LAPIC_IRR + IRQ_BANK, 7);
    read32(program, SKR_X64_LAPIC_ISR + IRQ_BANK, 2);
    *setup_instructions = program->instructions;
    program->sti_offset = program->size;
    emit(program, 0xfb, 1);   /* STI with an IRQ already pending */
    emit(program, 0x01eb, 2); /* JMP must retire before IRQ entry */
    emit(program, 0xcc, 1);
    program->resume_offset = program->size;
    emit(program, 0x0172, 2); /* JC must see CF restored by IRETQ */
    emit(program, 0xcc, 1);
    finish_request(program, ram_linear, 0xf4); /* HLT */

    program->handler_offset = program->size;
    set_rbx(program, LAPIC_LINEAR);
    read32(program, SKR_X64_LAPIC_IRR + IRQ_BANK, 1);
    read32(program, SKR_X64_LAPIC_ISR + IRQ_BANK, 5);
    set_rbx(program, mmio_linear);
    acknowledge_irq(program);
    set_rbx(program, LAPIC_LINEAR);
    write32(program, SKR_X64_LAPIC_EOI, 0);
    read32(program, SKR_X64_LAPIC_ISR + IRQ_BANK, 6);
    emit(program, 0xf631, 2); /* XOR ESI,ESI changes CF and other ALU flags */
    emit(program, 0xcf48, 2); /* IRETQ */
}

static void build_tables(uint8_t tables[4 * PAGE_SIZE]) {
    SkrMachine writer = {0};
    assert(skr_machine_map_ram(&writer, TABLE_BASE, tables, 4 * PAGE_SIZE,
                               SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t index = (CODE_LINEAR >> (39 - 9 * level)) & UINT64_C(0x1ff);
        uint64_t table = TABLE_BASE + level * PAGE_SIZE;
        uint64_t next = table + PAGE_SIZE;
        assert(skr_machine_write_le(&writer, table + index * 8, 8,
                                    next | PTE_PRESENT | PTE_RW) == SKR_MACHINE_OK);
    }

    /* Each leaf maps a CPU linear address to a different physical page.
       Values written into descriptors and queue registers stay physical. */
    const uint64_t ptes[] = {
        CODE_BASE | PTE_PRESENT,
        RAM_BASE | PTE_PRESENT | PTE_RW | PTE_NX,
        MMIO_BASE | PTE_PRESENT | PTE_RW | PTE_NX,
        SKR_X64_LAPIC_BASE | PTE_PRESENT | PTE_RW | PTE_NX
    };
    for (size_t leaf = 0; leaf < sizeof ptes / sizeof ptes[0]; ++leaf)
        assert(skr_machine_write_le(&writer, TABLE_BASE + 3 * PAGE_SIZE + leaf * 8,
                                    8, ptes[leaf]) == SKR_MACHINE_OK);
}

typedef struct IrqRoute {
    SkrVirtioMmio *transport;
    unsigned edges;
    int asserted;
} IrqRoute;

static void route_virtio_irq(void *context, SkrX64Lapic *lapic) {
    IrqRoute *route = context;
    int level = skr_virtio_mmio_irq_pending(route->transport);
    if (level && !route->asserted) {
        assert(skr_x64_lapic_raise(lapic, IRQ_VECTOR));
        ++route->edges;
    }
    route->asserted = level;
}

static void install_irq_gate(const SkrMachine *machine, uint64_t handler) {
    uint64_t low = (handler & UINT64_C(0xffff)) | ((uint64_t)KERNEL_CS << 16) |
                   (UINT64_C(0x8e) << 40) | ((handler & UINT64_C(0xffff0000)) << 32);
    assert(skr_machine_write_le(machine, RAM_BASE + IRQ_GATE, 8, low) == SKR_MACHINE_OK);
    assert(skr_machine_write_le(machine, RAM_BASE + IRQ_GATE + 8, 8, handler >> 32) ==
           SKR_MACHINE_OK);
}

static void verify_irq_frame(const SkrMachine *machine, uint64_t resume, uint64_t rflags) {
    const uint64_t expected[] = {resume, KERNEL_CS, rflags, RAM_LINEAR + STACK_OFFSET, KERNEL_SS};
    const uint64_t frame = RAM_BASE + IRQ_FRAME_OFFSET;
    for (size_t slot = 0; slot < sizeof expected / sizeof expected[0]; ++slot) {
        uint64_t value;
        assert(skr_machine_read_le(machine, frame + slot * 8, 8, &value) == SKR_MACHINE_OK);
        assert(value == expected[slot]);
    }
}

static void verify_system_guest(const SkrMachine *machine, const SkrX64MmuConfig *paging,
                                const SkrX64SystemConfig *system, const Program *program,
                                size_t setup_instructions, SkrX64RunMode mode,
                                SkrX64RunResult *result) {
    /* OF, DF, SF, AF, the fixed bit and CF. IF starts clear. */
    const uint64_t initial_flags = UINT64_C(0xc91) | SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t resumed_flags = initial_flags | SKR_X64_INTERRUPT_RFLAGS_IF;
    const uint64_t saved_rsp = RAM_LINEAR + STACK_OFFSET;
    const uint64_t resume = CODE_LINEAR + program->resume_offset;
    const uint64_t guarded_frame = RAM_BASE + IRQ_FRAME_OFFSET - 1;
    SkrX64SystemState state = {
        .registers = {[2] = UINT64_MAX, [4] = saved_rsp, [8] = UINT64_MAX},
        .rip = CODE_LINEAR,
        .rflags = initial_flags,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    uint8_t before[IRQ_FRAME_SIZE + 2], after[sizeof before];
    memset(before, 0xa5, sizeof before);
    before[sizeof before - 1] = 0x5a;
    assert(skr_machine_write(machine, guarded_frame, before, sizeof before) == SKR_MACHINE_OK);

    SkrX64RunResult stage;
    IrqRoute *route = system->route_context;
    uint8_t vector;
    assert(skr_x64_run_system(machine, paging, system, CODE_LINEAR, program->size, &state,
                               setup_instructions, mode, &stage) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(stage.instructions == setup_instructions && !stage.interrupt_entries);
    assert(state.rip == CODE_LINEAR + program->sti_offset && !state.interrupt_shadow);
    assert(state.rflags == initial_flags && route->edges == 1 && route->asserted);
    assert(state.registers[7] == IRQ_BIT && state.registers[2] == 0);
    assert(skr_x64_lapic_peek(system->lapic, &vector) && vector == IRQ_VECTOR);
    size_t setup_mmio = stage.mmio_accesses;

    assert(skr_x64_run_system(machine, paging, system, CODE_LINEAR, program->size, &state,
                               1, mode, &stage) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(stage.instructions == 1 && !stage.interrupt_entries && !stage.mmio_accesses);
    assert(state.rip == CODE_LINEAR + program->sti_offset + 1);
    assert(state.rflags == resumed_flags && state.interrupt_shadow == 1);
    assert(skr_x64_lapic_peek(system->lapic, &vector) && vector == IRQ_VECTOR);

    /* The shadowed JMP executes, then the still-empty gate blocks delivery. */
    assert(skr_x64_run_system(machine, paging, system, CODE_LINEAR, program->size, &state,
                               300, mode, &stage) == SKR_X64_RUN_INTERRUPT_FAULT);
    assert(stage.instructions == 1 && !stage.interrupt_entries && !stage.mmio_accesses);
    assert(stage.interrupt_status == SKR_X64_INTERRUPT_INVALID_GATE);
    assert(stage.interrupt_vector == IRQ_VECTOR);
    assert(state.rip == resume && state.registers[4] == saved_rsp && !state.interrupt_shadow);
    assert(state.rflags == resumed_flags);
    assert(skr_x64_lapic_peek(system->lapic, &vector) && vector == IRQ_VECTOR);
    assert(skr_machine_read(machine, guarded_frame, after, sizeof after) == SKR_MACHINE_OK);
    assert(memcmp(before, after, sizeof before) == 0);

    install_irq_gate(machine, CODE_LINEAR + program->handler_offset);
    assert(skr_x64_run_system(machine, paging, system, CODE_LINEAR, program->size, &state,
                               300, mode, result) == SKR_X64_RUN_HALTED);
    assert(result->interrupt_entries == 1 && result->interrupt_returns == 1);
    assert(result->interrupt_status == SKR_X64_INTERRUPT_OK);
    assert(route->edges == 1 && !route->asserted);
    assert(result->machine.registers[1] == 0 && result->machine.registers[5] == IRQ_BIT);
    assert(result->machine.registers[6] == 0);
    assert(state.rip == CODE_LINEAR + program->handler_offset && state.rip == result->guest_pc);
    assert(state.registers[4] == saved_rsp && result->machine.registers[4] == saved_rsp);
    assert(state.rflags == resumed_flags && !state.interrupt_shadow && state.halted);
    assert(state.defined_flags == SKR_X64_SYSTEM_DEFINED_FLAGS);
    verify_irq_frame(machine, resume, resumed_flags);
    assert(skr_machine_read(machine, guarded_frame, after, sizeof after) == SKR_MACHINE_OK);
    assert(after[0] == before[0] && after[sizeof after - 1] == before[sizeof before - 1]);
    assert(!skr_x64_lapic_peek(system->lapic, &vector));
    assert(setup_mmio + result->mmio_accesses == 33);
}

static void verify_virtio(SkrX64RunMode mode, GuestProfile profile) {
    Program program = {0};
    int paged = profile != GUEST_FLAT;
    uint64_t pc = paged ? CODE_LINEAR : CODE_BASE;
    size_t setup_instructions = 0;
    build_guest(&program, profile, &setup_instructions);
    uint8_t ram[PAGE_SIZE] = {0}, disk[1024], tables[4 * PAGE_SIZE] = {0};
    for (size_t byte = 0; byte < sizeof disk; ++byte)
        disk[byte] = (uint8_t)(byte * 13 + (byte >> 9) * 107);
    memset(ram + OUTPUT, 0xff, 513);
    SkrMachine machine = {0};
    SkrVirtioBlock block;
    SkrVirtioMmio transport = {0};
    assert(skr_virtio_block_init(&block, disk, sizeof disk));
    assert(skr_machine_map_ram(&machine, RAM_BASE, ram, sizeof ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, CODE_BASE, program.bytes, program.size,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_virtio_mmio_map(&transport, &machine, MMIO_BASE, &block) == SKR_MACHINE_OK);
    uint64_t registers[16] = {[8] = UINT64_MAX};
    SkrX64RunResult result;
    if (paged) {
        const SkrX64MmuConfig config = {
            .cr3 = TABLE_BASE, .physical_address_bits = 48,
            .write_protect = 1, .nx_enabled = 1
        };
        SkrX64Lapic lapic = {0};
        assert(skr_x64_lapic_map(&lapic, &machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
        build_tables(tables);
        assert(skr_machine_map_ram(&machine, TABLE_BASE, tables, sizeof tables,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        if (profile == GUEST_SYSTEM) {
            IrqRoute route = {.transport = &transport};
            const SkrX64SystemConfig system = {
                .idt = {
                    .idtr_base = RAM_LINEAR + IDT_OFFSET,
                    .limit = IRQ_VECTOR * 16 + 15,
                    .cs = KERNEL_CS,
                    .ss = KERNEL_SS
                },
                .lapic = &lapic,
                .route_interrupts = route_virtio_irq,
                .route_context = &route
            };
            verify_system_guest(&machine, &config, &system, &program, setup_instructions,
                                mode, &result);
        } else {
            SkrX64RunResult device, pending;
            assert(skr_x64_run_machine_paged(&machine, &config, 0, pc, program.size, pc,
                                            registers, 300, mode, &device) == SKR_X64_RUN_OK);
            assert(device.guest_pc == pc + program.pending_offset);
            assert(device.machine.registers[12] == 1 && skr_virtio_mmio_irq_pending(&transport));
            /* The host routes this device assertion and supplies a CPU acceptance boundary. */
            assert(skr_x64_lapic_raise(&lapic, IRQ_VECTOR));
            uint8_t vector;
            assert(skr_x64_lapic_peek(&lapic, &vector) && vector == IRQ_VECTOR);
            assert(skr_x64_run_machine_paged(&machine, &config, 0, pc, program.size,
                                            device.guest_pc, device.machine.registers,
                                            300, mode, &pending) == SKR_X64_RUN_OK);
            assert(pending.guest_pc == pc + program.in_service_offset);
            assert(pending.machine.registers[4] == IRQ_BIT && pending.machine.registers[5] == 0);
            assert(skr_x64_lapic_accept(&lapic, vector));
            assert(skr_x64_run_machine_paged(&machine, &config, 0, pc, program.size,
                                            pending.guest_pc, pending.machine.registers,
                                            300, mode, &result) == SKR_X64_RUN_OK);
            assert(result.machine.registers[4] == 0 && result.machine.registers[5] == IRQ_BIT);
            assert(result.machine.registers[6] == 0 && !skr_x64_lapic_peek(&lapic, &vector));
            assert(device.mmio_accesses + pending.mmio_accesses + result.mmio_accesses == 33);
        }
        uint64_t entry;
        for (size_t leaf = 0; leaf < 4; ++leaf) {
            assert(skr_machine_read_le(&machine, TABLE_BASE + 3 * PAGE_SIZE + leaf * 8,
                                       8, &entry) == SKR_MACHINE_OK);
            assert((entry & (PTE_ACCESSED | PTE_DIRTY)) ==
                   (leaf ? (PTE_ACCESSED | PTE_DIRTY) : PTE_ACCESSED));
        }
    } else {
        assert(skr_x64_run_machine_io(&machine, pc, program.size, pc,
                                      registers, 300, mode, &result) == SKR_X64_RUN_OK);
        assert(result.mmio_accesses == 26);
    }
    if (mode == SKR_X64_RUN_NATIVE)
        assert(result.native_blocks > 0 && result.invalidated_blocks > 0);
    assert(result.machine.registers[8] == UINT64_C(0x74726976));
    assert(result.machine.registers[9] == 2 && result.machine.registers[10] == 2);
    assert(result.machine.registers[11] >= 8 && result.machine.registers[14] == 2);
    assert(result.machine.registers[12] == 1 && result.machine.registers[13] == 0);
    assert(result.machine.registers[15] == 513 && result.machine.registers[0] == 0);
    assert(ram[USED + 2] == 1 && ram[USED + 3] == 0);
    assert(!memcmp(ram + OUTPUT, disk + 512, 512));
    assert(!skr_virtio_mmio_irq_pending(&transport));
}

static void verify_access_stops(void) {
    uint8_t code[] = {0x8b, 0x03, 0xc3};
    uint8_t disk[512] = {0};
    SkrMachine machine = {0};
    SkrVirtioBlock block;
    SkrVirtioMmio transport = {0};
    assert(skr_virtio_block_init(&block, disk, sizeof disk));
    assert(skr_machine_map_ram(&machine, CODE_BASE, code, sizeof code,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_virtio_mmio_map(&transport, &machine, MMIO_BASE, &block) == SKR_MACHINE_OK);
    uint64_t registers[16] = {[0] = UINT64_MAX, [3] = MMIO_BASE};
    SkrX64RunResult result;
    assert(skr_x64_run_machine(&machine, CODE_BASE, sizeof code, CODE_BASE,
                               registers, 4, SKR_X64_RUN_REFERENCE, &result) ==
           SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_NOT_RAM && !result.mmio_accesses);
    assert(result.machine.registers[0] == UINT64_MAX && result.guest_pc == CODE_BASE);
    registers[3] = MMIO_BASE + 1; /* transport requires an aligned MMIO dword */
    assert(skr_x64_run_machine_io(&machine, CODE_BASE, sizeof code, CODE_BASE,
                                  registers, 4, SKR_X64_RUN_REFERENCE, &result) ==
           SKR_X64_RUN_MEMORY_FAULT);
    assert(result.memory_status == SKR_MACHINE_DEVICE_FAULT && !result.instructions);
    assert(result.machine.registers[0] == UINT64_MAX && result.guest_pc == CODE_BASE);

    uint8_t edge_bytes[16] = {0};
    const uint64_t edge = UINT64_C(0x00007ffffffffff8);
    assert(skr_machine_map_ram(&machine, edge, edge_bytes, sizeof edge_bytes,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    for (unsigned offset = 6; offset <= 8; ++offset) {
        registers[3] = edge + offset;
        assert(skr_x64_run_machine_io(&machine, CODE_BASE, sizeof code, CODE_BASE,
                                      registers, 4, SKR_X64_RUN_REFERENCE, &result) ==
               SKR_X64_RUN_MEMORY_FAULT);
        assert(result.memory_status == SKR_MACHINE_RANGE && !result.instructions);
        assert(result.machine.registers[0] == UINT64_MAX && result.guest_pc == CODE_BASE);
    }
}

int main(void) {
    verify_virtio(SKR_X64_RUN_REFERENCE, GUEST_FLAT);
    verify_virtio(SKR_X64_RUN_REFERENCE, GUEST_PAGED);
    verify_virtio(SKR_X64_RUN_REFERENCE, GUEST_SYSTEM);
    verify_access_stops();
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_virtio(SKR_X64_RUN_NATIVE, GUEST_FLAT);
        verify_virtio(SKR_X64_RUN_NATIVE, GUEST_PAGED);
        verify_virtio(SKR_X64_RUN_NATIVE, GUEST_SYSTEM);
        puts("AMD64 guest -> AArch64 -> VirtIO-MMIO sector and IRQ: PASS");
        puts("AMD64 paged guest -> AArch64 -> VirtIO-MMIO sector and xAPIC IRQ/EOI: PASS");
        puts("AMD64 system -> AArch64 -> VirtIO-MMIO -> xAPIC/IDT/IRETQ: PASS");
    } else {
        puts("AMD64 guest -> USIR -> VirtIO-MMIO sector and IRQ: PASS");
        puts("AMD64 paged guest -> USIR -> VirtIO-MMIO sector and xAPIC IRQ/EOI: PASS");
        puts("AMD64 system -> USIR -> VirtIO-MMIO -> xAPIC/IDT/IRETQ: PASS");
    }
    return 0;
}
