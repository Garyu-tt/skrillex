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
           !image.code_start && !image.code_size);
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
        {"multiple sections", PE + 6, 2, 2, SKR_PE64_UNSUPPORTED},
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
        {"low section alignment", OPTIONAL + 32, 4, 0x200, SKR_PE64_UNSUPPORTED},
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
    check_malformed_images();
    check_truncation();
    puts("PE32+ AMD64 bounded image loading: PASS");
    return 0;
}
