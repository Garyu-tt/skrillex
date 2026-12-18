/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_net.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define MMIO_BASE UINT64_C(0x10000000)
#define RAM_BASE UINT64_C(0x100003000)
#define RAM_ALIAS UINT64_C(0x200003000)
enum { RX_DESC = 0x100, RX_AVAIL = 0x200, RX_USED = 0x240,
       TX_DESC = 0x400, TX_AVAIL = 0x500, TX_USED = 0x540,
       DATA0 = 0x1000, DATA1 = 0x1800, DATA2 = 0x2000 };

typedef struct Fixture {
    SkrMachine machine;
    SkrVirtioNet net;
    SkrVirtioMmio transport;
    uint8_t ram[16384];
    uint8_t last_frame[SKR_VIRTIO_NET_FRAME_MAX];
    size_t last_size;
    unsigned send_calls, accepted, reply_on_send;
    SkrVirtioNetSendResult send_result;
    unsigned irq[32], irq_count;
} Fixture;

static SkrVirtioNetSendResult send_frame(void *context, const uint8_t *frame, size_t size) {
    Fixture *f = context;
    ++f->send_calls;
    if (f->send_result != SKR_VIRTIO_NET_SEND_ACCEPTED) return f->send_result;
    assert(size <= sizeof f->last_frame);
    memcpy(f->last_frame, frame, size);
    f->last_size = size;
    ++f->accepted;
    if (f->reply_on_send)
        assert(skr_virtio_net_enqueue_rx(&f->net, frame, size) == SKR_VIRTIO_NET_RX_QUEUED);
    return SKR_VIRTIO_NET_SEND_ACCEPTED;
}

static void irq(void *context, unsigned level) {
    Fixture *f = context;
    assert(f->irq_count < sizeof f->irq / sizeof f->irq[0]);
    f->irq[f->irq_count++] = level;
}

static void init(Fixture *f) {
    memset(f, 0, sizeof *f);
    const uint8_t mac[6] = {0x02, 0x53, 0x4b, 0x52, 0x00, 0x01};
    assert(skr_virtio_net_init(&f->net, mac, (SkrVirtioNetIo){f, send_frame}, 1));
    assert(skr_machine_map_ram(&f->machine, RAM_BASE, f->ram, sizeof f->ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_virtio_net_map(&f->transport, &f->machine, MMIO_BASE, &f->net) == SKR_MACHINE_OK);
    skr_virtio_mmio_connect_irq(&f->transport, irq, f);
    memset(f->ram + DATA0, 0xa5, sizeof f->ram - DATA0);
}

static uint64_t read_value(const Fixture *f, uint64_t address, unsigned width) {
    uint64_t value = UINT64_MAX;
    assert(skr_machine_read_le(&f->machine, address, width, &value) == SKR_MACHINE_OK);
    return value;
}

static void write_value(Fixture *f, uint64_t address, unsigned width, uint64_t value) {
    assert(skr_machine_write_le(&f->machine, address, width, value) == SKR_MACHINE_OK);
}

static uint32_t reg(const Fixture *f, unsigned offset) {
    return (uint32_t)read_value(f, MMIO_BASE + offset, 4);
}

static void set(Fixture *f, unsigned offset, uint32_t value) {
    write_value(f, MMIO_BASE + offset, 4, value);
}

static void reject(Fixture *f, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&f->machine, MMIO_BASE + offset, 4, value) == SKR_MACHINE_DEVICE_FAULT);
}

static unsigned desc_offset(unsigned queue) { return queue ? TX_DESC : RX_DESC; }
static unsigned avail_offset(unsigned queue) { return queue ? TX_AVAIL : RX_AVAIL; }
static unsigned used_offset(unsigned queue) { return queue ? TX_USED : RX_USED; }

static void descriptor(Fixture *f, unsigned queue, unsigned index, uint64_t address,
                       uint32_t length, uint16_t flags, uint16_t next) {
    uint64_t base = RAM_BASE + desc_offset(queue) + 16u * index;
    write_value(f, base, 8, address);
    write_value(f, base + 8, 4, length);
    write_value(f, base + 12, 2, flags);
    write_value(f, base + 14, 2, next);
}

static void offer(Fixture *f, unsigned queue, uint16_t available, uint16_t head) {
    uint64_t base = RAM_BASE + avail_offset(queue);
    write_value(f, base + 4 + 2u * ((available - 1u) & 7u), 2, head);
    write_value(f, base + 2, 2, available);
}

static uint16_t used(const Fixture *f, unsigned queue) {
    return (uint16_t)read_value(f, RAM_BASE + used_offset(queue) + 2, 2);
}

static void queue_layout(Fixture *f, unsigned queue, uint64_t descriptors,
                         uint64_t available, uint64_t device) {
    set(f, 0x030, queue);
    set(f, 0x038, 8);
    const unsigned registers[] = {0x080, 0x090, 0x0a0};
    const uint64_t addresses[] = {descriptors, available, device};
    for (unsigned index = 0; index < 3; ++index) {
        set(f, registers[index], (uint32_t)addresses[index]);
        set(f, registers[index] + 4, (uint32_t)(addresses[index] >> 32));
    }
}

static void configure_queue(Fixture *f, unsigned queue) {
    queue_layout(f, queue, RAM_BASE + desc_offset(queue),
                  RAM_BASE + avail_offset(queue), RAM_BASE + used_offset(queue));
    set(f, 0x044, 1);
}

static void negotiate(Fixture *f, uint32_t optional) {
    set(f, 0x070, 1);
    set(f, 0x070, 3);
    set(f, 0x024, 1);
    set(f, 0x020, 1); /* VERSION_1 */
    set(f, 0x024, 0);
    set(f, 0x020, optional);
    set(f, 0x070, 11);
    assert(reg(f, 0x070) == 11);
}

static void start(Fixture *f) {
    negotiate(f, (1u << 5) | (1u << 16));
    configure_queue(f, 0);
    reject(f, 0x070, 15); /* Both mandatory queues must be ready. */
    configure_queue(f, 1);
    set(f, 0x070, 15);
}

static void make_frame(uint8_t *bytes, size_t size, uint8_t seed) {
    for (size_t index = 0; index < size; ++index) bytes[index] = (uint8_t)(seed + index * 13u);
    bytes[0] = 0x02;
    bytes[12] = 0x08;
    bytes[13] = 0x00;
}

static void tx_one(Fixture *f, uint16_t available, uint8_t flags, uint8_t gso) {
    memset(f->ram + DATA0, 0, 12);
    f->ram[DATA0] = flags;
    f->ram[DATA0 + 1] = gso;
    make_frame(f->ram + DATA0 + 12, 64, 0x31);
    descriptor(f, 1, 0, RAM_BASE + DATA0, 76, 0, 0);
    offer(f, 1, available, 0);
}

static void discovery_and_optional_features(void) {
    Fixture f;
    init(&f);
    assert(reg(&f, 0x000) == SKR_VIRTIO_MMIO_MAGIC && reg(&f, 0x004) == 2);
    assert(reg(&f, 0x008) == 1 && reg(&f, 0x010) == ((1u << 5) | (1u << 16)));
    assert(read_value(&f, MMIO_BASE + 0x100, 4) == UINT32_C(0x524b5302));
    assert(read_value(&f, MMIO_BASE + 0x104, 2) == 0x0100);
    assert(read_value(&f, MMIO_BASE + 0x106, 2) == 1);
    set(&f, 0x030, 1);
    assert(reg(&f, 0x034) == 256);
    set(&f, 0x030, 2);
    assert(reg(&f, 0x034) == 0 && reg(&f, 0x044) == 0);
    reject(&f, 0x044, 1);
    reject(&f, 0x050, 2);
    reject(&f, 0x100, 0);
    uint64_t unchanged = 0x1234;
    assert(skr_machine_read_le(&f.machine, MMIO_BASE + 0x108, 1, &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_read_le(&f.machine, MMIO_BASE + 0x100, 8, &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(unchanged == 0x1234);
    negotiate(&f, 0); /* MAC and STATUS are offered but never forced on a driver. */
    configure_queue(&f, 0);
    configure_queue(&f, 1);
    set(&f, 0x070, 15);
    assert(reg(&f, 0x070) == 15);
    set(&f, 0x070, 0);
    set(&f, 0x070, 1); set(&f, 0x070, 3);
    set(&f, 0x024, 1); set(&f, 0x020, 1);
    set(&f, 0x024, 0); set(&f, 0x020, 1); /* CSUM was not offered. */
    set(&f, 0x070, 11);
    assert(reg(&f, 0x070) == 3);
    const uint8_t zero_mac[6] = {0};
    assert(!skr_virtio_net_init(&f.net, zero_mac, (SkrVirtioNetIo){&f, send_frame}, 1));
    assert(skr_virtio_mmio_poll(NULL) == -1);
}

static void transmit_backpressure_and_once(void) {
    Fixture f;
    init(&f); start(&f);
    uint8_t packet[76] = {0};
    packet[0] = 0x80; /* Unknown flags must be ignored, not interpreted as an offload. */
    memset(packet + 2, 0xff, 8); /* Inapplicable header fields cannot control a copy. */
    make_frame(packet + 12, 64, 0x27);
    memcpy(f.ram + DATA0, packet, 5);
    memcpy(f.ram + DATA1, packet + 5, 15);
    memcpy(f.ram + DATA2, packet + 20, 56);
    descriptor(&f, 1, 0, RAM_BASE + DATA0, 5, 1, 1);
    descriptor(&f, 1, 1, RAM_BASE + DATA1, 15, 1, 2);
    descriptor(&f, 1, 2, RAM_BASE + DATA2, 56, 0, 0);
    offer(&f, 1, 1, 0);
    SkrVirtioNet before = f.net;
    f.send_result = SKR_VIRTIO_NET_SEND_RETRY;
    set(&f, 0x050, 1);
    assert(f.send_calls == 1 && f.accepted == 0 && used(&f, 1) == 0);
    assert(!memcmp(&before, &f.net, sizeof before));
    assert(reg(&f, 0x060) == 0 && f.irq_count == 1 && f.irq[0] == 0);
    f.send_result = SKR_VIRTIO_NET_SEND_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 1) == 1 && f.accepted == 1 && f.send_calls == 2);
    assert(f.net.tx_packets == 1 && f.net.tx_bytes == 64);
    assert(f.last_size == 64 && !memcmp(f.last_frame, packet + 12, 64));
    assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
    assert(reg(&f, 0x060) == 1 && f.irq_count == 2 && f.irq[1] == 1);
    set(&f, 0x050, 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.accepted == 1);
    set(&f, 0x064, 1);
    assert(f.irq_count == 3 && f.irq[2] == 0);
}

static void receive_pending_scatter_and_irq(void) {
    Fixture f;
    init(&f); start(&f);
    uint8_t first[64], second[65], snapshot[sizeof f.ram];
    make_frame(first, sizeof first, 0x11); make_frame(second, sizeof second, 0x22);
    memcpy(snapshot, f.ram, sizeof snapshot);
    assert(skr_virtio_net_enqueue_rx(&f.net, first, sizeof first) == SKR_VIRTIO_NET_RX_QUEUED);
    assert(skr_virtio_net_enqueue_rx(&f.net, second, sizeof second) == SKR_VIRTIO_NET_RX_QUEUED);
    assert(!memcmp(snapshot, f.ram, sizeof snapshot));
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.net.pending_count == 2);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 7, 3, 1);
    descriptor(&f, 0, 1, RAM_BASE + DATA1, 80, 2, 0);
    offer(&f, 0, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1 && f.net.pending_count == 1);
    uint8_t packet[76];
    memcpy(packet, f.ram + DATA0, 7); memcpy(packet + 7, f.ram + DATA1, 69);
    for (unsigned index = 0; index < 12; ++index) assert(packet[index] == (index == 10));
    assert(!memcmp(packet + 12, first, sizeof first));
    assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == sizeof packet);
    for (unsigned index = 69; index < 80; ++index) assert(f.ram[DATA1 + index] == 0xa5);
    assert(reg(&f, 0x060) == 1);
    set(&f, 0x064, 1);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, 1); /* Suppress used IRQ. */
    descriptor(&f, 0, 2, RAM_BASE + DATA2, 128, 2, 0);
    offer(&f, 0, 2, 2);
    assert(skr_virtio_mmio_poll(&f.transport) == 1 && used(&f, 0) == 2);
    assert(!memcmp(f.ram + DATA2 + 12, second, sizeof second));
    assert(f.net.pending_count == 0 && f.net.rx_packets == 2 && f.net.rx_bytes == 129);
    assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
}

static void bounded_fifo_and_short_buffers(void) {
    Fixture f;
    init(&f); start(&f);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, 1);
    uint8_t frame[64];
    for (unsigned index = 0; index < SKR_VIRTIO_NET_RX_PENDING; ++index) {
        make_frame(frame, sizeof frame, (uint8_t)index);
        assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_QUEUED);
    }
    SkrVirtioNet before = f.net;
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_FULL);
    assert(!memcmp(&before, &f.net, sizeof before));
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, 13) == SKR_VIRTIO_NET_RX_INVALID);
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, SKR_VIRTIO_NET_FRAME_MAX + 1) == SKR_VIRTIO_NET_RX_INVALID);
    for (unsigned index = 0; index < SKR_VIRTIO_NET_RX_PENDING; ++index) {
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 128, 2, 0);
        offer(&f, 0, (uint16_t)(index + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        make_frame(frame, sizeof frame, (uint8_t)index);
        assert(!memcmp(f.ram + DATA0 + 12, frame, sizeof frame));
    }
    assert(f.net.pending_count == 0 && used(&f, 0) == SKR_VIRTIO_NET_RX_PENDING);
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_QUEUED);
    memset(f.ram + DATA0, 0xa5, 128);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 20, 2, 0);
    offer(&f, 0, 9, 0); /* Available/used slots wrap, pending FIFO also wrapped. */
    assert(skr_virtio_mmio_poll(&f.transport) == 1 && used(&f, 0) == 9);
    assert(f.net.pending_count == 0 && f.net.rx_dropped == 1 && reg(&f, 0x070) == 15);
    assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 0);
    for (unsigned index = 0; index < 128; ++index) assert(f.ram[DATA0 + index] == 0xa5);
}

static void malformed_queues_and_offloads(void) {
    for (unsigned scenario = 0; scenario < 7; ++scenario) {
        Fixture f;
        init(&f); start(&f);
        tx_one(&f, 1, scenario == 0 ? 1 : 0, scenario == 1 ? 1 : 0);
        if (scenario == 2) descriptor(&f, 1, 0, RAM_BASE + DATA0, 1600, 0, 0);
        if (scenario == 3) descriptor(&f, 1, 0, RAM_BASE + DATA0, 76, 2, 0);
        if (scenario == 4) descriptor(&f, 1, 0, RAM_BASE + DATA0, 76, 1, 0);
        if (scenario == 5) descriptor(&f, 1, 0, UINT64_C(0xfffffffffffffff0), 76, 0, 0);
        if (scenario == 6) write_value(&f, RAM_BASE + TX_AVAIL + 2, 2, 9);
        set(&f, 0x050, 1);
        assert(used(&f, 1) == 0 && f.send_calls == 0);
        assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
        assert(f.irq_count == 2 && f.irq[1] == 1);
    }
    Fixture f;
    init(&f); start(&f);
    tx_one(&f, 1, 0, 0);
    f.send_result = SKR_VIRTIO_NET_SEND_ERROR;
    set(&f, 0x050, 1);
    assert(f.send_calls == 1 && f.accepted == 0 && used(&f, 1) == 0);
    assert(reg(&f, 0x070) == (15 | 64));
}

static void cross_queue_aliases_and_rx_permissions(void) {
    Fixture f;
    init(&f); negotiate(&f, 0); configure_queue(&f, 0);
    queue_layout(&f, 1, RAM_BASE + TX_DESC, RAM_BASE + TX_AVAIL, RAM_BASE + RX_DESC);
    reject(&f, 0x044, 1);
    assert(skr_machine_map_ram(&f.machine, RAM_ALIAS, f.ram, sizeof f.ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    queue_layout(&f, 1, RAM_BASE + TX_DESC, RAM_BASE + TX_AVAIL, RAM_ALIAS + RX_DESC);
    reject(&f, 0x044, 1); /* Disjoint guest addresses still alias host backing. */
    configure_queue(&f, 1); set(&f, 0x070, 15);
    uint8_t frame[64]; make_frame(frame, sizeof frame, 0x72);
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_QUEUED);
    descriptor(&f, 0, 0, RAM_ALIAS + TX_DESC, 128, 2, 0);
    uint8_t tx_before[128]; memcpy(tx_before, f.ram + TX_DESC, sizeof tx_before);
    offer(&f, 0, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 0) == 0);
    assert(!memcmp(tx_before, f.ram + TX_DESC, sizeof tx_before));
    assert(f.net.pending_count == 1 && reg(&f, 0x070) == (15 | 64));

    for (unsigned scenario = 0; scenario < 2; ++scenario) {
        init(&f); start(&f);
        assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_QUEUED);
        if (scenario == 0) {
            descriptor(&f, 0, 0, RAM_BASE + DATA0, 128, 0, 0); /* Wrong direction. */
        } else {
            descriptor(&f, 0, 0, RAM_BASE + DATA0, 40, 3, 1);
            descriptor(&f, 0, 1, RAM_BASE + DATA0 + 20, 64, 2, 0);
        }
        offer(&f, 0, 1, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 0) == 0);
        assert(f.net.pending_count == 1 && reg(&f, 0x070) == (15 | 64));
        for (unsigned index = 0; index < 128; ++index) assert(f.ram[DATA0 + index] == 0xa5);
    }
}

static void link_generation_reset_and_synchronous_reply(void) {
    Fixture f;
    init(&f);
    assert(skr_virtio_net_set_link(&f.net, 0) == 1);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 1 && reg(&f, 0x060) == 0);
    uint8_t frame[64]; make_frame(frame, sizeof frame, 1);
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_LINK_DOWN);
    start(&f);
    assert(skr_virtio_net_set_link(&f.net, 1) == 1);
    skr_virtio_mmio_config_changed(&f.transport);
    assert(reg(&f, 0x0fc) == 2 && reg(&f, 0x060) == 2);
    assert(skr_virtio_net_set_link(&f.net, 1) == 0 && skr_virtio_net_set_link(&f.net, 2) == -1);
    f.reply_on_send = 1;
    tx_one(&f, 1, 0, 0);
    descriptor(&f, 0, 0, RAM_BASE + DATA1, 128, 2, 0); offer(&f, 0, 1, 0);
    set(&f, 0x050, 1);
    assert(f.net.pending_count == 1 && used(&f, 0) == 0 && used(&f, 1) == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 1 && f.net.pending_count == 0);
    assert(!memcmp(f.ram + DATA1 + 12, f.last_frame, 64));
    assert(reg(&f, 0x060) == 3);
    set(&f, 0x064, 1);
    assert(reg(&f, 0x060) == 2 && skr_virtio_mmio_irq_pending(&f.transport));
    assert(skr_virtio_net_enqueue_rx(&f.net, frame, sizeof frame) == SKR_VIRTIO_NET_RX_QUEUED);
    set(&f, 0x070, 0);
    assert(reg(&f, 0x060) == 0 && reg(&f, 0x0fc) == 0 && f.net.pending_count == 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.net.tx_packets == 1);
    assert(read_value(&f, MMIO_BASE + 0x100, 1) == 2 && read_value(&f, MMIO_BASE + 0x106, 2) == 1);
    assert(f.irq[f.irq_count - 1] == 0);
}

int main(void) {
    discovery_and_optional_features();
    transmit_backpressure_and_once();
    receive_pending_scatter_and_irq();
    bounded_fifo_and_short_buffers();
    malformed_queues_and_offloads();
    cross_queue_aliases_and_rx_permissions();
    link_generation_reset_and_synchronous_reply();
    puts("VirtIO-net wire format, bounds, RX FIFO, TX retry/once and IRQ/reset: PASS");
    return 0;
}
