/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/elf64_image.h"

#include <stdlib.h>
#include <string.h>

/* System V gABI ELF headers and AMD64 psABI constants. */
enum {
    ELF_HEADER_SIZE = 64,
    ELF_PROGRAM_HEADER_SIZE = 56,
    ELF_PROGRAM_HEADER_LIMIT = 16,
    ELF_CLASS_64 = 2,
    ELF_LITTLE_ENDIAN = 1,
    ELF_CURRENT_VERSION = 1,
    ELF_SYSTEM_V_ABI = 0,
    ELF_GNU_ABI = 3,
    ELF_EXECUTABLE = 2,
    ELF_MACHINE_X86_64 = 62,
    ELF_PT_NULL = 0,
    ELF_PT_LOAD = 1,
    ELF_PT_GNU_STACK = 0x6474e551,
    ELF_PF_EXEC = 1,
    ELF_PF_WRITE = 2,
    ELF_PF_READ = 4,
    ELF_AMD64_PAGE_SIZE = 4096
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

static int in_range(uint64_t offset, uint64_t count, size_t size) {
    return offset <= size && count <= size - offset;
}

SkrElf64Status skr_elf64_load(const uint8_t *file, size_t file_size,
                              SkrElf64Image *out) {
    if (!file || !out || out->bytes) return SKR_ELF64_INVALID_ARGUMENT;
    if (file_size > SKR_ELF64_MAX_FILE_BYTES) return SKR_ELF64_UNSUPPORTED;
    if (file_size < ELF_HEADER_SIZE || le32(file) != UINT32_C(0x464c457f))
        return SKR_ELF64_INVALID_FORMAT;
    if (file[4] != ELF_CLASS_64 || file[5] != ELF_LITTLE_ENDIAN ||
        file[6] != ELF_CURRENT_VERSION ||
        (file[7] != ELF_SYSTEM_V_ABI && file[7] != ELF_GNU_ABI) || file[8] != 0)
        return SKR_ELF64_UNSUPPORTED;
    if (le16(file + 16) != ELF_EXECUTABLE ||
        le16(file + 18) != ELF_MACHINE_X86_64 ||
        le32(file + 20) != ELF_CURRENT_VERSION || le32(file + 48) != 0)
        return SKR_ELF64_UNSUPPORTED;
    if (le16(file + 52) != ELF_HEADER_SIZE ||
        le16(file + 54) != ELF_PROGRAM_HEADER_SIZE)
        return SKR_ELF64_INVALID_FORMAT;

    uint16_t program_count = le16(file + 56);
    uint64_t program_offset = le64(file + 32);
    if (program_count > ELF_PROGRAM_HEADER_LIMIT) return SKR_ELF64_UNSUPPORTED;
    if (!program_count || program_offset < ELF_HEADER_SIZE || program_offset % 8 ||
        !in_range(program_offset, (size_t)program_count * ELF_PROGRAM_HEADER_SIZE, file_size))
        return SKR_ELF64_INVALID_FORMAT;

    const uint8_t *load = NULL;
    int stack_seen = 0;
    const uint8_t *program = file + (size_t)program_offset;
    for (unsigned i = 0; i < program_count; ++i, program += ELF_PROGRAM_HEADER_SIZE) {
        switch (le32(program)) {
        case ELF_PT_NULL:
            break;
        case ELF_PT_LOAD:
            if (load || le32(program + 4) != (ELF_PF_READ | ELF_PF_EXEC))
                return SKR_ELF64_UNSUPPORTED;
            load = program;
            break;
        case ELF_PT_GNU_STACK:
            if (stack_seen || le32(program + 4) != (ELF_PF_READ | ELF_PF_WRITE) ||
                le64(program + 8) || le64(program + 16) || le64(program + 24) ||
                le64(program + 32) || le64(program + 40))
                return SKR_ELF64_UNSUPPORTED;
            stack_seen = 1;
            break;
        default:
            return SKR_ELF64_UNSUPPORTED;
        }
    }
    if (!load) return SKR_ELF64_INVALID_FORMAT;

    uint64_t raw_offset = le64(load + 8);
    uint64_t base = le64(load + 16);
    uint64_t raw_size = le64(load + 32);
    uint64_t image_size = le64(load + 40);
    uint64_t alignment = le64(load + 48);
    const uint64_t entry = le64(file + 24);
    if (!base || !raw_size || raw_size > image_size ||
        !in_range(raw_offset, raw_size, file_size))
        return SKR_ELF64_INVALID_FORMAT;
    if (alignment < ELF_AMD64_PAGE_SIZE) return SKR_ELF64_UNSUPPORTED;
    if ((alignment & (alignment - 1)) || ((base ^ raw_offset) & (alignment - 1)))
        return SKR_ELF64_INVALID_FORMAT;
    const uint64_t max_address = UINT64_C(0x00007fffffffffff);
    if (image_size > SKR_ELF64_MAX_IMAGE_BYTES || base > max_address ||
        image_size - 1 > max_address - base)
        return SKR_ELF64_UNSUPPORTED;
    if (entry < base || entry - base >= raw_size) return SKR_ELF64_INVALID_FORMAT;

    uint8_t *bytes = calloc(1, (size_t)image_size);
    if (!bytes) return SKR_ELF64_NO_MEMORY;
    memcpy(bytes, file + (size_t)raw_offset, (size_t)raw_size);
    *out = (SkrElf64Image){bytes, (size_t)image_size, base, entry,
                           base, (size_t)raw_size};
    return SKR_ELF64_OK;
}

void skr_elf64_free(SkrElf64Image *image) {
    if (!image) return;
    free(image->bytes);
    *image = (SkrElf64Image){0};
}

const char *skr_elf64_status_name(SkrElf64Status status) {
    switch (status) {
    case SKR_ELF64_OK: return "ok";
    case SKR_ELF64_INVALID_ARGUMENT: return "invalid argument";
    case SKR_ELF64_INVALID_FORMAT: return "invalid ELF image";
    case SKR_ELF64_UNSUPPORTED: return "unsupported ELF64 image";
    case SKR_ELF64_NO_MEMORY: return "out of memory";
    }
    return "unknown ELF64 status";
}
