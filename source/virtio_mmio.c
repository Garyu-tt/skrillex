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
    REG_CAPACITY = 0x100,
    CAPACITY_BYTES = 8
};

static uint64_t device_features(const SkrVirtioMmio *device) {
    return SKR_VIRTIO_MMIO_F_VERSION_1 | skr_virtio_block_features(device->block);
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

static int write_status(SkrVirtioMmio *device, uint32_t value) {
    const uint32_t driver_bits = SKR_VIRTIO_MMIO_ACKNOWLEDGE | SKR_VIRTIO_MMIO_DRIVER |
                                 SKR_VIRTIO_MMIO_FEATURES_OK | SKR_VIRTIO_MMIO_DRIVER_OK |
                                 SKR_VIRTIO_MMIO_FAILED;
    if (!value) {
        *device = (SkrVirtioMmio){.machine = device->machine, .block = device->block,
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
        uint64_t required = offered & ~SKR_VIRTIO_BLOCK_F_FLUSH;
        if ((device->driver_features & ~offered) ||
            (device->driver_features & required) != required)
            value &= ~((uint32_t)SKR_VIRTIO_MMIO_FEATURES_OK);
    }
    if ((value & SKR_VIRTIO_MMIO_DRIVER_OK) && !(previous & SKR_VIRTIO_MMIO_DRIVER_OK) &&
        (!(previous & SKR_VIRTIO_MMIO_FEATURES_OK) || !device->ready))
        return 0;
    device->status = value | reset;
    return 1;
}

static int layout_equal(SkrVirtioSplitLayout first, SkrVirtioSplitLayout second) {
    return first.size == second.size && first.descriptors == second.descriptors &&
           first.available == second.available && first.used == second.used;
}

static int write_queue_ready(SkrVirtioMmio *device, uint32_t value) {
    if (device->queue_selector != 0 || value > 1) return 0;
    if (!value) {
        device->ready = 0;
        return 1;
    }
    if (!device_healthy(device) || !(device->status & SKR_VIRTIO_MMIO_FEATURES_OK))
        return 0;
    if (!device->ready &&
        (!device->queue.machine || !layout_equal(device->queue.layout, device->layout))) {
        if (skr_virtio_split_init(&device->queue, device->machine, device->layout) !=
            SKR_VIRTIO_SPLIT_OK)
            return 0;
    }
    device->ready = 1;
    return 1;
}

static int notify_queue(SkrVirtioMmio *device, uint32_t queue_index) {
    if (queue_index != 0) return 0;
    if (!device->ready || !device_healthy(device) ||
        !(device->status & SKR_VIRTIO_MMIO_DRIVER_OK))
        return 1;

    /* With serialized callers, no more than one queue of requests is pending. */
    SkrVirtioSplitHandler handler = device->driver_features & SKR_VIRTIO_BLOCK_F_FLUSH
        ? skr_virtio_block_request_writeback : skr_virtio_block_request;
    for (unsigned request = 0; request < device->queue.layout.size; ++request) {
        int interrupt = 0;
        SkrVirtioSplitStatus status = skr_virtio_split_service(
            &device->queue, handler, device->block, &interrupt);
        if (status == SKR_VIRTIO_SPLIT_EMPTY || status == SKR_VIRTIO_SPLIT_RETRY)
            break;
        if (status != SKR_VIRTIO_SPLIT_OK) {
            /* An earlier request on this notify may already have completed. */
            device->status |= SKR_VIRTIO_MMIO_NEEDS_RESET;
            device->interrupts |= SKR_VIRTIO_MMIO_IRQ_CONFIG;
            break;
        }
        if (interrupt) device->interrupts |= SKR_VIRTIO_MMIO_IRQ_USED;
    }
    return 1;
}

static int mmio_read(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    const SkrVirtioMmio *device = context;
    if (offset >= REG_CAPACITY) {
        if ((width != 1 && width != 2 && width != 4) || offset % width ||
            offset - REG_CAPACITY >= CAPACITY_BYTES ||
            width > CAPACITY_BYTES - (offset - REG_CAPACITY))
            return 0;
        unsigned shift = (unsigned)(offset - REG_CAPACITY) * 8u;
        write_le(bytes, width, skr_virtio_block_capacity(device->block) >> shift);
        return 1;
    }
    if (width != 4 || offset % 4) return 0;
    uint32_t value;
    switch (offset) {
        case REG_MAGIC: value = SKR_VIRTIO_MMIO_MAGIC; break;
        case REG_VERSION: value = 2; break;
        case REG_DEVICE_ID: value = 2; break;
        case REG_VENDOR_ID: value = SKR_VIRTIO_MMIO_VENDOR; break;
        case REG_DEVICE_FEATURES:
            value = device->device_feature_selector < 2
                        ? (uint32_t)(device_features(device) >> (32u * device->device_feature_selector))
                        : 0;
            break;
        case REG_QUEUE_NUM_MAX:
            value = device->queue_selector == 0 ? SKR_VIRTIO_SPLIT_MAX_SIZE : 0;
            break;
        case REG_QUEUE_READY:
            value = (uint32_t)(device->queue_selector == 0 && device->ready);
            break;
        case REG_INTERRUPT_STATUS: value = device->interrupts; break;
        case REG_STATUS: value = device->status; break;
        case REG_SHM_LEN_LOW:
        case REG_SHM_LEN_HIGH: value = UINT32_MAX; break;
        case REG_CONFIG_GENERATION: value = 0; break; /* Immutable capacity. */
        default: return 0;
    }
    write_le(bytes, 4, value);
    return 1;
}

static int write_register(SkrVirtioMmio *device, uint64_t offset, const uint8_t *bytes, size_t width) {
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
    if (device->queue_selector != 0 || device->ready || !device_healthy(device) ||
        !(device->status & SKR_VIRTIO_MMIO_FEATURES_OK))
        return 0;
    switch (offset) {
        case REG_QUEUE_NUM:
            if (!value || value > SKR_VIRTIO_SPLIT_MAX_SIZE || (value & (value - 1)))
                return 0;
            device->layout.size = (uint16_t)value;
            return 1;
        case REG_QUEUE_DESC_LOW:
        case REG_QUEUE_DESC_HIGH:
            device->layout.descriptors = set_word(device->layout.descriptors,
                                                   offset == REG_QUEUE_DESC_HIGH, value);
            return 1;
        case REG_QUEUE_DRIVER_LOW:
        case REG_QUEUE_DRIVER_HIGH:
            device->layout.available = set_word(device->layout.available,
                                                 offset == REG_QUEUE_DRIVER_HIGH, value);
            return 1;
        case REG_QUEUE_DEVICE_LOW:
        case REG_QUEUE_DEVICE_HIGH:
            device->layout.used = set_word(device->layout.used,
                                            offset == REG_QUEUE_DEVICE_HIGH, value);
            return 1;
        default: return 0;
    }
}

static int mmio_write(void *context, uint64_t offset, const uint8_t *bytes, size_t width) {
    SkrVirtioMmio *device = context;
    unsigned previous = device->interrupts != 0;
    if (!write_register(device, offset, bytes, width)) return 0;
    unsigned level = device->interrupts != 0;
    if (device->set_irq && level != previous)
        device->set_irq(device->irq_context, level);
    return 1;
}

SkrMachineStatus skr_virtio_mmio_map(SkrVirtioMmio *device, SkrMachine *machine,
                                     uint64_t base, SkrVirtioBlock *block) {
    if (!device || !machine || device->machine || !block || (!block->image && !block->io.read) ||
        !block->size || block->size % SKR_VIRTIO_BLOCK_SECTOR_SIZE || base % 4)
        return SKR_MACHINE_INVALID_ARGUMENT;
    SkrMachineStatus status = skr_machine_map_mmio(
        machine, base, SKR_VIRTIO_MMIO_BYTES, SKR_MACHINE_READ | SKR_MACHINE_WRITE,
        device, mmio_read, mmio_write);
    if (status == SKR_MACHINE_OK)
        *device = (SkrVirtioMmio){.machine = machine, .block = block};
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
