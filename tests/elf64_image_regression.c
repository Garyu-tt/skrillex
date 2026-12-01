/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/elf64_image.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PROGRAM = 64,
    STACK = PROGRAM + 56,
    LOAD_OFFSET = 0x1000,
    LOAD_SIZE = 6,
    FILE_SIZE = LOAD_OFFSET + LOAD_SIZE,
    IMAGE_SIZE = 0x1000
};

static const uint64_t image_base = UINT64_C(0x140000000);
static const uint8_t sample_code[LOAD_SIZE] = {0xb8, 0x2a, 0, 0, 0, 0xc3};

static void put_le(uint8_t *bytes, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        bytes[i] = (uint8_t)value;
        value >>= 8;
    }
}

static void make_fixture(uint8_t file[FILE_SIZE]) {
    memset(file, 0, FILE_SIZE);
    put_le(file, 0x464c457f, 4);
    file[4] = 2;
    file[5] = 1;
    file[6] = 1;
    put_le(file + 16, 2, 2);
    put_le(file + 18, 62, 2);
    put_le(file + 20, 1, 4);
    put_le(file + 24, image_base, 8);
    put_le(file + 32, PROGRAM, 8);
    put_le(file + 52, PROGRAM, 2);
    put_le(file + 54, 56, 2);
    put_le(file + 56, 2, 2);

    put_le(file + PROGRAM, 1, 4);
    put_le(file + PROGRAM + 4, 5, 4);
    put_le(file + PROGRAM + 8, LOAD_OFFSET, 8);
    put_le(file + PROGRAM + 16, image_base, 8);
    put_le(file + PROGRAM + 24, image_base, 8);
    put_le(file + PROGRAM + 32, LOAD_SIZE, 8);
    put_le(file + PROGRAM + 40, IMAGE_SIZE, 8);
    put_le(file + PROGRAM + 48, 0x1000, 8);

    put_le(file + STACK, 0x6474e551, 4);
    put_le(file + STACK + 4, 6, 4);
    put_le(file + STACK + 48, 0x10, 8);
    memcpy(file + LOAD_OFFSET, sample_code, LOAD_SIZE);
}

static void check_image(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.bytes != file && image.base == image_base && image.size == IMAGE_SIZE);
    assert(image.entry == image_base && image.code_start == image.base);
    assert(image.code_size == LOAD_SIZE && !memcmp(image.bytes, sample_code, LOAD_SIZE));
    assert(image.bytes[LOAD_SIZE] == 0 && image.bytes[IMAGE_SIZE - 1] == 0);
    file[LOAD_OFFSET] ^= 0xff;
    assert(image.bytes[0] == sample_code[0]);

    uint8_t *owned = image.bytes;
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_ARGUMENT);
    assert(image.bytes == owned && image.base == image_base);
    skr_elf64_free(&image);
    assert(!image.bytes && !image.size && !image.base && !image.entry &&
           !image.code_start && !image.code_size);
    skr_elf64_free(&image);
    skr_elf64_free(NULL);
}

static void check_supported_metadata_and_alignments(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    file[7] = 3;
    /* Section-table fields are deliberately outside the loading contract. */
    put_le(file + 40, UINT64_MAX, 8);
    put_le(file + 58, 64, 2);
    put_le(file + 60, 3, 2);
    put_le(file + 62, 2, 2);
    put_le(file + STACK, 0, 4);
    put_le(file + STACK + 32, UINT64_MAX, 8);
    put_le(file + 24, image_base - 8, 8);
    put_le(file + PROGRAM + 8, LOAD_OFFSET - 8, 8);
    put_le(file + PROGRAM + 16, image_base - 8, 8);
    memcpy(file + LOAD_OFFSET - 8, sample_code, LOAD_SIZE);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.base == image_base - 8 && image.code_start == image.base);
    assert(!memcmp(image.bytes, sample_code, LOAD_SIZE));
    skr_elf64_free(&image);
}

static void check_top_of_address_space(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    const uint64_t last_page = UINT64_C(0x00007ffffffff000);
    put_le(file + 24, last_page + LOAD_SIZE - 1, 8);
    put_le(file + PROGRAM + 16, last_page, 8);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.base + image.size - 1 == UINT64_C(0x00007fffffffffff));
    assert(image.entry == image.code_start + image.code_size - 1);
    skr_elf64_free(&image);

    put_le(file + 24, last_page + LOAD_SIZE, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);
    put_le(file + 24, last_page, 8);
    put_le(file + PROGRAM + 40, IMAGE_SIZE + 1, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);
    assert(!image.bytes);
}

static void check_malformed_images(void) {
    const struct Mutation {
        const char *description;
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status expected;
    } cases[] = {
        {"ELF signature", 0, 4, 0, SKR_ELF64_INVALID_FORMAT},
        {"ELFCLASS32", 4, 1, 1, SKR_ELF64_UNSUPPORTED},
        {"big endian", 5, 1, 2, SKR_ELF64_UNSUPPORTED},
        {"ident version", 6, 1, 0, SKR_ELF64_UNSUPPORTED},
        {"unsupported OS ABI", 7, 1, 9, SKR_ELF64_UNSUPPORTED},
        {"unsupported ABI version", 8, 1, 1, SKR_ELF64_UNSUPPORTED},
        {"shared object", 16, 2, 3, SKR_ELF64_UNSUPPORTED},
        {"wrong ISA", 18, 2, 183, SKR_ELF64_UNSUPPORTED},
        {"ELF version", 20, 4, 0, SKR_ELF64_UNSUPPORTED},
        {"entry below initialized segment", 24, 8, image_base - 1, SKR_ELF64_INVALID_FORMAT},
        {"entry in virtual zero fill", 24, 8, image_base + LOAD_SIZE, SKR_ELF64_INVALID_FORMAT},
        {"program offset below header", 32, 8, 56, SKR_ELF64_INVALID_FORMAT},
        {"misaligned program offset", 32, 8, PROGRAM + 4, SKR_ELF64_INVALID_FORMAT},
        {"program offset overflow", 32, 8, UINT64_MAX - 7, SKR_ELF64_INVALID_FORMAT},
        {"AMD64 flags", 48, 4, 1, SKR_ELF64_UNSUPPORTED},
        {"wrong ELF header size", 52, 2, 56, SKR_ELF64_INVALID_FORMAT},
        {"wrong program header size", 54, 2, 64, SKR_ELF64_INVALID_FORMAT},
        {"no program headers", 56, 2, 0, SKR_ELF64_INVALID_FORMAT},
        {"extended program count", 56, 2, 0xffff, SKR_ELF64_UNSUPPORTED},
        {"no PT_LOAD", PROGRAM, 4, 0, SKR_ELF64_INVALID_FORMAT},
        {"write-execute load", PROGRAM + 4, 4, 7, SKR_ELF64_UNSUPPORTED},
        {"read-only load", PROGRAM + 4, 4, 4, SKR_ELF64_UNSUPPORTED},
        {"load offset overflow", PROGRAM + 8, 8, UINT64_MAX, SKR_ELF64_INVALID_FORMAT},
        {"zero segment base", PROGRAM + 16, 8, 0, SKR_ELF64_INVALID_FORMAT},
        {"noncanonical segment base", PROGRAM + 16, 8, UINT64_MAX - 0xfff, SKR_ELF64_UNSUPPORTED},
        {"unaligned relative base", PROGRAM + 16, 8, image_base + 1, SKR_ELF64_INVALID_FORMAT},
        {"zero initialized length", PROGRAM + 32, 8, 0, SKR_ELF64_INVALID_FORMAT},
        {"segment extends beyond file", PROGRAM + 32, 8, LOAD_SIZE + 1, SKR_ELF64_INVALID_FORMAT},
        {"segment filesz > memsz", PROGRAM + 40, 8, LOAD_SIZE - 1, SKR_ELF64_INVALID_FORMAT},
        {"image size limit", PROGRAM + 40, 8, UINT64_MAX, SKR_ELF64_UNSUPPORTED},
        {"small segment alignment", PROGRAM + 48, 8, 1, SKR_ELF64_UNSUPPORTED},
        {"non-power-of-two segment alignment", PROGRAM + 48, 8, 0x1100, SKR_ELF64_INVALID_FORMAT},
        {"second load", STACK, 4, 1, SKR_ELF64_UNSUPPORTED},
        {"dynamic loader metadata", STACK, 4, 2, SKR_ELF64_UNSUPPORTED},
        {"program interpreter", STACK, 4, 3, SKR_ELF64_UNSUPPORTED},
        {"thread-local storage", STACK, 4, 7, SKR_ELF64_UNSUPPORTED},
        {"executable GNU stack", STACK + 4, 4, 7, SKR_ELF64_UNSUPPORTED},
        {"nonempty GNU stack", STACK + 40, 8, 8, SKR_ELF64_UNSUPPORTED}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t file[FILE_SIZE];
        make_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        SkrElf64Image image = {0};
        SkrElf64Status status = skr_elf64_load(file, sizeof file, &image);
        if (status != cases[i].expected)
            fprintf(stderr, "%s: %s\n", cases[i].description, skr_elf64_status_name(status));
        assert(status == cases[i].expected && !image.bytes && !image.entry);
    }
}

static void check_truncation(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    SkrElf64Image image = {0};
    for (size_t size = 0; size < sizeof file; ++size)
        assert(skr_elf64_load(file, size, &image) == SKR_ELF64_INVALID_FORMAT);
    assert(skr_elf64_load(NULL, sizeof file, &image) == SKR_ELF64_INVALID_ARGUMENT);
    assert(skr_elf64_load(file, sizeof file, NULL) == SKR_ELF64_INVALID_ARGUMENT);
    assert(skr_elf64_load(file, SKR_ELF64_MAX_FILE_BYTES + 1u, &image) == SKR_ELF64_UNSUPPORTED);
    assert(!image.bytes);
}

int main(void) {
    check_image();
    check_supported_metadata_and_alignments();
    check_top_of_address_space();
    check_malformed_images();
    check_truncation();
    puts("ELF64 x86-64 bounded image loading: PASS");
    return 0;
}
