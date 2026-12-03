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
    PE_EXPORT_DIRECTORY = 0,
    PE_IMPORT_DIRECTORY = 1,
    PE_RESOURCE_DIRECTORY = 2,
    PE_EXCEPTION_DIRECTORY = 3,
    PE_BASE_RELOC_DIRECTORY = 5,
    PE_DEBUG_DIRECTORY = 6,
    PE_EXPORT_HEADER_SIZE = 40,
    PE_RESOURCE_TABLE_HEADER_SIZE = 16,
    PE_RESOURCE_TABLE_ENTRY_SIZE = 8,
    PE_RESOURCE_DATA_ENTRY_SIZE = 16,
    PE_RESOURCE_DIRECTORY_LEVELS = 3,
    PE_RESOURCE_TYPE_VERSION = 16,
    PE_IMPORT_DESCRIPTOR_SIZE = 20,
    PE_IMPORT_PADDED_SIZE = 24,
    PE_AMD64_FUNCTION_SIZE = 12,
    PE_UNWIND_HEADER_SIZE = 4,
    PE_UNWIND_SLOT_SIZE = 2,
    PE_UNWIND_VERSION = 1,
    PE_DEBUG_ENTRY_SIZE = 28,
    PE_DEBUG_TYPE_CODEVIEW = 2,
    PE_CODEVIEW_BUILD_ID_SIZE = 25,
    PE_SECTION_SIZE = 40,
    PE_MACHINE_AMD64 = 0x8664,
    PE_MAGIC_PLUS = 0x20b,
    PE_EXECUTABLE = 0x0002,
    PE_COFF_FLAGS_ALLOWED = PE_EXECUTABLE | 0x0001 | 0x0004 | 0x0008 |
                           0x0020 | 0x0200,
    PE_EFI_APPLICATION = 10,
    PE_WINDOWS_GUI = 2,
    PE_WINDOWS_CUI = 3,
    PE_AMD64_PAGE_SIZE = 4096,
    /* NX compatibility, no structured handlers, Terminal Server awareness. */
    PE_DLL_FLAGS_ALLOWED = 0x0100 | 0x0400 | 0x8000
};

#define PE_SECTION_CODE UINT32_C(0x00000020)
#define PE_SECTION_DATA UINT32_C(0x00000040)
#define PE_SECTION_BSS UINT32_C(0x00000080)
#define PE_SECTION_EXECUTE UINT32_C(0x20000000)
#define PE_SECTION_READ UINT32_C(0x40000000)
#define PE_SECTION_WRITE UINT32_C(0x80000000)
#define PE_SECTION_FLAGS_ALLOWED (PE_SECTION_CODE | PE_SECTION_DATA | \
    PE_SECTION_BSS | PE_SECTION_EXECUTE | PE_SECTION_READ | PE_SECTION_WRITE)
#define PE_RESOURCE_OFFSET_FLAG UINT32_C(0x80000000)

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

static const uint8_t *read_only_file_range(const uint8_t *file, const SkrPe64Image *image,
                                          const uint32_t raw_offsets[],
                                          uint32_t rva, size_t size) {
    uint64_t address = image->base + rva;
    for (size_t i = 0; i < image->section_count; ++i) {
        const SkrPe64Section *section = &image->sections[i];
        if (section->permissions != SKR_PE64_SECTION_READ || address < section->base)
            continue;
        uint64_t offset = address - section->base;
        if (offset <= section->file_size && size <= section->file_size - offset)
            return file + raw_offsets[i] + (size_t)offset;
    }
    return NULL;
}

/* Read relocation records from the immutable file and update only the private image. */
static SkrPe64Status relocate_image(const uint8_t *file, SkrPe64Image *image,
                                    const uint32_t offsets[], uint32_t rva, uint32_t size,
                                    uint64_t delta) {
    const uint8_t *dir = read_only_file_range(file, image, offsets, rva, size);
    if (!dir) return SKR_PE64_INVALID_FORMAT;
    for (size_t pos = 0; pos < size;) {
        if (pos % 4 || size - pos < 8) return SKR_PE64_INVALID_FORMAT;
        uint32_t page = le32(dir + pos), block = le32(dir + pos + 4);
        if (page % PE_AMD64_PAGE_SIZE || page >= image->size ||
            block < 8 || block % 2 || block > size - pos) return SKR_PE64_INVALID_FORMAT;
        for (size_t off = 8; off < block; off += 2) {
            uint16_t entry = le16(dir + pos + off);
            unsigned type = entry >> 12;
            if (!type) continue;
            if (type != 10) return SKR_PE64_UNSUPPORTED;
            uint64_t target = image->base + page + (entry & 0xfffu);
            size_t i;
            for (i = 0; i < image->section_count; ++i) {
                const SkrPe64Section *section = &image->sections[i];
                if (target >= section->base && section->size >= 8 &&
                    target - section->base <= section->size - 8) break;
            }
            if (i == image->section_count) return SKR_PE64_INVALID_FORMAT;
            if (delta) {
                uint8_t *operand = image->bytes + (target - image->base);
                uint64_t value = le64(operand) + delta;
                for (unsigned byte = 0; byte < 8; ++byte)
                    operand[byte] = (uint8_t)(value >> (8 * byte));
            }
        }
        pos += block;
    }
    return SKR_PE64_OK;
}

static const uint8_t *skip_export_name(const uint8_t *name, const uint8_t *end) {
    const uint8_t *next = name;
    while (next < end && *next && *next < 0x80) ++next;
    return next != name && next < end && !*next ? next + 1 : NULL;
}

static int contains_export_target(const SkrPe64Image *image, uint32_t rva) {
    uint64_t address = image->base + rva;
    for (size_t i = 0; i < image->section_count; ++i) {
        const SkrPe64Section *section = &image->sections[i];
        if (address < section->base) break;
        size_t size = (section->permissions & SKR_PE64_SECTION_EXECUTE)
                      ? section->file_size : section->size;
        if (address - section->base < size) return 1;
    }
    return 0;
}

static SkrPe64Status validate_export_directory(const uint8_t *file, const SkrPe64Image *image,
                                                const uint32_t raw_offsets[],
                                                uint32_t rva, uint32_t size) {
    const uint8_t *directory = read_only_file_range(file, image, raw_offsets, rva, size);
    if (!directory || le32(directory)) return SKR_PE64_INVALID_FORMAT;
    uint32_t ordinal_base = le32(directory + 16);
    uint32_t address_count = le32(directory + 20);
    uint32_t name_count = le32(directory + 24);
    if (!address_count) return SKR_PE64_UNSUPPORTED;
    if (address_count - 1 > UINT32_MAX - ordinal_base) return SKR_PE64_INVALID_FORMAT;

    uint64_t names_offset = PE_EXPORT_HEADER_SIZE + (uint64_t)address_count * 4;
    uint64_t ordinals_offset = names_offset + (uint64_t)name_count * 4;
    uint64_t module_offset = ordinals_offset + (uint64_t)name_count * 2;
    uint32_t names_rva = le32(directory + 32);
    uint32_t ordinals_rva = le32(directory + 36);
    if (module_offset >= size || le32(directory + 28) != (uint64_t)rva + PE_EXPORT_HEADER_SIZE ||
        ((name_count || names_rva) && names_rva != rva + names_offset) ||
        ((name_count || ordinals_rva) && ordinals_rva != rva + ordinals_offset) ||
        le32(directory + 12) != rva + module_offset)
        return SKR_PE64_INVALID_FORMAT;

    const uint8_t *addresses = directory + PE_EXPORT_HEADER_SIZE;
    int has_target = 0;
    for (size_t i = 0; i < address_count; ++i) {
        uint32_t target = le32(addresses + i * 4);
        if (!target) continue; /* GNU ld leaves unassigned ordinal slots zero. */
        if (target >= image->size) return SKR_PE64_INVALID_FORMAT;
        /* An RVA in the directory itself would forward through another image. */
        if ((target >= rva && target - rva < size) || !contains_export_target(image, target))
            return SKR_PE64_UNSUPPORTED;
        has_target = 1;
    }
    if (!has_target) return SKR_PE64_INVALID_FORMAT;

    const uint8_t *end = directory + size;
    const uint8_t *name = skip_export_name(directory + (size_t)module_offset, end);
    if (!name) return SKR_PE64_INVALID_FORMAT;
    const uint8_t *previous = NULL;
    for (size_t i = 0; i < name_count; ++i) {
        uint32_t name_rva = le32(directory + (size_t)names_offset + i * 4);
        uint16_t ordinal = le16(directory + (size_t)ordinals_offset + i * 2);
        if (name_rva != rva + (size_t)(name - directory) || ordinal >= address_count ||
            !le32(addresses + (size_t)ordinal * 4))
            return SKR_PE64_INVALID_FORMAT;
        const uint8_t *next = skip_export_name(name, end);
        if (!next || (previous && strcmp((const char *)previous, (const char *)name) >= 0))
            return SKR_PE64_INVALID_FORMAT;
        previous = name;
        name = next;
    }
    return SKR_PE64_OK;
}

static int empty_import_directory(const uint8_t *file, const SkrPe64Image *image,
                                  const uint32_t raw_offsets[],
                                  uint32_t rva, uint32_t size) {
    const uint8_t *bytes = read_only_file_range(file, image, raw_offsets, rva, size);
    if (!bytes) return 0;
    for (size_t i = 0; i < size; ++i)
        if (bytes[i]) return 0;
    return 1;
}

static SkrPe64Status validate_version_languages(const uint8_t *resource,
                                                 uint32_t rva, uint32_t size, uint32_t offset) {
    if (!in_range(offset, PE_RESOURCE_TABLE_HEADER_SIZE, size)) return SKR_PE64_INVALID_FORMAT;
    const uint8_t *table = resource + offset;
    if (le32(table)) return SKR_PE64_INVALID_FORMAT;
    uint32_t count = le16(table + 14);
    if (le16(table + 12) || !count) return SKR_PE64_UNSUPPORTED;

    uint32_t entries_offset = offset + PE_RESOURCE_TABLE_HEADER_SIZE;
    uint32_t entries_size = count * PE_RESOURCE_TABLE_ENTRY_SIZE;
    if (!in_range(entries_offset, entries_size, size)) return SKR_PE64_INVALID_FORMAT;
    const uint8_t *entries = resource + entries_offset;
    uint32_t last_leaf = le32(entries + entries_size - PE_RESOURCE_TABLE_ENTRY_SIZE + 4);
    if (!in_range(last_leaf, PE_RESOURCE_DATA_ENTRY_SIZE, size)) return SKR_PE64_INVALID_FORMAT;
    /* Leaf records precede all payloads, which may be stored in a different order. */
    uint32_t payload_min_offset = last_leaf + PE_RESOURCE_DATA_ENTRY_SIZE;
    uint32_t previous_leaf_end = entries_offset + entries_size;
    uint32_t previous_id = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = entries + i * PE_RESOURCE_TABLE_ENTRY_SIZE;
        uint32_t id = le32(entry), leaf = le32(entry + 4);
        if ((id & PE_RESOURCE_OFFSET_FLAG) || (i && id <= previous_id) ||
            leaf % 4 || leaf < previous_leaf_end || leaf > last_leaf)
            return SKR_PE64_INVALID_FORMAT;

        const uint8_t *data = resource + leaf;
        uint32_t data_rva = le32(data), data_size = le32(data + 4);
        if (le32(data + 12) || data_rva < rva || data_rva % 4 || !data_size ||
            data_rva - rva < payload_min_offset || !in_range(data_rva - rva, data_size, size))
            return SKR_PE64_INVALID_FORMAT;
        previous_id = id;
        previous_leaf_end = leaf + PE_RESOURCE_DATA_ENTRY_SIZE;
    }
    return SKR_PE64_OK;
}

static SkrPe64Status validate_version_resource(const uint8_t *file, const SkrPe64Image *image,
                                                const uint32_t raw_offsets[],
                                                uint32_t rva, uint32_t size) {
    const uint8_t *resource = read_only_file_range(file, image, raw_offsets, rva, size);
    if (!resource) return SKR_PE64_INVALID_FORMAT;
    const uint32_t single_entry_size = PE_RESOURCE_TABLE_HEADER_SIZE + PE_RESOURCE_TABLE_ENTRY_SIZE;
    uint32_t offset = 0;
    /* A numeric type and resource ID precede the language directory. */
    for (unsigned level = 0; level < PE_RESOURCE_DIRECTORY_LEVELS - 1; ++level) {
        if (!in_range(offset, single_entry_size, size)) return SKR_PE64_INVALID_FORMAT;
        const uint8_t *table = resource + offset;
        if (le32(table)) return SKR_PE64_INVALID_FORMAT;
        if (le16(table + 12) || le16(table + 14) != 1) return SKR_PE64_UNSUPPORTED;

        const uint8_t *entry = table + PE_RESOURCE_TABLE_HEADER_SIZE;
        uint32_t id = le32(entry), child = le32(entry + 4);
        if ((id & PE_RESOURCE_OFFSET_FLAG) || !(child & PE_RESOURCE_OFFSET_FLAG))
            return SKR_PE64_INVALID_FORMAT;
        if (!level && id != PE_RESOURCE_TYPE_VERSION) return SKR_PE64_UNSUPPORTED;
        child &= ~PE_RESOURCE_OFFSET_FLAG;
        if (child % 4 || child < offset + single_entry_size) return SKR_PE64_INVALID_FORMAT;
        offset = child;
    }

    return validate_version_languages(resource, rva, size, offset);
}

static SkrPe64Status validate_exception_directory(const uint8_t *file,
                                                   const SkrPe64Image *image,
                                                   const uint32_t raw_offsets[],
                                                   uint32_t rva, uint32_t size) {
    const uint8_t *table = read_only_file_range(file, image, raw_offsets, rva, size);
    if (!table) return SKR_PE64_INVALID_FORMAT;
    uint64_t previous_end = image->code_start - image->base;
    uint64_t code_end = previous_end + image->code_size;
    for (size_t offset = 0; offset < size; offset += PE_AMD64_FUNCTION_SIZE) {
        const uint8_t *entry = table + offset;
        uint32_t begin = le32(entry), end = le32(entry + 4), unwind_rva = le32(entry + 8);
        if (begin < previous_end || end <= begin || end > code_end || unwind_rva % 4)
            return SKR_PE64_INVALID_FORMAT;

        const uint8_t *unwind = read_only_file_range(file, image, raw_offsets, unwind_rva,
                                                     PE_UNWIND_HEADER_SIZE);
        if (!unwind) return SKR_PE64_INVALID_FORMAT;
        /* Any high bits in the version byte designate flags, including handlers and chains. */
        if (unwind[0] != PE_UNWIND_VERSION) return SKR_PE64_UNSUPPORTED;
        if (unwind[1] > end - begin || (!(unwind[3] & 15u) && unwind[3]))
            return SKR_PE64_INVALID_FORMAT;
        size_t slots = unwind[2];
        size_t record_size = PE_UNWIND_HEADER_SIZE + (slots + slots % 2) * PE_UNWIND_SLOT_SIZE;
        if (!read_only_file_range(file, image, raw_offsets, unwind_rva, record_size))
            return SKR_PE64_INVALID_FORMAT;
        previous_end = end;
    }
    return SKR_PE64_OK;
}

static SkrPe64Status validate_debug_build_id(const uint8_t *file, const SkrPe64Image *image,
                                             const uint32_t raw_offsets[], uint32_t rva) {
    const uint8_t *entry = read_only_file_range(file, image, raw_offsets, rva, PE_DEBUG_ENTRY_SIZE);
    if (!entry || le32(entry) || le32(entry + 8)) return SKR_PE64_INVALID_FORMAT;
    if (le32(entry + 12) != PE_DEBUG_TYPE_CODEVIEW ||
        le32(entry + 16) != PE_CODEVIEW_BUILD_ID_SIZE)
        return SKR_PE64_UNSUPPORTED;

    const uint8_t *directory = read_only_file_range(file, image, raw_offsets, rva,
        PE_DEBUG_ENTRY_SIZE + PE_CODEVIEW_BUILD_ID_SIZE);
    if (!directory || le32(entry + 20) != (uint64_t)rva + PE_DEBUG_ENTRY_SIZE)
        return SKR_PE64_INVALID_FORMAT;
    const uint8_t *record = directory + PE_DEBUG_ENTRY_SIZE;
    if (le32(entry + 24) != (size_t)(record - file)) return SKR_PE64_INVALID_FORMAT;
    /* GNU ld records the identifier as an RSDS GUID, age one and an empty PDB name. */
    if (memcmp(record, "RSDS", 4) || le32(record + 20) != 1 || record[24])
        return SKR_PE64_UNSUPPORTED;
    return SKR_PE64_OK;
}

static SkrPe64Status load_image(const uint8_t *file, size_t file_size,
                                SkrPe64Image *out, int efi_application) {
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
        sections > SKR_PE64_MAX_SECTIONS || !(characteristics & PE_EXECUTABLE) ||
        (characteristics & ~PE_COFF_FLAGS_ALLOWED) ||
        le32(pe + 12) || le32(pe + 16))
        return SKR_PE64_UNSUPPORTED;
    if (optional_size < PE64_HEADER_SIZE || !sections) return SKR_PE64_INVALID_FORMAT;

    uint32_t directory_count = le32(optional + 108);
    if (directory_count > ((unsigned)optional_size - PE64_HEADER_SIZE) /
                          PE_DIRECTORY_SIZE)
        return SKR_PE64_INVALID_FORMAT;
    if (directory_count > PE_DIRECTORY_COUNT) return SKR_PE64_UNSUPPORTED;
#if defined(SKR_EFI_SIGNED_PROBE) || defined(SKR_EFI_DEBIAN_MAP_ONLY)
    if (efi_application && (directory_count != 16 ||
        !le32(optional + PE64_HEADER_SIZE + 4 * PE_DIRECTORY_SIZE)))
        return SKR_PE64_INVALID_FORMAT;
#endif
    uint32_t reloc_rva = 0, reloc_size = 0;
    uint32_t export_rva = 0, export_size = 0;
    uint32_t imports_rva = 0, imports_size = 0;
    uint32_t resource_rva = 0, resource_size = 0;
    uint32_t exception_rva = 0, exception_size = 0;
    uint32_t debug_rva = 0;
    for (uint32_t i = 0; i < directory_count; ++i) {
        const uint8_t *directory =
            optional + PE64_HEADER_SIZE + i * PE_DIRECTORY_SIZE;
        uint32_t rva = le32(directory), size = le32(directory + 4);
        if (!rva && !size) continue;
        switch (i) {
#if defined(SKR_EFI_SIGNED_PROBE) || defined(SKR_EFI_DEBIAN_MAP_ONLY)
        case 4: { /* Security directory: a file offset, never a guest RVA. */
#ifdef SKR_EFI_DEBIAN_MAP_ONLY
            /* Only the non-executing map target. Bound all initialized extents
             * below the certificate before the normal PE checks and copies. */
            if (!efi_application || sections != 5 || optional_size != 240 ||
                le32(optional+60) != 4096 || le32(optional+56) != rva ||
                rva != 0x28f000 || size != 0x5c0 ||
                !in_range(rva,size,file_size) || size != file_size-rva ||
                !in_range(optional_offset+optional_size,sections*PE_SECTION_SIZE,4096))
                return SKR_PE64_INVALID_FORMAT;
            for (unsigned i=0; i<sections; ++i) {
                const uint8_t *s = optional+optional_size+i*PE_SECTION_SIZE;
                if (!in_range(le32(s+20),le32(s+16),rva)) return SKR_PE64_INVALID_FORMAT;
            }
#else
            if (!efi_application || sections != 1 || optional_size != 240 ||
                directory_count != 16 || le32(optional + 60) != 512 ||
                optional_offset + optional_size + 40 > 512 ||
                rva != 1024 || size < 9 || size > 65536 ||
                !in_range(rva,size,file_size) || size != file_size-rva ||
                (size & 7)) return SKR_PE64_INVALID_FORMAT;
            const uint8_t *section = optional + optional_size;
            if (le32(section+20) != 512 || le32(section+16) != 512)
                return SKR_PE64_INVALID_FORMAT;
#endif
            const uint8_t *entry = file+rva;
            uint32_t length = le32(entry);
            if (length <= 8 || length > size || size-length >= 8 ||
                le16(entry+4) != 0x0200 || le16(entry+6) != 2)
                return SKR_PE64_INVALID_FORMAT;
            for (uint32_t j=length; j<size; ++j)
                if (entry[j]) return SKR_PE64_INVALID_FORMAT;
            break;
        }
#endif
        case PE_EXPORT_DIRECTORY:
            if (!rva || rva % 4 || size < PE_EXPORT_HEADER_SIZE)
                return SKR_PE64_INVALID_FORMAT;
            export_rva = rva;
            export_size = size;
            break;
        case PE_IMPORT_DIRECTORY:
            /* A null import descriptor can be present without any DLL dependency. */
            if (!rva || rva % 4 ||
                (size != PE_IMPORT_DESCRIPTOR_SIZE && size != PE_IMPORT_PADDED_SIZE))
                return SKR_PE64_UNSUPPORTED;
            imports_rva = rva;
            imports_size = size;
            break;
        case PE_RESOURCE_DIRECTORY:
            if (!rva || rva % 4 || size < PE_RESOURCE_TABLE_HEADER_SIZE)
                return SKR_PE64_INVALID_FORMAT;
            resource_rva = rva;
            resource_size = size;
            break;
        case PE_EXCEPTION_DIRECTORY:
            if (!rva || rva % 4 || !size || size % PE_AMD64_FUNCTION_SIZE)
                return SKR_PE64_INVALID_FORMAT;
            exception_rva = rva;
            exception_size = size;
            break;
        case PE_BASE_RELOC_DIRECTORY:
            if (!efi_application) return SKR_PE64_UNSUPPORTED;
            if (!rva || rva % 4 || size < 8 || (characteristics & 1u))
                return SKR_PE64_INVALID_FORMAT;
            reloc_rva = rva;
            reloc_size = size;
            break;
        case PE_DEBUG_DIRECTORY:
            if (!rva || rva % 4 || !size || size % PE_DEBUG_ENTRY_SIZE)
                return SKR_PE64_INVALID_FORMAT;
            if (size != PE_DEBUG_ENTRY_SIZE) return SKR_PE64_UNSUPPORTED;
            debug_rva = rva;
            break;
        default:
            return SKR_PE64_UNSUPPORTED;
        }
    }

    uint32_t entry_rva = le32(optional + 16);
    uint64_t preferred = le64(optional + 24);
    uint64_t base = !preferred && efi_application && reloc_rva
                  ? SKR_PE64_EFI_RELOCATION_BASE : preferred;
    uint32_t section_alignment = le32(optional + 32);
    uint32_t file_alignment = le32(optional + 36);
    int low_alignment = section_alignment < PE_AMD64_PAGE_SIZE;
    uint32_t image_size = le32(optional + 56);
    uint32_t header_size = le32(optional + 60);
    uint16_t subsystem = le16(optional + 68);
    uint16_t dll_characteristics = le16(optional + 70);
    int supported = efi_application ? subsystem == PE_EFI_APPLICATION :
                    subsystem == PE_WINDOWS_CUI || subsystem == PE_WINDOWS_GUI;
    if (!supported ||
        (dll_characteristics & ~PE_DLL_FLAGS_ALLOWED) || le32(optional + 104))
        return SKR_PE64_UNSUPPORTED;
    if (!power_of_two(file_alignment) || !power_of_two(section_alignment) ||
        section_alignment < file_alignment ||
        (low_alignment && section_alignment != file_alignment))
        return SKR_PE64_INVALID_FORMAT;
    if (file_alignment < 512 || file_alignment > 65536 ||
        image_size > SKR_PE64_MAX_IMAGE_BYTES)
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
    if (!in_range(section_offset, (size_t)sections * PE_SECTION_SIZE, header_size))
        return SKR_PE64_INVALID_FORMAT;

    SkrPe64Image image = {.header_size = header_size, .size = image_size, .base = base,
                          .entry = base + entry_rva, .section_count = sections};
    uint32_t raw_offsets[SKR_PE64_MAX_SECTIONS];
    uint32_t virtual_end = header_size, raw_end = header_size;
    for (size_t i = 0; i < sections; ++i) {
        const uint8_t *section = file + section_offset + i * PE_SECTION_SIZE;
        uint32_t virtual_size = le32(section + 8);
        uint32_t rva = le32(section + 12);
        uint32_t raw_size = le32(section + 16);
        uint32_t raw_offset = le32(section + 20);
        uint32_t flags = le32(section + 36);
        /* Retain the dedicated EFI relocation directory as read-only data. */
        const uint32_t discardable = UINT32_C(0x02000000);
        if (efi_application && flags == (PE_SECTION_READ | PE_SECTION_DATA | discardable) &&
            !memcmp(section, ".reloc", 7) && !section[7] && reloc_rva &&
            rva == reloc_rva && virtual_size == reloc_size && raw_size >= reloc_size)
            flags &= ~discardable;
        int executable = (flags & PE_SECTION_EXECUTE) != 0;
        int writable = (flags & PE_SECTION_WRITE) != 0;
        if ((flags & ~PE_SECTION_FLAGS_ALLOWED) || !(flags & PE_SECTION_READ) ||
            (executable && writable) || executable != ((flags & PE_SECTION_CODE) != 0) ||
            (!executable && !(flags & (PE_SECTION_DATA | PE_SECTION_BSS))) ||
            le32(section + 24) || le32(section + 28) ||
            le16(section + 32) || le16(section + 34))
            return SKR_PE64_UNSUPPORTED;
        if (!virtual_size || rva < virtual_end || rva % section_alignment ||
            !in_range(rva, virtual_size, image_size))
            return SKR_PE64_INVALID_FORMAT;
        virtual_end = rva + virtual_size;
        if (raw_size) {
            if (!(flags & (PE_SECTION_CODE | PE_SECTION_DATA)) || raw_offset < raw_end ||
                (low_alignment && raw_offset != rva) ||
                raw_size % file_alignment || raw_offset % file_alignment ||
                !in_range(raw_offset, raw_size, file_size))
                return SKR_PE64_INVALID_FORMAT;
            raw_end = raw_offset + raw_size;
        } else if (raw_offset || executable || !(flags & PE_SECTION_BSS)) {
            return SKR_PE64_INVALID_FORMAT;
        }

        size_t copy_size = virtual_size < raw_size ? virtual_size : raw_size;
        if (executable) {
            if (image.code_size) return SKR_PE64_UNSUPPORTED;
            image.code_start = base + rva;
            image.code_size = copy_size;
        }
        raw_offsets[i] = raw_offset;
        image.sections[i] = (SkrPe64Section){
            .base = base + rva, .size = virtual_size, .file_size = copy_size,
            .permissions = SKR_PE64_SECTION_READ |
                           (writable ? SKR_PE64_SECTION_WRITE : 0u) |
                           (executable ? SKR_PE64_SECTION_EXECUTE : 0u)
        };
    }

    if (!image.code_size) return SKR_PE64_UNSUPPORTED;
    if (image.entry < image.code_start ||
        image.entry - image.code_start >= image.code_size)
        return SKR_PE64_INVALID_FORMAT;
    if (export_rva) {
        SkrPe64Status status = validate_export_directory(file, &image, raw_offsets,
                                                        export_rva, export_size);
        if (status != SKR_PE64_OK) return status;
    }
    if (imports_rva &&
        !empty_import_directory(file, &image, raw_offsets, imports_rva, imports_size))
        return SKR_PE64_UNSUPPORTED;
    if (resource_rva) {
        SkrPe64Status status = validate_version_resource(file, &image, raw_offsets,
                                                        resource_rva, resource_size);
        if (status != SKR_PE64_OK) return status;
    }
    if (exception_rva) {
        SkrPe64Status status = validate_exception_directory(file, &image, raw_offsets,
                                                           exception_rva, exception_size);
        if (status != SKR_PE64_OK) return status;
    }
    if (debug_rva) {
        SkrPe64Status status = validate_debug_build_id(file, &image, raw_offsets, debug_rva);
        if (status != SKR_PE64_OK) return status;
    }

    image.bytes = calloc(1, image_size);
    if (!image.bytes) return SKR_PE64_NO_MEMORY;
    memcpy(image.bytes, file, header_size);
    for (size_t i = 0; i < sections; ++i) {
        SkrPe64Section *section = &image.sections[i];
        section->bytes = image.bytes + (size_t)(section->base - base);
        if (section->file_size)
            memcpy(section->bytes, file + raw_offsets[i], section->file_size);
    }
    if (reloc_rva) {
        SkrPe64Status status = relocate_image(file, &image, raw_offsets, reloc_rva,
                                              reloc_size, base - preferred);
        if (status != SKR_PE64_OK) {
            free(image.bytes);
            return status;
        }
    }
    *out = image;
    return SKR_PE64_OK;
}

SkrPe64Status skr_pe64_load(const uint8_t *file, size_t file_size,
                            SkrPe64Image *out) {
    return load_image(file, file_size, out, 0);
}

SkrPe64Status skr_pe64_load_efi_application(const uint8_t *file, size_t file_size,
                            SkrPe64Image *out) {
    return load_image(file, file_size, out, 1);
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
