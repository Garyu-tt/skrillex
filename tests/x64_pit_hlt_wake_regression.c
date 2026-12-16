/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_pic8259.h"
#include "skrillex/x64_pit8254.h"
#include "skrillex/x64_run.h"
#include "../tools/linux/replay_clock.h"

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
    uint64_t retired;
    SkrLinuxReplayIdle idle;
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

static void program_pit0(SkrX64Pit8254 *pit, unsigned count, unsigned mode) {
    uint32_t value = 0x30 | (mode << 1); /* channel 0, low/high, binary */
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

static SkrMachineStatus port_io(void *context, uint16_t port,
                                unsigned width, unsigned write,
                                uint32_t *value) {
    Platform *platform = context;
    return skr_x64_pic8259_port_io(&platform->pic, port, width, write, value);
}

static int wake(Fixture *f) {
    return skr_linux_replay_wake(&f->platform.pit, &f->platform.pic,
                                 &f->state, &f->platform.idle, NULL);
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
    if (arm_pit) program_pit0(&f->platform.pit, 4, 0);
    f->platform.source = skr_x64_pic8259_source(&f->platform.pic);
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

static SkrX64RunStatus run(Fixture *f, size_t budget, SkrX64RunMode mode,
                           SkrX64RunResult *result) {
    const SkrX64RunStatus status = skr_x64_run_system(
        &f->machine, &f->paging, &f->system, CODE, 0x1000,
        &f->state, budget, mode, result);
    assert(skr_linux_replay_commit_slice(&f->platform.pit, &f->platform.pic,
               &f->platform.retired, SKR_LINUX_REPLAY_MAX_RETIRED, budget, result));
    return status;
}

static void positive_wake(SkrX64RunMode mode) {
    init_fixture(&fixture, 1, 1, 0xfe);
    SkrX64RunResult result;
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 2 && !result.interrupt_entries);
    assert(fixture.state.halted && fixture.state.rip == CODE + 2);
    assert(fixture.state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF);
    assert(fixture.state.tsc == 12);
    assert(fixture.platform.pit.counter == 2);

    assert(wake(&fixture));
    assert(fixture.state.tsc == 14);
    assert(fixture.platform.retired == 2 && fixture.state.halted);
    assert(fixture.platform.idle.ticks == 2 && fixture.platform.idle.pit_wakes == 1);
    assert(fixture.platform.pit.expirations == 1 &&
           !fixture.platform.pit.armed);

    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.instructions == 5 && result.interrupt_entries == 1 &&
           result.interrupt_returns == 1 && result.interrupt_vector == 0x20);
    assert(result.port_io_accesses == 1);
    assert(fixture.platform.pic.accepted == 1);
    assert(!fixture.platform.pic.master.isr &&
           !fixture.platform.pic.master.irr);
    assert(fixture.state.halted && fixture.state.rip == CODE + 4);
    assert(!(fixture.state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
    assert(fixture.state.tsc == 19 &&
           fixture.platform.retired == 7);
    if (mode == SKR_X64_RUN_NATIVE) assert(result.native_blocks);
}

static void masked_irq_does_not_spin(SkrX64RunMode mode) {
    init_fixture(&fixture, 1, 1, 0xff);
    SkrX64RunResult result;
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(!wake(&fixture));
    assert(fixture.state.tsc == 12 && fixture.state.halted);
    assert(!fixture.platform.pic.master.irr && fixture.platform.pit.counter == 2);
    assert(!fixture.platform.idle.pit_wakes && !fixture.platform.idle.ticks);
}

static void disabled_or_unarmed_does_not_advance(SkrX64RunMode mode) {
    SkrX64RunResult result;
    init_fixture(&fixture, 0, 1, 0xfe);
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    const uint64_t disabled_tick = fixture.state.tsc;
    assert(!wake(&fixture));
    assert(fixture.state.tsc == disabled_tick &&
           fixture.platform.pit.counter == 3);

    init_fixture(&fixture, 1, 0, 0xfe);
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    const uint64_t unarmed_tick = fixture.state.tsc;
    assert(!wake(&fixture));
    assert(fixture.state.tsc == unarmed_tick &&
           !fixture.platform.pit.armed);
}

static void pending_pic_precedes_next_deadline(SkrX64RunMode mode) {
    /* IRQ4 from another device must work even with IRQ0 masked. */
    init_fixture(&fixture, 1, 1, 0xef);
    const unsigned vector = IRQ_VECTOR + 4;
    memcpy(fixture.ram + IDT + vector * 16, fixture.ram + IDT + IRQ_VECTOR * 16, 16);
    fixture.system.idt.limit = vector * 16 + 15;
    SkrX64RunResult result;
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(skr_x64_pic8259_set_irq(&fixture.platform.pic, 4, 1));
    assert(wake(&fixture));
    assert(fixture.platform.idle.pending_wakes == 1 && !fixture.platform.idle.ticks);
    assert(fixture.platform.pit.counter == 2 && fixture.state.tsc == 12);
    assert(fixture.state.halted && !fixture.platform.pic.accepted);
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.interrupt_entries == 1 && result.interrupt_returns == 1 &&
           result.interrupt_vector == vector && fixture.platform.pic.accepted == 1);
    assert(fixture.platform.retired == 7 && fixture.state.tsc == 17);
}

static void pending_one_shot(SkrX64RunMode mode) {
    init_fixture(&fixture, 1, 0, 0xfe);
    program_pit0(&fixture.platform.pit, 2, 0);
    SkrX64RunResult result;
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(!fixture.platform.pit.armed && fixture.platform.pit.expirations == 1);
    assert(wake(&fixture) && fixture.platform.idle.pending_wakes == 1);
    assert(!fixture.platform.idle.ticks && fixture.state.tsc == 12);
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    assert(result.interrupt_entries == 1 && fixture.platform.pic.accepted == 1);
}

static void in_service_does_not_advance(SkrX64RunMode mode) {
    init_fixture(&fixture, 1, 1, 0xfe);
    SkrX64RunResult result;
    assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
    SkrX64Pic8259 *pic = &fixture.platform.pic;
    assert(skr_x64_pic8259_set_irq(pic, 0, 1));
    assert(skr_x64_pic8259_set_irq(pic, 0, 0));
    assert(skr_x64_pic8259_accept(pic, IRQ_VECTOR));
    assert(!wake(&fixture));
    assert(!pic->master.irr && pic->master.isr == 1);
    assert(fixture.platform.pit.counter == 2 && fixture.state.tsc == 12);
    pic_write(pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(wake(&fixture) && fixture.state.tsc == 14);
}

static void wrmsr_does_not_rebase_pit(SkrX64RunMode mode) {
    /* Test backwards, forwards and wrapping TSC writes with both a single
     * slice and a boundary immediately following the retiring WRMSR. */
    static const uint64_t values[] = {0, UINT64_C(0x123456789abcdef0), UINT64_MAX - 4};
    static const unsigned char code[] = {0x0f, 0x30, 0xfb, 0xf4, 0xfa, 0xf4};
    for (unsigned split = 0; split < 2; ++split) {
        for (size_t i = 0; i < sizeof values / sizeof values[0]; ++i) {
            init_fixture(&fixture, 1, 0, 0xfe);
            program_pit0(&fixture.platform.pit, 8, 2);
            memcpy(fixture.ram + CODE, code, sizeof code);
            fixture.state.registers[0] = (uint32_t)values[i];
            fixture.state.registers[1] = SKR_X64_MSR_TSC;
            fixture.state.registers[2] = values[i] >> 32;
            SkrX64RunResult result;
            if (split) {
                assert(run(&fixture, 1, mode, &result) == SKR_X64_RUN_BUDGET_EXHAUSTED);
                assert(fixture.state.tsc == values[i] + 1 && fixture.platform.pit.counter == 7);
            }
            assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
            assert(fixture.platform.retired == 3 && fixture.state.tsc == values[i] + 3);
            assert(fixture.platform.pit.counter == 5 && !fixture.platform.pit.expirations);
            assert(wake(&fixture) && fixture.platform.idle.ticks == 5);
            assert(fixture.state.tsc == values[i] + 8 && fixture.platform.pit.counter == 8);
            assert(fixture.platform.pit.expirations == 1);
            assert(run(&fixture, 16, mode, &result) == SKR_X64_RUN_HALTED);
            assert(fixture.platform.retired == 8 && fixture.platform.pit.counter == 3);
            assert(fixture.state.tsc == values[i] + 13 && fixture.platform.pic.accepted == 1);
        }
    }
}

static void accounting_refusal_keeps_clock(void) {
    init_fixture(&fixture, 1, 1, 0xfe);
    Platform *p = &fixture.platform;
    SkrX64RunResult result = {.instructions = 4};
    assert(!skr_linux_replay_commit_slice(&p->pit, &p->pic, &p->retired, 4, 3, &result));
    assert(!skr_linux_replay_commit_slice(&p->pit, &p->pic, &p->retired, 3, 4, &result));
    result.instructions = 0;
    assert(skr_linux_replay_commit_slice(&p->pit, &p->pic, &p->retired, 4, 4, &result));
    assert(!p->retired && p->pit.counter == 4 && !p->pit.expirations && !p->pic.master.irr);
}

static void verify(SkrX64RunMode mode) {
    positive_wake(mode);
    masked_irq_does_not_spin(mode);
    disabled_or_unarmed_does_not_advance(mode);
    pending_pic_precedes_next_deadline(mode);
    pending_one_shot(mode);
    in_service_does_not_advance(mode);
    wrmsr_does_not_rebase_pit(mode);
}

int main(void) {
    accounting_refusal_keeps_clock();
    verify(SKR_X64_RUN_REFERENCE);
    puts("AMD64 PIT0/PIC IRQ0 deterministic HLT wake: PASS");
    puts("Reference WRMSR/TSC, pending IRQ0/4, blocked and periodic PIT wake: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify(SKR_X64_RUN_NATIVE);
        puts("AArch64 WRMSR/TSC, pending IRQ0/4, blocked and periodic PIT wake: PASS");
    }
    return 0;
}
