/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16_report.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    SkrLinuxDirect16Layout layout = {
        .ram = {{0, 0x10000000, 0x60000000, 0, 0}},
        .ram_count = 1, .total_usable_bytes = 0x60000000,
        .guest_end = 0x60000000, .boot_required_end = 0x04c00000,
        .initrd_address = 0x5ffff000, .initrd_size = 209,
        .e820_count = 3, .installer_capable = 1
    };
    SkrLinuxDirect16Inputs inputs = {
        .kernel = (const uint8_t *)(uintptr_t)0x90000000, .kernel_size = 0x100000,
        .kernel_reservation_size = 0x200000,
        .initramfs = (const uint8_t *)(uintptr_t)0x92000000, .initramfs_size = 209,
        .initramfs_reservation_size = 0x200000, .ram = layout.ram, .ram_count = 1,
        .lease_generation = UINT64_C(0x123456789), .generation = SKR_LINUX_DIRECT16_GENERATION,
        .descriptor_crc32c = 123, .input_crc32c = 456, .lease_digest = {1,2,3,4,5,6,7,8}
    };
    SkrLinuxDirect16Report r;
    assert(skr_linux_direct16_report_init(&r, &inputs, &layout, 0));
    assert(skr_linux_direct16_report_valid(&r));
    assert(r.words[SKR_LD16_R_FLAGS] == (SKR_LINUX_DIRECT16_REPORT_F_LAYOUT |
                                         SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE));
    assert(!r.words[SKR_LD16_R_STATUS] && !r.words[SKR_LD16_R_STORAGE_STATUS]);
    assert(r.words[SKR_LD16_R_DESCRIPTOR_CRC32C] == 123 && r.words[SKR_LD16_R_INPUT_CRC32C] == 456);
    assert(r.words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO] == UINT32_C(0xb0c00000));
    assert(r.words[SKR_LD16_R_LEASE_GENERATION_HI] == 1);
    assert(!memcmp(r.words + SKR_LD16_R_LEASE_DIGEST, inputs.lease_digest, sizeof inputs.lease_digest));

    inputs.storage_service = (const volatile uint8_t *)(uintptr_t)0xd0000000;
    inputs.storage_service_reservation_size = 0x400000;
    inputs.storage_generation = UINT64_C(0xabcdef0000000001);
    assert(skr_linux_direct16_report_init(&r, &inputs, &layout, 7));
    assert(r.words[SKR_LD16_R_STATUS] == 7 && r.words[SKR_LD16_R_STORAGE_GENERATION_LO] == 1);
    assert(r.words[SKR_LD16_R_STORAGE_GENERATION_HI] == UINT32_C(0xabcdef00));
    assert(r.words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO] == UINT32_C(0xd0400000));
    layout.ram[0].backing_physical = UINT64_C(0x100000000);
    layout.ram[0].bytes = layout.total_usable_bytes = layout.guest_end = SKR_LINUX_DIRECT16_TARGET_BYTES;
    layout.target_3gib = 1;
    assert(skr_linux_direct16_report_init(&r, &inputs, &layout, 0));
    assert(r.words[SKR_LD16_R_FLAGS] & SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB);
    assert(r.words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_HI] == 1);
    assert(r.words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO] == UINT32_C(0xc0000000));
    r.words[SKR_LD16_R_STACK_GUARD_OK] = 1;
    assert(!skr_linux_direct16_report_valid(&r));
    assert(skr_linux_direct16_report_finalize(&r) == SKR_LINUX_DIRECT16_OK);
    assert(skr_linux_direct16_report_valid(&r));
    const SkrLinuxDirect16Report saved = r;
    inputs.lease_generation = 0;
    assert(!skr_linux_direct16_report_init(&r, &inputs, &layout, 0));
    inputs.lease_generation = 1;
    layout.ram[0].backing_physical = UINT64_MAX - 1;
    assert(!skr_linux_direct16_report_init(&r, &inputs, &layout, 0));
    assert(!memcmp(&r, &saved, sizeof r));
    puts("Profile16 native report, physical leases and CRC: PASS");
    return 0;
}
