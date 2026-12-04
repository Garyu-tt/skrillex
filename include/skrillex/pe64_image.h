/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_PE64_IMAGE_H
#define SKRILLEX_PE64_IMAGE_H

#include <stddef.h>
#include <stdint.h>

enum {
    SKR_PE64_MAX_FILE_BYTES = 64 * 1024 * 1024,
    SKR_PE64_MAX_IMAGE_BYTES = 64 * 1024 * 1024,
    SKR_PE64_MAX_SECTIONS = 16
};

typedef enum SkrPe64SectionPermission {
    SKR_PE64_SECTION_READ = 1u << 0,
    SKR_PE64_SECTION_WRITE = 1u << 1,
    SKR_PE64_SECTION_EXECUTE = 1u << 2
} SkrPe64SectionPermission;

typedef enum SkrPe64Status {
    SKR_PE64_OK = 0,
    SKR_PE64_INVALID_ARGUMENT,
    SKR_PE64_INVALID_FORMAT,
    SKR_PE64_UNSUPPORTED,
    SKR_PE64_NO_MEMORY
} SkrPe64Status;

typedef struct SkrPe64Section {
    uint8_t *bytes;
    uint64_t base;
    size_t size;
    size_t file_size;
    unsigned permissions;
} SkrPe64Section;

typedef struct SkrPe64Image {
    uint8_t *bytes;
    size_t size;
    uint64_t base;
    uint64_t entry;
    uint64_t code_start;
    size_t code_size;
    size_t section_count;
    SkrPe64Section sections[SKR_PE64_MAX_SECTIONS];
} SkrPe64Image;

/*
 * Load a fixed-base AMD64 executable with one RX code section and optional R
 * or RW data sections. The directory table may describe an empty import
 * terminator (including GNU ld padding) or a bounded AMD64 function table
 * with passive version-1 unwind records. Both tables and all unwind records
 * must be in initialized R data.
 * One packed GNU ld export directory in initialized R data may describe
 * local functions in initialized RX code or local data in mapped R/RW ranges.
 * Names are optional and ordinal slots may be unassigned. The loader
 * preserves these records as metadata.
 * One numeric RT_VERSION resource ID may have multiple numeric language
 * entries in one initialized R extent. The loader preserves their payloads
 * as opaque data.
 * One CodeView RSDS build ID with no PDB path may immediately follow its
 * debug directory entry in the same initialized R data, as from GNU ld.
 * The loader checks function and unwind ranges without dispatching handlers
 * or unwinding the stack. Sections are disjoint and ordered by guest RVA.
 * Below 4 KiB, section and file alignment must match and every initialized
 * section's file offset must equal its RVA.
 * Nonempty raw extents are disjoint and follow the same order. Each section
 * points into the owned, non-executable host buffer. file_size
 * is the number of initialized bytes copied into that section, excluding raw
 * alignment padding outside its virtual extent. The remaining bytes are zero.
 * Map only the listed sections with their individual permissions. Fetch only
 * from the initialized interval [code_start, code_start + code_size).
 *
 * Initialize out to zero or call skr_pe64_free before use. Failure leaves out
 * unchanged. The source buffer is no longer needed after a successful load.
 */
SkrPe64Status skr_pe64_load(const uint8_t *file, size_t file_size,
                            SkrPe64Image *out);
/* Narrow UEFI application profile, not a general UEFI image loader.
 * Requires relocations stripped, zero DLL flags and no nonempty directories.
 * Applies the same checked mapping contract as the Windows-only loader.
 */
SkrPe64Status skr_pe64_load_efi_fixed(const uint8_t *file, size_t file_size,
                                      SkrPe64Image *out);
/* Checked, restricted AMD64 EFI DIR64 profile. Only initialized local
 * pointers, nonoverlapping ordered fixups and ABSOLUTE padding are handled.
 * On failure no relocated image is returned; input bytes are not mutated.
 */
SkrPe64Status skr_pe64_load_efi_at(const uint8_t *file, size_t file_size,
                                   uint64_t load_base, SkrPe64Image *out);
void skr_pe64_free(SkrPe64Image *image);
const char *skr_pe64_status_name(SkrPe64Status status);

#endif
