/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_pic8259.h"
#include "skrillex/x64_pit8254.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    RAM_BYTES = 4 * 1024 * 1024,
    PML4 = 0x1000,
    PDPT = 0x2000,
    PD = 0x3000,
    CODE = 0x10000,
    HANDLER = 0x10100,
    IDT = 0x20000,
    STACK = 0x30000,
    IRQ_VECTOR = 0x20
};

typedef struct Platform {
    SkrX64Pic8259 pic;
    SkrX64Pit8254 pit;
    SkrX64InterruptSource source;
    uint64_t last_tick;
    uint64_t idle_ticks;
    unsigned idle_wakes;
} Platform;

typedef struct Fixture {
    SkrMachine machine;
    SkrX64MmuConfig paging;
    SkrX64SystemConfig system;
    SkrX64SystemState state;
    Platform platform;
    unsigned char ram[RAM_BYTES];
} Fixture;

static Fixture fixture;

static void put64(unsigned char *bytes, size_t address, uint64_t value) {
    for (unsigned byte = 0; byte < 8; ++byte)
        bytes[address + byte] = (unsigned char)(value >> (byte * 8));
}
static void pic_write(SkrX64Pic8259 *pic, uint16_t port, uint8_t byte) {
    uint32_t value = byte;
    assert(skr_x64_pic8259_port_io(pic, port, 1, 1, &value) ==
           SKR_MACHINE_OK);
}

static void program_pic(SkrX64Pic8259 *pic, uint8_t master_mask) {
    skr_x64_pic8259_init(pic);
    pic_write(pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x11);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_COMMAND, 0x11);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0x20);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0x28);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0x04);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0x02);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0x01);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0x01);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, master_mask);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0xff);
}

static void program_pit0(SkrX64Pit8254 *pit, unsigned count) {
    uint32_t value = 0x30; /* channel 0, low/high, mode 0, binary */
    assert(count && count <= 0xffff);
    assert(skr_x64_pit8254_port_io(pit, SKR_X64_PIT8254_COMMAND,
                                   1, 1, &value) == SKR_MACHINE_OK);
    value = count & 0xff;
    assert(skr_x64_pit8254_port_io(pit, SKR_X64_PIT8254_CHANNEL0,
                                   1, 1, &value) == SKR_MACHINE_OK);
    value = count >> 8;
    assert(skr_x64_pit8254_port_io(pit, SKR_X64_PIT8254_CHANNEL0,
                                   1, 1, &value) == SKR_MACHINE_OK);
}

static void advance_to(Platform *platform, uint64_t tick) {
    assert(tick >= platform->last_tick);
    const uint64_t elapsed = tick - platform->last_tick;
    platform->last_tick = tick;
    (void)skr_x64_pit8254_advance(&platform->pit, &platform->pic, elapsed);
}

static SkrMachineStatus port_io(void *context, uint16_t port,
                                unsigned width, unsigned write,
                                uint32_t *value) {
    Platform *platform = context;
    return skr_x64_pic8259_port_io(&platform->pic, port, width, write, value);
}

static int deterministic_idle_wake(Platform *platform,
                                   SkrX64SystemState *state) {
    if (!state->halted ||
        !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF) ||
        !platform->pit.armed || !platform->pit.counter)
        return 0;
    const uint64_t delta = platform->pit.counter;
    state->tsc += delta;
    advance_to(platform, state->tsc);
    uint8_t vector = 0;
    if (!skr_x64_pic8259_peek(&platform->pic, &vector)) return 0;
    assert(vector == IRQ_VECTOR);
    platform->idle_ticks += delta;
    ++platform->idle_wakes;
    return 1;
}

static void init_fixture(Fixture *f, int enable_interrupts,
                         int arm_pit, uint8_t master_mask) {
    memset(f, 0, sizeof *f);
    put64(f->ram, PML4, PDPT | UINT64_C(3));
    put64(f->ram, PDPT, PD | UINT64_C(3));
    put64(f->ram, PD, UINT64_C(0x83));
    put64(f->ram, PD + 8, UINT64_C(0x200000) | UINT64_C(0x83));

    static const unsigned char enabled_code[] = {0xfb, 0xf4, 0xfa, 0xf4};
    static const unsigned char disabled_code[] = {0xf4};
    static const unsigned char handler[] = {
        0xb0, 0x20,       /* mov al,0x20 */
        0xe6, 0x20,       /* out 0x20,al: non-specific EOI */
        0x48, 0xcf        /* iretq */
    };
    const unsigned char *code = enable_interrupts ? enabled_code : disabled_code;
    const size_t code_size = enable_interrupts ? sizeof enabled_code
                                                : sizeof disabled_code;
    memcpy(f->ram + CODE, code, code_size);
    memcpy(f->ram + HANDLER, handler, sizeof handler);

    const size_t gate = IDT + IRQ_VECTOR * 16u;
    const uint64_t low = (HANDLER & UINT64_C(0xffff)) |
        (UINT64_C(8) << 16) | (UINT64_C(0x8e) << 40) |
        ((HANDLER & UINT64_C(0xffff0000)) << 32);
    put64(f->ram, gate, low);
    put64(f->ram, gate + 8, (uint64_t)HANDLER >> 32);

    assert(skr_machine_map_ram(&f->machine, 0, f->ram, sizeof f->ram,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) ==
        SKR_MACHINE_OK);
    f->paging = (SkrX64MmuConfig){
        .cr3 = PML4, .physical_address_bits = 32, .write_protect = 1
    };
    program_pic(&f->platform.pic, master_mask);
    skr_x64_pit8254_init(&f->platform.pit);
    if (arm_pit) program_pit0(&f->platform.pit, 4);
    f->platform.source = skr_x64_pic8259_source(&f->platform.pic);
    f->platform.last_tick = 10;
    f->system = (SkrX64SystemConfig){
        .idt = {.idtr_base = IDT, .limit = IRQ_VECTOR * 16 + 15,
                .cs = 8, .ss = 16},
        .port_io = port_io, .port_io_context = &f->platform,
        .interrupt_source = &f->platform.source
    };
    f->state = (SkrX64SystemState){
        .registers = {[4] = STACK}, .rip = CODE,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS,
        .tsc = 10
    };
}

static SkrX64RunStatus run(Fixture *f, size_t budget,
                           SkrX64RunResult *result) {
    const SkrX64RunStatus status = skr_x64_run_system(
        &f->machine, &f->paging, &f->system, CODE, 0x1000,
        &f->state, budget, SKR_X64_RUN_REFERENCE, result);
    advance_to(&f->platform, f->state.tsc);
    return status;
}

static void positive_wake(void) {
    init_fixture(&fixture, 1, 1, 0xfe);
    SkrX64RunResult result;
    assert(run(&fixture, 16, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.interrupt_entries);
    assert(fixture.state.halted && fixture.state.rip == CODE + 2);
    assert(fixture.state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF);
    assert(fixture.state.tsc == 12);
    assert(fixture.platform.pit.counter == 2);

    assert(deterministic_idle_wake(&fixture.platform, &fixture.state));
    assert(fixture.state.tsc == 14);
    assert(fixture.platform.last_tick == 14);
    assert(fixture.platform.idle_ticks == 2 &&
           fixture.platform.idle_wakes == 1);
    assert(fixture.platform.pit.expirations == 1 &&
           !fixture.platform.pit.armed);

    assert(run(&fixture, 16, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 5 && result.interrupt_entries == 1 &&
           result.interrupt_returns == 1 && result.interrupt_vector == 0x20);
    assert(result.port_io_accesses == 1);
    assert(fixture.platform.pic.accepted == 1);
    assert(!fixture.platform.pic.master.isr &&
           !fixture.platform.pic.master.irr);
    assert(fixture.state.halted && fixture.state.rip == CODE + 4);
    assert(!(fixture.state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
    assert(fixture.state.tsc == 19 &&
           fixture.platform.last_tick == 19);
}

static void masked_irq_does_not_spin(void) {
    init_fixture(&fixture, 1, 1, 0xff);
    SkrX64RunResult result;
    assert(run(&fixture, 16, &result) == SKR_X64_RUN_HALTED);
    assert(!deterministic_idle_wake(&fixture.platform, &fixture.state));
    assert(fixture.state.tsc == 14 && fixture.state.halted);
    assert(fixture.platform.pic.master.irr & 1u);
    assert(!fixture.platform.idle_wakes && !fixture.platform.idle_ticks);
}

static void disabled_or_unarmed_does_not_advance(void) {
    SkrX64RunResult result;
    init_fixture(&fixture, 0, 1, 0xfe);
    assert(run(&fixture, 16, &result) == SKR_X64_RUN_HALTED);
    const uint64_t disabled_tick = fixture.state.tsc;
    assert(!deterministic_idle_wake(&fixture.platform, &fixture.state));
    assert(fixture.state.tsc == disabled_tick &&
           fixture.platform.pit.counter == 3);

    init_fixture(&fixture, 1, 0, 0xfe);
    assert(run(&fixture, 16, &result) == SKR_X64_RUN_HALTED);
    const uint64_t unarmed_tick = fixture.state.tsc;
    assert(!deterministic_idle_wake(&fixture.platform, &fixture.state));
    assert(fixture.state.tsc == unarmed_tick &&
           !fixture.platform.pit.armed);
}

int main(void) {
    positive_wake();
    masked_irq_does_not_spin();
    disabled_or_unarmed_does_not_advance();
    puts("AMD64 PIT0/PIC IRQ0 deterministic HLT wake: PASS");
    return 0;
}
