/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_rtc.h"
#include "skrillex/x64_pic8259.h"

#include <assert.h>
#include <stdio.h>

enum {
    INDEX = 0x70, DATA = 0x71,
    SECOND = 0, MINUTE = 2, HOUR = 4, DAY = 7, MONTH = 8, YEAR = 9,
    A = 10, B, C, D, CENTURY = 0x32,
    H24 = 2, BINARY = 4, UPDATE = 0x10, ALARM = 0x20, PERIODIC = 0x40, SET = 0x80,
    IRQF = 0x80, IRQ8 = 1 << 8
};
#define PIT_HZ UINT64_C(1193182)

static void out_byte(SkrX64Rtc *rtc, uint16_t port, uint32_t value) {
    assert(skr_x64_rtc_port_io(rtc, port, 1, 1, &value) == SKR_MACHINE_OK);
}

static unsigned in_byte(SkrX64Rtc *rtc, uint16_t port) {
    uint32_t value = UINT32_MAX;
    assert(skr_x64_rtc_port_io(rtc, port, 1, 0, &value) == SKR_MACHINE_OK);
    assert(value <= UINT8_MAX);
    return value;
}

static void put(SkrX64Rtc *rtc, unsigned index, unsigned value) {
    out_byte(rtc, INDEX, index);
    out_byte(rtc, DATA, value);
}

static unsigned get(SkrX64Rtc *rtc, unsigned index) {
    out_byte(rtc, INDEX, index);
    return in_byte(rtc, DATA);
}

static void pic_write(SkrX64Pic8259 *pic, uint16_t port, uint32_t value) {
    assert(skr_x64_pic8259_port_io(pic, port, 1, 1, &value) == SKR_MACHINE_OK);
}

static void start(SkrX64Rtc *rtc, SkrX64Pic8259 *pic) {
    skr_x64_pic8259_init(pic);
    pic_write(pic, SKR_X64_PIC8259_MASTER_DATA, 0xfb); /* Allow the cascade. */
    pic_write(pic, SKR_X64_PIC8259_SLAVE_DATA, 0xfe);  /* Allow IRQ8. */
    skr_x64_rtc_init(rtc);
    skr_x64_rtc_advance(rtc, pic, 0);
}

static void check_ports(void) {
    SkrX64Rtc rtc;
    SkrX64Pic8259 pic;
    start(&rtc, &pic);
    assert(!skr_x64_rtc_deadline(&rtc) && !(pic.line_level & IRQ8));
    assert(get(&rtc, A) == 0x26 && get(&rtc, B) == H24 && get(&rtc, C) == 0 && get(&rtc, D) == 0x80);
    assert(!get(&rtc, SECOND) && !get(&rtc, MINUTE) && !get(&rtc, HOUR));
    assert(get(&rtc, DAY) == 1 && get(&rtc, MONTH) == 1);
    assert(get(&rtc, YEAR) == 0x24 && get(&rtc, CENTURY) == 0x20);
    put(&rtc, C, 0xff);
    put(&rtc, D, 0);
    assert(!get(&rtc, C) && get(&rtc, D) == 0x80);

    /* NMI mask in bit 7 must not select a second bank of CMOS bytes. */
    put(&rtc, 0x7e, 0x55);
    out_byte(&rtc, INDEX, 0xff);
    assert(rtc.nmi_disabled && rtc.index == 0x7f);
    uint32_t invalid = UINT32_MAX;
    assert(skr_x64_rtc_port_io(&rtc, INDEX, 1, 0, &invalid) == SKR_MACHINE_DEVICE_FAULT);
    assert(invalid == UINT32_MAX && rtc.index == 0x7f && rtc.nmi_disabled);
    out_byte(&rtc, DATA, 0x9a);
    assert(get(&rtc, 0x7f) == 0x9a && !rtc.nmi_disabled && rtc.index == 0x7f);
    assert(get(&rtc, 0xfe) == 0x55 && rtc.index == 0x7e && rtc.nmi_disabled);

    for (unsigned write = 0; write <= 1; ++write) {
        uint32_t value = UINT32_C(0xa5a5a5a5);
        assert(skr_x64_rtc_port_io(&rtc, 0x72, 1, write, &value) == SKR_MACHINE_UNMAPPED);
        for (uint16_t port = INDEX; port <= DATA; ++port) {
            for (unsigned width = 0; width <= 4; ++width) {
                if (width == 1) continue;
                assert(skr_x64_rtc_port_io(&rtc, port, width, write, &value) == SKR_MACHINE_DEVICE_FAULT);
                assert(value == UINT32_C(0xa5a5a5a5));
                assert(rtc.index == 0x7e && rtc.nmi_disabled && in_byte(&rtc, DATA) == 0x55);
            }
        }
    }
}

static void check_calendar(void) {
    static const struct { unsigned year, month, day, next_century, next_year, next_month, next_day; } dates[] = {
        {0x24, 0x02, 0x28, 0x20, 0x24, 0x02, 0x29},
        {0x24, 0x02, 0x29, 0x20, 0x24, 0x03, 0x01},
        {0x25, 0x02, 0x28, 0x20, 0x25, 0x03, 0x01},
        {0x24, 0x04, 0x30, 0x20, 0x24, 0x05, 0x01},
        {0x99, 0x12, 0x31, 0x21, 0x00, 0x01, 0x01}
    };
    for (size_t i = 0; i < sizeof dates / sizeof dates[0]; ++i) {
        SkrX64Rtc rtc;
        SkrX64Pic8259 pic;
        start(&rtc, &pic);
        put(&rtc, B, H24 | UPDATE);
        put(&rtc, B, SET | H24 | UPDATE);
        assert(get(&rtc, B) == (SET | H24) && !skr_x64_rtc_deadline(&rtc));
        put(&rtc, YEAR, dates[i].year);
        put(&rtc, MONTH, dates[i].month);
        put(&rtc, DAY, dates[i].day);
        put(&rtc, HOUR, 0x23);
        put(&rtc, MINUTE, 0x59);
        put(&rtc, SECOND, 0x59);
        skr_x64_rtc_advance(&rtc, &pic, 3 * PIT_HZ);
        assert(get(&rtc, SECOND) == 0x59 && get(&rtc, DAY) == dates[i].day);
        assert(!(get(&rtc, C) & UPDATE));
        put(&rtc, B, H24);
        skr_x64_rtc_advance(&rtc, &pic, PIT_HZ);
        assert(!get(&rtc, SECOND) && !get(&rtc, MINUTE) && !get(&rtc, HOUR));
        assert(get(&rtc, DAY) == dates[i].next_day && get(&rtc, MONTH) == dates[i].next_month);
        assert(get(&rtc, YEAR) == dates[i].next_year && get(&rtc, CENTURY) == dates[i].next_century);
        assert(!(pic.line_level & IRQ8));
    }
}

static void check_modes(void) {
    for (unsigned binary = 0; binary <= 1; ++binary) {
        for (unsigned pm = 0; pm <= 1; ++pm) {
            SkrX64Rtc rtc;
            SkrX64Pic8259 pic;
            start(&rtc, &pic);
            const unsigned mode = binary ? BINARY : 0;
            put(&rtc, B, SET | mode);
            put(&rtc, HOUR, (binary ? 11u : 0x11u) | (pm << 7));
            put(&rtc, MINUTE, binary ? 59 : 0x59);
            put(&rtc, SECOND, binary ? 59 : 0x59);
            put(&rtc, B, mode);
            skr_x64_rtc_advance(&rtc, &pic, PIT_HZ);
            assert(get(&rtc, HOUR) == ((binary ? 12u : 0x12u) | ((1u - pm) << 7)));
            assert(!get(&rtc, MINUTE) && !get(&rtc, SECOND));
            assert(get(&rtc, DAY) == 1 + pm);
            put(&rtc, B, mode | H24);
            assert(get(&rtc, HOUR) == (pm ? 0u : binary ? 12u : 0x12u));
            put(&rtc, B, BINARY | H24);
            assert(get(&rtc, YEAR) == 24 && get(&rtc, CENTURY) == 20);
            skr_x64_rtc_advance(&rtc, &pic, 37 * PIT_HZ);
            assert(get(&rtc, SECOND) == 37);
            put(&rtc, B, H24);
            assert(get(&rtc, SECOND) == 0x37);
        }
    }
}

static void service(SkrX64Rtc *rtc, SkrX64Pic8259 *pic, unsigned cause) {
    uint8_t vector = 0;
    assert((pic->line_level & IRQ8) && !skr_x64_rtc_deadline(rtc));
    assert(skr_x64_pic8259_peek(pic, &vector) && vector == 0x70);
    assert(skr_x64_pic8259_accept(pic, vector));
    assert((get(rtc, C) & (IRQF | cause)) == (IRQF | cause));
    assert(!(pic->line_level & IRQ8) && !get(rtc, C));
    pic_write(pic, SKR_X64_PIC8259_SLAVE_COMMAND, 0x20);
    pic_write(pic, SKR_X64_PIC8259_MASTER_COMMAND, 0x20);
    assert(!skr_x64_pic8259_peek(pic, &vector));
}

static void check_interrupts(void) {
    SkrX64Rtc rtc;
    SkrX64Pic8259 pic;
    start(&rtc, &pic);
    put(&rtc, B, H24 | UPDATE);
    assert(skr_x64_rtc_deadline(&rtc) == PIT_HZ);
    skr_x64_rtc_advance(&rtc, &pic, PIT_HZ - 1);
    assert(skr_x64_rtc_deadline(&rtc) == 1 && !(pic.line_level & IRQ8));
    assert((get(&rtc, A) & 0x80) && !get(&rtc, SECOND));
    skr_x64_rtc_advance(&rtc, &pic, 1);
    assert(!(get(&rtc, A) & 0x80) && get(&rtc, SECOND) == 1);
    service(&rtc, &pic, UPDATE);
    put(&rtc, B, H24);
    assert(!skr_x64_rtc_deadline(&rtc));

    start(&rtc, &pic);
    put(&rtc, 1, 2);
    put(&rtc, 3, 0xc0);
    put(&rtc, 5, 0xff);
    put(&rtc, B, H24 | ALARM);
    assert(skr_x64_rtc_deadline(&rtc) == 2 * PIT_HZ);
    skr_x64_rtc_advance(&rtc, &pic, PIT_HZ);
    assert(!(pic.line_level & IRQ8) && !(get(&rtc, C) & ALARM));
    assert(skr_x64_rtc_deadline(&rtc) == PIT_HZ);
    skr_x64_rtc_advance(&rtc, &pic, PIT_HZ);
    service(&rtc, &pic, ALARM);
    put(&rtc, 1, 0xc0);
    put(&rtc, B, H24 | UPDATE | ALARM);
    skr_x64_rtc_advance(&rtc, &pic, PIT_HZ);
    service(&rtc, &pic, UPDATE | ALARM);
}

static void check_periodic(void) {
    SkrX64Rtc rtc;
    SkrX64Pic8259 pic;
    start(&rtc, &pic);
    put(&rtc, B, PERIODIC | H24);
    uint64_t elapsed = 0;
    /* At reset rate 6, 1024 deadlines must sum to exactly one PIT second. */
    for (uint64_t i = 1; i <= 1024; ++i) {
        const uint64_t next = (i * PIT_HZ + 1023) / 1024;
        const uint64_t delta = next - elapsed;
        assert(skr_x64_rtc_deadline(&rtc) == delta);
        skr_x64_rtc_advance(&rtc, &pic, delta - 1);
        assert(!(pic.line_level & IRQ8) && skr_x64_rtc_deadline(&rtc) == 1);
        skr_x64_rtc_advance(&rtc, &pic, 1);
        service(&rtc, &pic, PERIODIC);
        elapsed = next;
    }
    assert(elapsed == PIT_HZ && pic.accepted == 1024 && get(&rtc, SECOND) == 1);
    put(&rtc, A, 0x2f); /* 2 Hz */
    assert(skr_x64_rtc_deadline(&rtc) == PIT_HZ / 2);
    skr_x64_rtc_advance(&rtc, &pic, PIT_HZ / 2);
    service(&rtc, &pic, PERIODIC);
    put(&rtc, A, 0x20);
    assert(!skr_x64_rtc_deadline(&rtc));
}

int main(void) {
    check_ports();
    check_calendar();
    check_modes();
    check_interrupts();
    check_periodic();
    puts("CMOS/RTC calendar, modes, alarm, update, periodic phase and PIC IRQ8 PASS");
    return 0;
}
