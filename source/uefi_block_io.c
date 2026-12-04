/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_block_io.h"

#include <string.h>

static int whole_disk(const uint8_t *image, size_t size) {
    return image && size && size % SKR_UEFI_BLOCK_BYTES == 0;
}

static int low_guest_address(uint64_t address) {
    return address && address < (UINT64_C(1) << 47);
}

static void write_le(uint8_t *out, unsigned width, uint64_t value) {
    for (unsigned byte = 0; byte < width; ++byte) {
        out[byte] = (uint8_t)value;
        value >>= 8;
    }
}

int skr_uefi_block_init(SkrUefiBlockDisk *disk, const uint8_t *image,
                        size_t size, uint32_t media_id) {
    if (!disk || !whole_disk(image, size)) return 0;
    *disk = (SkrUefiBlockDisk){.image = image, .size = size, .media_id = media_id};
    return 1;
}

int skr_uefi_block_v1_records(const SkrUefiBlockDisk *disk, uint64_t guest_media,
                              const SkrUefiBlockEntrypoints *guest_entry,
                              uint8_t protocol[SKR_UEFI_BLOCK_V1_PROTOCOL_BYTES],
                              uint8_t media[SKR_UEFI_BLOCK_V1_MEDIA_BYTES]) {
    if (!disk || !whole_disk(disk->image, disk->size) || !guest_entry ||
        !protocol || !media || !low_guest_address(guest_media) || (guest_media & 7) ||
        !low_guest_address(guest_media + SKR_UEFI_BLOCK_V1_MEDIA_BYTES - 1) ||
        !low_guest_address(guest_entry->reset) || !low_guest_address(guest_entry->read) ||
        !low_guest_address(guest_entry->write) || !low_guest_address(guest_entry->flush))
        return 0;

    memset(protocol, 0, SKR_UEFI_BLOCK_V1_PROTOCOL_BYTES);
    write_le(protocol, 8, 0x10000); /* EFI_BLOCK_IO_PROTOCOL_REVISION */
    write_le(protocol + 8, 8, guest_media);
    write_le(protocol + 16, 8, guest_entry->reset);
    write_le(protocol + 24, 8, guest_entry->read);
    write_le(protocol + 32, 8, guest_entry->write);
    write_le(protocol + 40, 8, guest_entry->flush);

    memset(media, 0, SKR_UEFI_BLOCK_V1_MEDIA_BYTES);
    write_le(media, 4, disk->media_id);
    media[5] = 1; /* MediaPresent; fixed read-only media. */
    media[6] = disk->logical_partition != 0;
    media[7] = 1; /* ReadOnly. */
    write_le(media + 12, 4, SKR_UEFI_BLOCK_BYTES);
    write_le(media + 16, 4, 1); /* IoAlign: arbitrary destination alignment. */
    write_le(media + 24, 8, disk->size / SKR_UEFI_BLOCK_BYTES - 1);
    return 1;
}

uint64_t skr_uefi_block_read(const SkrUefiBlockDisk *disk, const SkrMachine *machine,
                             uint32_t media_id, uint64_t lba, size_t buffer_size,
                             uint64_t guest_physical) {
    if (!disk || !machine || !whole_disk(disk->image, disk->size))
        return SKR_EFI_INVALID_PARAMETER;
    if (media_id != disk->media_id) return SKR_EFI_MEDIA_CHANGED;
    if (buffer_size % SKR_UEFI_BLOCK_BYTES) return SKR_EFI_BAD_BUFFER_SIZE;
    const size_t sectors = disk->size / SKR_UEFI_BLOCK_BYTES;
    if (lba >= sectors || buffer_size / SKR_UEFI_BLOCK_BYTES > sectors - (size_t)lba)
        return SKR_EFI_INVALID_PARAMETER;
    if (!buffer_size) return SKR_EFI_SUCCESS;
    uint8_t *dest = NULL;
    if (!guest_physical ||
        skr_machine_ram_write_span(machine, guest_physical, buffer_size, &dest) != SKR_MACHINE_OK)
        return SKR_EFI_INVALID_PARAMETER;
    memcpy(dest, disk->image + (size_t)lba * SKR_UEFI_BLOCK_BYTES, buffer_size);
    return SKR_EFI_SUCCESS;
}
