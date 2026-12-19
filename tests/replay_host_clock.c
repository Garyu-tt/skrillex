/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_system.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct FakeTime {
    uint64_t now, requested;
    unsigned reads, waits, fail_read, fail_wait, backward_wait, irq_after;
    unsigned services, delivered;
    ReplayDevices *devices;
} FakeTime;
typedef struct Fixture {
    ReplayDevices devices;
    FakeTime time;
    SkrLinuxReplayHostTimeSource source;
    SkrLinuxReplayClock devices_clock;
    SkrLinuxReplayHostClock clock;
} Fixture;

static int now_ns(void *context, uint64_t *value) {
    FakeTime *time = context;
    ++time->reads;
    if (time->fail_read) return 0;
    *value = time->now;
    return 1;
}
static int wait_ns(void *context, uint64_t requested) {
    FakeTime *time = context;
    assert(requested && requested <= SKR_REPLAY_HOST_IDLE_MAX_NS);
    ++time->waits;
    if (time->fail_wait) return 0;
    time->requested += requested;
    time->now = time->backward_wait ? time->now - 1 : time->now + requested;
    if (time->irq_after && time->waits == time->irq_after)
        assert(skr_x64_pic8259_set_irq(&time->devices->pic, 7, 1));
    return 1;
}
static int output(void *context, uint8_t byte) {
    FakeTime *time = context;
    assert(byte == 'K'); ++time->delivered; return 1;
}
static int service(void *context, int may_wait) {
    FakeTime *time = context;
    assert(!may_wait); ++time->services; return 1;
}
static void pic_write(SkrX64Pic8259 *pic, unsigned port, unsigned value) {
    uint32_t data = value;
    assert(skr_x64_pic8259_port_io(pic, (uint16_t)port, 1, 1, &data) == SKR_MACHINE_OK);
}
static void pic_setup(SkrX64Pic8259 *pic, unsigned master, unsigned slave) {
    pic_write(pic, 0x20, 0x11); pic_write(pic, 0xa0, 0x11);
    pic_write(pic, 0x21, 0x20); pic_write(pic, 0xa1, 0x28);
    pic_write(pic, 0x21, 4); pic_write(pic, 0xa1, 2);
    pic_write(pic, 0x21, 1); pic_write(pic, 0xa1, 1);
    pic_write(pic, 0x21, master); pic_write(pic, 0xa1, slave);
}
static void pit_setup(SkrX64Pit8254 *pit, unsigned count, unsigned mode) {
    uint32_t value = 0x30 | mode << 1;
    assert(skr_x64_pit8254_port_io(pit, 0x43, 1, 1, &value) == SKR_MACHINE_OK);
    value = count & 255;
    assert(skr_x64_pit8254_port_io(pit, 0x40, 1, 1, &value) == SKR_MACHINE_OK);
    value = count >> 8;
    assert(skr_x64_pit8254_port_io(pit, 0x40, 1, 1, &value) == SKR_MACHINE_OK);
}
static void init(Fixture *f, int divided) {
    memset(f, 0, sizeof *f);
    f->time = (FakeTime){.now = 1000, .devices = &f->devices};
    assert(replay_devices_init(&f->devices, output, &f->time));
    pic_setup(&f->devices.pic, 0xff, 0xff);
    f->source = (SkrLinuxReplayHostTimeSource){now_ns, wait_ns, &f->time};
    f->devices_clock = (SkrLinuxReplayClock){.pit = &f->devices.pit,
        .pic = &f->devices.pic, .rtc = &f->devices.rtc, .uart = &f->devices.uart,
        .divided = divided};
    f->clock = (SkrLinuxReplayHostClock){.source = &f->source, .devices = &f->devices_clock};
    uint64_t value = UINT64_MAX;
    assert(skr_linux_replay_host_tsc_read(&f->clock, &value) && !value);
}
static void partition_and_offset(void) {
    Fixture f; init(&f, 1);
    pit_setup(&f.devices.pit, 1193, 2);
    f.devices.uart.fcr = 0x41; f.devices.uart.lcr = 3;
    assert(skr_x64_uart16550_receive(&f.devices.uart, 0x55));
    SkrX64Pit8254 expected_pit = f.devices.pit;
    SkrX64Rtc expected_rtc = f.devices.rtc;
    SkrX64Uart16550 expected_uart = f.devices.uart;
    SkrX64Pic8259 expected_pic = f.devices.pic;
    expected_uart.set_irq = NULL;
    (void)skr_x64_pit8254_advance(&expected_pit, &expected_pic, SKR_X64_RTC_HZ);
    skr_x64_rtc_advance(&expected_rtc, &expected_pic, SKR_X64_RTC_HZ);
    skr_x64_uart16550_advance(&expected_uart, SKR_X64_RTC_HZ);
    static const uint64_t endpoints[] = {1, 104, 105, 1234567, 333333333, 999999999, 1000000000};
    uint64_t value;
    for (unsigned i = 0; i < sizeof endpoints / sizeof endpoints[0]; ++i) {
        f.time.now = 1000 + endpoints[i];
        assert(skr_linux_replay_host_tsc_read(&f.clock, &value));
        assert(value == endpoints[i] * (SKR_X64_RTC_HZ * UINT64_C(8)) / 1000000000);
    }
    assert(!f.clock.fraction && value == SKR_X64_RTC_HZ * UINT64_C(8));
    assert(!memcmp(&f.devices.pit, &expected_pit, sizeof expected_pit));
    assert(!memcmp(f.devices.rtc.ram, expected_rtc.ram, sizeof expected_rtc.ram));
    assert(f.devices.rtc.phase == expected_rtc.phase && f.devices.rtc.ram[0] == 1);
    assert(f.devices.uart.rx_idle == expected_uart.rx_idle && f.devices.uart.rx_idle == SKR_X64_RTC_HZ);
    const uint64_t raw = f.clock.cycles;
    assert(skr_linux_replay_host_tsc_write(&f.clock, UINT64_MAX - 1));
    assert(skr_linux_replay_host_tsc_read(&f.clock, &value) && value == UINT64_MAX - 1);
    f.time.now += 1000;
    assert(skr_linux_replay_host_tsc_read(&f.clock, &value) && value == 7);
    assert(f.clock.cycles == raw + 9 && f.devices.rtc.phase == 1);
    init(&f, 0); f.time.now += 1000000000;
    assert(skr_linux_replay_host_tsc_read(&f.clock, &value) && value == SKR_X64_RTC_HZ);
}
static void clock_errors(void) {
    for (unsigned kind = 0; kind < 3; ++kind) {
        Fixture f; init(&f, 1);
        if (kind == 0) --f.time.now;
        else if (kind == 1) f.time.fail_read = 1;
        else { f.clock.cycles = UINT64_MAX - 3; f.time.now += 1000; }
        const SkrLinuxReplayHostClock before = f.clock;
        const ReplayDevices devices_before = f.devices;
        uint64_t value = 0xfeed;
        assert(!skr_linux_replay_host_tsc_read(&f.clock, &value) && value == 0xfeed);
        assert(f.clock.error == (kind == 0 ? SKR_REPLAY_CLOCK_BACKWARD :
                                kind == 1 ? SKR_REPLAY_CLOCK_PROVIDER : SKR_REPLAY_CLOCK_OVERFLOW));
        assert(f.clock.last_ns == before.last_ns && f.clock.cycles == before.cycles &&
               f.clock.fraction == before.fraction && f.clock.offset == before.offset);
        assert(!memcmp(&f.devices, &devices_before, sizeof devices_before));
        const unsigned reads = f.time.reads;
        assert(!skr_linux_replay_host_tsc_write(&f.clock, 42) && f.time.reads == reads);
    }
}
static void deadlines_and_wait(void) {
    Fixture f; init(&f, 1);
    pic_setup(&f.devices.pic, 0xfe, 0xff);
    pit_setup(&f.devices.pit, 20, 0);
    /* One partial CPU cycle plus a fractional cycle must shorten the wait. */
    f.time.now += 123;
    uint64_t value; assert(skr_linux_replay_host_tsc_read(&f.clock, &value) && value == 1);
    const ReplayDevices before = f.devices;
    assert(skr_linux_replay_host_deadline(&f.devices_clock) == 20);
    assert(!memcmp(&f.devices, &before, sizeof before));
    SkrX64SystemState state = {.halted = 1, .rflags = SKR_X64_INTERRUPT_RFLAGS_IF};
    SkrLinuxReplayIdle idle = {0};
    assert(skr_linux_replay_host_wait(&f.clock, &state, &idle) == 1);
    const uint64_t deadline = (UINT64_C(20) * 1000000000 + SKR_X64_RTC_HZ - 1) / SKR_X64_RTC_HZ;
    assert(f.time.requested == deadline - 123 && f.devices.pit.expirations == 1);
    assert(state.tsc == 160 && !idle.ticks && f.time.waits == 1);
    assert(skr_linux_replay_host_wait(&f.clock, &state, &idle) == 1 && f.time.waits == 1);
    assert(idle.pending_wakes == 1);
    state.rflags = 0;
    assert(!skr_linux_replay_host_wait(&f.clock, &state, &idle));
    state.rflags = SKR_X64_INTERRUPT_RFLAGS_IF; state.interrupt_shadow = 1;
    assert(!skr_linux_replay_host_wait(&f.clock, &state, &idle) && f.time.waits == 1);

    /* Masked PIT must not hide an eligible later RTC deadline. */
    init(&f, 1); pic_setup(&f.devices.pic, 0xfb, 0xfe);
    pit_setup(&f.devices.pit, 20, 0); f.devices.rtc.ram[11] |= 0x40;
    const ReplayDevices masked_before = f.devices;
    assert(skr_linux_replay_host_deadline(&f.devices_clock) == 1166);
    assert(!memcmp(&f.devices, &masked_before, sizeof masked_before));
    state.interrupt_shadow = 0;
    assert(skr_linux_replay_host_wait(&f.clock, &state, &idle) == 1);
    uint8_t vector; assert(skr_x64_pic8259_peek(&f.devices.pic, &vector) && vector == 0x28);

    /* UART timeout is also a real deadline; probing must not call its live
     * IRQ wire or mutate RX idle state. */
    init(&f, 1); pic_setup(&f.devices.pic, 0xeb, 0xfe);
    pit_setup(&f.devices.pit, 20, 0); f.devices.rtc.ram[11] |= 0x40;
    f.devices.uart.dll = 1; f.devices.uart.lcr = 3;
    f.devices.uart.fcr = 0x41; f.devices.uart.ier = 1; f.devices.uart.mcr = 8;
    assert(skr_x64_uart16550_receive(&f.devices.uart, 0x55));
    const ReplayDevices uart_before = f.devices;
    assert(skr_linux_replay_host_deadline(&f.devices_clock) == 415);
    assert(!memcmp(&f.devices, &uart_before, sizeof uart_before));
    assert(skr_linux_replay_host_wait(&f.clock, &state, &idle) == 1);
    assert(skr_x64_pic8259_peek(&f.devices.pic, &vector) && vector == 0x24);
    assert(f.devices.uart.rx_idle == 415 && f.devices.uart.irq_level);

    init(&f, 1); /* No eligible timer: sleep at most 10ms, then poll input. */
    assert(skr_linux_replay_host_wait(&f.clock, &state, &idle) == 1);
    assert(f.time.requested == SKR_REPLAY_HOST_IDLE_MAX_NS);
    f.time.fail_wait = 1;
    assert(skr_linux_replay_host_wait(&f.clock, &state, &idle) == -1);
    assert(f.clock.error == SKR_REPLAY_CLOCK_WAIT && f.clock.waits == 1);
}
static void put64(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (i * 8));
}
static void replay_hlt(unsigned maximum, unsigned error, SkrX64RunMode mode) {
    Fixture f; init(&f, 0); f.time.irq_after = 3;
    uint8_t *ram = calloc(1, 0x200000); assert(ram);
    SkrMachine machine = {0};
    assert(skr_machine_map_ram(&machine, 0, ram, 0x200000,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    put64(ram + 0x1000, 0x2003); put64(ram + 0x2000, 0x3003); put64(ram + 0x3000, 0x83);
    put64(ram + 0x7010, UINT64_C(0x00af9b000000ffff));
    put64(ram + 0x7018, UINT64_C(0x00cf93000000ffff));
    const uint8_t code[] = {0xb8,0x00,0x50,0x00,0x00,0x0f,0x01,0x18,0xfb,0xf4,
        0xba,0xf8,0x03,0x00,0x00,0xb0,'K',0xee,0xfa,0xf4};
    const uint8_t handler[] = {0x50,0xb0,0x20,0xe6,0x20,0x58,0x48,0xcf};
    memcpy(ram + 0x10000, code, sizeof code); memcpy(ram + 0x12000, handler, sizeof handler);
    ram[0x5000] = 0xff; ram[0x5001] = 3; put64(ram + 0x5002, 0x6000);
    uint8_t *gate = ram + 0x6000 + 0x27 * 16;
    gate[1] = 0x20; gate[2] = 16; gate[5] = 0x8e; gate[6] = 1;
    pic_setup(&f.devices.pic, 0x7f, 0xff);
    f.time.fail_read = error == 1; f.time.fail_wait = error == 2;
    f.time.backward_wait = error == 3;
    ReplayConfig config = {.entry = 0x10000, .budget = 1000, .max_calls = maximum,
        .mode = mode, .service = service, .service_context = &f.time,
        .host_clock = &f.source};
    ReplayExecution result;
    assert(replay_execute(&machine, &f.devices, &config, &result));
    assert(!result.accounting_fault && !result.idle.ticks);
    assert(result.host_clock_wait_ns == f.time.requested);
    if (error) {
        assert(result.status == SKR_X64_RUN_CLOCK_FAULT && !f.time.delivered);
        assert(result.retired == (error == 1 ? 0 : 4) && result.calls == 1);
        assert(result.clock_error == (error == 1 ? SKR_REPLAY_CLOCK_PROVIDER :
               error == 2 ? SKR_REPLAY_CLOCK_WAIT : SKR_REPLAY_CLOCK_BACKWARD));
    } else if (maximum == 2) {
        assert(result.status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.calls == 2);
        assert(f.time.waits == 1 && !f.time.delivered && result.retired == 4);
    } else {
        assert(result.status == SKR_X64_RUN_HALTED && result.retired == 14);
        assert(f.time.delivered == 1 && f.time.waits == 3 && result.host_clock_waits == 3);
        assert(!(result.state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF));
        assert(result.state.tsc == UINT64_C(3) * SKR_REPLAY_HOST_IDLE_MAX_NS * SKR_X64_RTC_HZ / 1000000000);
    }
    free(ram);
}
int main(void) {
    partition_and_offset(); clock_errors(); deadlines_and_wait();
    const SkrX64RunMode modes[] = {SKR_X64_RUN_REFERENCE, SKR_X64_RUN_NATIVE};
    for (unsigned i = 0; i < 2; ++i) {
        if (i && skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) break;
        replay_hlt(20, 0, modes[i]); replay_hlt(2, 0, modes[i]);
        replay_hlt(20, 1, modes[i]); replay_hlt(20, 2, modes[i]); replay_hlt(20, 3, modes[i]);
        printf("Host monotonic replay %s: 5 guest HLT/provider controls PASS\n", i ? "native" : "reference");
    }
    puts("Host monotonic replay: coherent clocks, TSC offset, bounded HLT, exact retirement, explicit failures: PASS");
    return 0;
}
