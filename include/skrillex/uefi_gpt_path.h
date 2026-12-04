/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_UEFI_GPT_PATH_H
#define SKRILLEX_UEFI_GPT_PATH_H
#include "skrillex/uefi_block_io.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SkrUefiGptPartition {
    uint32_t number; /* One-based GPT entry index. */
    uint64_t first_lba, blocks;
    uint8_t type_guid[16], unique_guid[16]; /* GPT/EFI mixed-endian wire bytes. */
} SkrUefiGptPartition;

enum { SKR_UEFI_GPT_HD_BYTES = 42, SKR_UEFI_GPT_PATH_MAX_CHARS = 260,
       SKR_UEFI_GPT_PATH_MAX_BYTES = 42 + 4 + 2 * (260 + 1) + 4 };

/* Parse a single entry from the bounded, CRC-checked primary GPT of an
 * immutable 512-byte-sector disk. No GPT repair, backup fallback, verified
 * boot claim, host filesystem I/O, or implicit image trust. */
int skr_uefi_gpt_partition(const SkrUefiBlockDisk *disk, uint32_t entry_number,
                           SkrUefiGptPartition *out);

/* Borrow exactly the selected validated partition as read-only Block I/O.
 * Guest LBAs are relative to the partition, not the underlying disk. */
int skr_uefi_gpt_open(const SkrUefiBlockDisk *disk, uint32_t entry_number,
                      uint32_t media_id, SkrUefiBlockDisk *view,
                      SkrUefiGptPartition *partition);

/* Encode GPT HD() short form, optional absolute UCS-2 FilePath() and End.
 * Path length excludes NUL; omit path with (NULL, 0). On error return 0 and
 * leave output unchanged. Partition metadata must come from the same
 * validated read-only volume; path text is never used as a host pathname. */
size_t skr_uefi_gpt_path(const SkrUefiGptPartition *partition,
                        const uint16_t *file, size_t chars,
                        uint8_t *out, size_t capacity);
#ifdef __cplusplus
}
#endif
#endif
