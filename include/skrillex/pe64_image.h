/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_PE64_IMAGE_H
#define SKRILLEX_PE64_IMAGE_H

#include <stddef.h>
#include <stdint.h>

enum {
    SKR_PE64_MAX_FILE_BYTES = 64 * 1024 * 1024,
    SKR_PE64_MAX_IMAGE_BYTES = 64 * 1024 * 1024
};

typedef enum SkrPe64Status {
    SKR_PE64_OK = 0,
    SKR_PE64_INVALID_ARGUMENT,
    SKR_PE64_INVALID_FORMAT,
    SKR_PE64_UNSUPPORTED,
    SKR_PE64_NO_MEMORY
} SkrPe64Status;

typedef struct SkrPe64Image {
    uint8_t *bytes;
    size_t size;
    uint64_t base;
    uint64_t entry;
    uint64_t code_start;
    size_t code_size;
} SkrPe64Image;

/*
 * Load a fixed-base AMD64 executable with one RX code section and no loader
 * directories, such as imports, TLS or relocations. The owned image is a
 * read-only guest view held in ordinary non-executable host storage. Fetch
 * instructions only from the initialized interval [code_start, code_start +
 * code_size), which excludes file alignment padding and virtual zero fill.
 *
 * Initialize out to zero or call skr_pe64_free before use. Failure leaves out
 * unchanged. The source buffer is no longer needed after a successful load.
 */
SkrPe64Status skr_pe64_load(const uint8_t *file, size_t file_size,
                            SkrPe64Image *out);
void skr_pe64_free(SkrPe64Image *image);
const char *skr_pe64_status_name(SkrPe64Status status);

#endif
