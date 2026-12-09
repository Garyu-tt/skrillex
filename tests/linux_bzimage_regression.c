/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_bzimage.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    E820_COUNT = 0x1e8,
    SETUP_SECTS = 0x1f1,
    SYSSIZE = 0x1f4,
    BOOT_FLAG = 0x1fe,
    HEADER_JUMP = 0x200,
    HEADER_MAGIC = 0x202,
    VERSION = 0x206,
    TYPE_OF_LOADER = 0x210,
    LOADFLAGS = 0x211,
    CODE32_START = 0x214,
    INITRD_ADDRESS = 0x218,
    INITRD_SIZE = 0x21c,
    LOADER_EXTENSION = 0x226,
    COMMAND_LINE = 0x228,
    INITRD_ADDRESS_MAX = 0x22c,
    KERNEL_ALIGNMENT = 0x230,
    RELOCATABLE_KERNEL = 0x234,
    MIN_ALIGNMENT = 0x235,
    XLOADFLAGS = 0x236,
    SUBARCH = 0x23c,
    PAYLOAD_OFFSET = 0x248,
    PAYLOAD_LENGTH = 0x24c,
    SETUP_DATA = 0x250,
    PREF_ADDRESS = 0x258,
    INIT_SIZE = 0x260,
    HEADER_END = 0x26c,
    E820_TABLE = 0x2d0,
    E820_TABLE_END = 0xcd0,
    E820_ENTRY_BYTES = 20,
    PROTOCOL = 0x020f,
    LOADED_HIGH = 1,
    XLF_KERNEL_64 = 1,
    XLF_LOAD_ABOVE_4G = 2,
    PAGE_SIZE = 0x1000,
    SECTOR = 0x200,
    DEFAULT_SETUP_SECTORS = 4,
    EXPLICIT_SETUP_SECTORS = 7,
    PROTECTED_BYTES = 0x600,
    ENTRY_DISPLACEMENT = 0x200,
    PAYLOAD_DISPLACEMENT = 0x480,
    PAYLOAD_BYTES = 0x180,
    IMAGE_BYTES = (EXPLICIT_SETUP_SECTORS + 1) * SECTOR + PROTECTED_BYTES,
    LOAD_ADDRESS = 0x100000,
    ALIGNMENT = 0x200000,
    RUNTIME_BYTES = 0x3e00000
};

static const uint64_t preferred_address = UINT64_C(0x102000000);

static void put_le(uint8_t *bytes, uint64_t value, unsigned width) {
    for (unsigned byte = 0; byte < width; ++byte) {
        bytes[byte] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t get_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static size_t make_image(uint8_t file[IMAGE_BYTES], uint8_t setup_sectors) {
    const unsigned sectors = setup_sectors ? setup_sectors : DEFAULT_SETUP_SECTORS;
    const size_t protected_offset = (sectors + 1) * SECTOR;
    memset(file, 0, IMAGE_BYTES);
    file[SETUP_SECTS] = setup_sectors;
    put_le(file + SYSSIZE, PROTECTED_BYTES / 16, 4);
    put_le(file + BOOT_FLAG, 0xaa55, 2);
    file[HEADER_JUMP] = 0xeb;
    file[HEADER_JUMP + 1] = HEADER_END - HEADER_MAGIC;
    memcpy(file + HEADER_MAGIC, "HdrS", 4);
    put_le(file + VERSION, PROTOCOL, 2);
    file[LOADFLAGS] = LOADED_HIGH | 0x80;
    put_le(file + CODE32_START, LOAD_ADDRESS, 4);
    put_le(file + KERNEL_ALIGNMENT, ALIGNMENT, 4);
    file[RELOCATABLE_KERNEL] = 1;
    file[MIN_ALIGNMENT] = 12;
    put_le(file + XLOADFLAGS, XLF_KERNEL_64 | XLF_LOAD_ABOVE_4G, 2);
    put_le(file + PAYLOAD_OFFSET, PAYLOAD_DISPLACEMENT, 4);
    put_le(file + PAYLOAD_LENGTH, PAYLOAD_BYTES, 4);
    put_le(file + PREF_ADDRESS, preferred_address, 8);
    put_le(file + INIT_SIZE, RUNTIME_BYTES, 4);
    file[protected_offset + ENTRY_DISPLACEMENT] = 0xfc;
    file[protected_offset + PAYLOAD_DISPLACEMENT] = 0x1f;
    file[protected_offset + PAYLOAD_DISPLACEMENT + 1] = 0x8b;
    return protected_offset;
}

static void verify_modern_layout(void) {
    static const struct {
        uint8_t setup_sectors;
        uint8_t effective_sectors;
        size_t protected_offset;
    } cases[] = {{0, 4, 0xa00}, {7, 7, 0x1000}};

    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; ++index) {
        uint8_t file[IMAGE_BYTES];
        size_t protected_offset = make_image(file, cases[index].setup_sectors);
        uint8_t header[HEADER_END];
        memcpy(header, file, sizeof header);
        size_t file_size = protected_offset + PROTECTED_BYTES;
        SkrLinuxBzImage image;
        assert(skr_linux_bzimage_inspect_header(header, sizeof header, file_size, &image) ==
               SKR_LINUX_BZIMAGE_OK);
        assert(image.protocol_version == PROTOCOL && image.setup_header_end == sizeof header);
        assert(image.setup_sectors == cases[index].effective_sectors);
        assert(image.protected_offset == cases[index].protected_offset);
        assert(image.protected_size == PROTECTED_BYTES);
        assert(image.entry_offset == cases[index].protected_offset + 0x200);
        assert(file[image.entry_offset] == 0xfc);
        assert(image.payload_offset == cases[index].protected_offset + 0x480);
        assert(image.payload_size == 0x180 && image.payload_offset + image.payload_size == file_size);
        assert(file[image.payload_offset] == 0x1f && file[image.payload_offset + 1] == 0x8b);
        assert(image.loadflags == (LOADED_HIGH | 0x80));
        assert(image.xloadflags == (XLF_KERNEL_64 | XLF_LOAD_ABOVE_4G));
        assert(image.preferred_address == preferred_address && image.kernel_alignment == ALIGNMENT);
        assert(image.relocatable_kernel == 1 && image.min_alignment == 12);
        assert(image.init_size == RUNTIME_BYTES);
    }
}

static void verify_header_extent_and_absent_payload(void) {
    uint8_t file[IMAGE_BYTES + 16] = {0};
    make_image(file, EXPLICIT_SETUP_SECTORS);
    put_le(file + VERSION, 0x020c, 2);
    file[HEADER_JUMP + 1] = 0x268 - HEADER_MAGIC;
    put_le(file + PAYLOAD_OFFSET, 0, 4);
    put_le(file + PAYLOAD_LENGTH, 0, 4);
    SkrLinuxBzImage image;
    assert(skr_linux_bzimage_inspect_header(file, 0x268, sizeof file, &image) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(image.protocol_version == 0x020c && image.setup_header_end == 0x268);
    assert(image.payload_offset == 0 && image.payload_size == 0);
    assert(image.protected_offset + image.protected_size == IMAGE_BYTES);

    put_le(file + VERSION, PROTOCOL, 2);
    file[HEADER_JUMP + 1] = 0x7f;
    assert(skr_linux_bzimage_inspect_header(file, SKR_LINUX_BZIMAGE_HEADER_BYTES, sizeof file, &image) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(image.setup_header_end == 0x281);
}

static void expect_failure(const uint8_t *header, size_t header_size, size_t file_size,
                           SkrLinuxBzImageStatus expected) {
    SkrLinuxBzImage image;
    uint8_t before[sizeof image];
    memset(&image, 0xa5, sizeof image);
    memcpy(before, &image, sizeof before);
    assert(skr_linux_bzimage_inspect_header(header, header_size, file_size, &image) == expected);
    assert(memcmp(before, &image, sizeof before) == 0);
}

static void verify_truncated_ranges(void) {
    uint8_t file[IMAGE_BYTES];
    size_t protected_offset = make_image(file, EXPLICIT_SETUP_SECTORS);
    const size_t header_sizes[] = {0, BOOT_FLAG + 1, HEADER_MAGIC + 3, VERSION + 1, HEADER_END - 1};
    const size_t file_sizes[] = {0, HEADER_END - 1, protected_offset - 1,
                                 protected_offset + ENTRY_DISPLACEMENT, IMAGE_BYTES - 1};
    for (size_t index = 0; index < sizeof header_sizes / sizeof header_sizes[0]; ++index)
        expect_failure(file, header_sizes[index], sizeof file, SKR_LINUX_BZIMAGE_INVALID_FORMAT);
    for (size_t index = 0; index < sizeof file_sizes / sizeof file_sizes[0]; ++index)
        expect_failure(file, HEADER_END, file_sizes[index], SKR_LINUX_BZIMAGE_INVALID_FORMAT);
    expect_failure(NULL, HEADER_END, sizeof file, SKR_LINUX_BZIMAGE_INVALID_ARGUMENT);
    assert(skr_linux_bzimage_inspect_header(file, HEADER_END, sizeof file, NULL) ==
           SKR_LINUX_BZIMAGE_INVALID_ARGUMENT);
}

static void verify_invalid_headers(void) {
    static const struct {
        size_t offset;
        unsigned width;
        uint64_t value;
        SkrLinuxBzImageStatus status;
    } cases[] = {
        {BOOT_FLAG, 2, 0x55aa, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {HEADER_MAGIC, 1, 'X', SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {HEADER_JUMP, 1, 0xe9, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {HEADER_JUMP + 1, 1, 0x80, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {HEADER_JUMP + 1, 1, 0x268 - HEADER_MAGIC, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {VERSION, 2, 0x020b, SKR_LINUX_BZIMAGE_UNSUPPORTED},
        {LOADFLAGS, 1, 0x80, SKR_LINUX_BZIMAGE_UNSUPPORTED},
        {XLOADFLAGS, 2, XLF_LOAD_ABOVE_4G, SKR_LINUX_BZIMAGE_UNSUPPORTED},
        {SETUP_SECTS, 1, UINT8_MAX, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {SYSSIZE, 4, 0, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {SYSSIZE, 4, ENTRY_DISPLACEMENT / 16, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {SYSSIZE, 4, UINT32_C(0x10000060), SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {PAYLOAD_OFFSET, 4, 0, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {PAYLOAD_LENGTH, 4, 0, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {PAYLOAD_OFFSET, 4, PROTECTED_BYTES, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {PAYLOAD_LENGTH, 4, PAYLOAD_BYTES + 1, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {PAYLOAD_OFFSET, 4, UINT32_MAX, SKR_LINUX_BZIMAGE_INVALID_FORMAT},
        {PAYLOAD_LENGTH, 4, UINT32_MAX, SKR_LINUX_BZIMAGE_INVALID_FORMAT}
    };

    uint8_t file[IMAGE_BYTES];
    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; ++index) {
        make_image(file, EXPLICIT_SETUP_SECTORS);
        put_le(file + cases[index].offset, cases[index].value, cases[index].width);
        expect_failure(file, SKR_LINUX_BZIMAGE_HEADER_BYTES, sizeof file, cases[index].status);
    }
}

static const SkrLinuxE820Entry boot_map[] = {
    {.address = 0, .size = 0xa0000, .type = SKR_LINUX_E820_RAM},
    {.address = 0xa0000, .size = 0x60000, .type = SKR_LINUX_E820_RESERVED},
    {.address = 0x100000, .size = 0x4f00000, .type = SKR_LINUX_E820_RAM},
    {.address = UINT64_C(0x108000000), .size = UINT64_C(0x100000008), .type = SKR_LINUX_E820_RAM}
};

static void verify_zero_page_layout(void) {
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    file[SETUP_SECTS - 1] = 0xa5;
    file[HEADER_END] = 0x5a;
    memset(file + INITRD_ADDRESS, 0xab, 8);
    memset(file + LOADER_EXTENSION, 0xab, 6);
    memset(file + SUBARCH, 0xab, 12);
    memset(file + SETUP_DATA, 0xab, 8);

    uint8_t expected[SKR_LINUX_BOOT_PARAMS_BYTES] = {0};
    memcpy(expected + SETUP_SECTS, file + SETUP_SECTS, HEADER_END - SETUP_SECTS);
    expected[TYPE_OF_LOADER] = 0xff;
    memset(expected + INITRD_ADDRESS, 0, 8);
    memset(expected + LOADER_EXTENSION, 0, 2);
    memset(expected + SUBARCH, 0, 12);
    memset(expected + SETUP_DATA, 0, 8);
    put_le(expected + COMMAND_LINE, 0x00091000, 4);
    expected[E820_COUNT] = 4;
    for (size_t index = 0; index < sizeof boot_map / sizeof boot_map[0]; ++index) {
        uint8_t *record = expected + E820_TABLE + index * E820_ENTRY_BYTES;
        put_le(record, boot_map[index].address, 8);
        put_le(record + 8, boot_map[index].size, 8);
        put_le(record + 16, boot_map[index].type, 4);
    }

    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    memset(page, 0xcc, sizeof page);
    memcpy(page, file, HEADER_END + 1);
    assert(skr_linux_bzimage_build_zero_page(page, HEADER_END + 1, sizeof file,
                boot_map, sizeof boot_map / sizeof boot_map[0], 0x00091000, page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(memcmp(page, expected, sizeof page) == 0);
}

static void verify_full_zero_page_map(void) {
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    file[HEADER_JUMP + 1] = 0x7f;
    file[SKR_LINUX_BZIMAGE_HEADER_BYTES - 1] = 0xa5;
    file[SKR_LINUX_BZIMAGE_HEADER_BYTES] = 0xff;
    put_le(file + COMMAND_LINE, 0x12345678, 4);

    SkrLinuxE820Entry entries[SKR_LINUX_E820_MAX_ENTRIES];
    for (size_t index = 0; index < SKR_LINUX_E820_MAX_ENTRIES; ++index) {
        entries[index] = (SkrLinuxE820Entry){.address = (uint64_t)index << 12,
                                           .size = 0x1000,
                                           .type = index % 2 ? SKR_LINUX_E820_RESERVED
                                                             : SKR_LINUX_E820_RAM};
    }
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    assert(skr_linux_bzimage_build_zero_page(file, SKR_LINUX_BZIMAGE_HEADER_BYTES, sizeof file,
                entries, SKR_LINUX_E820_MAX_ENTRIES, 0, page) == SKR_LINUX_BZIMAGE_OK);
    assert(page[E820_COUNT] == 128);
    assert(page[SKR_LINUX_BZIMAGE_HEADER_BYTES - 1] == 0xa5 &&
           page[SKR_LINUX_BZIMAGE_HEADER_BYTES] == 0);
    assert(memcmp(page + COMMAND_LINE, (uint8_t[4]){0}, 4) == 0);
    uint8_t last[E820_ENTRY_BYTES] = {0};
    put_le(last, 0x7f000, 8);
    put_le(last + 8, 0x1000, 8);
    put_le(last + 16, SKR_LINUX_E820_RESERVED, 4);
    assert(memcmp(page + E820_TABLE_END - sizeof last, last, sizeof last) == 0 &&
           page[E820_TABLE_END] == 0);

    assert(skr_linux_bzimage_build_zero_page(file, SKR_LINUX_BZIMAGE_HEADER_BYTES, sizeof file,
                entries, 2, 0, page) == SKR_LINUX_BZIMAGE_OK);
    assert(page[E820_COUNT] == 2 && page[E820_TABLE + 2 * E820_ENTRY_BYTES + 1] == 0);
}

static void expect_zero_page_failure(const uint8_t *header, size_t header_size, size_t file_size,
                                     const SkrLinuxE820Entry *entries, size_t entry_count,
                                     SkrLinuxBzImageStatus expected) {
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    uint8_t before[sizeof page];
    memset(before, 0xa5, sizeof before);
    memcpy(page, before, sizeof page);
    assert(skr_linux_bzimage_build_zero_page(header, header_size, file_size, entries,
                entry_count, 0, page) == expected);
    assert(memcmp(before, page, sizeof page) == 0);
}

static void expect_options_failure(const uint8_t file[IMAGE_BYTES],
                                   const SkrLinuxE820Entry *entries, size_t entry_count,
                                   const SkrLinuxBzImageOptions *options) {
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    uint8_t before[sizeof page];
    memset(before, 0xa5, sizeof before);
    memcpy(page, before, sizeof page);
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, IMAGE_BYTES, entries, entry_count, options, page) ==
           SKR_LINUX_BZIMAGE_INVALID_ARGUMENT);
    assert(memcmp(before, page, sizeof page) == 0);
}

static void verify_initrd_options(void) {
    enum { INITRD_ADDRESS_VALUE = 0x02000000, INITRD_SIZE_VALUE = 0x00123001 };
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    const uint32_t initrd_last = INITRD_ADDRESS_VALUE + INITRD_SIZE_VALUE - 1;
    put_le(file + INITRD_ADDRESS_MAX, initrd_last, 4);

    uint8_t legacy[SKR_LINUX_BOOT_PARAMS_BYTES];
    uint8_t options_page[SKR_LINUX_BOOT_PARAMS_BYTES];
    assert(skr_linux_bzimage_build_zero_page(
               file, HEADER_END, sizeof file, boot_map,
               sizeof boot_map / sizeof boot_map[0], 0x00091000, legacy) ==
           SKR_LINUX_BZIMAGE_OK);
    const SkrLinuxBzImageOptions command_line = {.command_line_address = 0x00091000};
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, boot_map,
               sizeof boot_map / sizeof boot_map[0], &command_line, options_page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(memcmp(legacy, options_page, sizeof legacy) == 0);

    assert(skr_linux_bzimage_build_zero_page(
               file, HEADER_END, sizeof file, boot_map,
               sizeof boot_map / sizeof boot_map[0], 0, legacy) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, boot_map,
               sizeof boot_map / sizeof boot_map[0], NULL, options_page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(memcmp(legacy, options_page, sizeof legacy) == 0);

    const SkrLinuxBzImageOptions options = {
        .command_line_address = 0x00091000,
        .initrd_address = INITRD_ADDRESS_VALUE,
        .initrd_size = INITRD_SIZE_VALUE
    };
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, boot_map,
               sizeof boot_map / sizeof boot_map[0], &options, options_page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(get_le32(options_page + COMMAND_LINE) == options.command_line_address);
    assert(get_le32(options_page + INITRD_ADDRESS) == options.initrd_address);
    assert(get_le32(options_page + INITRD_SIZE) == options.initrd_size);
    assert(get_le32(options_page + INITRD_ADDRESS_MAX) == initrd_last);
}

static void verify_adjacent_initrd_ram(void) {
    static const SkrLinuxE820Entry adjacent_ram[] = {
        {.address = 0x100000, .size = 0x2000, .type = SKR_LINUX_E820_RAM},
        {.address = 0x102000, .size = 0x3000, .type = SKR_LINUX_E820_RAM}
    };
    const SkrLinuxBzImageOptions options = {
        .initrd_address = 0x101000,
        .initrd_size = 0x2001
    };
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    put_le(file + INITRD_ADDRESS_MAX,
           (uint64_t)options.initrd_address + options.initrd_size - 1, 4);
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, adjacent_ram,
               sizeof adjacent_ram / sizeof adjacent_ram[0], &options, page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(get_le32(page + INITRD_ADDRESS) == options.initrd_address);
    assert(get_le32(page + INITRD_SIZE) == options.initrd_size);
}

static void verify_initrd_rounded_padding(void) {
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    const SkrLinuxBzImageOptions options = {
        .initrd_address = 0x200000, .initrd_size = 0x1001
    };
    const uint64_t raw_end = (uint64_t)options.initrd_address + options.initrd_size;
    const uint64_t rounded_end = (uint64_t)options.initrd_address + 0x2000;
    put_le(file + INITRD_ADDRESS_MAX, raw_end - 1, 4);
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    /* Split inside the padding: the exact byte extent is already backed by RAM.
       A one-byte gap or a reserved range must still reject the rounded span. */
    for (uint64_t split = raw_end; split < rounded_end - 1; ++split) {
        SkrLinuxE820Entry entries[] = {
            {.address = options.initrd_address, .size = split - options.initrd_address,
             .type = SKR_LINUX_E820_RAM},
            {.address = split, .size = rounded_end - split, .type = SKR_LINUX_E820_RAM}
        };
        assert(skr_linux_bzimage_build_zero_page_options(
                   file, HEADER_END, sizeof file, entries, 2, &options, page) ==
               SKR_LINUX_BZIMAGE_OK);
        assert(get_le32(page + INITRD_ADDRESS) == options.initrd_address);
        assert(get_le32(page + INITRD_SIZE) == options.initrd_size);

        ++entries[1].address;
        --entries[1].size;
        expect_options_failure(file, entries, 2, &options);
        entries[1].address = split;
        entries[1].size = rounded_end - split;
        entries[1].type = SKR_LINUX_E820_RESERVED;
        expect_options_failure(file, entries, 2, &options);
    }
    /* Extend the last range beyond the rounded end so a final-byte hole
       leaves a valid nonempty E820 entry, not an invalid zero-sized one. */
    SkrLinuxE820Entry tail[] = {
        {.address = options.initrd_address, .size = rounded_end - options.initrd_address - 1,
         .type = SKR_LINUX_E820_RAM},
        {.address = rounded_end - 1, .size = 2, .type = SKR_LINUX_E820_RAM}
    };
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, tail, 2, &options, page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(get_le32(page + INITRD_ADDRESS) == options.initrd_address);
    assert(get_le32(page + INITRD_SIZE) == options.initrd_size);
    ++tail[1].address;
    --tail[1].size;
    expect_options_failure(file, tail, 2, &options);
    --tail[1].address;
    ++tail[1].size;
    tail[1].type = SKR_LINUX_E820_RESERVED;
    expect_options_failure(file, tail, 2, &options);
    /* Reserved memory strictly beyond the span is harmless. */
    ++tail[0].size;
    ++tail[1].address;
    --tail[1].size;
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, tail, 2, &options, page) ==
           SKR_LINUX_BZIMAGE_OK);
    assert(get_le32(page + INITRD_ADDRESS) == options.initrd_address);
    assert(get_le32(page + INITRD_SIZE) == options.initrd_size);
}

static void verify_invalid_initrd_options(void) {
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    put_le(file + INITRD_ADDRESS_MAX, UINT32_MAX, 4);

    const SkrLinuxBzImageOptions missing_size = {.initrd_address = 0x200000};
    const SkrLinuxBzImageOptions missing_address = {.initrd_size = PAGE_SIZE};
    const SkrLinuxBzImageOptions unaligned = {
        .initrd_address = 0x200001, .initrd_size = PAGE_SIZE
    };
    expect_options_failure(file, boot_map, sizeof boot_map / sizeof boot_map[0], &missing_size);
    expect_options_failure(file, boot_map, sizeof boot_map / sizeof boot_map[0], &missing_address);
    expect_options_failure(file, boot_map, sizeof boot_map / sizeof boot_map[0], &unaligned);

    SkrLinuxBzImageOptions limited = {
        .initrd_address = 0x200000, .initrd_size = 0x1234
    };
    put_le(file + INITRD_ADDRESS_MAX,
           (uint64_t)limited.initrd_address + limited.initrd_size - 2, 4);
    expect_options_failure(file, boot_map, sizeof boot_map / sizeof boot_map[0], &limited);
    put_le(file + INITRD_ADDRESS_MAX, UINT32_MAX, 4);

    static const SkrLinuxE820Entry gap[] = {
        {.address = 0x100000, .size = 0x2000, .type = SKR_LINUX_E820_RAM},
        {.address = 0x103000, .size = 0x2000, .type = SKR_LINUX_E820_RAM}
    };
    static const SkrLinuxE820Entry reserved[] = {
        {.address = 0x100000, .size = 0x2000, .type = SKR_LINUX_E820_RAM},
        {.address = 0x102000, .size = 0x1000, .type = SKR_LINUX_E820_RESERVED},
        {.address = 0x103000, .size = 0x2000, .type = SKR_LINUX_E820_RAM}
    };
    const SkrLinuxBzImageOptions rounded = {
        .initrd_address = 0x101000, .initrd_size = 0x1001
    };
    expect_options_failure(file, gap, sizeof gap / sizeof gap[0], &rounded);
    expect_options_failure(file, reserved, sizeof reserved / sizeof reserved[0], &rounded);

    static const SkrLinuxE820Entry top_of_low_memory[] = {
        {.address = 0, .size = PAGE_SIZE, .type = SKR_LINUX_E820_RESERVED},
        {.address = UINT64_C(0xfffff000), .size = PAGE_SIZE,
         .type = SKR_LINUX_E820_RAM}
    };
    SkrLinuxBzImageOptions boundary = {
        .initrd_address = 0xfffff000, .initrd_size = PAGE_SIZE
    };
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, top_of_low_memory,
               sizeof top_of_low_memory / sizeof top_of_low_memory[0], &boundary, page) ==
           SKR_LINUX_BZIMAGE_OK);
    ++boundary.initrd_size;
    expect_options_failure(file, top_of_low_memory,
                           sizeof top_of_low_memory / sizeof top_of_low_memory[0], &boundary);

    assert(skr_linux_bzimage_build_zero_page_options(
               file, HEADER_END, sizeof file, boot_map,
               sizeof boot_map / sizeof boot_map[0], &limited, NULL) ==
           SKR_LINUX_BZIMAGE_INVALID_ARGUMENT);
}

static void verify_invalid_zero_page_map(void) {
    uint8_t file[IMAGE_BYTES];
    make_image(file, EXPLICIT_SETUP_SECTORS);
    const SkrLinuxBzImageStatus invalid = SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
    assert(skr_linux_bzimage_build_zero_page(file, HEADER_END, sizeof file, boot_map, 4, 0, NULL) == invalid);
    expect_zero_page_failure(NULL, HEADER_END, sizeof file, boot_map, 4, invalid);
    expect_zero_page_failure(file, HEADER_END - 1, sizeof file, boot_map, 4,
                             SKR_LINUX_BZIMAGE_INVALID_FORMAT);
    expect_zero_page_failure(file, HEADER_END, sizeof file, NULL, 4, invalid);
    const size_t invalid_counts[] = {0, 1, SKR_LINUX_E820_MAX_ENTRIES + 1, SIZE_MAX};
    for (size_t index = 0; index < sizeof invalid_counts / sizeof invalid_counts[0]; ++index)
        expect_zero_page_failure(file, HEADER_END, sizeof file, boot_map, invalid_counts[index], invalid);

    const SkrLinuxE820Entry invalid_entries[] = {
        {.address = 0xa0000, .size = 0, .type = SKR_LINUX_E820_RESERVED},
        {.address = 0x9ffff, .size = 1, .type = SKR_LINUX_E820_RESERVED},
        {.address = 0, .size = 0xa0000, .type = SKR_LINUX_E820_RESERVED},
        {.address = UINT64_MAX - 0xffe, .size = 0x1000, .type = SKR_LINUX_E820_RAM},
        {.address = 0xa0000, .size = 0x1000, .type = 0}
    };
    for (size_t index = 0; index < sizeof invalid_entries / sizeof invalid_entries[0]; ++index) {
        const SkrLinuxE820Entry entries[] = {boot_map[0], invalid_entries[index]};
        expect_zero_page_failure(file, HEADER_END, sizeof file, entries, 2, invalid);
    }
    const SkrLinuxE820Entry reversed[] = {boot_map[1], boot_map[0]};
    expect_zero_page_failure(file, HEADER_END, sizeof file, reversed, 2, invalid);
    const SkrLinuxE820Entry no_ram[] = {
        boot_map[1], {.address = 0x100000, .size = 0x1000, .type = SKR_LINUX_E820_RESERVED}
    };
    expect_zero_page_failure(file, HEADER_END, sizeof file, no_ram, 2, invalid);
}

int main(void) {
    verify_modern_layout();
    verify_header_extent_and_absent_payload();
    verify_truncated_ranges();
    verify_invalid_headers();
    verify_zero_page_layout();
    verify_full_zero_page_map();
    verify_initrd_options();
    verify_adjacent_initrd_ram();
    verify_initrd_rounded_padding();
    verify_invalid_initrd_options();
    verify_invalid_zero_page_map();
    puts("Linux x86-64 bzImage inspection, E820 and low initrd: PASS");
    return 0;
}
