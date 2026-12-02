/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_ELF64_IMAGE_H
#define SKRILLEX_ELF64_IMAGE_H

#include <stddef.h>
#include <stdint.h>

enum {
    SKR_ELF64_MAX_FILE_BYTES = 64 * 1024 * 1024,
    SKR_ELF64_MAX_IMAGE_BYTES = 64 * 1024 * 1024,
    SKR_ELF64_MAX_STACK_RESERVE_BYTES = 64 * 1024,
    SKR_ELF64_MAX_SEGMENTS = 16
};

typedef enum SkrElf64SegmentPermission {
    SKR_ELF64_SEGMENT_READ = 1u << 0,
    SKR_ELF64_SEGMENT_WRITE = 1u << 1,
    SKR_ELF64_SEGMENT_EXECUTE = 1u << 2
} SkrElf64SegmentPermission;

typedef enum SkrElf64Status {
    SKR_ELF64_OK = 0,
    SKR_ELF64_INVALID_ARGUMENT,
    SKR_ELF64_INVALID_FORMAT,
    SKR_ELF64_UNSUPPORTED,
    SKR_ELF64_NO_MEMORY
} SkrElf64Status;

typedef struct SkrElf64Segment {
    uint8_t *bytes;
    uint64_t base;
    size_t size;
    size_t file_size;
    unsigned permissions;
} SkrElf64Segment;

typedef struct SkrElf64Image {
    uint8_t *bytes;
    size_t size;
    uint64_t base;
    uint64_t entry;
    uint64_t code_start;
    size_t code_size;
    size_t segment_count;
    SkrElf64Segment segments[SKR_ELF64_MAX_SEGMENTS];
} SkrElf64Image;

/*
 * Load a little-endian x86-64 ET_EXEC with one initialized RX PT_LOAD
 * and optional R or RW PT_LOADs. The load ranges are disjoint, ordered by
 * guest address and bounded to one image span. Nonempty PT_LOAD file ranges
 * are disjoint. PT_LOAD alignment uses p_align, with 0 or 1 meaning no
 * alignment and a power of two requiring congruent guest and file offsets.
 * The table may also contain PT_NULL, PT_NOTE, PT_PHDR, and one RW
 * PT_GNU_STACK without file data or addresses. Its reserve request may
 * be at most SKR_ELF64_MAX_STACK_RESERVE_BYTES, the size of the separate
 * non-executable Application Mode stack. One read-only PT_GNU_EH_FRAME may
 * describe a nonempty range of initialized bytes within a read-only PT_LOAD.
 * One read-only PT_GNU_SFRAME may describe bounded AMD64 SFrame v3 data
 * without an auxiliary header within an initialized read-only PT_LOAD.
 * One read-only PT_GNU_PROPERTY may describe an initialized GNU note in a
 * read-only PT_LOAD. The note must declare x86-64-baseline as its only
 * required ISA. It may also record GNU assembler's informational x86
 * feature and x86-64-baseline ISA usage. The runner checks instruction
 * support independently of these annotations.
 * One PT_GNU_RELRO may mark initialized data or zero fill in one RW PT_LOAD
 * read-only. Its end must be 4 KiB aligned. Protection starts at the beginning
 * of the first guest page, clipped to the start of the containing PT_LOAD.
 * The segment list splits the load range at protection boundaries.
 * The loader does not interpret unwind data or section headers.
 *
 * Each segment points into the owned, non-executable host buffer at
 * bytes + (segment.base - image.base). Map only the listed ranges with their
 * individual permissions. Fetch only from [code_start, code_start + code_size),
 * which excludes executable zero fill. Initialize out to zero or call
 * skr_elf64_free before use. Failure leaves out unchanged. The source file
 * buffer is no longer needed after a successful load.
 */
SkrElf64Status skr_elf64_load(const uint8_t *file, size_t file_size,
                              SkrElf64Image *out);
void skr_elf64_free(SkrElf64Image *image);
const char *skr_elf64_status_name(SkrElf64Status status);

#endif
