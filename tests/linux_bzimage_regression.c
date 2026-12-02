/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_bzimage.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    SETUP_SECTS = 0x1f1,
    SYSSIZE = 0x1f4,
    BOOT_FLAG = 0x1fe,
    HEADER_JUMP = 0x200,
    HEADER_MAGIC = 0x202,
    VERSION = 0x206,
    LOADFLAGS = 0x211,
    CODE32_START = 0x214,
    KERNEL_ALIGNMENT = 0x230,
    RELOCATABLE_KERNEL = 0x234,
    MIN_ALIGNMENT = 0x235,
    XLOADFLAGS = 0x236,
    PAYLOAD_OFFSET = 0x248,
    PAYLOAD_LENGTH = 0x24c,
    PREF_ADDRESS = 0x258,
    INIT_SIZE = 0x260,
    HEADER_END = 0x26c,
    PROTOCOL = 0x020f,
    LOADED_HIGH = 1,
    XLF_KERNEL_64 = 1,
    XLF_LOAD_ABOVE_4G = 2,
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

int main(void) {
    verify_modern_layout();
    verify_header_extent_and_absent_payload();
    verify_truncated_ranges();
    verify_invalid_headers();
    puts("Linux x86-64 bzImage header inspection and bounded file ranges: PASS");
    return 0;
}
