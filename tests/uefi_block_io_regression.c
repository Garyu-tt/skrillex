/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_block_io.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t le(const uint8_t *bytes, unsigned width) {
    uint64_t value = 0;
    for (unsigned byte = 0; byte < width; ++byte)
        value |= (uint64_t)bytes[byte] << (8 * byte);
    return value;
}

static int device_write(void *context, uint64_t offset, const uint8_t *bytes, size_t size) {
    (void)offset;
    (void)bytes;
    (void)size;
    ++*(unsigned *)context;
    return 1;
}

int main(void) {
    enum { B = SKR_UEFI_BLOCK_BYTES, RAM = 0x10000, DEVICE = 0x20000, ROM = 0x30000 };
    uint8_t image[3 * B] = {0}, guest[2 * B], read_only[B] = {0};
    image[B + 0] = 0x45; image[B + 1] = 0x46;
    image[2 * B - 1] = 0xc3; image[2 * B] = 0x55;
    SkrUefiBlockDisk disk = {0};
    assert(!skr_uefi_block_init(&disk, image, sizeof image - 1, 0x1234));
    assert(!disk.image);
    assert(skr_uefi_block_init(&disk, image, sizeof image, 0x1234));

    uint8_t protocol[SKR_UEFI_BLOCK_V1_PROTOCOL_BYTES], media[SKR_UEFI_BLOCK_V1_MEDIA_BYTES];
    const uint64_t media_address = 0x8250100;
    SkrUefiBlockEntrypoints entry = {.reset = 0x10100, .read = 0x10200, .write = 0x10300, .flush = 0x10400};
    memset(protocol, 0xa5, sizeof protocol);
    memset(media, 0xa5, sizeof media);
    assert(!skr_uefi_block_v1_records(&disk, (UINT64_C(1) << 47) - 8, &entry, protocol, media));
    assert(!skr_uefi_block_v1_records(&disk, media_address + 1, &entry, protocol, media));
    for (size_t i = 0; i < sizeof protocol; ++i) assert(protocol[i] == 0xa5);
    for (size_t i = 0; i < sizeof media; ++i) assert(media[i] == 0xa5);

    assert(skr_uefi_block_v1_records(&disk, media_address, &entry, protocol, media));
    assert(le(protocol, 8) == 0x10000 && le(protocol + 8, 8) == media_address);
    assert(le(protocol + 16, 8) == entry.reset && le(protocol + 24, 8) == entry.read);
    assert(le(protocol + 32, 8) == entry.write && le(protocol + 40, 8) == entry.flush);
    assert(le(media, 4) == 0x1234 && le(media + 4, 4) == UINT32_C(0x01000100));
    assert(le(media + 8, 4) == 0 && le(media + 12, 4) == B && le(media + 16, 4) == 1);
    assert(le(media + 20, 4) == 0 && le(media + 24, 8) == 2);

    SkrMachine machine = {0};
    unsigned writes = 0;
    assert(skr_machine_map_ram(&machine, RAM, guest, sizeof guest,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine, ROM, read_only, sizeof read_only, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&machine, DEVICE, B, SKR_MACHINE_WRITE,
                                &writes, NULL, device_write) == SKR_MACHINE_OK);
    memset(guest, 0x5a, sizeof guest);
    assert(skr_uefi_block_read(&disk, &machine, 0, 0, B, RAM) == SKR_EFI_MEDIA_CHANGED);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 0, B + 1, RAM) == SKR_EFI_BAD_BUFFER_SIZE);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, UINT64_MAX, B, RAM) == SKR_EFI_INVALID_PARAMETER);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 2, 2 * B, RAM) == SKR_EFI_INVALID_PARAMETER);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 0, B, DEVICE) == SKR_EFI_INVALID_PARAMETER);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 0, B, ROM) == SKR_EFI_INVALID_PARAMETER);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 0, 2 * B, RAM + 1) == SKR_EFI_INVALID_PARAMETER);
    for (size_t i = 0; i < sizeof guest; ++i) assert(guest[i] == 0x5a);
    assert(!writes && !read_only[0]);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 1, 0, 0) == SKR_EFI_SUCCESS);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 1, B, RAM + 1) == SKR_EFI_SUCCESS);
    assert(!memcmp(guest + 1, image + B, B) && guest[0] == 0x5a && guest[B + 1] == 0x5a);
    assert(skr_uefi_block_read(&disk, &machine, 0x1234, 1, 2 * B, RAM) == SKR_EFI_SUCCESS);
    assert(!memcmp(guest, image + B, 2 * B));
    puts("x64 EFI Block I/O wire layout and preflighted read-only guest RAM: PASS");
    return 0;
}
