/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_MMIO_H
#define SKRILLEX_VIRTIO_MMIO_H

#include "skrillex/virtio_block.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_MMIO_BYTES 0x200u
#define SKR_VIRTIO_MMIO_MAGIC UINT32_C(0x74726976)
#define SKR_VIRTIO_MMIO_VENDOR UINT32_C(0x4c524b53)
#define SKR_VIRTIO_MMIO_F_VERSION_1 (UINT64_C(1) << 32)

typedef enum SkrVirtioMmioStatusBit {
    SKR_VIRTIO_MMIO_ACKNOWLEDGE = 1u,
    SKR_VIRTIO_MMIO_DRIVER = 2u,
    SKR_VIRTIO_MMIO_DRIVER_OK = 4u,
    SKR_VIRTIO_MMIO_FEATURES_OK = 8u,
    SKR_VIRTIO_MMIO_NEEDS_RESET = 64u,
    SKR_VIRTIO_MMIO_FAILED = 128u
} SkrVirtioMmioStatusBit;

typedef enum SkrVirtioMmioInterrupt {
    SKR_VIRTIO_MMIO_IRQ_USED = 1u,
    SKR_VIRTIO_MMIO_IRQ_CONFIG = 2u
} SkrVirtioMmioInterrupt;

typedef struct SkrVirtioMmio {
    const SkrMachine *machine;
    SkrVirtioBlock *block;
    SkrVirtioSplit queue;
    SkrVirtioSplitLayout layout;
    uint64_t driver_features;
    uint32_t device_feature_selector;
    uint32_t driver_feature_selector;
    uint32_t queue_selector;
    uint32_t status;
    uint32_t interrupts;
    int ready;
    void (*set_irq)(void *context, unsigned level);
    void *irq_context;
} SkrVirtioMmio;

/*
 * Map one modern VirtIO-MMIO block device with one direct split queue at a
 * four-byte-aligned physical base. Zero-initialize device before mapping.
 * The caller owns device, the initialized block and its backing storage
 * for the lifetime of the mapping. Serialize guest CPU access and queue
 * service. Device fields are owned by the transport after successful mapping.
 * The device requires VERSION_1 and, for immutable media, RO. Writable media
 * support optional FLUSH. Register access and device reset use guest MMIO.
 */
SkrMachineStatus skr_virtio_mmio_map(SkrVirtioMmio *device, SkrMachine *machine,
                                     uint64_t base, SkrVirtioBlock *block);

/* Optionally connect one interrupt line before running the guest. The
 * callback receives the initial level and all subsequent transitions. */
void skr_virtio_mmio_connect_irq(SkrVirtioMmio *device,
                                 void (*set_irq)(void *context, unsigned level),
                                 void *context);

/* Level of the virtual interrupt line after a serialized access. */
int skr_virtio_mmio_irq_pending(const SkrVirtioMmio *device);

#ifdef __cplusplus
}
#endif

#endif
