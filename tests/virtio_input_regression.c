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

/* Malformation takes precedence over capacity even when a valid report
 * of the same length would be refused as FULL. */
static void assert_full_fifo_refusals(Fixture *f) {
    const SkrVirtioInputEvent valid[] = {{1, 31, -7}, {0, 0, 0}};
    const SkrVirtioInputEvent bad_terminal[] = {{1, 31, -7}, {0, 1, 0}};
    const SkrVirtioInputEvent early_sync[] = {{0, 0, 0}, {0, 0, 0}};
    SkrVirtioInput before = f->input;
    uint8_t before_ram[sizeof f->ram];
    memcpy(before_ram, f->ram, sizeof f->ram);
    const unsigned before_irq = f->irq_count;
    const SkrVirtioInputEvent *cases[] = {bad_terminal, early_sync, f->input.pending + 2};
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        assert(skr_virtio_input_enqueue_report(&f->input, cases[i], 2)
               == SKR_VIRTIO_INPUT_INVALID);
        assert(!memcmp(&before, &f->input, sizeof before));
        assert(!memcmp(before_ram, f->ram, sizeof f->ram) && f->irq_count == before_irq);
    }
    assert(skr_virtio_input_enqueue_report(&f->input, valid, 2) == SKR_VIRTIO_INPUT_FULL);
    assert(!memcmp(&before, &f->input, sizeof before));
    assert(!memcmp(before_ram, f->ram, sizeof f->ram) && f->irq_count == before_irq);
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
    assert(f.input.pending_count == capacity);
    assert_full_fifo_refusals(&f);
    /* Free one slot: a two-event report must not enqueue partially. */
    offer(&f, 0, 1, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 1, 30, 0);
    assert(f.input.pending_count == capacity - 1);
    assert_full_fifo_refusals(&f);
    const SkrVirtioInputEvent fresh[] = {{1, 31, -7}, {0, 0, 0}};
    SkrVirtioInput before = f.input;
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_FULL);
    assert(!memcmp(&before, &f.input, sizeof before));
    offer(&f, 0, 2, 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, 0, 0, 0);
    /* Invalid reports at the wrap boundary must not consume the two freed slots. */
    const SkrVirtioInputEvent no_sync[] = {{1, 31, -9}, {1, 31, -8}};
    const SkrVirtioInputEvent early_sync[] = {{0, 0, 0}, {0, 0, 0}};
    before = f.input;
    uint8_t before_ram[sizeof f.ram];
    memcpy(before_ram, f.ram, sizeof f.ram);
    const unsigned before_irq = f.irq_count;
    assert(skr_virtio_input_enqueue_report(&f.input, no_sync, 2) == SKR_VIRTIO_INPUT_INVALID);
    assert(!memcmp(&before, &f.input, sizeof before));
    assert(!memcmp(before_ram, f.ram, sizeof f.ram) && f.irq_count == before_irq);
    assert(skr_virtio_input_enqueue_report(&f.input, early_sync, 2) == SKR_VIRTIO_INPUT_INVALID);
    assert(!memcmp(&before, &f.input, sizeof before));
    assert(!memcmp(before_ram, f.ram, sizeof f.ram) && f.irq_count == before_irq);
    /* Reject malformed reports with two free slots, including aliases. */
    const SkrVirtioInputEvent bad_terminal[] = {{1, 31, -9}, {0, 1, 0}};
    const SkrVirtioInputEvent *invalid_reports[] = {NULL, fresh, f.input.pending + 3, bad_terminal};
    const size_t invalid_counts[] = {2, 0, 1, 2};
    for (unsigned i = 0; i < sizeof invalid_counts / sizeof invalid_counts[0]; ++i) {
        assert(skr_virtio_input_enqueue_report(&f.input, invalid_reports[i], invalid_counts[i])
               == SKR_VIRTIO_INPUT_INVALID);
        assert(!memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(before_ram, f.ram, sizeof f.ram) && f.irq_count == before_irq);
    }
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

/* The new three-event report itself straddles the backing-array boundary. */
static void fifo_report_straddles_wrap(void) {
    Fixture f; init(&f); start(&f);
    const unsigned capacity = SKR_VIRTIO_INPUT_PENDING_EVENTS;
    assert(capacity >= 4 && capacity % 2 == 0);
    for (unsigned i = 0; i < capacity / 2 - 1; ++i) {
        const SkrVirtioInputEvent report[] = {{1, 30, (int32_t)i}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    }
    const SkrVirtioInputEvent sync[] = {{0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, sync, 1) == SKR_VIRTIO_INPUT_QUEUED);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    for (unsigned i = 0; i < 2; ++i) {
        offer(&f, 0, (uint16_t)(i + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        expect_event(f.ram + DATA0, i ? 0 : 1, i ? 0 : 30, 0);
    }
    assert(f.input.pending_count == capacity - 3);
    assert((f.input.pending_head + f.input.pending_count) % capacity == capacity - 1);
    const SkrVirtioInputEvent fresh[] = {{1, 31, -7}, {1, 32, 9}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 3) == SKR_VIRTIO_INPUT_QUEUED);
    for (unsigned i = 2; i < capacity + 2; ++i) {
        offer(&f, 0, (uint16_t)(i + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        if (i == capacity - 1) expect_event(f.ram + DATA0, 1, 31, -7);
        else if (i == capacity) expect_event(f.ram + DATA0, 1, 32, 9);
        else if (i == capacity + 1 || i == capacity - 2 || i % 2)
            expect_event(f.ram + DATA0, 0, 0, 0);
        else expect_event(f.ram + DATA0, 1, 30, (int32_t)(i / 2));
    }
    assert(f.input.pending_count == 0 && f.input.events_delivered == capacity + 2);
    assert(f.input.reports_queued == capacity / 2 + 1);
    assert(used(&f, 0) == capacity + 2 && skr_virtio_mmio_poll(&f.transport) == 0);
}

/* Maximum legal report crosses wrap from a nonzero empty-ring head. */
static void fifo_max_report_at_wrap(void) {
    Fixture f; init(&f); start(&f);
    const unsigned capacity = SKR_VIRTIO_INPUT_PENDING_EVENTS;
    const unsigned maximum = SKR_VIRTIO_INPUT_REPORT_EVENTS;
    assert(capacity >= maximum && maximum >= 2 && capacity % 2 == 0);
    const SkrVirtioInputEvent pair[] = {{1, 30, 7}, {0, 0, 0}};
    const SkrVirtioInputEvent sync[] = {{0, 0, 0}};
    for (unsigned i = 0; i < capacity / 2 - 1; ++i)
        assert(skr_virtio_input_enqueue_report(&f.input, pair, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_input_enqueue_report(&f.input, sync, 1) == SKR_VIRTIO_INPUT_QUEUED);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    for (unsigned i = 0; i < capacity - 1; ++i) {
        offer(&f, 0, (uint16_t)(i + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        const SkrVirtioInputEvent *event = i == capacity - 2 ? sync : &pair[i % 2];
        expect_event(f.ram + DATA0, event->type, event->code, event->value);
    }
    assert(f.input.pending_head == capacity - 1 && f.input.pending_count == 0);
    SkrVirtioInputEvent report[SKR_VIRTIO_INPUT_REPORT_EVENTS + 1u];
    for (unsigned i = 0; i < maximum; ++i)
        report[i] = (SkrVirtioInputEvent){1, 31, -(int32_t)i};
    report[maximum] = sync[0];
    SkrVirtioInput before = f.input;
    uint8_t before_ram[sizeof f.ram]; memcpy(before_ram, f.ram, sizeof f.ram);
    const unsigned before_irq = f.irq_count;
    /* Valid SYN placement, but one event beyond the report-size bound. */
    assert(skr_virtio_input_enqueue_report(&f.input, report, maximum + 1u)
           == SKR_VIRTIO_INPUT_INVALID);
    assert(!memcmp(&before, &f.input, sizeof before));
    assert(!memcmp(before_ram, f.ram, sizeof f.ram) && f.irq_count == before_irq);
    report[maximum - 1u] = sync[0];
    assert(skr_virtio_input_enqueue_report(&f.input, report, maximum) == SKR_VIRTIO_INPUT_QUEUED);
    assert(f.input.pending_count == maximum && f.input.reports_queued == capacity / 2 + 1);
    for (unsigned i = 0; i < maximum; ++i) {
        offer(&f, 0, (uint16_t)(capacity + i), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        expect_event(f.ram + DATA0, report[i].type, report[i].code, report[i].value);
    }
    assert(f.input.pending_count == 0 && f.input.pending_head == maximum - 1u);
    assert(f.input.events_delivered == capacity - 1u + maximum);
    assert(used(&f, 0) == capacity - 1u + maximum && skr_virtio_mmio_poll(&f.transport) == 0);
}

/* Maximum report is one slot short at a physical wrap, then fits exactly. */
static void fifo_max_report_backpressure_at_wrap(void) {
    Fixture f; init(&f); start(&f);
    const unsigned capacity = SKR_VIRTIO_INPUT_PENDING_EVENTS;
    const unsigned maximum = SKR_VIRTIO_INPUT_REPORT_EVENTS;
    assert(capacity > maximum && maximum >= 2 && capacity % 2 == 0);
    const SkrVirtioInputEvent sync = {0, 0, 0};
    for (unsigned i = 0; i < capacity / 2 - 1; ++i) {
        const SkrVirtioInputEvent pair[] = {{1, 30, (int32_t)i}, {0, 0, 0}};
        assert(skr_virtio_input_enqueue_report(&f.input, pair, 2) == SKR_VIRTIO_INPUT_QUEUED);
    }
    assert(skr_virtio_input_enqueue_report(&f.input, &sync, 1) == SKR_VIRTIO_INPUT_QUEUED);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    for (unsigned i = 0; i < maximum - 2; ++i) {
        offer(&f, 0, (uint16_t)(i + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        expect_event(f.ram + DATA0, i % 2 ? 0 : 1, i % 2 ? 0 : 30,
                     i % 2 ? 0 : (int32_t)(i / 2));
    }
    assert(f.input.pending_count == capacity - maximum + 1);
    assert((f.input.pending_head + f.input.pending_count) % capacity == capacity - 1);
    SkrVirtioInputEvent report[SKR_VIRTIO_INPUT_REPORT_EVENTS];
    for (unsigned i = 0; i < maximum - 1; ++i)
        report[i] = (SkrVirtioInputEvent){1, 31, -(int32_t)i - 1};
    report[maximum - 1] = sync;
    SkrVirtioInput before = f.input;
    uint8_t before_ram[sizeof f.ram]; memcpy(before_ram, f.ram, sizeof f.ram);
    const unsigned before_irq = f.irq_count;
    assert(skr_virtio_input_enqueue_report(&f.input, report, maximum) == SKR_VIRTIO_INPUT_FULL);
    assert(!memcmp(&before, &f.input, sizeof before));
    assert(!memcmp(before_ram, f.ram, sizeof f.ram) && f.irq_count == before_irq);
    unsigned i = maximum - 2;
    offer(&f, 0, (uint16_t)(i + 1), 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA0, i % 2 ? 0 : 1, i % 2 ? 0 : 30,
                 i % 2 ? 0 : (int32_t)(i / 2));
    assert(f.input.pending_count == capacity - maximum);
    assert(skr_virtio_input_enqueue_report(&f.input, report, maximum) == SKR_VIRTIO_INPUT_QUEUED);
    assert(f.input.pending_count == capacity);
    for (++i; i < capacity - 1 + maximum; ++i) {
        offer(&f, 0, (uint16_t)(i + 1), 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        if (i >= capacity - 1) {
            const SkrVirtioInputEvent *e = &report[i - (capacity - 1)];
            expect_event(f.ram + DATA0, e->type, e->code, e->value);
        } else if (i == capacity - 2 || i % 2) {
            expect_event(f.ram + DATA0, 0, 0, 0);
        } else {
            expect_event(f.ram + DATA0, 1, 30, (int32_t)(i / 2));
        }
    }
    assert(f.input.pending_count == 0 && f.input.pending_head == maximum - 1);
    assert(f.input.reports_queued == capacity / 2 + 1);
    assert(f.input.events_delivered == capacity - 1 + maximum);
    assert(used(&f, 0) == capacity - 1 + maximum && skr_virtio_mmio_poll(&f.transport) == 0);
}

/* Drive the actual guest RX index to rollover, without seeding device state. */
static void input_guest_index_rollover(void) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent sync = {0, 0, 0};
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, 1);
    const unsigned irq_before = f.irq_count;
    for (uint32_t i = 1; i < UINT16_MAX; ++i) {
        assert(skr_virtio_input_enqueue_report(&f.input, &sync, 1) == SKR_VIRTIO_INPUT_QUEUED);
        offer(&f, 0, (uint16_t)i, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 0) == i);
    }
    assert(f.input.pending_count == 0 && f.irq_count == irq_before);
    const SkrVirtioInputEvent report[] = {{1, 30, -17}, {1, 31, 42}, {0, 0, 0}};
    assert(skr_virtio_input_enqueue_report(&f.input, report, 3) == SKR_VIRTIO_INPUT_QUEUED);
    for (unsigned i = 0; i < 3; ++i) {
        SkrVirtioInput before = f.input;
        uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof f.ram);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(!memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(ram_before, f.ram, sizeof f.ram));
        const uint16_t next = (uint16_t)(UINT16_MAX + i);
        offer(&f, 0, next, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        expect_event(f.ram + DATA0, report[i].type, report[i].code, report[i].value);
        assert(used(&f, 0) == next);
        const unsigned slot = (next - 1u) & 7u;
        assert(read_value(&f, RAM_BASE + RX_USED + 4 + 8u * slot, 4) == 0);
        assert(read_value(&f, RAM_BASE + RX_USED + 8 + 8u * slot, 4) == 8);
        assert(f.input.pending_count == 2u - i);
        assert(f.irq_count == irq_before && reg(&f, 0x060) == 0);
    }
    assert(f.input.events_delivered == UINT32_C(65537));
    assert(used(&f, 1) == 0 && f.feedback_calls == 0);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
}

/* Exercise real TX index rollover, including a retry at the wrap itself. */
static void status_guest_index_rollover(unsigned enable_irq) {
    Fixture f; init(&f); start(&f);
    const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    memcpy(f.ram + DATA1, wire, sizeof wire);
    descriptor(&f, 1, 3, RAM_BASE + DATA1, 8, 0, 0);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, 1);
    const unsigned irq_before = f.irq_count;
    for (uint32_t i = 1; i <= UINT16_MAX; ++i) {
        offer(&f, 1, (uint16_t)i, 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == i && f.input.status_events == i);
        const unsigned slot = (i - 1u) & 7u;
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + 8u * slot, 4) == 3);
        assert(read_value(&f, RAM_BASE + TX_USED + 8 + 8u * slot, 4) == 0);
        assert(f.irq_count == irq_before && reg(&f, 0x060) == 0);
    }
    assert(f.feedback_calls == UINT16_MAX && f.feedback_accepted == UINT16_MAX);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, enable_irq ? 0 : 1);
    offer(&f, 1, 0, 3);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    SkrVirtioInput before = f.input;
    uint8_t ram_before[sizeof f.ram]; memcpy(ram_before, f.ram, sizeof f.ram);
    for (unsigned i = 0; i < 2; ++i) {
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(!memcmp(&before, &f.input, sizeof before));
        assert(!memcmp(ram_before, f.ram, sizeof f.ram));
        assert(f.feedback_calls == UINT32_C(65536) + i);
        assert(f.feedback_accepted == UINT16_MAX);
        assert(f.irq_count == irq_before && reg(&f, 0x060) == 0);
    }
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    for (unsigned i = 0; i < 2; ++i) {
        if (i) offer(&f, 1, 1, 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == i);
        const unsigned slot = (i - 1u) & 7u;
        assert(read_value(&f, RAM_BASE + TX_USED + 4 + 8u * slot, 4) == 3);
        assert(read_value(&f, RAM_BASE + TX_USED + 8 + 8u * slot, 4) == 0);
        assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
        assert(f.feedback_accepted == UINT32_C(65536) + i);
        assert(f.input.status_events == UINT32_C(65536) + i);
        assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
        assert(reg(&f, 0x060) == enable_irq);
        assert(f.irq_count == irq_before + enable_irq * (2u * i + 1u));
        if (enable_irq) assert(f.irq[f.irq_count - 1] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(reg(&f, 0x060) == enable_irq);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0);
        assert(f.irq_count == irq_before + enable_irq * (2u * i + 2u));
        if (enable_irq) assert(f.irq[f.irq_count - 1] == 0);
        set(&f, 0x064, 1);
        assert(f.irq_count == irq_before + enable_irq * (2u * i + 2u));
    }
    assert(f.feedback_calls == UINT32_C(65539));
    assert(used(&f, 0) == 0 && f.input.events_delivered == 0);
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
    /* With neither queue able to complete, polling must not publish a
     * used element, modify guest memory or spuriously change IRQ level. */
    uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
    const unsigned irq_before = f.irq_count;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 0) == 1 && used(&f, 1) == 1);
        assert(f.input.pending_count == 1 && f.input.events_delivered == 1);
        assert(f.feedback_calls == 3 + attempt && f.feedback_accepted == 1);
        assert(f.irq_count == irq_before);
        assert(!memcmp(before, f.ram, sizeof before));
    }
    descriptor(&f, 0, 1, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 2, 1);
    /* RX completes the report while TX is still blocked. */
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 0) == 2 && used(&f, 1) == 1);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(f.input.pending_count == 0 && f.input.events_delivered == 2);
    assert(f.feedback_calls == 6 && f.feedback_accepted == 1);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 0) == 2 && used(&f, 1) == 2);
    assert(f.feedback_calls == 7 && f.feedback_accepted == 2);
    assert(f.input.status_events == 2 && f.input.events_delivered == 2);
    assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(f.feedback_calls == 7 && f.irq_count == irq_before);
}
/* Complement RX-first recovery: a blocked event queue must not prevent
 * status feedback from recovering and acknowledging its own completion. */
static void independent_feedback_first_recovery_policy(unsigned blocked_policy,
                                                       unsigned policy, unsigned final_policy,
                                                       unsigned defer_ack) {
    const unsigned rx_irq = !(final_policy & 1u), tx_irq = !(policy & 2u);
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent report[] = {{1, 31, 1}, {0, 0, 0}};
    const uint8_t wire[] = {0x11, 0, 3, 0, 1, 0, 0, 0};
    memcpy(f.ram + DATA1, wire, sizeof wire);
    descriptor(&f, 1, 3, RAM_BASE + DATA1, 8, 0, 0);
    offer(&f, 1, 1, 3);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
    uint8_t before[sizeof f.ram];
    write_value(&f, RAM_BASE + RX_AVAIL, 2, blocked_policy & 1u);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, (blocked_policy >> 1) & 1u);
    memcpy(before, f.ram, sizeof before);
    const unsigned irq_before = f.irq_count;
    for (unsigned i = 0; i < 3; ++i) {
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 0) == 0 && used(&f, 1) == 0);
        assert(f.input.pending_count == 2 && f.input.events_delivered == 0);
        assert(f.feedback_calls == i + 1 && f.feedback_accepted == 0);
        assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before);
        /* An ACK when both queues are blocked cannot manufacture a cause
         * or alter ring ownership, even when feedback is retried. */
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(f.feedback_calls == i + 1 && f.input.pending_count == 2);
    }
    /* A retry is not a completion: sample the current driver flags when
     * each queue actually publishes its used entry. */
    write_value(&f, RAM_BASE + RX_AVAIL, 2, policy & 1u);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, !tx_irq);
    assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(used(&f, 0) == 0 && used(&f, 1) == 1);
    assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 3);
    assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
    assert(f.feedback_calls == 4 && f.feedback_accepted == 1 && f.input.status_events == 1);
    assert(f.feedback.type == 0x11 && f.feedback.code == 3 && f.feedback.value == 1);
    assert(f.input.pending_count == 2 && f.input.events_delivered == 0);
    assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
    assert(f.ram[DATA0] == 0xa5 && f.ram[DATA2] == 0xa5);
    assert(reg(&f, 0x060) == tx_irq && f.irq_count == irq_before + tx_irq);
    if (tx_irq) assert(f.irq[irq_before] == 1);
    /* An unrelated config ACK must not consume a used-ring cause. */
    set(&f, 0x064, 2);
    assert(reg(&f, 0x060) == tx_irq && f.irq_count == irq_before + tx_irq);
    if (!defer_ack) {
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before + 2 * tx_irq);
    }
    const unsigned pending = defer_ack && tx_irq;
    const unsigned edges = tx_irq * (defer_ack ? 1u : 2u);
    /* Changing flags after TX completion cannot retroactively cancel or
     * create its pending IRQ; RX must sample its own later policy. */
    write_value(&f, RAM_BASE + RX_AVAIL, 2, final_policy & 1u);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, (final_policy >> 1) & 1u);
    memcpy(before, f.ram, sizeof before);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(reg(&f, 0x060) == pending && f.irq_count == irq_before + edges);
    assert(used(&f, 0) == 0 && used(&f, 1) == 1);
    assert(f.feedback_calls == 4 && !memcmp(before, f.ram, sizeof before));
    set(&f, 0x064, 2);
    assert(reg(&f, 0x060) == pending && f.irq_count == irq_before + edges);
    assert(!memcmp(before, f.ram, sizeof before) && f.feedback_calls == 4);
    descriptor(&f, 0, 5, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 0, 6, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 1, 5); offer(&f, 0, 2, 6);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 2 && used(&f, 1) == 1);
    assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 5);
    assert(read_value(&f, RAM_BASE + RX_USED + 12, 4) == 6);
    assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
    assert(read_value(&f, RAM_BASE + RX_USED + 16, 4) == 8);
    expect_event(f.ram + DATA0, 1, 31, 1);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(f.input.pending_count == 0 && f.input.events_delivered == 2);
    const unsigned active = pending || rx_irq;
    const unsigned expected_edges = edges + (!pending && rx_irq);
    assert(reg(&f, 0x060) == active && f.irq_count == irq_before + expected_edges);
    set(&f, 0x064, 2);
    assert(reg(&f, 0x060) == active && f.irq_count == irq_before + expected_edges);
    set(&f, 0x064, 1);
    assert(reg(&f, 0x060) == 0 && f.irq_count == irq_before + expected_edges + active);
    if (active) assert(f.irq[f.irq_count - 1] == 0);
    memcpy(before, f.ram, sizeof before);
    assert(skr_virtio_mmio_poll(&f.transport) == 0);
    assert(f.feedback_calls == 4 && f.input.status_events == 1);
    assert(f.irq_count == irq_before + expected_edges + active && !memcmp(before, f.ram, sizeof before));
}
static void independent_feedback_first_recovery(void) {
    for (unsigned blocked = 0; blocked < 4; ++blocked)
        for (unsigned policy = 0; policy < 4; ++policy)
            for (unsigned final_policy = 0; final_policy < 4; ++final_policy)
                for (unsigned defer_ack = 0; defer_ack < 2; ++defer_ack)
                    independent_feedback_first_recovery_policy(blocked, policy,
                                                               final_policy, defer_ack);
}

/* A single report can span two polls with different notification flags. */
static void split_report_irq_policy(void) {
    for (unsigned first = 0; first < 2; ++first)
        for (unsigned second = 0; second < 2; ++second)
            for (unsigned defer_ack = 0; defer_ack < 2; ++defer_ack)
              for (unsigned ack_mask = 1; ack_mask <= 3; ack_mask += 2) {
                Fixture f; init(&f); start(&f);
                const SkrVirtioInputEvent report[] = {{1, 31, 1}, {0, 0, 0}};
                assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
                const unsigned base = f.irq_count;
                write_value(&f, RAM_BASE + RX_AVAIL, 2, !first);
                descriptor(&f, 0, 5, RAM_BASE + DATA0, 8, 2, 0);
                offer(&f, 0, 1, 5);
                assert(skr_virtio_mmio_poll(&f.transport) == 1);
                assert(used(&f, 0) == 1 && f.input.pending_count == 1);
                assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 5);
                assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
                expect_event(f.ram + DATA0, 1, 31, 1);
                assert(reg(&f, 0x060) == first && f.irq_count == base + first);
                if (first) assert(f.irq[base] == 1);
                set(&f, 0x064, 2);
                assert(reg(&f, 0x060) == first && f.irq_count == base + first);
                if (!defer_ack) {
                    uint8_t prefix_ram[sizeof f.ram];
                    memcpy(prefix_ram, f.ram, sizeof prefix_ram);
                    set(&f, 0x064, ack_mask);
                    assert(reg(&f, 0x060) == 0 && f.irq_count == base + first * 2);
                    if (first) assert(f.irq[base + 1] == 0);
                    assert(!memcmp(prefix_ram, f.ram, sizeof prefix_ram));
                    set(&f, 0x064, ack_mask);
                    assert(reg(&f, 0x060) == 0 && f.irq_count == base + first * 2);
                    assert(!memcmp(prefix_ram, f.ram, sizeof prefix_ram));
                }
                const unsigned pending = first && defer_ack;
                const unsigned edges = first * (defer_ack ? 1u : 2u);
                write_value(&f, RAM_BASE + RX_AVAIL, 2, !second);
                uint8_t before[sizeof f.ram];
                memcpy(before, f.ram, sizeof before);
                assert(skr_virtio_mmio_poll(&f.transport) == 0);
                assert(reg(&f, 0x060) == pending && f.irq_count == base + edges);
                assert(!memcmp(before, f.ram, sizeof before));
                set(&f, 0x064, 2);
                assert(reg(&f, 0x060) == pending && f.irq_count == base + edges);
                assert(!memcmp(before, f.ram, sizeof before));
                /* Zero ACK must not consume an interrupt while a report waits. */
                set(&f, 0x064, 0);
                assert(reg(&f, 0x060) == pending && f.irq_count == base + edges);
                assert(!memcmp(before, f.ram, sizeof before));
                assert(used(&f, 0) == 1 && f.input.pending_count == 1);
                descriptor(&f, 0, 6, RAM_BASE + DATA2, 8, 2, 0);
                offer(&f, 0, 2, 6);
                assert(skr_virtio_mmio_poll(&f.transport) == 1);
                assert(used(&f, 0) == 2 && f.input.pending_count == 0);
                assert(read_value(&f, RAM_BASE + RX_USED + 12, 4) == 6);
                assert(read_value(&f, RAM_BASE + RX_USED + 16, 4) == 8);
                expect_event(f.ram + DATA0, 1, 31, 1);
                expect_event(f.ram + DATA2, 0, 0, 0);
                assert(f.input.events_delivered == 2 && f.feedback_calls == 0);
                const unsigned active = pending || second;
                const unsigned total = edges + (!pending && second);
                assert(reg(&f, 0x060) == active && f.irq_count == base + total);
                if (!pending && second) assert(f.irq[base + edges] == 1);
                memcpy(before, f.ram, sizeof before);
                set(&f, 0x064, 2);
                assert(reg(&f, 0x060) == active && f.irq_count == base + total);
                assert(!memcmp(before, f.ram, sizeof before));
                set(&f, 0x064, 0);
                assert(reg(&f, 0x060) == active && f.irq_count == base + total);
                assert(!memcmp(before, f.ram, sizeof before));
                set(&f, 0x064, ack_mask);
                assert(!memcmp(before, f.ram, sizeof before));
                assert(reg(&f, 0x060) == 0 && f.irq_count == base + total + active);
                if (active) assert(f.irq[f.irq_count - 1] == 0);
                memcpy(before, f.ram, sizeof before);
                /* Repeated ACKs of either valid mask must be idempotent. */
                set(&f, 0x064, ack_mask);
                assert(reg(&f, 0x060) == 0 && f.irq_count == base + total + active);
                assert(!memcmp(before, f.ram, sizeof before));
                assert(skr_virtio_mmio_poll(&f.transport) == 0);
                assert(f.irq_count == base + total + active && !memcmp(before, f.ram, sizeof before));
            }
}

/* Reset must discard an unfinished report and blocked feedback; reusing the
 * transport with freshly initialized rings must not replay either old event. */
static void reset_and_reconfigure_policy(unsigned suppress, unsigned ack_before_reset,
                                         unsigned fresh_rx, unsigned fresh_tx) {
    Fixture f; init(&f); start(&f);
    const SkrVirtioInputEvent old[] = {{1, 30, 1}, {0, 0, 0}};
    const SkrVirtioInputEvent fresh[] = {{1, 31, 1}, {0, 0, 0}};
    const uint8_t stale_feedback[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
    const uint8_t new_feedback[] = {0x11, 0, 3, 0, 0, 0, 0, 0};
    memcpy(f.ram + DATA1, stale_feedback, sizeof stale_feedback);
    descriptor(&f, 0, 0, RAM_BASE + DATA0, 8, 2, 0);
    descriptor(&f, 1, 0, RAM_BASE + DATA1, 8, 0, 0);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, suppress);
    offer(&f, 0, 1, 0); offer(&f, 1, 1, 0);
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
    assert(skr_virtio_input_enqueue_report(&f.input, old, 2) == SKR_VIRTIO_INPUT_QUEUED);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    assert(f.input.pending_count == 1 && f.feedback_calls == 1 && f.feedback_accepted == 0);
    assert(reg(&f, 0x060) == !suppress);
    if (ack_before_reset) {
        const unsigned before_ack = f.irq_count;
        uint8_t old_ram[sizeof f.ram];
        memcpy(old_ram, f.ram, sizeof old_ram);
        set(&f, 0x064, 1);
        assert(!reg(&f, 0x060) && f.irq_count == before_ack + !suppress);
        if (!suppress) assert(f.irq[f.irq_count - 1] == 0);
        assert(!memcmp(old_ram, f.ram, sizeof old_ram));
    }
    const unsigned pending_irq = !suppress && !ack_before_reset;
    assert(reg(&f, 0x060) == pending_irq);
    const unsigned before_reset = f.irq_count;
    if (pending_irq) assert(before_reset > 0 && f.irq[before_reset - 1] == 1);
    uint8_t before_reset_ram[sizeof f.ram];
    memcpy(before_reset_ram, f.ram, sizeof f.ram);
    set(&f, 0x070, 0);
    assert(f.irq_count == before_reset + pending_irq);
    if (pending_irq) assert(f.irq[before_reset] == 0);
    assert(!memcmp(before_reset_ram, f.ram, sizeof f.ram));
    set(&f, 0x064, 1);
    set(&f, 0x064, 1);
    assert(f.irq_count == before_reset + pending_irq);
    assert(!memcmp(before_reset_ram, f.ram, sizeof f.ram));
    f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
    assert(f.input.reset_generation == 1 && !f.input.pending_count && !reg(&f, 0x060));
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
    /* Driver owns ring initialization; leave old payload bytes intact. */
    memset(f.ram + RX_DESC, 0, DATA0 - RX_DESC);
    start(&f);
    assert(!reg(&f, 0x060) && f.irq_count == before_reset + pending_irq);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
    descriptor(&f, 0, 5, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 1, 5);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && used(&f, 0) == 0);
    assert(f.ram[DATA2] == 0xa5);
    assert(skr_virtio_input_enqueue_report(&f.input, fresh, 2) == SKR_VIRTIO_INPUT_QUEUED);
    memcpy(f.ram + DATA1, new_feedback, sizeof new_feedback);
    descriptor(&f, 1, 3, RAM_BASE + DATA1, 8, 0, 0);
    write_value(&f, RAM_BASE + RX_AVAIL, 2, fresh_rx);
    write_value(&f, RAM_BASE + TX_AVAIL, 2, fresh_tx);
    offer(&f, 1, 1, 3);
    assert(skr_virtio_mmio_poll(&f.transport) == 2);
    assert(used(&f, 0) == 1 && used(&f, 1) == 1);
    assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 5);
    assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
    assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 3);
    assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
    const unsigned fresh_irq = !(fresh_rx && fresh_tx);
    const unsigned before_fresh_ack = before_reset + pending_irq + fresh_irq;
    assert(reg(&f, 0x060) == fresh_irq && f.irq_count == before_fresh_ack);
    if (fresh_irq) assert(f.irq[f.irq_count - 1] == 1);
    uint8_t fresh_ram[sizeof f.ram];
    memcpy(fresh_ram, f.ram, sizeof f.ram);
    set(&f, 0x064, 1);
    assert(!reg(&f, 0x060) && f.irq_count == before_fresh_ack + fresh_irq);
    if (fresh_irq) assert(f.irq[f.irq_count - 1] == 0);
    assert(!memcmp(fresh_ram, f.ram, sizeof f.ram));
    expect_event(f.ram + DATA2, 1, 31, 1);
    assert(f.feedback_calls == 2 && f.feedback_accepted == 1 && f.feedback.code == 3);
    descriptor(&f, 0, 6, RAM_BASE + DATA2, 8, 2, 0);
    offer(&f, 0, 2, 6);
    assert(skr_virtio_mmio_poll(&f.transport) == 1);
    expect_event(f.ram + DATA2, 0, 0, 0);
    assert(reg(&f, 0x060) == !fresh_rx);
    assert(f.irq_count == before_fresh_ack + fresh_irq + !fresh_rx);
    if (!fresh_rx) assert(f.irq[f.irq_count - 1] == 1);
    assert(f.input.pending_count == 0 && f.input.events_delivered == 3 && f.input.status_events == 1);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
    assert(used(&f, 0) == 2 && used(&f, 1) == 1);
    assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 5);
    assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
    assert(read_value(&f, RAM_BASE + RX_USED + 12, 4) == 6);
    assert(read_value(&f, RAM_BASE + RX_USED + 16, 4) == 8);
    assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 3);
    assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
    const unsigned terminal_irq = !fresh_rx;
    const unsigned before_terminal_ack = f.irq_count;
    uint8_t terminal_ram[sizeof f.ram];
    memcpy(terminal_ram, f.ram, sizeof f.ram);
    set(&f, 0x064, 0);
    set(&f, 0x064, 2);
    assert(reg(&f, 0x060) == terminal_irq && f.irq_count == before_terminal_ack);
    assert(!memcmp(terminal_ram, f.ram, sizeof f.ram));
    set(&f, 0x064, 1);
    assert(!reg(&f, 0x060) && f.irq_count == before_terminal_ack + terminal_irq);
    if (terminal_irq) assert(f.irq[f.irq_count - 1] == 0);
    assert(!memcmp(terminal_ram, f.ram, sizeof f.ram));
    set(&f, 0x064, 1);
    set(&f, 0x064, 3);
    assert(!reg(&f, 0x060) && f.irq_count == before_terminal_ack + terminal_irq);
    assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
    assert(!memcmp(terminal_ram, f.ram, sizeof f.ram));
}

static void reset_and_reconfigure(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress)
        for (unsigned ack = 0; ack < 2; ++ack)
            for (unsigned rx = 0; rx < 2; ++rx)
                for (unsigned tx = 0; tx < 2; ++tx)
                    reset_and_reconfigure_policy(suppress, ack, rx, tx);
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
    const unsigned fault_irq = f.irq_count;
    assert(fault_irq > 0 && f.irq[fault_irq - 1] == 1);
    uint8_t fault_ram[sizeof f.ram];
    memcpy(fault_ram, f.ram, sizeof f.ram);
    set(&f, 0x064, 1); /* Unrelated used-ring ACK cannot clear the fault. */
    assert(reg(&f, 0x060) == 2 && f.irq_count == fault_irq);
    assert(!memcmp(fault_ram, f.ram, sizeof f.ram));
    set(&f, 0x070, 0);
    assert(!reg(&f, 0x070) && !reg(&f, 0x060));
    assert(f.irq_count == fault_irq + 1 && f.irq[fault_irq] == 0);
    assert(!memcmp(fault_ram, f.ram, sizeof f.ram));
    set(&f, 0x064, 2);
    assert(f.irq_count == fault_irq + 1 && !reg(&f, 0x060));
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
    assert(reg(&f, 0x060) == 1 && f.irq_count == fault_irq + 2 &&
           f.irq[fault_irq + 1] == 1);
    set(&f, 0x064, 2); /* Stale config ACK cannot clear the fresh used IRQ. */
    assert(reg(&f, 0x060) == 1 && f.irq_count == fault_irq + 2);
    set(&f, 0x064, 1);
    assert(!reg(&f, 0x060) && f.irq_count == fault_irq + 3 &&
           f.irq[fault_irq + 2] == 0);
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
    for (unsigned policy = 0; policy < 4; ++policy) {
        const unsigned suppress = policy & 1u;
        const unsigned config_first = (policy >> 1) & 1u;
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
        if (config_first) {
            set(&f, 0x064, 2);
            assert(reg(&f, 0x060) == (suppress ? 0u : 1u));
            assert(f.irq_count == (suppress ? 3u : 2u));
            set(&f, 0x064, 1);
        } else {
            set(&f, 0x064, 1);
            assert(reg(&f, 0x060) == 2 && f.irq_count == 2);
            set(&f, 0x064, 2);
        }
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 0) == 1 && used(&f, 1) == 0 && f.feedback_calls == 0);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
    }
}

/* A completed feedback callback must not repeat when the next head faults. */
static void partial_status_batch_fault(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f; init(&f); start(&f);
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        memcpy(f.ram + DATA0, wire, sizeof wire);
        memcpy(f.ram + DATA1, wire, sizeof wire);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
        descriptor(&f, 1, 1, RAM_BASE + DATA1, 7, 0, 0);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, suppress);
        offer(&f, 1, 1, 0); offer(&f, 1, 2, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == 1 && used(&f, 0) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 12, 8) == 0);
        assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
        assert(f.input.status_events == 1);
        assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
        assert(!memcmp(f.ram + DATA0, wire, sizeof wire));
        assert(!memcmp(f.ram + DATA1, wire, sizeof wire));
        assert(reg(&f, 0x070) == (15 | 64));
        assert(reg(&f, 0x060) == (suppress ? 2u : 3u));
        reject(&f, 0x064, 4); /* Unknown cause must not clear either IRQ. */
        assert(reg(&f, 0x060) == (suppress ? 2u : 3u));
        assert(f.irq_count == 2 && f.irq[1] == 1);
        set(&f, 0x064, 3);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        set(&f, 0x064, 3);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.feedback_calls == 1 && used(&f, 1) == 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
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

static void partial_status_batch_retry(void) {
    for (unsigned policy = 0; policy < 4; ++policy) {
        const unsigned suppress = policy & 1u;
        const unsigned retry_suppress = (policy >> 1) & 1u;
        Fixture f; init(&f); start(&f);
        f.input.io.status = retry_second;
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
        const uint8_t first[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        const uint8_t second[] = {0x11, 0, 2, 0, 2, 0, 0, 0};
        memcpy(f.ram + DATA0, first, sizeof first);
        memcpy(f.ram + DATA1, second, sizeof second);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
        descriptor(&f, 1, 1, RAM_BASE + DATA1, 8, 0, 0);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, suppress);
        offer(&f, 1, 1, 0); offer(&f, 1, 2, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == 1 && f.feedback_accepted == 1 && f.feedback_calls == 2);
        assert(f.feedback.value == 1 && f.input.status_events == 1);
        assert(reg(&f, 0x070) == 15 && reg(&f, 0x060) == (suppress ? 0u : 1u));
        const unsigned irq_after_prefix = f.irq_count;
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == (suppress ? 0u : 1u));
        assert(f.irq_count == irq_after_prefix);
        set(&f, 0x064, 1);
        const unsigned irq_after_ack = irq_after_prefix + !suppress;
        assert(f.irq_count == irq_after_ack);
        set(&f, 0x064, 1);
        assert(f.irq_count == irq_after_ack);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 1) == 1 && f.feedback_calls == 3 && f.feedback_accepted == 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == irq_after_ack);
        /* The guest may change suppression while the suffix is stalled. */
        write_value(&f, RAM_BASE + TX_AVAIL, 2, retry_suppress);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == 2 && f.feedback_calls == 4 && f.feedback_accepted == 2);
        assert(f.feedback.value == 2 && f.input.status_events == 2);
        assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 12, 4) == 1);
        assert(reg(&f, 0x060) == (retry_suppress ? 0u : 1u));
        assert(!memcmp(f.ram + DATA0, first, sizeof first));
        assert(!memcmp(f.ram + DATA1, second, sizeof second));
        assert(f.irq_count == irq_after_ack + !retry_suppress);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0);
        assert(f.irq_count == irq_after_ack + 2u * !retry_suppress);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 4);
        assert(reg(&f, 0x060) == 0 && f.irq_count == irq_after_ack + 2u * !retry_suppress);
    }
}

/* Keep the prefix IRQ pending across a stalled suffix. Completion must
 * coalesce into that level, even if the guest changes suppression. */
static void partial_status_batch_retry_unacked(void) {
    for (unsigned suppress = 0; suppress < 2; ++suppress) {
        Fixture f; init(&f); start(&f);
        f.input.io.status = retry_second;
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
        const uint8_t first[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        const uint8_t second[] = {0x11, 0, 2, 0, 2, 0, 0, 0};
        memcpy(f.ram + DATA0, first, sizeof first);
        memcpy(f.ram + DATA1, second, sizeof second);
        descriptor(&f, 1, 0, RAM_BASE + DATA0, 8, 0, 0);
        descriptor(&f, 1, 1, RAM_BASE + DATA1, 8, 0, 0);
        offer(&f, 1, 1, 0); offer(&f, 1, 2, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == 1 && f.feedback_calls == 2 && f.feedback_accepted == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 2 && f.irq[1] == 1);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, suppress);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 1) == 1 && f.feedback_calls == 3 && f.feedback_accepted == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 2);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == 2 && f.feedback_calls == 4 && f.feedback_accepted == 2);
        assert(f.input.status_events == 2 && f.feedback.value == 2);
        assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 12, 4) == 1);
        assert(reg(&f, 0x060) == 1 && f.irq_count == 2);
        assert(!memcmp(f.ram + DATA0, first, sizeof first));
        assert(!memcmp(f.ram + DATA1, second, sizeof second));
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3 && f.irq[2] == 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 4);
        assert(reg(&f, 0x060) == 0 && f.irq_count == 3);
    }
}

/* Empty nominal addresses within real input scatter/gather chains do not
 * contribute capacity, access metadata, or change delivery/feedback order. */
static void zero_length_scatter_events(void) {
    for (unsigned policy = 0; policy < 8; ++policy) {
        const unsigned rx_suppress = policy & 1u;
        const unsigned tx_suppress = (policy >> 1) & 1u;
        const unsigned ack_before_drain = (policy >> 2) & 1u;
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, -7}, {0, 0, 0}};
        const uint8_t wire[] = {0x11, 0, 2, 0, 0xf9, 0xff, 0xff, 0xff};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        descriptor(&f, 0, 0, UINT64_MAX, 0, 3, 1);
        descriptor(&f, 0, 1, RAM_BASE + DATA0, 3, 3, 2);
        descriptor(&f, 0, 2, RAM_BASE + RX_USED, 0, 3, 3);
        descriptor(&f, 0, 3, RAM_BASE + DATA1, 5, 2, 0);
        write_value(&f, RAM_BASE + RX_AVAIL, 2, rx_suppress);
        offer(&f, 0, 1, 0);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        uint8_t actual[8];
        memcpy(actual, f.ram + DATA0, 3);
        memcpy(actual + 3, f.ram + DATA1, 5);
        expect_event(actual, 1, 30, -7);
        assert(f.ram[DATA0 + 3] == 0xa5 && f.ram[DATA1 + 5] == 0xa5);
        assert(used(&f, 0) == 1 && f.input.pending_count == 1 && f.input.events_delivered == 1);
        assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 0);
        assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
        assert(reg(&f, 0x060) == (rx_suppress ? 0u : 1u));
        set(&f, 0x064, 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(f.input.pending_count == 1 && f.input.events_delivered == 1);

        memcpy(f.ram + DATA0, wire, 3);
        memcpy(f.ram + DATA1, wire + 3, 5);
        descriptor(&f, 1, 0, UINT64_MAX, 0, 1, 1);
        descriptor(&f, 1, 1, RAM_BASE + DATA0, 3, 1, 2);
        descriptor(&f, 1, 2, RAM_BASE + TX_USED, 0, 1, 3);
        descriptor(&f, 1, 3, RAM_BASE + DATA1, 5, 0, 0);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, tx_suppress);
        offer(&f, 1, 1, 0);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_RETRY;
        uint8_t used_before[68]; memcpy(used_before, f.ram + TX_USED, sizeof used_before);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
        assert(used(&f, 1) == 0 && f.feedback_calls == 1 && f.feedback_accepted == 0);
        assert(!memcmp(used_before, f.ram + TX_USED, sizeof used_before));
        assert(reg(&f, 0x060) == 0);
        f.feedback_result = SKR_VIRTIO_INPUT_STATUS_ACCEPTED;
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        assert(used(&f, 1) == 1 && f.feedback_calls == 2 && f.feedback_accepted == 1);
        assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == -7);
        assert(f.input.status_events == 1 && f.input.pending_count == 1);
        assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 0);
        assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
        assert(!memcmp(f.ram + DATA0, wire, 3) && !memcmp(f.ram + DATA1, wire + 3, 5));
        assert(reg(&f, 0x060) == (tx_suppress ? 0u : 1u));
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
        if (ack_before_drain) set(&f, 0x064, 1);
        const unsigned pending_irq = !ack_before_drain && !tx_suppress;
        const unsigned irq_before = f.irq_count;
        assert(reg(&f, 0x060) == pending_irq);
        descriptor(&f, 0, 3, RAM_BASE + DATA2, 8, 2, 0);
        offer(&f, 0, 2, 3);
        assert(skr_virtio_mmio_poll(&f.transport) == 1);
        expect_event(f.ram + DATA2, 0, 0, 0);
        assert(f.ram[DATA2 + 8] == 0xa5);
        assert(used(&f, 0) == 2 && f.input.pending_count == 0);
        assert(f.input.events_delivered == 2 && f.feedback_calls == 2);
        assert(read_value(&f, RAM_BASE + RX_USED + 12, 4) == 3);
        assert(read_value(&f, RAM_BASE + RX_USED + 16, 4) == 8);
        const unsigned final_irq = pending_irq || !rx_suppress;
        assert(reg(&f, 0x060) == final_irq);
        assert(f.irq_count == irq_before + (!pending_irq && !rx_suppress));
        if (!pending_irq && !rx_suppress) assert(f.irq[irq_before] == 1);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0);
        assert(f.irq_count == irq_before + (!pending_irq && !rx_suppress) + final_irq);
        assert(skr_virtio_mmio_poll(&f.transport) == 0);
    }
}

/* Simultaneous completions coalesce on the shared level IRQ. An ACK of
 * an unrelated cause must not clear a used-ring notification. */
static void simultaneous_queue_irq_policy(void) {
    for (unsigned policy = 0; policy < 16; ++policy) {
        Fixture f; init(&f); start(&f);
        const SkrVirtioInputEvent report[] = {{1, 30, -7}, {0, 0, 0}};
        const uint8_t wire[] = {0x11, 0, 2, 0, 1, 0, 0, 0};
        assert(skr_virtio_input_enqueue_report(&f.input, report, 2) == SKR_VIRTIO_INPUT_QUEUED);
        memcpy(f.ram + DATA1, wire, sizeof wire);
        descriptor(&f, 0, 3, RAM_BASE + DATA0, 8, 2, 0);
        descriptor(&f, 1, 5, RAM_BASE + DATA1, 8, 0, 0);
        write_value(&f, RAM_BASE + RX_AVAIL, 2, policy & 1u);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, (policy >> 1) & 1u);
        offer(&f, 0, 1, 3); offer(&f, 1, 1, 5);
        const unsigned before = f.irq_count;
        const unsigned raised = (policy & 3u) != 3u;
        const unsigned second_raised = ((policy >> 2) & 3u) != 3u;
        assert(skr_virtio_mmio_poll(&f.transport) == 2);
        assert(used(&f, 0) == 1 && used(&f, 1) == 1);
        assert(read_value(&f, RAM_BASE + RX_USED + 4, 4) == 3);
        assert(read_value(&f, RAM_BASE + RX_USED + 8, 4) == 8);
        assert(read_value(&f, RAM_BASE + TX_USED + 4, 4) == 5);
        assert(read_value(&f, RAM_BASE + TX_USED + 8, 4) == 0);
        expect_event(f.ram + DATA0, 1, 30, -7);
        assert(f.ram[DATA0 + 8] == 0xa5);
        assert(f.feedback_calls == 1 && f.feedback_accepted == 1);
        assert(f.input.pending_count == 1 && f.input.events_delivered == 1);
        assert(reg(&f, 0x060) == raised && f.irq_count == before + raised);
        if (raised) assert(f.irq[before] == 1);
        set(&f, 0x064, 2);
        assert(reg(&f, 0x060) == raised && f.irq_count == before + raised);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 1);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0 && f.irq_count == before + 2 * raised);
        if (raised) assert(f.irq[before + 1] == 0);
        set(&f, 0x064, 1);
        assert(f.irq_count == before + 2 * raised);
        assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 1);
        assert(f.input.status_events == 1 && !memcmp(f.ram + DATA1, wire, sizeof wire));

        /* A fresh completion after ACK must reassert the level, but never
         * replay the first event or feedback. */
        const uint8_t second[] = {0x11, 0, 2, 0, 2, 0, 0, 0};
        memcpy(f.ram + DATA1, second, sizeof second);
        descriptor(&f, 0, 4, RAM_BASE + DATA2, 8, 2, 0);
        descriptor(&f, 1, 6, RAM_BASE + DATA1, 8, 0, 0);
        /* The driver may change either queue's suppression policy
         * independently between completions. Sample the current flags. */
        write_value(&f, RAM_BASE + RX_AVAIL, 2, (policy >> 2) & 1u);
        write_value(&f, RAM_BASE + TX_AVAIL, 2, (policy >> 3) & 1u);
        offer(&f, 0, 2, 4); offer(&f, 1, 2, 6);
        assert(skr_virtio_mmio_poll(&f.transport) == 2);
        assert(used(&f, 0) == 2 && used(&f, 1) == 2);
        assert(read_value(&f, RAM_BASE + RX_USED + 12, 4) == 4);
        assert(read_value(&f, RAM_BASE + RX_USED + 16, 4) == 8);
        assert(read_value(&f, RAM_BASE + TX_USED + 12, 4) == 6);
        assert(read_value(&f, RAM_BASE + TX_USED + 16, 4) == 0);
        expect_event(f.ram + DATA0, 1, 30, -7);
        expect_event(f.ram + DATA2, 0, 0, 0);
        assert(f.ram[DATA2 + 8] == 0xa5);
        assert(f.feedback_calls == 2 && f.feedback_accepted == 2);
        assert(f.feedback.type == 0x11 && f.feedback.code == 2 && f.feedback.value == 2);
        assert(!memcmp(f.ram + DATA1, second, sizeof second));
        assert(f.input.pending_count == 0 && f.input.events_delivered == 2);
        assert(f.input.status_events == 2);
        assert(reg(&f, 0x060) == second_raised);
        assert(f.irq_count == before + 2 * raised + second_raised);
        if (second_raised) assert(f.irq[before + 2 * raised] == 1);
        assert(skr_virtio_mmio_poll(&f.transport) == 0 && f.feedback_calls == 2);
        set(&f, 0x064, 1);
        assert(reg(&f, 0x060) == 0);
        assert(f.irq_count == before + 2 * raised + 2 * second_raised);
        if (second_raised) assert(f.irq[before + 2 * raised + 1] == 0);
    }
}

int main(void) {
    simultaneous_queue_irq_policy();
    zero_length_scatter_events();
    discovery_and_config();
    discovery_utf8();
    discovery_utf8_boundaries();
    discovery_bitmap_boundaries();
    whole_reports_and_scatter();
    fifo_backpressure_and_reset();
    fifo_wrap_distinct_reports();
    fifo_report_straddles_wrap();
    fifo_max_report_at_wrap();
    fifo_max_report_backpressure_at_wrap();
    input_guest_index_rollover();
    status_guest_index_rollover(0);
    status_guest_index_rollover(1);
    receive_failure_is_atomic();
    feedback_retry_and_errors();
    independent_queue_progress();
    independent_feedback_first_recovery(); split_report_irq_policy();
    reset_and_reconfigure();
    reset_after_feedback_fault();
    per_queue_interrupt_suppression();
    partial_batch_fault_preserves_completion();
    partial_status_batch_fault();
    partial_status_batch_retry();
    partial_status_batch_retry_unacked();
    puts("VirtIO-input configuration, complete-report FIFO, split events, feedback and atomic faults: PASS");
    return 0;
}
