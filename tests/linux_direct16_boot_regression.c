/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16_boot.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PAGE = SKR_LINUX_DIRECT16_PAGE_BYTES,
    LOW_SIZE = SKR_LINUX_DIRECT16_KERNEL_BASE + SKR_LINUX_DIRECT16_ALIGNMENT,
    HIGH_SIZE = SKR_LINUX_DIRECT16_ALIGNMENT,
    PAYLOAD = 0xa00
};
#define HIGH_BASE UINT32_C(0xc0000000)

/* Exercise the scatter writer with compact backing views and a high initrd.
 * The large-memory layout planner is covered by linux_direct16_layout_regression. */
static uint8_t low[LOW_SIZE], high[HIGH_SIZE];
static uint8_t image[PAYLOAD + PAGE] = {
    [0x1f1] = 4, [0x1f5] = 1, [0x1fe] = 0x55, [0x1ff] = 0xaa,
    [0x200] = 0xeb, [0x201] = 0x6a, [0x202] = 'H', 'd', 'r', 'S',
    [0x206] = 15, [0x207] = 2, [0x211] = 1,
    [0x22c] = 0xff, 0xff, 0xff, 0xff,
    [0x233] = 1, [0x234] = 1, [0x236] = 1, [0x262] = 0x20,
    [PAYLOAD] = 0x31, [PAYLOAD + 0x200] = 0x90, [PAYLOAD + PAGE - 1] = 0xfa
};
static const uint8_t ramdisk[PAGE + 1] = {0x65, [PAGE] = 0x12};
static const char command[] = "console=ttyS0";

int main(void) {
    SkrLinuxDirect16Layout plan = {
        .ram = {{0, UINT64_C(0x100000000), LOW_SIZE, 0, 0},
                {HIGH_BASE, UINT64_C(0x200000000), HIGH_SIZE, 0, 0}},
        .ram_count = 2, .total_usable_bytes = LOW_SIZE + HIGH_SIZE,
        .guest_end = HIGH_BASE + HIGH_SIZE, .boot_required_end = LOW_SIZE,
        .initrd_address = HIGH_BASE, .initrd_size = sizeof ramdisk,
        .e820 = {{0, 0xa0000, 1}, {0xa0000, 0x60000, 2},
                 {0x100000, LOW_SIZE - 0x100000, 1},
                 {LOW_SIZE, HIGH_BASE - LOW_SIZE, 2}, {HIGH_BASE, HIGH_SIZE, 1}},
        .e820_count = 5
    };
    const uint32_t pd[] = {SKR_LINUX_DIRECT16_PD0, SKR_LINUX_DIRECT16_PD1,
                           SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3};
    plan.tables.pml4[0] = SKR_LINUX_DIRECT16_PDPT | 3u;
    for (size_t i = 0; i < 4; ++i) plan.tables.pdpt[i] = pd[i] | 3u;
    for (size_t i = 0; i < LOW_SIZE / HIGH_SIZE; ++i)
        plan.tables.pd[0][i] = i * HIGH_SIZE | 0x83u;
    plan.tables.pd[3][0] = HIGH_BASE | 0x83u;
    SkrLinuxDirect16BackingView views[] = {
        {plan.ram[0].backing_physical, low, LOW_SIZE},
        {plan.ram[1].backing_physical, high, HIGH_SIZE}
    };
    SkrLinuxDirect16Inputs in = {
        .kernel = image, .kernel_size = sizeof image, .kernel_reservation_size = sizeof image,
        .initramfs = ramdisk, .initramfs_size = sizeof ramdisk,
        .initramfs_reservation_size = sizeof ramdisk, .ram = plan.ram, .ram_count = 2
    };

    char line[PAGE];
    memset(line, 'x', sizeof line);
    assert(!skr_linux_direct16_populate(&plan, views, &in, line));
    assert(!skr_linux_direct16_populate(&plan, views, &in, NULL));
    --views[1].size;
    assert(!skr_linux_direct16_populate(&plan, views, &in, command));
    ++views[1].size;
    --in.kernel_size;
    assert(!skr_linux_direct16_populate(&plan, views, &in, command));
    ++in.kernel_size;
    plan.initrd_address = SKR_LINUX_DIRECT16_KERNEL_BASE;
    assert(!skr_linux_direct16_populate(&plan, views, &in, command));
    plan.initrd_address = HIGH_BASE;
    assert(!low[SKR_LINUX_DIRECT16_PML4] && !low[SKR_LINUX_DIRECT16_BOOT_PARAMS + 0x1e8]);
    assert(!low[SKR_LINUX_DIRECT16_KERNEL_BASE] && !high[0]);

    assert(skr_linux_direct16_populate(&plan, views, &in, command));
    assert(!memcmp(low + SKR_LINUX_DIRECT16_KERNEL_BASE, image + PAYLOAD, PAGE));
    assert(!memcmp(high, ramdisk, sizeof ramdisk));
    assert(!memcmp(low + SKR_LINUX_DIRECT16_COMMAND_LINE, command, sizeof command));
    const uint8_t *params = low + SKR_LINUX_DIRECT16_BOOT_PARAMS;
    assert(skr_linux_direct16_load_le32(params + 0x218) == HIGH_BASE);
    assert(skr_linux_direct16_load_le32(params + 0x21c) == sizeof ramdisk);
    assert(skr_linux_direct16_load_le32(params + 0x228) == SKR_LINUX_DIRECT16_COMMAND_LINE);
    assert(params[0x1e8] == plan.e820_count);
    for (size_t i = 0; i < plan.e820_count; ++i) {
        const uint8_t *entry = params + 0x2d0 + 20 * i;
        assert(skr_linux_direct16_load_le64(entry) == plan.e820[i].address);
        assert(skr_linux_direct16_load_le64(entry + 8) == plan.e820[i].size);
        assert(skr_linux_direct16_load_le32(entry + 16) == plan.e820[i].type);
    }
    assert(skr_linux_direct16_load_le64(low + SKR_LINUX_DIRECT16_GDT + 16) ==
           UINT64_C(0x00af9b000000ffff));
    assert(skr_linux_direct16_load_le64(low + SKR_LINUX_DIRECT16_GDT + 24) ==
           UINT64_C(0x00cf93000000ffff));
    assert(skr_linux_direct16_load_le64(low + SKR_LINUX_DIRECT16_PML4) == plan.tables.pml4[0]);
    for (size_t i = 0; i < 4; ++i) {
        assert(skr_linux_direct16_load_le64(low + SKR_LINUX_DIRECT16_PDPT + 8 * i) ==
               plan.tables.pdpt[i]);
        for (size_t j = 0; j < SKR_LINUX_DIRECT16_PD_ENTRIES; ++j)
            assert(skr_linux_direct16_load_le64(low + pd[i] + 8 * j) == plan.tables.pd[i][j]);
    }
    for (size_t i = 0x10000; i < SKR_LINUX_DIRECT16_PML4; ++i) assert(!low[i]);
    puts("Profile16 boot tables, low memory, bzImage and sparse initrd: PASS");
    return 0;
}
