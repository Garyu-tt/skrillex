/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_lapic.h"

#include <assert.h>
#include <stdio.h>

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Lapic lapic;
} Fixture;

static uint32_t read_register(const Fixture *fixture, unsigned offset) {
    uint64_t value = UINT64_MAX;
    assert(skr_machine_read_le(&fixture->machine, SKR_X64_LAPIC_BASE + offset,
                               4, &value) == SKR_MACHINE_OK);
    return (uint32_t)value;
}

static void write_register(const Fixture *fixture, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&fixture->machine, SKR_X64_LAPIC_BASE + offset,
                                4, value) == SKR_MACHINE_OK);
}

static void expect_vector(const Fixture *fixture, unsigned expected) {
    uint8_t vector = 0;
    assert(skr_x64_lapic_peek(&fixture->lapic, &vector) && vector == expected);
}

static void expect_no_vector(const Fixture *fixture) {
    uint8_t vector = 0x55;
    assert(!skr_x64_lapic_peek(&fixture->lapic, &vector) && vector == 0x55);
}

static int vector_set(const Fixture *fixture, unsigned bank, unsigned vector) {
    const unsigned offset = bank + (vector / 32) * SKR_X64_LAPIC_REGISTER_STRIDE;
    return (read_register(fixture, offset) & (UINT32_C(1) << (vector % 32))) != 0;
}

static void map_enabled(Fixture *fixture) {
    assert(skr_x64_lapic_map(&fixture->lapic, &fixture->machine,
                             SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    write_register(fixture, SKR_X64_LAPIC_SVR, SKR_X64_LAPIC_SOFTWARE_ENABLE | 0xff);
}

static void check_map_and_reset(void) {
    Fixture fixture = {0};
    uint8_t occupied = 0;
    assert(!skr_x64_lapic_raise(&fixture.lapic, 0x51));
    assert(skr_x64_lapic_map(NULL, &fixture.machine, SKR_X64_LAPIC_BASE) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_x64_lapic_map(&fixture.lapic, &fixture.machine, SKR_X64_LAPIC_BASE + 16) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_ram(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_BYTES,
                               &occupied, sizeof(occupied), SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_x64_lapic_map(&fixture.lapic, &fixture.machine,
                             SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_BYTES) == SKR_MACHINE_OVERLAP);
    assert(!skr_x64_lapic_raise(&fixture.lapic, 0x51));
    assert(skr_x64_lapic_map(&fixture.lapic, &fixture.machine,
                             SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    assert(read_register(&fixture, SKR_X64_LAPIC_ID) == 0);
    assert(read_register(&fixture, SKR_X64_LAPIC_TPR) == 0);
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0);
    assert(read_register(&fixture, SKR_X64_LAPIC_SVR) == 0xff);
    for (unsigned offset = SKR_X64_LAPIC_ISR; offset < SKR_X64_LAPIC_IRR + 0x80;
         offset += SKR_X64_LAPIC_REGISTER_STRIDE) {
        assert(read_register(&fixture, offset) == 0);
    }
    assert(!skr_x64_lapic_raise(&fixture.lapic, 0x51));
    expect_no_vector(&fixture);
    assert(!skr_x64_lapic_accept(&fixture.lapic, 0x51));
    write_register(&fixture, SKR_X64_LAPIC_SVR, SKR_X64_LAPIC_SOFTWARE_ENABLE | 0xf1);
    assert(skr_x64_lapic_map(&fixture.lapic, &fixture.machine,
                             SKR_X64_LAPIC_BASE - SKR_X64_LAPIC_BYTES) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(read_register(&fixture, SKR_X64_LAPIC_SVR) == 0x1f1);
}

static void check_mmio_contract(void) {
    Fixture fixture = {0};
    map_enabled(&fixture);
    unsigned unreadable[] = {SKR_X64_LAPIC_TPR + 4, SKR_X64_LAPIC_EOI,
                             0x030, 0x300, 0x320}; /* alignment, version, ICR and timer */
    for (size_t i = 0; i < sizeof(unreadable) / sizeof(unreadable[0]); ++i) {
        uint64_t value = UINT64_MAX;
        assert(skr_machine_read_le(&fixture.machine, SKR_X64_LAPIC_BASE + unreadable[i],
                                   4, &value) == SKR_MACHINE_DEVICE_FAULT);
        assert(value == UINT64_MAX);
    }
    uint64_t result = UINT64_MAX;
    assert(skr_machine_read_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_TPR,
                               8, &result) == SKR_MACHINE_DEVICE_FAULT);
    assert(result == UINT64_MAX);
    unsigned unwritable[] = {SKR_X64_LAPIC_ID, SKR_X64_LAPIC_PPR, SKR_X64_LAPIC_ISR,
                             SKR_X64_LAPIC_TMR, SKR_X64_LAPIC_IRR, SKR_X64_LAPIC_TPR + 4,
                             0x030, 0x300, 0x320};
    for (size_t i = 0; i < sizeof(unwritable) / sizeof(unwritable[0]); ++i) {
        assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + unwritable[i],
                                    4, 1) == SKR_MACHINE_DEVICE_FAULT);
    }
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_TPR,
                                2, 0x42) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_TPR,
                                4, 0x100) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_SVR,
                                4, 0x11ff) == SKR_MACHINE_DEVICE_FAULT);
    assert(read_register(&fixture, SKR_X64_LAPIC_TPR) == 0);
    assert(read_register(&fixture, SKR_X64_LAPIC_SVR) == 0x1ff);

    assert(skr_x64_lapic_raise(&fixture.lapic, 0x53));
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x53));
    assert(skr_machine_write_le(&fixture.machine, SKR_X64_LAPIC_BASE + SKR_X64_LAPIC_EOI,
                                4, 1) == SKR_MACHINE_DEVICE_FAULT);
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x53));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    assert(!vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x53));
    expect_no_vector(&fixture);
}

static void check_priority_and_nested_service(void) {
    Fixture fixture = {0};
    map_enabled(&fixture);
    write_register(&fixture, SKR_X64_LAPIC_TPR, 0x3f);
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0x3f);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x30));
    assert(vector_set(&fixture, SKR_X64_LAPIC_IRR, 0x30));
    expect_no_vector(&fixture);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x41));
    expect_vector(&fixture, 0x41);
    assert(!skr_x64_lapic_accept(&fixture.lapic, 0x30));
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x41));
    assert(!vector_set(&fixture, SKR_X64_LAPIC_IRR, 0x41));
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x41));
    assert(!vector_set(&fixture, SKR_X64_LAPIC_TMR, 0x41));
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0x40);

    write_register(&fixture, SKR_X64_LAPIC_TPR, 0x4d);
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0x4d);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x4f));
    expect_no_vector(&fixture);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x71));
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x71));
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0x70);
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x41));
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x71));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    assert(!vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x71));
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x41));
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0x4d);

    write_register(&fixture, SKR_X64_LAPIC_TPR, 0x2a);
    expect_no_vector(&fixture);
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0x2a);
    expect_vector(&fixture, 0x4f);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x4e));
    assert(!skr_x64_lapic_accept(&fixture.lapic, 0x4e));
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x4f));
    expect_no_vector(&fixture);
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x4e));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x30));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    expect_no_vector(&fixture);
}

static void check_coalescing_and_reenable(void) {
    Fixture fixture = {0};
    map_enabled(&fixture);
    assert(!skr_x64_lapic_raise(&fixture.lapic, 0));
    assert(!skr_x64_lapic_raise(&fixture.lapic, 15));
    assert(!skr_x64_lapic_raise(&fixture.lapic, 256));
    assert(skr_x64_lapic_raise(&fixture.lapic, 0xff));
    assert(skr_x64_lapic_raise(&fixture.lapic, 0xff));
    assert(read_register(&fixture, SKR_X64_LAPIC_IRR + 0x70) == 0x80000000);
    assert(skr_x64_lapic_accept(&fixture.lapic, 0xff));
    assert(skr_x64_lapic_raise(&fixture.lapic, 0xff));
    assert(skr_x64_lapic_raise(&fixture.lapic, 0xff));
    assert(vector_set(&fixture, SKR_X64_LAPIC_IRR, 0xff));
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0xff));
    expect_no_vector(&fixture);

    write_register(&fixture, SKR_X64_LAPIC_SVR, 0xff);
    assert(!skr_x64_lapic_raise(&fixture.lapic, 0x10));
    assert(!skr_x64_lapic_accept(&fixture.lapic, 0xff));
    expect_no_vector(&fixture);
    assert(vector_set(&fixture, SKR_X64_LAPIC_IRR, 0xff));
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0xff));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    expect_no_vector(&fixture);
    write_register(&fixture, SKR_X64_LAPIC_SVR, SKR_X64_LAPIC_SOFTWARE_ENABLE | 0xff);
    assert(skr_x64_lapic_accept(&fixture.lapic, 0xff));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    expect_no_vector(&fixture);
    assert(skr_x64_lapic_raise(&fixture.lapic, 0x10));
    assert(skr_x64_lapic_accept(&fixture.lapic, 0x10));
    assert(vector_set(&fixture, SKR_X64_LAPIC_ISR, 0x10));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    expect_no_vector(&fixture);
}

static void check_full_vector_bank_drain(void) {
    Fixture fixture = {0};
    map_enabled(&fixture);
    /* Queue every supported vector in a non-priority order. */
    for (unsigned n = 0; n < 240; ++n)
        assert(skr_x64_lapic_raise(&fixture.lapic, 16 + (n * 37) % 240));
    uint32_t pending[8] = {UINT32_C(0xffff0000), UINT32_MAX, UINT32_MAX,
        UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    for (unsigned vector = 255; vector >= 16; --vector) {
        unsigned bank = vector / 32;
        uint32_t bit = UINT32_C(1) << (vector % 32);
        expect_vector(&fixture, vector);
        if (vector > 16) assert(!skr_x64_lapic_accept(&fixture.lapic, vector - 1));
        for (unsigned word = 0; word < 8; ++word)
            assert(read_register(&fixture, SKR_X64_LAPIC_IRR + 16 * word) == pending[word]);
        assert(skr_x64_lapic_accept(&fixture.lapic, vector));
        pending[bank] &= ~bit;
        assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == (vector & 0xf0));
        expect_no_vector(&fixture);
        for (unsigned word = 0; word < 8; ++word) {
            assert(read_register(&fixture, SKR_X64_LAPIC_IRR + 16 * word) == pending[word]);
            assert(read_register(&fixture, SKR_X64_LAPIC_ISR + 16 * word) == (word == bank ? bit : 0));
            assert(read_register(&fixture, SKR_X64_LAPIC_TMR + 16 * word) == 0);
        }
        write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
        assert(read_register(&fixture, SKR_X64_LAPIC_PPR) == 0);
        for (unsigned word = 0; word < 8; ++word)
            assert(read_register(&fixture, SKR_X64_LAPIC_ISR + 16 * word) == 0);
    }
    expect_no_vector(&fixture);
    /* Reuse the lowest and highest vectors after draining every bank. */
    assert(skr_x64_lapic_raise(&fixture.lapic, 16));
    assert(skr_x64_lapic_raise(&fixture.lapic, 255));
    assert(skr_x64_lapic_accept(&fixture.lapic, 255));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    assert(skr_x64_lapic_accept(&fixture.lapic, 16));
    write_register(&fixture, SKR_X64_LAPIC_EOI, 0);
    expect_no_vector(&fixture);
}

int main(void) {
    check_map_and_reset();
    check_mmio_contract();
    check_priority_and_nested_service();
    check_coalescing_and_reenable();
    check_full_vector_bank_drain();
    puts("AMD64 xAPIC MMIO, interrupt priority, coalescing and EOI: PASS");
    return 0;
}
