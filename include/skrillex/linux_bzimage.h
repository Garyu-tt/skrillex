/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_BZIMAGE_H
#define SKRILLEX_LINUX_BZIMAGE_H

#include <stddef.h>
#include <stdint.h>

/* Enough bytes through the largest positive setup-header jump target. */
enum {
    SKR_LINUX_BZIMAGE_HEADER_BYTES = 0x281,
    SKR_LINUX_BOOT_PARAMS_BYTES = 4096,
    SKR_LINUX_E820_MAX_ENTRIES = 128,
    SKR_LINUX_E820_RAM = 1,
    SKR_LINUX_E820_RESERVED = 2
};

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
    uint32_t initrd_addr_max; /* Inclusive last physical byte for a low initrd. */
} SkrLinuxBzImage;

typedef struct SkrLinuxE820Entry {
    uint64_t address;
    uint64_t size;
    uint32_t type;
} SkrLinuxE820Entry;

typedef struct SkrLinuxBzImageOptions {
    uint32_t command_line_address;
    uint32_t initrd_address;
    uint32_t initrd_size;
} SkrLinuxBzImageOptions;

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

/*
 * Build a PC boot_params page for the direct 64-bit entry using a bzImage
 * setup header and a caller-supplied physical memory map. Supply 2 to 128
 * sorted, disjoint RAM or reserved ranges with nonzero sizes and representable
 * exclusive ends. At least one range must describe usable RAM.
 *
 * A nonzero command-line address points to a NUL-terminated string in guest
 * memory below 4 GiB. Zero leaves the field unset. The caller supplies and
 * identity maps the boot page and any command-line buffer. The page uses
 * the unassigned loader ID and empty initrd and setup_data fields.
 * Failure leaves all output bytes unchanged.
 */
SkrLinuxBzImageStatus skr_linux_bzimage_build_zero_page(
    const uint8_t *header, size_t header_size, size_t file_size,
    const SkrLinuxE820Entry *entries, size_t entry_count, uint32_t command_line_address,
    uint8_t zero_page[SKR_LINUX_BOOT_PARAMS_BYTES]);

/*
 * Build the same page with an optional low initrd. A null options pointer is
 * equivalent to all-zero options. The initrd address and size must either
 * both be zero or both be nonzero. A present initrd starts on a 4 KiB
 * boundary, ends at or below the setup header's inclusive initrd_addr_max,
 * and its page-rounded physical span must be covered continuously by E820
 * RAM. Adjacent RAM entries can jointly cover that span. The caller owns the
 * initrd bytes and must keep them separate from other boot allocations.
 * Failure leaves all output bytes unchanged.
 */
SkrLinuxBzImageStatus skr_linux_bzimage_build_zero_page_options(
    const uint8_t *header, size_t header_size, size_t file_size,
    const SkrLinuxE820Entry *entries, size_t entry_count,
    const SkrLinuxBzImageOptions *options,
    uint8_t zero_page[SKR_LINUX_BOOT_PARAMS_BYTES]);

const char *skr_linux_bzimage_status_name(SkrLinuxBzImageStatus status);

#endif
