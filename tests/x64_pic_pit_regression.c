/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "skrillex/x64_pic8259.h"
#include "skrillex/x64_pit8254.h"

static void pic_write(SkrX64Pic8259 *pic, uint16_t port, uint8_t byte) {
    uint32_t value = byte;
    assert(skr_x64_pic8259_port_io(pic, port, 1, 1, &value) == SKR_MACHINE_OK);
}
static uint8_t pic_read(SkrX64Pic8259 *pic, uint16_t port) {
    uint32_t value = UINT32_C(0xa5a5a5a5);
    assert(skr_x64_pic8259_port_io(pic, port, 1, 0, &value) == SKR_MACHINE_OK);
    assert(value <= UINT8_MAX);
    return (uint8_t)value;
}

static void pit_write(SkrX64Pit8254 *pit, uint16_t port, uint8_t byte) {
    uint32_t value = byte;
    assert(skr_x64_pit8254_port_io(pit, port, 1, 1, &value) == SKR_MACHINE_OK);
}

static uint8_t pit_read(SkrX64Pit8254 *pit, uint16_t port) {
    uint32_t value = UINT32_C(0xa5a5a5a5);
    assert(skr_x64_pit8254_port_io(pit, port, 1, 0, &value) == SKR_MACHINE_OK);
    assert(value <= UINT8_MAX);
    return (uint8_t)value;
}

static void pit_fault_unchanged(SkrX64Pit8254 *pit, uint16_t port,
                                unsigned width, unsigned write,
                                uint32_t value) {
    const SkrX64Pit8254 before = *pit;
    const uint32_t before_value = value;
    assert(skr_x64_pit8254_port_io(pit, port, width, write, &value) ==
           SKR_MACHINE_DEVICE_FAULT);
    assert(value == before_value);
    assert(!memcmp(pit, &before, sizeof *pit));
}

static void program_pic(SkrX64Pic8259 *pic) {
    skr_x64_pic8259_init(pic);
    pic_write(pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x11);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_COMMAND, 0x11);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0x20);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0x28);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0x04);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0x02);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0x01);
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0x01);
    assert(pic->master.vector_base == 0x20 && pic->slave.vector_base == 0x28);
}

static void pulse(SkrX64Pic8259 *pic, unsigned irq) {
    assert(skr_x64_pic8259_set_irq(pic, irq, 1));
    assert(skr_x64_pic8259_set_irq(pic, irq, 0));
}

static void test_transactional_master(void) {
    SkrX64Pic8259 pic;
    program_pic(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xdf); /* IRQ5 only. */
    pic_write(&pic, SKR_X64_PIC8259_SLAVE_DATA, 0xff);
    uint8_t vector = 0xa5;
    assert(!skr_x64_pic8259_peek(&pic, &vector) && vector == 0xa5);
    pulse(&pic, 5);
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x25);
    SkrX64Pic8259 before = pic;
    assert(!skr_x64_pic8259_accept(&pic, 0x24));
    assert(!memcmp(&pic, &before, sizeof pic));
    assert(skr_x64_pic8259_accept(&pic, 0x25));
    assert(pic.accepted == 1);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x0b);
    assert(pic_read(&pic, SKR_X64_PIC8259_MASTER_COMMAND) == 0x20);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x65); /* Specific EOI 5. */
    assert(pic_read(&pic, SKR_X64_PIC8259_MASTER_COMMAND) == 0);
    assert(!skr_x64_pic8259_peek(&pic, &vector));

    SkrX64InterruptSource source = skr_x64_pic8259_source(&pic);
    pulse(&pic, 5);
    assert(source.peek(source.context, &vector) && vector == 0x25);
    assert(source.accept(source.context, vector));
    assert(pic.accepted == 2);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
}

static void test_priority_and_cascade(void) {
    SkrX64Pic8259 pic;
    program_pic(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xda); /* IRQ0,2,5. */
    pic_write(&pic, SKR_X64_PIC8259_SLAVE_DATA, 0xff);
    pulse(&pic, 5);
    pulse(&pic, 0);
    uint8_t vector = 0;
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x20);
    assert(skr_x64_pic8259_accept(&pic, vector));
    assert(!skr_x64_pic8259_peek(&pic, &vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x25);
    assert(skr_x64_pic8259_accept(&pic, vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);

    program_pic(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xfb); /* Cascade only. */
    pic_write(&pic, SKR_X64_PIC8259_SLAVE_DATA, 0xfb);  /* IRQ10 only. */
    pulse(&pic, 10);
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x2a);
    assert(skr_x64_pic8259_accept(&pic, vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x0b);
    pic_write(&pic, SKR_X64_PIC8259_SLAVE_COMMAND, 0x0b);
    assert(pic_read(&pic, SKR_X64_PIC8259_MASTER_COMMAND) == 0x04);
    assert(pic_read(&pic, SKR_X64_PIC8259_SLAVE_COMMAND) == 0x04);
    pic_write(&pic, SKR_X64_PIC8259_SLAVE_COMMAND, 0x20);
    assert(!skr_x64_pic8259_peek(&pic, &vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(!skr_x64_pic8259_peek(&pic, &vector));
}

static void test_level_and_rejections(void) {
    SkrX64Pic8259 pic;
    program_pic(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xdf);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_ELCR, 0x20);
    assert(pic_read(&pic, SKR_X64_PIC8259_MASTER_ELCR) == 0x20);
    assert(skr_x64_pic8259_set_irq(&pic, 5, 1));
    uint8_t vector = 0;
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x25);
    assert(skr_x64_pic8259_accept(&pic, vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x25);
    assert(skr_x64_pic8259_set_irq(&pic, 5, 0));
    assert(!skr_x64_pic8259_peek(&pic, &vector));

    pic_write(&pic, SKR_X64_PIC8259_MASTER_ELCR, 0xff);
    pic_write(&pic, SKR_X64_PIC8259_SLAVE_ELCR, 0xff);
    assert(pic_read(&pic, SKR_X64_PIC8259_MASTER_ELCR) == 0xf8);
    assert(pic_read(&pic, SKR_X64_PIC8259_SLAVE_ELCR) == 0xde);
    assert(!skr_x64_pic8259_set_irq(&pic, 2, 1));

    SkrX64Pic8259 before = pic;
    uint32_t value = UINT32_C(0x12345678);
    assert(skr_x64_pic8259_port_io(&pic, 0x22, 1, 0, &value) ==
           SKR_MACHINE_UNMAPPED);
    assert(value == UINT32_C(0x12345678) && !memcmp(&pic, &before, sizeof pic));
    assert(skr_x64_pic8259_port_io(&pic, SKR_X64_PIC8259_MASTER_DATA,
                                  2, 1, &value) == SKR_MACHINE_DEVICE_FAULT);
    assert(!memcmp(&pic, &before, sizeof pic));
    value = 0x0c; /* Unsupported OCW3 poll operation. */
    assert(skr_x64_pic8259_port_io(&pic, SKR_X64_PIC8259_MASTER_COMMAND,
                                  1, 1, &value) == SKR_MACHINE_DEVICE_FAULT);
    assert(!memcmp(&pic, &before, sizeof pic));
}

static void test_pit_channel0(void) {
    SkrX64Pic8259 pic;
    SkrX64Pit8254 pit;
    program_pic(&pic);
    pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xfe); /* IRQ0 only. */
    skr_x64_pit8254_init(&pit);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0x34); /* lo/hi, mode 2. */
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 4);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 0);
    assert(pit.reload == 4 && pit.counter == 4 && pit.armed);
    assert(!skr_x64_pit8254_advance(&pit, &pic, 3) && pit.counter == 1);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0x00); /* Latch channel 0. */
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL0) == 1);
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL0) == 0);
    assert(skr_x64_pit8254_advance(&pit, &pic, 1) == 1 && pit.counter == 4);
    uint8_t vector = 0;
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x20);
    assert(skr_x64_pic8259_accept(&pic, vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(skr_x64_pit8254_advance(&pit, &pic, 12) == 3);
    assert(pit.expirations == 4 && pit.counter == 4);
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x20);
    assert(skr_x64_pic8259_accept(&pic, vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);

    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0x30); /* lo/hi, mode 0. */
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 2);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 0);
    assert(!skr_x64_pit8254_advance(&pit, &pic, 1));
    assert(skr_x64_pit8254_advance(&pit, &pic, 1) == 1 && !pit.armed);
    assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x20);
    assert(skr_x64_pic8259_accept(&pic, vector));
    pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(!skr_x64_pit8254_advance(&pit, &pic, 100));

    SkrX64Pit8254 before = pit;
    uint32_t value = 0x35; /* BCD is unsupported. */
    assert(skr_x64_pit8254_port_io(&pit, SKR_X64_PIT8254_COMMAND,
                                  1, 1, &value) == SKR_MACHINE_DEVICE_FAULT);
    assert(!memcmp(&pit, &before, sizeof pit));
    value = UINT32_C(0xdeadbeef);
    assert(skr_x64_pit8254_port_io(&pit, 0x41, 1, 0, &value) ==
           SKR_MACHINE_UNMAPPED);
    assert(value == UINT32_C(0xdeadbeef) && !memcmp(&pit, &before, sizeof pit));
}

static void test_pit_channel2_gate_output(void) {
    SkrX64Pit8254 pit;
    skr_x64_pit8254_init(&pit);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0);

    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 2); /* Speaker on, gate low. */
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb0); /* Ch2 lo/hi, mode 0. */
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 5);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0);
    assert(pit.channel2.reload == 5 && pit.channel2.counter == 5);
    assert(pit.channel2.armed && !pit.channel2.gate && !pit.channel2.output);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 20));
    assert(pit.channel2.counter == 5);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 2);

    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 1); /* Gate rising resumes. */
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 1);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 4));
    assert(pit.channel2.counter == 1 && !pit.channel2.output);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 1);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(!pit.channel2.armed && pit.channel2.output);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x21);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 0);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x20);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 3);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x23);

    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb4); /* Ch2 lo/hi, mode 2. */
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 5);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x23);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 3));
    assert(pit.channel2.counter == 2 && pit.channel2.output);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(pit.channel2.counter == 1 && !pit.channel2.output);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 3);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(pit.channel2.counter == 5 && pit.channel2.output);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 2); /* Gate low restarts mode 2. */
    assert(pit.channel2.counter == 5);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x22);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 100));
    assert(pit.channel2.counter == 5);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 1);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 4));
    assert(pit.channel2.counter == 1 && !pit.channel2.output);
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 1);
}

static void test_pit_channel2_latch_readback(void) {
    SkrX64Pit8254 pit;
    skr_x64_pit8254_init(&pit);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 1);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb0); /* Ch2 lo/hi, mode 0. */
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 1); /* 0x0100. */

    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0x80); /* Latch ch2 count. */
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0);
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 1);
    /* The latch has an independent byte phase: resume the live high byte. */
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0);

    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xc8); /* Ch2 status + count. */
    assert(!skr_x64_pit8254_advance(&pit, NULL, 16));
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0x30);
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0xff);
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0);
    assert(pit.channel2.counter == 0xef);

    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb4); /* Mode 2 status OUT. */
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 5);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 4));
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xe8); /* Ch2 status only. */
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0x34);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xd8); /* Ch2 count only. */
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 1);
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0);

    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb0); /* Null count status. */
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xe8);
    assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL2) == 0x70);
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_CHANNEL2, 1, 0,
                        UINT32_C(0xa5a5a5a5));
}

static void test_pit_channel2_atomic_rejections(void) {
    SkrX64Pit8254 pit;
    skr_x64_pit8254_init(&pit);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 1);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb0);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0x34);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0x12);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0x80);

    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 1, 0xb1); /* BCD. */
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 1, 0xb6); /* Ch2 mode 3. */
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 1, 0xc0); /* No channel. */
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 1, 0xc4); /* Ch1. */
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 1, 0xca); /* Ch0 absent. */
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 1, 0xf8); /* No latch. */
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_COMMAND, 1, 0,
                        UINT32_C(0x12345678));
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_CHANNEL2, 2, 1, 0x55);
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_SPEAKER, 2, 1, 3);

    SkrX64Pit8254 before = pit;
    uint32_t value = UINT32_C(0xdeadbeef);
    assert(skr_x64_pit8254_port_io(&pit, 0x41, 1, 0, &value) ==
           SKR_MACHINE_UNMAPPED);
    assert(value == UINT32_C(0xdeadbeef) && !memcmp(&pit, &before, sizeof pit));

    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb4);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 1);
    pit_fault_unchanged(&pit, SKR_X64_PIT8254_CHANNEL2, 1, 1, 0);
    assert(pit.channel2.write_phase == 1 && pit.channel2.null_count);
}

/* The binary mode 4 oracle observes only the ports, elapsed input clocks
 * and IRQ0. The same counter sequence must work on channels 0 and 2. */
static uint8_t strobe_status(SkrX64Pit8254 *pit, uint16_t port) {
    pit_write(pit, SKR_X64_PIT8254_COMMAND, port == SKR_X64_PIT8254_CHANNEL0 ? 0xe2 : 0xe8);
    return pit_read(pit, port);
}

static uint16_t strobe_count(SkrX64Pit8254 *pit, uint16_t port) {
    pit_write(pit, SKR_X64_PIT8254_COMMAND, port == SKR_X64_PIT8254_CHANNEL0 ? 0xd2 : 0xd8);
    const uint16_t low = pit_read(pit, port);
    return (uint16_t)(low | (uint16_t)pit_read(pit, port) << 8);
}

static void test_pit_mode4(uint16_t port) {
    const unsigned irq = port == SKR_X64_PIT8254_CHANNEL0;
    const uint32_t counts[] = {1, 0x103, 65536};
    for (size_t i = 0; i < sizeof counts / sizeof counts[0]; ++i) {
        const uint32_t n = counts[i];
        SkrX64Pic8259 pic;
        SkrX64Pit8254 pit;
        uint8_t vector = 0;
        program_pic(&pic);
        pic_write(&pic, SKR_X64_PIC8259_MASTER_DATA, 0xfe);
        skr_x64_pit8254_init(&pit);
        if (!irq) pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 1);
        pit_write(&pit, SKR_X64_PIT8254_COMMAND, irq ? 0x38 : 0xb8);
        assert(strobe_status(&pit, port) == 0xf8); /* OUT high, null count. */
        pit_write(&pit, port, (uint8_t)n);
        assert(!skr_x64_pit8254_advance(&pit, &pic, 7));
        assert(strobe_status(&pit, port) == 0xf8);
        pit_write(&pit, port, (uint8_t)(n >> 8));
        assert(!skr_x64_pit8254_advance(&pit, &pic, 0));
        assert(strobe_status(&pit, port) == 0xf8);
        assert(!skr_x64_pit8254_advance(&pit, &pic, 1)); /* Load CE. */
        pit_write(&pit, SKR_X64_PIT8254_COMMAND, irq ? 0xc2 : 0xc8);
        assert(!skr_x64_pit8254_advance(&pit, &pic, n - 1));
        assert(pit_read(&pit, port) == 0xb8); /* Latched status precedes count. */
        assert(pit_read(&pit, port) == (uint8_t)n);
        assert(pit_read(&pit, port) == (uint8_t)(n >> 8));
        assert(strobe_count(&pit, port) == 1 && strobe_status(&pit, port) == 0xb8);
        assert(!skr_x64_pit8254_advance(&pit, &pic, 1)); /* N+1, falling edge. */
        assert(strobe_status(&pit, port) == 0x38 && strobe_count(&pit, port) == 0);
        assert(!skr_x64_pic8259_peek(&pic, &vector));
        assert(skr_x64_pit8254_advance(&pit, &pic, 1) == irq); /* N+2, rising edge. */
        assert(strobe_status(&pit, port) == 0xb8);
        if (irq) {
            assert(skr_x64_pic8259_peek(&pic, &vector) && vector == 0x20);
            assert(skr_x64_pic8259_accept(&pic, vector));
            pic_write(&pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
        }
        assert(!skr_x64_pit8254_advance(&pit, &pic, UINT64_MAX));
        assert(pit.expirations == irq && !skr_x64_pic8259_peek(&pic, &vector));
        assert(strobe_status(&pit, port) == 0xb8);
    }
}

static void test_pit_mode4_retrigger(uint16_t port) {
    const unsigned irq = port == SKR_X64_PIT8254_CHANNEL0;
    SkrX64Pit8254 pit;
    skr_x64_pit8254_init(&pit);
    if (!irq) pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 1);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, irq ? 0x38 : 0xb8);
    pit_write(&pit, port, 7);
    pit_write(&pit, port, 0);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 3) && strobe_count(&pit, port) == 5);
    pit_write(&pit, port, 3); /* Low byte alone leaves the old CE counting. */
    assert(!skr_x64_pit8254_advance(&pit, NULL, 2) && strobe_count(&pit, port) == 3);
    pit_write(&pit, port, 1);
    assert(strobe_status(&pit, port) == 0xf8);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1) && strobe_count(&pit, port) == 0x103);
    assert(strobe_status(&pit, port) == 0xb8);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 0x102) && strobe_count(&pit, port) == 1);
    assert(skr_x64_pit8254_advance(&pit, NULL, UINT64_MAX) == irq);
    assert(strobe_status(&pit, port) == 0xb8 && pit.expirations == irq);
}

/* When the count is reprogrammed during OUT low, one clock performs
 * both the old rising edge and the transfer of the new count. */
static void test_strobe_deadlines(void) {
    SkrX64Pit8254 pit;
    skr_x64_pit8254_init(&pit);
    assert(!skr_x64_pit8254_deadline(NULL) && !skr_x64_pit8254_deadline(&pit));
    for (unsigned high = 0; high < 2; ++high) {
        const unsigned n = high ? 256 : 1;
        pit_write(&pit, SKR_X64_PIT8254_COMMAND, high ? 0x28 : 0x18);
        assert(!skr_x64_pit8254_deadline(&pit));
        pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 1);
        assert(skr_x64_pit8254_deadline(&pit) == n + 2);
        assert(!skr_x64_pit8254_advance(&pit, NULL, n + 1));
        assert(skr_x64_pit8254_deadline(&pit) == 1);
        pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 2);
        assert(skr_x64_pit8254_deadline(&pit) == 1);
        assert(skr_x64_pit8254_advance(&pit, NULL, 1) == 1);
        assert(skr_x64_pit8254_deadline(&pit) == 2 * n + 1);
        assert(skr_x64_pit8254_advance(&pit, NULL, 2 * n + 1) == 1);
        assert(!skr_x64_pit8254_deadline(&pit));
        assert(pit_read(&pit, SKR_X64_PIT8254_CHANNEL0) == 0xff);
        pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 1);
        assert(skr_x64_pit8254_advance(&pit, NULL, n + 1) == 0);
        pit_write(&pit, SKR_X64_PIT8254_CHANNEL0, 2);
        assert(skr_x64_pit8254_advance(&pit, NULL, 2 * n + 2) == 2);
        assert(!skr_x64_pit8254_deadline(&pit));
    }
}

static void test_pit_mode4_gate(void) {
    SkrX64Pit8254 pit;
    skr_x64_pit8254_init(&pit);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 3);
    pit_write(&pit, SKR_X64_PIT8254_COMMAND, 0xb8);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 5);
    pit_write(&pit, SKR_X64_PIT8254_CHANNEL2, 0);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 3));
    assert(strobe_count(&pit, SKR_X64_PIT8254_CHANNEL2) == 3);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 2); /* Pause with speaker enabled. */
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1000));
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x22);
    assert(strobe_count(&pit, SKR_X64_PIT8254_CHANNEL2) == 3);
    pit_write(&pit, SKR_X64_PIT8254_SPEAKER, 3); /* Resume at 3. */
    assert(!skr_x64_pit8254_advance(&pit, NULL, 2));
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x23);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 3);
    assert(!skr_x64_pit8254_advance(&pit, NULL, 1));
    assert(pit_read(&pit, SKR_X64_PIT8254_SPEAKER) == 0x23);
}

int main(void) {
    test_transactional_master();
    test_priority_and_cascade();
    test_level_and_rejections();
    test_pit_channel0();
    test_pit_channel2_gate_output();
    test_pit_channel2_latch_readback();
    test_pit_channel2_atomic_rejections();
    test_pit_mode4(SKR_X64_PIT8254_CHANNEL0);
    test_pit_mode4(SKR_X64_PIT8254_CHANNEL2);
    test_pit_mode4_retrigger(SKR_X64_PIT8254_CHANNEL0);
    test_pit_mode4_retrigger(SKR_X64_PIT8254_CHANNEL2);
    test_pit_mode4_gate();
    test_strobe_deadlines();
    puts("x86 legacy 8259 PIC and PIT channels 0/2: PASS");
    return 0;
}
