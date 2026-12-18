/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_VIRTIO_GPU_FIXTURE_H
#define SKR_VIRTIO_GPU_FIXTURE_H
#include "skrillex/virtio_gpu.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#define GPU_RAM UINT64_C(0x1900000000)
#define GPU_ALIAS (GPU_RAM + UINT64_C(0x100000))
#define GPU_MMIO UINT64_C(0x40000000)
enum { GPU_RAM_SIZE = 0x20000, GPU_COMMAND = 0x2000, GPU_RESPONSE = 0xa000,
       GPU_BACKING = 0x10000, GPU_QUEUE_SIZE = 8 };
typedef struct GpuFixture {
    SkrMachine machine;
    SkrVirtioMmio transport;
    SkrVirtioGpu gpu;
    uint8_t ram[GPU_RAM_SIZE];
    uint16_t published[2];
} GpuFixture;
static inline void gpu_put(uint8_t *p, unsigned n, uint64_t value) {
    for (unsigned i = 0; i < n; ++i) { p[i] = (uint8_t)value; value >>= 8; }
}
static inline uint64_t gpu_get(const uint8_t *p, unsigned n) {
    uint64_t value = 0;
    for (unsigned i = 0; i < n; ++i) value |= (uint64_t)p[i] << (8u * i);
    return value;
}
static inline void gpu_mmio(GpuFixture *f, uint32_t offset, uint32_t value) {
    assert(skr_machine_write_le(&f->machine, GPU_MMIO + offset, 4, value) == SKR_MACHINE_OK);
}
static inline uint32_t gpu_mmio_read(GpuFixture *f, uint32_t offset) {
    uint64_t value = 0;
    assert(skr_machine_read_le(&f->machine, GPU_MMIO + offset, 4, &value) == SKR_MACHINE_OK);
    return (uint32_t)value;
}
static inline void gpu_address(GpuFixture *f, uint32_t low, uint64_t address) {
    gpu_mmio(f, low, (uint32_t)address); gpu_mmio(f, low + 4, (uint32_t)(address >> 32));
}
static inline void gpu_negotiate(GpuFixture *f, int virgl) {
    gpu_mmio(f, 0x70, 0); memset(f->published, 0, sizeof(f->published));
    gpu_mmio(f, 0x70, 1); gpu_mmio(f, 0x70, 3);
    gpu_mmio(f, 0x24, 1); gpu_mmio(f, 0x20, 1);
    gpu_mmio(f, 0x24, 0); gpu_mmio(f, 0x20, virgl ? 1 : 0); gpu_mmio(f, 0x70, 11);
    for (unsigned q = 0; q < 2; ++q) {
        uint64_t base = GPU_RAM + q * 0x1000u;
        gpu_mmio(f, 0x30, q); gpu_mmio(f, 0x38, GPU_QUEUE_SIZE);
        gpu_address(f, 0x80, base); gpu_address(f, 0x90, base + 0x200);
        gpu_address(f, 0xa0, base + 0x400); gpu_mmio(f, 0x44, 1);
        gpu_put(f->ram + q * 0x1000 + 0x202, 2, 0);
    }
    gpu_mmio(f, 0x70, 15); assert(gpu_mmio_read(f, 0x70) == 15);
}
static inline void gpu_fixture_init(GpuFixture *f, SkrVirtioGpuBackend backend,
                                     SkrVirtioGpuLimits limits) {
    memset(f, 0, sizeof(*f));
    assert(skr_machine_map_ram(&f->machine, GPU_RAM, f->ram, sizeof(f->ram),
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, GPU_ALIAS, f->ram + 0x1000, 0x1000,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, GPU_ALIAS + 0x2000, f->ram + 0xe000, 0x1000,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_virtio_gpu_init(&f->gpu, &f->machine, &f->transport, backend, limits, 1));
    assert(skr_virtio_mmio_map_device(&f->transport, &f->machine, GPU_MMIO,
                                     skr_virtio_gpu_endpoint(&f->gpu)) == SKR_MACHINE_OK);
    gpu_negotiate(f, 1);
}
static inline void gpu_descriptor(GpuFixture *f, unsigned queue, unsigned index,
                                    uint64_t address, uint32_t length, uint16_t flags, uint16_t next) {
    uint8_t *p = f->ram + queue * 0x1000 + index * 16;
    gpu_put(p, 8, address); gpu_put(p + 8, 4, length);
    gpu_put(p + 12, 2, flags); gpu_put(p + 14, 2, next);
}
static inline void gpu_prepare(GpuFixture *f, unsigned queue, const uint8_t *command,
                                 size_t size, uint32_t response_size) {
    assert(queue < 2 && size >= 24 && size <= 0x8000 && response_size <= 0x1000);
    memcpy(f->ram + GPU_COMMAND, command, size); memset(f->ram + GPU_RESPONSE, 0xa5, 0x1000);
    gpu_descriptor(f, queue, 0, GPU_RAM + GPU_COMMAND, 7, 1, 1);
    gpu_descriptor(f, queue, 1, GPU_RAM + GPU_COMMAND + 7, (uint32_t)size - 7,
                   response_size ? 1 : 0, 2);
    if (response_size) {
        uint32_t cut = response_size < 11 ? response_size : 11;
        gpu_descriptor(f, queue, 2, GPU_RAM + GPU_RESPONSE, cut,
                        response_size > cut ? 3 : 2, 3);
        if (response_size > cut)
            gpu_descriptor(f, queue, 3, GPU_RAM + GPU_RESPONSE + cut, response_size - cut, 2, 0);
    }
    unsigned slot = f->published[queue] & (GPU_QUEUE_SIZE - 1);
    gpu_put(f->ram + queue * 0x1000 + 0x204 + 2 * slot, 2, 0);
    ++f->published[queue]; gpu_put(f->ram + queue * 0x1000 + 0x202, 2, f->published[queue]);
}
static inline uint32_t gpu_complete(GpuFixture *f, unsigned queue) {
    gpu_mmio(f, 0x50, queue);
    assert(!(gpu_mmio_read(f, 0x70) & SKR_VIRTIO_MMIO_NEEDS_RESET));
    assert(gpu_get(f->ram + queue * 0x1000 + 0x402, 2) == f->published[queue]);
    unsigned slot = (f->published[queue] - 1) & (GPU_QUEUE_SIZE - 1);
    return (uint32_t)gpu_get(f->ram + queue * 0x1000 + 0x408 + 8 * slot, 4);
}
static inline uint32_t gpu_send(GpuFixture *f, const uint8_t *command, size_t size, uint32_t response_size) {
    gpu_prepare(f, 0, command, size, response_size); (void)gpu_complete(f, 0);
    return (uint32_t)gpu_get(f->ram + GPU_RESPONSE, 4);
}
static inline void gpu_header(uint8_t *p, size_t size, uint32_t type, uint32_t context) {
    memset(p, 0, size); gpu_put(p, 4, type); gpu_put(p + 16, 4, context);
}
static inline void gpu_create_context(GpuFixture *f, uint32_t context) {
    uint8_t p[96]; gpu_header(p, sizeof(p), 0x200, context);
    gpu_put(p + 24, 4, 7); memcpy(p + 32, "fixture", 7);
    assert(gpu_send(f, p, sizeof(p), 24) == 0x1100);
}
static inline void gpu_create_resource(GpuFixture *f, uint32_t id, uint32_t target,
                                       uint32_t format, uint32_t bind, uint32_t width, uint32_t height) {
    uint8_t p[72]; gpu_header(p, sizeof(p), 0x204, 0);
    uint32_t fields[] = {id, target, format, bind, width, height, 1, 1, 0, 0, 0, 0};
    for (unsigned i = 0; i < 12; ++i) gpu_put(p + 24 + 4 * i, 4, fields[i]);
    assert(gpu_send(f, p, sizeof(p), 24) == 0x1100);
}
static inline uint32_t gpu_resource_command(GpuFixture *f, uint32_t type, uint32_t ctx, uint32_t id) {
    uint8_t p[32]; gpu_header(p, sizeof(p), type, ctx); gpu_put(p + 24, 4, id);
    return gpu_send(f, p, sizeof(p), 24);
}
static inline uint32_t gpu_attach(GpuFixture *f, uint32_t id, uint64_t address, uint32_t size) {
    uint8_t p[48]; gpu_header(p, sizeof(p), 0x106, 0);
    gpu_put(p + 24, 4, id); gpu_put(p + 28, 4, 1);
    gpu_put(p + 32, 8, address); gpu_put(p + 40, 4, size);
    return gpu_send(f, p, sizeof(p), 24);
}
static inline uint32_t gpu_transfer(GpuFixture *f, uint32_t type, uint32_t ctx, uint32_t id,
                                    uint32_t width, uint32_t height, uint64_t offset) {
    uint8_t p[72]; gpu_header(p, sizeof(p), type, ctx);
    gpu_put(p + 36, 4, width); gpu_put(p + 40, 4, height); gpu_put(p + 44, 4, 1);
    gpu_put(p + 48, 8, offset); gpu_put(p + 56, 4, id);
    return gpu_send(f, p, sizeof(p), 24);
}
#endif
