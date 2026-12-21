/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_split.h"

enum {
    DESCRIPTOR_BYTES = 16,
    RING_HEADER_BYTES = 4,
    AVAILABLE_ENTRY_BYTES = 2,
    USED_ENTRY_BYTES = 8,
    DESC_NEXT = 1,
    DESC_WRITE = 2,
    DESC_INDIRECT = 4,
    AVAIL_NO_INTERRUPT = 1,
    USED_NO_NOTIFY = 1
};

typedef struct RingSpan {
    uint64_t address;
    size_t size;
    const uint8_t *bytes;
} RingSpan;

typedef struct RingSpans {
    RingSpan descriptors;
    RingSpan available;
    RingSpan used;
    uint8_t *used_bytes;
} RingSpans;

static uint64_t read_le(const uint8_t *bytes, unsigned size) {
    uint64_t value = 0;
    for (unsigned index = 0; index < size; ++index)
        value |= (uint64_t)bytes[index] << (8 * index);
    return value;
}

static void write_le(uint8_t *bytes, unsigned size, uint32_t value) {
    for (unsigned index = 0; index < size; ++index) {
        bytes[index] = (uint8_t)value;
        value >>= 8;
    }
}

static int overlaps(uint64_t first, size_t first_size,
                    uint64_t second, size_t second_size) {
    return first < second ? second - first < first_size
                          : first - second < second_size;
}

static int aliases(RingSpan first, RingSpan second) {
    return overlaps(first.address, first.size, second.address, second.size) ||
           overlaps((uintptr_t)first.bytes, first.size,
                    (uintptr_t)second.bytes, second.size);
}

static SkrVirtioSplitStatus get_rings(const SkrMachine *machine,
                                       SkrVirtioSplitLayout layout,
                                       RingSpans *rings) {
    if (!layout.size || layout.size > SKR_VIRTIO_SPLIT_MAX_SIZE ||
        (layout.size & (layout.size - 1)) ||
        layout.descriptors % DESCRIPTOR_BYTES ||
        layout.available % AVAILABLE_ENTRY_BYTES ||
        layout.used % RING_HEADER_BYTES)
        return SKR_VIRTIO_SPLIT_INVALID_LAYOUT;

    rings->descriptors = (RingSpan){layout.descriptors,
                                   DESCRIPTOR_BYTES * (size_t)layout.size, NULL};
    rings->available = (RingSpan){layout.available,
                                 RING_HEADER_BYTES + AVAILABLE_ENTRY_BYTES *
                                                         (size_t)layout.size,
                                 NULL};
    rings->used = (RingSpan){layout.used,
                            RING_HEADER_BYTES + USED_ENTRY_BYTES * (size_t)layout.size,
                            NULL};
    if (skr_machine_ram_span(machine, rings->descriptors.address,
                              rings->descriptors.size, SKR_MACHINE_READ,
                              &rings->descriptors.bytes) != SKR_MACHINE_OK ||
        skr_machine_ram_span(machine, rings->available.address,
                              rings->available.size, SKR_MACHINE_READ,
                              &rings->available.bytes) != SKR_MACHINE_OK ||
        skr_machine_ram_write_span(machine, rings->used.address, rings->used.size,
                                    &rings->used_bytes) != SKR_MACHINE_OK)
        return SKR_VIRTIO_SPLIT_MEMORY_FAULT;
    rings->used.bytes = rings->used_bytes;
    if (aliases(rings->descriptors, rings->available) ||
        aliases(rings->descriptors, rings->used) || aliases(rings->available, rings->used))
        return SKR_VIRTIO_SPLIT_INVALID_LAYOUT;
    return SKR_VIRTIO_SPLIT_OK;
}

SkrVirtioSplitStatus skr_virtio_split_init(SkrVirtioSplit *queue,
                                           const SkrMachine *machine,
                                           SkrVirtioSplitLayout layout) {
    if (!queue || !machine) return SKR_VIRTIO_SPLIT_INVALID_ARGUMENT;
    RingSpans rings;
    SkrVirtioSplitStatus status = get_rings(machine, layout, &rings);
    if (status != SKR_VIRTIO_SPLIT_OK) return status;

    write_le(rings.used_bytes, RING_HEADER_BYTES, 0);
    *queue = (SkrVirtioSplit){machine, layout, 0};
    return SKR_VIRTIO_SPLIT_OK;
}

SkrVirtioSplitStatus skr_virtio_split_rebind_idle(SkrVirtioSplit *queue,
                                                  const SkrMachine *machine,
                                                  SkrVirtioSplitLayout layout,
                                                  uint16_t completed) {
    if (!queue || !machine) return SKR_VIRTIO_SPLIT_INVALID_ARGUMENT;
    RingSpans rings;
    SkrVirtioSplitStatus status = get_rings(machine, layout, &rings);
    if (status != SKR_VIRTIO_SPLIT_OK) return status;

    const uint8_t *used;
    if (skr_machine_ram_span(machine, layout.used, RING_HEADER_BYTES,
                             SKR_MACHINE_READ, &used) != SKR_MACHINE_OK ||
        used != rings.used.bytes)
        return SKR_VIRTIO_SPLIT_MEMORY_FAULT;
    const uint8_t *avail = rings.available.bytes;
    if ((read_le(used, 2) & ~(uint64_t)USED_NO_NOTIFY) ||
        (read_le(avail, 2) & ~(uint64_t)AVAIL_NO_INTERRUPT) ||
        read_le(used + 2, 2) != completed)
        return SKR_VIRTIO_SPLIT_MALFORMED;
    uint16_t pending = (uint16_t)(read_le(avail + 2, 2) - completed);
    if (pending > layout.size) return SKR_VIRTIO_SPLIT_MALFORMED;
    if (pending) return SKR_VIRTIO_SPLIT_RETRY;

    *queue = (SkrVirtioSplit){machine, layout, completed};
    return SKR_VIRTIO_SPLIT_OK;
}

static SkrVirtioSplitStatus collect_segments(
    const SkrVirtioSplit *queue, const RingSpans *rings, uint16_t head,
    SkrVirtioSplitSegment *segments, size_t *count, uint64_t *write_capacity) {
    uint8_t visited[SKR_VIRTIO_SPLIT_MAX_SIZE / 8] = {0};
    uint64_t total = 0;
    uint16_t index = head;
    int seen_writable = 0;
    do {
        if (index >= queue->layout.size) return SKR_VIRTIO_SPLIT_MALFORMED;
        unsigned word = index / 8u;
        uint8_t bit = (uint8_t)(1u << (index % 8u));
        if (visited[word] & bit) return SKR_VIRTIO_SPLIT_MALFORMED;
        visited[word] |= bit;
        const uint8_t *descriptor = rings->descriptors.bytes + DESCRIPTOR_BYTES *
                                                               (size_t)index;
        uint64_t address = read_le(descriptor, 8);
        uint32_t length = (uint32_t)read_le(descriptor + 8, 4);
        unsigned flags = (unsigned)read_le(descriptor + 12, 2);
        if (flags & ~(unsigned)(DESC_NEXT | DESC_WRITE | DESC_INDIRECT))
            return SKR_VIRTIO_SPLIT_MALFORMED;
        if (flags & DESC_INDIRECT) return SKR_VIRTIO_SPLIT_UNSUPPORTED;
        int writable = (flags & DESC_WRITE) != 0;
        if (seen_writable && !writable) return SKR_VIRTIO_SPLIT_MALFORMED;

        total += length;
        if (total > (UINT64_C(1) << 32)) return SKR_VIRTIO_SPLIT_MALFORMED;
        SkrVirtioSplitSegment segment = {NULL, NULL, length, writable};
        if (length) {
            SkrMachineStatus mapped;
            if (writable) {
                mapped = skr_machine_ram_write_span(queue->machine, address, length,
                                                     &segment.writable);
            } else {
                mapped = skr_machine_ram_span(queue->machine, address, length,
                                               SKR_MACHINE_READ, &segment.readable);
            }
            if (mapped != SKR_MACHINE_OK) return SKR_VIRTIO_SPLIT_MEMORY_FAULT;
            RingSpan span = {address, length, writable ? segment.writable
                                                       : segment.readable};
            if (aliases(span, rings->descriptors) || aliases(span, rings->available) ||
                aliases(span, rings->used))
                return SKR_VIRTIO_SPLIT_MALFORMED;
        }
        segments[(*count)++] = segment;
        if (writable) {
            seen_writable = 1;
            *write_capacity += length;
        }
        if (!(flags & DESC_NEXT)) break;
        index = (uint16_t)read_le(descriptor + 14, 2);
    } while (1);
    return SKR_VIRTIO_SPLIT_OK;
}

SkrVirtioSplitStatus skr_virtio_split_service(SkrVirtioSplit *queue,
                                              SkrVirtioSplitHandler handler,
                                              void *context,
                                              int *interrupt_requested) {
    if (interrupt_requested) *interrupt_requested = 0;
    if (!queue || !queue->machine || !handler)
        return SKR_VIRTIO_SPLIT_INVALID_ARGUMENT;
    RingSpans rings;
    SkrVirtioSplitStatus status = get_rings(queue->machine, queue->layout, &rings);
    if (status != SKR_VIRTIO_SPLIT_OK) return status;

    uint16_t available = (uint16_t)read_le(rings.available.bytes + 2, 2);
    uint16_t pending = (uint16_t)(available - queue->completed);
    if (pending == 0) return SKR_VIRTIO_SPLIT_EMPTY;
    if (pending > queue->layout.size) return SKR_VIRTIO_SPLIT_MALFORMED;
    unsigned flags = (unsigned)read_le(rings.available.bytes, 2);
    if (flags & ~(unsigned)AVAIL_NO_INTERRUPT) return SKR_VIRTIO_SPLIT_MALFORMED;
    size_t slot = queue->completed & (queue->layout.size - 1u);
    uint16_t head = (uint16_t)read_le(rings.available.bytes + RING_HEADER_BYTES +
                                        AVAILABLE_ENTRY_BYTES * slot, AVAILABLE_ENTRY_BYTES);

    SkrVirtioSplitSegment segments[SKR_VIRTIO_SPLIT_MAX_SIZE];
    size_t count = 0;
    uint64_t capacity = 0;
    status = collect_segments(queue, &rings, head, segments, &count, &capacity);
    if (status != SKR_VIRTIO_SPLIT_OK) return status;

    uint32_t length = 0;
    SkrVirtioSplitDisposition disposition = handler(context, segments, count, &length);
    if (disposition == SKR_VIRTIO_SPLIT_BLOCKED) return SKR_VIRTIO_SPLIT_RETRY;
    if (disposition != SKR_VIRTIO_SPLIT_COMPLETE || length > capacity)
        return SKR_VIRTIO_SPLIT_DEVICE_ERROR;
    uint8_t *element = rings.used_bytes + RING_HEADER_BYTES + USED_ENTRY_BYTES * slot;
    write_le(element, 4, head);
    write_le(element + 4, 4, length);
    ++queue->completed;
    write_le(rings.used_bytes + 2, 2, queue->completed);
    if (interrupt_requested) *interrupt_requested = !(flags & AVAIL_NO_INTERRUPT);
    return SKR_VIRTIO_SPLIT_OK;
}
