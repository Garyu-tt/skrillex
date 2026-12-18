/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_system.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Host {
    ReplayDevices *devices;
    unsigned polls, waits, delivered, reject;
} Host;
static int output(void *context, uint8_t byte) {
    Host *host = context; assert(byte == 'K'); ++host->delivered; return 1;
}
static int service(void *context, int may_wait) {
    Host *host = context; ++host->polls;
    if (host->reject) return 0;
    if (may_wait && ++host->waits == 3)
        assert(skr_x64_pic8259_set_irq(&host->devices->pic, 7, 1));
    return 1;
}
static void put64(uint8_t *p, uint64_t value) {
    for (unsigned index = 0; index < 8; ++index) p[index] = (uint8_t)(value >> (index * 8));
}
static void port(ReplayDevices *devices, unsigned address, unsigned value) {
    uint32_t data = value;
    assert(skr_x64_pic8259_port_io(&devices->pic, (uint16_t)address, 1, 1, &data) == SKR_MACHINE_OK);
}
static void run(unsigned enabled, unsigned maximum, unsigned reject) {
    uint8_t *ram = calloc(1, 0x200000); assert(ram);
    SkrMachine machine = {0};
    assert(skr_machine_map_ram(&machine, 0, ram, 0x200000,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    put64(ram + 0x1000, 0x2003); put64(ram + 0x2000, 0x3003); put64(ram + 0x3000, 0x83);
    put64(ram + 0x7010, UINT64_C(0x00af9b000000ffff));
    put64(ram + 0x7018, UINT64_C(0x00cf93000000ffff));
    /* LIDT; STI; HLT; emit K; CLI; HLT. IRQ7 arrives only after three host waits. */
    const uint8_t code[] = {0xb8,0x00,0x50,0x00,0x00,0x0f,0x01,0x18,0xfb,0xf4,
        0xba,0xf8,0x03,0x00,0x00,0xb0,'K',0xee,0xfa,0xf4};
    memcpy(ram + 0x10000, code, sizeof code);
    const uint8_t handler[] = {0x50,0xb0,0x20,0xe6,0x20,0x58,0x48,0xcf};
    memcpy(ram + 0x12000, handler, sizeof handler);
    ram[0x5000] = 0xff; ram[0x5001] = 3; put64(ram + 0x5002, 0x6000);
    uint8_t *gate = ram + 0x6000 + 0x27 * 16;
    gate[0] = 0; gate[1] = 0x20; gate[2] = 16; gate[5] = 0x8e; gate[6] = 1;
    ReplayDevices devices; Host host = {.devices = &devices, .reject = reject};
    assert(replay_devices_init(&devices, output, &host));
    port(&devices, 0x20, 0x11); port(&devices, 0xa0, 0x11);
    port(&devices, 0x21, 0x20); port(&devices, 0xa1, 0x28);
    port(&devices, 0x21, 4); port(&devices, 0xa1, 2);
    port(&devices, 0x21, 1); port(&devices, 0xa1, 1);
    port(&devices, 0x21, 0x7f); port(&devices, 0xa1, 0xff);
    ReplayConfig config = {.entry = 0x10000, .budget = 1000, .max_calls = maximum,
        .mode = SKR_X64_RUN_REFERENCE, .service = enabled ? service : NULL, .service_context = &host};
    ReplayExecution result;
    int ok = replay_execute(&machine, &devices, &config, &result);
    assert(!result.accounting_fault && !result.idle.ticks);
    if (reject) {
        assert(!ok && !result.retired && !result.calls && !host.delivered && host.polls == 1);
    } else if (!enabled) {
        assert(ok && result.status == SKR_X64_RUN_HALTED && !host.delivered && !host.polls);
    } else if (maximum == 2) {
        assert(ok && result.status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.calls == 2);
        assert(host.waits == 1 && !host.delivered && result.retired == 4);
    } else {
        assert(ok && result.status == SKR_X64_RUN_HALTED && host.delivered == 1 && host.waits == 3);
        assert(!(result.state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF) && result.idle.pending_wakes == 1);
    }
    free(ram);
}
int main(void) {
    run(0, 20, 0); run(1, 20, 0); run(1, 2, 0); run(1, 20, 1);
    puts("Serialized host service: delayed IRQ resumes HLT, default unchanged, wait cap/error precise: PASS");
    return 0;
}
