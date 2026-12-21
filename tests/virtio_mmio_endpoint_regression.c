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
    if (e->blocked) return SKR_VIRTIO_SPLIT_BLOCKED;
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

/* A malformed ACK must not clear even its valid bits or toggle the IRQ. */
static void check_irq_ack_atomicity(void) {
    for (unsigned first = 1; first <= 2; ++first) {
        Fixture f; init(&f); negotiate(&f);
        ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        publish(&f, 0, RAM + 0x800);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && f.irq_count == 2 && f.irq[1] == 1);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        const uint32_t invalid[] = {4, 5, 6, 7, UINT32_C(0x80000003)};
        for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
            reject(&f, 0x064, invalid[i]);
            assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
            assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x070) == 15);
            assert(!memcmp(before, f.ram, sizeof before));
        }
        set(&f, 0x064, 0);
        assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
        set(&f, 0x064, first);
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == 2);
        set(&f, 0x064, first); /* Already acknowledged: must be idempotent. */
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == 2);
        set(&f, 0x064, 3u ^ first);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 2 && reg(&f, 0x0fc) == 2);
        assert(f.irq_count == 4 && f.irq[3] == 1);
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 5 && f.irq[4] == 0);
    }
}

/* Seed the generation counter to exercise 32-bit rollover without 2^32 calls. */
static void check_config_generation_rollover(void) {
    Fixture f; init(&f); negotiate(&f);
    ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
    f.transport.config_generation = UINT32_MAX - 1;
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == UINT32_MAX && reg(&f, 0x060) == 2);
    assert(f.irq_count == 2 && f.irq[1] == 1);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x060) == 2);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x060) == 2);
    assert(f.irq_count == 2 && skr_virtio_mmio_irq_pending(&f.transport));
    assert(!memcmp(before, f.ram, sizeof before));
    assert(!f.endpoint.completed[0] && !f.endpoint.completed[1]);
    set(&f, 0x064, 2);
    assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x060) == 0);
    assert(f.irq_count == 3 && f.irq[2] == 0);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 2 && reg(&f, 0x060) == 2);
    assert(f.irq_count == 4 && f.irq[3] == 1);
    set(&f, 0x064, 2);
    assert(f.irq_count == 5 && f.irq[4] == 0);
    assert(!memcmp(before, f.ram, sizeof before));
}

/* Queue and config interrupt causes must remain independent across wrap. */
static void check_config_rollover_with_queue_irq(void) {
    for (unsigned first = 1; first <= 2; ++first) {
        Fixture f; init(&f); negotiate(&f);
        ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        f.transport.config_generation = UINT32_MAX;
        publish(&f, 1, RAM + 0x900);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 2 && f.irq[1] == 1);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x060) == 3 && f.irq_count == 2);
        set(&f, 0x064, first);
        assert(reg(&f, 0x060) == (3u ^ first) && f.irq_count == 2);
        set(&f, 0x064, 3u ^ first);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(!skr_virtio_mmio_irq_pending(&f.transport));
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[0] == 0 && f.endpoint.completed[1] == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        set(&f, 0x070, 0);
        assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x060) == 0);
        assert(f.irq_count == 3 && f.endpoint.resets == 1);
    }
}

/* A config IRQ may already be pending when a blocked queue becomes ready.
 * Reset must clear both causes without consuming another descriptor. */
static void check_rollover_config_first_blocked_reset(void) {
    Fixture f; init(&f); negotiate(&f);
    ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
    f.transport.config_generation = UINT32_MAX;
    publish(&f, 0, RAM + 0x800);
    f.endpoint.blocked = 1;
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 0 && reg(&f, 0x060) == 2);
    assert(f.irq_count == 2 && f.irq[1] == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(!memcmp(before, f.ram, sizeof before));
    assert(!f.endpoint.completed[0] && !f.endpoint.completed[1]);
    assert(reg(&f, 0x060) == 2 && f.irq_count == 2);
    f.endpoint.blocked = 0;
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
    assert(read_value(&f, RAM + used(0) + 2, 2) == 1);
    assert(f.endpoint.completed[0] == 1 && !f.endpoint.completed[1]);
    publish(&f, 1, RAM + 0x900);
    memcpy(before, f.ram, sizeof before);
    set(&f, 0x070, 0);
    assert(reg(&f, 0x070) == 0 && reg(&f, 0x060) == 0 && reg(&f, 0x0fc) == 0);
    assert(f.irq_count == 3 && f.irq[2] == 0 && f.endpoint.resets == 1);
    assert(!skr_virtio_mmio_irq_pending(&f.transport));
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(f.endpoint.completed[0] == 1 && !f.endpoint.completed[1]);
    assert(!memcmp(before, f.ram, sizeof before));
}

/* A second negotiation must not reuse either old ring or an old IRQ cause. */
static void check_relocated_queues_after_reset(void) {
    Fixture f; init(&f); negotiate(&f);
    ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
    publish(&f, 0, RAM + 0x800);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    publish(&f, 1, RAM + 0x900);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
    uint8_t old[0xa00]; memcpy(old, f.ram, sizeof old);
    set(&f, 0x070, 0);
    assert(reg(&f, 0x060) == 0 && reg(&f, 0x0fc) == 0);
    assert(f.irq_count == 3 && f.irq[2] == 0 && f.endpoint.resets == 1);
    negotiate(&f);
    for (unsigned q = 0; q < 2; ++q) {
        const uint64_t base = RAM + 0xa00 + 0x300 * q;
        const unsigned registers[] = {0x080, 0x090, 0x0a0};
        const uint64_t addresses[] = {base, base + 0x100, base + 0x140};
        set(&f, 0x030, q); set(&f, 0x038, 8);
        for (unsigned i = 0; i < 3; ++i) {
            set(&f, registers[i], (uint32_t)addresses[i]);
            set(&f, registers[i] + 4, (uint32_t)(addresses[i] >> 32));
        }
        set(&f, 0x044, 1);
    }
    set(&f, 0x070, 15);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.irq_count == 3);
    const uint64_t base = RAM + 0xd00;
    write_value(&f, base + 3 * 16, 8, RAM + 0x900);
    write_value(&f, base + 3 * 16 + 8, 4, 1);
    write_value(&f, base + 0x104, 2, 3);
    write_value(&f, base + 0x144, 4, UINT32_MAX);
    write_value(&f, base + 0x148, 4, UINT32_MAX);
    write_value(&f, base + 0x102, 2, 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
    assert(read_value(&f, base + 0x142, 2) == 1);
    assert(read_value(&f, base + 0x144, 4) == 3);
    assert(read_value(&f, base + 0x148, 4) == 0);
    assert(reg(&f, 0x060) == 1 && reg(&f, 0x0fc) == 0);
    assert(f.irq_count == 4 && f.irq[3] == 1);
    set(&f, 0x064, 1);
    assert(reg(&f, 0x060) == 0 && f.irq_count == 5 && f.irq[4] == 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(!memcmp(old, f.ram, sizeof old));
}

/* A valid completion before a peer-alias fault must remain committed.
 * Neither the offending descriptor nor the pending peer may be consumed. */
static void check_partial_completion_then_peer_fault(void) {
    for (unsigned suppressed = 0; suppressed < 2; ++suppressed) {
        Fixture f; init(&f); negotiate(&f);
        ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        publish(&f, 1, RAM + 0x900);
        publish(&f, 0, RAM + 0x800);
        write_value(&f, RAM + desc(0) + 16, 8, RAM + desc(1));
        write_value(&f, RAM + desc(0) + 24, 4, 1);
        write_value(&f, RAM + avail(0), 2, suppressed);
        write_value(&f, RAM + avail(0) + 6, 2, 1);
        write_value(&f, RAM + avail(0) + 2, 2, 2);
        write_value(&f, RAM + used(0) + 4, 4, UINT32_MAX);
        write_value(&f, RAM + used(0) + 8, 4, UINT32_MAX);
        uint8_t expected[sizeof f.ram]; memcpy(expected, f.ram, sizeof expected);
        expected[used(0) + 2] = 1;
        memset(expected + used(0) + 4, 0, 8);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        assert(reg(&f, 0x070) == (15 | 64));
        assert(reg(&f, 0x060) == (suppressed ? 2u : 3u));
        assert(f.irq_count == 2 && f.irq[1] == 1);
        assert(!memcmp(expected, f.ram, sizeof expected));
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        set(&f, 0x050, 1);
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        assert(!memcmp(expected, f.ram, sizeof expected));
        set(&f, 0x070, 0);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(f.endpoint.resets == 1 && !memcmp(expected, f.ram, sizeof expected));
    }
}

/* The guest notify path must retain the first completion even if the
 * second request aliases a peer ring, regardless of selected queue. */
static void check_notify_partial_peer_fault(void) {
    for (unsigned q = 0; q < 2; ++q) {
        for (unsigned suppressed = 0; suppressed < 2; ++suppressed) {
            Fixture f; init(&f); negotiate(&f);
            ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
            unsigned peer = 1 - q;
            assert(skr_machine_map_ram(&f.machine, ALIAS, f.ram, sizeof f.ram,
                                       SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            publish(&f, peer, RAM + 0x900);
            publish(&f, q, RAM + 0x800);
            write_value(&f, RAM + desc(q) + 16, 8, ALIAS + desc(peer));
            write_value(&f, RAM + desc(q) + 24, 4, 1);
            write_value(&f, RAM + avail(q), 2, suppressed);
            write_value(&f, RAM + avail(q) + 6, 2, 1);
            write_value(&f, RAM + avail(q) + 2, 2, 2);
            write_value(&f, RAM + used(q) + 4, 4, UINT32_MAX);
            write_value(&f, RAM + used(q) + 8, 4, UINT32_MAX);
            uint8_t expected[sizeof f.ram]; memcpy(expected, f.ram, sizeof expected);
            reject(&f, 0x050, 2);
            assert(!memcmp(expected, f.ram, sizeof expected) && f.irq_count == 1);
            expected[used(q) + 2] = 1;
            memset(expected + used(q) + 4, 0, 8);
            set(&f, 0x050, q);
            assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
            assert(reg(&f, 0x070) == (15 | 64));
            assert(reg(&f, 0x060) == (suppressed ? 2u : 3u));
            assert(f.irq_count == 2 && f.irq[1] == 1);
            assert(!memcmp(expected, f.ram, sizeof expected));
            set(&f, 0x064, 3);
            assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
            set(&f, 0x050, q); set(&f, 0x050, peer);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
            assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
            set(&f, 0x070, 0);
            assert(f.endpoint.resets == 1 && f.irq_count == 3);
            assert(!memcmp(expected, f.ram, sizeof expected));
        }
    }
}

/* A fault requires a device reset; fresh rings must not inherit the
 * old queue cursors, pending peer, or interrupt causes. */
static void check_fault_recovery_fresh_rings(void) {
    for (unsigned q = 0; q < 2; ++q) {
        for (unsigned ack = 0; ack < 4; ++ack) {
            Fixture f; init(&f); negotiate(&f);
            ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
            unsigned peer = 1 - q;
            publish(&f, q, RAM + 0x800);
            set(&f, 0x050, q);
            assert(f.endpoint.completed[q] == 1);
            publish(&f, peer, RAM + desc(q));
            set(&f, 0x050, peer);
            assert(reg(&f, 0x070) == (15 | 64));
            assert(reg(&f, 0x060) == 3);
            assert(f.endpoint.completed[peer] == 0);
            /* Repair the faulty descriptor and publish more valid work on
             * the other queue. Neither notify nor poll may resume service
             * while NEEDS_RESET is latched, even after IRQ acknowledgement. */
            write_value(&f, RAM + desc(peer), 8, RAM + 0x800);
            write_value(&f, RAM + desc(q) + 16, 8, RAM + 0x801);
            write_value(&f, RAM + desc(q) + 24, 4, 1);
            write_value(&f, RAM + avail(q) + 6, 2, 1);
            write_value(&f, RAM + avail(q) + 2, 2, 2);
            uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
            /* Clearing either cause independently must not un-fence
             * service or lower IRQ while the other cause remains pending. */
            set(&f, 0x064, ack);
            assert(reg(&f, 0x060) == (3u & ~ack));
            assert(f.irq_count == (ack == 3 ? 3u : 2u));
            reject(&f, 0x064, 4u | ack);
            assert(reg(&f, 0x060) == (3u & ~ack));
            /* Writing the ordinary driver bits cannot clear NEEDS_RESET. */
            set(&f, 0x070, 15);
            assert(reg(&f, 0x070) == (15 | 64));
            const unsigned irq_count = f.irq_count;
            /* A faulted endpoint can change configuration generation, but
             * must not raise a fresh config IRQ or resume queue service. */
            const uint32_t generation = reg(&f, 0x0fc);
            for (unsigned retry = 0; retry < 2; ++retry) {
                skr_virtio_mmio_config_changed(&f.transport);
                assert(reg(&f, 0x0fc) == generation + retry + 1);
                assert(reg(&f, 0x060) == (3u & ~ack));
                assert(f.irq_count == irq_count);
                set(&f, 0x050, q); set(&f, 0x050, peer);
                assert(skr_virtio_mmio_poll(&f.transport) == 0);
                assert(reg(&f, 0x070) == (15 | 64));
                assert(reg(&f, 0x060) == (3u & ~ack));
                assert(f.irq_count == irq_count && f.endpoint.resets == 0);
                assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
                assert(!memcmp(before, f.ram, sizeof before));
            }
            uint8_t old[0xa00]; memcpy(old, f.ram, sizeof old);
            set(&f, 0x070, 0);
            assert(reg(&f, 0x070) == 0 && reg(&f, 0x060) == 0);
            assert(reg(&f, 0x0fc) == 0);
            assert(f.endpoint.resets == 1 && f.irq_count == 3 && f.irq[2] == 0);
            negotiate(&f);
            for (unsigned i = 0; i < 2; ++i) {
                const uint64_t base = RAM + 0xa00 + 0x300 * i;
                const unsigned regs[] = {0x080, 0x090, 0x0a0};
                const uint64_t addrs[] = {base, base + 0x100, base + 0x140};
                set(&f, 0x030, i); set(&f, 0x038, 8);
                for (unsigned j = 0; j < 3; ++j) {
                    set(&f, regs[j], (uint32_t)addrs[j]);
                    set(&f, regs[j] + 4, (uint32_t)(addrs[j] >> 32));
                }
                set(&f, 0x044, 1);
                assert(read_value(&f, base + 0x142, 2) == 0);
            }
            set(&f, 0x070, 15);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(f.irq_count == 3);
            for (unsigned i = 0; i < 2; ++i) {
                const uint64_t base = RAM + 0xa00 + 0x300 * i;
                write_value(&f, base + 16, 8, RAM + 0x800);
                write_value(&f, base + 24, 4, 1);
                write_value(&f, base + 0x104, 2, 1);
                write_value(&f, base + 0x102, 2, 1);
                set(&f, 0x050, i);
                assert(read_value(&f, base + 0x142, 2) == 1);
                assert(read_value(&f, base + 0x144, 4) == 1);
                assert(read_value(&f, base + 0x148, 4) == 0);
            }
            assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
            assert(reg(&f, 0x060) == 1 && f.irq_count == 4 && f.irq[3] == 1);
            set(&f, 0x064, 1);
            assert(f.irq_count == 5 && f.irq[4] == 0);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(!memcmp(old, f.ram, sizeof old));
        }
    }
}

/* A driver-declared FAILED status fences both queues and configuration
 * IRQs until reset, even when a completion was already pending. */
static void check_driver_failed_fences_service(void) {
    for (unsigned q = 0; q < 2; ++q) {
        for (unsigned ack = 0; ack < 4; ++ack) {
            Fixture f; init(&f); negotiate(&f);
            ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
            unsigned peer = 1 - q;
            publish(&f, q, RAM + 0x800);
            set(&f, 0x050, q);
            publish(&f, peer, RAM + 0x900);
            skr_virtio_mmio_config_changed(&f.transport);
            assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
            set(&f, 0x070, 15 | 128);
            assert(reg(&f, 0x070) == (15 | 128));
            reject(&f, 0x070, 15);
            set(&f, 0x064, ack);
            unsigned irq_count = f.irq_count;
            uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
            for (unsigned retry = 0; retry < 2; ++retry) {
                skr_virtio_mmio_config_changed(&f.transport);
                set(&f, 0x050, peer); set(&f, 0x050, q);
                assert(skr_virtio_mmio_poll(&f.transport) == 0);
                assert(reg(&f, 0x070) == (15 | 128));
                assert(reg(&f, 0x060) == (3u & ~ack));
                assert(reg(&f, 0x0fc) == retry + 2);
                assert(f.irq_count == irq_count);
                assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
                assert(!memcmp(before, f.ram, sizeof before));
            }
            set(&f, 0x070, 0);
            assert(reg(&f, 0x070) == 0 && reg(&f, 0x060) == 0);
            assert(reg(&f, 0x0fc) == 0 && f.endpoint.resets == 1);
            assert(f.irq_count == 3 && f.irq[2] == 0);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(!memcmp(before, f.ram, sizeof before));
            /* Renegotiate with clean rings after driver FAILED, without
             * consuming the old pending peer descriptor. */
            negotiate(&f);
            for (unsigned i = 0; i < 2; ++i) {
                const uint64_t base = RAM + 0xa00 + 0x300 * i;
                const unsigned regs[] = {0x080, 0x090, 0x0a0};
                const uint64_t addrs[] = {base, base + 0x100, base + 0x140};
                set(&f, 0x030, i); set(&f, 0x038, 8);
                for (unsigned j = 0; j < 3; ++j) {
                    set(&f, regs[j], (uint32_t)addrs[j]);
                    set(&f, regs[j] + 4, (uint32_t)(addrs[j] >> 32));
                }
                set(&f, 0x044, 1);
                write_value(&f, base + 16, 8, RAM + 0x800);
                write_value(&f, base + 24, 4, 1);
                write_value(&f, base + 0x104, 2, 1);
                write_value(&f, base + 0x102, 2, 1);
            }
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(f.irq_count == 3);
            set(&f, 0x070, 15);
            set(&f, 0x050, peer); set(&f, 0x050, q);
            for (unsigned i = 0; i < 2; ++i) {
                const uint64_t base = RAM + 0xa00 + 0x300 * i;
                assert(read_value(&f, base + 0x142, 2) == 1);
                assert(read_value(&f, base + 0x144, 4) == 1);
                assert(read_value(&f, base + 0x148, 4) == 0);
            }
            assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
            assert(reg(&f, 0x060) == 1 && f.irq_count == 4 && f.irq[3] == 1);
            skr_virtio_mmio_config_changed(&f.transport);
            assert(reg(&f, 0x060) == 3 && reg(&f, 0x0fc) == 1 && f.irq_count == 4);
            set(&f, 0x064, 3);
            assert(reg(&f, 0x060) == 0 && f.irq_count == 5 && f.irq[4] == 0);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
            assert(!memcmp(before, f.ram, 0xa00));
        }
    }
}

/* A driver may declare FAILED during negotiation, before any queue runs. */
static void check_early_failed_negotiation(void) {
    for (unsigned phase = 0; phase < 2; ++phase) {
        Fixture f; init(&f);
        if (phase) { negotiate(&f); ready(&f, 0); }
        else { set(&f, 0x070, 1); set(&f, 0x070, 3); }
        unsigned status = phase ? 11 : 3;
        set(&f, 0x070, status | 128);
        reject(&f, 0x070, status);
        reject(&f, 0x070, 15 | 128);
        set(&f, 0x024, 1); reject(&f, 0x020, 1);
        set(&f, 0x030, 1);
        reject(&f, 0x038, 8);
        reject(&f, 0x080, 0x400);
        reject(&f, 0x084, 1);
        reject(&f, 0x044, 1);
        publish(&f, 0, RAM + 0x800);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        set(&f, 0x050, 0); set(&f, 0x050, 1);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(reg(&f, 0x070) == (status | 128));
        assert(reg(&f, 0x060) == 0 && reg(&f, 0x0fc) == 1);
        assert(f.irq_count == 1 && f.irq[0] == 0);
        assert(!f.endpoint.completed[0] && !f.endpoint.completed[1]);
        assert(!memcmp(before, f.ram, sizeof before));
        set(&f, 0x070, 0);
        assert(f.endpoint.resets == 1 && reg(&f, 0x0fc) == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[0] == 1 && !f.endpoint.completed[1]);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 2 && f.irq[1] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* A rejected feature negotiation must not leave FEATURES_OK latched.
 * FAILED then requires a complete reset, including feature selectors. */
static void check_failed_rejected_features(void) {
    for (unsigned unsupported = 0; unsupported < 2; ++unsupported) {
        Fixture f; init(&f);
        set(&f, 0x070, 1); set(&f, 0x070, 3);
        set(&f, 0x024, 1); set(&f, 0x020, unsupported ? 3 : 0);
        set(&f, 0x070, 11);
        assert(reg(&f, 0x070) == 3);
        reject(&f, 0x070, 15);
        set(&f, 0x030, 0); reject(&f, 0x038, 8);
        reject(&f, 0x044, 1);
        set(&f, 0x070, 3 | 128);
        reject(&f, 0x020, 1); reject(&f, 0x070, 11 | 128);
        publish(&f, 0, RAM + 0x800);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        set(&f, 0x050, 0);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(reg(&f, 0x060) == 0 && f.irq_count == 1);
        assert(!f.endpoint.completed[0] && !f.endpoint.completed[1]);
        set(&f, 0x070, 0);
        assert(f.endpoint.resets == 1 && f.transport.driver_features == 0);
        assert(f.transport.driver_feature_selector == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        negotiate(&f); ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[0] == 1 && !f.endpoint.completed[1]);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 2 && f.irq[1] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Feature selectors outside the two 32-bit words cannot alias a valid
 * word or shift beyond uint64_t; zero writes are harmless in negotiation. */
static void check_invalid_feature_selectors(void) {
    Fixture f; init(&f);
    set(&f, 0x070, 1); set(&f, 0x070, 3);
    set(&f, 0x024, 1); set(&f, 0x020, 1);
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    const uint32_t selectors[] = {2, 255, UINT32_MAX};
    for (size_t i = 0; i < sizeof selectors / sizeof selectors[0]; ++i) {
        set(&f, 0x014, selectors[i]); assert(reg(&f, 0x010) == 0);
        set(&f, 0x024, selectors[i]); set(&f, 0x020, 0);
        reject(&f, 0x020, 1); reject(&f, 0x020, UINT32_MAX);
        assert(f.transport.driver_features == SKR_VIRTIO_MMIO_F_VERSION_1);
        assert(reg(&f, 0x070) == 3 && reg(&f, 0x060) == 0);
        assert(f.irq_count == 1 && !memcmp(before, f.ram, sizeof before));
    }
    set(&f, 0x014, 0); assert(reg(&f, 0x010) == 0);
    set(&f, 0x014, 1); assert(reg(&f, 0x010) == 1);
    set(&f, 0x070, 11); assert(reg(&f, 0x070) == 11);
    for (size_t i = 0; i < sizeof selectors / sizeof selectors[0]; ++i) {
        set(&f, 0x024, selectors[i]); reject(&f, 0x020, 0);
        reject(&f, 0x020, 1);
        assert(f.transport.driver_features == SKR_VIRTIO_MMIO_F_VERSION_1);
    }
    ready(&f, 0); ready(&f, 1); set(&f, 0x070, 15);
    publish(&f, 0, RAM + 0x800); publish(&f, 1, RAM + 0x900);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    set(&f, 0x014, UINT32_MAX); set(&f, 0x024, UINT32_MAX);
    set(&f, 0x070, 0);
    assert(f.transport.driver_features == 0 && f.transport.driver_feature_selector == 0);
    assert(f.transport.device_feature_selector == 0 && reg(&f, 0x010) == 0);
    assert(reg(&f, 0x070) == 0 && reg(&f, 0x060) == 0 && f.endpoint.resets == 1);
}

/* Malformed configuration accesses must not disturb pending queue/config IRQs
 * or consume the second queued request. Exercise the public machine mapping. */
static void check_config_access_boundaries(void) {
    Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
    set(&f, 0x070, 15);
    publish(&f, 0, RAM + 0x800);
    set(&f, 0x050, 0);
    publish(&f, 1, RAM + 0x900);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
    assert(read_value(&f, MMIO + 0x100, 1) == 3);
    assert(read_value(&f, MMIO + 0x100, 2) == 3);
    assert(read_value(&f, MMIO + 0x100, 4) == 3);
    assert(read_value(&f, MMIO + 0x107, 1) == 0);
    assert(read_value(&f, MMIO + 0x106, 2) == 0);
    assert(read_value(&f, MMIO + 0x104, 4) == 0);
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    const struct { unsigned offset, width; } bad[] = {
        {0x100, 8}, {0x101, 2}, {0x102, 4}, {0x107, 2},
        {0x106, 4}, {0x108, 1}, {0x108, 4}
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        uint64_t unchanged = UINT64_C(0x1122334455667788);
        assert(skr_machine_read_le(&f.machine, MMIO + bad[i].offset,
                                  bad[i].width, &unchanged) == SKR_MACHINE_DEVICE_FAULT);
        assert(unchanged == UINT64_C(0x1122334455667788));
        assert(skr_machine_write_le(&f.machine, MMIO + bad[i].offset,
                                   bad[i].width, UINT64_MAX) == SKR_MACHINE_DEVICE_FAULT);
        assert(f.endpoint.events == 3 && f.endpoint.completed[0] == 1);
        assert(f.endpoint.completed[1] == 0 && f.endpoint.resets == 0);
        assert(reg(&f, 0x060) == 3 && reg(&f, 0x0fc) == 1 && reg(&f, 0x070) == 15);
        assert(f.irq_count == 2 && !memcmp(before, f.ram, sizeof before));
    }
    set(&f, 0x104, 1);
    assert(reg(&f, 0x100) == 2 && reg(&f, 0x060) == 3);
    set(&f, 0x064, 3);
    assert(f.irq_count == 3 && f.irq[2] == 0);
    set(&f, 0x050, 1);
    assert(f.endpoint.completed[1] == 1 && reg(&f, 0x060) == 1);
    assert(f.irq_count == 4 && f.irq[3] == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}

/* Standard transport registers require aligned 32-bit accesses. Invalid
 * accesses must not alias a reset, IRQ ACK, selector or queue notification. */
static void check_transport_register_access(void) {
    Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
    set(&f, 0x070, 15);
    publish(&f, 0, RAM + 0x800);
    set(&f, 0x050, 0);
    publish(&f, 1, RAM + 0x900);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    uint8_t transport_before[sizeof f.transport];
    memcpy(transport_before, &f.transport, sizeof transport_before);
    const struct { unsigned offset, width; } bad[] = {
        {0x070, 1}, {0x070, 2}, {0x070, 8}, {0x071, 4},
        {0x064, 1}, {0x064, 2}, {0x064, 8}, {0x065, 4},
        {0x050, 1}, {0x050, 2}, {0x050, 8}, {0x051, 4},
        {0x030, 1}, {0x030, 2}, {0x030, 8}, {0x031, 4},
        {0x078, 4}
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        uint64_t unchanged = UINT64_C(0x1122334455667788);
        assert(skr_machine_read_le(&f.machine, MMIO + bad[i].offset,
                                  bad[i].width, &unchanged) == SKR_MACHINE_DEVICE_FAULT);
        assert(unchanged == UINT64_C(0x1122334455667788));
        uint64_t value = bad[i].offset == 0x070 ? 0 : 1;
        assert(skr_machine_write_le(&f.machine, MMIO + bad[i].offset,
                                   bad[i].width, value) == SKR_MACHINE_DEVICE_FAULT);
        assert(!memcmp(transport_before, &f.transport, sizeof transport_before));
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[0] == 1 && f.endpoint.completed[1] == 0);
        assert(f.endpoint.events == 3 && f.endpoint.resets == 0 && f.irq_count == 2);
    }
    /* Neither read-only nor write-only registers silently accept the opposite operation. */
    reject(&f, 0x060, 0);
    reject(&f, 0x0fc, 0);
    uint64_t unchanged = UINT64_MAX;
    assert(skr_machine_read_le(&f.machine, MMIO + 0x064, 4, &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(unchanged == UINT64_MAX);
    assert(!memcmp(transport_before, &f.transport, sizeof transport_before));
    assert(!memcmp(before, f.ram, sizeof before));
    set(&f, 0x064, 3);
    assert(f.irq_count == 3 && f.irq[2] == 0);
    set(&f, 0x050, 1);
    assert(f.endpoint.completed[1] == 1 && reg(&f, 0x060) == 1);
    assert(f.irq_count == 4 && f.irq[3] == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}

/* Disabling a queue must pause it, not replay previously used descriptors
 * when the unchanged layout is made ready again. The peer remains live. */
static void check_queue_pause_resume(void) {
    for (unsigned q = 0; q < 2; ++q) {
        const unsigned peer = 1 - q;
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, q, RAM + 0x800);
        set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 1 && reg(&f, 0x060) == 1);
        set(&f, 0x030, q); set(&f, 0x044, 0);
        assert(reg(&f, 0x044) == 0);
        /* Post the next available entry while the queue is paused. */
        write_value(&f, RAM + avail(q) + 6, 2, 0);
        write_value(&f, RAM + avail(q) + 2, 2, 2);
        publish(&f, peer, RAM + 0x900);
        skr_virtio_mmio_config_changed(&f.transport);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        set(&f, 0x050, q);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 3 && reg(&f, 0x070) == 15);
        set(&f, 0x064, 3);
        assert(f.irq_count == 3 && f.irq[2] == 0);
        set(&f, 0x044, 1);
        assert(reg(&f, 0x044) == 1 && reg(&f, 0x060) == 0);
        set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 2);
        assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 4 && f.irq[3] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Failed reactivation must not disturb the already consumed index or peer.
 * Restore the unchanged original layout and consume only the pending entry. */
static void check_paused_queue_alias_retry(void) {
    for (unsigned q = 0; q < 2; ++q) {
        const unsigned peer = 1 - q;
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, q, RAM + 0x800);
        set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 1);
        set(&f, 0x030, q); set(&f, 0x044, 0);
        write_value(&f, RAM + avail(q) + 6, 2, 0);
        write_value(&f, RAM + avail(q) + 2, 2, 2);
        publish(&f, peer, RAM + 0x900);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        layout(&f, q, RAM + used(peer));
        reject(&f, 0x044, 1);
        assert(reg(&f, 0x044) == 0 && reg(&f, 0x070) == 15);
        assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[peer] == 1 && f.endpoint.completed[q] == 1);
        set(&f, 0x064, 3);
        layout(&f, q, RAM + used(q)); set(&f, 0x044, 1);
        assert(reg(&f, 0x044) == 1);
        set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 2);
        assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 4 && f.irq[3] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Invalid own-ring layouts must not discard the paused queue's progress. */
static void check_paused_queue_invalid_layout_retry(void) {
    for (unsigned q = 0; q < 2; ++q) {
        const unsigned peer = 1 - q;
        const uint64_t invalid[] = {RAM + used(q) + 1, RAM + 4096, RAM + desc(q)};
        for (unsigned kind = 0; kind < sizeof invalid / sizeof invalid[0]; ++kind) {
            Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
            set(&f, 0x070, 15);
            publish(&f, q, RAM + 0x800);
            set(&f, 0x050, q);
            assert(f.endpoint.completed[q] == 1);
            set(&f, 0x030, q); set(&f, 0x044, 0);
            write_value(&f, RAM + avail(q) + 6, 2, 0);
            write_value(&f, RAM + avail(q) + 2, 2, 2);
            publish(&f, peer, RAM + 0x900);
            skr_virtio_mmio_config_changed(&f.transport);
            layout(&f, q, invalid[kind]);
            uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
            uint8_t transport_before[sizeof f.transport];
            memcpy(transport_before, &f.transport, sizeof transport_before);
            reject(&f, 0x044, 1);
            assert(!memcmp(before, f.ram, sizeof before));
            assert(!memcmp(transport_before, &f.transport, sizeof transport_before));
            assert(reg(&f, 0x044) == 0 && reg(&f, 0x070) == 15);
            assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
            assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
            assert(skr_virtio_mmio_poll(&f.transport) == 1);
            assert(f.endpoint.completed[peer] == 1 && f.endpoint.completed[q] == 1);
            set(&f, 0x064, 3);
            layout(&f, q, RAM + used(q)); set(&f, 0x044, 1);
            assert(reg(&f, 0x044) == 1);
            set(&f, 0x050, q);
            assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
            assert(read_value(&f, RAM + used(q) + 2, 2) == 2);
            assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
            assert(reg(&f, 0x060) == 1 && f.irq_count == 4 && f.irq[3] == 1);
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
        }
    }
}

/* A blocked descriptor remains pending across pause/resume while its peer progresses. */
static void check_blocked_queue_pause_resume(void) {
    for (unsigned q = 0; q < 2; ++q) {
        const unsigned peer = 1 - q;
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, q, RAM + 0x800); set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 1);
        write_value(&f, RAM + avail(q) + 6, 2, 0);
        write_value(&f, RAM + avail(q) + 2, 2, 2);
        publish(&f, peer, RAM + 0x900);
        f.endpoint.blocked = 1;
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
        set(&f, 0x030, q); set(&f, 0x044, 0);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
        f.endpoint.blocked = 0;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 1);
        assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 4);
        set(&f, 0x064, 1);
        set(&f, 0x044, 1);
        assert(reg(&f, 0x044) == 1 && reg(&f, 0x060) == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 2);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 6 && f.irq[5] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Pending configuration IRQ is independent of a blocked, paused queue with IRQ suppression. */
static void check_blocked_pause_config_irq(void) {
    for (unsigned q = 0; q < 2; ++q) {
        const unsigned peer = 1 - q;
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, q, RAM + 0x800); set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 1);
        write_value(&f, RAM + avail(q) + 6, 2, 0);
        write_value(&f, RAM + avail(q) + 2, 2, 2);
        publish(&f, peer, RAM + 0x900);
        f.endpoint.blocked = 1;
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
        set(&f, 0x030, q); set(&f, 0x044, 0);
        write_value(&f, RAM + avail(q), 2, 1); /* NO_INTERRUPT */
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 2 && f.irq_count == 2);
        f.endpoint.blocked = 0;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 1);
        assert(read_value(&f, RAM + used(peer) + 2, 2) == 1);
        assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
        set(&f, 0x064, 1);
        set(&f, 0x044, 1);
        assert(reg(&f, 0x044) == 1 && reg(&f, 0x060) == 2);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + used(q) + 2, 2) == 2);
        assert(reg(&f, 0x060) == 2 && f.irq_count == 2);
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* A reset while a blocked queue is paused cancels its pending entry and
 * both IRQ causes, without writing any old ring or replaying it. */
static void check_reset_while_blocked_queue_paused(void) {
    for (unsigned q = 0; q < 2; ++q) {
        unsigned peer = 1 - q;
        Fixture f; init(&f); negotiate(&f); ready(&f, 0); ready(&f, 1);
        set(&f, 0x070, 15);
        publish(&f, q, RAM + 0x800); set(&f, 0x050, q);
        assert(f.endpoint.completed[q] == 1);
        write_value(&f, RAM + avail(q) + 6, 2, 0);
        write_value(&f, RAM + avail(q) + 2, 2, 2);
        f.endpoint.blocked = 1;
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        set(&f, 0x030, q); set(&f, 0x044, 0);
        skr_virtio_mmio_config_changed(&f.transport);
        assert(reg(&f, 0x060) == 3 && f.irq_count == 2);
        publish(&f, peer, RAM + 0x900);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        set(&f, 0x070, 0);
        assert(reg(&f, 0x070) == 0 && reg(&f, 0x060) == 0);
        assert(reg(&f, 0x0fc) == 0 && f.endpoint.resets == 1);
        assert(f.irq_count == 3 && f.irq[2] == 0);
        f.endpoint.blocked = 0;
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.endpoint.completed[q] == 1 && f.endpoint.completed[peer] == 0);
        assert(!memcmp(before, f.ram, sizeof before));
        negotiate(&f);
        for (unsigned i = 0; i < 2; ++i) {
            uint64_t base = RAM + 0xa00 + i * 0x300;
            const unsigned registers[] = {0x080, 0x090, 0x0a0};
            const uint64_t addresses[] = {base, base + 0x100, base + 0x140};
            set(&f, 0x030, i); set(&f, 0x038, 8);
            for (unsigned j = 0; j < 3; ++j) {
                set(&f, registers[j], (uint32_t)addresses[j]);
                set(&f, registers[j] + 4, (uint32_t)(addresses[j] >> 32));
            }
            set(&f, 0x044, 1);
            write_value(&f, base, 8, RAM + 0x800 + i);
            write_value(&f, base + 8, 4, 1);
            write_value(&f, base + 0x102, 2, 1);
        }
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        set(&f, 0x070, 15);
        assert(skr_virtio_mmio_poll(&f.transport) == 2);
        assert(f.endpoint.completed[q] == 2 && f.endpoint.completed[peer] == 1);
        assert(read_value(&f, RAM + 0xb42, 2) == 1);
        assert(read_value(&f, RAM + 0xe42, 2) == 1);
        assert(!memcmp(before, f.ram, 0xa00));
        assert(reg(&f, 0x060) == 1 && f.irq_count == 4);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 5 && f.irq[4] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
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

int main(void) {
    check_endpoint_validation();
    check_queues_retry_config_irq_reset();
    check_irq_ack_atomicity();
    check_config_generation_rollover();
    check_config_rollover_with_queue_irq();
    check_rollover_config_first_blocked_reset();
    check_relocated_queues_after_reset();
    check_partial_completion_then_peer_fault();
    check_notify_partial_peer_fault();
    check_fault_recovery_fresh_rings();
    check_driver_failed_fences_service();
    check_early_failed_negotiation();
    check_failed_rejected_features();
    check_invalid_feature_selectors();
    check_config_access_boundaries();
    check_transport_register_access();
    check_queue_pause_resume();
    check_paused_queue_alias_retry();
    check_paused_queue_invalid_layout_retry();
    check_blocked_queue_pause_resume();
    check_blocked_pause_config_irq();
    check_reset_while_blocked_queue_paused();
    check_peer_ring_aliases();
    puts("Generic VirtIO-MMIO endpoint queues, config generation, IRQ/reset, retry and peer aliases: PASS");
    return 0;
}
