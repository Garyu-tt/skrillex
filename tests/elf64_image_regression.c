/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/elf64_image.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    PROGRAM = 64,
    PROGRAM_SIZE = 56,
    STACK = PROGRAM + 56,
    LOAD_OFFSET = 0x1000,
    LOAD_SIZE = 6,
    FILE_SIZE = LOAD_OFFSET + LOAD_SIZE,
    IMAGE_SIZE = 0x1000
};

enum {
    GNU_EH_FRAME = 0x6474e550,
    GNU_STACK = 0x6474e551,
    GNU_RELRO = 0x6474e552,
    GNU_PROPERTY = 0x6474e553,
    GNU_SFRAME = 0x6474e554,
    MULTI_PHDR = PROGRAM,
    MULTI_HEADERS = MULTI_PHDR + PROGRAM_SIZE,
    MULTI_CODE = MULTI_HEADERS + PROGRAM_SIZE,
    MULTI_DATA = MULTI_CODE + PROGRAM_SIZE,
    MULTI_BSS = MULTI_DATA + PROGRAM_SIZE,
    MULTI_NOTE = MULTI_BSS + PROGRAM_SIZE,
    MULTI_STACK = MULTI_NOTE + PROGRAM_SIZE,
    MULTI_PROPERTY = MULTI_STACK + PROGRAM_SIZE,
    PROPERTY_NOTE_OFFSET = 0x200,
    PROPERTY_NOTE_SIZE = 0x20,
    MULTI_DATA_OFFSET = 0x2000,
    MULTI_DATA_SIZE = 8,
    MULTI_FILE_SIZE = MULTI_DATA_OFFSET + MULTI_DATA_SIZE
};

enum {
    SFRAME_OFFSET = 0x1c8,
    SFRAME_HEADER_SIZE = 28,
    SFRAME_SIZE = 52
};

enum {
    RELRO_DATA_BYTES = 0x2000 + MULTI_DATA_SIZE,
    RELRO_DATA_MEMORY = 0x2018,
    RELRO_FILE_SIZE = MULTI_DATA_OFFSET + RELRO_DATA_BYTES,
    RELRO_OFFSET = MULTI_DATA_OFFSET + 0x1800,
    RELRO_LENGTH = 0x800
};

static const uint64_t image_base = UINT64_C(0x140000000);
static const uint8_t sample_code[LOAD_SIZE] = {0xb8, 0x2a, 0, 0, 0, 0xc3};
static const uint8_t sample_data[MULTI_DATA_SIZE] = {1, 2, 4, 8, 16, 32, 64, 128};

static void put_le(uint8_t *bytes, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        bytes[i] = (uint8_t)value;
        value >>= 8;
    }
}

static void write_header(uint8_t *file, uint64_t entry, unsigned program_count) {
    put_le(file, 0x464c457f, 4);
    file[4] = 2;
    file[5] = 1;
    file[6] = 1;
    put_le(file + 16, 2, 2);
    put_le(file + 18, 62, 2);
    put_le(file + 20, 1, 4);
    put_le(file + 24, entry, 8);
    put_le(file + 32, PROGRAM, 8);
    put_le(file + 52, PROGRAM, 2);
    put_le(file + 54, PROGRAM_SIZE, 2);
    put_le(file + 56, program_count, 2);
}

static void write_program(uint8_t *program, uint32_t type, uint32_t flags,
                          uint64_t offset, uint64_t base,
                          uint64_t filesz, uint64_t memsz, uint64_t alignment) {
    put_le(program, type, 4);
    put_le(program + 4, flags, 4);
    put_le(program + 8, offset, 8);
    put_le(program + 16, base, 8);
    put_le(program + 24, base, 8);
    put_le(program + 32, filesz, 8);
    put_le(program + 40, memsz, 8);
    put_le(program + 48, alignment, 8);
}

static void make_fixture(uint8_t file[FILE_SIZE]) {
    memset(file, 0, FILE_SIZE);
    write_header(file, image_base, 2);
    write_program(file + PROGRAM, 1, 5, LOAD_OFFSET, image_base,
                  LOAD_SIZE, IMAGE_SIZE, 0x1000);
    write_program(file + STACK, GNU_STACK, 6, 0, 0, 0, 0, 0x10);
    memcpy(file + LOAD_OFFSET, sample_code, LOAD_SIZE);
}

static void make_multi_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    memset(file, 0, MULTI_FILE_SIZE);
    const unsigned count = 7;
    write_header(file, image_base + 0x1000, count);
    write_program(file + MULTI_PHDR, 6, 4, PROGRAM, image_base + PROGRAM,
                  count * PROGRAM_SIZE, count * PROGRAM_SIZE, 8);
    write_program(file + MULTI_HEADERS, 1, 4, 0, image_base,
                  0x200, 0x200, 0x1000);
    write_program(file + MULTI_CODE, 1, 5, LOAD_OFFSET, image_base + 0x1000,
                  LOAD_SIZE, 0x20, 0x1000);
    write_program(file + MULTI_DATA, 1, 6, MULTI_DATA_OFFSET, image_base + 0x3000,
                  MULTI_DATA_SIZE, 0x20, 0x1000);
    write_program(file + MULTI_BSS, 1, 6, 0x4000, image_base + 0x4000,
                  0, 0x40, 0x1000);
    write_program(file + MULTI_NOTE, 4, 4, 0x1e0, image_base + 0x1e0,
                  0x10, 0x10, 4);
    write_program(file + MULTI_STACK, GNU_STACK, 6, 0, 0, 0, 0, 0x10);
    memcpy(file + LOAD_OFFSET, sample_code, LOAD_SIZE);
    memcpy(file + MULTI_DATA_OFFSET, sample_data, MULTI_DATA_SIZE);
}

static void make_property_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_multi_fixture(file);
    const unsigned count = 8;
    put_le(file + 56, count, 2);
    write_program(file + MULTI_PHDR, 6, 4, PROGRAM, image_base + PROGRAM,
                  count * PROGRAM_SIZE, count * PROGRAM_SIZE, 8);
    const uint64_t headers_size = PROPERTY_NOTE_OFFSET + 2 * PROPERTY_NOTE_SIZE;
    write_program(file + MULTI_HEADERS, 1, 4, 0, image_base,
                  headers_size, headers_size, 0x1000);
    uint64_t note_base = image_base + PROPERTY_NOTE_OFFSET;
    write_program(file + MULTI_NOTE, 4, 4, PROPERTY_NOTE_OFFSET, note_base,
                  PROPERTY_NOTE_SIZE, PROPERTY_NOTE_SIZE, 8);
    write_program(file + MULTI_PROPERTY, GNU_PROPERTY, 4, PROPERTY_NOTE_OFFSET, note_base,
                  PROPERTY_NOTE_SIZE, PROPERTY_NOTE_SIZE, 8);

    uint8_t *note = file + PROPERTY_NOTE_OFFSET;
    put_le(note, 4, 4);
    put_le(note + 4, 16, 4);
    put_le(note + 8, 5, 4);
    memcpy(note + 12, "GNU", sizeof "GNU");
    put_le(note + 16, UINT32_C(0xc0008002), 4);
    put_le(note + 20, 4, 4);
    put_le(note + 24, 1, 4);
}

static void make_sframe_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_multi_fixture(file);
    write_program(file + MULTI_NOTE, GNU_SFRAME, 4, SFRAME_OFFSET,
                  image_base + SFRAME_OFFSET, SFRAME_SIZE, SFRAME_SIZE, 8);
    uint8_t *sframe = file + SFRAME_OFFSET;
    put_le(sframe, 0xdee2, 2);
    sframe[2] = 3;
    sframe[3] = 5;
    sframe[4] = 3;
    sframe[6] = 0xf8;
    put_le(sframe + 8, 1, 4);
    put_le(sframe + 12, 1, 4);
    put_le(sframe + 16, 8, 4);
    put_le(sframe + 24, 16, 4);
    put_le(sframe + SFRAME_HEADER_SIZE, 0x1000 - SFRAME_OFFSET - SFRAME_HEADER_SIZE, 8);
    put_le(sframe + SFRAME_HEADER_SIZE + 8, LOAD_SIZE, 4);
    const uint8_t row[] = {1, 0, 0, 0, 0, 0, 3, 8};
    memcpy(sframe + SFRAME_HEADER_SIZE + 16, row, sizeof row);
}

static void make_relro_fixture(uint8_t file[RELRO_FILE_SIZE]) {
    make_multi_fixture(file);
    write_program(file + MULTI_DATA, 1, 6, MULTI_DATA_OFFSET, image_base + 0x3000,
                  RELRO_DATA_BYTES, RELRO_DATA_MEMORY, 0x1000);
    put_le(file + MULTI_BSS + 16, image_base + 0x6000, 8);
    write_program(file + MULTI_NOTE, GNU_RELRO, 4, RELRO_OFFSET, image_base + 0x4800,
                  RELRO_LENGTH, RELRO_LENGTH, 1);
    memset(file + MULTI_DATA_OFFSET, 0x13, 0x1000);
    memset(file + MULTI_DATA_OFFSET + 0x1000, 0x27, 0x1000);
    memcpy(file + MULTI_DATA_OFFSET + 0x2000, sample_data, MULTI_DATA_SIZE);
}

static void check_image(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.bytes != file && image.base == image_base && image.size == IMAGE_SIZE);
    assert(image.entry == image_base && image.code_start == image.base);
    assert(image.code_size == LOAD_SIZE && !memcmp(image.bytes, sample_code, LOAD_SIZE));
    assert(image.segment_count == 1 && image.segments[0].bytes == image.bytes);
    assert(image.segments[0].base == image.base && image.segments[0].size == image.size);
    assert(image.segments[0].file_size == LOAD_SIZE);
    assert(image.segments[0].permissions ==
           (SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_EXECUTE));
    assert(image.bytes[LOAD_SIZE] == 0 && image.bytes[IMAGE_SIZE - 1] == 0);
    file[LOAD_OFFSET] ^= 0xff;
    assert(image.bytes[0] == sample_code[0]);

    uint8_t *owned = image.bytes;
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_ARGUMENT);
    assert(image.bytes == owned && image.base == image_base);
    skr_elf64_free(&image);
    assert(!image.bytes && !image.size && !image.base && !image.entry &&
           !image.code_start && !image.code_size && !image.segment_count &&
           !image.segments[0].bytes);
    skr_elf64_free(&image);
    skr_elf64_free(NULL);
}

static void check_separate_load_segments(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_multi_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.base == image_base && image.size == 0x4040 && image.segment_count == 4);
    assert(image.code_start == image_base + 0x1000 && image.entry == image.code_start);
    assert(image.code_size == LOAD_SIZE);

    const SkrElf64Segment *headers = &image.segments[0];
    assert(headers->base == image_base && headers->bytes == image.bytes);
    assert(headers->permissions == SKR_ELF64_SEGMENT_READ);
    assert(headers->size == 0x200 && headers->file_size == headers->size);
    assert(!memcmp(headers->bytes, file, headers->file_size));

    const SkrElf64Segment *code = &image.segments[1];
    assert(code->base == image.code_start && code->bytes == image.bytes + 0x1000);
    assert(code->permissions == (SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_EXECUTE));
    assert(code->size == 0x20 && code->file_size == LOAD_SIZE);
    assert(!memcmp(code->bytes, sample_code, LOAD_SIZE));
    assert(code->bytes[LOAD_SIZE] == 0);

    const SkrElf64Segment *data = &image.segments[2];
    assert(data->base == image_base + 0x3000 && data->bytes == image.bytes + 0x3000);
    assert(data->permissions == (SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_WRITE));
    assert(data->size == 0x20 && data->file_size == MULTI_DATA_SIZE);
    assert(!memcmp(data->bytes, sample_data, MULTI_DATA_SIZE));
    for (size_t i = data->file_size; i < data->size; ++i) assert(!data->bytes[i]);
    assert(!image.bytes[0x2000]);

    const SkrElf64Segment *bss = &image.segments[3];
    assert(bss->base == image_base + 0x4000 && bss->bytes == image.bytes + 0x4000);
    assert(bss->permissions == data->permissions && bss->size == 0x40 && !bss->file_size);
    for (size_t i = 0; i < bss->size; ++i) assert(!bss->bytes[i]);

    data->bytes[0] = 0x80;
    assert(image.bytes[0x3000] == 0x80 && file[MULTI_DATA_OFFSET] == sample_data[0]);
    assert(code->bytes[0] == sample_code[0]);
    skr_elf64_free(&image);
}

static void check_compact_load_segments(void) {
    enum {
        COMPACT_ALIGNMENT = 0x200,
        COMPACT_READONLY = PROGRAM + 2 * PROGRAM_SIZE,
        COMPACT_WRITABLE = PROGRAM + 3 * PROGRAM_SIZE,
        COMPACT_DATA_OFFSET = 0x408,
        COMPACT_DATA_ADDRESS = 0x608
    };
    uint8_t file[COMPACT_DATA_OFFSET + MULTI_DATA_SIZE] = {0};
    write_header(file, image_base + 0x200, 5);
    write_program(file + PROGRAM, 1, 4, 0, image_base, 0x158, 0x158, COMPACT_ALIGNMENT);
    write_program(file + PROGRAM + PROGRAM_SIZE, 1, 5, 0x200, image_base + 0x200,
                  LOAD_SIZE, 0x20, COMPACT_ALIGNMENT);
    write_program(file + COMPACT_READONLY, 1, 4, 0x400, image_base + 0x400,
                  MULTI_DATA_SIZE, MULTI_DATA_SIZE, COMPACT_ALIGNMENT);
    write_program(file + COMPACT_WRITABLE, 1, 6, COMPACT_DATA_OFFSET,
                  image_base + COMPACT_DATA_ADDRESS, MULTI_DATA_SIZE, 0x10, COMPACT_ALIGNMENT);
    write_program(file + PROGRAM + 4 * PROGRAM_SIZE, 0x6474e551, 6, 0, 0, 0, 0, 0x10);
    memcpy(file + 0x200, sample_code, LOAD_SIZE);
    memcpy(file + 0x400, sample_data, MULTI_DATA_SIZE);
    memset(file + COMPACT_DATA_OFFSET, 0x42, MULTI_DATA_SIZE);

    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 4 && image.size == COMPACT_DATA_ADDRESS + 0x10);
    assert(image.code_start == image_base + 0x200 && image.code_size == LOAD_SIZE);
    const SkrElf64Segment *data = &image.segments[3];
    assert(image.segments[2].permissions == SKR_ELF64_SEGMENT_READ);
    assert(data->permissions == (SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_WRITE));
    assert(data->base == image_base + COMPACT_DATA_ADDRESS && data->size == 0x10);
    assert(data->file_size == MULTI_DATA_SIZE);
    assert(!memcmp(data->bytes, file + COMPACT_DATA_OFFSET, data->file_size));
    assert(!data->bytes[8] && !data->bytes[15]);
    skr_elf64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status status;
    } cases[] = {
        {COMPACT_WRITABLE + 4, 4, 7, SKR_ELF64_UNSUPPORTED},
        {COMPACT_WRITABLE + 16, 8, image_base + COMPACT_DATA_ADDRESS + 1, SKR_ELF64_INVALID_FORMAT},
        {COMPACT_WRITABLE + 48, 8, 0x300, SKR_ELF64_INVALID_FORMAT},
        {COMPACT_READONLY + 40, 8, 0x210, SKR_ELF64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t changed[sizeof file];
        memcpy(changed, file, sizeof changed);
        put_le(changed + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_elf64_load(changed, sizeof changed, &image) == cases[i].status);
        assert(!image.bytes && !image.segment_count);
    }

    put_le(file + COMPACT_WRITABLE + 16, image_base + COMPACT_DATA_ADDRESS + 1, 8);
    for (uint64_t alignment = 0; alignment <= 1; ++alignment) {
        put_le(file + COMPACT_WRITABLE + 48, alignment, 8);
        assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
        assert(data->base == image_base + COMPACT_DATA_ADDRESS + 1);
        skr_elf64_free(&image);
    }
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

static void check_stack_reserve(void) {
    uint8_t file[FILE_SIZE];
    make_fixture(file);
    put_le(file + STACK + 40, SKR_ELF64_MAX_STACK_RESERVE_BYTES, 8);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 1 && image.size == IMAGE_SIZE);
    assert(image.code_size == LOAD_SIZE && !memcmp(image.bytes, sample_code, LOAD_SIZE));
    skr_elf64_free(&image);

    put_le(file + 56, 3, 2);
    memcpy(file + STACK + PROGRAM_SIZE, file + STACK, PROGRAM_SIZE);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);
    assert(!image.bytes && !image.segment_count);
}

static void check_unwind_header(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_multi_fixture(file);
    write_program(file + MULTI_NOTE, GNU_EH_FRAME, 4, 0x1e0, image_base + 0x1e0,
                  0x14, 0x14, 4);
    uint8_t descriptor[PROGRAM_SIZE];
    memcpy(descriptor, file + MULTI_NOTE, sizeof descriptor);

    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 4 && image.segments[0].permissions == SKR_ELF64_SEGMENT_READ);
    assert(image.code_start == image_base + 0x1000 && image.code_size == LOAD_SIZE);
    skr_elf64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status status;
    } cases[] = {
        {4, 4, 6, SKR_ELF64_UNSUPPORTED},
        {4, 4, 5, SKR_ELF64_UNSUPPORTED},
        {8, 8, UINT64_MAX - 3, SKR_ELF64_INVALID_FORMAT},
        {16, 8, image_base + 0x1e4, SKR_ELF64_INVALID_FORMAT},
        {32, 8, 0, SKR_ELF64_INVALID_FORMAT},
        {40, 8, 0x15, SKR_ELF64_INVALID_FORMAT},
        {48, 8, 3, SKR_ELF64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        memcpy(file + MULTI_NOTE, descriptor, sizeof descriptor);
        put_le(file + MULTI_NOTE + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_elf64_load(file, sizeof file, &image) == cases[i].status);
        assert(!image.bytes && !image.segment_count);
    }

    memcpy(file + MULTI_NOTE, descriptor, sizeof descriptor);
    memcpy(file + MULTI_STACK, descriptor, sizeof descriptor);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);
    put_le(file + MULTI_STACK, 0, 4);

    put_le(file + MULTI_CODE + 32, 0x20, 8);
    put_le(file + MULTI_CODE + 40, 0x40, 8);
    write_program(file + MULTI_NOTE, GNU_EH_FRAME, 4, LOAD_OFFSET + 8, image_base + 0x1008,
                  0x14, 0x14, 4);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 4 && image.code_start == image_base + 0x1000 && image.code_size == 0x20);
    assert(image.segments[1].size == 0x40);
    assert(image.segments[1].permissions == (SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_EXECUTE));
    skr_elf64_free(&image);

    put_le(file + MULTI_NOTE + 32, 0x1c, 8);
    put_le(file + MULTI_NOTE + 40, 0x1c, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);
    write_program(file + MULTI_NOTE, GNU_EH_FRAME, 4, MULTI_DATA_OFFSET, image_base + 0x3000,
                  MULTI_DATA_SIZE, MULTI_DATA_SIZE, 4);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);

    put_le(file + MULTI_HEADERS + 40, 0x220, 8);
    write_program(file + MULTI_NOTE, GNU_EH_FRAME, 4, 0x1f0, image_base + 0x1f0,
                  0x14, 0x14, 4);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);
    assert(!image.bytes && !image.segment_count);
}

static void check_gnu_property(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_property_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 4 && image.segments[0].permissions == SKR_ELF64_SEGMENT_READ);
    assert(image.code_start == image_base + 0x1000 && image.code_size == LOAD_SIZE);
    skr_elf64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status status;
    } cases[] = {
        {MULTI_HEADERS + 4, 4, 6, SKR_ELF64_UNSUPPORTED},
        {MULTI_NOTE, 4, GNU_PROPERTY, SKR_ELF64_INVALID_FORMAT},
        {MULTI_PROPERTY + 4, 4, 6, SKR_ELF64_UNSUPPORTED},
        {MULTI_PROPERTY + 8, 8, UINT64_MAX - 7, SKR_ELF64_INVALID_FORMAT},
        {MULTI_PROPERTY + 16, 8, image_base + PROPERTY_NOTE_OFFSET + 8, SKR_ELF64_INVALID_FORMAT},
        {MULTI_PROPERTY + 40, 8, PROPERTY_NOTE_SIZE - 1, SKR_ELF64_INVALID_FORMAT},
        {MULTI_PROPERTY + 48, 8, 4, SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_NOTE_OFFSET, 4, 3, SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_NOTE_OFFSET + 4, 4, UINT32_MAX, SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_NOTE_OFFSET + 8, 4, 3, SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_NOTE_OFFSET + 15, 1, 'X', SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_NOTE_OFFSET + 16, 4, UINT32_C(0xc0000002), SKR_ELF64_UNSUPPORTED},
        {PROPERTY_NOTE_OFFSET + 20, 4, 8, SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_NOTE_OFFSET + 24, 4, 0, SKR_ELF64_UNSUPPORTED},
        {PROPERTY_NOTE_OFFSET + 24, 4, 3, SKR_ELF64_UNSUPPORTED},
        {PROPERTY_NOTE_OFFSET + 24, 4, UINT32_C(0x80000001), SKR_ELF64_UNSUPPORTED}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_property_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_elf64_load(file, sizeof file, &image) == cases[i].status);
        assert(!image.bytes && !image.segment_count);
    }

    make_property_fixture(file);
    put_le(file + MULTI_HEADERS + 40, 0x260, 8);
    write_program(file + MULTI_PROPERTY, GNU_PROPERTY, 4, 0x230, image_base + 0x230,
                  PROPERTY_NOTE_SIZE, PROPERTY_NOTE_SIZE, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);

    make_property_fixture(file);
    write_program(file + MULTI_PROPERTY, GNU_PROPERTY, 4, PROPERTY_NOTE_OFFSET,
                  image_base + PROPERTY_NOTE_OFFSET, 8, 8, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);

    make_property_fixture(file);
    put_le(file + MULTI_CODE + 32, PROPERTY_NOTE_SIZE, 8);
    memcpy(file + LOAD_OFFSET, file + PROPERTY_NOTE_OFFSET, PROPERTY_NOTE_SIZE);
    write_program(file + MULTI_PROPERTY, GNU_PROPERTY, 4, LOAD_OFFSET, image_base + 0x1000,
                  PROPERTY_NOTE_SIZE, PROPERTY_NOTE_SIZE, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);
    assert(!image.bytes && !image.segment_count);
}

enum {
    PROPERTY_FEATURE_USAGE = PROPERTY_NOTE_OFFSET + PROPERTY_NOTE_SIZE,
    PROPERTY_ISA_USAGE = PROPERTY_FEATURE_USAGE + 16,
    PROPERTY_USED_NOTE_SIZE = PROPERTY_NOTE_SIZE + 32
};

static void make_property_usage_fixture(uint8_t file[MULTI_FILE_SIZE]) {
    make_property_fixture(file);
    uint64_t note_base = image_base + PROPERTY_NOTE_OFFSET;
    write_program(file + MULTI_NOTE, 4, 4, PROPERTY_NOTE_OFFSET, note_base,
                  PROPERTY_USED_NOTE_SIZE, PROPERTY_USED_NOTE_SIZE, 8);
    write_program(file + MULTI_PROPERTY, GNU_PROPERTY, 4, PROPERTY_NOTE_OFFSET, note_base,
                  PROPERTY_USED_NOTE_SIZE, PROPERTY_USED_NOTE_SIZE, 8);
    put_le(file + PROPERTY_NOTE_OFFSET + 4, 48, 4);
    put_le(file + PROPERTY_FEATURE_USAGE, UINT32_C(0xc0010001), 4);
    put_le(file + PROPERTY_FEATURE_USAGE + 4, 4, 4);
    put_le(file + PROPERTY_FEATURE_USAGE + 8, 1, 4);
    put_le(file + PROPERTY_ISA_USAGE, UINT32_C(0xc0010002), 4);
    put_le(file + PROPERTY_ISA_USAGE + 4, 4, 4);
    put_le(file + PROPERTY_ISA_USAGE + 8, 1, 4);
}

static void check_gnu_property_usage(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_property_usage_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 4 && image.code_size == LOAD_SIZE);
    assert(image.segments[0].permissions == SKR_ELF64_SEGMENT_READ);
    assert(!memcmp(image.segments[0].bytes + PROPERTY_NOTE_OFFSET,
                   file + PROPERTY_NOTE_OFFSET, PROPERTY_USED_NOTE_SIZE));
    skr_elf64_free(&image);

    put_le(file + MULTI_NOTE + 32, PROPERTY_NOTE_SIZE + 16, 8);
    put_le(file + MULTI_NOTE + 40, PROPERTY_NOTE_SIZE + 16, 8);
    put_le(file + MULTI_PROPERTY + 32, PROPERTY_NOTE_SIZE + 16, 8);
    put_le(file + MULTI_PROPERTY + 40, PROPERTY_NOTE_SIZE + 16, 8);
    put_le(file + PROPERTY_NOTE_OFFSET + 4, 32, 4);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    skr_elf64_free(&image);
    put_le(file + PROPERTY_FEATURE_USAGE, UINT32_C(0xc0010002), 4);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    skr_elf64_free(&image);

    const struct {
        size_t offset;
        uint32_t value;
        SkrElf64Status status;
    } cases[] = {
        {PROPERTY_NOTE_OFFSET + 16, UINT32_C(0xc0010001), SKR_ELF64_UNSUPPORTED},
        {PROPERTY_FEATURE_USAGE + 8, 3, SKR_ELF64_UNSUPPORTED},
        {PROPERTY_ISA_USAGE, UINT32_C(0xc0010001), SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_ISA_USAGE, UINT32_C(0xc0008002), SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_ISA_USAGE, UINT32_C(0xc0010003), SKR_ELF64_UNSUPPORTED},
        {PROPERTY_ISA_USAGE + 4, 8, SKR_ELF64_INVALID_FORMAT},
        {PROPERTY_ISA_USAGE + 8, 3, SKR_ELF64_UNSUPPORTED}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_property_usage_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, 4);
        assert(skr_elf64_load(file, sizeof file, &image) == cases[i].status);
        assert(!image.bytes && !image.segment_count);
    }
}

static void check_sframe(void) {
    uint8_t file[MULTI_FILE_SIZE];
    make_sframe_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 4 && image.code_size == LOAD_SIZE);
    assert(image.segments[0].permissions == SKR_ELF64_SEGMENT_READ);
    assert(!memcmp(image.segments[0].bytes + SFRAME_OFFSET, file + SFRAME_OFFSET, SFRAME_SIZE));
    skr_elf64_free(&image);

    const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status status;
    } cases[] = {
        {MULTI_HEADERS + 4, 4, 6, SKR_ELF64_UNSUPPORTED},
        {MULTI_NOTE + 4, 4, 6, SKR_ELF64_UNSUPPORTED},
        {MULTI_NOTE + 8, 8, UINT64_MAX - 7, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 16, 8, image_base + SFRAME_OFFSET + 8, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 40, 8, SFRAME_SIZE + 1, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 48, 8, 4, SKR_ELF64_INVALID_FORMAT},
        {SFRAME_OFFSET, 2, 0xe2de, SKR_ELF64_INVALID_FORMAT},
        {SFRAME_OFFSET + 2, 1, 2, SKR_ELF64_UNSUPPORTED},
        {SFRAME_OFFSET + 3, 1, 0x85, SKR_ELF64_UNSUPPORTED},
        {SFRAME_OFFSET + 4, 1, 2, SKR_ELF64_UNSUPPORTED},
        {SFRAME_OFFSET + 7, 1, 1, SKR_ELF64_UNSUPPORTED},
        {SFRAME_OFFSET + 8, 4, UINT32_MAX, SKR_ELF64_INVALID_FORMAT},
        {SFRAME_OFFSET + 12, 4, UINT32_MAX, SKR_ELF64_INVALID_FORMAT},
        {SFRAME_OFFSET + 16, 4, 9, SKR_ELF64_INVALID_FORMAT},
        {SFRAME_OFFSET + 20, 4, 1, SKR_ELF64_INVALID_FORMAT},
        {SFRAME_OFFSET + 24, 4, UINT32_MAX, SKR_ELF64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_sframe_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_elf64_load(file, sizeof file, &image) == cases[i].status);
        assert(!image.bytes && !image.segment_count);
    }

    make_sframe_fixture(file);
    memcpy(file + MULTI_STACK, file + MULTI_NOTE, PROGRAM_SIZE);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);

    make_sframe_fixture(file);
    put_le(file + MULTI_NOTE + 32, SFRAME_HEADER_SIZE - 1, 8);
    put_le(file + MULTI_NOTE + 40, SFRAME_HEADER_SIZE - 1, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);

    make_sframe_fixture(file);
    put_le(file + MULTI_HEADERS + 40, 0x210, 8);
    write_program(file + MULTI_NOTE, GNU_SFRAME, 4, SFRAME_OFFSET + 8,
                  image_base + SFRAME_OFFSET + 8, SFRAME_SIZE, SFRAME_SIZE, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);
    assert(!image.bytes && !image.segment_count);
}

static void check_relro_mapping(void) {
    uint8_t file[RELRO_FILE_SIZE];
    make_relro_fixture(file);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 6 && image.size == 0x6040);
    assert(image.code_start == image_base + 0x1000 && image.code_size == LOAD_SIZE);
    unsigned rw = SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_WRITE;
    const SkrElf64Segment *prefix = &image.segments[2];
    assert(prefix->base == image_base + 0x3000 && prefix->bytes == image.bytes + 0x3000);
    assert(prefix->size == 0x1000 && prefix->file_size == 0x1000 && prefix->permissions == rw);
    assert(!memcmp(prefix->bytes, file + MULTI_DATA_OFFSET, prefix->file_size));
    const SkrElf64Segment *sealed = &image.segments[3];
    assert(sealed->base == image_base + 0x4000 && sealed->bytes == image.bytes + 0x4000);
    assert(sealed->size == 0x1000 && sealed->file_size == 0x1000);
    assert(sealed->permissions == SKR_ELF64_SEGMENT_READ);
    assert(!memcmp(sealed->bytes, file + MULTI_DATA_OFFSET + 0x1000, sealed->file_size));
    const SkrElf64Segment *suffix = &image.segments[4];
    assert(suffix->base == image_base + 0x5000 && suffix->bytes == image.bytes + 0x5000);
    assert(suffix->size == 0x18 && suffix->file_size == MULTI_DATA_SIZE && suffix->permissions == rw);
    assert(!memcmp(suffix->bytes, sample_data, suffix->file_size));
    assert(!suffix->bytes[suffix->file_size] && !suffix->bytes[suffix->size - 1]);
    assert(image.segments[5].base == image_base + 0x6000 && !image.segments[5].file_size);
    skr_elf64_free(&image);

    put_le(file + MULTI_DATA + 32, 0x1c00, 8);
    put_le(file + MULTI_NOTE + 32, 0x400, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == 6 && sealed->size == 0x1000 && sealed->file_size == 0xc00);
    assert(sealed->permissions == SKR_ELF64_SEGMENT_READ && sealed->bytes[0xbff] == 0x27);
    assert(!sealed->bytes[0xc00] && !sealed->bytes[0xfff]);
    assert(suffix->size == 0x18 && !suffix->file_size && suffix->permissions == rw);
    assert(!suffix->bytes[0] && !suffix->bytes[suffix->size - 1]);
    skr_elf64_free(&image);
}

static void check_invalid_relro(void) {
    uint8_t file[RELRO_FILE_SIZE];
    const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status status;
    } cases[] = {
        {MULTI_DATA + 4, 4, 4, SKR_ELF64_UNSUPPORTED},
        {MULTI_NOTE + 4, 4, 6, SKR_ELF64_UNSUPPORTED},
        {MULTI_NOTE + 8, 8, RELRO_OFFSET + 1, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 16, 8, UINT64_MAX, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 32, 8, RELRO_LENGTH - 1, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 40, 8, 0, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 40, 8, RELRO_LENGTH + 1, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 40, 8, UINT64_MAX, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 48, 8, 3, SKR_ELF64_INVALID_FORMAT}
    };
    SkrElf64Image image = {0};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        make_relro_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        assert(skr_elf64_load(file, sizeof file, &image) == cases[i].status);
        assert(!image.bytes && !image.segment_count);
    }

    make_relro_fixture(file);
    memcpy(file + MULTI_STACK, file + MULTI_NOTE, PROGRAM_SIZE);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_INVALID_FORMAT);

    make_relro_fixture(file);
    put_le(file + MULTI_NOTE + 32, RELRO_LENGTH + 1, 8);
    put_le(file + MULTI_NOTE + 40, RELRO_LENGTH + 1, 8);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);

    make_relro_fixture(file);
    put_le(file + 24, image_base + 0x4000, 8);
    write_program(file + MULTI_CODE, 1, 5, LOAD_OFFSET, image_base + 0x4000,
                  LOAD_SIZE, 8, 0x1000);
    write_program(file + MULTI_DATA, 1, 6, MULTI_DATA_OFFSET + 8, image_base + 0x4008,
                  0x1000, 0x1000, 0x1000);
    write_program(file + MULTI_NOTE, GNU_RELRO, 4, MULTI_DATA_OFFSET + 8, image_base + 0x4008,
                  0xff8, 0xff8, 1);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);
    assert(!image.bytes && !image.segment_count);
}

static void check_relro_mapping_limit(void) {
    uint8_t file[RELRO_FILE_SIZE];
    make_relro_fixture(file);
    write_header(file, image_base + 0x1000, SKR_ELF64_MAX_SEGMENTS);
    write_program(file + PROGRAM, 1, 5, LOAD_OFFSET, image_base + 0x1000,
                  LOAD_SIZE, 0x20, 0x1000);
    write_program(file + PROGRAM + PROGRAM_SIZE, 1, 6, MULTI_DATA_OFFSET,
                  image_base + 0x3000, RELRO_DATA_BYTES, RELRO_DATA_MEMORY, 0x1000);
    for (size_t i = 2; i < SKR_ELF64_MAX_SEGMENTS - 1; ++i) {
        uint64_t base = image_base + 0x6000 + (i - 2) * 0x1000;
        write_program(file + PROGRAM + i * PROGRAM_SIZE, 1, 4, 0, base, 0, 1, 0x1000);
    }
    size_t relro = PROGRAM + (SKR_ELF64_MAX_SEGMENTS - 1) * PROGRAM_SIZE;
    write_program(file + relro, GNU_RELRO, 4, RELRO_OFFSET, image_base + 0x4800,
                  RELRO_LENGTH, RELRO_LENGTH, 1);
    SkrElf64Image image = {0};
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_UNSUPPORTED);
    assert(!image.bytes && !image.segment_count);

    put_le(file + PROGRAM + 2 * PROGRAM_SIZE, 0, 4);
    assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
    assert(image.segment_count == SKR_ELF64_MAX_SEGMENTS);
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
        {"non-power-of-two segment alignment", PROGRAM + 48, 8, 0x1100, SKR_ELF64_INVALID_FORMAT},
        {"invalid second load", STACK, 4, 1, SKR_ELF64_INVALID_FORMAT},
        {"dynamic loader metadata", STACK, 4, 2, SKR_ELF64_UNSUPPORTED},
        {"program interpreter", STACK, 4, 3, SKR_ELF64_UNSUPPORTED},
        {"thread-local storage", STACK, 4, 7, SKR_ELF64_UNSUPPORTED},
        {"executable GNU stack", STACK + 4, 4, 7, SKR_ELF64_UNSUPPORTED},
        {"GNU stack with file offset", STACK + 8, 8, 1, SKR_ELF64_UNSUPPORTED},
        {"GNU stack with virtual address", STACK + 16, 8, 1, SKR_ELF64_UNSUPPORTED},
        {"GNU stack with physical address", STACK + 24, 8, 1, SKR_ELF64_UNSUPPORTED},
        {"GNU stack with file data", STACK + 32, 8, 1, SKR_ELF64_UNSUPPORTED},
        {"oversize GNU stack", STACK + 40, 8,
         SKR_ELF64_MAX_STACK_RESERVE_BYTES + 1u, SKR_ELF64_UNSUPPORTED},
        {"overflowing GNU stack", STACK + 40, 8, UINT64_MAX, SKR_ELF64_UNSUPPORTED}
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

static void check_reserved_identification_padding_is_ignored(void) {
    /* The ABI reserves EI_PAD for future use and explicitly tells readers to
       ignore it. Exercise every byte so future extensions remain compatible. */
    for (size_t offset = 9; offset < 16; ++offset) {
        uint8_t file[FILE_SIZE];
        make_fixture(file);
        file[offset] = (uint8_t)(0x80u + offset);
        SkrElf64Image image = {0};
        assert(skr_elf64_load(file, sizeof file, &image) == SKR_ELF64_OK);
        assert(image.bytes && image.code_size == LOAD_SIZE);
        skr_elf64_free(&image);
    }
}

static void check_malformed_separate_loads(void) {
    const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrElf64Status expected;
    } cases[] = {
        {MULTI_DATA + 16, 8, image_base + 0x1000, SKR_ELF64_INVALID_FORMAT},
        {MULTI_DATA + 8, 8, LOAD_OFFSET, SKR_ELF64_INVALID_FORMAT},
        {MULTI_DATA + 4, 4, 5, SKR_ELF64_UNSUPPORTED},
        {MULTI_DATA + 4, 4, 7, SKR_ELF64_UNSUPPORTED},
        {MULTI_BSS + 16, 8, image_base + 0x2000, SKR_ELF64_INVALID_FORMAT},
        {MULTI_BSS + 16, 8, image_base + SKR_ELF64_MAX_IMAGE_BYTES, SKR_ELF64_UNSUPPORTED},
        {MULTI_PHDR + 16, 8, image_base + PROGRAM + 1, SKR_ELF64_INVALID_FORMAT},
        {MULTI_PHDR + 32, 8, PROGRAM_SIZE, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE + 8, 8, MULTI_FILE_SIZE, SKR_ELF64_INVALID_FORMAT},
        {MULTI_NOTE, 4, 6, SKR_ELF64_INVALID_FORMAT},
        {24, 8, image_base + 0x3000, SKR_ELF64_INVALID_FORMAT},
        {24, 8, image_base + 0x1000 + LOAD_SIZE, SKR_ELF64_INVALID_FORMAT},
        {24, 8, image_base + 0x2000, SKR_ELF64_INVALID_FORMAT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t file[MULTI_FILE_SIZE];
        make_multi_fixture(file);
        put_le(file + cases[i].offset, cases[i].value, cases[i].width);
        SkrElf64Image image = {0};
        assert(skr_elf64_load(file, sizeof file, &image) == cases[i].expected);
        assert(!image.bytes && !image.segment_count);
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

static void check_failure_preserves_output(void) {
    const struct Failure {
        const char *name;
        size_t claimed_size;
        size_t mutation_offset;
        unsigned mutation_width;
        uint64_t mutation_value;
        int null_file;
        SkrElf64Status expected;
    } cases[] = {
        {"bad ELF signature", FILE_SIZE, 0, 4, 0, 0, SKR_ELF64_INVALID_FORMAT},
        {"unsupported machine", FILE_SIZE, 18, 2, 183, 0, SKR_ELF64_UNSUPPORTED},
        {"SIZE_MAX claimed input", SIZE_MAX, 0, 0, 0, 0, SKR_ELF64_UNSUPPORTED},
        {"null input", FILE_SIZE, 0, 0, 0, 1, SKR_ELF64_INVALID_ARGUMENT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uint8_t file[FILE_SIZE];
        make_fixture(file);
        if (cases[i].mutation_width)
            put_le(file + cases[i].mutation_offset, cases[i].mutation_value,
                   cases[i].mutation_width);

        SkrElf64Image image;
        memset(&image, 0xa5, sizeof image);
        image.bytes = NULL; /* Keep the loader's ownership precondition valid. */
        SkrElf64Image before;
        memcpy(&before, &image, sizeof image);
        const uint8_t *input = cases[i].null_file ? NULL : file;
        SkrElf64Status status = skr_elf64_load(input, cases[i].claimed_size, &image);
        if (status != cases[i].expected)
            fprintf(stderr, "%s: %s\n", cases[i].name, skr_elf64_status_name(status));
        assert(status == cases[i].expected);
        assert(!memcmp(&image, &before, sizeof image));
    }
}

static void check_failure_output_atomicity_bit_sweep(void) {
    /* Flip every bit in the ELF header and first two program headers.  Each
       rejected mutation must leave the caller-owned output byte-for-byte intact. */
    enum { HEADER_AND_PROGRAM_BYTES = 64 + 2 * PROGRAM_SIZE };
    for (size_t offset = 0; offset < HEADER_AND_PROGRAM_BYTES; ++offset) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint8_t file[FILE_SIZE];
            make_fixture(file);
            file[offset] ^= (uint8_t)(1u << bit);

            SkrElf64Image image;
            memset(&image, 0xa5, sizeof image);
            image.bytes = NULL;
            SkrElf64Image before;
        memcpy(&before, &image, sizeof image);
            SkrElf64Status status = skr_elf64_load(file, sizeof file, &image);
            if (status != SKR_ELF64_OK) {
                assert(!memcmp(&image, &before, sizeof image));
            } else {
                skr_elf64_free(&image);
            }
        }
    }
}

int main(void) {
    check_image();
    check_separate_load_segments();
    check_compact_load_segments();
    check_supported_metadata_and_alignments();
    check_stack_reserve();
    check_unwind_header();
    check_gnu_property();
    check_gnu_property_usage();
    check_sframe();
    check_relro_mapping();
    check_invalid_relro();
    check_relro_mapping_limit();
    check_top_of_address_space();
    check_malformed_images();
    check_reserved_identification_padding_is_ignored();
    check_malformed_separate_loads();
    check_truncation();
    check_failure_preserves_output();
    check_failure_output_atomicity_bit_sweep();
    puts("ELF64 x86-64 bounded image loading and segment permissions: PASS");
    return 0;
}
