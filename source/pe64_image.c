/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/pe64_image.h"

#include <stdlib.h>
#include <string.h>

/* PE/COFF layouts from Microsoft's PE Format specification. */
enum {
    DOS_HEADER_SIZE = 64,
    PE_SIGNATURE = 0x00004550,
    PE_HEADER_SIZE = 24,
    PE64_HEADER_SIZE = 112,
    PE_DIRECTORY_SIZE = 8,
    PE_DIRECTORY_COUNT = 16,
    PE_SECTION_SIZE = 40,
    PE_MACHINE_AMD64 = 0x8664,
    PE_MAGIC_PLUS = 0x20b,
    PE_EXECUTABLE = 0x0002,
    PE_COFF_FLAGS_ALLOWED = PE_EXECUTABLE | 0x0001 | 0x0004 | 0x0008 |
                           0x0020 | 0x0200,
    PE_WINDOWS_GUI = 2,
    PE_WINDOWS_CUI = 3,
    /* NX compatibility, no structured handlers, Terminal Server awareness. */
    PE_DLL_FLAGS_ALLOWED = 0x0100 | 0x0400 | 0x8000,
    PE_RX_CODE = 0x60000020
};

static uint16_t le16(const uint8_t *bytes) {
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t le32(const uint8_t *bytes) {
    return (uint32_t)le16(bytes) | (uint32_t)le16(bytes + 2) << 16;
}

static uint64_t le64(const uint8_t *bytes) {
    return (uint64_t)le32(bytes) | (uint64_t)le32(bytes + 4) << 32;
}

static int in_range(size_t offset, size_t count, size_t size) {
    return offset <= size && count <= size - offset;
}

static int power_of_two(uint32_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

SkrPe64Status skr_pe64_load(const uint8_t *file, size_t file_size,
                            SkrPe64Image *out) {
    if (!file || !out || out->bytes) return SKR_PE64_INVALID_ARGUMENT;
    if (file_size > SKR_PE64_MAX_FILE_BYTES) return SKR_PE64_UNSUPPORTED;
    if (file_size < DOS_HEADER_SIZE || le16(file) != 0x5a4d)
        return SKR_PE64_INVALID_FORMAT;

    size_t pe_offset = le32(file + 0x3c);
    if (pe_offset < DOS_HEADER_SIZE ||
        !in_range(pe_offset, PE_HEADER_SIZE, file_size))
        return SKR_PE64_INVALID_FORMAT;
    const uint8_t *pe = file + pe_offset;
    if (le32(pe) != PE_SIGNATURE) return SKR_PE64_INVALID_FORMAT;

    uint16_t machine = le16(pe + 4);
    uint16_t sections = le16(pe + 6);
    uint16_t optional_size = le16(pe + 20);
    uint16_t characteristics = le16(pe + 22);
    size_t optional_offset = pe_offset + PE_HEADER_SIZE;
    if (optional_size < 2 || !in_range(optional_offset, optional_size, file_size))
        return SKR_PE64_INVALID_FORMAT;
    const uint8_t *optional = file + optional_offset;
    if (machine != PE_MACHINE_AMD64 || le16(optional) != PE_MAGIC_PLUS ||
        sections != 1 || !(characteristics & PE_EXECUTABLE) ||
        (characteristics & ~PE_COFF_FLAGS_ALLOWED) ||
        le32(pe + 12) || le32(pe + 16))
        return SKR_PE64_UNSUPPORTED;
    if (optional_size < PE64_HEADER_SIZE) return SKR_PE64_INVALID_FORMAT;

    uint32_t directory_count = le32(optional + 108);
    if (directory_count > ((unsigned)optional_size - PE64_HEADER_SIZE) /
                          PE_DIRECTORY_SIZE)
        return SKR_PE64_INVALID_FORMAT;
    if (directory_count > PE_DIRECTORY_COUNT) return SKR_PE64_UNSUPPORTED;
    /* Never execute images that need the OS to interpret a directory. */
    for (uint32_t i = 0; i < directory_count; ++i) {
        const uint8_t *directory =
            optional + PE64_HEADER_SIZE + i * PE_DIRECTORY_SIZE;
        if (le32(directory) || le32(directory + 4)) return SKR_PE64_UNSUPPORTED;
    }

    uint32_t entry_rva = le32(optional + 16);
    uint64_t base = le64(optional + 24);
    uint32_t section_alignment = le32(optional + 32);
    uint32_t file_alignment = le32(optional + 36);
    uint32_t image_size = le32(optional + 56);
    uint32_t header_size = le32(optional + 60);
    uint16_t subsystem = le16(optional + 68);
    uint16_t dll_characteristics = le16(optional + 70);
    if ((subsystem != PE_WINDOWS_CUI && subsystem != PE_WINDOWS_GUI) ||
        (dll_characteristics & ~PE_DLL_FLAGS_ALLOWED) || le32(optional + 104))
        return SKR_PE64_UNSUPPORTED;
    if (!power_of_two(file_alignment) || !power_of_two(section_alignment) ||
        section_alignment < file_alignment)
        return SKR_PE64_INVALID_FORMAT;
    if (file_alignment < 512 || file_alignment > 65536 ||
        section_alignment < 4096 || image_size > SKR_PE64_MAX_IMAGE_BYTES)
        return SKR_PE64_UNSUPPORTED;

    const uint64_t max_address = UINT64_C(0x00007fffffffffff);
    if (!base || base % 65536 || !image_size ||
        image_size % section_alignment || !header_size ||
        header_size % file_alignment || header_size > image_size ||
        !in_range(0, header_size, file_size))
        return SKR_PE64_INVALID_FORMAT;
    if (base > max_address || image_size - 1 > max_address - base)
        return SKR_PE64_UNSUPPORTED;

    size_t section_offset = optional_offset + optional_size;
    if (!in_range(section_offset, PE_SECTION_SIZE, header_size))
        return SKR_PE64_INVALID_FORMAT;
    const uint8_t *section = file + section_offset;
    uint32_t virtual_size = le32(section + 8);
    uint32_t code_rva = le32(section + 12);
    uint32_t raw_size = le32(section + 16);
    uint32_t raw_offset = le32(section + 20);
    if (le32(section + 36) != PE_RX_CODE || le32(section + 24) ||
        le32(section + 28) || le16(section + 32) || le16(section + 34))
        return SKR_PE64_UNSUPPORTED;
    if (!virtual_size || code_rva < header_size ||
        code_rva % section_alignment || !in_range(code_rva, virtual_size, image_size) ||
        !raw_size || raw_offset < header_size ||
        raw_size % file_alignment || raw_offset % file_alignment ||
        !in_range(raw_offset, raw_size, file_size))
        return SKR_PE64_INVALID_FORMAT;
    size_t copy_size = virtual_size < raw_size ? virtual_size : raw_size;
    if (entry_rva < code_rva || entry_rva - code_rva >= copy_size)
        return SKR_PE64_INVALID_FORMAT;

    uint8_t *bytes = calloc(1, image_size);
    if (!bytes) return SKR_PE64_NO_MEMORY;
    memcpy(bytes, file, header_size);
    memcpy(bytes + code_rva, file + raw_offset, copy_size);
    *out = (SkrPe64Image){bytes, image_size, base, base + entry_rva,
                          base + code_rva, copy_size};
    return SKR_PE64_OK;
}

void skr_pe64_free(SkrPe64Image *image) {
    if (!image) return;
    free(image->bytes);
    *image = (SkrPe64Image){0};
}

const char *skr_pe64_status_name(SkrPe64Status status) {
    switch (status) {
    case SKR_PE64_OK: return "ok";
    case SKR_PE64_INVALID_ARGUMENT: return "invalid argument";
    case SKR_PE64_INVALID_FORMAT: return "invalid PE image";
    case SKR_PE64_UNSUPPORTED: return "unsupported PE32+ image";
    case SKR_PE64_NO_MEMORY: return "out of memory";
    }
    return "unknown PE32+ status";
}
