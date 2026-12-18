/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_NET_H
#define SKRILLEX_VIRTIO_NET_H

#include "skrillex/virtio_mmio.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_NET_F_MAC (UINT64_C(1) << 5)
#define SKR_VIRTIO_NET_F_STATUS (UINT64_C(1) << 16)
#define SKR_VIRTIO_NET_HEADER_BYTES 12u
#define SKR_VIRTIO_NET_FRAME_MIN 14u
#define SKR_VIRTIO_NET_FRAME_MAX 1514u
#define SKR_VIRTIO_NET_RX_PENDING 8u

typedef enum SkrVirtioNetSendResult {
    SKR_VIRTIO_NET_SEND_ACCEPTED = 0,
    SKR_VIRTIO_NET_SEND_RETRY,
    SKR_VIRTIO_NET_SEND_ERROR
} SkrVirtioNetSendResult;

/* Ethernet frames exclude FCS and the VirtIO header. The callback borrows bytes
 * only until return. ACCEPTED commits one whole frame, RETRY commits nothing,
 * ERROR commits nothing and fails the device. It may enqueue a synchronous RX reply on ACCEPTED,
 * but must not reenter queue service or retain the borrowed frame pointer. */
typedef struct SkrVirtioNetIo {
    void *context;
    SkrVirtioNetSendResult (*send)(void *context, const uint8_t *frame, size_t size);
} SkrVirtioNetIo;

typedef struct SkrVirtioNetFrame {
    size_t size;
    uint8_t bytes[SKR_VIRTIO_NET_FRAME_MAX];
} SkrVirtioNetFrame;

typedef struct SkrVirtioNet {
    SkrVirtioNetIo io;
    uint8_t mac[6];
    int link_up;
    SkrVirtioNetFrame pending[SKR_VIRTIO_NET_RX_PENDING];
    unsigned pending_head, pending_count;
    uint64_t tx_packets, tx_bytes, tx_dropped;
    uint64_t rx_packets, rx_bytes, rx_dropped;
} SkrVirtioNet;

typedef enum SkrVirtioNetReceiveResult {
    SKR_VIRTIO_NET_RX_QUEUED = 0,
    SKR_VIRTIO_NET_RX_FULL,
    SKR_VIRTIO_NET_RX_LINK_DOWN,
    SKR_VIRTIO_NET_RX_INVALID
} SkrVirtioNetReceiveResult;

/* Initializes a caller-owned device with a nonzero unicast MAC and an explicit
 * link state. No allocation, sockets, threads, host OS or guest OS dependence. */
int skr_virtio_net_init(SkrVirtioNet *device, const uint8_t mac[6],
                       SkrVirtioNetIo io, int link_up);

/* Copy one frame into the bounded host-side FIFO. No guest RAM is accessed.
 * Serialize with guest CPU/service. FULL leaves the incoming frame with caller
 * for retry/drop; existing pending packets are unchanged. Service via MMIO poll. */
SkrVirtioNetReceiveResult skr_virtio_net_enqueue_rx(
    SkrVirtioNet *device, const uint8_t *frame, size_t size);

/* Returns 1 if changed, 0 if unchanged, -1 if invalid. Notify the mapped
 * transport with skr_virtio_mmio_config_changed() when this returns 1. */
int skr_virtio_net_set_link(SkrVirtioNet *device, int link_up);

/* Modern device ID 1, queue 0 RX / queue 1 TX; MAC and STATUS optional, only
 * VERSION_1 required. No offloads, mergeable buffers or control queue. */
SkrMachineStatus skr_virtio_net_map(SkrVirtioMmio *transport, SkrMachine *machine,
                                   uint64_t base, SkrVirtioNet *device);

#ifdef __cplusplus
}
#endif

#endif
