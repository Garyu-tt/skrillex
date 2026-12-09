/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/pe64_image.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PE = 0x80,
    OPTIONAL = PE + 24,
    SECTION = OPTIONAL + 240,
    CODE_RVA = 0x1000,
    CODE_OFFSET = 0x200,
    FILE_SIZE = 0x400,
    IMAGE_SIZE = 0x2000
};

static const uint64_t image_base = UINT64_C(0x140000000);
static const uint8_t sample_code[] = {0x48, 0x31, 0xc0, 0x90};

static void put_le(uint8_t *bytes, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        bytes[i] = (uint8_t)value;
        value >>= 8;
    }
}

static void make_fixture(uint8_t file[FILE_SIZE]) {
    memset(file, 0, FILE_SIZE);
    put_le(file, 0x5a4d, 2);
    put_le(file + 0x3c, PE, 4);
    put_le(file + PE, 0x4550, 4);
    put_le(file + PE + 4, 0x8664, 2);
    put_le(file + PE + 6, 1, 2);
    put_le(file + PE + 20, 240, 2);
    put_le(file + PE + 22, 0x23, 2);

    put_le(file + OPTIONAL, 0x20b, 2);
    put_le(file + OPTIONAL + 4, CODE_OFFSET, 4);
    put_le(file + OPTIONAL + 16, CODE_RVA + 1, 4);
    put_le(file + OPTIONAL + 20, CODE_RVA, 4);
    put_le(file + OPTIONAL + 24, image_base, 8);
    put_le(file + OPTIONAL + 32, CODE_RVA, 4);
    put_le(file + OPTIONAL + 36, CODE_OFFSET, 4);
    put_le(file + OPTIONAL + 56, IMAGE_SIZE, 4);
    put_le(file + OPTIONAL + 60, CODE_OFFSET, 4);
    put_le(file + OPTIONAL + 68, 3, 2);
    put_le(file + OPTIONAL + 70, 0x0100, 2);
    put_le(file + OPTIONAL + 108, 16, 4);

    memcpy(file + SECTION, ".text", 5);
    put_le(file + SECTION + 8, sizeof sample_code, 4);
    put_le(file + SECTION + 12, CODE_RVA, 4);
    put_le(file + SECTION + 16, CODE_OFFSET, 4);
    put_le(file + SECTION + 20, CODE_OFFSET, 4);
    put_le(file + SECTION + 36, 0x60000020, 4);
    memset(file + CODE_OFFSET, 0xcc, CODE_OFFSET);
    memcpy(file + CODE_OFFSET, sample_code, sizeof sample_code);
}

static void check_image(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.bytes != file && image.base == image_base && image.size == IMAGE_SIZE);
    assert(image.entry == image_base + CODE_RVA + 1);
    assert(image.code_start == image_base + CODE_RVA);
    assert(image.code_size == sizeof sample_code);
    assert(image.section_count == 1 && image.sections[0].base == image.code_start);
    assert(image.sections[0].bytes == image.bytes + CODE_RVA);
    assert(image.sections[0].size == sizeof sample_code &&
           image.sections[0].file_size == sizeof sample_code);
    assert(image.sections[0].permissions ==
           (SKR_PE64_SECTION_READ | SKR_PE64_SECTION_EXECUTE));
    assert(!memcmp(image.bytes, file, CODE_OFFSET));
    assert(!memcmp(image.bytes + CODE_RVA, sample_code, sizeof sample_code));
    assert(image.bytes[CODE_RVA + sizeof sample_code] == 0);
    assert(image.bytes[CODE_OFFSET] == 0 && image.bytes[IMAGE_SIZE - 1] == 0);
    file[CODE_OFFSET] ^= 0xff;
    assert(image.bytes[CODE_RVA] == sample_code[0]);

    uint8_t *owned = image.bytes;
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_ARGUMENT);
    assert(image.bytes == owned && image.base == image_base);
    skr_pe64_free(&image);
    assert(!image.bytes && !image.size && !image.base && !image.entry &&
           !image.code_start && !image.code_size && !image.section_count &&
           !image.sections[0].bytes);
    skr_pe64_free(&image);
    skr_pe64_free(NULL);
}

static void check_zero_fill_and_top_of_address_space(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    put_le(file + OPTIONAL + 108, 0, 4);
    put_le(file + OPTIONAL + 24, UINT64_C(0x00007fffffff0000), 8);
    put_le(file + OPTIONAL + 56, 0x10000, 4);
    put_le(file + SECTION + 8, 0x1000, 4);
    put_le(file + OPTIONAL + 16, CODE_RVA + CODE_OFFSET - 1, 4);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.base + image.size - 1 == UINT64_C(0x00007fffffffffff));
    assert(image.entry == image.code_start + image.code_size - 1);
    assert(image.code_size == CODE_OFFSET);
    assert(image.bytes[CODE_RVA + CODE_OFFSET - 1] == 0xcc);
    assert(image.bytes[CODE_RVA + CODE_OFFSET] == 0);
    skr_pe64_free(&image);

    put_le(file + OPTIONAL + 16, CODE_RVA + CODE_OFFSET, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    put_le(file + OPTIONAL + 16, CODE_RVA, 4);
    put_le(file + OPTIONAL + 56, 0x11000, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes);
}

enum {
    MULTI_FILE_SIZE = 0xa00,
    MULTI_IMAGE_SIZE = 0x7000,
    MULTI_HEADERS = 0x400
};

static void put_section(uint8_t *header, const char *name, uint32_t virtual_size,
                        uint32_t rva, uint32_t raw_size, uint32_t raw_offset,
                        uint32_t flags) {
    assert(strlen(name) <= 8);
    memset(header, 0, 40);
    memcpy(header, name, strlen(name));
    put_le(header + 8, virtual_size, 4);
    put_le(header + 12, rva, 4);
    put_le(header + 16, raw_size, 4);
    put_le(header + 20, raw_offset, 4);
    put_le(header + 36, flags, 4);
}

static void make_multisection_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    memset(file, 0, MULTI_FILE_SIZE);
    make_fixture(file);
    memset(file + CODE_OFFSET, 0, MULTI_HEADERS - CODE_OFFSET);
    put_le(file + PE + 6, 4, 2);
    put_le(file + OPTIONAL + 56, MULTI_IMAGE_SIZE, 4);
    put_le(file + OPTIONAL + 60, MULTI_HEADERS, 4);
    put_section(file + SECTION, ".text", (uint32_t)sizeof sample_code,
                CODE_RVA, 0x200, 0x400, 0x60000020);
    put_section(file + SECTION + 40, ".rdata", 0x18, 0x3000, 0x200, 0x600, 0x40000040);
    put_section(file + SECTION + 80, ".data", 0x260, 0x4000, 0x200, 0x800, 0xc0000040);
    put_section(file + SECTION + 120, ".bss", 0x1001, 0x5000, 0, 0, 0xc0000080);
    memset(file + 0x400, 0xcc, 0x200);
    memcpy(file + 0x400, sample_code, sizeof sample_code);
    memset(file + 0x600, 0x5a, 0x200);
    memset(file + 0x800, 0x69, 0x200);
}

static void check_efi_relocations(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_multisection_fixture(file);
    put_le(file + PE + 22, 0x22, 2); /* relocations present */
    put_le(file + SECTION + 8, 12, 4);
    uint8_t *directory = file + OPTIONAL + 112 + 5 * 8;
    put_le(directory, 0x3000, 4);
    put_le(directory + 4, 24, 4);
    uint8_t *block = file + 0x600;
    for (unsigned i = 0; i < 2; ++i) {
        put_le(block + i * 12, i ? 0x4000 : CODE_RVA, 4);
        put_le(block + i * 12 + 4, 12, 4);
        put_le(block + i * 12 + 8, 0xa001, 2); /* unaligned DIR64 */
        put_le(block + i * 12 + 10, 0x0fff, 2); /* ABSOLUTE: offset ignored */
    }
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(file + OPTIONAL + 68, 10, 2);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.base == image_base && image.entry == image_base + CODE_RVA + 1);
    assert(!memcmp(image.bytes + CODE_RVA, file + 0x400, 12));
    assert(!memcmp(image.bytes + 0x4000, file + 0x800, 0x200));
    skr_pe64_free(&image);

    uint8_t *reloc_section = file + SECTION + 40;
    put_le(reloc_section + 36, 0x42000040, 4);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    memcpy(reloc_section, ".reloc", 7);
    put_le(reloc_section + 36, 0xc2000040, 4);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(reloc_section + 36, 0x62000020, 4);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(reloc_section + 36, 0x42000040, 4);
    put_le(directory, 0x3004, 4);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(directory, 0x3000, 4);
    /* The discardable exception is confined to the exact directory and name. */
    for (unsigned size = 23; size <= 25; size += 2) {
        put_le(reloc_section + 8, size, 4);
        assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
        assert(!image.bytes && !image.section_count);
    }
    put_le(reloc_section + 8, 24, 4);
    reloc_section[7] = 'X';
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes && !image.section_count);
    reloc_section[7] = 0;
    reloc_section[6] = 'X';
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes && !image.section_count);
    reloc_section[6] = 0;
    put_le(reloc_section + 16, 23, 4);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes && !image.section_count);
    put_le(reloc_section + 16, 0x200, 4);
    /* Fixed-base EFI must also retain the read-only directory unchanged. */
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.base == image_base);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(!memcmp(image.bytes + 0x3000, block, 24));
    skr_pe64_free(&image);
    put_le(file + OPTIONAL + 24, 0, 8);
    put_le(file + 0x401, 0x4001, 8);
    put_le(file + 0x801, CODE_RVA, 8);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.base == SKR_PE64_EFI_RELOCATION_BASE);
    assert(image.entry == image.base + CODE_RVA + 1);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    uint8_t expected[8];
    put_le(expected, image.base + 0x4001, 8);
    assert(!memcmp(image.bytes + CODE_RVA + 1, expected, 8));
    put_le(expected, image.base + CODE_RVA, 8);
    assert(!memcmp(image.bytes + 0x4001, expected, 8));
    skr_pe64_free(&image);

    /* The first fixup changes the private copy of the next block header.
       Parsing must still use the original file, not that modified copy. */
    put_le(block, 0x3000, 4);
    put_le(block + 8, 0xa00c, 2);
    for (unsigned relocated = 0; relocated <= 1; ++relocated) {
        uint64_t preferred = relocated ? 0 : image_base;
        uint64_t delta = relocated ? SKR_PE64_EFI_RELOCATION_BASE : 0;
        put_le(file + OPTIONAL + 24, preferred, 8);
        uint8_t original[sizeof file];
        memcpy(original, file, sizeof file);
        assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_OK);
        assert(image.base == preferred + delta);
        assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
        put_le(expected, (UINT64_C(12) << 32) + 0x4000 + delta, 8);
        assert(!memcmp(image.bytes + 0x300c, expected, 8));
        put_le(expected, CODE_RVA + delta, 8);
        assert(!memcmp(image.bytes + 0x4001, expected, 8));
        assert(!memcmp(file, original, sizeof file));
        skr_pe64_free(&image);
    }
    put_le(block, CODE_RVA, 4);
    put_le(block + 8, 0xa001, 2);

    put_le(block + 8, 0xa005, 2); /* crosses the end of .text */
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    put_le(block + 8, 0x3001, 2);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(block + 8, 0xa001, 2);
    put_le(block + 4, 0, 4);
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    put_le(block + 4, 10, 4); /* next block is unaligned */
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    put_le(block + 4, 12, 4);
    put_le(reloc_section + 36, 0x40000040, 4);
    put_le(directory + 4, 23, 4); /* truncated second block */
    assert(skr_pe64_load_efi_application(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    assert(!image.bytes);
}

static void check_multisection_image(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_multisection_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.section_count == 4 && image.size == MULTI_IMAGE_SIZE);
    assert(image.code_start == image_base + CODE_RVA && image.code_size == sizeof sample_code);
    assert(image.entry == image.code_start + 1);
    const uint32_t rvas[] = {CODE_RVA, 0x3000, 0x4000, 0x5000};
    const size_t sizes[] = {sizeof sample_code, 0x18, 0x260, 0x1001};
    const size_t initialized[] = {sizeof sample_code, 0x18, 0x200, 0};
    const unsigned permissions[] = {
        SKR_PE64_SECTION_READ | SKR_PE64_SECTION_EXECUTE,
        SKR_PE64_SECTION_READ,
        SKR_PE64_SECTION_READ | SKR_PE64_SECTION_WRITE,
        SKR_PE64_SECTION_READ | SKR_PE64_SECTION_WRITE
    };
    for (size_t i = 0; i < image.section_count; ++i) {
        const SkrPe64Section *section = &image.sections[i];
        assert(section->bytes == image.bytes + rvas[i]);
        assert(section->base == image_base + rvas[i]);
        assert(section->size == sizes[i] && section->file_size == initialized[i]);
        assert(section->permissions == permissions[i]);
        for (size_t offset = section->file_size; offset < section->size; ++offset)
            assert(section->bytes[offset] == 0);
    }
    assert(!memcmp(image.sections[0].bytes, sample_code, sizeof sample_code));
    assert(image.sections[0].bytes[sizeof sample_code] == 0);
    assert(image.bytes[0x2000] == 0 && image.bytes[0x2fff] == 0);
    assert(image.sections[1].bytes[0] == 0x5a && image.bytes[0x3018] == 0);
    assert(image.sections[2].bytes[0x1ff] == 0x69);
    skr_pe64_free(&image);
}

static void check_compact_image(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_multisection_fixture(file);
    put_le(file + OPTIONAL + 16, 0x401, 4);
    put_le(file + OPTIONAL + 20, 0x400, 4);
    put_le(file + OPTIONAL + 32, 0x200, 4);
    put_le(file + OPTIONAL + 56, 0x1000, 4);
    put_le(file + SECTION + 12, 0x400, 4);
    put_le(file + SECTION + 40 + 12, 0x600, 4);
    put_le(file + SECTION + 80 + 12, 0x800, 4);
    put_le(file + SECTION + 120 + 8, 0x100, 4);
    put_le(file + SECTION + 120 + 12, 0xe00, 4);

    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.size == 0x1000 && image.section_count == 4);
    assert(image.code_start == image_base + 0x400 && image.code_size == sizeof sample_code);
    assert(image.entry == image.code_start + 1);
    assert(image.sections[0].permissions == (SKR_PE64_SECTION_READ | SKR_PE64_SECTION_EXECUTE));
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[2].permissions == (SKR_PE64_SECTION_READ | SKR_PE64_SECTION_WRITE));
    assert(!memcmp(image.sections[0].bytes, file + 0x400, sizeof sample_code));
    assert(!memcmp(image.sections[1].bytes, file + 0x600, 0x18));
    assert(!memcmp(image.sections[2].bytes, file + 0x800, 0x200));
    assert(image.sections[2].size == 0x260 && image.sections[2].bytes[0x25f] == 0);
    assert(image.sections[3].size == 0x100 && !image.sections[3].file_size);
    assert(!image.sections[3].bytes[0] && !image.sections[3].bytes[0xff]);
    skr_pe64_free(&image);

    put_le(file + SECTION + 36, 0xe0000020, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(file + SECTION + 36, 0x60000020, 4);
    put_le(file + SECTION + 80 + 12, 0xa00, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    assert(!image.bytes && !image.section_count);
}

static void check_compact_alignment(void) {
    uint8_t file[0x800] = {0};
    make_fixture(file);
    put_le(file + OPTIONAL + 4, 0x400, 4);
    put_le(file + OPTIONAL + 16, 0x400, 4);
    put_le(file + OPTIONAL + 20, 0x400, 4);
    put_le(file + OPTIONAL + 32, 0x400, 4);
    put_le(file + OPTIONAL + 36, 0x400, 4);
    put_le(file + OPTIONAL + 56, 0x800, 4);
    put_le(file + OPTIONAL + 60, 0x400, 4);
    put_section(file + SECTION, ".text", (uint32_t)sizeof sample_code, 0x400,
                0x400, 0x400, 0x60000020);
    memcpy(file + 0x400, sample_code, sizeof sample_code);

    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    skr_pe64_free(&image);
    put_le(file + OPTIONAL + 36, 0x200, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    assert(!image.bytes && !image.section_count);
}

static void check_invalid_sections(void) {
    const struct {
        size_t offset;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {OPTIONAL + 16, 0x3000, SKR_PE64_INVALID_FORMAT},
        {SECTION + 8, 0x2001, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 12, CODE_RVA, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 20, 0x400, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 36, 0x60000020, SKR_PE64_UNSUPPORTED},
        {SECTION + 40 + 36, 0x80000040, SKR_PE64_UNSUPPORTED},
        {SECTION + 40 + 36, 0x42000040, SKR_PE64_UNSUPPORTED},
        {SECTION + 80 + 16, 0x400, SKR_PE64_INVALID_FORMAT},
        {SECTION + 120 + 8, 0x2001, SKR_PE64_INVALID_FORMAT},
        {SECTION + 120 + 20, 0x800, SKR_PE64_INVALID_FORMAT},
        {SECTION + 120 + 36, 0xc0000040, SKR_PE64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t file[MULTI_FILE_SIZE];
        make_multisection_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, 4);
        SkrPe64Image image = {0};
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }
}

enum {
    EXPORT_DIRECTORY = OPTIONAL + 112,
    EXPORT_RAW = 0x600,
    EXPORT_RVA = 0x3000,
    EXPORT_ADDRESSES = 40,
    EXPORT_NAMES = EXPORT_ADDRESSES + 8,
    EXPORT_ORDINALS = EXPORT_NAMES + 8,
    EXPORT_MODULE = EXPORT_ORDINALS + 4,
    EXPORT_FIRST_NAME = EXPORT_MODULE + sizeof "sample.exe",
    EXPORT_SECOND_NAME = EXPORT_FIRST_NAME + sizeof "_start",
    EXPORT_SIZE = EXPORT_SECOND_NAME + sizeof "sample_export"
};

static void make_export_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_multisection_fixture(file);
    put_le(file + SECTION + 8, 0x10, 4);
    file[0x404] = 0xc3;
    file[0x408] = 0xc3;
    put_section(file + SECTION + 40, ".edata", EXPORT_SIZE, EXPORT_RVA, 0x200, EXPORT_RAW,
                0x40000040);
    put_le(file + EXPORT_DIRECTORY, EXPORT_RVA, 4);
    put_le(file + EXPORT_DIRECTORY + 4, EXPORT_SIZE, 4);
    uint8_t *directory = file + EXPORT_RAW;
    memset(directory, 0, EXPORT_SIZE);
    put_le(directory + 12, EXPORT_RVA + EXPORT_MODULE, 4);
    put_le(directory + 16, 1, 4);
    put_le(directory + 20, 2, 4);
    put_le(directory + 24, 2, 4);
    put_le(directory + 28, EXPORT_RVA + EXPORT_ADDRESSES, 4);
    put_le(directory + 32, EXPORT_RVA + EXPORT_NAMES, 4);
    put_le(directory + 36, EXPORT_RVA + EXPORT_ORDINALS, 4);
    put_le(directory + EXPORT_ADDRESSES, CODE_RVA, 4);
    put_le(directory + EXPORT_ADDRESSES + 4, CODE_RVA + 8, 4);
    put_le(directory + EXPORT_NAMES, EXPORT_RVA + EXPORT_FIRST_NAME, 4);
    put_le(directory + EXPORT_NAMES + 4, EXPORT_RVA + EXPORT_SECOND_NAME, 4);
    put_le(directory + EXPORT_ORDINALS + 2, 1, 2);
    memcpy(directory + EXPORT_MODULE, "sample.exe", sizeof "sample.exe");
    memcpy(directory + EXPORT_FIRST_NAME, "_start", sizeof "_start");
    memcpy(directory + EXPORT_SECOND_NAME, "sample_export", sizeof "sample_export");
}

static void check_export_directory(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_export_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.section_count == 4 && image.code_size == 0x10);
    assert(image.entry == image_base + CODE_RVA + 1);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[1].file_size == EXPORT_SIZE);
    assert(!memcmp(image.sections[1].bytes, file + EXPORT_RAW, EXPORT_SIZE));
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {EXPORT_DIRECTORY, 4, 0, SKR_PE64_INVALID_FORMAT},
        {EXPORT_DIRECTORY, 4, EXPORT_RVA + 1, SKR_PE64_INVALID_FORMAT},
        {EXPORT_DIRECTORY + 4, 4, EXPORT_ADDRESSES - 1, SKR_PE64_INVALID_FORMAT},
        {EXPORT_DIRECTORY + 4, 4, EXPORT_SIZE + 1, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 36, 4, 0xc0000040, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW, 4, 1, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 12, 4, EXPORT_RVA, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 20, 4, 0, SKR_PE64_UNSUPPORTED},
        {EXPORT_RAW + 20, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 24, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 28, 4, EXPORT_RVA + EXPORT_ADDRESSES + 4, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 32, 4, CODE_RVA, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 36, 4, EXPORT_RVA + EXPORT_ORDINALS + 1, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_ADDRESSES, 4, EXPORT_RVA + EXPORT_FIRST_NAME, SKR_PE64_UNSUPPORTED},
        {EXPORT_RAW + EXPORT_ADDRESSES, 4, CODE_RVA + 0x10, SKR_PE64_UNSUPPORTED},
        {EXPORT_RAW + EXPORT_ADDRESSES, 4, 0, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_ADDRESSES, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_NAMES, 4, EXPORT_RVA + EXPORT_SECOND_NAME, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_ORDINALS, 2, 2, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_MODULE, 1, 0, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_FIRST_NAME, 1, 0x80, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_FIRST_NAME, 1, 'z', SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_SIZE - 1, 1, 'x', SKR_PE64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_export_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }
}

static void check_data_exports(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_export_fixture(file);
    uint8_t *addresses = file + EXPORT_RAW + EXPORT_ADDRESSES;
    put_le(addresses, 0x4000, 4);
    put_le(addresses + 4, 0x5000, 4);

    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.code_start == image_base + CODE_RVA && image.code_size == 0x10);
    assert(image.entry == image_base + CODE_RVA + 1);
    assert(image.sections[2].permissions == (SKR_PE64_SECTION_READ | SKR_PE64_SECTION_WRITE));
    assert(image.sections[2].bytes[0] == 0x69);
    assert(image.sections[3].permissions == (SKR_PE64_SECTION_READ | SKR_PE64_SECTION_WRITE));
    assert(!image.sections[3].file_size && !image.sections[3].bytes[0]);
    skr_pe64_free(&image);

    put_le(file + SECTION + 80 + 36, 0x40000040, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.sections[2].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[2].bytes[0] == 0x69);
    skr_pe64_free(&image);

    /* A local data item may share the read-only section after the directory. */
    put_le(file + SECTION + 40 + 8, EXPORT_SIZE + 8, 4);
    put_le(addresses, EXPORT_RVA + EXPORT_SIZE, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    skr_pe64_free(&image);
    put_le(addresses, EXPORT_RVA + EXPORT_SIZE - 1, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);

    put_le(addresses, 0x2000, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    put_le(file + SECTION + 8, 0x210, 4);
    put_le(addresses, CODE_RVA + 0x200, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes && !image.section_count);
}

enum {
    ORDINAL_MODULE = EXPORT_ADDRESSES + 12,
    ORDINAL_EXPORT_SIZE = ORDINAL_MODULE + sizeof "sample.exe"
};

static void make_ordinal_export_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_export_fixture(file);
    put_le(file + EXPORT_DIRECTORY + 4, ORDINAL_EXPORT_SIZE, 4);
    put_le(file + SECTION + 40 + 8, ORDINAL_EXPORT_SIZE, 4);
    uint8_t *directory = file + EXPORT_RAW;
    memset(directory, 0, EXPORT_SIZE);
    put_le(directory + 12, EXPORT_RVA + ORDINAL_MODULE, 4);
    put_le(directory + 16, 7, 4);
    put_le(directory + 20, 3, 4);
    put_le(directory + 28, EXPORT_RVA + EXPORT_ADDRESSES, 4);
    put_le(directory + 32, EXPORT_RVA + ORDINAL_MODULE, 4);
    put_le(directory + 36, EXPORT_RVA + ORDINAL_MODULE, 4);
    put_le(directory + EXPORT_ADDRESSES, CODE_RVA, 4);
    put_le(directory + EXPORT_ADDRESSES + 8, CODE_RVA + 8, 4);
    memcpy(directory + ORDINAL_MODULE, "sample.exe", sizeof "sample.exe");
}

static void check_ordinal_exports(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_ordinal_export_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[1].file_size == ORDINAL_EXPORT_SIZE);
    assert(!memcmp(image.sections[1].bytes, file + EXPORT_RAW, ORDINAL_EXPORT_SIZE));
    skr_pe64_free(&image);

    put_le(file + EXPORT_RAW + 32, 0, 4);
    put_le(file + EXPORT_RAW + 36, 0, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {EXPORT_RAW + 16, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 32, 4, EXPORT_RVA + ORDINAL_MODULE - 1, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + 36, 4, EXPORT_RVA + ORDINAL_MODULE + 1, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + EXPORT_ADDRESSES + 4, 4, EXPORT_RVA + ORDINAL_MODULE, SKR_PE64_UNSUPPORTED},
        {EXPORT_RAW + ORDINAL_MODULE, 1, 0, SKR_PE64_INVALID_FORMAT},
        {EXPORT_RAW + ORDINAL_EXPORT_SIZE - 1, 1, 'x', SKR_PE64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_ordinal_export_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }

    make_ordinal_export_fixture(file);
    memset(file + EXPORT_RAW + EXPORT_ADDRESSES, 0, 12);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    assert(!image.bytes && !image.section_count);
}

enum {
    RESOURCE_DIRECTORY = OPTIONAL + 112 + 2 * 8,
    RESOURCE_RVA = 0x3000,
    RESOURCE_RAW = 0x600,
    RESOURCE_BRANCH_SIZE = 24,
    RESOURCE_DATA_ENTRY = 3 * RESOURCE_BRANCH_SIZE,
    RESOURCE_PAYLOAD = RESOURCE_DATA_ENTRY + 16,
    RESOURCE_PAYLOAD_SIZE = 92,
    RESOURCE_SIZE = RESOURCE_PAYLOAD + RESOURCE_PAYLOAD_SIZE
};

static void make_resource_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_multisection_fixture(file);
    put_section(file + SECTION + 40, ".rsrc", RESOURCE_SIZE, RESOURCE_RVA, 0x200, RESOURCE_RAW,
                0x40000040);
    put_le(file + RESOURCE_DIRECTORY, RESOURCE_RVA, 4);
    put_le(file + RESOURCE_DIRECTORY + 4, RESOURCE_SIZE, 4);
    uint8_t *resource = file + RESOURCE_RAW;
    memset(resource, 0, RESOURCE_SIZE);
    const uint32_t ids[] = {16, 1, 1033};
    for (size_t i = 0; i < sizeof ids / sizeof *ids; ++i) {
        uint8_t *table = resource + i * RESOURCE_BRANCH_SIZE;
        put_le(table + 14, 1, 2);
        put_le(table + 16, ids[i], 4);
        uint64_t child = (i + 1) * RESOURCE_BRANCH_SIZE;
        if (i + 1 < sizeof ids / sizeof *ids) child |= UINT32_C(0x80000000);
        put_le(table + 20, child, 4);
    }
    put_le(resource + RESOURCE_DATA_ENTRY, RESOURCE_RVA + RESOURCE_PAYLOAD, 4);
    put_le(resource + RESOURCE_DATA_ENTRY + 4, RESOURCE_PAYLOAD_SIZE, 4);
    uint8_t *version = resource + RESOURCE_PAYLOAD;
    put_le(version, RESOURCE_PAYLOAD_SIZE, 2);
    put_le(version + 2, 52, 2);
    const char key[] = "VS_VERSION_INFO";
    for (size_t i = 0; i < sizeof key; ++i) version[6 + 2 * i] = (uint8_t)key[i];
    put_le(version + 40, UINT32_C(0xfeef04bd), 4);
    put_le(version + 44, UINT32_C(0x00010000), 4);
}

static void check_version_resource(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_resource_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.code_size == sizeof sample_code && image.entry == image_base + CODE_RVA + 1);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[1].file_size == RESOURCE_SIZE);
    assert(!memcmp(image.sections[1].bytes, file + RESOURCE_RAW, RESOURCE_SIZE));
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {RESOURCE_DIRECTORY, 4, RESOURCE_RVA + 1, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_DIRECTORY + 4, 4, RESOURCE_DATA_ENTRY + 15, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 8, 4, RESOURCE_SIZE - 1, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 36, 4, 0xc0000040, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW, 4, 1, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + 12, 2, 1, SKR_PE64_UNSUPPORTED},
        {RESOURCE_RAW + 14, 2, 2, SKR_PE64_UNSUPPORTED},
        {RESOURCE_RAW + 16, 4, 24, SKR_PE64_UNSUPPORTED},
        {RESOURCE_RAW + 20, 4, UINT32_C(0x80000000), SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + 20, 4, RESOURCE_BRANCH_SIZE, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + 20, 4, UINT32_C(0x80000019), SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + RESOURCE_BRANCH_SIZE + 16, 4, UINT32_C(0x80000000), SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + 2 * RESOURCE_BRANCH_SIZE + 20, 4, UINT32_C(0x80000048), SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + RESOURCE_DATA_ENTRY, 4, RESOURCE_RVA + RESOURCE_DATA_ENTRY, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + RESOURCE_DATA_ENTRY, 4, 0x4000, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + RESOURCE_DATA_ENTRY + 4, 4, 0, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + RESOURCE_DATA_ENTRY + 4, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + RESOURCE_DATA_ENTRY + 12, 4, 1, SKR_PE64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_resource_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }
}

enum {
    LANGUAGE_TABLE = 2 * RESOURCE_BRANCH_SIZE,
    SECOND_LANGUAGE = RESOURCE_DATA_ENTRY,
    FIRST_LANGUAGE_LEAF = SECOND_LANGUAGE + 8,
    SECOND_LANGUAGE_LEAF = FIRST_LANGUAGE_LEAF + 16,
    FIRST_VERSION_PAYLOAD = SECOND_LANGUAGE_LEAF + 16,
    SECOND_VERSION_PAYLOAD = FIRST_VERSION_PAYLOAD + RESOURCE_PAYLOAD_SIZE,
    MULTILINGUAL_RESOURCE_SIZE = SECOND_VERSION_PAYLOAD + RESOURCE_PAYLOAD_SIZE
};

static void make_multilingual_resource_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_resource_fixture(file);
    uint8_t *resource = file + RESOURCE_RAW;
    uint8_t version[RESOURCE_PAYLOAD_SIZE];
    memcpy(version, resource + RESOURCE_PAYLOAD, sizeof version);
    memset(resource + SECOND_LANGUAGE, 0, MULTILINGUAL_RESOURCE_SIZE - SECOND_LANGUAGE);
    put_le(file + SECTION + 40 + 8, MULTILINGUAL_RESOURCE_SIZE, 4);
    put_le(file + RESOURCE_DIRECTORY + 4, MULTILINGUAL_RESOURCE_SIZE, 4);
    put_le(resource + LANGUAGE_TABLE + 14, 2, 2);
    put_le(resource + LANGUAGE_TABLE + 20, FIRST_LANGUAGE_LEAF, 4);
    put_le(resource + SECOND_LANGUAGE, 1036, 4);
    put_le(resource + SECOND_LANGUAGE + 4, SECOND_LANGUAGE_LEAF, 4);
    put_le(resource + FIRST_LANGUAGE_LEAF, RESOURCE_RVA + SECOND_VERSION_PAYLOAD, 4);
    put_le(resource + FIRST_LANGUAGE_LEAF + 4, sizeof version, 4);
    put_le(resource + SECOND_LANGUAGE_LEAF, RESOURCE_RVA + FIRST_VERSION_PAYLOAD, 4);
    put_le(resource + SECOND_LANGUAGE_LEAF + 4, sizeof version, 4);
    memcpy(resource + FIRST_VERSION_PAYLOAD, version, sizeof version);
    put_le(version + 48, UINT32_C(0x00010002), 4);
    memcpy(resource + SECOND_VERSION_PAYLOAD, version, sizeof version);
}

static void check_multilingual_version_resource(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_multilingual_resource_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[1].file_size == MULTILINGUAL_RESOURCE_SIZE);
    assert(!memcmp(image.sections[1].bytes, file + RESOURCE_RAW, MULTILINGUAL_RESOURCE_SIZE));
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {RESOURCE_RAW + LANGUAGE_TABLE + 14, 2, 0, SKR_PE64_UNSUPPORTED},
        {RESOURCE_RAW + LANGUAGE_TABLE + 14, 2, UINT16_MAX, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE, 4, 1033, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE, 4, 1032, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE, 4, UINT32_C(0x80000000), SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + LANGUAGE_TABLE + 20, 4, SECOND_LANGUAGE, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE + 4, 4, FIRST_LANGUAGE_LEAF + 4, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE + 4, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + FIRST_LANGUAGE_LEAF, 4, RESOURCE_RVA + SECOND_LANGUAGE_LEAF, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + FIRST_LANGUAGE_LEAF + 4, 4, RESOURCE_PAYLOAD_SIZE + 1, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE_LEAF, 4, 0x4000, SKR_PE64_INVALID_FORMAT},
        {RESOURCE_RAW + SECOND_LANGUAGE_LEAF + 12, 4, 1, SKR_PE64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_multilingual_resource_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }
}

static void check_empty_import_directory(void) {
    enum { IMPORT = OPTIONAL + 112 + 8, IMPORT_RAW = 0x600, IMPORT_RVA = 0x3000 };
    uint8_t file[MULTI_FILE_SIZE];
    make_multisection_fixture(file);
    memset(file + IMPORT_RAW, 0, 0x200);
    put_le(file + IMPORT, IMPORT_RVA, 4);
    put_le(file + IMPORT + 4, 20, 4);

    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.section_count == 4 && image.sections[1].file_size == 24);
    skr_pe64_free(&image);

    put_le(file + IMPORT + 4, 24, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
    } cases[] = {
        {IMPORT_RAW + 12, 4, IMPORT_RVA + 16}, /* actual DLL Name RVA */
        {IMPORT_RAW + 20, 1, 1}, /* nonzero GNU ld alignment bytes */
        {IMPORT, 4, 0},
        {IMPORT, 4, IMPORT_RVA + 1}, /* unaligned descriptor */
        {IMPORT, 4, IMPORT_RVA + 4}, /* raw padding beyond the virtual extent */
        {IMPORT, 4, CODE_RVA},
        {IMPORT, 4, 0x4000}, /* writable data */
        {IMPORT + 4, 4, 0},
        {IMPORT + 4, 4, 40}, /* only one descriptor is permitted */
        {OPTIONAL + 112 + 12 * 8, 4, IMPORT_RVA}, /* nonempty IAT directory */
        {OPTIONAL + 112 + 13 * 8, 4, IMPORT_RVA} /* delay imports */
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t changed[MULTI_FILE_SIZE];
        memcpy(changed, file, sizeof changed);
        put_le(changed + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(changed, sizeof changed, &image) == SKR_PE64_UNSUPPORTED);
        assert(!image.bytes && !image.section_count);
    }

    /* A table in zero-filled guest memory has no on-disk descriptor. */
    put_le(file + SECTION + 40 + 16, 0, 4);
    put_le(file + SECTION + 40 + 20, 0, 4);
    put_le(file + SECTION + 40 + 36, 0x40000080, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes && !image.section_count);
}

enum {
    EXCEPTION = OPTIONAL + 112 + 3 * 8,
    FUNCTION_RAW = 0x600,
    FUNCTION_RVA = 0x3000,
    UNWIND_RAW = 0x800,
    UNWIND_RVA = 0x4000
};

static void make_exception_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_multisection_fixture(file);
    put_le(file + SECTION + 8, 16, 4);
    put_section(file + SECTION + 40, ".pdata", 24, FUNCTION_RVA, 0x200, FUNCTION_RAW,
                0x40000040);
    put_section(file + SECTION + 80, ".xdata", 12, UNWIND_RVA, 0x200, UNWIND_RAW,
                0x40000040);
    put_le(file + EXCEPTION, FUNCTION_RVA, 4);
    put_le(file + EXCEPTION + 4, 24, 4);
    put_le(file + FUNCTION_RAW, CODE_RVA, 4);
    put_le(file + FUNCTION_RAW + 4, CODE_RVA + 8, 4);
    put_le(file + FUNCTION_RAW + 8, UNWIND_RVA, 4);
    put_le(file + FUNCTION_RAW + 12, CODE_RVA + 8, 4);
    put_le(file + FUNCTION_RAW + 16, CODE_RVA + 16, 4);
    put_le(file + FUNCTION_RAW + 20, UNWIND_RVA + 8, 4);
    const uint8_t unwind[] = {1, 4, 1, 0, 4, 0x42, 0, 0, 1, 0, 0, 0};
    memcpy(file + UNWIND_RAW, unwind, sizeof unwind);
}

static void check_exception_directory(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_exception_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.section_count == 4 && image.code_size == 16);
    assert(image.sections[1].permissions == SKR_PE64_SECTION_READ);
    assert(image.sections[2].permissions == SKR_PE64_SECTION_READ);
    assert(!memcmp(image.sections[1].bytes, file + FUNCTION_RAW, 24));
    assert(!memcmp(image.sections[2].bytes, file + UNWIND_RAW, 12));
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {EXCEPTION, 4, 0, SKR_PE64_INVALID_FORMAT},
        {EXCEPTION, 4, FUNCTION_RVA + 1, SKR_PE64_INVALID_FORMAT},
        {EXCEPTION, 4, FUNCTION_RVA + 4, SKR_PE64_INVALID_FORMAT},
        {EXCEPTION, 4, CODE_RVA, SKR_PE64_INVALID_FORMAT},
        {EXCEPTION + 4, 4, 0, SKR_PE64_INVALID_FORMAT},
        {EXCEPTION + 4, 4, 13, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 36, 4, 0xc0000040, SKR_PE64_INVALID_FORMAT},
        {SECTION + 80 + 36, 4, 0xc0000040, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW, 4, CODE_RVA - 1, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW + 4, 4, CODE_RVA, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW + 8, 4, UNWIND_RVA + 1, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW + 8, 4, 0x5000, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW + 8, 4, UINT32_MAX - 3, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW + 12, 4, CODE_RVA + 4, SKR_PE64_INVALID_FORMAT},
        {FUNCTION_RAW + 16, 4, CODE_RVA + 17, SKR_PE64_INVALID_FORMAT},
        {UNWIND_RAW, 1, 2, SKR_PE64_UNSUPPORTED},
        {UNWIND_RAW, 1, 0x09, SKR_PE64_UNSUPPORTED},
        {UNWIND_RAW, 1, 0x11, SKR_PE64_UNSUPPORTED},
        {UNWIND_RAW, 1, 0x21, SKR_PE64_UNSUPPORTED},
        {UNWIND_RAW + 1, 1, 9, SKR_PE64_INVALID_FORMAT},
        {UNWIND_RAW + 2, 1, UINT8_MAX, SKR_PE64_INVALID_FORMAT},
        {UNWIND_RAW + 3, 1, 0x10, SKR_PE64_INVALID_FORMAT},
        {OPTIONAL + 112 + 9 * 8, 4, UNWIND_RVA, SKR_PE64_UNSUPPORTED}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_exception_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }

    make_exception_fixture(file);
    put_le(file + EXCEPTION + 4, 12, 4);
    put_le(file + SECTION + 80 + 8, 6, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    put_le(file + SECTION + 80 + 8, 8, 4);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    skr_pe64_free(&image);
}

enum {
    DEBUG_DIRECTORY = OPTIONAL + 112 + 6 * 8,
    DEBUG_RAW = 0x600,
    DEBUG_RVA = 0x3000,
    DEBUG_ENTRY_SIZE = 28,
    BUILD_ID_RAW = DEBUG_RAW + DEBUG_ENTRY_SIZE,
    BUILD_ID_RVA = DEBUG_RVA + DEBUG_ENTRY_SIZE,
    BUILD_ID_SIZE = 25,
    BUILD_ID_SECTION_SIZE = DEBUG_ENTRY_SIZE + BUILD_ID_SIZE
};

static void make_build_id_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_multisection_fixture(file);
    put_section(file + SECTION + 40, ".buildid", BUILD_ID_SECTION_SIZE,
                DEBUG_RVA, 0x200, DEBUG_RAW, 0x40000040);
    put_le(file + DEBUG_DIRECTORY, DEBUG_RVA, 4);
    put_le(file + DEBUG_DIRECTORY + 4, DEBUG_ENTRY_SIZE, 4);
    memset(file + DEBUG_RAW, 0, BUILD_ID_SECTION_SIZE);
    put_le(file + DEBUG_RAW + 4, 0x1234, 4);
    put_le(file + DEBUG_RAW + 12, 2, 4);
    put_le(file + DEBUG_RAW + 16, BUILD_ID_SIZE, 4);
    put_le(file + DEBUG_RAW + 20, BUILD_ID_RVA, 4);
    put_le(file + DEBUG_RAW + 24, BUILD_ID_RAW, 4);
    memcpy(file + BUILD_ID_RAW, "RSDS", 4);
    memset(file + BUILD_ID_RAW + 4, 0x5a, 16);
    put_le(file + BUILD_ID_RAW + 20, 1, 4);
}

static void check_build_id(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_build_id_fixture(file);
    SkrPe64Image image = {0};
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_OK);
    assert(image.section_count == 4 && image.code_size == sizeof sample_code);
    const SkrPe64Section *section = &image.sections[1];
    assert(section->permissions == SKR_PE64_SECTION_READ && section->base == image_base + DEBUG_RVA);
    assert(section->size == BUILD_ID_SECTION_SIZE && section->file_size == BUILD_ID_SECTION_SIZE);
    assert(!memcmp(section->bytes, file + DEBUG_RAW, BUILD_ID_SECTION_SIZE));
    skr_pe64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint32_t value;
        SkrPe64Status expected;
    } cases[] = {
        {DEBUG_DIRECTORY, 4, 0, SKR_PE64_INVALID_FORMAT},
        {DEBUG_DIRECTORY, 4, DEBUG_RVA + 1, SKR_PE64_INVALID_FORMAT},
        {DEBUG_DIRECTORY, 4, CODE_RVA, SKR_PE64_INVALID_FORMAT},
        {DEBUG_DIRECTORY, 4, 0x4000, SKR_PE64_INVALID_FORMAT},
        {DEBUG_DIRECTORY + 4, 4, DEBUG_ENTRY_SIZE - 1, SKR_PE64_INVALID_FORMAT},
        {DEBUG_DIRECTORY + 4, 4, DEBUG_ENTRY_SIZE * 2, SKR_PE64_UNSUPPORTED},
        {SECTION + 40 + 8, 4, BUILD_ID_SECTION_SIZE - 1, SKR_PE64_INVALID_FORMAT},
        {SECTION + 40 + 36, 4, 0xc0000040, SKR_PE64_INVALID_FORMAT},
        {DEBUG_RAW, 4, 1, SKR_PE64_INVALID_FORMAT},
        {DEBUG_RAW + 8, 2, 1, SKR_PE64_INVALID_FORMAT},
        {DEBUG_RAW + 12, 4, 16, SKR_PE64_UNSUPPORTED},
        {DEBUG_RAW + 16, 4, BUILD_ID_SIZE + 1, SKR_PE64_UNSUPPORTED},
        {DEBUG_RAW + 20, 4, DEBUG_RVA, SKR_PE64_INVALID_FORMAT},
        {DEBUG_RAW + 24, 4, BUILD_ID_RAW + 1, SKR_PE64_INVALID_FORMAT},
        {DEBUG_RAW + 24, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {BUILD_ID_RAW, 1, 'N', SKR_PE64_UNSUPPORTED},
        {BUILD_ID_RAW + 20, 4, 2, SKR_PE64_UNSUPPORTED},
        {BUILD_ID_RAW + 24, 1, 'a', SKR_PE64_UNSUPPORTED},
        {OPTIONAL + 112 + 5 * 8, 4, DEBUG_RVA, SKR_PE64_UNSUPPORTED}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_build_id_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_pe64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.section_count);
    }

    make_build_id_fixture(file);
    put_section(file + SECTION + 40, ".buildid", BUILD_ID_SECTION_SIZE,
                DEBUG_RVA, 0, 0, 0x40000080);
    assert(skr_pe64_load(file, sizeof file, &image) == SKR_PE64_INVALID_FORMAT);
    assert(!image.bytes && !image.section_count);
}

static void check_malformed_images(void) {
    const struct Mutation {
        const char *description;
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrPe64Status expected;
    } cases[] = {
        {"DOS signature", 0, 2, 0, SKR_PE64_INVALID_FORMAT},
        {"DOS header overlap", 0x3c, 4, 60, SKR_PE64_INVALID_FORMAT},
        {"PE header out of file", 0x3c, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {"PE signature", PE, 4, 0, SKR_PE64_INVALID_FORMAT},
        {"IA-32 machine", PE + 4, 2, 0x014c, SKR_PE64_UNSUPPORTED},
        {"empty section table", PE + 6, 2, 0, SKR_PE64_INVALID_FORMAT},
        {"section-count limit", PE + 6, 2, SKR_PE64_MAX_SECTIONS + 1u, SKR_PE64_UNSUPPORTED},
        {"COFF symbol table", PE + 12, 4, 0x3f0, SKR_PE64_UNSUPPORTED},
        {"missing optional header", PE + 20, 2, 0, SKR_PE64_INVALID_FORMAT},
        {"short optional header", PE + 20, 2, 111, SKR_PE64_INVALID_FORMAT},
        {"directories outside declared header", PE + 20, 2, 112, SKR_PE64_INVALID_FORMAT},
        {"DLL file", PE + 22, 2, 0x2023, SKR_PE64_UNSUPPORTED},
        {"PE32 magic", OPTIONAL, 2, 0x10b, SKR_PE64_UNSUPPORTED},
        {"entry in headers", OPTIONAL + 16, 4, 0x100, SKR_PE64_INVALID_FORMAT},
        {"entry in raw padding", OPTIONAL + 16, 4, CODE_RVA + 4, SKR_PE64_INVALID_FORMAT},
        {"misaligned base", OPTIONAL + 24, 8, image_base + 1, SKR_PE64_INVALID_FORMAT},
        {"noncanonical base", OPTIONAL + 24, 8, UINT64_MAX - 0xffff, SKR_PE64_UNSUPPORTED},
        {"non-power-of-two alignment", OPTIONAL + 36, 4, 0x300, SKR_PE64_INVALID_FORMAT},
        {"misaligned image", OPTIONAL + 56, 4, 0x2100, SKR_PE64_INVALID_FORMAT},
        {"oversize image", OPTIONAL + 56, 4, 128 * 1024 * 1024, SKR_PE64_UNSUPPORTED},
        {"small headers", OPTIONAL + 60, 4, 0x100, SKR_PE64_INVALID_FORMAT},
        {"headers beyond file", OPTIONAL + 60, 4, 0x600, SKR_PE64_INVALID_FORMAT},
        {"native driver", OPTIONAL + 68, 2, 1, SKR_PE64_UNSUPPORTED},
        {"dynamic base", OPTIONAL + 70, 2, 0x0140, SKR_PE64_UNSUPPORTED},
        {"reserved loader flags", OPTIONAL + 104, 4, 1, SKR_PE64_UNSUPPORTED},
        {"declared directory overflow", OPTIONAL + 108, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {"import directory", OPTIONAL + 112 + 8, 4, CODE_RVA, SKR_PE64_UNSUPPORTED},
        {"relocations directory", OPTIONAL + 112 + 5 * 8 + 4, 4, 4, SKR_PE64_UNSUPPORTED},
        {"TLS directory", OPTIONAL + 112 + 9 * 8, 4, CODE_RVA, SKR_PE64_UNSUPPORTED},
        {"virtual extent overflow", SECTION + 8, 4, UINT32_MAX, SKR_PE64_INVALID_FORMAT},
        {"section overlaps headers", SECTION + 12, 4, 0, SKR_PE64_INVALID_FORMAT},
        {"misaligned section address", SECTION + 12, 4, CODE_RVA + 1, SKR_PE64_INVALID_FORMAT},
        {"raw extent overflow", SECTION + 16, 4, 0xfffffe00, SKR_PE64_INVALID_FORMAT},
        {"raw location overlaps headers", SECTION + 20, 4, 0, SKR_PE64_INVALID_FORMAT},
        {"raw location misaligned", SECTION + 20, 4, CODE_OFFSET + 1, SKR_PE64_INVALID_FORMAT},
        {"raw location overflows", SECTION + 20, 4, 0xfffffe00, SKR_PE64_INVALID_FORMAT},
        {"section relocation table", SECTION + 24, 4, CODE_OFFSET, SKR_PE64_UNSUPPORTED},
        {"writable code section", SECTION + 36, 4, 0xe0000020, SKR_PE64_UNSUPPORTED},
        {"nonexecutable section", SECTION + 36, 4, 0x40000020, SKR_PE64_UNSUPPORTED}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t file[FILE_SIZE];
        make_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        SkrPe64Image image = {0};
        SkrPe64Status status = skr_pe64_load(file, sizeof file, &image);
        if (status != cases[i].expected)
            fprintf(stderr, "%s: %s\n", cases[i].description, skr_pe64_status_name(status));
        assert(status == cases[i].expected && !image.bytes && !image.entry);
    }
}

static void check_truncation(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    SkrPe64Image image = {0};
    for (size_t size = 0; size < sizeof file; ++size)
        assert(skr_pe64_load(file, size, &image) == SKR_PE64_INVALID_FORMAT);
    assert(skr_pe64_load(NULL, sizeof file, &image) == SKR_PE64_INVALID_ARGUMENT);
    assert(skr_pe64_load(file, sizeof file, NULL) == SKR_PE64_INVALID_ARGUMENT);
    assert(skr_pe64_load(file, SKR_PE64_MAX_FILE_BYTES + 1u, &image) == SKR_PE64_UNSUPPORTED);
    assert(!image.bytes);
}

int main(void) {
    check_image();
    check_zero_fill_and_top_of_address_space();
    check_multisection_image();
    check_efi_relocations();
    check_compact_image();
    check_compact_alignment();
    check_invalid_sections();
    check_export_directory();
    check_data_exports();
    check_ordinal_exports();
    check_version_resource();
    check_multilingual_version_resource();
    check_empty_import_directory();
    check_exception_directory();
    check_build_id();
    check_malformed_images();
    check_truncation();
    puts("PE32+ AMD64 bounded image loading and section permissions: PASS");
    return 0;
}
