/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_mmio.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define MMIO UINT64_C(0x10000000)
#define RAM UINT64_C(0x100000000)
#define ALIAS UINT64_C(0x200000000)

typedef struct Endpoint {
    uint32_t events;
    unsigned completed[2], resets;
    int blocked;
    unsigned blocked_queues;
} Endpoint;

typedef struct Fixture {
    SkrMachine machine;
    SkrVirtioMmio transport;
    Endpoint endpoint;
    uint8_t ram[4096];
    unsigned irq[16], irq_count;
} Fixture;

static unsigned desc(unsigned q) { return 0x100 + q * 0x300; }
static unsigned avail(unsigned q) { return 0x200 + q * 0x300; }
static unsigned used(unsigned q) { return 0x240 + q * 0x300; }

static void set_irq(void *context, unsigned level) {
    Fixture *f = context;
    assert(f->irq_count < 16);
    f->irq[f->irq_count++] = level;
}

static int config_read(void *context, uint64_t offset, uint8_t *bytes, size_t width) {
    const Endpoint *e = context;
    uint8_t config[8] = {0};
    for (unsigned index = 0; index < 4; ++index) config[index] = (uint8_t)(e->events >> (8u * index));
    if (offset >= sizeof config || width > sizeof config - offset) return 0;
    memcpy(bytes, config + offset, width);
    return 1;
}

static int config_write(void *context, uint64_t offset, const uint8_t *bytes, size_t width) {
    Endpoint *e = context;
    if (offset != 4 || width != 4) return 0;
    uint32_t value = (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
                     (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
    e->events &= ~value;
    return 1;
}

static SkrVirtioSplitDisposition request(
    void *context, unsigned q, uint64_t features,
    const SkrVirtioSplitSegment *segments, size_t count, uint32_t *used_length) {
    Endpoint *e = context;
    assert(q < 2 && features == SKR_VIRTIO_MMIO_F_VERSION_1);
    assert(count == 1 && segments[0].length == 1 && !segments[0].device_writable);
    if (e->blocked || (e->blocked_queues & (1u << q))) return SKR_VIRTIO_SPLIT_BLOCKED;
    ++e->completed[q]; *used_length = 0;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static void reset(void *context) { ++((Endpoint *)context)->resets; }

static SkrVirtioMmioEndpoint endpoint(Fixture *f) {
    return (SkrVirtioMmioEndpoint){.context = &f->endpoint, .device_id = 16,
        .queue_count = 2, .config_bytes = 8, .read_config = config_read,
        .write_config = config_write, .request = request, .reset = reset};
}

static void prepare(Fixture *f) {
    memset(f, 0, sizeof *f);
    f->endpoint.events = 3;
    assert(skr_machine_map_ram(&f->machine, RAM, f->ram, sizeof f->ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
}

static void init(Fixture *f) {
    prepare(f);
    assert(skr_virtio_mmio_map_device(&f->transport, &f->machine, MMIO, endpoint(f)) == SKR_MACHINE_OK);
    skr_virtio_mmio_connect_irq(&f->transport, set_irq, f);
}

static void write_value(Fixture *f, uint64_t address, unsigned width, uint64_t value) {
    assert(skr_machine_write_le(&f->machine, address, width, value) == SKR_MACHINE_OK);
}

static uint64_t read_value(const Fixture *f, uint64_t address, unsigned width) {
    uint64_t value = UINT64_MAX;
    assert(skr_machine_read_le(&f->machine, address, width, &value) == SKR_MACHINE_OK);
    return value;
}

static void set(Fixture *f, unsigned offset, uint32_t value) { write_value(f, MMIO + offset, 4, value); }
static uint32_t reg(const Fixture *f, unsigned offset) { return (uint32_t)read_value(f, MMIO + offset, 4); }
static void reject(Fixture *f, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&f->machine, MMIO + offset, 4, value) == SKR_MACHINE_DEVICE_FAULT);
}

static void negotiate(Fixture *f) {
    set(f, 0x070, 1); set(f, 0x070, 3);
    set(f, 0x024, 1); set(f, 0x020, 1); set(f, 0x070, 11);
    assert(reg(f, 0x070) == 11);
}

static void layout(Fixture *f, unsigned q, uint64_t used_address) {
    set(f, 0x030, q); set(f, 0x038, 8);
    const unsigned registers[] = {0x080, 0x090, 0x0a0};
    const uint64_t addresses[] = {RAM + desc(q), RAM + avail(q), used_address};
    for (unsigned index = 0; index < 3; ++index) {
        set(f, registers[index], (uint32_t)addresses[index]);
        set(f, registers[index] + 4, (uint32_t)(addresses[index] >> 32));
    }
}

static void ready(Fixture *f, unsigned q) { layout(f, q, RAM + used(q)); set(f, 0x044, 1); }

static void publish(Fixture *f, unsigned q, uint64_t payload) {
    uint64_t base = RAM + desc(q);
    write_value(f, base, 8, payload); write_value(f, base + 8, 4, 1);
    write_value(f, RAM + avail(q) + 2, 2, 1);
}

static void check_endpoint_validation(void) {
    Fixture f; prepare(&f);
    SkrVirtioMmioEndpoint e = endpoint(&f);
    e.offered_features = UINT64_C(1) << 29;
    assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
    e = endpoint(&f); e.offered_features = UINT64_C(1) << 41;
    assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
    /* VirtIO 1.3 section 2.2 reserves every bit 42..49. Refuse before mapping. */
    for (unsigned bit = 42; bit <= 49; ++bit) {
        e = endpoint(&f); e.offered_features = UINT64_C(1) << bit;
        assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
        assert(!f.transport.machine);
        uint64_t value = 0;
        assert(skr_machine_read_le(&f.machine, MMIO, 4, &value) != SKR_MACHINE_OK);
    }
    e = endpoint(&f); e.required_features = 1;
    assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
    e = endpoint(&f); e.queue_count = SKR_VIRTIO_MMIO_MAX_QUEUES + 1;
    assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
    e = endpoint(&f); e.config_bytes = 257;
    assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
    e = endpoint(&f); e.request = NULL;
    assert(skr_virtio_mmio_map_device(&f.transport, &f.machine, MMIO, e) == SKR_MACHINE_INVALID_ARGUMENT);
    assert(!f.transport.machine);
}

static void check_queues_retry_config_irq_reset(void) {
    Fixture f; init(&f);
    assert(reg(&f, 0x008) == 16 && reg(&f, 0x100) == 3);
    set(&f, 0x104, 1); assert(reg(&f, 0x100) == 2);
    reject(&f, 0x100, 1);
    uint64_t unchanged = 0x1234;
    assert(skr_machine_read_le(&f.machine, MMIO + 0x108, 1, &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(unchanged == 0x1234);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x060) == 0);
    negotiate(&f); ready(&f, 0); reject(&f, 0x070, 15); ready(&f, 1); set(&f, 0x070, 15);
    publish(&f, 0, RAM + 0x800); publish(&f, 1, RAM + 0x900);
    f.endpoint.blocked = 1;
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(!memcmp(before, f.ram, sizeof before) && !f.endpoint.completed[0] && !f.endpoint.completed[1]);
    f.endpoint.blocked = 0;
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
    assert(read_value(&f, RAM + used(0) + 2, 2) == 1 && read_value(&f, RAM + used(1) + 2, 2) == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.irq_count == 2 && f.irq[1] == 1);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x060) == 3 && reg(&f, 0x0fc) == 2);
    set(&f, 0x064, 1); assert(reg(&f, 0x060) == 2 && f.irq_count == 2);
    set(&f, 0x070, 0);
    assert(reg(&f, 0x060) == 0 && reg(&f, 0x0fc) == 0 && reg(&f, 0x034) == 256);
    assert(f.irq_count == 3 && f.irq[2] == 0 && f.endpoint.resets == 1);
    assert(reg(&f, 0x008) == 16 && reg(&f, 0x100) == 2);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}

static void check_peer_ring_aliases(void) {
    Fixture f; init(&f); negotiate(&f); ready(&f, 0);
    layout(&f, 1, RAM + desc(0)); reject(&f, 0x044, 1);
    assert(skr_machine_map_ram(&f.machine, ALIAS, f.ram, sizeof f.ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    layout(&f, 1, ALIAS + desc(0)); reject(&f, 0x044, 1);
    ready(&f, 1); set(&f, 0x070, 15);
    publish(&f, 1, ALIAS + desc(0));
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(!memcmp(before, f.ram, sizeof before));
    assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
    assert(!f.endpoint.completed[0] && !f.endpoint.completed[1]);
}

/* A good completion before a malformed head is committed even when the
 * index wraps. A later queue stays untouched until a full device reset. */
static void check_wrapped_completion_then_fault(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        for (unsigned notify = 0; notify < 2; ++notify) {
            Fixture f;
            init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
            publish(&f, 0, RAM + 0x800);
            publish(&f, 1, RAM + 0x900);
            f.transport.queues[0].queue.completed = UINT16_MAX;
            write_value(&f, RAM + used(0) + 2, 2, UINT16_MAX);
            write_value(&f, RAM + avail(0), 2, suppress);
            write_value(&f, RAM + avail(0) + 4 + 7 * 2, 2, 0);
            write_value(&f, RAM + avail(0) + 4, 2, 8);
            uint8_t expected[sizeof f.ram];
            memcpy(expected, f.ram, sizeof expected);
            expected[used(0) + 2] = expected[used(0) + 3] = 0;
            /* The successful used entry has head=0 and length=0. */
            memset(expected + used(0) + 4 + 7 * 8, 0, 8);
            if (notify) set(&f, 0x050, 0);
            else assert(skr_virtio_mmio_poll(&f.transport) == 1);
            assert(!memcmp(expected, f.ram, sizeof expected));
            assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
            assert(f.transport.queues[0].queue.completed == 0);
            assert(f.transport.queues[1].queue.completed == 0);
            assert(reg(&f, 0x070) == (15 | 64));
            assert(reg(&f, 0x060) == (suppress ? 2u : 3u));
            unsigned irq_count = f.irq_count;
            assert(irq_count >= 1 && f.irq[irq_count - 1] == 1);
            set(&f, 0x050, 1);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(!memcmp(expected, f.ram, sizeof expected));
            assert(f.irq_count == irq_count);
            set(&f, 0x064, 3);
            assert(reg(&f, 0x060) == 0 && f.irq[f.irq_count - 1] == 0);
            set(&f, 0x070, 0);
            assert(f.endpoint.resets == 1 && reg(&f, 0x070) == 0);
            assert(!f.transport.queues[0].ready && !f.transport.queues[1].ready);
            negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
            write_value(&f, RAM + avail(0), 2, 0);
            write_value(&f, RAM + avail(0) + 4, 2, 0);
            publish(&f, 0, RAM + 0x800);
            publish(&f, 1, RAM + 0x900);
            assert(skr_virtio_mmio_poll(&f.transport) == 2);
            assert(f.endpoint.completed[0] == 2 && f.endpoint.completed[1] == 1);
            assert(read_value(&f, RAM + used(0) + 2, 2) == 1);
            assert(read_value(&f, RAM + used(1) + 2, 2) == 1);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
        }
    }
}

/* Config IRQ acknowledgement must not lose a pending used-buffer IRQ. */
static void check_irq_ack_order(void) {
    for (unsigned first = 1; first <= 2; ++first) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && reg(&f, 0x0fc) == 1);
        unsigned count = f.irq_count;
        assert(count >= 1 && f.irq[count - 1] == 1);
        set(&f, 0x064, first);
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == count);
        set(&f, 0x064, first); /* repeated acknowledgement is inert */
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == count);
        set(&f, 0x064, 3u ^ first);
        assert(reg(&f, 0x060) == 0 && f.irq_count == count + 1);
        assert(f.irq[count] == 0 && f.endpoint.completed[0] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.irq_count == count + 1);
    }
}

/* Reset with both IRQ sources pending, in either source-arrival order. */
static void check_reset_with_both_irqs(void) {
    for (unsigned config_first = 0; config_first < 2; ++config_first) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        if (config_first) skr_virtio_mmio_config_changed(&f.transport);
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        if (!config_first) skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && reg(&f, 0x0fc) == 1);
        unsigned count = f.irq_count;
        assert(count >= 1 && f.irq[count - 1] == 1);
        set(&f, 0x070, 0);
        assert(reg(&f, 0x060) == 0 && reg(&f, 0x0fc) == 0);
        assert(reg(&f, 0x070) == 0 && f.endpoint.resets == 1);
        assert(f.irq_count == count + 1 && f.irq[count] == 0);
        for (unsigned q = 0; q < 2; ++q) {
            set(&f, 0x030, q);
            assert(reg(&f, 0x044) == 0);
        }
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 1 && f.irq_count == count + 1);
        memset(f.ram, 0, sizeof f.ram); /* driver initializes fresh rings */
        negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        publish(&f, 1, RAM + 0x900);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
        assert(reg(&f, 0x060) == 1 && reg(&f, 0x0fc) == 0);
        assert(f.irq_count == count + 2 && f.irq[count + 1] == 1);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == count + 3);
        assert(f.irq[count + 2] == 0);
    }
}

/* Reserved bits reject the entire acknowledgement, even when
 * combined with valid bits; zero is an inert acknowledgement. */
static void check_reserved_irq_ack(void) {
    Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
    set(&f, 0x070, 15);
    publish(&f, 0, RAM + 0x800);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x060) == 3);
    unsigned count = f.irq_count;
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    set(&f, 0x064, 0);
    for (unsigned bit = 2; bit < 32; ++bit) {
        for (uint32_t valid = 0; valid < 4; ++valid) {
            reject(&f, 0x064, (UINT32_C(1) << bit) | valid);
            assert(reg(&f, 0x060) == 3 && f.irq_count == count);
            assert(reg(&f, 0x070) == 15 && reg(&f, 0x0fc) == 1);
            assert(!memcmp(before, f.ram, sizeof before));
        }
    }
    set(&f, 0x064, 3);
    assert(reg(&f, 0x060) == 0 && f.irq_count == count + 1);
    assert(f.irq[count] == 0 && f.endpoint.completed[0] == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}

/* An invalid notification must not service either pending queue.
 * A valid notification services only the selected queue. */
static void check_notify_isolation(void) {
    for (unsigned selected = 0; selected < 2; ++selected) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        publish(&f, 1, RAM + 0x900);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        unsigned count = f.irq_count;
        reject(&f, 0x050, 2);
        reject(&f, 0x050, UINT32_MAX);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == 0);
        assert(f.irq_count == count && !f.endpoint.completed[0] && !f.endpoint.completed[1]);
        set(&f, 0x050, selected);
        assert(f.endpoint.completed[selected] == 1 && f.endpoint.completed[1-selected] == 0);
        assert(read_value(&f, RAM + used(selected) + 2, 2) == 1);
        assert(read_value(&f, RAM + used(1-selected) + 2, 2) == 0);
        assert(reg(&f, 0x060) == 1 && f.irq_count == count + 1);
        set(&f, 0x064, 1);
        set(&f, 0x050, 1-selected);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
        assert(read_value(&f, RAM + used(1-selected) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == count + 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* A retry in one queue must not block a ready peer or replay its work. */
static void check_queue_retry_isolation(void) {
    for (unsigned blocked = 0; blocked < 2; ++blocked) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        publish(&f, 1, RAM + 0x900);
        unsigned peer = 1 - blocked;
        f.endpoint.blocked_queues = 1u << blocked;
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        unsigned count = f.irq_count;
        set(&f, 0x050, blocked);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.irq_count == count && reg(&f, 0x060) == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[blocked] == 0 && f.endpoint.completed[peer] == 1);
        assert(!memcmp(before + used(blocked), f.ram + used(blocked), 4 + 8 * 8));
        assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
        assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.irq_count == count + 1);
        set(&f, 0x064, 1);
        f.endpoint.blocked_queues = 0;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
        assert(read_value(&f, RAM + used(blocked) + 2, 2) == 1);
        assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == count + 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Config generation rollover must not lose a coalesced used-buffer IRQ. */
static void check_config_generation_wrap(void) {
    for (unsigned first = 1; first <= 2; ++first) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        f.transport.config_generation = UINT32_MAX - 1;
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        unsigned count = f.irq_count;
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == UINT32_MAX && reg(&f, 0x060) == 3);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x060) == 3);
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        set(&f, 0x064, first);
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == count);
        set(&f, 0x064, 3u ^ first);
        assert(reg(&f, 0x060) == 0 && f.irq_count == count + 1);
        assert(f.irq[count] == 0 && f.endpoint.completed[0] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x060) == 2);
        assert(f.irq_count == count + 2 && f.irq[count + 1] == 1);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* Reattaching a sink must report the current combined IRQ level, without
 * replaying completed work or dropping either pending interrupt source. */
static void check_irq_late_attach(void) {
    for (unsigned first = 1; first <= 2; ++first) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        skr_virtio_mmio_connect_irq(&f.transport, NULL, NULL);
        unsigned count = f.irq_count;
        publish(&f, 0, RAM + 0x800);
        publish(&f, 1, RAM + 0x900);
        assert(skr_virtio_mmio_poll(&f.transport) == 2);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && f.irq_count == count);
        assert(skr_virtio_mmio_irq_pending(&f.transport));
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_connect_irq(&f.transport, set_irq, &f);
        assert(f.irq_count == count + 1 && f.irq[count] == 1);
        set(&f, 0x064, first);
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == count + 1);
        set(&f, 0x064, 3u ^ first);
        assert(!skr_virtio_mmio_irq_pending(&f.transport));
        assert(f.irq_count == count + 2 && f.irq[count + 1] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* A later connection must observe the current low level, not a stale edge. */
static void check_irq_attach_after_detached_clear(void) {
    for (unsigned reset = 0; reset <= 1; ++reset) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && skr_virtio_mmio_irq_pending(&f.transport));
        unsigned count = f.irq_count;
        skr_virtio_mmio_connect_irq(&f.transport, NULL, NULL);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        if (reset) set(&f, 0x070, 0);
        else set(&f, 0x064, 3);
        assert(reg(&f, 0x060) == 0 && !skr_virtio_mmio_irq_pending(&f.transport));
        assert(f.irq_count == count);
        skr_virtio_mmio_connect_irq(&f.transport, set_irq, &f);
        assert(f.irq_count == count + 1 && f.irq[count] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.irq_count == count + 1);
        assert(!memcmp(before, f.ram, sizeof before));
        if (reset) {
            /* A reset device must not assert config IRQ until DRIVER_OK. */
            skr_virtio_mmio_config_changed(&f.transport);
            assert(f.irq_count == count + 1);
            assert(!skr_virtio_mmio_irq_pending(&f.transport));
            negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        }
        skr_virtio_mmio_config_changed(&f.transport);
        assert(f.irq_count == count + 2 && f.irq[count + 1] == 1);
        set(&f, 0x064, 2);
        assert(f.irq_count == count + 3 && f.irq[count + 2] == 0);
    }
}

/* Configuration changes are tracked in an unhealthy device, but must not
 * raise a new IRQ or service pending queues until the driver resets it. */
static void check_failed_device_config_irq(void) {
    for (unsigned pending = 0; pending <= 1; ++pending) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        if (pending) skr_virtio_mmio_config_changed(&f.transport);
        set(&f, 0x070, 15 | SKR_VIRTIO_MMIO_FAILED);
        assert(reg(&f, 0x070) & SKR_VIRTIO_MMIO_FAILED);
        publish(&f, 0, RAM + 0x800);
        publish(&f, 1, RAM + 0x900);
        unsigned count = f.irq_count;
        uint32_t generation = reg(&f, 0x0fc);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == generation + 1);
        assert(reg(&f, 0x060) == (pending ? 2u : 0u));
        assert(f.irq_count == count);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 0 && f.endpoint.completed[1] == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        set(&f, 0x064, 2);
        assert(!skr_virtio_mmio_irq_pending(&f.transport));
        assert(f.irq_count == count + pending);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == generation + 2 && reg(&f, 0x060) == 0);
        assert(f.irq_count == count + pending);
        set(&f, 0x070, 0);
        assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x070) == 0);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* A fatal queue error must fence subsequent configuration notifications until
 * reset, even if the driver has already acknowledged the fault interrupt. */
static void check_needs_reset_config_irq(void) {
    for (unsigned ack_first = 0; ack_first < 2; ++ack_first) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        publish(&f, 1, RAM + 0x900);
        write_value(&f, RAM + avail(0) + 4, 2, 8); /* invalid head */
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x060) == 2 && f.endpoint.completed[1] == 0);
        if (ack_first) set(&f, 0x064, 2);
        unsigned count = f.irq_count;
        uint32_t generation = reg(&f, 0x0fc);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == generation + 1);
        assert(reg(&f, 0x060) == (ack_first ? 0u : 2u));
        set(&f, 0x050, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 0 && f.endpoint.completed[1] == 0);
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        set(&f, 0x070, 0);
        assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x060) == 0);
        assert(f.irq_count == count + (ack_first ? 0u : 1u));
        assert(!memcmp(before, f.ram, sizeof before));
        memset(f.ram, 0, sizeof f.ram);
        negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        publish(&f, 1, RAM + 0x900);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[1] == 1 && reg(&f, 0x060) == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Reconnecting an IRQ sink during a fatal queue fault reports the current
 * level, without touching guest memory or servicing the healthy peer. */
static void check_fault_irq_late_attach(void) {
    for (unsigned ack = 0; ack < 2; ++ack) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        skr_virtio_mmio_connect_irq(&f.transport, NULL, NULL);
        unsigned count = f.irq_count;
        publish(&f, 0, RAM + 0x800);
        publish(&f, 1, RAM + 0x900);
        write_value(&f, RAM + avail(0) + 4, 2, 8);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x060) == 2);
        if (ack) set(&f, 0x064, 2);
        assert(f.irq_count == count);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_connect_irq(&f.transport, set_irq, &f);
        assert(f.irq_count == count + 1 && f.irq[count] == (ack ? 0 : 1));
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == (ack ? 0u : 2u));
        assert(f.irq_count == count + 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 0 && f.endpoint.completed[1] == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        set(&f, 0x070, 0);
        assert(reg(&f, 0x060) == 0 && !skr_virtio_mmio_irq_pending(&f.transport));
        assert(f.irq_count == count + 1 + (ack ? 0u : 1u));
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* A queue completion already signalled before a peer fault must remain
 * independently acknowledgeable, even when the IRQ sink is detached. */
static void check_completion_then_fault_detached(void) {
    for (unsigned first = 1; first <= 2; ++first) {
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(reg(&f, 0x060) == 1);
        skr_virtio_mmio_connect_irq(&f.transport, NULL, NULL);
        unsigned count = f.irq_count;
        publish(&f, 1, RAM + 0x900);
        write_value(&f, RAM + avail(1) + 4, 2, 8);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x060) == 3);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        set(&f, 0x064, first);
        assert(reg(&f, 0x060) == (3u ^ first));
        assert(f.irq_count == count);
        skr_virtio_mmio_connect_irq(&f.transport, set_irq, &f);
        assert(f.irq_count == count + 1 && f.irq[count] == 1);
        set(&f, 0x064, 3u ^ first);
        assert(reg(&f, 0x060) == 0 && f.irq_count == count + 2);
        assert(f.irq[count + 1] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* Reset during detached completion+fatal IRQ must clear both causes and
 * queue state irrespective of the driver's preceding partial ACK. */
static void check_detached_fault_reset(void) {
    for (unsigned scenario = 0; scenario < 8; ++scenario) {
        unsigned ack = scenario & 3u;
        uint32_t initial_generation = scenario & 4u ? UINT32_MAX - 1u : 0u;
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        skr_virtio_mmio_connect_irq(&f.transport, NULL, NULL);
        unsigned count = f.irq_count;
        publish(&f, 1, RAM + 0x900);
        write_value(&f, RAM + avail(1) + 4, 2, 8);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(reg(&f, 0x060) == 3);
        set(&f, 0x064, ack);
        assert(reg(&f, 0x060) == (3u & ~ack));
        f.transport.config_generation = initial_generation;
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        /* Invalid ACKs must be atomic even while the IRQ sink is detached
         * and the device is in NEEDS_RESET, with zero or more pending causes. */
        for (unsigned bit = 2; bit < 32; ++bit) {
            for (uint32_t valid = 0; valid < 4; ++valid) {
                reject(&f, 0x064, (UINT32_C(1) << bit) | valid);
                assert(reg(&f, 0x060) == (3u & ~ack));
                assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
                assert(f.irq_count == count && reg(&f, 0x0fc) == initial_generation);
                assert(!memcmp(before, f.ram, sizeof before));
                assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
            }
        }
        /* Valid notifications must not execute either queue after a fatal
         * error. Invalid queue indices must not alter the pending causes. */
        for (unsigned q = 0; q < 2; ++q) {
            set(&f, 0x050, q);
            assert(reg(&f, 0x060) == (3u & ~ack));
            assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
            assert(reg(&f, 0x0fc) == initial_generation);
            assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
            assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        }
        reject(&f, 0x050, 2);
        reject(&f, 0x050, UINT32_MAX);
        assert(reg(&f, 0x060) == (3u & ~ack));
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x0fc) == initial_generation);
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        /* Queue layout and feature writes cannot change a faulted device,
         * including when the driver changes the queue selector. */
        unsigned char queues_before[sizeof f.transport.queues];
        memcpy(queues_before, f.transport.queues, sizeof queues_before);
        uint64_t features_before = f.transport.driver_features;
        for (unsigned q = 0; q < 3; ++q) {
            set(&f, 0x030, q);
            reject(&f, 0x038, 4);
            reject(&f, 0x080, 0x1234);
            reject(&f, 0x084, 0x5678);
            reject(&f, 0x090, 0x1234);
            reject(&f, 0x094, 0x5678);
            reject(&f, 0x0a0, 0x1234);
            reject(&f, 0x0a4, 0x5678);
            assert(!memcmp(queues_before, f.transport.queues, sizeof queues_before));
        }
        for (unsigned word = 0; word < 3; ++word) {
            set(&f, 0x024, word);
            reject(&f, 0x020, 0);
            assert(f.transport.driver_features == features_before);
        }
        assert(reg(&f, 0x060) == (3u & ~ack));
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x0fc) == initial_generation);
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        /* Driver status writes cannot clear established progress or forge
         * reserved bits, and omitting NEEDS_RESET must not clear the fault. */
        for (unsigned bit = 0; bit < 32; ++bit) {
            uint32_t mask = UINT32_C(1) << bit;
            if (mask & (15u | SKR_VIRTIO_MMIO_NEEDS_RESET | SKR_VIRTIO_MMIO_FAILED))
                continue;
            reject(&f, 0x070, 15u | mask);
            assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
            assert(reg(&f, 0x060) == (3u & ~ack));
        }
        for (unsigned bit = 0; bit < 4; ++bit) {
            reject(&f, 0x070, 15u & ~(UINT32_C(1) << bit));
            assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
            assert(reg(&f, 0x060) == (3u & ~ack));
        }
        set(&f, 0x070, 15);
        set(&f, 0x070, 15 | SKR_VIRTIO_MMIO_NEEDS_RESET);
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x060) == (3u & ~ack));
        assert(reg(&f, 0x0fc) == initial_generation);
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        assert(!memcmp(queues_before, f.transport.queues, sizeof queues_before));
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        /* Configuration changes during a detached fatal IRQ still advance
         * generation, but must neither reassert cleared causes nor survive reset. */
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == initial_generation + UINT32_C(1));
        assert(reg(&f, 0x060) == (3u & ~ack));
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == initial_generation + UINT32_C(2));
        assert(reg(&f, 0x060) == (3u & ~ack));
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        /* Escalating a device-reported fatal error to driver FAILED must
         * preserve the pending interrupt causes until ACK or reset. Neither
         * failure bit may be cleared by a nonzero driver status write. */
        set(&f, 0x070, 15 | SKR_VIRTIO_MMIO_FAILED);
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_FAILED | SKR_VIRTIO_MMIO_NEEDS_RESET));
        reject(&f, 0x070, 15);
        reject(&f, 0x070, 15 | SKR_VIRTIO_MMIO_NEEDS_RESET);
        set(&f, 0x070, 15 | SKR_VIRTIO_MMIO_FAILED);
        assert(reg(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_FAILED | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(reg(&f, 0x060) == (3u & ~ack));
        assert(reg(&f, 0x0fc) == initial_generation + UINT32_C(2));
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.irq_count == count && !memcmp(before, f.ram, sizeof before));
        assert(!memcmp(queues_before, f.transport.queues, sizeof queues_before));
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        set(&f, 0x070, 0);
        assert(reg(&f, 0x070) == 0 && reg(&f, 0x060) == 0);
        assert(reg(&f, 0x0fc) == 0 && f.endpoint.resets == 1);
        assert(f.irq_count == count && !skr_virtio_mmio_irq_pending(&f.transport));
        for (unsigned q = 0; q < 2; ++q) {
            set(&f, 0x030, q);
            assert(reg(&f, 0x044) == 0);
        }
        skr_virtio_mmio_connect_irq(&f.transport, set_irq, &f);
        assert(f.irq_count == count + 1 && f.irq[count] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        memset(f.ram, 0, sizeof f.ram);
        negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        publish(&f, 1, RAM + 0x900);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == count + 2);
        assert(f.irq[count + 1] == 1);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == count + 3);
        assert(f.irq[count + 2] == 0);
        /* First config notification in the new generation is independent
         * of the old fault and of the recovered used-buffer completion. */
        memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x060) == 2);
        assert(f.irq_count == count + 4 && f.irq[count + 3] == 1);
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == 0 && f.irq_count == count + 5);
        assert(f.irq[count + 4] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

int main(void) {
    check_endpoint_validation();
    check_queues_retry_config_irq_reset();
    check_peer_ring_aliases();
    check_wrapped_completion_then_fault();
    check_irq_ack_order();
    check_reset_with_both_irqs();
    check_reserved_irq_ack();
    check_notify_isolation();
    check_queue_retry_isolation();
    check_config_generation_wrap();
    check_irq_late_attach();
    check_irq_attach_after_detached_clear();
    check_failed_device_config_irq();
    check_needs_reset_config_irq();
    check_fault_irq_late_attach();
    check_completion_then_fault_detached();
    check_detached_fault_reset();
    puts("Generic VirtIO-MMIO endpoint queues, config generation, IRQ/reset, retry and peer aliases: PASS");
    return 0;
}
