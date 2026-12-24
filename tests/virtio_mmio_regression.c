/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_mmio.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define MMIO_BASE UINT64_C(0x10000000)
#define RAM_BASE UINT64_C(0x100003000)

enum {
    DESCRIPTORS = 0x040,
    AVAILABLE = 0x100,
    USED = 0x180,
    FIRST_HEADER = 0x220,
    FIRST_DATA = 0x280,
    FIRST_STATUS = 0x490,
    SECOND_HEADER = 0x4a0,
    SECOND_DATA = 0x510,
    SECOND_STATUS = 0x720,
    SECTOR_BYTES = 512
};

typedef struct Fixture {
    SkrMachine machine;
    SkrVirtioBlock block;
    SkrVirtioMmio device;
    uint8_t ram[4096];
    uint8_t disk[2 * SECTOR_BYTES];
} Fixture;

static void init(Fixture *fixture) {
    memset(fixture, 0, sizeof *fixture);
    for (size_t byte = 0; byte < sizeof fixture->disk; ++byte)
        fixture->disk[byte] = (uint8_t)(byte * 7u + byte / SECTOR_BYTES);
    assert(skr_virtio_block_init(&fixture->block, fixture->disk, sizeof fixture->disk));
    assert(skr_machine_map_ram(&fixture->machine, RAM_BASE, fixture->ram, sizeof fixture->ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_virtio_mmio_map(&fixture->device, &fixture->machine, MMIO_BASE,
                              &fixture->block) == SKR_MACHINE_OK);
}

static uint32_t reg_read(const Fixture *fixture, unsigned offset) {
    uint64_t value = UINT64_MAX;
    assert(skr_machine_read_le(&fixture->machine, MMIO_BASE + offset, 4,
                                &value) == SKR_MACHINE_OK);
    return (uint32_t)value;
}

static void reg_write(const Fixture *fixture, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&fixture->machine, MMIO_BASE + offset, 4,
                                 value) == SKR_MACHINE_OK);
}

static void rejected_reg_write(const Fixture *fixture, unsigned offset, uint32_t value) {
    assert(skr_machine_write_le(&fixture->machine, MMIO_BASE + offset, 4,
                                 value) == SKR_MACHINE_DEVICE_FAULT);
}

static uint64_t ram_read(const Fixture *fixture, unsigned offset, unsigned width) {
    uint64_t value = 0;
    assert(skr_machine_read_le(&fixture->machine, RAM_BASE + offset, width,
                                &value) == SKR_MACHINE_OK);
    return value;
}

static void ram_write(const Fixture *fixture, unsigned offset, unsigned width, uint64_t value) {
    assert(skr_machine_write_le(&fixture->machine, RAM_BASE + offset, width,
                                 value) == SKR_MACHINE_OK);
}

static void setup_queue(const Fixture *fixture, unsigned used_offset) {
    const unsigned registers[] = {0x080, 0x090, 0x0a0};
    const unsigned offsets[] = {DESCRIPTORS, AVAILABLE, used_offset};
    reg_write(fixture, 0x038, 8);
    for (size_t index = 0; index < sizeof offsets / sizeof offsets[0]; ++index) {
        uint64_t address = RAM_BASE + offsets[index];
        reg_write(fixture, registers[index], (uint32_t)address);
        reg_write(fixture, registers[index] + 4, (uint32_t)(address >> 32));
    }
}

static void request(Fixture *fixture, unsigned first, unsigned header,
                    unsigned data, unsigned status, uint64_t sector) {
    unsigned descriptor = DESCRIPTORS + 16 * first;
    ram_write(fixture, header + 8, 8, sector); /* type and reserved stay zero. */
    ram_write(fixture, descriptor, 8, RAM_BASE + header);
    ram_write(fixture, descriptor + 8, 4, 16);
    ram_write(fixture, descriptor + 12, 2, 1);
    ram_write(fixture, descriptor + 14, 2, first + 1);
    ram_write(fixture, descriptor + 16, 8, RAM_BASE + data);
    ram_write(fixture, descriptor + 24, 4, SECTOR_BYTES);
    ram_write(fixture, descriptor + 28, 2, 3);
    ram_write(fixture, descriptor + 30, 2, first + 2);
    ram_write(fixture, descriptor + 32, 8, RAM_BASE + status);
    ram_write(fixture, descriptor + 40, 4, 1);
    ram_write(fixture, descriptor + 44, 2, 2);
    memset(fixture->ram + data, 0x75, SECTOR_BYTES);
    fixture->ram[status] = 0xff;
}

static void negotiate(Fixture *fixture) {
    reg_write(fixture, 0x070, 1);
    reg_write(fixture, 0x070, 3);
    reg_write(fixture, 0x024, 1);
    reg_write(fixture, 0x020, 1);
    reg_write(fixture, 0x024, 0);
    reg_write(fixture, 0x020, 1u << 5);
    reg_write(fixture, 0x070, 11);
    assert(reg_read(fixture, 0x070) == 11);
}

static void check_discovery_and_register_access(void) {
    Fixture fixture;
    init(&fixture);
    assert(reg_read(&fixture, 0x000) == UINT32_C(0x74726976));
    assert(reg_read(&fixture, 0x004) == 2);
    assert(reg_read(&fixture, 0x008) == 2);
    assert(reg_read(&fixture, 0x00c) == UINT32_C(0x4c524b53));
    assert(reg_read(&fixture, 0x070) == 0 && !skr_virtio_mmio_irq_pending(&fixture.device));
    assert(reg_read(&fixture, 0x034) == 256 && reg_read(&fixture, 0x044) == 0);
    assert(reg_read(&fixture, 0x0fc) == 0);
    assert(reg_read(&fixture, 0x100) == 2 && reg_read(&fixture, 0x104) == 0);
    assert(reg_read(&fixture, 0x010) == (1u << 5));
    reg_write(&fixture, 0x014, 1);
    assert(reg_read(&fixture, 0x010) == 1);
    reg_write(&fixture, 0x014, UINT32_MAX);
    assert(reg_read(&fixture, 0x010) == 0);
    reg_write(&fixture, 0x030, 7);
    assert(reg_read(&fixture, 0x034) == 0 && reg_read(&fixture, 0x044) == 0);
    reg_write(&fixture, 0x0ac, 0);
    assert(reg_read(&fixture, 0x0b0) == UINT32_MAX);
    assert(reg_read(&fixture, 0x0b4) == UINT32_MAX);

    uint64_t unchanged = UINT64_C(0x456789abcdef0);
    assert(skr_machine_read_le(&fixture.machine, MMIO_BASE + 0x100, 1,
                                &unchanged) == SKR_MACHINE_OK && unchanged == 2);
    assert(skr_machine_read_le(&fixture.machine, MMIO_BASE + 0x106, 2,
                                &unchanged) == SKR_MACHINE_OK && unchanged == 0);
    unchanged = UINT64_C(0x456789abcdef0);
    assert(skr_machine_read_le(&fixture.machine, MMIO_BASE + 0x100, 8,
                                &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_read_le(&fixture.machine, MMIO_BASE + 5, 4,
                                &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_read_le(&fixture.machine, MMIO_BASE + 4, 2,
                                &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(skr_machine_read_le(&fixture.machine, MMIO_BASE + 0x050, 4,
                                &unchanged) == SKR_MACHINE_DEVICE_FAULT);
    assert(unchanged == UINT64_C(0x456789abcdef0));
    rejected_reg_write(&fixture, 0x004, 1);
    rejected_reg_write(&fixture, 0x100, 1);
    assert(reg_read(&fixture, 0x004) == 2 && reg_read(&fixture, 0x100) == 2);
    assert(skr_machine_write_le(&fixture.machine, MMIO_BASE + 0x070, 1,
                                 1) == SKR_MACHINE_DEVICE_FAULT);
    assert(reg_read(&fixture, 0x070) == 0);

    SkrVirtioMmio unmapped = {0};
    assert(skr_virtio_mmio_map(&unmapped, &fixture.machine, MMIO_BASE + 1,
                              &fixture.block) == SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_virtio_mmio_map(&unmapped, &fixture.machine, MMIO_BASE,
                              &fixture.block) == SKR_MACHINE_OVERLAP);
    assert(skr_virtio_mmio_map(&fixture.device, &fixture.machine, MMIO_BASE + 0x1000,
                              &fixture.block) == SKR_MACHINE_INVALID_ARGUMENT);
    assert(!unmapped.machine && !skr_virtio_mmio_irq_pending(&unmapped));
}

/* Unsupported feature words must not alias the two implemented words. */
static void check_feature_selector_isolation(void) {
    Fixture f; init(&f);
    reg_write(&f, 0x070, 1); reg_write(&f, 0x070, 3);
    reg_write(&f, 0x024, 0); reg_write(&f, 0x020, 1u << 5);
    reg_write(&f, 0x024, 1); reg_write(&f, 0x020, 1);
    const uint64_t features = f.device.driver_features;
    assert(features == (SKR_VIRTIO_MMIO_F_VERSION_1 | SKR_VIRTIO_BLOCK_F_RO));
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before); memcpy(disk_before, f.disk, sizeof disk_before);
    const uint32_t selectors[] = {2, 32, UINT32_MAX};
    for (unsigned i = 0; i < sizeof selectors / sizeof selectors[0]; ++i) {
        reg_write(&f, 0x014, selectors[i]); assert(reg_read(&f, 0x010) == 0);
        reg_write(&f, 0x024, selectors[i]);
        reg_write(&f, 0x020, 0);
        rejected_reg_write(&f, 0x020, UINT32_MAX);
        assert(f.device.driver_features == features && reg_read(&f, 0x070) == 3);
        assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
    }
    reg_write(&f, 0x070, 11); assert(reg_read(&f, 0x070) == 11);
    rejected_reg_write(&f, 0x020, 0);
    assert(f.device.driver_features == features);
    reg_write(&f, 0x070, 0);
    assert(f.device.driver_features == 0 && f.device.driver_feature_selector == 0 &&
           f.device.device_feature_selector == 0 && reg_read(&f, 0x010) == (1u << 5));
    assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
    negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 1);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && f.ram[FIRST_STATUS] == 0);
    assert(!memcmp(f.ram + FIRST_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before) && reg_read(&f, 0x060) == 1);
}

static void check_negotiation_and_transfer(void) {
    Fixture fixture;
    init(&fixture);
    rejected_reg_write(&fixture, 0x070, 2);
    rejected_reg_write(&fixture, 0x020, 1u << 5);
    rejected_reg_write(&fixture, 0x038, 8);
    assert(reg_read(&fixture, 0x070) == 0);
    reg_write(&fixture, 0x070, 1);
    reg_write(&fixture, 0x070, 3);
    reg_write(&fixture, 0x020, (1u << 5) | (1u << 30));
    reg_write(&fixture, 0x070, 11);
    assert(reg_read(&fixture, 0x070) == 3); /* Unknown feature and missing VERSION_1. */
    reg_write(&fixture, 0x024, 1);
    reg_write(&fixture, 0x020, 1);
    reg_write(&fixture, 0x024, 0);
    reg_write(&fixture, 0x070, 11);
    assert(reg_read(&fixture, 0x070) == 3); /* VERSION_1 alone does not clear unknown bits. */
    reg_write(&fixture, 0x020, 1u << 5);
    reg_write(&fixture, 0x070, 11);
    assert(reg_read(&fixture, 0x070) == 11);
    rejected_reg_write(&fixture, 0x020, 0);
    rejected_reg_write(&fixture, 0x070, 3);
    rejected_reg_write(&fixture, 0x070, 15);
    rejected_reg_write(&fixture, 0x038, 3);
    rejected_reg_write(&fixture, 0x038, 257);
    assert(reg_read(&fixture, 0x070) == 11);

    reg_write(&fixture, 0x030, 1);
    assert(reg_read(&fixture, 0x034) == 0);
    rejected_reg_write(&fixture, 0x038, 8);
    reg_write(&fixture, 0x030, 0);
    request(&fixture, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    request(&fixture, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&fixture, AVAILABLE + 2, 2, 2);
    ram_write(&fixture, AVAILABLE + 4, 2, 0);
    ram_write(&fixture, AVAILABLE + 6, 2, 3);
    setup_queue(&fixture, AVAILABLE);
    rejected_reg_write(&fixture, 0x044, 1); /* Used and available areas overlap. */
    assert(reg_read(&fixture, 0x044) == 0 && ram_read(&fixture, AVAILABLE + 2, 2) == 2);
    setup_queue(&fixture, USED);
    reg_write(&fixture, 0x044, 1);
    assert(reg_read(&fixture, 0x044) == 1);
    /* All queue geometry registers are immutable while ready, even before DRIVER_OK. */
    uint8_t ready_ram[sizeof fixture.ram], ready_disk[sizeof fixture.disk];
    memcpy(ready_ram, fixture.ram, sizeof ready_ram);
    memcpy(ready_disk, fixture.disk, sizeof ready_disk);
    const unsigned geometry_registers[] = {0x038, 0x080, 0x084, 0x090, 0x094, 0x0a0, 0x0a4};
    for (unsigned phase = 0; phase < 2; ++phase) {
        if (phase) reg_write(&fixture, 0x070, 15);
        for (unsigned i = 0; i < sizeof geometry_registers / sizeof geometry_registers[0]; ++i)
            rejected_reg_write(&fixture, geometry_registers[i], i == 0 ? 4 : UINT32_MAX);
        assert(fixture.device.layout.size == 8 &&
               fixture.device.layout.descriptors == RAM_BASE + DESCRIPTORS &&
               fixture.device.layout.available == RAM_BASE + AVAILABLE &&
               fixture.device.layout.used == RAM_BASE + USED);
        assert(reg_read(&fixture, 0x044) == 1 && fixture.device.queue.completed == 0 &&
               !skr_virtio_mmio_irq_pending(&fixture.device));
        assert(!memcmp(ready_ram, fixture.ram, sizeof ready_ram) &&
               !memcmp(ready_disk, fixture.disk, sizeof ready_disk));
        if (!phase) {
            reg_write(&fixture, 0x050, 0);
            assert(ram_read(&fixture, USED + 2, 2) == 0 && fixture.ram[FIRST_STATUS] == 0xff);
        }
    }
    /* Reject QueueReady transitions for an absent queue while queue zero is live. */
    reg_write(&fixture, 0x030, UINT32_MAX);
    assert(reg_read(&fixture, 0x044) == 0);
    rejected_reg_write(&fixture, 0x044, 0);
    rejected_reg_write(&fixture, 0x044, 1);
    rejected_reg_write(&fixture, 0x050, 1);
    assert(fixture.device.ready && fixture.device.queue.completed == 0 &&
           !skr_virtio_mmio_irq_pending(&fixture.device));
    assert(!memcmp(ready_ram, fixture.ram, sizeof ready_ram) &&
           !memcmp(ready_disk, fixture.disk, sizeof ready_disk));
    reg_write(&fixture, 0x030, 0);
    assert(reg_read(&fixture, 0x044) == 1);
    rejected_reg_write(&fixture, 0x050, 1);
    reg_write(&fixture, 0x050, 0);
    assert(ram_read(&fixture, USED + 2, 2) == 2);
    assert(ram_read(&fixture, USED + 4, 4) == 0 && ram_read(&fixture, USED + 8, 4) == 513);
    assert(ram_read(&fixture, USED + 12, 4) == 3 && ram_read(&fixture, USED + 16, 4) == 513);
    assert(!memcmp(fixture.ram + FIRST_DATA, fixture.disk, SECTOR_BYTES));
    assert(!memcmp(fixture.ram + SECOND_DATA, fixture.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(fixture.ram[FIRST_STATUS] == 0 && fixture.ram[SECOND_STATUS] == 0);
    assert(reg_read(&fixture, 0x060) == 1 && skr_virtio_mmio_irq_pending(&fixture.device));
    rejected_reg_write(&fixture, 0x064, 4);
    assert(reg_read(&fixture, 0x060) == 1);
    reg_write(&fixture, 0x064, 1);
    assert(!skr_virtio_mmio_irq_pending(&fixture.device));

    fixture.ram[FIRST_STATUS] = 0xff;
    reg_write(&fixture, 0x050, 0);
    assert(ram_read(&fixture, USED + 2, 2) == 2 && fixture.ram[FIRST_STATUS] == 0xff);
    reg_write(&fixture, 0x044, 0);
    assert(reg_read(&fixture, 0x044) == 0);
    /* Even when queue zero is paused, an absent queue cannot alter its geometry. */
    memcpy(ready_ram, fixture.ram, sizeof ready_ram);
    memcpy(ready_disk, fixture.disk, sizeof ready_disk);
    reg_write(&fixture, 0x030, UINT32_MAX);
    assert(reg_read(&fixture, 0x034) == 0 && reg_read(&fixture, 0x044) == 0);
    for (unsigned i = 0; i < sizeof geometry_registers / sizeof geometry_registers[0]; ++i)
        rejected_reg_write(&fixture, geometry_registers[i], i == 0 ? 4 : UINT32_MAX);
    rejected_reg_write(&fixture, 0x044, 1);
    assert(fixture.device.layout.size == 8 &&
           fixture.device.layout.descriptors == RAM_BASE + DESCRIPTORS &&
           fixture.device.layout.available == RAM_BASE + AVAILABLE &&
           fixture.device.layout.used == RAM_BASE + USED && fixture.device.queue.completed == 2);
    assert(!memcmp(ready_ram, fixture.ram, sizeof ready_ram) &&
           !memcmp(ready_disk, fixture.disk, sizeof ready_disk) && !skr_virtio_mmio_irq_pending(&fixture.device));
    reg_write(&fixture, 0x030, 0);
    assert(reg_read(&fixture, 0x044) == 0);
    ram_write(&fixture, AVAILABLE, 2, 1); /* Suppress used-buffer interrupts. */
    ram_write(&fixture, AVAILABLE + 8, 2, 0);
    ram_write(&fixture, AVAILABLE + 2, 2, 3);
    reg_write(&fixture, 0x050, 0);
    assert(ram_read(&fixture, USED + 2, 2) == 2 && fixture.ram[FIRST_STATUS] == 0xff);
    reg_write(&fixture, 0x044, 1);
    assert(ram_read(&fixture, USED + 2, 2) == 2); /* Resume without resetting the ring. */
    reg_write(&fixture, 0x050, 0);
    assert(ram_read(&fixture, USED + 2, 2) == 3 && fixture.ram[FIRST_STATUS] == 0);
    assert(!skr_virtio_mmio_irq_pending(&fixture.device));
}

/* Repeating QueueReady=1 must neither reset a live ring nor consume work. */
static void check_repeated_queue_ready_preserves_progress(void) {
    for (unsigned suppress = 0; suppress <= 1; ++suppress) {
        Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
        request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
        ram_write(&f, AVAILABLE + 2, 2, 1);
        reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15);
        reg_write(&f, 0x050, 0);
        assert(ram_read(&f, USED + 2, 2) == 1 && f.ram[FIRST_STATUS] == 0);
        assert(reg_read(&f, 0x060) == 1);
        request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
        ram_write(&f, AVAILABLE, 2, suppress);
        ram_write(&f, AVAILABLE + 6, 2, 3);
        ram_write(&f, AVAILABLE + 2, 2, 2);
        uint8_t before[sizeof f.ram]; memcpy(before, f.ram, sizeof before);
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            reg_write(&f, 0x044, 1);
            assert(reg_read(&f, 0x044) == 1 && reg_read(&f, 0x070) == 15);
            assert(reg_read(&f, 0x060) == 1 && !memcmp(before, f.ram, sizeof before));
        }
        reg_write(&f, 0x064, 1);
        reg_write(&f, 0x050, 0);
        assert(ram_read(&f, USED + 2, 2) == 2);
        assert(ram_read(&f, USED + 12, 4) == 3 && ram_read(&f, USED + 16, 4) == 513);
        assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
        assert(f.ram[SECOND_STATUS] == 0);
        assert(reg_read(&f, 0x060) == (suppress ? 0u : 1u));
        memcpy(before, f.ram, sizeof before);
        reg_write(&f, 0x044, 1); reg_write(&f, 0x050, 0);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* A device without shared-memory regions must not disturb live I/O on SHMSel. */
static void check_shm_selector_preserves_live_queue(void) {
    static const uint32_t selectors[] = {0, 1, 0x80000000u, UINT32_MAX};
    Fixture f;
    init(&f);
    negotiate(&f);
    setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1);
    reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(f.ram[FIRST_STATUS] == 0 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3);
    ram_write(&f, AVAILABLE + 2, 2, 2);
    uint8_t before[sizeof f.ram];
    memcpy(before, f.ram, sizeof before);
    for (size_t i = 0; i < sizeof selectors / sizeof selectors[0]; ++i) {
        reg_write(&f, 0x0ac, selectors[i]);
        assert(reg_read(&f, 0x0b0) == UINT32_MAX);
        assert(reg_read(&f, 0x0b4) == UINT32_MAX);
        assert(reg_read(&f, 0x044) == 1 && reg_read(&f, 0x070) == 15);
        assert(reg_read(&f, 0x060) == 1 && skr_virtio_mmio_irq_pending(&f.device));
        assert(!memcmp(before, f.ram, sizeof before));
    }
    reg_write(&f, 0x064, 1);
    reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 2);
    assert(ram_read(&f, USED + 12, 4) == 3 && ram_read(&f, USED + 16, 4) == 513);
    assert(f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(reg_read(&f, 0x060) == 1);
    memcpy(before, f.ram, sizeof before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before));
}

/* QueueSel selects configuration registers, not the notification target. */
static void check_notify_with_absent_queue_selected(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 4, 2, 0);
    ram_write(&f, AVAILABLE + 6, 2, 3);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    ram_write(&f, AVAILABLE + 2, 2, 2);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before);
    memcpy(disk_before, f.disk, sizeof disk_before);
    reg_write(&f, 0x030, UINT32_MAX);
    assert(reg_read(&f, 0x034) == 0 && reg_read(&f, 0x044) == 0);
    for (unsigned retry = 0; retry < 2; ++retry) {
        rejected_reg_write(&f, 0x044, 0);
        rejected_reg_write(&f, 0x050, UINT32_MAX);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    }
    reg_write(&f, 0x064, 1);
    assert(!skr_virtio_mmio_irq_pending(&f.device));
    /* A valid notify still names queue zero, regardless of QueueSel. */
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 2 && ram_read(&f, USED + 2, 2) == 2);
    assert(ram_read(&f, USED + 12, 4) == 3 && ram_read(&f, USED + 16, 4) == 513);
    assert(f.ram[SECOND_STATUS] == 0 && reg_read(&f, 0x060) == 1);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(f.ram + FIRST_DATA, before + FIRST_DATA, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(reg_read(&f, 0x044) == 0);
    reg_write(&f, 0x030, 0);
    assert(reg_read(&f, 0x044) == 1);
    reg_write(&f, 0x064, 1);
    memcpy(before, f.ram, sizeof before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before) && f.device.queue.completed == 2);
    assert(!skr_virtio_mmio_irq_pending(&f.device));
}

/* Malformed MMIO widths and alignment must not acknowledge or consume I/O. */
static void check_live_register_access_faults(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 4, 2, 0);
    ram_write(&f, AVAILABLE + 6, 2, 3);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    ram_write(&f, AVAILABLE + 2, 2, 2);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before); memcpy(disk_before, f.disk, sizeof disk_before);
    const unsigned offsets[] = {0x044, 0x050, 0x064, 0x070};
    const unsigned widths[] = {1, 2, 8};
    for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        for (unsigned j = 0; j < sizeof widths / sizeof widths[0]; ++j)
            assert(skr_machine_write_le(&f.machine, MMIO_BASE + offsets[i], widths[j],
                                        offsets[i] == 0x064 ? 1 : 0) == SKR_MACHINE_DEVICE_FAULT);
        assert(skr_machine_write_le(&f.machine, MMIO_BASE + offsets[i] + 1, 4,
                                    0) == SKR_MACHINE_DEVICE_FAULT);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x044) == 1 &&
               reg_read(&f, 0x070) == 15 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
    }
    /* Malformed reads of live registers must preserve the caller's result and IRQ. */
    const unsigned readable[] = {0x044, 0x060, 0x070};
    const uint64_t sentinel = UINT64_C(0x123456789abcdef0);
    for (unsigned i = 0; i < sizeof readable / sizeof readable[0]; ++i) {
        for (unsigned j = 0; j < sizeof widths / sizeof widths[0]; ++j) {
            uint64_t value = sentinel;
            assert(skr_machine_read_le(&f.machine, MMIO_BASE + readable[i], widths[j],
                                      &value) == SKR_MACHINE_DEVICE_FAULT && value == sentinel);
        }
        uint64_t value = sentinel;
        assert(skr_machine_read_le(&f.machine, MMIO_BASE + readable[i] + 1, 4,
                                  &value) == SKR_MACHINE_DEVICE_FAULT && value == sentinel);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x044) == 1 &&
               reg_read(&f, 0x070) == 15 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
    }
    /* Discovery and SHM registers must remain read-only even during active I/O. */
    const unsigned read_only[] = {0x000, 0x004, 0x008, 0x00c, 0x010, 0x034, 0x060, 0x0b0, 0x0b4, 0x0fc};
    for (unsigned i = 0; i < sizeof read_only / sizeof read_only[0]; ++i) {
        const unsigned offset = read_only[i];
        const uint32_t original = reg_read(&f, offset);
        rejected_reg_write(&f, offset, 0);
        rejected_reg_write(&f, offset, UINT32_MAX);
        assert(reg_read(&f, offset) == original);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x044) == 1 &&
               reg_read(&f, 0x070) == 15 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
    }
    /* Invalid ACKs containing the real USED bit must not clear it.
     * ConfigGeneration is read-only and independent of IRQ acknowledgement. */
    for (unsigned bit = 2; bit < 32; ++bit) {
        rejected_reg_write(&f, 0x064, UINT32_C(1) | (UINT32_C(1) << bit));
        assert(reg_read(&f, 0x060) == 1 && f.device.queue.completed == 1);
    }
    reg_write(&f, 0x064, 2); /* No config IRQ pending. */
    assert(reg_read(&f, 0x060) == 1 && reg_read(&f, 0x0fc) == 0);
    rejected_reg_write(&f, 0x0fc, 1);
    assert(reg_read(&f, 0x0fc) == 0 && reg_read(&f, 0x060) == 1 &&
           f.device.queue.completed == 1 && reg_read(&f, 0x070) == 15);
    assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
    /* Capacity remains immutable while I/O and its interrupt are pending.
     * Exercise every supported aligned subword and every invalid access. */
    const unsigned config_widths[] = {1, 2, 4, 8};
    for (unsigned offset = 0; offset < 12; ++offset) {
        for (unsigned j = 0; j < sizeof config_widths / sizeof config_widths[0]; ++j) {
            const unsigned width = config_widths[j];
            uint64_t value = sentinel;
            const int valid = width <= 4 && offset % width == 0 && offset + width <= 8;
            const SkrMachineStatus status = skr_machine_read_le(&f.machine,
                MMIO_BASE + 0x100 + offset, width, &value);
            if (valid) {
                assert(status == SKR_MACHINE_OK && value == (offset == 0 ? 2u : 0u));
            } else {
                assert(status == SKR_MACHINE_DEVICE_FAULT && value == sentinel);
            }
            assert(skr_machine_write_le(&f.machine, MMIO_BASE + 0x100 + offset,
                                        width, 0) == SKR_MACHINE_DEVICE_FAULT);
            assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1 &&
                   reg_read(&f, 0x070) == 15 && reg_read(&f, 0x044) == 1);
            assert(!memcmp(before, f.ram, sizeof before) &&
                   !memcmp(disk_before, f.disk, sizeof disk_before));
        }
    }
    reg_write(&f, 0x064, 1);
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 2 && f.ram[SECOND_STATUS] == 0 &&
           reg_read(&f, 0x060) == 1);
    assert(ram_read(&f, USED + 12, 4) == 3 && ram_read(&f, USED + 16, 4) == 513);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
}

static void check_malformed_chain_and_reset(int config_first) {
    Fixture fixture;
    init(&fixture);
    negotiate(&fixture);
    setup_queue(&fixture, USED);
    request(&fixture, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&fixture, AVAILABLE + 2, 2, 2);
    ram_write(&fixture, AVAILABLE + 4, 2, 0);
    ram_write(&fixture, AVAILABLE + 6, 2, 8); /* Second head lies outside the queue. */
    reg_write(&fixture, 0x044, 1);
    reg_write(&fixture, 0x070, 15);
    reg_write(&fixture, 0x050, 0);
    assert(ram_read(&fixture, USED + 2, 2) == 1);
    assert(fixture.ram[FIRST_STATUS] == 0);
    assert(reg_read(&fixture, 0x070) == (15 | 64));
    assert(reg_read(&fixture, 0x060) == 3);
    rejected_reg_write(&fixture, 0x064, UINT32_C(0x80000003));
    assert(reg_read(&fixture, 0x060) == 3 && skr_virtio_mmio_irq_pending(&fixture.device));
    assert(ram_read(&fixture, USED + 2, 2) == 1);
    uint8_t fault_ram[sizeof fixture.ram], fault_disk[sizeof fixture.disk];
    memcpy(fault_ram, fixture.ram, sizeof fault_ram);
    memcpy(fault_disk, fixture.disk, sizeof fault_disk);
    if (config_first == 2) {
        /* A combined ACK clears both IRQs, but never clears NEEDS_RESET. */
        for (unsigned retry = 0; retry < 2; ++retry) {
            reg_write(&fixture, 0x064, SKR_VIRTIO_MMIO_IRQ_USED | SKR_VIRTIO_MMIO_IRQ_CONFIG);
            assert(!skr_virtio_mmio_irq_pending(&fixture.device) && reg_read(&fixture, 0x060) == 0);
            assert(reg_read(&fixture, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
            reg_write(&fixture, 0x050, 0);
            assert(fixture.device.queue.completed == 1 && !memcmp(fault_ram, fixture.ram, sizeof fault_ram));
            assert(!memcmp(fault_disk, fixture.disk, sizeof fault_disk));
        }
    } else if (config_first == 3 || config_first == 4) {
        /* Reset with only one of the two fault IRQs acknowledged. */
        const uint32_t first = config_first == 3 ? SKR_VIRTIO_MMIO_IRQ_USED : SKR_VIRTIO_MMIO_IRQ_CONFIG;
        const uint32_t pending = config_first == 3 ? SKR_VIRTIO_MMIO_IRQ_CONFIG : SKR_VIRTIO_MMIO_IRQ_USED;
        reg_write(&fixture, 0x064, first);
        assert(reg_read(&fixture, 0x060) == pending && skr_virtio_mmio_irq_pending(&fixture.device));
        reg_write(&fixture, 0x050, 0);
        assert(reg_read(&fixture, 0x060) == pending && fixture.device.queue.completed == 1);
        assert(reg_read(&fixture, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        assert(!memcmp(fault_ram, fixture.ram, sizeof fault_ram));
        assert(!memcmp(fault_disk, fixture.disk, sizeof fault_disk));
    } else if (config_first >= 0) {
        const uint32_t first = config_first ? SKR_VIRTIO_MMIO_IRQ_CONFIG : SKR_VIRTIO_MMIO_IRQ_USED;
        const uint32_t second = config_first ? SKR_VIRTIO_MMIO_IRQ_USED : SKR_VIRTIO_MMIO_IRQ_CONFIG;
        reg_write(&fixture, 0x064, 0);
        assert(reg_read(&fixture, 0x060) == 3);
        for (unsigned retry = 0; retry < 2; ++retry) {
            reg_write(&fixture, 0x064, first);
            assert(reg_read(&fixture, 0x060) == second && skr_virtio_mmio_irq_pending(&fixture.device));
            reg_write(&fixture, 0x050, 0);
            assert(reg_read(&fixture, 0x060) == second && fixture.device.queue.completed == 1);
            assert(!memcmp(fault_ram, fixture.ram, sizeof fault_ram));
            assert(!memcmp(fault_disk, fixture.disk, sizeof fault_disk));
        }
        reg_write(&fixture, 0x064, second);
        assert(!skr_virtio_mmio_irq_pending(&fixture.device));
        assert(reg_read(&fixture, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
        ram_write(&fixture, AVAILABLE + 6, 2, 0);
        reg_write(&fixture, 0x050, 0);
        assert(ram_read(&fixture, USED + 2, 2) == 1);
    } else {
        /* Reset must clear both latched interrupts even without an acknowledgement. */
        ram_write(&fixture, AVAILABLE + 6, 2, 3);
        memcpy(fault_ram, fixture.ram, sizeof fault_ram);
        reg_write(&fixture, 0x050, 0);
        assert(reg_read(&fixture, 0x060) == 3 && skr_virtio_mmio_irq_pending(&fixture.device));
        assert(fixture.device.queue.completed == 1 && !memcmp(fault_ram, fixture.ram, sizeof fault_ram));
        assert(!memcmp(fault_disk, fixture.disk, sizeof fault_disk));
    }
    reg_write(&fixture, 0x070, 15 | 128);
    assert(reg_read(&fixture, 0x070) == (15 | 64 | 128));
    reg_write(&fixture, 0x014, 1);
    reg_write(&fixture, 0x030, 7);
    /* Reset itself must not write guest RAM or backing storage. */
    memcpy(fault_ram, fixture.ram, sizeof fault_ram);
    for (unsigned retry = 0; retry < 2; ++retry) {
        reg_write(&fixture, 0x070, 0);
        assert(reg_read(&fixture, 0x070) == 0 && reg_read(&fixture, 0x060) == 0);
        assert(!skr_virtio_mmio_irq_pending(&fixture.device));
        assert(fixture.device.queue.completed == 0 && fixture.device.driver_features == 0);
        assert(!memcmp(fault_ram, fixture.ram, sizeof fault_ram));
        assert(!memcmp(fault_disk, fixture.disk, sizeof fault_disk));
    }
    assert(reg_read(&fixture, 0x044) == 0 && reg_read(&fixture, 0x034) == 256);
    assert(reg_read(&fixture, 0x010) == (1u << 5));
    assert(ram_read(&fixture, USED + 2, 2) == 1 && reg_read(&fixture, 0x100) == 2);

    ram_write(&fixture, AVAILABLE + 2, 2, 0);
    negotiate(&fixture);
    setup_queue(&fixture, USED);
    reg_write(&fixture, 0x044, 1);
    assert(ram_read(&fixture, USED + 2, 2) == 0);
    reg_write(&fixture, 0x070, 15);
    reg_write(&fixture, 0x050, 0);
    assert(ram_read(&fixture, USED + 2, 2) == 0 && !skr_virtio_mmio_irq_pending(&fixture.device));
    /* A fresh request must complete after either fault acknowledgement order. */
    request(&fixture, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&fixture, AVAILABLE + 4, 2, 3);
    ram_write(&fixture, AVAILABLE + 2, 2, 1);
    reg_write(&fixture, 0x050, 0);
    assert(fixture.device.queue.completed == 1 && ram_read(&fixture, USED + 2, 2) == 1);
    assert(ram_read(&fixture, USED + 4, 4) == 3 && ram_read(&fixture, USED + 8, 4) == 513);
    assert(fixture.ram[SECOND_STATUS] == 0 && !memcmp(fixture.ram + SECOND_DATA, fixture.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(reg_read(&fixture, 0x070) == 15 && reg_read(&fixture, 0x060) == 1);
    assert(!memcmp(fault_disk, fixture.disk, sizeof fault_disk));
    reg_write(&fixture, 0x064, 1);
    memcpy(fault_ram, fixture.ram, sizeof fault_ram);
    reg_write(&fixture, 0x050, 0);
    assert(!memcmp(fault_ram, fixture.ram, sizeof fault_ram) && fixture.device.queue.completed == 1);
    assert(!skr_virtio_mmio_irq_pending(&fixture.device));
}

/* Suppressing used-ring interrupts must not suppress configuration faults. */
static void check_suppressed_completion_then_fault(void) {
    Fixture f;
    init(&f);
    negotiate(&f);
    setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE, 2, 1); /* VIRTQ_AVAIL_F_NO_INTERRUPT */
    ram_write(&f, AVAILABLE + 2, 2, 2);
    ram_write(&f, AVAILABLE + 4, 2, 0);
    ram_write(&f, AVAILABLE + 6, 2, 8); /* Invalid second head. */
    reg_write(&f, 0x044, 1);
    reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && ram_read(&f, USED + 2, 2) == 1);
    assert(ram_read(&f, USED + 4, 4) == 0 &&
           ram_read(&f, USED + 8, 4) == SECTOR_BYTES + 1);
    assert(f.ram[FIRST_STATUS] == 0 && f.ram[SECOND_STATUS] == 0xff);
    assert(!memcmp(f.ram + FIRST_DATA, f.disk, SECTOR_BYTES));
    assert(reg_read(&f, 0x070) == (15 | SKR_VIRTIO_MMIO_NEEDS_RESET));
    assert(reg_read(&f, 0x060) == SKR_VIRTIO_MMIO_IRQ_CONFIG);
    reg_write(&f, 0x064, SKR_VIRTIO_MMIO_IRQ_USED);
    assert(reg_read(&f, 0x060) == SKR_VIRTIO_MMIO_IRQ_CONFIG);
    reg_write(&f, 0x064, SKR_VIRTIO_MMIO_IRQ_CONFIG);
    assert(!skr_virtio_mmio_irq_pending(&f.device));
    ram_write(&f, AVAILABLE + 6, 2, 3);
    uint8_t before[sizeof f.ram];
    memcpy(before, f.ram, sizeof before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before) &&
           f.device.queue.completed == 1 &&
           !skr_virtio_mmio_irq_pending(&f.device));
    /* A full reset must allow the driver to submit just the unfinished request. */
    reg_write(&f, 0x070, 0);
    assert(reg_read(&f, 0x070) == 0 && reg_read(&f, 0x060) == 0);
    assert(reg_read(&f, 0x044) == 0);
    assert(!memcmp(before, f.ram, sizeof before));
    ram_write(&f, AVAILABLE, 2, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    ram_write(&f, AVAILABLE + 4, 2, 3);
    negotiate(&f);
    setup_queue(&f, USED);
    reg_write(&f, 0x044, 1);
    reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && ram_read(&f, USED + 2, 2) == 1);
    assert(ram_read(&f, USED + 4, 4) == 3 &&
           ram_read(&f, USED + 8, 4) == SECTOR_BYTES + 1);
    assert(f.ram[FIRST_STATUS] == 0 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + FIRST_DATA, before + FIRST_DATA, SECTOR_BYTES));
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(reg_read(&f, 0x060) == SKR_VIRTIO_MMIO_IRQ_USED);
    reg_write(&f, 0x064, SKR_VIRTIO_MMIO_IRQ_USED);
    memcpy(before, f.ram, sizeof before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before) &&
           f.device.queue.completed == 1 && !skr_virtio_mmio_irq_pending(&f.device));
}

/* QueueReady must not write through a host alias of the read-only disk. */
static void check_used_ring_disk_alias(void) {
    const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
    for (unsigned offset = 0; offset <= 512; offset += 512) {
        Fixture f;
        init(&f);
        uint8_t before[sizeof f.disk], ram_before[sizeof f.ram];
        memcpy(before, f.disk, sizeof before);
        assert(skr_machine_map_ram(&f.machine, alias, f.disk, sizeof f.disk,
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        negotiate(&f);
        setup_queue(&f, USED);
        reg_write(&f, 0x0a0, (uint32_t)(alias + offset));
        reg_write(&f, 0x0a4, (uint32_t)((alias + offset) >> 32));
        memcpy(ram_before, f.ram, sizeof ram_before);
        rejected_reg_write(&f, 0x044, 1);
        assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 11);
        assert(!f.device.queue.machine && !skr_virtio_mmio_irq_pending(&f.device));
        assert(!memcmp(f.disk, before, sizeof before));
        assert(!memcmp(f.ram, ram_before, sizeof ram_before));

        setup_queue(&f, USED);
        request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 1);
        ram_write(&f, AVAILABLE + 2, 2, 1);
        reg_write(&f, 0x044, 1);
        reg_write(&f, 0x070, 15);
        reg_write(&f, 0x050, 0);
        assert(ram_read(&f, USED + 2, 2) == 1 && f.ram[FIRST_STATUS] == 0);
        assert(!memcmp(f.ram + FIRST_DATA, before + SECTOR_BYTES, SECTOR_BYTES));
        assert(!memcmp(f.disk, before, sizeof before));
    }
}

/* Test partial overlap and exact adjacency on both sides of the image. */
static void check_used_ring_disk_boundary(void) {
    enum { IMAGE = 0x900, IMAGE_BYTES = 2 * SECTOR_BYTES, RING_BYTES = 68 };
    const unsigned offsets[] = {IMAGE - RING_BYTES + 4, IMAGE + IMAGE_BYTES - 4,
                                IMAGE - RING_BYTES, IMAGE + IMAGE_BYTES};
    for (unsigned i = 0; i < 4; ++i) {
        Fixture f;
        init(&f);
        memcpy(f.ram + IMAGE, f.disk, IMAGE_BYTES);
        assert(skr_virtio_block_init(&f.block, f.ram + IMAGE, IMAGE_BYTES));
        negotiate(&f);
        setup_queue(&f, offsets[i]);
        request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 1);
        ram_write(&f, AVAILABLE + 2, 2, 1);
        uint8_t before[sizeof f.ram];
        memcpy(before, f.ram, sizeof before);
        if (i < 2) {
            rejected_reg_write(&f, 0x044, 1);
            assert(reg_read(&f, 0x044) == 0 && !f.device.queue.machine);
            assert(!memcmp(f.ram, before, sizeof before));
            setup_queue(&f, USED);
        }
        unsigned used = i < 2 ? USED : offsets[i];
        reg_write(&f, 0x044, 1);
        reg_write(&f, 0x070, 15);
        reg_write(&f, 0x050, 0);
        assert(ram_read(&f, used + 2, 2) == 1 && f.ram[FIRST_STATUS] == 0);
        assert(!memcmp(f.ram + FIRST_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
        assert(!memcmp(f.ram + IMAGE, f.disk, IMAGE_BYTES));
        reg_write(&f, 0x050, 0);
        assert(ram_read(&f, used + 2, 2) == 1);
    }
}

/* Reject a disk alias without losing paused queue progress or pending IRQ. */
static void check_paused_disk_alias_refusal(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
    assert(skr_machine_map_ram(&f.machine, alias, f.disk, sizeof f.disk,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 1 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    reg_write(&f, 0x044, 0);
    reg_write(&f, 0x0a0, (uint32_t)alias); reg_write(&f, 0x0a4, (uint32_t)(alias >> 32));
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before); memcpy(disk_before, f.disk, sizeof disk_before);
    rejected_reg_write(&f, 0x044, 1);
    assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 15);
    assert(reg_read(&f, 0x060) == 1 && f.device.queue.completed == 1);
    assert(!memcmp(f.ram, before, sizeof before) && !memcmp(f.disk, disk_before, sizeof disk_before));
    setup_queue(&f, USED); reg_write(&f, 0x044, 1);
    assert(ram_read(&f, USED + 2, 2) == 1);
    reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 2 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(f.disk, disk_before, sizeof disk_before));
    memcpy(before, f.ram, sizeof before); reg_write(&f, 0x050, 0);
    assert(!memcmp(f.ram, before, sizeof before));
}

/* A read-only used-ring mapping must be rejected before any queue write. */
static void check_readonly_used_ring_refusal(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    uint8_t read_only[128], before[sizeof read_only], ram_before[sizeof f.ram];
    memset(read_only, 0xa7, sizeof read_only);
    memcpy(before, read_only, sizeof before);
    const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
    assert(skr_machine_map_ram(&f.machine, alias, read_only, sizeof read_only,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 1);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x0a0, (uint32_t)alias);
    reg_write(&f, 0x0a4, (uint32_t)(alias >> 32));
    memcpy(ram_before, f.ram, sizeof ram_before);
    rejected_reg_write(&f, 0x044, 1);
    assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 11);
    assert(!f.device.queue.machine && !skr_virtio_mmio_irq_pending(&f.device));
    assert(!memcmp(read_only, before, sizeof before));
    assert(!memcmp(f.ram, ram_before, sizeof ram_before));
    setup_queue(&f, USED);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 1 && f.ram[FIRST_STATUS] == 0);
    assert(!memcmp(f.ram + FIRST_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(read_only, before, sizeof before));
    memcpy(ram_before, f.ram, sizeof ram_before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(f.ram, ram_before, sizeof ram_before));
}

/* A failed split-ring reconfiguration must keep paused progress and IRQ. */
static void check_paused_unreadable_driver_ring(void) {
    for (unsigned reg = 0x080; reg <= 0x0a0; reg += 0x10) {
        Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
        uint8_t write_only[128], alias_before[sizeof write_only], before[sizeof f.ram];
        const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
        memset(write_only, 0x9b, sizeof write_only);
        memcpy(alias_before, write_only, sizeof alias_before);
        assert(skr_machine_map_ram(&f.machine, alias, write_only, sizeof write_only,
                                   (reg == 0x0a0 ? SKR_MACHINE_READ : SKR_MACHINE_WRITE)) == SKR_MACHINE_OK);
        request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
        ram_write(&f, AVAILABLE + 2, 2, 1);
        reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
        ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
        reg_write(&f, 0x044, 0);
        reg_write(&f, reg, (uint32_t)alias);
        reg_write(&f, reg + 4, (uint32_t)(alias >> 32));
        memcpy(before, f.ram, sizeof before);
        rejected_reg_write(&f, 0x044, 1);
        assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 15);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(!memcmp(alias_before, write_only, sizeof alias_before));
        setup_queue(&f, USED); reg_write(&f, 0x044, 1);
        assert(ram_read(&f, USED + 2, 2) == 1);
        reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
        assert(ram_read(&f, USED + 2, 2) == 2 && f.ram[SECOND_STATUS] == 0);
        assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
        assert(!memcmp(alias_before, write_only, sizeof alias_before));
        assert(reg_read(&f, 0x060) == 1);
        memcpy(before, f.ram, sizeof before); reg_write(&f, 0x050, 0);
        assert(!memcmp(before, f.ram, sizeof before));
    }
}

/* Distinct guest addresses can still alias a live queue's host memory. */
static void check_paused_ring_host_alias(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
    assert(skr_machine_map_ram(&f.machine, alias, f.ram + DESCRIPTORS, 128,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    reg_write(&f, 0x044, 0);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before);
    memcpy(disk_before, f.disk, sizeof disk_before);
    for (unsigned reg = 0x090; reg <= 0x0a0; reg += 0x10) {
        reg_write(&f, reg, (uint32_t)alias); reg_write(&f, reg + 4, (uint32_t)(alias >> 32));
        rejected_reg_write(&f, 0x044, 1);
        assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 15);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(!memcmp(disk_before, f.disk, sizeof disk_before));
        setup_queue(&f, USED);
    }
    reg_write(&f, 0x044, 1);
    assert(ram_read(&f, USED + 2, 2) == 1);
    reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 2 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(reg_read(&f, 0x060) == 1);
    memcpy(before, f.ram, sizeof before); reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before));
}

/* Misaligned queue reactivation preserves pending progress. */
static void check_paused_misaligned_ring(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    reg_write(&f, 0x044, 0);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before);
    memcpy(disk_before, f.disk, sizeof disk_before);
    const unsigned regs[] = {0x080, 0x090, 0x0a0};
    const uint64_t addrs[] = {RAM_BASE + DESCRIPTORS, RAM_BASE + AVAILABLE, RAM_BASE + USED};
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned reg = regs[i];
        const uint64_t alias = addrs[i] + 1;
        reg_write(&f, reg, (uint32_t)alias); reg_write(&f, reg + 4, (uint32_t)(alias >> 32));
        rejected_reg_write(&f, 0x044, 1);
        assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 15);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(!memcmp(disk_before, f.disk, sizeof disk_before));
        setup_queue(&f, USED);
    }
    reg_write(&f, 0x044, 1);
    assert(ram_read(&f, USED + 2, 2) == 1);
    reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 2 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(reg_read(&f, 0x060) == 1);
    memcpy(before, f.ram, sizeof before); reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before));
}

/* A mapping one byte shorter than any ring must preserve paused progress. */
static void check_paused_truncated_ring(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    reg_write(&f, 0x044, 0);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before);
    memcpy(disk_before, f.disk, sizeof disk_before);
    const unsigned regs[] = {0x080, 0x090, 0x0a0};
    const size_t sizes[] = {127, 19, 67};
    uint8_t truncated[3][128], saved[sizeof truncated];
    memset(truncated, 0xa5, sizeof truncated);
    memcpy(saved, truncated, sizeof saved);
    for (unsigned i = 0; i < 3; ++i) {
        const unsigned reg = regs[i];
        const uint64_t alias = RAM_BASE + UINT64_C(0x10000) + i * 0x100;
        assert(skr_machine_map_ram(&f.machine, alias, truncated[i], sizes[i],
                                   SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
        reg_write(&f, reg, (uint32_t)alias); reg_write(&f, reg + 4, (uint32_t)(alias >> 32));
        rejected_reg_write(&f, 0x044, 1);
        assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 15);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(!memcmp(disk_before, f.disk, sizeof disk_before));
        assert(!memcmp(saved, truncated, sizeof saved));
        setup_queue(&f, USED);
    }
    reg_write(&f, 0x044, 1);
    assert(ram_read(&f, USED + 2, 2) == 1);
    reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 2 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(reg_read(&f, 0x060) == 1);
    memcpy(before, f.ram, sizeof before); reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before));
    assert(!memcmp(saved, truncated, sizeof saved));
}

/* Repeated reactivation refusal for a read-only used ring must not consume pending work. */
static void check_paused_readonly_used_ring(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    reg_write(&f, 0x044, 0);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before);
    memcpy(disk_before, f.disk, sizeof disk_before);
    uint8_t read_only[68], saved[sizeof read_only];
    memset(read_only, 0x6b, sizeof read_only);
    memcpy(saved, read_only, sizeof saved);
    const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
    assert(skr_machine_map_ram(&f.machine, alias, read_only, sizeof read_only,
                               SKR_MACHINE_READ) == SKR_MACHINE_OK);
    reg_write(&f, 0x0a0, (uint32_t)alias); reg_write(&f, 0x0a4, (uint32_t)(alias >> 32));
    for (unsigned retry = 0; retry < 2; ++retry) {
        rejected_reg_write(&f, 0x044, 1);
        reg_write(&f, 0x050, 0);
        assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x070) == 15);
        assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
        assert(!memcmp(before, f.ram, sizeof before));
        assert(!memcmp(disk_before, f.disk, sizeof disk_before));
        assert(!memcmp(saved, read_only, sizeof saved));
    }
    /* Accessing an absent queue must not alter the paused queue or its IRQ. */
    const SkrVirtioSplitLayout refused_layout = f.device.layout;
    const SkrVirtioSplitLayout committed_layout = f.device.queue.layout;
    reg_write(&f, 0x030, 1);
    assert(reg_read(&f, 0x034) == 0 && reg_read(&f, 0x044) == 0);
    rejected_reg_write(&f, 0x044, 1);
    rejected_reg_write(&f, 0x044, 0);
    rejected_reg_write(&f, 0x050, 1);
    /* Configuration writes to the absent queue must not leak into queue zero. */
    rejected_reg_write(&f, 0x038, 16);
    const unsigned address_registers[] = {0x080, 0x084, 0x090, 0x094, 0x0a0, 0x0a4};
    for (unsigned i = 0; i < sizeof address_registers / sizeof address_registers[0]; ++i)
        rejected_reg_write(&f, address_registers[i], UINT32_C(0xdeadbeef));
    assert(f.device.layout.size == refused_layout.size &&
           f.device.layout.descriptors == refused_layout.descriptors &&
           f.device.layout.available == refused_layout.available &&
           f.device.layout.used == refused_layout.used);
    assert(f.device.queue.layout.size == committed_layout.size &&
           f.device.queue.layout.descriptors == committed_layout.descriptors &&
           f.device.queue.layout.available == committed_layout.available &&
           f.device.queue.layout.used == committed_layout.used);
    assert(reg_read(&f, 0x060) == SKR_VIRTIO_MMIO_IRQ_USED);
    assert(f.device.queue.completed == 1);
    assert(!memcmp(before, f.ram, sizeof before));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(!memcmp(saved, read_only, sizeof saved));
    reg_write(&f, 0x030, 0);
    /* Acknowledge the previous completion while the queue is still paused.
     * Another refused activation and notification cannot recreate that IRQ. */
    reg_write(&f, 0x064, 1);
    assert(reg_read(&f, 0x060) == 0);
    rejected_reg_write(&f, 0x044, 1);
    reg_write(&f, 0x050, 0);
    assert(reg_read(&f, 0x044) == 0 && reg_read(&f, 0x060) == 0);
    assert(f.device.queue.completed == 1);
    assert(!memcmp(before, f.ram, sizeof before));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(!memcmp(saved, read_only, sizeof saved));
    setup_queue(&f, USED);
    reg_write(&f, 0x044, 1);
    assert(ram_read(&f, USED + 2, 2) == 1);
    assert(reg_read(&f, 0x060) == 0); reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 2 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, f.disk + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(reg_read(&f, 0x060) == 1);
    memcpy(before, f.ram, sizeof before); reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before));
    assert(!memcmp(saved, read_only, sizeof saved));
}

/* Reset after an image-alias refusal must clear the rejected layout. */
static void check_disk_alias_reset_recovery(void) {
    Fixture f;
    init(&f);
    const uint64_t alias = RAM_BASE + UINT64_C(0x10000);
    assert(skr_machine_map_ram(&f.machine, alias, f.disk, sizeof f.disk,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    negotiate(&f);
    setup_queue(&f, USED);
    reg_write(&f, 0x0a0, (uint32_t)alias);
    reg_write(&f, 0x0a4, (uint32_t)(alias >> 32));
    uint8_t disk_before[sizeof f.disk], ram_before[sizeof f.ram];
    memcpy(disk_before, f.disk, sizeof disk_before);
    memcpy(ram_before, f.ram, sizeof ram_before);
    rejected_reg_write(&f, 0x044, 1);
    rejected_reg_write(&f, 0x070, 15);
    reg_write(&f, 0x070, 0);
    assert(reg_read(&f, 0x070) == 0 && reg_read(&f, 0x044) == 0);
    assert(reg_read(&f, 0x060) == 0 && !f.device.queue.machine);
    assert(!memcmp(f.disk, disk_before, sizeof disk_before));
    assert(!memcmp(f.ram, ram_before, sizeof ram_before));
    negotiate(&f);
    rejected_reg_write(&f, 0x044, 1); /* Old configuration must not survive reset. */
    setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 1);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1);
    reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(ram_read(&f, USED + 2, 2) == 1 && f.ram[FIRST_STATUS] == 0);
    assert(!memcmp(f.ram + FIRST_DATA, disk_before + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(f.disk, disk_before, sizeof disk_before));
    assert(reg_read(&f, 0x060) == SKR_VIRTIO_MMIO_IRQ_USED);
    reg_write(&f, 0x064, SKR_VIRTIO_MMIO_IRQ_USED);
    memcpy(ram_before, f.ram, sizeof ram_before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(f.ram, ram_before, sizeof ram_before));
    assert(!skr_virtio_mmio_irq_pending(&f.device));
}

/* Driver FAILED must freeze pending work until a full device reset. */
static void check_failed_queue_reset(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before); memcpy(disk_before, f.disk, sizeof disk_before);
    reg_write(&f, 0x070, 15 | SKR_VIRTIO_MMIO_FAILED);
    rejected_reg_write(&f, 0x070, 15);
    reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && reg_read(&f, 0x060) == 1);
    reg_write(&f, 0x044, 0);
    rejected_reg_write(&f, 0x044, 1);
    rejected_reg_write(&f, 0x038, 16);
    reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
    assert(!skr_virtio_mmio_irq_pending(&f.device) && f.device.queue.completed == 1);
    assert(f.ram[SECOND_STATUS] == 0xff && !memcmp(before, f.ram, sizeof before));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    reg_write(&f, 0x070, 0);
    assert(!f.device.queue.machine && reg_read(&f, 0x070) == 0 && reg_read(&f, 0x060) == 0);
    assert(!memcmp(before, f.ram, sizeof before));
    negotiate(&f); setup_queue(&f, USED);
    ram_write(&f, AVAILABLE + 4, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 1 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, disk_before + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before));
    assert(reg_read(&f, 0x060) == 1);
    reg_write(&f, 0x064, 1); memcpy(before, f.ram, sizeof before);
    reg_write(&f, 0x050, 0);
    assert(!memcmp(before, f.ram, sizeof before) && !skr_virtio_mmio_irq_pending(&f.device));
}

/* Feature selector changes are harmless during live I/O; writes remain frozen. */
static void check_live_feature_selector_isolation(void) {
    Fixture f; init(&f); negotiate(&f); setup_queue(&f, USED);
    request(&f, 0, FIRST_HEADER, FIRST_DATA, FIRST_STATUS, 0);
    ram_write(&f, AVAILABLE + 2, 2, 1);
    reg_write(&f, 0x044, 1); reg_write(&f, 0x070, 15); reg_write(&f, 0x050, 0);
    request(&f, 3, SECOND_HEADER, SECOND_DATA, SECOND_STATUS, 1);
    ram_write(&f, AVAILABLE + 6, 2, 3); ram_write(&f, AVAILABLE + 2, 2, 2);
    uint8_t before[sizeof f.ram], disk_before[sizeof f.disk];
    memcpy(before, f.ram, sizeof before); memcpy(disk_before, f.disk, sizeof disk_before);
    const uint32_t selectors[] = {0, 1, 2, 32, UINT32_MAX};
    const uint32_t values[] = {0, 1, UINT32_MAX};
    const uint64_t features = f.device.driver_features;
    for (size_t i = 0; i < sizeof selectors / sizeof selectors[0]; ++i) {
        reg_write(&f, 0x014, selectors[i]);
        assert(reg_read(&f, 0x010) == (i == 0 ? 1u << 5 : i == 1 ? 1u : 0u));
        reg_write(&f, 0x024, selectors[i]);
        for (size_t j = 0; j < sizeof values / sizeof values[0]; ++j) {
            rejected_reg_write(&f, 0x020, values[j]);
            assert(f.device.driver_features == features && f.device.queue.completed == 1);
            assert(reg_read(&f, 0x070) == 15 && reg_read(&f, 0x060) == 1);
            assert(!memcmp(before, f.ram, sizeof before) && !memcmp(disk_before, f.disk, sizeof disk_before));
        }
    }
    reg_write(&f, 0x064, 1); reg_write(&f, 0x050, 0);
    assert(f.device.queue.completed == 2 && f.ram[SECOND_STATUS] == 0);
    assert(!memcmp(f.ram + SECOND_DATA, disk_before + SECTOR_BYTES, SECTOR_BYTES));
    assert(!memcmp(disk_before, f.disk, sizeof disk_before) && reg_read(&f, 0x060) == 1);
}

int main(void) {
    check_discovery_and_register_access();
    check_feature_selector_isolation();
    check_live_feature_selector_isolation();
    check_negotiation_and_transfer();
    check_repeated_queue_ready_preserves_progress();
    check_shm_selector_preserves_live_queue();
    check_notify_with_absent_queue_selected();
    check_live_register_access_faults();
    check_malformed_chain_and_reset(0);
    check_malformed_chain_and_reset(1);
    check_malformed_chain_and_reset(-1);
    check_malformed_chain_and_reset(2);
    check_malformed_chain_and_reset(3);
    check_malformed_chain_and_reset(4);
    check_suppressed_completion_then_fault();
    check_used_ring_disk_alias();
    check_used_ring_disk_boundary();
    check_paused_disk_alias_refusal();
    check_readonly_used_ring_refusal();
    check_paused_unreadable_driver_ring();
    check_paused_ring_host_alias();
    check_paused_misaligned_ring();
    check_paused_truncated_ring();
    check_paused_readonly_used_ring();
    check_disk_alias_reset_recovery();
    check_failed_queue_reset();
    puts("VirtIO-MMIO modern block negotiation, transfer, IRQ and reset: PASS");
    return 0;
}
