/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The translator as a self-contained image: an ET_DYN AArch64 ELF that needs
 * no library, no allocator and no system call. The host maps its segments,
 * applies the relative relocations, and calls the ELF entry point once with the
 * memory the core may write translated code into. */
#ifndef SKR_RUNTIME_CORE_H
#define SKR_RUNTIME_CORE_H

#include "engine.h"

#define SKR_CORE_HOST_ABI 1u

typedef struct SkrCoreHost {
    uint32_t abi;       /* SKR_CORE_HOST_ABI */
    uint32_t size;      /* sizeof the structure the host filled in */
    uint8_t *arena;     /* readable, writable, executable, 4 KiB aligned */
    size_t arena_bytes; /* at least SKR_CORE_ARENA_BYTES */
} SkrCoreHost;

#define SKR_CORE_ARENA_BYTES (64u * 1024u * 1024u)

/* The ELF entry point. NULL when the host structure is not acceptable. */
typedef const SkrEngine *(*SkrCoreEntry)(const SkrCoreHost *host);

/* For hosts that load the image themselves (core_load.c). NULL on failure,
 * with a reason in `error`. */
const SkrEngine *skr_core_load(const char *path, char *error, size_t error_size);

#endif
