/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/machine.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void ram_permissions(void) {
    SkrMachine machine = {0};
    uint8_t code[] = {0x90, 0x31, 0xc0, 0xc3};
    uint8_t ram[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint64_t base = UINT64_C(0x140000000);
    const uint64_t ram_base = base + sizeof code;
    assert(skr_machine_map_ram(&machine, base, code, sizeof code,
                                SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, ram_base, ram, sizeof ram,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);

    uint8_t bytes[] = {0xcc, 0xcc, 0xcc, 0xcc};
    assert(skr_machine_fetch(&machine, base, bytes, sizeof code) ==
           SKR_MACHINE_OK);
    assert(!memcmp(bytes, code, sizeof code));
    assert(skr_machine_fetch(&machine, ram_base, bytes, 1) ==
           SKR_MACHINE_PERMISSION);
    assert(skr_machine_write(&machine, base, bytes, 1) ==
           SKR_MACHINE_PERMISSION);
    assert(skr_machine_read(&machine, ram_base, bytes, sizeof bytes) ==
           SKR_MACHINE_OK);
    assert(!memcmp(bytes, ram, sizeof bytes));
    assert(skr_machine_read(&machine, base - 1, bytes, 1) ==
           SKR_MACHINE_UNMAPPED);

    const uint8_t *span = NULL;
    assert(skr_machine_ram_span(&machine, base + 1, 3,
                                 SKR_MACHINE_READ | SKR_MACHINE_EXECUTE,
                                 &span) == SKR_MACHINE_OK);
    assert(span == code + 1);
    assert(skr_machine_ram_span(&machine, base + 3, 2, SKR_MACHINE_READ,
                                 &span) == SKR_MACHINE_RANGE && !span);
    assert(skr_machine_ram_span(&machine, ram_base, 1,
                                 SKR_MACHINE_READ | SKR_MACHINE_EXECUTE,
                                 &span) == SKR_MACHINE_PERMISSION && !span);

    uint8_t *writable = NULL;
    assert(skr_machine_ram_write_span(&machine, ram_base + 2, 4, &writable) ==
           SKR_MACHINE_OK);
    assert(writable == ram + 2);
    *writable = 0xfe;
    assert(ram[2] == 0xfe);
    assert(skr_machine_ram_write_span(&machine, base, 1, &writable) ==
           SKR_MACHINE_PERMISSION && !writable);

    static const uint8_t attempted[] = {0x9a, 0x9b};
    assert(skr_machine_write(&machine, ram_base + sizeof ram - 1,
                              attempted, sizeof attempted) == SKR_MACHINE_RANGE);
    assert(ram[sizeof ram - 1] == 0x66);
    assert(skr_machine_read(&machine, base + sizeof code - 1,
                             bytes, sizeof bytes) == SKR_MACHINE_RANGE);
    assert(bytes[0] == 0x11 && bytes[3] == 0x44);
    assert(skr_machine_write(&machine, ram_base + 1, ram, 3) == SKR_MACHINE_OK);
    assert(ram[0] == 0x11 && ram[1] == 0x11 && ram[2] == 0x22 && ram[3] == 0xfe);

    uint8_t write_only = 0;
    const uint64_t one_way = base - 1;
    assert(skr_machine_map_ram(&machine, one_way, &write_only, 1,
                                SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_write(&machine, one_way, attempted, 1) == SKR_MACHINE_OK);
    assert(write_only == attempted[0]);
    assert(skr_machine_read(&machine, one_way, bytes, 1) == SKR_MACHINE_PERMISSION);
}

static void full_width_physical_addresses(void) {
    SkrMachine machine = {0};
    uint8_t ram[8] = {0};
    const uint64_t base = UINT64_MAX - ((uint64_t)sizeof ram - 1);
    assert(skr_machine_map_ram(&machine, base, ram, sizeof ram,
                                SKR_MACHINE_READ | SKR_MACHINE_WRITE) ==
           SKR_MACHINE_OK);
    const uint64_t pattern = UINT64_C(0xfedcba9876543210);
    assert(skr_machine_write_le(&machine, base, 8, pattern) == SKR_MACHINE_OK);
    static const uint8_t expected[] = {0x10, 0x32, 0x54, 0x76,
                                       0x98, 0xba, 0xdc, 0xfe};
    assert(!memcmp(ram, expected, sizeof ram));
    uint64_t value = 0;
    assert(skr_machine_read_le(&machine, base, 8, &value) == SKR_MACHINE_OK);
    assert(value == pattern);
    assert(skr_machine_read_le(&machine, base + 1, 4, &value) == SKR_MACHINE_OK);
    assert(value == UINT64_C(0x98765432));
    assert(skr_machine_read_le(&machine, UINT64_MAX - 1, 2, &value) ==
           SKR_MACHINE_OK);
    assert(value == UINT64_C(0xfedc));
    assert(skr_machine_read_le(&machine, UINT64_MAX, 1, &value) == SKR_MACHINE_OK);
    assert(value == 0xfe);
    assert(skr_machine_read_le(&machine, UINT64_MAX, 2, &value) ==
           SKR_MACHINE_RANGE);
    assert(value == 0xfe);
    assert(skr_machine_write_le(&machine, UINT64_MAX - 1, 4, 0) ==
           SKR_MACHINE_RANGE);
    assert(!memcmp(ram, expected, sizeof ram));
    assert(skr_machine_write_le(&machine, UINT64_MAX, 1, 0x1234) ==
           SKR_MACHINE_OK && ram[7] == 0x34);
    assert(skr_machine_write_le(&machine, base, 3, 0) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_read_le(&machine, base, 0, &value) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_ram(&machine, UINT64_MAX, ram, 2, SKR_MACHINE_READ) ==
           SKR_MACHINE_RANGE);
    assert(skr_machine_map_ram(&machine, base - 1, ram, 2, SKR_MACHINE_READ) ==
           SKR_MACHINE_OVERLAP);
    assert(skr_machine_map_ram(&machine, base - 1, ram, 1, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, 0, ram, 1, SKR_MACHINE_READ) ==
           SKR_MACHINE_OK);
}

typedef struct TestDevice {
    uint8_t registers[8];
    unsigned reads;
    unsigned writes;
} TestDevice;

static int device_read(void *context, uint64_t offset, uint8_t *bytes,
                        size_t size) {
    TestDevice *device = context;
    ++device->reads;
    if (offset > sizeof device->registers || size > sizeof device->registers - offset ||
        offset == 1)
        return 0;
    memcpy(bytes, device->registers + (size_t)offset, size);
    return 1;
}

static int device_write(void *context, uint64_t offset, const uint8_t *bytes,
                         size_t size) {
    TestDevice *device = context;
    ++device->writes;
    if (offset > sizeof device->registers || size > sizeof device->registers - offset ||
        offset == 1)
        return 0;
    memcpy(device->registers + (size_t)offset, bytes, size);
    return 1;
}

static void mmio_dispatch(void) {
    SkrMachine machine = {0};
    TestDevice device = {{0}, 0, 0};
    const uint64_t base = UINT64_C(0x200000000);
    const unsigned read_write = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    assert(skr_machine_map_mmio(&machine, base, 8, read_write,
                                 &device, device_read, device_write) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&machine, base + 8, 8, SKR_MACHINE_READ,
                                 &device, device_read, NULL) ==
           SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&machine, base + 16, 8, SKR_MACHINE_EXECUTE,
                                 &device, device_read, NULL) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_mmio(&machine, base + 16, 8, read_write,
                                 &device, NULL, device_write) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_mmio(&machine, base + 7, 2, read_write,
                                 &device, device_read, device_write) ==
           SKR_MACHINE_OVERLAP);

    uint64_t value = 0;
    assert(skr_machine_write_le(&machine, base + 2, 4, UINT64_C(0x12345678)) ==
           SKR_MACHINE_OK);
    assert(device.writes == 1 && device.registers[2] == 0x78 &&
           device.registers[5] == 0x12);
    assert(skr_machine_read_le(&machine, base + 2, 4, &value) == SKR_MACHINE_OK);
    assert(device.reads == 1 && value == UINT64_C(0x12345678));

    const uint8_t *span = device.registers;
    uint8_t *writable = device.registers;
    uint8_t output[2] = {0xa5, 0x5a};
    assert(skr_machine_ram_span(&machine, base, 4, SKR_MACHINE_READ, &span) ==
           SKR_MACHINE_NOT_RAM && !span);
    assert(skr_machine_ram_write_span(&machine, base, 4, &writable) ==
           SKR_MACHINE_NOT_RAM && !writable);
    assert(skr_machine_fetch(&machine, base, output, sizeof output) ==
           SKR_MACHINE_PERMISSION);
    assert(skr_machine_read(&machine, base + 7, output, sizeof output) ==
           SKR_MACHINE_RANGE);
    assert(skr_machine_write(&machine, base + 7, output, sizeof output) ==
           SKR_MACHINE_RANGE);
    assert(skr_machine_write(&machine, base + 8, output, sizeof output) ==
           SKR_MACHINE_PERMISSION);
    assert(device.reads == 1 && device.writes == 1);
    assert(output[0] == 0xa5 && output[1] == 0x5a);

    assert(skr_machine_read_le(&machine, base + 1, 1, &value) ==
           SKR_MACHINE_DEVICE_FAULT);
    assert(value == UINT64_C(0x12345678));
    assert(skr_machine_write(&machine, base + 1, output, sizeof output) ==
           SKR_MACHINE_DEVICE_FAULT);
    assert(device.reads == 2 && device.writes == 2 && device.registers[1] == 0);
}

static void mmio_top_of_address_space(void) {
    SkrMachine machine = {0};
    TestDevice device = {{0}, 0, 0};
    uint8_t low[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t low_before[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t payload[8] = {0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6, 0x17, 0x28};
    const uint64_t base = UINT64_MAX - 7;
    const unsigned rw = SKR_MACHINE_READ | SKR_MACHINE_WRITE;
    assert(skr_machine_map_ram(&machine, 0, low, sizeof low, rw) == SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&machine, base, 8, rw, &device,
                                device_read, device_write) == SKR_MACHINE_OK);
    for (unsigned width = 1; width <= 8; width *= 2) {
        const uint64_t valid = UINT64_MAX - (width - 1);
        unsigned reads = device.reads, writes = device.writes;
        uint8_t before[8];
        memcpy(before, device.registers, sizeof before);
        const uint64_t pattern = UINT64_C(0x8877665544332211);
        uint64_t expected = 0, value = 0;
        for (unsigned i = 0; i < width; ++i) {
            const uint8_t byte = (uint8_t)(pattern >> (8 * i));
            before[8 - width + i] = byte;
            expected |= (uint64_t)byte << (8 * i);
        }
        assert(skr_machine_write_le(&machine, valid, width, pattern) == SKR_MACHINE_OK);
        assert(skr_machine_read_le(&machine, valid, width, &value) == SKR_MACHINE_OK);
        assert(value == expected);
        assert(device.reads == ++reads && device.writes == ++writes);
        assert(!memcmp(device.registers, before, sizeof before));
        for (unsigned tail = 1; tail < width; ++tail) {
            const uint64_t overflowing = UINT64_MAX - (tail - 1);
            uint8_t output[8];
            memcpy(output, payload, sizeof output);
            value = pattern;
            assert(skr_machine_read_le(&machine, overflowing, width, &value) == SKR_MACHINE_RANGE);
            assert(value == pattern);
            assert(skr_machine_write_le(&machine, overflowing, width, 0) == SKR_MACHINE_RANGE);
            assert(skr_machine_read(&machine, overflowing, output, width) == SKR_MACHINE_RANGE);
            assert(!memcmp(output, payload, sizeof output));
            assert(skr_machine_write(&machine, overflowing, payload, width) == SKR_MACHINE_RANGE);
            assert(device.reads == reads && device.writes == writes);
            assert(!memcmp(device.registers, before, sizeof before));
            assert(!memcmp(low, low_before, sizeof low));
        }
        assert(skr_machine_map_mmio(&machine, UINT64_MAX, 2, rw, &device,
                                    device_read, device_write) == SKR_MACHINE_RANGE);
        assert(machine.region_count == 2);
        assert(!memcmp(low, low_before, sizeof low));
    }
}

static void bounded_map(void) {
    SkrMachine machine = {0};
    uint8_t ram[SKR_MACHINE_MAX_REGIONS] = {0};
    assert(skr_machine_map_ram(&machine, 0, ram, sizeof ram, 0) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_ram(&machine, 0, ram, sizeof ram, 0x80) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_ram(&machine, 0, NULL, sizeof ram, SKR_MACHINE_READ) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_ram(&machine, 0, ram, 0, SKR_MACHINE_READ) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_machine_map_ram(NULL, 0, ram, 1, SKR_MACHINE_READ) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    for (size_t i = 0; i < sizeof ram; ++i)
        assert(skr_machine_map_ram(&machine, (uint64_t)i * 2, ram + i, 1,
                                    SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(machine.region_count == SKR_MACHINE_MAX_REGIONS);
    assert(skr_machine_map_ram(&machine, 0x100, ram, 1, SKR_MACHINE_READ) ==
           SKR_MACHINE_FULL);
    assert(skr_machine_map_ram(&machine, 0, ram, 1, SKR_MACHINE_READ) ==
           SKR_MACHINE_OVERLAP);
    const uint8_t *span = ram;
    assert(skr_machine_ram_span(&machine, 1, 1, SKR_MACHINE_READ, &span) ==
           SKR_MACHINE_UNMAPPED && !span);
    assert(skr_machine_ram_span(&machine, 0, 0, SKR_MACHINE_READ, &span) ==
           SKR_MACHINE_INVALID_ARGUMENT && !span);
}

int main(void) {
    ram_permissions();
    full_width_physical_addresses();
    mmio_dispatch();
    mmio_top_of_address_space();
    bounded_map();
    puts("Machine RAM, MMIO, permissions and physical bounds: PASS");
    return 0;
}
