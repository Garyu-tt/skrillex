/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real upstream renderer, actual MMIO/PIC wiring and host cleanup. This is a
 * host adapter regression, not a Linux distribution or presentation claim. */
#include "../tools/linux/replay_gpu.h"
#include "virtio_gpu_fixture.h"
#include <stdio.h>

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Pic8259 pic;
    ReplayGpu gpu;
    uint8_t ram[GPU_RAM_SIZE];
    uint16_t published;
} Fixture;

static void reg(Fixture *f, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&f->machine, REPLAY_GPU_BASE + offset, 4, value) == SKR_MACHINE_OK);
}
static uint32_t read_reg(Fixture *f, unsigned offset) {
    uint64_t value;
    assert(skr_machine_read_le(&f->machine, REPLAY_GPU_BASE + offset, 4, &value) == SKR_MACHINE_OK);
    return (uint32_t)value;
}
static void address(Fixture *f, unsigned offset, uint64_t value) {
    reg(f, offset, (uint32_t)value); reg(f, offset + 4, (uint32_t)(value >> 32));
}
static void setup(Fixture *f, ReplayGpuOptions options) {
    memset(f, 0, sizeof(*f)); skr_x64_pic8259_init(&f->pic);
    assert(skr_machine_map_ram(&f->machine, GPU_RAM, f->ram, sizeof(f->ram),
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(replay_gpu_attach(&f->gpu, &f->machine, &f->pic, options));
    assert(read_reg(f, 8) == 16 && read_reg(f, 0x108) == 1 && read_reg(f, 0x10c) == 2);
    assert(!replay_gpu_attach(&f->gpu, &f->machine, &f->pic, options));
    ReplayGpu second = {0};
    assert(!replay_gpu_attach(&second, &f->machine, &f->pic, options) && !second.backend);
    assert(read_reg(f, 8) == 16);
    reg(f, 0x70, 0); reg(f, 0x70, 1); reg(f, 0x70, 3);
    reg(f, 0x24, 1); reg(f, 0x20, 1); reg(f, 0x24, 0); reg(f, 0x20, 1); reg(f, 0x70, 11);
    for (unsigned q = 0; q < 2; ++q) {
        reg(f, 0x30, q); reg(f, 0x38, 8);
        address(f, 0x80, GPU_RAM + q * 0x1000);
        address(f, 0x90, GPU_RAM + q * 0x1000 + 0x200);
        address(f, 0xa0, GPU_RAM + q * 0x1000 + 0x400); reg(f, 0x44, 1);
    }
    reg(f, 0x70, 15); assert(read_reg(f, 0x70) == 15);
}
static uint8_t *send(Fixture *f, const uint8_t *command, unsigned size, unsigned response) {
    assert(size <= 0x1000 && response <= 0x1000);
    memcpy(f->ram + GPU_COMMAND, command, size);
    memset(f->ram + GPU_RESPONSE, 0xa5, 0x1000);
    gpu_put(f->ram, 8, GPU_RAM + GPU_COMMAND); gpu_put(f->ram + 8, 4, size);
    gpu_put(f->ram + 12, 2, 1); gpu_put(f->ram + 14, 2, 1);
    gpu_put(f->ram + 16, 8, GPU_RAM + GPU_RESPONSE); gpu_put(f->ram + 24, 4, response);
    gpu_put(f->ram + 28, 4, 2);
    gpu_put(f->ram + 0x204 + (f->published % 8) * 2, 2, 0);
    gpu_put(f->ram + 0x202, 2, ++f->published);
    /* No notification: the shared serialized service must drain the ring. */
    assert(replay_gpu_poll(&f->gpu));
    assert(gpu_get(f->ram + 0x402, 2) == f->published);
    assert(f->pic.line_level == (1u << REPLAY_GPU_IRQ));
    assert(read_reg(f, 0x60) == 1); reg(f, 0x64, 1);
    assert(!(f->pic.line_level & (1u << REPLAY_GPU_IRQ)));
    assert(!(read_reg(f, 0x70) & SKR_VIRTIO_MMIO_NEEDS_RESET));
    return f->ram + GPU_RESPONSE;
}
static void exercise(Fixture *f) {
    uint8_t cmd[96], *response;
    gpu_header(cmd, 24, 0x100, 0); response = send(f, cmd, 24, 408);
    assert(gpu_get(response, 4) == 0x1101);
    for (unsigned i = 24; i < 408; ++i) assert(!response[i]);
    gpu_header(cmd, 32, 0x108, 0); response = send(f, cmd, 32, 40);
    assert(gpu_get(response, 4) == 0x1102 && gpu_get(response + 24, 4) == 1);
    unsigned version = (unsigned)gpu_get(response + 28, 4), size = (unsigned)gpu_get(response + 32, 4);
    assert(version && size && size <= 4096 - 24);
    gpu_header(cmd, 32, 0x109, 0); gpu_put(cmd + 24, 4, 1); gpu_put(cmd + 28, 4, version);
    response = send(f, cmd, 32, 24 + size); assert(gpu_get(response, 4) == 0x1103);
    gpu_header(cmd, 96, 0x200, 1); gpu_put(cmd + 24, 4, 6); memcpy(cmd + 32, "runner", 6);
    assert(gpu_get(send(f, cmd, 96, 24), 4) == 0x1100);
    gpu_header(cmd, 40, 0x101, 0); gpu_put(cmd + 24, 4, 1); gpu_put(cmd + 28, 4, 67);
    gpu_put(cmd + 32, 4, 64); gpu_put(cmd + 36, 4, 64);
    assert(gpu_get(send(f, cmd, 40, 24), 4) == 0x1100);
    gpu_header(cmd, 48, 0x106, 0); gpu_put(cmd + 24, 4, 1); gpu_put(cmd + 28, 4, 1);
    gpu_put(cmd + 32, 8, GPU_RAM + GPU_BACKING); gpu_put(cmd + 40, 4, 16384);
    assert(gpu_get(send(f, cmd, 48, 24), 4) == 0x1100);
    uint8_t expected[16384];
    for (unsigned i = 0; i < sizeof(expected); ++i) expected[i] = (uint8_t)(i * 37 + i / 256);
    memcpy(f->ram + GPU_BACKING, expected, sizeof(expected));
    gpu_header(cmd, 56, 0x105, 0); gpu_put(cmd + 32, 4, 64); gpu_put(cmd + 36, 4, 64);
    gpu_put(cmd + 48, 4, 1); assert(gpu_get(send(f, cmd, 56, 24), 4) == 0x1100);
    memset(f->ram + GPU_BACKING, 0x55, sizeof(expected));
    gpu_header(cmd, 72, 0x206, 0); gpu_put(cmd + 36, 4, 64); gpu_put(cmd + 40, 4, 64);
    gpu_put(cmd + 44, 4, 1); gpu_put(cmd + 56, 4, 1);
    gpu_put(cmd + 4, 4, 1); gpu_put(cmd + 8, 8, UINT64_C(0xfedcba9876543210));
    response = send(f, cmd, 72, 24);
    assert(gpu_get(response, 4) == 0x1100 && gpu_get(response + 8, 8) == UINT64_C(0xfedcba9876543210));
    assert(!memcmp(f->ram + GPU_BACKING, expected, sizeof(expected)) && !f->gpu.device.failed);
    /* Deliberately leave a context, resource and attached shadow alive. Host
     * close must synchronously reset before freeing them or the guest RAM. */
    assert(f->gpu.device.stats.commands == 8 && f->gpu.device.stats.fence_waits == 5);
    assert(replay_gpu_close(&f->gpu) && !f->gpu.backend && !f->pic.line_level);
    assert(replay_gpu_close(&f->gpu));
}
int main(int argc, char **argv) {
    ReplayGpuOptions options = {.log = stderr};
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--software-test")) options.software_test = 1;
        else if (!strcmp(argv[i], "--gles")) options.gles = 1;
        else return 2;
    }
    Fixture *f = calloc(1, sizeof(*f)); assert(f);
    /* A rejected MMIO mapping must unwind EGL/VirGL and release the singleton. */
    skr_x64_pic8259_init(&f->pic);
    assert(skr_machine_map_ram(&f->machine, REPLAY_GPU_BASE, f->ram, 512,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(!replay_gpu_attach(&f->gpu, &f->machine, &f->pic, options));
    assert(!f->gpu.backend && f->machine.region_count == 1);
    setup(f, options); exercise(f); free(f);
    puts("Replay EGLDevice/VirGL: MMIO rollback, IRQ9, real capset, disconnected display, texture transfer and live-resource cleanup: PASS");
    return 0;
}
