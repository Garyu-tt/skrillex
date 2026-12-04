/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_UEFI_BLOCK_IO_H
#define SKRILLEX_UEFI_BLOCK_IO_H

#include "skrillex/machine.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_UEFI_BLOCK_BYTES 512u
#define SKR_UEFI_BLOCK_V1_PROTOCOL_BYTES 48u
#define SKR_UEFI_BLOCK_V1_MEDIA_BYTES 32u

#define SKR_EFI_SUCCESS UINT64_C(0)
#define SKR_EFI_INVALID_PARAMETER UINT64_C(0x8000000000000002)
#define SKR_EFI_BAD_BUFFER_SIZE UINT64_C(0x8000000000000004)
#define SKR_EFI_MEDIA_CHANGED UINT64_C(0x800000000000000d)

typedef struct SkrUefiBlockDisk {
    const uint8_t *image;
    size_t size;
    uint32_t media_id;
    uint8_t logical_partition;
} SkrUefiBlockDisk;

typedef struct SkrUefiBlockEntrypoints {
    uint64_t reset;
    uint64_t read;
    uint64_t write;
    uint64_t flush;
} SkrUefiBlockEntrypoints;

/* Borrow an immutable, whole-sector disk image disjoint from guest RAM. */
int skr_uefi_block_init(SkrUefiBlockDisk *disk, const uint8_t *image,
                        size_t size, uint32_t media_id);

/*
 * Serialize x64 EFI_BLOCK_IO_PROTOCOL Revision 1 and its media record.
 * The caller supplies guest virtual addresses (not host pointers) and
 * owns the two disjoint output buffers. This doesn't install a firmware
 * handle or supply any of the four executable service entry points.
 */
int skr_uefi_block_v1_records(const SkrUefiBlockDisk *disk, uint64_t guest_media,
                              const SkrUefiBlockEntrypoints *guest_entry,
                              uint8_t protocol[SKR_UEFI_BLOCK_V1_PROTOCOL_BYTES],
                              uint8_t media[SKR_UEFI_BLOCK_V1_MEDIA_BYTES]);

/*
 * Read-only backend for a future EFI ReadBlocks thunk. The destination
 * is already translated by the caller to a single physical RAM span.
 * No host device is opened, no MMIO is invoked, and a failure never
 * partially alters guest RAM. Synchronization belongs to the caller.
 */
uint64_t skr_uefi_block_read(const SkrUefiBlockDisk *disk, const SkrMachine *machine,
                             uint32_t media_id, uint64_t lba, size_t buffer_size,
                             uint64_t guest_physical);

#ifdef __cplusplus
}
#endif

#endif
