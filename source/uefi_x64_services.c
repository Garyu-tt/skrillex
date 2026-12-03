/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_x64_services.h"
#include <string.h>

enum { CRC_OFFSET = 16 };

/* movabs rax, EFI_UNSUPPORTED; ret */
static const uint8_t unavailable[] = {
    0x48, 0xb8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xc3
};

/* Microsoft x64 ABI: input=RCX, length=RDX, output=R8. Check all non-null
 * and enforce the fixture limit; MMU/runner validates guest memory at every
 * load/store. IEEE CRC32 starts at ~0, updates 8 reflected bits per byte
 * using 0xedb88320, complements before committing the checked 32-bit store.
 * Clobbers only volatile registers; the invalid path returns EFI_INVALID_PARAMETER.
 */
static const uint8_t calculate_crc32[] = {
    0x48, 0x85, 0xc9, 0x74, 0x4e, 0x48, 0x85, 0xd2, 0x74, 0x49,
    0x4d, 0x85, 0xc0, 0x74, 0x44, 0x48, 0x81, 0xfa, 0x00, 0x00,
    0x01, 0x00, 0x77, 0x3b, 0xb8, 0xff, 0xff, 0xff, 0xff, 0x44,
    0x0f, 0xb6, 0x09, 0x44, 0x31, 0xc8, 0x41, 0xba, 0x08, 0x00,
    0x00, 0x00, 0x41, 0x89, 0xc3, 0x41, 0x83, 0xe3, 0x01, 0xd1,
    0xe8, 0x45, 0x85, 0xdb, 0x74, 0x06, 0x81, 0xf0, 0x20, 0x83,
    0xb8, 0xed, 0x41, 0xff, 0xca, 0x75, 0xe7, 0x48, 0xff, 0xc1,
    0x48, 0xff, 0xca, 0x75, 0xd2, 0xf7, 0xd0, 0x41, 0x89, 0x00,
    0x31, 0xc0, 0xc3, 0x48, 0xb8, 0x02, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x80, 0xc3,
};

_Static_assert(sizeof unavailable <= CRC_OFFSET, "UEFI fixture code overlaps");
_Static_assert(CRC_OFFSET + sizeof calculate_crc32 <= SKR_UEFI_X64_SERVICE_CODE_BYTES,
               "UEFI fixture code too large");

int skr_uefi_x64_prepare_services(uint64_t base,
    uint8_t code[SKR_UEFI_X64_SERVICE_CODE_BYTES],
    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT]) {
    const uint64_t low_limit = UINT64_C(1) << 47;
    if (!code || !slots || !base || (base & 15u) ||
        base > low_limit - SKR_UEFI_X64_SERVICE_CODE_BYTES)
        return 0;
    memset(code, 0xf4, SKR_UEFI_X64_SERVICE_CODE_BYTES); /* Stop on unintended padding. */
    memcpy(code, unavailable, sizeof unavailable);
    memcpy(code + CRC_OFFSET, calculate_crc32, sizeof calculate_crc32);
    for (unsigned i = 0; i < SKR_UEFI_X64_BOOT_SLOT_COUNT; ++i)
        slots[i] = i == SKR_UEFI_X64_BS_RESERVED ? 0 : base;
    slots[SKR_UEFI_X64_BS_CALCULATE_CRC32] = base + CRC_OFFSET;
    return 1;
}
