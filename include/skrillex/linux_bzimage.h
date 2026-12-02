/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_BZIMAGE_H
#define SKRILLEX_LINUX_BZIMAGE_H

#include <stddef.h>
#include <stdint.h>

/* Enough bytes through the largest positive setup-header jump target. */
enum { SKR_LINUX_BZIMAGE_HEADER_BYTES = 0x281 };

typedef enum SkrLinuxBzImageStatus {
    SKR_LINUX_BZIMAGE_OK = 0,
    SKR_LINUX_BZIMAGE_INVALID_ARGUMENT,
    SKR_LINUX_BZIMAGE_INVALID_FORMAT,
    SKR_LINUX_BZIMAGE_UNSUPPORTED
} SkrLinuxBzImageStatus;

typedef struct SkrLinuxBzImage {
    size_t setup_header_end;
    size_t protected_offset;
    size_t protected_size;
    size_t entry_offset;
    size_t payload_offset;
    size_t payload_size;
    uint64_t preferred_address;
    uint32_t kernel_alignment;
    uint32_t init_size;
    uint16_t protocol_version;
    uint16_t xloadflags;
    uint8_t setup_sectors;
    uint8_t loadflags;
    uint8_t relocatable_kernel;
    uint8_t min_alignment;
} SkrLinuxBzImage;

/*
 * Inspect the header of a Linux x86-64 bzImage with boot protocol 2.12 or
 * later. Supply the initial header bytes and the complete file size.
 * Offsets are relative to the file start, setup_header_end is exclusive,
 * and setup_sectors excludes the boot sector. An absent payload has size
 * and offset zero. The result contains no pointers. Failure leaves out
 * unchanged.
 */
SkrLinuxBzImageStatus skr_linux_bzimage_inspect_header(const uint8_t *header,
                                                       size_t header_size,
                                                       size_t file_size,
                                                       SkrLinuxBzImage *out);
const char *skr_linux_bzimage_status_name(SkrLinuxBzImageStatus status);

#endif
