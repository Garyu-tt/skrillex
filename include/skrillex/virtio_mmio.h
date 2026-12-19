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
#define SKR_VIRTIO_MMIO_MAX_QUEUES 8u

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

/* A device-specific endpoint for the common modern MMIO transport. The
 * description is copied at map time; context and callbacks remain caller-owned.
 * Features are immutable until unmapping. VERSION_1 is supplied and required by
 * the transport. Other required bits must be a subset of offered_features.
 * All advertised queues must be configured before DRIVER_OK. No callback may
 * reenter MMIO/queue service or change guest mappings. request has the same
 * COMPLETE/BLOCKED/FAILED contract as SkrVirtioSplitHandler. */
typedef struct SkrVirtioMmioEndpoint {
    void *context;
    uint32_t device_id;
    uint16_t queue_count;
    uint16_t config_bytes;
    uint64_t offered_features;
    uint64_t required_features;
    int (*read_config)(void *context, uint64_t offset, uint8_t *bytes, size_t width);
    int (*write_config)(void *context, uint64_t offset, const uint8_t *bytes, size_t width);
    SkrVirtioSplitDisposition (*request)(
        void *context, unsigned queue, uint64_t negotiated_features,
        const SkrVirtioSplitSegment *segments, size_t count, uint32_t *used_length);
    void (*reset)(void *context);
} SkrVirtioMmioEndpoint;

typedef struct SkrVirtioMmioQueue {
    SkrVirtioSplit queue;
    SkrVirtioSplitLayout layout;
    int ready;
} SkrVirtioMmioQueue;

typedef struct SkrVirtioMmio {
    const SkrMachine *machine;
    SkrVirtioBlock *block;
    SkrVirtioMmioEndpoint endpoint;
    SkrVirtioMmioQueue queues[SKR_VIRTIO_MMIO_MAX_QUEUES];
    uint64_t driver_features;
    uint32_t device_feature_selector;
    uint32_t driver_feature_selector;
    uint32_t queue_selector;
    uint32_t status;
    uint32_t interrupts;
    uint32_t config_generation;
    void (*set_irq)(void *context, unsigned level);
    void *irq_context;
} SkrVirtioMmio;

/* Map a generic endpoint. Only direct split rings are offered: unsupported
 * transport feature bits 24..41 (except VERSION_1) and reserved bits 42..49
 * are rejected. Device config
 * has up to 256 bytes with aligned 1/2/4-byte access; write_config is optional. */
SkrMachineStatus skr_virtio_mmio_map_device(
    SkrVirtioMmio *device, SkrMachine *machine, uint64_t base,
    SkrVirtioMmioEndpoint endpoint);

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

/* Service each ready queue at most its configured size. Call on the same
 * serialized execution path as guest CPU access, including while the guest is
 * halted waiting for I/O. Returns completed chains; -1 means invalid input.
 * Retry leaves a chain pending. Queue errors raise NEEDS_RESET/config IRQ. */
int skr_virtio_mmio_poll(SkrVirtioMmio *device);

/* The endpoint changed read-only configuration. Increment the generation and
 * raise the config interrupt after DRIVER_OK. Call serialized with CPU access. */
void skr_virtio_mmio_config_changed(SkrVirtioMmio *device);

#ifdef __cplusplus
}
#endif

#endif
