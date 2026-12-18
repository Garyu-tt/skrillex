/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test packets exercise the real upstream libslirp ARP/DHCP server through
 * VirtIO rings. This is not a guest distribution network acceptance test. */
#include "../tools/linux/replay_net.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RAM UINT64_C(0x100000000)
enum { RX_DESC = 0x100, RX_AVAIL = 0x200, RX_USED = 0x240,
       TX_DESC = 0x400, TX_AVAIL = 0x500, TX_USED = 0x540,
       RX_DATA = 0x1000, TX_DATA = 0x2000 };

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Pic8259 pic;
    ReplayNet net;
    uint8_t ram[0x4000];
    uint16_t tx, rx;
} Fixture;

static void put(Fixture *f, uint64_t address, unsigned width, uint64_t value) {
    assert(skr_machine_write_le(&f->machine, address, width, value) == SKR_MACHINE_OK);
}
static uint64_t get(Fixture *f, uint64_t address, unsigned width) {
    uint64_t value; assert(skr_machine_read_le(&f->machine, address, width, &value) == SKR_MACHINE_OK);
    return value;
}
static void reg(Fixture *f, unsigned offset, uint32_t value) { put(f, REPLAY_NET_BASE + offset, 4, value); }
static void configure(Fixture *f, unsigned q) {
    reg(f, 0x030, q); reg(f, 0x038, 8);
    const unsigned offsets[] = {0x080, 0x090, 0x0a0};
    const unsigned bases[] = {q ? TX_DESC : RX_DESC, q ? TX_AVAIL : RX_AVAIL, q ? TX_USED : RX_USED};
    for (unsigned index = 0; index < 3; ++index) {
        reg(f, offsets[index], (uint32_t)(RAM + bases[index]));
        reg(f, offsets[index] + 4, (uint32_t)(RAM >> 32));
    }
    reg(f, 0x044, 1);
}
static void init(Fixture *f) {
    memset(f, 0, sizeof *f);
    skr_x64_pic8259_init(&f->pic);
    assert(skr_machine_map_ram(&f->machine, RAM, f->ram, sizeof f->ram,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(replay_net_attach(&f->net, &f->machine, &f->pic));
    assert(!replay_net_attach(&f->net, &f->machine, &f->pic));
    assert(!replay_net_poll(&f->net, 11));
    reg(f, 0x070, 1); reg(f, 0x070, 3);
    reg(f, 0x024, 1); reg(f, 0x020, 1);
    reg(f, 0x024, 0); reg(f, 0x020, (1u << 5) | (1u << 16));
    reg(f, 0x070, 11); configure(f, 0); configure(f, 1); reg(f, 0x070, 15);
}
static void transmit(Fixture *f, const uint8_t *frame, size_t size) {
    assert(size <= SKR_VIRTIO_NET_FRAME_MAX);
    memset(f->ram + TX_DATA, 0, 12);
    memcpy(f->ram + TX_DATA + 12, frame, size);
    put(f, RAM + TX_DESC, 8, RAM + TX_DATA);
    put(f, RAM + TX_DESC + 8, 4, size + 12);
    put(f, RAM + TX_DESC + 12, 4, 0);
    put(f, RAM + TX_AVAIL + 4 + (f->tx % 8) * 2, 2, 0);
    put(f, RAM + TX_AVAIL + 2, 2, ++f->tx);
    reg(f, 0x050, 1);
    assert(get(f, RAM + TX_USED + 2, 2) == f->tx);
}
static size_t receive(Fixture *f) {
    memset(f->ram + RX_DATA, 0xa5, 2048);
    put(f, RAM + RX_DESC, 8, RAM + RX_DATA);
    put(f, RAM + RX_DESC + 8, 4, 2048);
    put(f, RAM + RX_DESC + 12, 4, 2);
    put(f, RAM + RX_AVAIL + 4 + (f->rx % 8) * 2, 2, 0);
    put(f, RAM + RX_AVAIL + 2, 2, ++f->rx);
    assert(replay_net_poll(&f->net, 0));
    assert(get(f, RAM + RX_USED + 2, 2) == f->rx);
    size_t written = (size_t)get(f, RAM + RX_USED + 8 + ((f->rx - 1) % 8) * 8, 4);
    assert(written >= 12 + 14 && written <= 12 + 1514);
    for (unsigned i = 0; i < 12; ++i) assert(f->ram[RX_DATA + i] == (i == 10));
    assert(f->ram[RX_DATA + written] == 0xa5);
    return written - 12;
}
static void be16(uint8_t *p, unsigned value) { p[0] = (uint8_t)(value >> 8); p[1] = (uint8_t)value; }
static unsigned checksum(const uint8_t *p, unsigned size) {
    unsigned sum = 0;
    for (unsigned index = 0; index < size; index += 2) sum += (unsigned)p[index] * 256 + p[index + 1];
    while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
    return (~sum) & 65535;
}
static void ethernet(uint8_t *p, const uint8_t mac[6], unsigned type) {
    memset(p, 0xff, 6); memcpy(p + 6, mac, 6); be16(p + 12, type);
}
static void arp(Fixture *f, uint8_t *frame) {
    memset(frame, 0, 42); ethernet(frame, f->net.device.mac, 0x0806);
    be16(frame + 14, 1); be16(frame + 16, 0x0800);
    frame[18] = 6; frame[19] = 4; be16(frame + 20, 1);
    memcpy(frame + 22, f->net.device.mac, 6);
    memcpy(frame + 28, (uint8_t[]){10, 0, 2, 15}, 4);
    memcpy(frame + 38, (uint8_t[]){10, 0, 2, 2}, 4);
}
static size_t dhcp(Fixture *f, uint8_t *frame, unsigned type) {
    memset(frame, 0, 600); ethernet(frame, f->net.device.mac, 0x0800);
    uint8_t *ip = frame + 14, *udp = ip + 20, *bootp = udp + 8;
    ip[0] = 0x45; ip[8] = 64; ip[9] = 17; memset(ip + 16, 0xff, 4);
    be16(udp, 68); be16(udp + 2, 67);
    bootp[0] = 1; bootp[1] = 1; bootp[2] = 6;
    memcpy(bootp + 4, (uint8_t[]){0x41, 0x27, 0x63, 0x19}, 4);
    be16(bootp + 10, 0x8000); memcpy(bootp + 28, f->net.device.mac, 6);
    memcpy(bootp + 236, (uint8_t[]){99, 130, 83, 99}, 4);
    unsigned n = 240; bootp[n++] = 53; bootp[n++] = 1; bootp[n++] = (uint8_t)type;
    if (type == 3) {
        memcpy(bootp + n, (uint8_t[]){50, 4, 10, 0, 2, 15, 54, 4, 10, 0, 2, 2}, 12); n += 12;
    }
    memcpy(bootp + n, (uint8_t[]){55, 3, 1, 3, 6, 255}, 6); n += 6;
    be16(udp + 4, 8 + n); be16(ip + 2, 20 + 8 + n);
    be16(ip + 10, checksum(ip, 20));
    return 14 + 20 + 8 + n;
}
static void check_dhcp(Fixture *f, size_t size, unsigned expected) {
    const uint8_t *frame = f->ram + RX_DATA + 12, *ip = frame + 14;
    assert(size >= 14 + 20 + 8 + 240 && frame[12] == 8 && frame[13] == 0);
    assert(ip[0] == 0x45 && ip[9] == 17 && checksum(ip, 20) == 0);
    const uint8_t *udp = ip + 20, *bootp = udp + 8;
    assert(udp[0] == 0 && udp[1] == 67 && udp[2] == 0 && udp[3] == 68);
    assert(bootp[0] == 2 && !memcmp(bootp + 4, (uint8_t[]){0x41, 0x27, 0x63, 0x19}, 4));
    assert(!memcmp(bootp + 16, (uint8_t[]){10, 0, 2, 15}, 4));
    assert(!memcmp(bootp + 28, f->net.device.mac, 6));
    unsigned found = 0;
    size_t n = 240, cap = size - 14 - 20 - 8;
    while (n < cap && bootp[n] != 255) {
        unsigned kind = bootp[n++]; if (!kind) continue;
        assert(n < cap); unsigned length = bootp[n++]; assert(length <= cap - n);
        if (kind == 53) { assert(length == 1 && bootp[n] == expected); found |= 1; }
        if (kind == 6) { assert(length >= 4 && !memcmp(bootp + n, (uint8_t[]){10, 0, 2, 3}, 4)); found |= 2; }
        if (kind == 3) { assert(length >= 4 && !memcmp(bootp + n, (uint8_t[]){10, 0, 2, 2}, 4)); found |= 4; }
        n += length;
    }
    assert(found == 7);
}

int main(void) {
    Fixture f; init(&f);
    uint8_t frame[600]; arp(&f, frame); transmit(&f, frame, 42);
    assert(f.net.device.pending_count == 1 && f.net.device.rx_packets == 0);
    /* Upstream libslirp 4.8 arp_input emits a 64-byte zero-padded frame. */
    size_t size = receive(&f); assert(size == 64);
    const uint8_t *reply = f.ram + RX_DATA + 12;
    for (size_t index = 42; index < size; ++index) assert(reply[index] == 0);
    assert(!memcmp(reply, f.net.device.mac, 6) && reply[20] == 0 && reply[21] == 2);
    assert(!memcmp(reply + 28, (uint8_t[]){10, 0, 2, 2}, 4));
    assert(!memcmp(reply + 38, (uint8_t[]){10, 0, 2, 15}, 4));
    transmit(&f, frame, dhcp(&f, frame, 1)); check_dhcp(&f, receive(&f), 2);
    transmit(&f, frame, dhcp(&f, frame, 3)); check_dhcp(&f, receive(&f), 5);
    arp(&f, frame);
    for (unsigned index = 0; index < SKR_VIRTIO_NET_RX_PENDING + 2; ++index) transmit(&f, frame, 42);
    assert(f.net.device.pending_count == SKR_VIRTIO_NET_RX_PENDING && f.net.host_rx_dropped == 2);
    assert(f.net.device.tx_packets == 13 && f.net.device.rx_packets == 3 && !f.net.guest_errors);
    assert(replay_net_service(&f.net, 1));
    reg(&f, 0x070, 0); assert(f.net.device.pending_count == 0);
    replay_net_close(&f.net); replay_net_close(&f.net);
    printf("Real libslirp %s via VirtIO: ARP, DHCP offer/ack, DNS/router options, bounded RX/drop: PASS\n", replay_net_version());
    return 0;
}
