/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_bzimage.h"

#include <string.h>

/* https://docs.kernel.org/6.12/arch/x86/boot.html */
/* https://docs.kernel.org/arch/x86/zero-page.html */
enum {
    SECTOR_BYTES = 512,
    PARAGRAPH_BYTES = 16,
    DEFAULT_SETUP_SECTORS = 4,
    MIN_PROTOCOL = 0x020c,
    KERNEL_INFO_PROTOCOL = 0x020f,
    E820_COUNT = 0x1e8,
    SETUP_SECTORS = 0x1f1,
    SYSTEM_SIZE = 0x1f4,
    BOOT_FLAG = 0x1fe,
    HEADER_JUMP = 0x200,
    HEADER_MAGIC = 0x202,
    PROTOCOL = 0x206,
    TYPE_OF_LOADER = 0x210,
    LOAD_FLAGS = 0x211,
    INITRD_ADDRESS = 0x218,
    INITRD_SIZE = 0x21c,
    EXT_LOADER_VERSION = 0x226,
    EXT_LOADER_TYPE = 0x227,
    COMMAND_LINE_ADDRESS = 0x228,
    INITRD_ADDRESS_MAX = 0x22c,
    KERNEL_ALIGNMENT = 0x230,
    RELOCATABLE_KERNEL = 0x234,
    MIN_ALIGNMENT = 0x235,
    XLOAD_FLAGS = 0x236,
    HARDWARE_SUBARCH = 0x23c,
    HARDWARE_SUBARCH_DATA = 0x240,
    PAYLOAD_OFFSET = 0x248,
    PAYLOAD_LENGTH = 0x24c,
    SETUP_DATA = 0x250,
    PREFERRED_ADDRESS = 0x258,
    INIT_SIZE = 0x260,
    HANDOVER_OFFSET = 0x264,
    KERNEL_INFO_OFFSET = 0x268,
    E820_TABLE = 0x2d0,
    E820_ENTRY_BYTES = 20,
    PAGE_BYTES = 4096,
    UNASSIGNED_LOADER = 0xff,
    LOADED_HIGH = 1u << 0,
    XLF_KERNEL_64 = 1u << 0,
    ENTRY64 = 0x200
};

_Static_assert(E820_TABLE + E820_ENTRY_BYTES * SKR_LINUX_E820_MAX_ENTRIES <=
               SKR_LINUX_BOOT_PARAMS_BYTES, "E820 table fits in boot_params");

static uint16_t le16(const uint8_t *bytes) {
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t le32(const uint8_t *bytes) {
    return (uint32_t)le16(bytes) | (uint32_t)le16(bytes + 2) << 16;
}

static uint64_t le64(const uint8_t *bytes) {
    return (uint64_t)le32(bytes) | (uint64_t)le32(bytes + 4) << 32;
}

static void put_le(uint8_t *bytes, uint64_t value, size_t width) {
    for (size_t byte = 0; byte < width; ++byte) {
        bytes[byte] = (uint8_t)value;
        value >>= 8;
    }
}

SkrLinuxBzImageStatus skr_linux_bzimage_inspect_header(const uint8_t *header,
                                                       size_t header_size,
                                                       size_t file_size,
                                                       SkrLinuxBzImage *out) {
    if (!header || !out) return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
    if (header_size < PROTOCOL + 2 || file_size < PROTOCOL + 2 ||
        le16(header + BOOT_FLAG) != 0xaa55 || memcmp(header + HEADER_MAGIC, "HdrS", 4))
        return SKR_LINUX_BZIMAGE_INVALID_FORMAT;

    const uint16_t protocol = le16(header + PROTOCOL);
    if (protocol < MIN_PROTOCOL) return SKR_LINUX_BZIMAGE_UNSUPPORTED;
    const unsigned jump = header[HEADER_JUMP + 1];
    const size_t header_end = HEADER_MAGIC + jump;
    const size_t required_end = protocol >= KERNEL_INFO_PROTOCOL
        ? KERNEL_INFO_OFFSET + 4 : HANDOVER_OFFSET + 4;
    if (header[HEADER_JUMP] != 0xeb || jump > 0x7f || header_end < required_end ||
        header_end > header_size || header_end > file_size)
        return SKR_LINUX_BZIMAGE_INVALID_FORMAT;

    const uint8_t loadflags = header[LOAD_FLAGS];
    const uint16_t xloadflags = le16(header + XLOAD_FLAGS);
    if (!(loadflags & LOADED_HIGH) || !(xloadflags & XLF_KERNEL_64))
        return SKR_LINUX_BZIMAGE_UNSUPPORTED;
    const uint8_t setup = header[SETUP_SECTORS] ? header[SETUP_SECTORS] : DEFAULT_SETUP_SECTORS;
    const size_t protected_offset = ((size_t)setup + 1) * SECTOR_BYTES;
    const uint64_t protected_size = (uint64_t)le32(header + SYSTEM_SIZE) * PARAGRAPH_BYTES;
    if (protected_offset < header_end || protected_offset > file_size ||
        protected_size <= ENTRY64 || protected_size > file_size - protected_offset)
        return SKR_LINUX_BZIMAGE_INVALID_FORMAT;

    const uint32_t payload_relative = le32(header + PAYLOAD_OFFSET);
    const uint32_t payload_size = le32(header + PAYLOAD_LENGTH);
    const int has_payload = payload_relative != 0;
    if (has_payload != (payload_size != 0) || payload_relative > protected_size ||
        payload_size > protected_size - payload_relative)
        return SKR_LINUX_BZIMAGE_INVALID_FORMAT;

    *out = (SkrLinuxBzImage){
        .setup_header_end = header_end,
        .protected_offset = protected_offset,
        .protected_size = (size_t)protected_size,
        .entry_offset = protected_offset + ENTRY64,
        .payload_offset = has_payload ? protected_offset + (size_t)payload_relative : 0,
        .payload_size = (size_t)payload_size,
        .preferred_address = le64(header + PREFERRED_ADDRESS),
        .kernel_alignment = le32(header + KERNEL_ALIGNMENT),
        .init_size = le32(header + INIT_SIZE),
        .initrd_addr_max = le32(header + INITRD_ADDRESS_MAX),
        .protocol_version = protocol,
        .xloadflags = xloadflags,
        .setup_sectors = setup,
        .loadflags = loadflags,
        .relocatable_kernel = header[RELOCATABLE_KERNEL],
        .min_alignment = header[MIN_ALIGNMENT]
    };
    return SKR_LINUX_BZIMAGE_OK;
}

static int e820_covers_ram(const SkrLinuxE820Entry *entries, size_t entry_count,
                           uint64_t start, uint64_t end) {
    uint64_t covered = start;
    for (size_t index = 0; index < entry_count; ++index) {
        const SkrLinuxE820Entry *entry = &entries[index];
        const uint64_t entry_end = entry->address + entry->size;
        if (entry_end <= covered) continue;
        if (entry->address > covered || entry->type != SKR_LINUX_E820_RAM) return 0;
        covered = entry_end;
        if (covered >= end) return 1;
    }
    return 0;
}

SkrLinuxBzImageStatus skr_linux_bzimage_build_zero_page_options(
    const uint8_t *header, size_t header_size, size_t file_size,
    const SkrLinuxE820Entry *entries, size_t entry_count,
    const SkrLinuxBzImageOptions *options,
    uint8_t zero_page[SKR_LINUX_BOOT_PARAMS_BYTES]) {
    if (!zero_page || !entries || entry_count < 2 || entry_count > SKR_LINUX_E820_MAX_ENTRIES)
        return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
    const SkrLinuxBzImageOptions requested = options ? *options : (SkrLinuxBzImageOptions){0};

    SkrLinuxBzImage image;
    SkrLinuxBzImageStatus status =
        skr_linux_bzimage_inspect_header(header, header_size, file_size, &image);
    if (status != SKR_LINUX_BZIMAGE_OK) return status;

    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES] = {0};
    uint64_t previous_end = 0;
    int has_ram = 0;
    for (size_t index = 0; index < entry_count; ++index) {
        const SkrLinuxE820Entry *entry = &entries[index];
        if (!entry->size || entry->size > UINT64_MAX - entry->address ||
            entry->address < previous_end ||
            (entry->type != SKR_LINUX_E820_RAM && entry->type != SKR_LINUX_E820_RESERVED))
            return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
        previous_end = entry->address + entry->size;
        has_ram |= entry->type == SKR_LINUX_E820_RAM;

        uint8_t *encoded = page + E820_TABLE + index * E820_ENTRY_BYTES;
        put_le(encoded, entry->address, 8);
        put_le(encoded + 8, entry->size, 8);
        put_le(encoded + 16, entry->type, 4);
    }
    if (!has_ram) return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;

    const int has_initrd = requested.initrd_address || requested.initrd_size;
    if (has_initrd) {
        if (!requested.initrd_address || !requested.initrd_size ||
            requested.initrd_address % PAGE_BYTES)
            return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
        /* Widening makes the sum and page roundup safe, including an end at 4 GiB. */
        const uint64_t end = (uint64_t)requested.initrd_address + requested.initrd_size;
        if (end - 1 > image.initrd_addr_max)
            return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
        const uint64_t rounded_end = (end + PAGE_BYTES - 1) & ~(uint64_t)(PAGE_BYTES - 1);
        if (!e820_covers_ram(entries, entry_count, requested.initrd_address, rounded_end))
            return SKR_LINUX_BZIMAGE_INVALID_ARGUMENT;
    }

    memcpy(page + SETUP_SECTORS, header + SETUP_SECTORS, image.setup_header_end - SETUP_SECTORS);
    page[TYPE_OF_LOADER] = UNASSIGNED_LOADER;
    page[EXT_LOADER_VERSION] = 0;
    page[EXT_LOADER_TYPE] = 0;
    put_le(page + INITRD_ADDRESS, requested.initrd_address, 4);
    put_le(page + INITRD_SIZE, requested.initrd_size, 4);
    put_le(page + COMMAND_LINE_ADDRESS, requested.command_line_address, 4);
    put_le(page + HARDWARE_SUBARCH, 0, 4);
    put_le(page + HARDWARE_SUBARCH_DATA, 0, 8);
    put_le(page + SETUP_DATA, 0, 8);
    page[E820_COUNT] = (uint8_t)entry_count;
    memcpy(zero_page, page, sizeof page);
    return SKR_LINUX_BZIMAGE_OK;
}

SkrLinuxBzImageStatus skr_linux_bzimage_build_zero_page(
    const uint8_t *header, size_t header_size, size_t file_size,
    const SkrLinuxE820Entry *entries, size_t entry_count, uint32_t command_line_address,
    uint8_t zero_page[SKR_LINUX_BOOT_PARAMS_BYTES]) {
    const SkrLinuxBzImageOptions options = {.command_line_address = command_line_address};
    return skr_linux_bzimage_build_zero_page_options(
        header, header_size, file_size, entries, entry_count, &options, zero_page);
}

const char *skr_linux_bzimage_status_name(SkrLinuxBzImageStatus status) {
    switch (status) {
    case SKR_LINUX_BZIMAGE_OK: return "ok";
    case SKR_LINUX_BZIMAGE_INVALID_ARGUMENT: return "invalid_argument";
    case SKR_LINUX_BZIMAGE_INVALID_FORMAT: return "invalid_format";
    case SKR_LINUX_BZIMAGE_UNSUPPORTED: return "unsupported";
    default: return "unknown";
    }
}
