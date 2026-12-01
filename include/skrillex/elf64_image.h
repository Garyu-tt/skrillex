/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_ELF64_IMAGE_H
#define SKRILLEX_ELF64_IMAGE_H

#include <stddef.h>
#include <stdint.h>

enum {
    SKR_ELF64_MAX_FILE_BYTES = 64 * 1024 * 1024,
    SKR_ELF64_MAX_IMAGE_BYTES = 64 * 1024 * 1024
};

typedef enum SkrElf64Status {
    SKR_ELF64_OK = 0,
    SKR_ELF64_INVALID_ARGUMENT,
    SKR_ELF64_INVALID_FORMAT,
    SKR_ELF64_UNSUPPORTED,
    SKR_ELF64_NO_MEMORY
} SkrElf64Status;

typedef struct SkrElf64Image {
    uint8_t *bytes;
    size_t size;
    uint64_t base;
    uint64_t entry;
    uint64_t code_start;
    size_t code_size;
} SkrElf64Image;

/*
 * Load a little-endian x86-64 ET_EXEC with one initialized RX PT_LOAD.
 * The program header table may also contain PT_NULL and one empty RW
 * PT_GNU_STACK. Other segments and extended program header counts are
 * unsupported. Section headers are ignored because the program header
 * table defines the loaded image.
 *
 * The owned bytes are a read-only guest view in non-executable host storage.
 * Fetch only from [code_start, code_start + code_size), which excludes
 * virtual zero fill. Initialize out to zero or call skr_elf64_free before use.
 * Failure leaves out unchanged. The source buffer is no longer needed after
 * a successful load.
 */
SkrElf64Status skr_elf64_load(const uint8_t *file, size_t file_size,
                              SkrElf64Image *out);
void skr_elf64_free(SkrElf64Image *image);
const char *skr_elf64_status_name(SkrElf64Status status);

#endif
