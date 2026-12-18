/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_KERNEL_ZSTD_H
#define SKRILLEX_REPLAY_KERNEL_ZSTD_H

#include "skrillex/linux_bzimage.h"
#include "skrillex/linux_kernel_elf.h"

typedef struct ReplayKernelZstd {
    uint8_t *elf;
    size_t elf_size;
    SkrLinuxBzImage original_header;
    SkrLinuxKernelElf plan;
} ReplayKernelZstd;

/* Optional host-only adapter using the existing native Zstd library.
 * Start zeroed. Accept exactly the header-declared payload containing one
 * standard Zstd frame and Linux's four-byte little-endian output-size trailer.
 * Fixed original load addresses require an explicit nokaslr command-line token.
 * No guest RAM is touched during preparation; all diagnostics go to stderr. */
int replay_kernel_zstd_prepare(ReplayKernelZstd *owner,
                               const uint8_t *bzimage, size_t size,
                               const char *cmdline);
int replay_kernel_zstd_install(ReplayKernelZstd *owner, SkrMachine *machine);
void replay_kernel_zstd_close(ReplayKernelZstd *owner);

#endif
