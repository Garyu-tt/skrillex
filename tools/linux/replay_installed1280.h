/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_INSTALLED1280_H
#define SKRILLEX_REPLAY_INSTALLED1280_H
#if !defined(SKR_REPLAY_INSTALLED1280) || SKR_REPLAY_INSTALLED1280 != 1 || \
    !defined(__linux__) || !defined(__STDC_HOSTED__) || __STDC_HOSTED__ != 1
#error "Installed 1280 requires an explicit hosted build opt-in"
#endif
#include "skrillex/machine.h"
#include <stddef.h>
#include <stdint.h>

/* A hosted-only memory owner. There is no installer mailbox, wire profile,
 * lease, capability report or code-execution entry point in this adapter. */
typedef struct ReplayInstalled1280 {
    SkrMachine *machine;
    uint8_t *allocation;
    size_t mapped_bytes;
    uint64_t e820_ram_bytes;
    uint32_t initrd_at, initrd_size;
    uint32_t kernel_init_size;
} ReplayInstalled1280;

/* Owner and machine must be zeroed, non-overlapping and live until close.
 * Supply separate, immutable and readable inputs.
 * The caller must validate input identities and command policy separately.
 * A native ELF still requires the normal native loader and RNG setup. */
int replay_installed1280_prepare(ReplayInstalled1280 *out, SkrMachine *machine,
                                unsigned requested_mib,
                                const uint8_t *kernel, size_t kernel_bytes,
                                const uint8_t *initrd, size_t initrd_bytes, const char *cmdline);
/* Dispose all devices before close. On success the machine is reset. */
int replay_installed1280_close(ReplayInstalled1280 *owner);
#endif
