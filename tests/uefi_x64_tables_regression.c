/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_x64_tables.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static uint64_t le(const uint8_t *bytes, unsigned count) {
    uint64_t value = 0;
    for (unsigned byte = 0; byte < count; ++byte)
        value |= (uint64_t)bytes[byte] << (8 * byte);
    return value;
}

static void unchanged(const uint8_t *bytes, size_t count) {
    for (size_t i = 0; i < count; ++i) assert(bytes[i] == 0xa5);
}

int main(void) {
    SkrUefiX64SystemPointers p = {
        .vendor = 0x10100, .firmware_revision = UINT32_C(0xaabbccdd),
        .con_in_handle = 0x31, .con_in = 0x10200,
        .con_out_handle = 0x32, .con_out = 0x10300,
        .stderr_handle = 0x32, .stderr_protocol = 0x10300,
        .runtime_services = 0x10400, .boot_services = 0x10500,
        .config_count = 2, .config_table = 0x11000
    };
    uint8_t st[SKR_UEFI_X64_SYSTEM_BYTES];
    memset(st, 0xa5, sizeof st);
    const SkrUefiX64SystemPointers original = p;
    p.config_count = UINT64_MAX;
    assert(!skr_uefi_x64_system_table(&p, st));
    p = original;
    p.config_table = (UINT64_C(1) << 47) - 24;
    assert(!skr_uefi_x64_system_table(&p, st));
    p = original;
    p.con_out = 0;
    assert(!skr_uefi_x64_system_table(&p, st));
    unchanged(st, sizeof st);

    assert(skr_uefi_x64_system_table(&original, st));
    assert(!memcmp(st, "IBI SYST", 8));
    assert(le(st + 8, 4) == 0x20000 && le(st + 12, 4) == 120);
    assert(le(st + 16, 4) == UINT32_C(0xa8ae2d51) && le(st + 20, 4) == 0);
    assert(le(st + 24, 8) == 0x10100 && le(st + 32, 8) == UINT32_C(0xaabbccdd));
    assert(le(st + 40, 8) == 0x31 && le(st + 48, 8) == 0x10200);
    assert(le(st + 56, 8) == 0x32 && le(st + 64, 8) == 0x10300);
    assert(le(st + 72, 8) == 0x32 && le(st + 80, 8) == 0x10300);
    assert(le(st + 88, 8) == 0x10400 && le(st + 96, 8) == 0x10500);
    assert(le(st + 104, 8) == 2 && le(st + 112, 8) == 0x11000);

    uint8_t bs[SKR_UEFI_X64_BOOT_BYTES];
    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT];
    for (unsigned i = 0; i < SKR_UEFI_X64_BOOT_SLOT_COUNT; ++i)
        slots[i] = 0x30000 + 17 * i; /* No function alignment imposed by the ABI. */
    memset(bs, 0xa5, sizeof bs);
    assert(!skr_uefi_x64_boot_table(slots, bs));
    slots[17] = 0;
    const uint64_t original_map = slots[4];
    slots[4] = UINT64_C(1) << 47;
    assert(!skr_uefi_x64_boot_table(slots, bs));
    unchanged(bs, sizeof bs);
    slots[4] = original_map;
    assert(skr_uefi_x64_boot_table(slots, bs));
    assert(!memcmp(bs, "BOOTSERV", 8));
    assert(le(bs + 8, 4) == 0x20000 && le(bs + 12, 4) == 376);
    assert(le(bs + 16, 4) == UINT32_C(0x12a00dee) && le(bs + 20, 4) == 0);
    assert(le(bs + 56, 8) == slots[4] && le(bs + 152, 8) == slots[16]);
    assert(le(bs + 160, 8) == 0 && le(bs + 232, 8) == slots[26]);
    assert(le(bs + 320, 8) == slots[37] && le(bs + 344, 8) == slots[40]);
    assert(le(bs + 368, 8) == slots[43]);
    uint8_t rt[SKR_UEFI_X64_RUNTIME_BYTES];
    memset(rt, 0xa5, sizeof rt);
    const uint64_t original_var = slots[SKR_UEFI_X64_RT_GET_VARIABLE];
    slots[SKR_UEFI_X64_RT_GET_VARIABLE] = 0;
    assert(!skr_uefi_x64_runtime_table(slots, rt));
    slots[SKR_UEFI_X64_RT_GET_VARIABLE] = UINT64_C(1) << 47;
    assert(!skr_uefi_x64_runtime_table(slots, rt));
    unchanged(rt, sizeof rt);
    slots[SKR_UEFI_X64_RT_GET_VARIABLE] = original_var;
    assert(skr_uefi_x64_runtime_table(slots, rt));
    assert(!memcmp(rt, "RUNTSERV", 8));
    assert(le(rt + 8, 4) == 0x20000 && le(rt + 12, 4) == 136);
    assert(le(rt + 16, 4) == UINT32_C(0x2579cc3d) && le(rt + 20, 4) == 0);
    assert(le(rt + 72, 8) == original_var && le(rt + 128, 8) == slots[13]);
    uint8_t img[SKR_UEFI_X64_LOADED_IMAGE_BYTES];
    memset(img, 0xa5, sizeof img);
    assert(!skr_uefi_x64_loaded_image(0, 0x400000, 0x10000, img));
    assert(!skr_uefi_x64_loaded_image(0x20000, 0x400001, 0x10000, img));
    assert(!skr_uefi_x64_loaded_image(0x20000, 0x400000, 0, img));
    assert(!skr_uefi_x64_loaded_image(0x20000, (UINT64_C(1)<<47)-4096, 4097, img));
    unchanged(img, sizeof img);
    assert(skr_uefi_x64_loaded_image(0x20000, 0x400000, 0x10000, img));
    assert(le(img, 8) == 0x1000 && le(img + 16, 8) == 0x20000);
    for (unsigned j = 24; j < 64; ++j) assert(img[j] == 0);
    assert(!le(img + 8, 8) && !le(img + 88, 8));
    assert(le(img + 64, 8) == 0x400000 && le(img + 72, 8) == 0x10000);
    assert(le(img + 80, 4) == 1 && le(img + 84, 4) == 2);
    assert(!memcmp(skr_uefi_x64_loaded_image_guid,
                   "\xa1\x31\x1b\x5b\x62\x95\xd2\x11\x8e\x3f\x00\xa0\xc9\x69\x72\x3b",16));
    puts("x64 EFI System, Boot and Runtime Services tables wire records and CRC32: PASS");
    return 0;
}
