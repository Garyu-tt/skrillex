/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_bzimage.h"

#include <string.h>

/* https://docs.kernel.org/6.12/arch/x86/boot.html */
enum {
    SECTOR_BYTES = 512,
    PARAGRAPH_BYTES = 16,
    DEFAULT_SETUP_SECTORS = 4,
    MIN_PROTOCOL = 0x020c,
    KERNEL_INFO_PROTOCOL = 0x020f,
    SETUP_SECTORS = 0x1f1,
    SYSTEM_SIZE = 0x1f4,
    BOOT_FLAG = 0x1fe,
    HEADER_JUMP = 0x200,
    HEADER_MAGIC = 0x202,
    PROTOCOL = 0x206,
    LOAD_FLAGS = 0x211,
    KERNEL_ALIGNMENT = 0x230,
    RELOCATABLE_KERNEL = 0x234,
    MIN_ALIGNMENT = 0x235,
    XLOAD_FLAGS = 0x236,
    PAYLOAD_OFFSET = 0x248,
    PAYLOAD_LENGTH = 0x24c,
    PREFERRED_ADDRESS = 0x258,
    INIT_SIZE = 0x260,
    HANDOVER_OFFSET = 0x264,
    KERNEL_INFO_OFFSET = 0x268,
    LOADED_HIGH = 1u << 0,
    XLF_KERNEL_64 = 1u << 0,
    ENTRY64 = 0x200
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
        .protocol_version = protocol,
        .xloadflags = xloadflags,
        .setup_sectors = setup,
        .loadflags = loadflags,
        .relocatable_kernel = header[RELOCATABLE_KERNEL],
        .min_alignment = header[MIN_ALIGNMENT]
    };
    return SKR_LINUX_BZIMAGE_OK;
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
