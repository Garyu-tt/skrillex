/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_input.h"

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
    SkrVirtioInput input;
    SkrVirtioMmio transport;
    uint8_t ram[16384];
    SkrVirtioInputEvent feedback;
    SkrVirtioInputStatusResult feedback_result;
    unsigned feedback_calls, feedback_accepted;
    unsigned irq[32], irq_count;
} Fixture;

static SkrVirtioInputStatusResult feedback(void *context, const SkrVirtioInputEvent *event) {
    Fixture *f = context; ++f->feedback_calls;
    if (f->feedback_result != SKR_VIRTIO_INPUT_STATUS_ACCEPTED) return f->feedback_result;
    f->feedback = *event; ++f->feedback_accepted;
    return SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
}

static void irq(void *context, unsigned level) {
    Fixture *f = context;
    assert(f->irq_count < sizeof f->irq / sizeof f->irq[0]);
    f->irq[f->irq_count++] = level;
}

static void init(Fixture *f) {
    memset(f, 0, sizeof *f);
    SkrVirtioInputInfo info = {
        .name = "portable input fixture", .name_size = 22,
        .serial = "fixture-01", .serial_size = 10,
        .bustype = 0x1234, .vendor = 0xabcd, .product = 0x4567, .version = 0x89ab,
        .properties = {.bytes = {2}, .size = 1},
        .abs_valid = UINT64_C(1) | (UINT64_C(1) << 63),
        .abs = {{INT32_MIN, INT32_MAX, 3, 4, 5}}
    };
    info.events[1].size = 128; info.events[1].bytes[127] = 0x80;
    info.events[3].size = 8; info.events[3].bytes[0] = 1; info.events[3].bytes[7] = 0x80;
    info.abs[63] = (SkrVirtioInputAbsInfo){-20, 200, 1, 0, 10};
    assert(skr_virtio_input_init(&f->input, &info, (SkrVirtioInputIo){f, feedback}));
    memset(&info, 0xa5, sizeof info); /* The device retains its copied snapshot. */
    assert(skr_machine_map_ram(&f->machine, RAM_BASE, f->ram, sizeof f->ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_virtio_input_map(&f->transport, &f->machine, MMIO_BASE, &f->input) == SKR_MACHINE_OK);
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
    negotiate(f, 0);
    configure_queue(f, 0);
    reject(f, 0x070, 15); /* Both mandatory queues must be ready. */
    configure_queue(f, 1);
    set(f, 0x070, 15);
}

static unsigned select_config(Fixture *f, unsigned select, unsigned subsel) {
    write_value(f, MMIO_BASE + 0x100, 1, select);
    write_value(f, MMIO_BASE + 0x101, 1, subsel);
    return (unsigned)read_value(f, MMIO_BASE + 0x102, 1);
}
static void expect_event(const uint8_t *bytes, uint16_t type, uint16_t code, int32_t value) {
    const uint8_t expected[] = {(uint8_t)type, (uint8_t)(type >> 8), (uint8_t)code, (uint8_t)(code >> 8),
        (uint8_t)value, (uint8_t)((uint32_t)value >> 8), (uint8_t)((uint32_t)value >> 16), (uint8_t)((uint32_t)value >> 24)};
    assert(!memcmp(bytes, expected, sizeof expected));
}

static void discovery_and_config(void) {
    Fixture f; init(&f);
    assert(reg(&f, 0x000) == UINT32_C(0x74726976));
    assert(reg(&f, 0x004) == 2 && reg(&f, 0x008) == 18);
    assert(reg(&f, 0x010) == 0);
    set(&f, 0x014, 1); assert(reg(&f, 0x010) == 1);
    assert(read_value(&f, MMIO_BASE + 0x100, 4) == 0);
    assert(read_value(&f, MMIO_BASE + 0x104, 4) == 0);
    assert(read_value(&f, MMIO_BASE + 0x180, 4) == 0);
    assert(read_value(&f, MMIO_BASE + 0x184, 4) == 0);
    assert(select_config(&f, 1, 0) == 22);
    const char name[] = "portable input fixture";
    for (unsigned index = 0; index < 22; ++index)
        assert(read_value(&f, MMIO_BASE + 0x108 + index, 1) == (uint8_t)name[index]);
    assert(read_value(&f, MMIO_BASE + 0x108 + 22, 1) == 0);
    assert(select_config(&f, 2, 0) == 10);
    assert(read_value(&f, MMIO_BASE + 0x108, 4) == UINT32_C(0x74786966));
    assert(read_value(&f, MMIO_BASE + 0x10c, 4) == UINT32_C(0x2d657275));
    assert(select_config(&f, 3, 0) == 8);
    assert(read_value(&f, MMIO_BASE + 0x108, 4) == UINT32_C(0xabcd1234));
    assert(read_value(&f, MMIO_BASE + 0x10c, 4) == UINT32_C(0x89ab4567));
    assert(select_config(&f, 0x10, 0) == 1);
    assert(read_value(&f, MMIO_BASE + 0x108, 1) == 2);
    assert(select_config(&f, 0x11, 1) == 128);
    assert(read_value(&f, MMIO_BASE + 0x187, 1) == 0x80);
    /* The selector pair may be written together, or in either byte order. */
    write_value(&f, MMIO_BASE + 0x101, 1, 3);
    write_value(&f, MMIO_BASE + 0x100, 1, 0x11);
    assert(read_value(&f, MMIO_BASE + 0x102, 1) == 8);
    assert(read_value(&f, MMIO_BASE + 0x108, 4) == 1);
    assert(read_value(&f, MMIO_BASE + 0x10c, 4) == UINT32_C(0x80000000));
    write_value(&f, MMIO_BASE + 0x100, 2, 0x0111);
    assert(read_value(&f, MMIO_BASE + 0x102, 1) == 128);
    assert(select_config(&f, 0x12, 0) == 20);
    assert(read_value(&f, MMIO_BASE + 0x108, 4) == UINT32_C(0x80000000));
    assert(read_value(&f, MMIO_BASE + 0x10c, 4) == UINT32_C(0x7fffffff));
    assert(read_value(&f, MMIO_BASE + 0x110, 4) == 3);
    assert(read_value(&f, MMIO_BASE + 0x114, 4) == 4);
    assert(read_value(&f, MMIO_BASE + 0x118, 4) == 5);
    assert(select_config(&f, 0x12, 63) == 20);
    assert(read_value(&f, MMIO_BASE + 0x108, 4) == UINT32_C(0xffffffec));
    assert(read_value(&f, MMIO_BASE + 0x10c, 4) == 200);
    SkrVirtioInput before = f.input;
    const unsigned offsets[] = {0, 2, 8};
    const unsigned widths[] = {4, 1, 4};
    for (unsigned index = 0; index < 3; ++index) {
        assert(skr_machine_write_le(&f.machine, MMIO_BASE + 0x100 + offsets[index],
                                     widths[index], 0) == SKR_MACHINE_DEVICE_FAULT);
        assert(!memcmp(&before, &f.input, sizeof before));
    }
    const unsigned unsupported[][2] = {
        {0, 0}, {1, 1}, {2, 1}, {3, 1}, {0x10, 1}, {0x11, 2},
        {0x11, 32}, {0x12, 1}, {0x12, 64}, {0xff, 0xff}
    };
    for (unsigned index = 0; index < sizeof unsupported / sizeof unsupported[0]; ++index) {
        assert(select_config(&f, unsupported[index][0], unsupported[index][1]) == 0);
        for (unsigned byte = 3; byte < SKR_VIRTIO_INPUT_CONFIG_BYTES; ++byte)
            assert(read_value(&f, MMIO_BASE + 0x100 + byte, 1) == 0);
    }
    uint64_t untouched = UINT64_C(0x123456789abcdef0);
    assert(skr_machine_read_le(&f.machine, MMIO_BASE + 0x188, 4, &untouched) == SKR_MACHINE_DEVICE_FAULT);
    assert(untouched == UINT64_C(0x123456789abcdef0));
    set(&f, 0x030, 2); assert(reg(&f, 0x034) == 0);
    SkrVirtioInputInfo bad = f.input.info; bad.events[0].size = 129;
    before = f.input;
    assert(!skr_virtio_input_init(&f.input, &bad, (SkrVirtioInputIo){0}));
    assert(!memcmp(&before, &f.input, sizeof before));
    assert(skr_virtio_input_map(&f.transport, &f.machine, MMIO_BASE, NULL) == SKR_MACHINE_INVALID_ARGUMENT);
}

/* Discovery strings are length-delimited UTF-8, without an embedded NUL. */
static void discovery_utf8(void) {
    Fixture f; init(&f);
    const SkrVirtioInput before = f.input;
    const struct { uint8_t bytes[4]; uint8_t size; } bad[] = {
        {{0}, 1}, {{0x80}, 1}, {{0xc0, 0x80}, 2}, {{0xc2}, 1},
        {{0xe0, 0x80, 0x80}, 3}, {{0xed, 0xa0, 0x80}, 3},
        {{0xf4, 0x90, 0x80, 0x80}, 4}, {{0xf5, 0x80, 0x80, 0x80}, 4},
        {{0xe2, 0x41, 0x80}, 3}
    };
    for (unsigned which = 0; which < 2; ++which) {
        for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            SkrVirtioInputInfo info = f.input.info;
            uint8_t *bytes = which ? info.serial : info.name;
            memcpy(bytes, bad[i].bytes, bad[i].size);
            if (which) info.serial_size = bad[i].size; else info.name_size = bad[i].size;
            assert(!skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){0}));
            assert(!memcmp(&before, &f.input, sizeof before));
        }
    }
    SkrVirtioInputInfo info = f.input.info;
    const uint8_t valid[] = {0x41, 0xc2, 0xa2, 0xe2, 0x82, 0xac, 0xf4, 0x8f, 0xbf, 0xbf};
    memcpy(info.name, valid, sizeof valid); info.name_size = sizeof valid;
    memset(info.serial, 0xff, sizeof info.serial); info.serial_size = 0;
    assert(skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){0}));
    assert(select_config(&f, 1, 0) == sizeof valid);
    for (unsigned i = 0; i < sizeof valid; ++i)
        assert(read_value(&f, MMIO_BASE + 0x108 + i, 1) == valid[i]);
    assert(select_config(&f, 2, 0) == 0);
}

/* Check complete UTF-8 code points at the last byte of the config union.
 * A failed replacement must keep the previously published identity intact. */
static void discovery_utf8_boundaries(void) {
    Fixture f; init(&f);
    const struct { uint8_t bytes[4]; uint8_t size; } boundaries[] = {
        {{0x7f}, 1}, {{0xc2, 0x80}, 2}, {{0xdf, 0xbf}, 2},
        {{0xe0, 0xa0, 0x80}, 3}, {{0xed, 0x9f, 0xbf}, 3},
        {{0xee, 0x80, 0x80}, 3}, {{0xef, 0xbf, 0xbf}, 3},
        {{0xf0, 0x90, 0x80, 0x80}, 4}, {{0xf4, 0x8f, 0xbf, 0xbf}, 4}
    };
    for (unsigned which = 0; which < 2; ++which) {
        for (unsigned i = 0; i < sizeof boundaries / sizeof boundaries[0]; ++i) {
            SkrVirtioInputInfo info = f.input.info;
            uint8_t *bytes = which ? info.serial : info.name;
            uint8_t *size = which ? &info.serial_size : &info.name_size;
            const unsigned prefix = SKR_VIRTIO_INPUT_DATA_BYTES - boundaries[i].size;
            memset(bytes, 'A', prefix);
            memcpy(bytes + prefix, boundaries[i].bytes, boundaries[i].size);
            *size = SKR_VIRTIO_INPUT_DATA_BYTES;
            assert(skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){0}));
            assert(select_config(&f, which ? 2 : 1, 0) == SKR_VIRTIO_INPUT_DATA_BYTES);
            for (unsigned j = 0; j < SKR_VIRTIO_INPUT_DATA_BYTES; ++j)
                assert(read_value(&f, MMIO_BASE + 0x108 + j, 1) == bytes[j]);
            SkrVirtioInput before = f.input;
            *size = SKR_VIRTIO_INPUT_DATA_BYTES + 1;
            assert(!skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){0}));
            assert(!memcmp(&before, &f.input, sizeof before));
            if (boundaries[i].size > 1) {
                *size = SKR_VIRTIO_INPUT_DATA_BYTES - 1;
                assert(!skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){0}));
                assert(!memcmp(&before, &f.input, sizeof before));
            }
        }
    }
}

/* Every bitmap is length-delimited; padding must never expose stale bytes.
 * Invalid discovery replacement must preserve all previous device state. */
static void discovery_bitmap_boundaries(void) {
    Fixture f; init(&f);
    const unsigned lengths[] = {0, 1, 127, 128};
    for (unsigned slot = 0; slot <= SKR_VIRTIO_INPUT_EVENT_TYPES; ++slot) {
        unsigned select = slot == 0 ? SKR_VIRTIO_INPUT_CFG_PROP_BITS : SKR_VIRTIO_INPUT_CFG_EV_BITS;
        unsigned subsel = slot == 0 ? 0 : slot - 1;
        for (unsigned i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
            SkrVirtioInputInfo info = f.input.info;
            SkrVirtioInputBitmap *bitmap = slot == 0 ? &info.properties : &info.events[slot - 1];
            bitmap->size = (uint8_t)lengths[i];
            for (unsigned j = 0; j < SKR_VIRTIO_INPUT_DATA_BYTES; ++j)
                bitmap->bytes[j] = (uint8_t)(0x80u | (j & 0x7fu));
            assert(skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){&f, feedback}));
            assert(select_config(&f, select, subsel) == lengths[i]);
            for (unsigned j = 0; j < SKR_VIRTIO_INPUT_DATA_BYTES; ++j)
                assert(read_value(&f, MMIO_BASE + 0x108 + j, 1) ==
                       (j < lengths[i] ? bitmap->bytes[j] : 0));
            SkrVirtioInput before = f.input;
            bitmap->size = 129;
            assert(!skr_virtio_input_init(&f.input, &info, (SkrVirtioInputIo){0}));
            assert(!memcmp(&before, &f.input, sizeof before));
        }
    }
}

static void whole_reports_and_scatter(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent report[] = {{1, 30, 1}, {2, 0, -7}, {0x1234, 0xabcd, INT32_MIN}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, report, 4) == SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.input.pending_count == 4);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 1, 3, 1);
    descriptor(&f, 0, 1, RAM_BASE + DATA1, 2, 3, 2);
    descriptor(&f, 0, 2, RAM_BASE + DATA2, 30, 2, 0);
    offer(&f, 0, 1, 0); set(&f, 0x050, 0);
    assert(used(&f, 0) == 1 && read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
    uint8_t first[8]; first[0] = f.ram[DATA0];
    memcpy(first + 1, f.ram + DATA1, 2); memcpy(first + 3, f.ram + DATA2, 5);
    expect_event(first, 1, 30, 1);
    assert(f.ram[DATA0 + 1] == 0xa5 && f.ram[DATA1 + 2] == 0xa5);
    for (unsigned index = 5; index < 30; ++index) assert(f.ram[DATA2 + index] == 0xa5);
    assert(f.input.pending_count == 3 && f.input.events_delivered == 1 && f.input.reports_queued == 1);
    assert(reg(&f, 0x060) == 1 && f.irq_count == 2 && f.irq[1] == 1);
    set(&f, 0x064, 1); assert(reg(&f, 0x060) == 0 && f.irq[2] == 0);
    for (unsigned index = 1; index < 4; ++index) {
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
        offer(&f, 0, (uint16_t)(index + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        expect_event(f.ram + DATA0, report[index].type, report[index].code, report[index].value);
    }
    assert(f.input.pending_count == 0 && f.input.events_delivered == 4 && used(&f, 0) == 4);
    offer(&f, 0, 5, 0);
    SkrVirtioInput before = f.input;
    uint8_t payload[8]; memcpy(payload, f.ram + DATA0, sizeof payload);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 0) == 4);
    assert(!memcmp(&before, &f.input, sizeof before) && !memcmp(payload, f.ram + DATA0, sizeof payload));
    assert(skr_virtio_input_enqueue_report(&f.input, report, 3) == SKR_VIRTIO_INPUT_INVALID);
    const SkrVirtioInputEvent invalid[] = {{0, 0, 0}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, invalid, 2) == SKR_VIRTIO_INPUT_INVALID);
    assert(skr_virtio_input_enqueue_report(&f.input, f.input.pending, 1) == SKR_VIRTIO_INPUT_INVALID);
    assert(!memcmp(&before, &f.input, sizeof before));
}
static void fifo_backpressure_and_reset(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
    for (unsigned index = 0; index < SKR_VIRTIO_INPUT_PENDING_EVENTS / 2; ++index)
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    SkrVirtioInput before = f.input;
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_FULL);
    assert(!memcmp(&before, &f.input, sizeof before));
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    for (unsigned index = 0; index < SKR_VIRTIO_INPUT_PENDING_EVENTS; ++index) {
        offer(&f, 0, (uint16_t)(index + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        const SkrVirtioInputEvent *event = &report[index % 2];
        expect_event(f.ram + DATA0, event->type, event->code, event->value);
    }
    assert(used(&f, 0) == SKR_VIRTIO_INPUT_PENDING_EVENTS);
    assert(f.input.pending_head == 0 && f.input.pending_count == 0);
    assert(f.input.events_delivered == SKR_VIRTIO_INPUT_PENDING_EVENTS);
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(select_config(&f, 1, 0) == 22);
    set(&f, 0x070, 0);
    assert(f.input.pending_head == 0 && f.input.pending_count == 0);
    assert(f.input.select == 0 && f.input.subsel == 0 && f.input.reset_generation == 1);
    assert(f.input.events_delivered == SKR_VIRTIO_INPUT_PENDING_EVENTS);
    assert(reg(&f, 0x060) == 0 && f.irq[f.irq_count - 1] == 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(select_config(&f, 1, 0) == 22);
}

/* Distinct reports cross the physical FIFO boundary without overwriting
 * queued events. An oversized enqueue must be atomic even at wraparound. */
static void fifo_wrap_distinct_reports(void) {
    Fixture f; init(&f); start(&f);
    const unsigned capacity = SKR_VIRTIO_INPUT_PENDING_EVENTS;
    assert(capacity >= 4 && capacity % 2 == 0);
    for (unsigned i = 0; i < capacity / 2; ++i) {
        const SkrVirtioInputEvent report[] = {{1, 30, (int32_t)i}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    }
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    /* Free one slot: a two-event report must not enqueue partially. */
    offer(&f, 0, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 1, 30, 0);
    const SkrVirtioInputEvent fresh[] = {{1, 31, -7}, {0, 0, 0}};
    SkrVirtioInput before = f.input;
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_FULL);
    assert(!memcmp(&before, &f.input, sizeof before));
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 0, 0, 0);
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
    for (unsigned i = 2; i < capacity + 2; ++i) {
        offer(&f, 0, (uint16_t)(i + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        if (i % 2) expect_event(f.ram + DATA0, 0, 0, 0);
        else if (i == capacity) expect_event(f.ram + DATA0, 1, 31, -7);
        else expect_event(f.ram + DATA0, 1, 30, (int32_t)(i / 2));
    }
    assert(f.input.pending_count == 0 && f.input.events_delivered == capacity + 2);
    assert(f.input.reports_queued == capacity / 2 + 1);
    assert(used(&f, 0) == capacity + 2 && skr_virtio_mmio_poll(&f.transport) == 0);
}

static void receive_failure_is_atomic(void) {
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
        if (scenario == 0) descriptor(&f, 0, 0, RAM_BASE + DATA0, 7, 2, 0);
        if (scenario == 1) descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 0, 0);
        if (scenario == 2) {
            assert(skr_machine_map_ram(&f.machine, RAM_ALIAS, f.ram, sizeof f.ram,
                                       SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            descriptor(&f, 0, 0, RAM_BASE + DATA0, 5, 3, 1);
            descriptor(&f, 0, 1, RAM_ALIAS + DATA0 + 2, 6, 2, 0);
        }
        if (scenario == 3) {
            assert(skr_machine_map_ram(&f.machine, RAM_ALIAS, (uint8_t *)&f.input, sizeof f.input,
                                       SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            descriptor(&f, 0, 0, RAM_ALIAS, 8, 2, 0);
        }
        if (scenario == 4) descriptor(&f, 0, 0, RAM_BASE + TX_DESC, 8, 2, 0);
        if (scenario == 5) descriptor(&f, 0, 0, RAM_BASE + sizeof f.ram - 4, 8, 2, 0);
        offer(&f, 0, 1, 0);
        SkrVirtioInput before = f.input;
        uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof f.ram);
        set(&f, 0x050, 0);
        assert(used(&f, 0) == 0 && reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
        assert(!memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(ram_before, f.ram, sizeof f.ram));
    }
}

static void feedback_retry_and_errors(void) {
    Fixture f; init(&f); start(&f);
    const uint8_t wire[] = {0x11, 0, 2, 0, 0, 0, 0, 0x80};
    memcpy(f.ram + DATA0, wire, 3); memcpy(f.ram + DATA1, wire + 3, 5);
    descriptor(&f, 1, 0, RAM_BASE + DATA0, 3, 1, 1);
    descriptor(&f, 1, 1, RAM_BASE + DATA1, 19, 0, 0);
    offer(&f, 1, 1, 0);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    SkrVirtioInput before = f.input;
    uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof f.ram);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 1) == 0);
    assert(f.feedback_calls == 1 && f.feedback_accepted == 0 && reg(&f, 0x060) == 0);
    assert(!memcmp(&before, &f.input, sizeof before) && !memcmp(ram_before, f.ram, sizeof f.ram));
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 1 && used(&f, 1) == 1);
    assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
    assert(f.feedback_calls == 2 && f.feedback_accepted == 1 && f.input.status_events == 1);
    assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == INT32_MIN);
    assert(!memcmp(f.ram + DATA0, wire, 3) && !memcmp(f.ram + DATA1, wire + 3, 5));
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        init(&f); start(&f); memcpy(f.ram + DATA0, wire, sizeof wire);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, scenario == 0 ? 7 : 8, scenario == 1 ? 2 : 0, 0);
        offer(&f, 1, 1, 0); f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ERROR;
        before = f.input; memcpy(ram_before, f.ram, sizeof f.ram);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 1) == 0);
        assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
        assert(f.feedback_calls == (scenario == 2) && f.feedback_accepted == 0);
        assert(!memcmp(&before, &f.input, sizeof before) && !memcmp(ram_before, f.ram, sizeof f.ram));
    }
    init(&f); start(&f); f.input.io = (SkrVirtioInputIo){0};
    memcpy(f.ram + DATA0, wire, sizeof wire);
    descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0); offer(&f, 1, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1 && used(&f, 1) == 1);
    assert(f.feedback_calls == 0 && f.input.status_events == 1);
}

/* An empty eventq must not starve feedback, and a blocked statusq must
 * not prevent input delivery. Both descriptor heads are consumed once. */
static void independent_queue_progress(void) {
    Fixture f; init(&f); start(&f);
    const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    memcpy(f.ram + DATA1, wire, sizeof wire);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 0) == 0 && used(&f, 1) == 1);
    assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
    assert(f.ram[DATA0] == 0xa5);
    descriptor(&f, 1, 1, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 1, 2, 1);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 0) == 1 && used(&f, 1) == 1);
    expect_event(f.ram + DATA0, 1, 30, 1);
    assert(f.input.pending_count == 1 && f.feedback_calls == 2 && f.feedback_accepted == 1);
    descriptor(&f, 0, 1, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 2, 1);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 2 && used(&f, 1) == 2);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(f.input.pending_count == 0 && f.feedback_calls == 3 && f.feedback_accepted == 2);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}
/* Reset must discard an unfinished report and blocked feedback; reusing the
 * transport with freshly initialized rings must not replay either old event. */
static void reset_and_reconfigure(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent old[] = {{1, 30, 1}, {0, 0, 0}};
    const SkrVirtioInputEvent fresh[] = {{1, 31, 1}, {0, 0, 0}};
    const uint8_t stale_feedback[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    const uint8_t new_feedback[] = {0x11, 0, 3, 0, 0, 0, 0, 0};
    memcpy(f.ram + DATA1, stale_feedback, sizeof stale_feedback);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    assert(skr_virtio_input_enqueue_report(&f.input, old, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(f.input.pending_count == 1 && f.feedback_calls == 1 && f.feedback_accepted == 0);
    assert(reg(&f, 0x060) == 1);
    set(&f, 0x070, 0);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(f.input.reset_generation == 1 && !f.input.pending_count && !reg(&f, 0x060));
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
    /* Driver owns ring initialization; leave old payload bytes intact. */
    memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
    start(&f);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
    descriptor(&f, 0, 0, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 0) == 0);
    assert(f.ram[DATA2] == 0xa5);
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, new_feedback, sizeof new_feedback);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 1, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 1 && used(&f, 1) == 1);
    expect_event(f.ram + DATA2, 1, 31, 1);
    assert(f.feedback_calls == 2 && f.feedback_accepted == 1 && f.feedback.code == 3);
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(f.input.pending_count == 0 && f.input.events_delivered == 3 && f.input.status_events == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
}

/* A fatal feedback error must stop both queues until reset, then permit
 * delivery on freshly initialized rings without repeating failed feedback. */
static void reset_after_feedback_fault(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent old[] = {{1, 30, 1}, {0, 0, 0}};
    const SkrVirtioInputEvent fresh[] = {{1, 31, 1}, {0, 0, 0}};
    const uint8_t failed[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    const uint8_t accepted[] = {0x11, 0, 3, 0, 0, 0, 0, 0};
    assert(skr_virtio_input_enqueue_report(&f.input, old, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, failed, sizeof failed);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 1, 1, 0);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ERROR;
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
    assert(used(&f, 1) == 0 && f.feedback_calls == 1 && f.feedback_accepted == 0);
    assert(f.input.pending_count == 2);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    offer(&f, 0, 1, 0);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(used(&f, 0) == 0 && used(&f, 1) == 0 && f.feedback_calls == 1);
    assert(f.ram[DATA0] == 0xa5 && f.input.pending_count == 2);
    set(&f, 0x070, 0);
    assert(!reg(&f, 0x070) && !reg(&f, 0x060) && f.irq[f.irq_count-1] == 0);
    assert(f.input.reset_generation == 1 && f.input.pending_count == 0);
    memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
    start(&f);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    offer(&f, 0, 1, 0);
    memcpy(f.ram + DATA1, accepted, sizeof accepted);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 1, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    expect_event(f.ram + DATA0, 1, 31, 1);
    assert(f.feedback_calls == 2 && f.feedback_accepted == 1 && f.feedback.code == 3);
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 0, 0, 0);
    assert(f.input.pending_count == 0 && f.input.events_delivered == 2 && f.input.status_events == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
}

/* Each split ring controls notification independently. Suppressing a used
 * interrupt never suppresses delivery, and the other queue can still raise it. */
static void per_queue_interrupt_suppression(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
    const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    memcpy(f.ram + DATA1, wire, sizeof wire);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, 1);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, 1);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    unsigned irq_before = f.irq_count;
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 1 && used(&f, 1) == 1);
    expect_event(f.ram + DATA0, 1, 30, 1);
    assert(f.feedback_accepted == 1 && f.input.pending_count == 1);
    assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before);
    /* RX remains suppressed, but a fresh TX event generates an IRQ. */
    write_value(&f, RAM_BASE + TX_AVAIL, 2, 0);
    offer(&f, 0, 2, 0); offer(&f, 1, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    expect_event(f.ram + DATA0, 0, 0, 0);
    assert(used(&f, 0) == 2 && used(&f, 1) == 2);
    assert(f.input.pending_count == 0 && f.feedback_accepted == 2);
    assert(reg(&f, 0x060) == 1 && f.irq_count == irq_before + 1 && f.irq[irq_before] == 1);
    set(&f, 0x064, 1);
    assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before + 2 && f.irq[irq_before+1] == 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
}

/* A valid completion preceding a malformed descriptor in the same poll
 * stays committed. The failed descriptor and other queue remain untouched,
 * and the two interrupt causes can be acknowledged independently. */
static void partial_batch_fault_preserves_completion(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
        descriptor(&f, 0, 1, RAM_BASE + DATA2, 7, 2, 0);
        memcpy(f.ram + DATA1, wire, sizeof wire);
        descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
        write_value(&f, RAM_BASE + RX_AVAIL, 2, suppress);
        offer(&f, 0, 1, 0); offer(&f, 0, 2, 1); offer(&f, 1, 1, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 0) == 1 && used(&f, 1) == 0);
        assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 0);
        assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
        assert(read_value(&f, RAM_BASE + RX_USED + 12, 8) == 0);
        expect_event(f.ram + DATA0, 1, 30, 1);
        for (unsigned i = 0; i < 8; ++i) assert(f.ram[DATA2 + i] == 0xa5);
        assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
        assert(f.input.pending_count == 1 && f.input.events_delivered == 1);
        assert(f.feedback_calls == 0 && f.input.status_events == 0);
        assert(reg(&f, 0x070) == (15 | 64));
        assert(reg(&f, 0x060) == (suppress ? 2u : 3u));
        assert(f.irq_count == 2 && f.irq[1] == 1);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 2 && f.irq_count == 2);
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 0) == 1 && used(&f, 1) == 0 && f.feedback_calls == 0);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
    }
}

/* A completed feedback callback must not repeat when the next head faults. */
static void partial_status_batch_fault(uint16_t initial) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f; init(&f); start(&f);
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        memcpy(f.ram + DATA0, wire, sizeof wire);
        memcpy(f.ram + DATA1, wire, sizeof wire);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
        descriptor(&f, 1, 1, RAM_BASE + DATA1, 7, 0, 0);
        f.transport.queues[1].queue.completed = initial;
        write_value(&f, RAM_BASE + TX_USED + 2, 2, initial);
        write_value(&f, RAM_BASE + TX_AVAIL + 2, 2, initial);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, suppress);
        offer(&f, 1, (uint16_t)(initial + 1), 0); offer(&f, 1, (uint16_t)(initial + 2), 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == (uint16_t)(initial + 1) && used(&f, 0) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + (initial % 8) * 8, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 8 + (initial % 8) * 8, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + ((initial + 1u) % 8) * 8, 8) == 0);
        assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
        assert(f.input.status_events == 1);
        assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
        assert(!memcmp(f.ram + DATA0, wire, sizeof wire));
        assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
        assert(reg(&f, 0x070) == (15 | 64));
        assert(reg(&f, 0x060) == (suppress ? 2u : 3u));
        set(&f, 0x064, 3);
        assert(reg(&f, 0x060) == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.feedback_calls == 1 && used(&f, 1) == (uint16_t)(initial + 1));
        /* A faulted TX ring must not leak the accepted prefix or blocked RX
         * report into the new device generation. */
        const SkrVirtioInputEvent stale[] = {{1, 30, 1}, {0, 0, 0}};
        const SkrVirtioInputEvent fresh[] = {{1, 31, 2}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, stale, 2) == SKR_VIRTIO_INPUT_QUEUED);
        set(&f, 0x070, 0);
        assert(f.input.pending_count == 0 && f.input.reset_generation == 1);
        assert(!reg(&f, 0x060));
        memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
        start(&f);
        descriptor(&f, 0, 0, RAM_BASE + DATA2, 8, 2, 0);
        offer(&f, 0, 1, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && !used(&f, 0));
        assert(f.feedback_calls == 1 && !used(&f, 1));
        assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
        descriptor(&f, 0, 1, RAM_BASE + DATA2 + 8, 8, 2, 0);
        offer(&f, 0, 2, 1);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
        offer(&f, 1, 1, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 3);
        assert(used(&f, 0) == 2 && used(&f, 1) == 1);
        expect_event(f.ram + DATA2, 1, 31, 2);
        expect_event(f.ram + DATA2 + 8, 0, 0, 0);
        assert(f.input.pending_count == 0 && f.input.events_delivered == 2);
        assert(f.feedback_calls == 2 && f.feedback_accepted == 2 && f.input.status_events == 2);
        assert(!memcmp(f.ram + DATA0, wire, sizeof wire));
        assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Backpressure on the second status event must not replay the accepted prefix. */
static SkrVirtioInputStatusResult retry_second(void *context, const SkrVirtioInputEvent *event) {
    Fixture *f = context;
    if (event->value == 2 && f->feedback_result == SKR_VIRTIO_INPUT_STATUS_RETRY) {
        ++f->feedback_calls;
        return SKR_VIRTIO_INPUT_STATUS_RETRY;
    }
    ++f->feedback_calls;
    ++f->feedback_accepted;
    f->feedback = *event;
    return SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
}

static void partial_status_batch_retry(uint16_t initial) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f; init(&f); start(&f);
        f.input.io.status = retry_second;
        f.transport.queues[1].queue.completed = initial;
        write_value(&f, RAM_BASE + TX_USED + 2, 2, initial);
        write_value(&f, RAM_BASE + TX_AVAIL + 2, 2, initial);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
        const uint8_t first[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        const uint8_t second[] = {0x11, 0, 2, 0, 2, 0, 0, 0};
        memcpy(f.ram + DATA0, first, sizeof first);
        memcpy(f.ram + DATA1, second, sizeof second);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
        descriptor(&f, 1, 1, RAM_BASE + DATA1, 8, 0, 0);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, suppress);
        offer(&f, 1, (uint16_t)(initial + 1), 0);
        offer(&f, 1, (uint16_t)(initial + 2), 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == (uint16_t)(initial + 1) && f.feedback_accepted == 1 && f.feedback_calls == 2);
        assert(f.feedback.value == 1 && f.input.status_events == 1);
        assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == (suppress ? 0u : 1u));
        set(&f, 0x064, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 1) == (uint16_t)(initial + 1) && f.feedback_calls == 3 && f.feedback_accepted == 1);
        assert(reg(&f, 0x060) == 0);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == (uint16_t)(initial + 2) && f.feedback_calls == 4 && f.feedback_accepted == 2);
        assert(f.feedback.value == 2 && f.input.status_events == 2);
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + (initial & 7u) * 8, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + ((initial + 1u) & 7u) * 8, 4) == 1);
        assert(reg(&f, 0x060) == (suppress ? 0u : 1u));
        assert(!memcmp(f.ram + DATA0, first, sizeof first));
        assert(!memcmp(f.ram + DATA1, second, sizeof second));
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 4);
    }
}

/* Failed identity replacement while both queues are active must preserve
 * pending events, the installed feedback callback, and guest ring state. */
static void live_invalid_reinit(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent report[] = {{1, 30, -7}, {0, 0, 0}};
    const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, wire, sizeof wire);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    const SkrVirtioInput before = f.input;
    uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof ram_before);
    const unsigned irq_before = f.irq_count;
    for (unsigned scenario = 0; scenario < 5; ++scenario) {
        SkrVirtioInputInfo info = f.input.info;
        if (scenario == 0) info.name_size = 129;
        if (scenario == 1) info.serial[0] = 0;
        if (scenario == 2) info.properties.size = 129;
        if (scenario == 3) info.events[SKR_VIRTIO_INPUT_EVENT_TYPES - 1].size = 129;
        assert(!skr_virtio_input_init(&f.input, scenario == 4 ? NULL : &info,
                                      (SkrVirtioInputIo){0}));
        assert(!memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(ram_before, f.ram, sizeof ram_before));
        assert(f.irq_count == irq_before && !f.feedback_calls);
    }
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 1 && used(&f, 1) == 1);
    expect_event(f.ram + DATA0, 1, 30, -7);
    assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
    assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 0, 0, 0);
    assert(used(&f, 0) == 2 && !f.input.pending_count);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
}

/* A malformed event buffer fences the sibling feedback queue in the same
 * polling pass. Reset discards old work, and the new rings deliver only fresh
 * events and feedback. */
static void reset_after_receive_fault_with_feedback(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent old[] = {{1, 30, 1}, {0, 0, 0}};
    const SkrVirtioInputEvent fresh[] = {{1, 31, -1}, {0, 0, 0}};
    const uint8_t stale[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    const uint8_t current[] = {0x11, 0, 3, 0, 0, 0, 0, 0};
    assert(skr_virtio_input_enqueue_report(&f.input, old, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, stale, sizeof stale);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 7, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
    assert(!used(&f, 0) && !used(&f, 1) && !f.feedback_calls);
    assert(f.input.pending_count == 2 && !memcmp(before, f.ram, sizeof before));
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && !f.feedback_calls);
    set(&f, 0x070, 0);
    assert(!reg(&f, 0x060) && f.input.reset_generation == 1 && !f.input.pending_count);
    memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
    start(&f);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && !f.feedback_calls);
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, current, sizeof current);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    expect_event(f.ram + DATA0, 1, 31, -1);
    assert(used(&f, 0) == 1 && used(&f, 1) == 1);
    assert(f.feedback_calls == 1 && f.feedback_accepted == 1 && f.feedback.code == 3);
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 0, 0, 0);
    assert(!f.input.pending_count && f.input.events_delivered == 2 && f.input.status_events == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
}

/* A complete event prefix does not license a malformed trailing segment.
 * Validate the entire chain before copying input or calling feedback. */
static void trailing_invalid_segment_is_atomic(void) {
    for (unsigned scenario = 0; scenario < 14; ++scenario) {
        unsigned queue = scenario % 2;
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        if (queue) memcpy(f.ram + DATA0, wire, sizeof wire);
        descriptor(&f, queue, 0, RAM_BASE + DATA0, 8, queue ? 1 : 3, 1);
        if (scenario < 2) {
            descriptor(&f, queue, 1, RAM_BASE + DATA1, 1, queue ? 2 : 0, 0);
        } else if (scenario < 4) {
            /* A same-direction span straddling the end of guest RAM. */
            descriptor(&f, queue, 1, RAM_BASE + sizeof f.ram - 1, 2, queue ? 0 : 2, 0);
        } else if (scenario < 6) {
            /* Even unused bytes may not alias either queue's ring. */
            descriptor(&f, queue, 1, RAM_BASE + desc_offset(1 - queue), 1, queue ? 0 : 2, 0);
        } else if (scenario < 8) {
            /* A cycle after a complete event must not commit the prefix. */
            descriptor(&f, queue, 1, RAM_BASE + DATA1, 1, queue ? 1 : 3, 0);
        } else if (scenario < 10) {
            /* NEXT refers past the eight-entry table. */
            descriptor(&f, queue, 1, RAM_BASE + DATA1, 1, queue ? 1 : 3, 8);
        } else if (scenario < 12) {
            /* INDIRECT was not negotiated. */
            descriptor(&f, queue, 1, RAM_BASE + DATA1, 16, 4, 0);
        } else {
            /* Reserved flags remain invalid even after a complete event. */
            descriptor(&f, queue, 1, RAM_BASE + DATA1, 1, (queue ? 0 : 2) | 8, 0);
        }
        offer(&f, queue, 1, 0);
        const SkrVirtioInput before = f.input;
        uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof ram_before);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(!used(&f, 0) && !used(&f, 1));
        assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
        assert(!f.feedback_calls && !memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(ram_before, f.ram, sizeof ram_before));
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && !f.feedback_calls);
    }
}

/* Empty descriptors are legal padding, but cannot consume payload bytes.
 * Check every split of an event with empty head, middle and tail segments. */
static void empty_segments_preserve_wire_bytes(void) {
    for (unsigned queue = 0; queue < 2; ++queue) {
        for (unsigned split = 1; split < 8; ++split) {
            Fixture f; init(&f); start(&f);
            const SkrVirtioInputEvent report[] = {{0x11, 2, 1}, {0, 0, 0}};
            const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
            if (queue) {
                memcpy(f.ram + DATA0, wire, split);
                memcpy(f.ram + DATA1, wire + split, 8 - split);
            } else {
                assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
            }
            const unsigned flags = queue ? 0 : 2;
            descriptor(&f, queue, 0, UINT64_MAX, 0, flags | 1, 1);
            descriptor(&f, queue, 1, RAM_BASE + DATA0, split, flags | 1, 2);
            descriptor(&f, queue, 2, RAM_BASE + DATA2, 0, flags | 1, 3);
            descriptor(&f, queue, 3, RAM_BASE + DATA1, 8 - split, flags | 1, 4);
            descriptor(&f, queue, 4, UINT64_MAX, 0, flags, 0);
            offer(&f, queue, 1, 0);
            assert(skr_virtio_mmio_poll(&f.transport) == 1);
            assert(used(&f, queue) == 1 && !used(&f, 1 - queue));
            assert(read_value(&f, RAM_BASE + used_offset(queue) + 8, 4) == (queue ? 0 : 8));
            assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == 1);
            assert(!memcmp(f.ram + DATA0, wire, split));
            assert(!memcmp(f.ram + DATA1, wire + split, 8 - split));
            assert(f.ram[DATA0 + split] == 0xa5 && f.ram[DATA1 + 8 - split] == 0xa5);
            assert(f.ram[DATA2] == 0xa5);
            if (queue) {
                assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
                assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
            } else {
                assert(f.input.pending_count == 1 && f.input.events_delivered == 1 && !f.feedback_calls);
            }
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(f.feedback_calls == queue);
        }
    }
}

/* Both split rings must survive the 16-bit index rollover. A retry
 * at the boundary must not publish the used entry or skip the head. */
static void input_ring_index_rollover(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent report[] = {{1, 30, -7}, {0, 0, 0}};
    const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, wire, sizeof wire);
    for (unsigned q = 0; q < 2; ++q) {
        f.transport.queues[q].queue.completed = UINT16_MAX;
        write_value(&f, RAM_BASE + avail_offset(q) + 2, 2, UINT16_MAX);
        write_value(&f, RAM_BASE + used_offset(q) + 2, 2, UINT16_MAX);
    }
    descriptor(&f, 0, 3, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 5, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 0, 0, 3); offer(&f, 1, 0, 5);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 0) == 0 && used(&f, 1) == UINT16_MAX);
    assert(read_value(&f, RAM_BASE + RX_USED + 4 + 7 * 8, 4) == 3);
    assert(read_value(&f, RAM_BASE + RX_USED + 8 + 7 * 8, 4) == 8);
    assert(read_value(&f, RAM_BASE + TX_USED + 4 + 7 * 8, 4) == 0);
    expect_event(f.ram + DATA0, 1, 30, -7);
    assert(f.feedback_calls == 1 && !f.feedback_accepted);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    descriptor(&f, 0, 4, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 1, 4);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 1 && used(&f, 1) == 0);
    assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 4);
    assert(read_value(&f, RAM_BASE + TX_USED + 4 + 7 * 8, 4) == 5);
    assert(read_value(&f, RAM_BASE + TX_USED + 8 + 7 * 8, 4) == 0);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(!f.input.pending_count && f.input.events_delivered == 2);
    assert(f.feedback_calls == 2 && f.feedback_accepted == 1 && f.input.status_events == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
}

/* A guest cannot publish more than one ring of outstanding heads,
 * even when avail.idx wraps. Reject before DMA or feedback callbacks. */
static void input_ring_overrun_at_rollover(void) {
    for (unsigned queue = 0; queue < 2; ++queue) {
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, 1}, {0, 0, 0}};
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        memcpy(f.ram + DATA1, wire, sizeof wire);
        descriptor(&f, queue, 3, RAM_BASE + (queue ? DATA1 : DATA0), 8, queue ? 0 : 2, 0);
        f.transport.queues[queue].queue.completed = UINT16_MAX;
        write_value(&f, RAM_BASE + used_offset(queue) + 2, 2, UINT16_MAX);
        write_value(&f, RAM_BASE + avail_offset(queue) + 4 + 7 * 2, 2, 3);
        write_value(&f, RAM_BASE + avail_offset(queue) + 2, 2, 8);
        const SkrVirtioInput before = f.input;
        uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof ram_before);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, queue) == UINT16_MAX && !used(&f, 1 - queue));
        assert(f.transport.queues[queue].queue.completed == UINT16_MAX);
        assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
        assert(!f.feedback_calls && !memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(ram_before, f.ram, sizeof ram_before));
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && !f.feedback_calls);
    }
}

/* Exactly a full ring is legal, including when both indices wrap.
 * Publish distinct events and check used slots in guest publication order. */
static void input_full_ring_at_rollover(unsigned retry) {
    Fixture f; init(&f); start(&f);
    const uint16_t initial = UINT16_MAX - 3;
    for (unsigned q = 0; q < 2; ++q) {
        f.transport.queues[q].queue.completed = initial;
        write_value(&f, RAM_BASE + used_offset(q) + 2, 2, initial);
        write_value(&f, RAM_BASE + avail_offset(q) + 2, 2, initial);
    }
    for (unsigned i = 0; i < 4; ++i) {
        const SkrVirtioInputEvent report[] = {{1, 30, (int32_t)i}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    }
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    for (unsigned i = 0; i < 8; ++i) {
        unsigned head = 7 - i;
        uint16_t next = (uint16_t)(initial + i + 1);
        uint64_t rx = RAM_BASE + DATA0 + 16 * i;
        uint64_t tx = RAM_BASE + DATA1 + 16 * i;
        const uint8_t wire[] = {0x11, 0, 2, 0, (uint8_t)i, 0, 0, 0};
        memcpy(f.ram + DATA1 + 16 * i, wire, sizeof wire);
        descriptor(&f, 0, head, rx, 8, 2, 0);
        descriptor(&f, 1, head, tx, 8, 0, 0);
        offer(&f, 0, next, (uint16_t)head);
        offer(&f, 1, next, (uint16_t)head);
    }
    if (retry) {
        uint8_t tx_used_before[4 + 8 * 8];
        memcpy(tx_used_before, f.ram + TX_USED, sizeof tx_used_before);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
        /* RX drains even though every TX descriptor remains outstanding. */
        assert(skr_virtio_mmio_poll(&f.transport) == 8);
        assert(used(&f, 0) == 4 && used(&f, 1) == initial);
        assert(f.input.events_delivered == 8 && !f.input.pending_count);
        assert(f.feedback_calls == 1 && !f.feedback_accepted && !f.input.status_events);
        assert(!memcmp(tx_used_before, f.ram + TX_USED, sizeof tx_used_before));
        assert(reg(&f, 0x060) == 1);
        set(&f, 0x064, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 1) == initial && f.feedback_calls == 2);
        assert(!memcmp(tx_used_before, f.ram + TX_USED, sizeof tx_used_before));
        assert(!reg(&f, 0x060));
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
        assert(skr_virtio_mmio_poll(&f.transport) == 8);
    } else {
        assert(skr_virtio_mmio_poll(&f.transport) == 16);
    }
    assert(used(&f, 0) == 4 && used(&f, 1) == 4);
    for (unsigned i = 0; i < 8; ++i) {
        unsigned slot = (initial + i) & 7;
        assert(read_value(&f, RAM_BASE + RX_USED + 4 + slot * 8, 4) == 7 - i);
        assert(read_value(&f, RAM_BASE + RX_USED + 8 + slot * 8, 4) == 8);
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + slot * 8, 4) == 7 - i);
        assert(read_value(&f, RAM_BASE + TX_USED + 8 + slot * 8, 4) == 0);
        expect_event(f.ram + DATA0 + 16 * i, i % 2 ? 0 : 1,
                     i % 2 ? 0 : 30, i % 2 ? 0 : (int32_t)(i / 2));
        expect_event(f.ram + DATA1 + 16 * i, 0x11, 2, (int32_t)i);
        for (unsigned j = 8; j < 16; ++j) {
            assert(f.ram[DATA0 + 16 * i + j] == 0xa5);
            assert(f.ram[DATA1 + 16 * i + j] == 0xa5);
        }
    }
    assert(f.input.events_delivered == 8 && !f.input.pending_count);
    assert(f.feedback_calls == 8 + 2 * retry && f.feedback_accepted == 8 && f.input.status_events == 8);
    assert(f.feedback.value == 7);
    assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 8 + 2 * retry);
}

/* A full offered RX ring can wait with no host events. Refill the FIFO
 * incrementally across rollover without consuming unfilled descriptors. */
static void full_rx_ring_waits_for_host_events(void) {
    Fixture f; init(&f); start(&f);
    const uint16_t initial = UINT16_MAX - 1;
    f.transport.queues[0].queue.completed = initial;
    write_value(&f, RAM_BASE + RX_USED + 2, 2, initial);
    write_value(&f, RAM_BASE + RX_AVAIL + 2, 2, initial);
    for (unsigned i = 0; i < 8; ++i) {
        descriptor(&f, 0, 7 - i, RAM_BASE + DATA0 + 16 * i, 8, 2, 0);
        offer(&f, 0, (uint16_t)(initial + i + 1), (uint16_t)(7 - i));
    }
    uint8_t before[sizeof f.ram];
    memcpy(before, f.ram, sizeof before);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(used(&f, 0) == initial && !reg(&f, 0x060));
    assert(!memcmp(before, f.ram, sizeof before));
    for (unsigned batch = 0; batch < 4; ++batch) {
        const SkrVirtioInputEvent report[] = {{1, 30, (int32_t)batch + 1}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        assert(skr_virtio_mmio_poll(&f.transport) == 2);
        assert(used(&f, 0) == (uint16_t)(initial + 2 * (batch + 1)));
        assert(f.input.events_delivered == 2 * (batch + 1) && !f.input.pending_count);
        assert(reg(&f, 0x060) == 1);
        set(&f, 0x064, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && !reg(&f, 0x060));
        for (unsigned i = 0; i < 8; ++i) {
            if (i < 2 * (batch + 1)) {
                const unsigned slot = (initial + i) & 7;
                assert(read_value(&f, RAM_BASE + RX_USED + 4 + 8 * slot, 4) == 7 - i);
                assert(read_value(&f, RAM_BASE + RX_USED + 8 + 8 * slot, 4) == 8);
                expect_event(f.ram + DATA0 + 16 * i, i % 2 ? 0 : 1,
                             i % 2 ? 0 : 30, i % 2 ? 0 : (int32_t)(i / 2 + 1));
            } else {
                const unsigned slot = (initial + i) & 7;
                assert(!memcmp(f.ram + RX_USED + 4 + 8 * slot,
                               before + RX_USED + 4 + 8 * slot, 8));
                assert(!memcmp(f.ram + DATA0 + 16 * i,
                               before + DATA0 + 16 * i, 8));
            }
            assert(!memcmp(f.ram + DATA0 + 16 * i + 8,
                           before + DATA0 + 16 * i + 8, 8));
        }
    }
    assert(!used(&f, 1) && !f.feedback_calls);
}

/* Exercise both circular buffers together: a full host FIFO and a full
 * guest RX ring at index rollover, then refill freed slots and drain in order. */
static void full_fifo_and_rx_ring_wrap(void) {
    Fixture f; init(&f); start(&f);
    const unsigned capacity = SKR_VIRTIO_INPUT_PENDING_EVENTS;
    const uint16_t initial = UINT16_MAX - 3;
    assert(capacity % 8 == 0);
    f.transport.queues[0].queue.completed = initial;
    write_value(&f, RAM_BASE + RX_USED + 2, 2, initial);
    write_value(&f, RAM_BASE + RX_AVAIL + 2, 2, initial);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, 1); /* suppress IRQs */
    for (unsigned i = 0; i < capacity / 2; ++i) {
        const SkrVirtioInputEvent report[] = {{1, 30, (int32_t)i}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    }
    for (unsigned i = 0; i < 8; ++i)
        descriptor(&f, 0, i, RAM_BASE + DATA0 + 16 * i, 8, 2, 0);
    for (unsigned batch = 0; batch <= capacity / 8; ++batch) {
        for (unsigned i = 0; i < 8; ++i)
            offer(&f, 0, (uint16_t)(initial + 8 * batch + i + 1), (uint16_t)i);
        assert(skr_virtio_mmio_poll(&f.transport) == 8);
        assert(used(&f, 0) == (uint16_t)(initial + 8 * (batch + 1)));
        for (unsigned i = 0; i < 8; ++i) {
            unsigned event = 8 * batch + i;
            expect_event(f.ram + DATA0 + 16 * i, event % 2 ? 0 : 1,
                         event % 2 ? 0 : 30, event % 2 ? 0 : (int32_t)(event / 2));
            for (unsigned j = 8; j < 16; ++j)
                assert(f.ram[DATA0 + 16 * i + j] == 0xa5);
        }
        if (batch == 0) {
            /* Eight freed FIFO slots cannot accept a nine-event report.
             * The rejected report must not change pending data or accounting. */
            SkrVirtioInputEvent too_large[9] = {{0, 0, 0}};
            for (unsigned i = 0; i < 8; ++i)
                too_large[i] = (SkrVirtioInputEvent){1, 31, (int32_t)i};
            SkrVirtioInput before = f.input;
            assert(skr_virtio_input_enqueue_report(&f.input, too_large, 9) ==
                   SKR_VIRTIO_INPUT_FULL);
            assert(!memcmp(&before, &f.input, sizeof before));
            for (unsigned i = 0; i < 4; ++i) {
                const SkrVirtioInputEvent fresh[] = {{1, 30, (int32_t)(capacity / 2 + i)}, {0, 0, 0}};
                assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
            }
            assert(f.input.pending_count == capacity);
        }
        assert(!reg(&f, 0x060));
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
    assert(f.input.events_delivered == capacity + 8 && !f.input.pending_count);
    assert(f.input.reports_queued == capacity / 2 + 4);
    assert(!used(&f, 1) && !f.feedback_calls);
}

/* Maximum-sized reports fill a FIFO whose physical start is nonzero,
 * then drain across guest index rollover without changing wire order. */
static void max_report_at_nonzero_fifo_head(void) {
    Fixture f; init(&f); start(&f);
    const unsigned capacity = SKR_VIRTIO_INPUT_PENDING_EVENTS;
    const SkrVirtioInputEvent prefix[] = {{1, 30, -1}, {0, 0, 0}};
    SkrVirtioInputEvent report[SKR_VIRTIO_INPUT_PENDING_EVENTS];
    const unsigned limit = SKR_VIRTIO_INPUT_REPORT_EVENTS;
    assert(capacity % 8 == 0 && capacity % limit == 0);
    assert(skr_virtio_input_enqueue_report(&f.input, prefix, 2) == SKR_VIRTIO_INPUT_QUEUED);
    const uint16_t initial = UINT16_MAX - 3;
    f.transport.queues[0].queue.completed = initial;
    write_value(&f, RAM_BASE + RX_USED + 2, 2, initial);
    write_value(&f, RAM_BASE + RX_AVAIL + 2, 2, initial);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, 1);
    for (unsigned i = 0; i < 8; ++i)
        descriptor(&f, 0, i, RAM_BASE + DATA0 + 16 * i, 8, 2, 0);
    offer(&f, 0, (uint16_t)(initial + 1), 0);
    offer(&f, 0, (uint16_t)(initial + 2), 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    expect_event(f.ram + DATA0, 1, 30, -1);
    expect_event(f.ram + DATA0 + 16, 0, 0, 0);
    assert(f.input.pending_head == 2 && !f.input.pending_count);
    for (unsigned i = 0; i < capacity; ++i)
        report[i] = (i + 1) % limit ? (SkrVirtioInputEvent){1, 31, (int32_t)i}
                                    : (SkrVirtioInputEvent){0, 0, 0};
    for (unsigned offset = 0; offset < capacity; offset += limit)
        assert(skr_virtio_input_enqueue_report(&f.input, report + offset, limit) ==
               SKR_VIRTIO_INPUT_QUEUED);
    assert(f.input.pending_count == capacity);
    for (unsigned offset = 0; offset < capacity; offset += 8) {
        for (unsigned i = 0; i < 8; ++i)
            offer(&f, 0, (uint16_t)(initial + 3 + offset + i), (uint16_t)i);
        assert(skr_virtio_mmio_poll(&f.transport) == 8);
        assert(used(&f, 0) == (uint16_t)(initial + 2 + offset + 8));
        for (unsigned i = 0; i < 8; ++i) {
            const SkrVirtioInputEvent *event = &report[offset + i];
            expect_event(f.ram + DATA0 + 16 * i, event->type, event->code, event->value);
            for (unsigned j = 8; j < 16; ++j)
                assert(f.ram[DATA0 + 16 * i + j] == 0xa5);
        }
        assert(!reg(&f, 0x060));
    }
    assert(f.input.pending_head == 2 && !f.input.pending_count);
    assert(f.input.events_delivered == capacity + 2 && f.input.reports_queued == 1 + capacity / limit);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(!used(&f, 1) && !f.feedback_calls);
}

/* Reset after partial delivery across rollover must discard the entire
 * remaining report and leave a fresh queue free of stale host events. */
static void reset_partial_max_report_at_rollover(void) {
    Fixture f; init(&f); start(&f);
    SkrVirtioInputEvent report[SKR_VIRTIO_INPUT_REPORT_EVENTS];
    const unsigned limit = SKR_VIRTIO_INPUT_REPORT_EVENTS;
    for (unsigned i = 0; i + 1 < limit; ++i)
        report[i] = (SkrVirtioInputEvent){1, 30, (int32_t)i};
    report[limit - 1] = (SkrVirtioInputEvent){0, 0, 0};
    assert(skr_virtio_input_enqueue_report(&f.input, report, limit) ==
           SKR_VIRTIO_INPUT_QUEUED);
    const uint16_t initial = UINT16_MAX;
    f.transport.queues[0].queue.completed = initial;
    write_value(&f, RAM_BASE + RX_USED + 2, 2, initial);
    write_value(&f, RAM_BASE + RX_AVAIL + 2, 2, initial);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    offer(&f, 0, 0, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 1, 30, 0);
    assert(used(&f, 0) == 0 && f.input.pending_count == limit - 1);
    assert(f.input.pending_head == 1 && f.input.events_delivered == 1);
    assert(reg(&f, 0x060) == 1);
    set(&f, 0x070, 0);
    assert(f.input.reset_generation == 1 && !f.input.pending_count);
    assert(f.input.pending_head == 0 && !reg(&f, 0x060));
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
    start(&f);
    descriptor(&f, 0, 0, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(used(&f, 0) == 0 && f.ram[DATA2] == 0xa5);
    const SkrVirtioInputEvent fresh[] = {{1, 31, -7}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) ==
           SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA2, 1, 31, -7);
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(used(&f, 0) == 2 && f.input.events_delivered == 3);
    assert(!f.input.pending_count && !f.feedback_calls);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}


/* A reset after a completed TX prefix at wrap discards the retried suffix. */
static void reset_partial_tx_retry_at_rollover(void) {
    Fixture f; init(&f); start(&f);
    f.input.io.status = retry_second;
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    f.transport.queues[1].queue.completed = UINT16_MAX;
    write_value(&f, RAM_BASE + TX_USED + 2, 2, UINT16_MAX);
    write_value(&f, RAM_BASE + TX_AVAIL + 2, 2, UINT16_MAX);
    const uint8_t first[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    const uint8_t second[] = {0x11, 0, 2, 0, 2, 0, 0, 0};
    const uint8_t fresh[] = {0x11, 0, 3, 0, 3, 0, 0, 0};
    memcpy(f.ram + DATA0, first, sizeof first);
    memcpy(f.ram + DATA1, second, sizeof second);
    descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
    descriptor(&f, 1, 1, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 1, 0, 0);
    offer(&f, 1, 1, 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 1) == 0 && f.feedback_calls == 2 && f.feedback_accepted == 1);
    assert(f.feedback.value == 1 && f.input.status_events == 1);
    assert(reg(&f, 0x060) == 1);
    const SkrVirtioInputEvent stale_report[] = {{1, 30, 1}, {0, 0, 0}};
    const SkrVirtioInputEvent fresh_report[] = {{1, 31, -2}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, stale_report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(f.input.pending_count == 2);
    set(&f, 0x070, 0);
    assert(!reg(&f, 0x060) && f.input.reset_generation == 1);
    assert(!f.input.pending_count);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
    memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
    start(&f);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
    memcpy(f.ram + DATA2, fresh, sizeof fresh);
    descriptor(&f, 1, 0, RAM_BASE + DATA2, 8, 0, 0);
    offer(&f, 1, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 1) == 1 && f.feedback_calls == 3 && f.feedback_accepted == 2);
    assert(f.feedback.code == 3 && f.feedback.value == 3 && f.input.status_events == 2);
    assert(!memcmp(f.ram + DATA0, first, sizeof first));
    assert(!memcmp(f.ram + DATA1, second, sizeof second));
    assert(!memcmp(f.ram + DATA2, fresh, sizeof fresh));
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 3);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 0, 1, RAM_BASE + DATA1, 8, 2, 0);
    offer(&f, 0, 1, 0);
    offer(&f, 0, 2, 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && !used(&f, 0));
    assert(!memcmp(f.ram + DATA0, first, sizeof first));
    assert(!memcmp(f.ram + DATA1, second, sizeof second));
    assert(skr_virtio_input_enqueue_report(&f.input, fresh_report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_mmio_poll(&f.transport) == 2 && used(&f, 0) == 2);
    expect_event(f.ram + DATA0, 1, 31, -2);
    expect_event(f.ram + DATA1, 0, 0, 0);
    assert(!f.input.pending_count && f.feedback_calls == 3);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}

/* A valid RX prefix at index wrap is committed before a short buffer faults. */
static void partial_rx_fault_at_rollover(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, -9}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) ==
               SKR_VIRTIO_INPUT_QUEUED);
        f.transport.queues[0].queue.completed = UINT16_MAX;
        write_value(&f, RAM_BASE + RX_USED + 2, 2, UINT16_MAX);
        write_value(&f, RAM_BASE + RX_AVAIL + 2, 2, UINT16_MAX);
        write_value(&f, RAM_BASE + RX_AVAIL, 2, suppress);
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
        descriptor(&f, 0, 1, RAM_BASE + DATA1, 7, 2, 0);
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        memcpy(f.ram + DATA2, wire, sizeof wire);
        descriptor(&f, 1, 0, RAM_BASE + DATA2, 8, 0, 0);
        offer(&f, 1, 1, 0);
        offer(&f, 0, 0, 0); offer(&f, 0, 1, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 0) == 0 && f.transport.queues[0].queue.completed == 0);
        assert(read_value(&f, RAM_BASE + RX_USED + 4 + 7 * 8, 4) == 0);
        assert(read_value(&f, RAM_BASE + RX_USED + 8 + 7 * 8, 4) == 8);
        assert(read_value(&f, RAM_BASE + RX_USED + 4, 8) == 0);
        expect_event(f.ram + DATA0, 1, 30, -9);
        for (unsigned i = 0; i < 8; ++i) assert(f.ram[DATA1 + i] == 0xa5);
        assert(f.input.pending_count == 1 && f.input.events_delivered == 1);
        assert(reg(&f, 0x070) == (15 | 64));
        assert(reg(&f, 0x060) == (suppress ? 2u : 3u));
        set(&f, 0x064, 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.input.pending_count == 1 && f.input.events_delivered == 1);
        assert(!used(&f, 1) && !f.feedback_calls && !reg(&f, 0x060));
        assert(!memcmp(f.ram + DATA2, wire, sizeof wire));
        set(&f, 0x070, 0);
        assert(f.input.pending_count == 0 && f.input.reset_generation == 1);
        assert(!reg(&f, 0x060));
        memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
        start(&f);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && !f.feedback_calls);
        const SkrVirtioInputEvent fresh[] = {{1, 31, -7}, {0, 0, 0}};
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
        descriptor(&f, 0, 1, RAM_BASE + DATA1, 8, 2, 0);
        offer(&f, 0, 1, 0); offer(&f, 0, 2, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && !used(&f, 0));
        assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
        assert(skr_virtio_mmio_poll(&f.transport) == 2);
        assert(used(&f, 0) == 2 && !used(&f, 1) && !f.feedback_calls);
        expect_event(f.ram + DATA0, 1, 31, -7);
        expect_event(f.ram + DATA1, 0, 0, 0);
        assert(f.input.pending_count == 0 && f.input.events_delivered == 3);
        assert(!memcmp(f.ram + DATA2, wire, sizeof wire));
    }
}

/* Trailing unused RX spans must not overlap the written event or
 * device state through an alternative guest mapping. Adjacent spans
 * remain legal and the excess buffer must remain untouched. */
static void trailing_rx_alias_after_full_event(void) {
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, -7}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) ==
               SKR_VIRTIO_INPUT_QUEUED);
        descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 3, 1);
        if (scenario == 2) {
            assert(skr_machine_map_ram(&f.machine, RAM_ALIAS,
                    (uint8_t *)&f.input, sizeof f.input,
                    SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            descriptor(&f, 0, 1, RAM_ALIAS, 1, 2, 0);
        } else {
            assert(skr_machine_map_ram(&f.machine, RAM_ALIAS, f.ram, sizeof f.ram,
                    SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
            descriptor(&f, 0, 1, RAM_ALIAS + DATA0 + (scenario ? 7 : 8), 1, 2, 0);
        }
        offer(&f, 0, 1, 0);
        const SkrVirtioInput before = f.input;
        uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof ram_before);
        if (scenario) {
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(!used(&f, 0) && reg(&f, 0x070) == (15 | 64));
            assert(reg(&f, 0x060) == 2 && !f.feedback_calls);
            assert(!memcmp(&before, &f.input, sizeof before));
            assert(!memcmp(ram_before, f.ram, sizeof ram_before));
        } else {
            assert(skr_virtio_mmio_poll(&f.transport) == 1 && used(&f, 0) == 1);
            assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == 1);
            expect_event(f.ram + DATA0, 1, 30, -7);
            assert(f.ram[DATA0 + 8] == 0xa5 && f.input.pending_count == 1);
            assert(f.input.events_delivered == 1 && !f.feedback_calls);
        }
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* A device-readable TX chain must not alias either active ring even
 * after the event payload is complete. Adjacent ordinary RAM is legal. */
static void trailing_tx_ring_alias(void) {
    const unsigned tails[] = {DATA0 + 8, TX_DESC, TX_AVAIL, TX_USED,
                              RX_DESC, RX_AVAIL, RX_USED};
    const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    for (unsigned scenario = 0; scenario < sizeof tails / sizeof tails[0]; ++scenario) {
        Fixture f; init(&f); start(&f);
        assert(skr_machine_map_ram(&f.machine, RAM_ALIAS, f.ram, sizeof f.ram,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        memcpy(f.ram + DATA0, wire, sizeof wire);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 1, 1);
        descriptor(&f, 1, 1, RAM_ALIAS + tails[scenario], 1, 0, 0);
        offer(&f, 1, 1, 0);
        const SkrVirtioInput before = f.input;
        uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof ram_before);
        if (scenario) {
            assert(skr_virtio_mmio_poll(&f.transport) == 0);
            assert(!used(&f, 0) && !used(&f, 1));
            assert(reg(&f, 0x070) == (15 | 64) && reg(&f, 0x060) == 2);
            assert(!f.feedback_calls && !memcmp(&before, &f.input, sizeof before));
            assert(!memcmp(ram_before, f.ram, sizeof ram_before));
        } else {
            assert(skr_virtio_mmio_poll(&f.transport) == 1 && used(&f, 1) == 1);
            assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == 1);
            assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
            assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
            assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
            assert(!memcmp(f.ram + DATA0, ram_before + DATA0, sizeof wire + 1));
        }
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.feedback_calls == (scenario == 0));
    }
}

int main(void) {
    trailing_tx_ring_alias();
    trailing_rx_alias_after_full_event();
    partial_rx_fault_at_rollover();
    reset_partial_tx_retry_at_rollover();
    reset_partial_max_report_at_rollover();
    max_report_at_nonzero_fifo_head();
    full_fifo_and_rx_ring_wrap();
    full_rx_ring_waits_for_host_events();
    input_full_ring_at_rollover(0);
    input_full_ring_at_rollover(1);
    input_ring_overrun_at_rollover();
    input_ring_index_rollover();
    empty_segments_preserve_wire_bytes();
    trailing_invalid_segment_is_atomic();
    reset_after_receive_fault_with_feedback();
    live_invalid_reinit();
    discovery_and_config();
    discovery_utf8();
    discovery_utf8_boundaries();
    discovery_bitmap_boundaries();
    whole_reports_and_scatter();
    fifo_backpressure_and_reset();
    fifo_wrap_distinct_reports();
    receive_failure_is_atomic();
    feedback_retry_and_errors();
    independent_queue_progress();
    reset_and_reconfigure();
    reset_after_feedback_fault();
    per_queue_interrupt_suppression();
    partial_batch_fault_preserves_completion();
    partial_status_batch_fault(0);
    partial_status_batch_fault(UINT16_MAX);
    partial_status_batch_retry(0);
    partial_status_batch_retry(UINT16_MAX);
    puts("VirtIO-input configuration, complete-report FIFO, split events, feedback and atomic faults: PASS");
    return 0;
}
