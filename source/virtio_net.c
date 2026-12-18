/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_net.h"

#include <string.h>

static int valid_mac(const uint8_t mac[6]) {
    if (!mac || (mac[0] & 1u)) return 0;
    unsigned nonzero = 0;
    for (unsigned index = 0; index < 6; ++index) nonzero |= mac[index];
    return nonzero != 0;
}

int skr_virtio_net_init(SkrVirtioNet *device, const uint8_t mac[6],
                       SkrVirtioNetIo io, int link_up) {
    if (!device || !valid_mac(mac) || !io.send || (link_up != 0 && link_up != 1))
        return 0;
    /* Permit mac to refer to the caller's previous device instance. */
    uint8_t saved_mac[6];
    memcpy(saved_mac, mac, sizeof saved_mac);
    *device = (SkrVirtioNet){.io = io, .link_up = link_up};
    memcpy(device->mac, saved_mac, sizeof saved_mac);
    return 1;
}

SkrVirtioNetReceiveResult skr_virtio_net_enqueue_rx(
    SkrVirtioNet *device, const uint8_t *frame, size_t size) {
    if (!device || !device->io.send || !frame ||
        size < SKR_VIRTIO_NET_FRAME_MIN || size > SKR_VIRTIO_NET_FRAME_MAX)
        return SKR_VIRTIO_NET_RX_INVALID;
    if (!device->link_up) return SKR_VIRTIO_NET_RX_LINK_DOWN;
    if (device->pending_count >= SKR_VIRTIO_NET_RX_PENDING) return SKR_VIRTIO_NET_RX_FULL;
    unsigned tail = (device->pending_head + device->pending_count) % SKR_VIRTIO_NET_RX_PENDING;
    memmove(device->pending[tail].bytes, frame, size);
    device->pending[tail].size = size;
    ++device->pending_count;
    return SKR_VIRTIO_NET_RX_QUEUED;
}

int skr_virtio_net_set_link(SkrVirtioNet *device, int link_up) {
    if (!device || !device->io.send || (link_up != 0 && link_up != 1)) return -1;
    if (device->link_up == link_up) return 0;
    device->link_up = link_up;
    return 1;
}

static int config_read(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    const SkrVirtioNet *device = context;
    uint8_t config[8];
    memcpy(config, device->mac, 6);
    config[6] = (uint8_t)device->link_up;
    config[7] = 0;
    if (offset >= sizeof config || width > sizeof config - offset) return 0;
    memcpy(bytes, config + offset, width);
    return 1;
}

static void reset(void *context) {
    SkrVirtioNet *device = context;
    device->pending_head = 0;
    device->pending_count = 0;
}

static int overlaps(const void *first, size_t first_size,
                    const void *second, size_t second_size) {
    uintptr_t left = (uintptr_t)first, right = (uintptr_t)second;
    return left < right ? right - left < first_size : left - right < second_size;
}

static SkrVirtioSplitDisposition transmit(
    SkrVirtioNet *device, const SkrVirtioSplitSegment *segments,
    size_t count, uint32_t *used_length) {
    uint8_t packet[SKR_VIRTIO_NET_HEADER_BYTES + SKR_VIRTIO_NET_FRAME_MAX];
    size_t size = 0;
    for (size_t index = 0; index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (segment->device_writable || (segment->length && !segment->readable) ||
            segment->length > sizeof packet - size)
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        if (segment->length) memcpy(packet + size, segment->readable, segment->length);
        size += segment->length;
    }
    if (size < SKR_VIRTIO_NET_HEADER_BYTES + SKR_VIRTIO_NET_FRAME_MIN ||
        (packet[0] & 1u) || packet[1] != 0)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    /* Unrecognized flag bits are ignored. No checksum/GSO features are offered;
     * hdr_len and checksum offsets must not be trusted or used on this path. */
    size_t frame_size = size - SKR_VIRTIO_NET_HEADER_BYTES;
    if (!device->link_up) {
        ++device->tx_dropped;
        *used_length = 0;
        return SKR_VIRTIO_SPLIT_COMPLETE;
    }
    SkrVirtioNetSendResult status = device->io.send(
        device->io.context, packet + SKR_VIRTIO_NET_HEADER_BYTES, frame_size);
    if (status == SKR_VIRTIO_NET_SEND_RETRY) return SKR_VIRTIO_SPLIT_BLOCKED;
    if (status != SKR_VIRTIO_NET_SEND_ACCEPTED) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    ++device->tx_packets;
    device->tx_bytes += frame_size;
    *used_length = 0; /* TX does not initialize any guest buffer bytes. */
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void consume_rx(SkrVirtioNet *device) {
    device->pending[device->pending_head].size = 0;
    device->pending_head = (device->pending_head + 1u) % SKR_VIRTIO_NET_RX_PENDING;
    --device->pending_count;
}

static SkrVirtioSplitDisposition receive(
    SkrVirtioNet *device, const SkrVirtioSplitSegment *segments,
    size_t count, uint32_t *used_length) {
    if (!device->pending_count) return SKR_VIRTIO_SPLIT_BLOCKED;
    const SkrVirtioNetFrame *frame = &device->pending[device->pending_head];
    if (frame->size < SKR_VIRTIO_NET_FRAME_MIN || frame->size > SKR_VIRTIO_NET_FRAME_MAX)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    uint64_t capacity = 0;
    for (size_t index = 0; index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (!segment->device_writable || (segment->length && !segment->writable))
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        if (segment->length) {
            if (overlaps(segment->writable, segment->length, device, sizeof *device))
                return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            for (size_t other = 0; other < index; ++other) {
                if (segments[other].length && overlaps(segment->writable, segment->length,
                      segments[other].writable, segments[other].length))
                    return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            }
        }
        capacity += segment->length;
    }
    size_t size = SKR_VIRTIO_NET_HEADER_BYTES + frame->size;
    if (capacity < size) {
        /* A too-small receive chain drops the packet, without truncating it or
         * writing beyond the supplied buffers. Return a zero-length used entry
         * so the driver can recycle its buffer and the queue keeps progressing. */
        ++device->rx_dropped;
        consume_rx(device);
        *used_length = 0;
        return SKR_VIRTIO_SPLIT_COMPLETE;
    }
    uint8_t packet[SKR_VIRTIO_NET_HEADER_BYTES + SKR_VIRTIO_NET_FRAME_MAX] = {0};
    packet[10] = 1; /* Modern header always contains num_buffers, even without MRG_RXBUF. */
    memcpy(packet + SKR_VIRTIO_NET_HEADER_BYTES, frame->bytes, frame->size);
    size_t copied = 0;
    for (size_t index = 0; index < count && copied < size; ++index) {
        size_t chunk = segments[index].length;
        if (chunk > size - copied) chunk = size - copied;
        if (chunk) memcpy(segments[index].writable, packet + copied, chunk);
        copied += chunk;
    }
    ++device->rx_packets;
    device->rx_bytes += frame->size;
    consume_rx(device);
    *used_length = (uint32_t)size;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static SkrVirtioSplitDisposition request(
    void *context, unsigned queue, uint64_t features,
    const SkrVirtioSplitSegment *segments, size_t count, uint32_t *used_length) {
    SkrVirtioNet *device = context;
    (void)features;
    if (!device || !device->io.send || !segments || !count ||
        count > SKR_VIRTIO_SPLIT_MAX_SIZE || !used_length)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
    if (queue == 0) return receive(device, segments, count, used_length);
    if (queue == 1) return transmit(device, segments, count, used_length);
    return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
}

SkrMachineStatus skr_virtio_net_map(SkrVirtioMmio *transport, SkrMachine *machine,
                                   uint64_t base, SkrVirtioNet *device) {
    if (!device || !device->io.send || !valid_mac(device->mac) ||
        (device->link_up != 0 && device->link_up != 1))
        return SKR_MACHINE_INVALID_ARGUMENT;
    SkrVirtioMmioEndpoint endpoint = {
        .context = device, .device_id = 1, .queue_count = 2, .config_bytes = 8,
        .offered_features = SKR_VIRTIO_NET_F_MAC | SKR_VIRTIO_NET_F_STATUS,
        .read_config = config_read, .request = request, .reset = reset
    };
    return skr_virtio_mmio_map_device(transport, machine, base, endpoint);
}
