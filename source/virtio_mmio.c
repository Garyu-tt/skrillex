/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_mmio.h"

enum {
    REG_MAGIC = 0x000,
    REG_VERSION = 0x004,
    REG_DEVICE_ID = 0x008,
    REG_VENDOR_ID = 0x00c,
    REG_DEVICE_FEATURES = 0x010,
    REG_DEVICE_FEATURES_SEL = 0x014,
    REG_DRIVER_FEATURES = 0x020,
    REG_DRIVER_FEATURES_SEL = 0x024,
    REG_QUEUE_SEL = 0x030,
    REG_QUEUE_NUM_MAX = 0x034,
    REG_QUEUE_NUM = 0x038,
    REG_QUEUE_READY = 0x044,
    REG_QUEUE_NOTIFY = 0x050,
    REG_INTERRUPT_STATUS = 0x060,
    REG_INTERRUPT_ACK = 0x064,
    REG_STATUS = 0x070,
    REG_QUEUE_DESC_LOW = 0x080,
    REG_QUEUE_DESC_HIGH = 0x084,
    REG_QUEUE_DRIVER_LOW = 0x090,
    REG_QUEUE_DRIVER_HIGH = 0x094,
    REG_QUEUE_DEVICE_LOW = 0x0a0,
    REG_QUEUE_DEVICE_HIGH = 0x0a4,
    REG_SHM_SEL = 0x0ac,
    REG_SHM_LEN_LOW = 0x0b0,
    REG_SHM_LEN_HIGH = 0x0b4,
    REG_CONFIG_GENERATION = 0x0fc,
    REG_CONFIG = 0x100
};

static uint64_t device_features(const SkrVirtioMmio *device) {
    return SKR_VIRTIO_MMIO_F_VERSION_1 | device->endpoint.offered_features;
}

static void write_le(uint8_t *bytes, size_t width, uint64_t value) {
    for (size_t byte = 0; byte < width; ++byte) {
        bytes[byte] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t read_word(const uint8_t bytes[4]) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static uint64_t set_word(uint64_t current, unsigned word, uint32_t value) {
    unsigned shift = 32u * word;
    return (current & ~(UINT64_C(0xffffffff) << shift)) | (uint64_t)value << shift;
}

static int device_healthy(const SkrVirtioMmio *device) {
    return !(device->status & (SKR_VIRTIO_MMIO_FAILED | SKR_VIRTIO_MMIO_NEEDS_RESET));
}

static int all_queues_ready(const SkrVirtioMmio *device) {
    for (unsigned index = 0; index < device->endpoint.queue_count; ++index)
        if (!device->queues[index].ready) return 0;
    return 1;
}

static void update_irq(SkrVirtioMmio *device, unsigned previous) {
    unsigned level = device->interrupts != 0;
    if (device->set_irq && level != previous)
        device->set_irq(device->irq_context, level);
}

static int write_status(SkrVirtioMmio *device, uint32_t value) {
    const uint32_t driver_bits = SKR_VIRTIO_MMIO_ACKNOWLEDGE | SKR_VIRTIO_MMIO_DRIVER |
                                 SKR_VIRTIO_MMIO_FEATURES_OK | SKR_VIRTIO_MMIO_DRIVER_OK |
                                 SKR_VIRTIO_MMIO_FAILED;
    if (!value) {
        if (device->endpoint.reset) device->endpoint.reset(device->endpoint.context);
        *device = (SkrVirtioMmio){.machine = device->machine, .block = device->block,
                                 .endpoint = device->endpoint,
                                 .set_irq = device->set_irq, .irq_context = device->irq_context};
        return 1;
    }
    uint32_t previous = device->status & driver_bits;
    uint32_t reset = device->status & SKR_VIRTIO_MMIO_NEEDS_RESET;
    if ((value & ~(driver_bits | reset)) || (value & previous) != previous)
        return 0;
    uint32_t progress_bits = driver_bits ^ SKR_VIRTIO_MMIO_FAILED;
    if (!device_healthy(device) && (value & progress_bits) != (previous & progress_bits))
        return 0;
    if ((value & SKR_VIRTIO_MMIO_DRIVER) && !(value & SKR_VIRTIO_MMIO_ACKNOWLEDGE))
        return 0;
    if (value & SKR_VIRTIO_MMIO_FEATURES_OK) {
        if (!(value & SKR_VIRTIO_MMIO_DRIVER)) return 0;
        uint64_t offered = device_features(device);
        uint64_t required = SKR_VIRTIO_MMIO_F_VERSION_1 | device->endpoint.required_features;
        if ((device->driver_features & ~offered) ||
            (device->driver_features & required) != required)
            value &= ~((uint32_t)SKR_VIRTIO_MMIO_FEATURES_OK);
    }
    if ((value & SKR_VIRTIO_MMIO_DRIVER_OK) && !(previous & SKR_VIRTIO_MMIO_DRIVER_OK) &&
        (!(previous & SKR_VIRTIO_MMIO_FEATURES_OK) || !all_queues_ready(device)))
        return 0;
    device->status = value | reset;
    return 1;
}

static int layout_equal(SkrVirtioSplitLayout first, SkrVirtioSplitLayout second) {
    return first.size == second.size && first.descriptors == second.descriptors &&
           first.available == second.available && first.used == second.used;
}

typedef struct QueueSpan {
    uint64_t address;
    size_t size;
    const uint8_t *bytes;
} QueueSpan;

static int ranges_overlap(uint64_t first, size_t first_size,
                          uint64_t second, size_t second_size) {
    return first < second ? second - first < first_size : first - second < second_size;
}

static int spans_alias(QueueSpan first, QueueSpan second) {
    return ranges_overlap(first.address, first.size, second.address, second.size) ||
           ranges_overlap((uintptr_t)first.bytes, first.size,
                           (uintptr_t)second.bytes, second.size);
}

static int queue_spans(const SkrVirtioMmio *device, SkrVirtioSplitLayout layout,
                       QueueSpan spans[3]) {
    if (!layout.size || layout.size > SKR_VIRTIO_SPLIT_MAX_SIZE) return 0;
    spans[0] = (QueueSpan){layout.descriptors, 16u * layout.size, NULL};
    spans[1] = (QueueSpan){layout.available, 4u + 2u * layout.size, NULL};
    spans[2] = (QueueSpan){layout.used, 4u + 8u * layout.size, NULL};
    uint8_t *used = NULL;
    if (skr_machine_ram_span(device->machine, spans[0].address, spans[0].size,
                              SKR_MACHINE_READ, &spans[0].bytes) != SKR_MACHINE_OK ||
        skr_machine_ram_span(device->machine, spans[1].address, spans[1].size,
                              SKR_MACHINE_READ, &spans[1].bytes) != SKR_MACHINE_OK ||
        skr_machine_ram_write_span(device->machine, spans[2].address, spans[2].size,
                                    &used) != SKR_MACHINE_OK)
        return 0;
    spans[2].bytes = used;
    return 1;
}

static int queue_is_disjoint(const SkrVirtioMmio *device, unsigned index) {
    QueueSpan current[3];
    if (!queue_spans(device, device->queues[index].layout, current)) return 0;
    for (unsigned other = 0; other < device->endpoint.queue_count; ++other) {
        if (other == index || !device->queues[other].ready) continue;
        QueueSpan active[3];
        if (!queue_spans(device, device->queues[other].layout, active)) return 0;
        for (unsigned first = 0; first < 3; ++first)
            for (unsigned second = 0; second < 3; ++second)
                if (spans_alias(current[first], active[second])) return 0;
    }
    return 1;
}

static int write_queue_ready(SkrVirtioMmio *device, uint32_t value) {
    if (device->queue_selector >= device->endpoint.queue_count || value > 1) return 0;
    SkrVirtioMmioQueue *queue = &device->queues[device->queue_selector];
    if (!value) {
        queue->ready = 0;
        return 1;
    }
    if (!device_healthy(device) || !(device->status & SKR_VIRTIO_MMIO_FEATURES_OK))
        return 0;
    if (!queue_is_disjoint(device, device->queue_selector)) return 0;
    if (!queue->ready &&
        (!queue->queue.machine || !layout_equal(queue->queue.layout, queue->layout))) {
        if (skr_virtio_split_init(&queue->queue, device->machine, queue->layout) !=
            SKR_VIRTIO_SPLIT_OK)
            return 0;
    }
    queue->ready = 1;
    return 1;
}

typedef struct QueueRequest {
    SkrVirtioMmio *device;
    unsigned index;
} QueueRequest;

static SkrVirtioSplitDisposition dispatch_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    const QueueRequest *request = context;
    const SkrVirtioMmio *device = request->device;
    /* The split-ring layer protects its own metadata. With multiple queues,
     * payloads must also stay away from every other active ring, including
     * distinct guest mappings that alias the same host backing memory. */
    for (unsigned other = 0; other < device->endpoint.queue_count; ++other) {
        if (other == request->index || !device->queues[other].ready) continue;
        QueueSpan spans[3];
        if (!queue_spans(device, device->queues[other].layout, spans))
            return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        for (size_t index = 0; index < count; ++index) {
            const SkrVirtioSplitSegment *segment = &segments[index];
            const uint8_t *bytes = segment->device_writable
                ? segment->writable : segment->readable;
            if (!segment->length) continue;
            for (unsigned ring = 0; ring < 3; ++ring)
                if (ranges_overlap((uintptr_t)bytes, segment->length,
                                    (uintptr_t)spans[ring].bytes, spans[ring].size))
                    return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        }
    }
    return device->endpoint.request(device->endpoint.context, request->index,
                                     device->driver_features, segments, count, used_length);
}

static int service_queue(SkrVirtioMmio *device, unsigned queue_index) {
    SkrVirtioMmioQueue *queue = &device->queues[queue_index];
    if (!queue->ready || !device_healthy(device) ||
        !(device->status & SKR_VIRTIO_MMIO_DRIVER_OK))
        return 0;

    /* A bounded pass cannot monopolize a CPU/event-loop call. */
    QueueRequest context = {device, queue_index};
    int completed = 0;
    for (unsigned request = 0; request < queue->queue.layout.size; ++request) {
        int interrupt = 0;
        SkrVirtioSplitStatus status = skr_virtio_split_service(
            &queue->queue, dispatch_request, &context, &interrupt);
        if (status == SKR_VIRTIO_SPLIT_EMPTY || status == SKR_VIRTIO_SPLIT_RETRY)
            break;
        if (status != SKR_VIRTIO_SPLIT_OK) {
            /* An earlier request on this notify may already have completed. */
            device->status |= SKR_VIRTIO_MMIO_NEEDS_RESET;
            device->interrupts |= SKR_VIRTIO_MMIO_IRQ_CONFIG;
            break;
        }
        ++completed;
        if (interrupt) device->interrupts |= SKR_VIRTIO_MMIO_IRQ_USED;
    }
    return completed;
}

static int notify_queue(SkrVirtioMmio *device, uint32_t queue_index) {
    if (queue_index >= device->endpoint.queue_count) return 0;
    (void)service_queue(device, queue_index);
    return 1;
}

static int config_access(const SkrVirtioMmio *device, uint64_t offset, size_t width) {
    return (width == 1 || width == 2 || width == 4) && offset % width == 0 &&
           offset >= REG_CONFIG && offset - REG_CONFIG < device->endpoint.config_bytes &&
           width <= device->endpoint.config_bytes - (offset - REG_CONFIG);
}

static int mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    const SkrVirtioMmio *device = context;
    if (offset >= REG_CONFIG) {
        return config_access(device, offset, width) && device->endpoint.read_config &&
            device->endpoint.read_config(device->endpoint.context, offset - REG_CONFIG,
                                          bytes, width);
    }
    if (width != 4 || offset % 4) return 0;
    uint32_t value;
    switch (offset) {
        case REG_MAGIC: value = SKR_VIRTIO_MMIO_MAGIC; break;
        case REG_VERSION: value = 2; break;
        case REG_DEVICE_ID: value = device->endpoint.device_id; break;
        case REG_VENDOR_ID: value = SKR_VIRTIO_MMIO_VENDOR; break;
        case REG_DEVICE_FEATURES:
            value = device->device_feature_selector < 2
                        ? (uint32_t)(device_features(device) >> (32u * device->device_feature_selector))
                        : 0;
            break;
        case REG_QUEUE_NUM_MAX:
            value = device->queue_selector < device->endpoint.queue_count
                        ? SKR_VIRTIO_SPLIT_MAX_SIZE : 0;
            break;
        case REG_QUEUE_READY:
            value = (uint32_t)(device->queue_selector < device->endpoint.queue_count &&
                              device->queues[device->queue_selector].ready);
            break;
        case REG_INTERRUPT_STATUS: value = device->interrupts; break;
        case REG_STATUS: value = device->status; break;
        case REG_SHM_LEN_LOW:
        case REG_SHM_LEN_HIGH: value = UINT32_MAX; break;
        case REG_CONFIG_GENERATION: value = device->config_generation; break;
        default: return 0;
    }
    write_le(bytes, 4, value);
    return 1;
}

static int write_register(SkrVirtioMmio *device, uint64_t offset, const uint8_t *bytes, size_t width) {
    if (offset >= REG_CONFIG) {
        return config_access(device, offset, width) && device->endpoint.write_config &&
            device->endpoint.write_config(device->endpoint.context, offset - REG_CONFIG,
                                           bytes, width);
    }
    if (width != 4 || offset % 4) return 0;
    uint32_t value = read_word(bytes);
    switch (offset) {
        case REG_DEVICE_FEATURES_SEL: device->device_feature_selector = value; return 1;
        case REG_DRIVER_FEATURES:
            if (!device_healthy(device) || !(device->status & SKR_VIRTIO_MMIO_DRIVER) ||
                (device->status & SKR_VIRTIO_MMIO_FEATURES_OK))
                return 0;
            if (device->driver_feature_selector >= 2) return value == 0;
            device->driver_features = set_word(device->driver_features,
                                                device->driver_feature_selector, value);
            return 1;
        case REG_DRIVER_FEATURES_SEL: device->driver_feature_selector = value; return 1;
        case REG_QUEUE_SEL: device->queue_selector = value; return 1;
        case REG_QUEUE_READY: return write_queue_ready(device, value);
        case REG_QUEUE_NOTIFY: return notify_queue(device, value);
        case REG_INTERRUPT_ACK:
            if (value & ~(uint32_t)(SKR_VIRTIO_MMIO_IRQ_USED | SKR_VIRTIO_MMIO_IRQ_CONFIG))
                return 0;
            device->interrupts &= ~value;
            return 1;
        case REG_STATUS: return write_status(device, value);
        case REG_SHM_SEL: return 1; /* No shared memory regions at any ID. */
        default: break;
    }
    if (device->queue_selector >= device->endpoint.queue_count ||
        device->queues[device->queue_selector].ready || !device_healthy(device) ||
        !(device->status & SKR_VIRTIO_MMIO_FEATURES_OK))
        return 0;
    SkrVirtioSplitLayout *layout = &device->queues[device->queue_selector].layout;
    switch (offset) {
        case REG_QUEUE_NUM:
            if (!value || value > SKR_VIRTIO_SPLIT_MAX_SIZE || (value & (value - 1)))
                return 0;
            layout->size = (uint16_t)value;
            return 1;
        case REG_QUEUE_DESC_LOW:
        case REG_QUEUE_DESC_HIGH:
            layout->descriptors = set_word(layout->descriptors,
                                                   offset == REG_QUEUE_DESC_HIGH, value);
            return 1;
        case REG_QUEUE_DRIVER_LOW:
        case REG_QUEUE_DRIVER_HIGH:
            layout->available = set_word(layout->available,
                                                 offset == REG_QUEUE_DRIVER_HIGH, value);
            return 1;
        case REG_QUEUE_DEVICE_LOW:
        case REG_QUEUE_DEVICE_HIGH:
            layout->used = set_word(layout->used,
                                            offset == REG_QUEUE_DEVICE_HIGH, value);
            return 1;
        default: return 0;
    }
}

static int mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t width) {
    SkrVirtioMmio *device = context;
    unsigned previous = device->interrupts != 0;
    if (!write_register(device, offset, bytes, width)) return 0;
    update_irq(device, previous);
    return 1;
}

SkrMachineStatus skr_virtio_mmio_map_device(
    SkrVirtioMmio *device, SkrMachine *machine, uint64_t base,
    SkrVirtioMmioEndpoint endpoint) {
    /* VirtIO 1.3 section 2.2: bits 42..49 are reserved for future extensions. */
    const uint64_t unsupported_transport =
        ((UINT64_C(1) << 50) - (UINT64_C(1) << 24)) & ~SKR_VIRTIO_MMIO_F_VERSION_1;
    if (!device || !machine || device->machine || base % 4 || !endpoint.device_id ||
        !endpoint.queue_count || endpoint.queue_count > SKR_VIRTIO_MMIO_MAX_QUEUES ||
        endpoint.config_bytes > SKR_VIRTIO_MMIO_BYTES - REG_CONFIG ||
        (endpoint.config_bytes && !endpoint.read_config) || !endpoint.request ||
        (endpoint.offered_features & unsupported_transport) ||
        (endpoint.required_features & ~(endpoint.offered_features | SKR_VIRTIO_MMIO_F_VERSION_1)))
        return SKR_MACHINE_INVALID_ARGUMENT;
    SkrMachineStatus status = skr_machine_map_mmio(
        machine, base, SKR_VIRTIO_MMIO_BYTES, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
        device, mmio_read, mmio_write);
    if (status == SKR_MACHINE_OK)
        *device = (SkrVirtioMmio){.machine = machine, .endpoint = endpoint};
    return status;
}

static int block_config(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    write_le(bytes, width, skr_virtio_block_capacity(context) >> (offset * 8u));
    return 1;
}

static SkrVirtioSplitDisposition block_request(
    void *context, unsigned queue, uint64_t features,
    const SkrVirtioSplitSegment *segments, size_t count, uint32_t *used_length) {
    (void)queue;
    SkrVirtioSplitHandler handler = features & SKR_VIRTIO_BLOCK_F_FLUSH
        ? skr_virtio_block_request_writeback : skr_virtio_block_request;
    return handler(context, segments, count, used_length);
}

SkrMachineStatus skr_virtio_mmio_map(SkrVirtioMmio *device, SkrMachine *machine,
                                     uint64_t base, SkrVirtioBlock *block) {
    if (!block || (!block->image && !block->io.read) || !block->size ||
        block->size % SKR_VIRTIO_BLOCK_SECTOR_SIZE)
        return SKR_MACHINE_INVALID_ARGUMENT;
    uint64_t features = skr_virtio_block_features(block);
    SkrVirtioMmioEndpoint endpoint = {
        .context = block, .device_id = 2, .queue_count = 1, .config_bytes = 8,
        .offered_features = features, .required_features = features & ~SKR_VIRTIO_BLOCK_F_FLUSH,
        .read_config = block_config, .request = block_request
    };
    SkrMachineStatus status = skr_virtio_mmio_map_device(device, machine, base, endpoint);
    if (status == SKR_MACHINE_OK) device->block = block;
    return status;
}

void skr_virtio_mmio_connect_irq(SkrVirtioMmio *device,
                                 void (*set_irq)(void *context, unsigned level),
                                 void *context) {
    if (!device || !device->machine) return;
    device->set_irq = set_irq;
    device->irq_context = context;
    if (set_irq) set_irq(context, device->interrupts != 0);
}

int skr_virtio_mmio_irq_pending(const SkrVirtioMmio *device) {
    return device && device->machine && device->interrupts != 0;
}

int skr_virtio_mmio_poll(SkrVirtioMmio *device) {
    if (!device || !device->machine) return -1;
    unsigned previous = device->interrupts != 0;
    int completed = 0;
    for (unsigned index = 0; index < device->endpoint.queue_count; ++index)
        completed += service_queue(device, index);
    update_irq(device, previous);
    return completed;
}

void skr_virtio_mmio_config_changed(SkrVirtioMmio *device) {
    if (!device || !device->machine) return;
    unsigned previous = device->interrupts != 0;
    ++device->config_generation;
    if (device_healthy(device) && (device->status & SKR_VIRTIO_MMIO_DRIVER_OK))
        device->interrupts |= SKR_VIRTIO_MMIO_IRQ_CONFIG;
    update_irq(device, previous);
}
