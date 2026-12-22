/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_INSTALLED_H
#define SKRILLEX_REPLAY_INSTALLED_H
#if !defined(__linux__) || !defined(__STDC_HOSTED__) || __STDC_HOSTED__ != 1
#error "Installed replay requires hosted Linux"
#endif

/* One image layout per executable. Keep the two owner APIs link-distinct. */
#if defined(SKR_REPLAY_INSTALLED1280) && defined(SKR_REPLAY_INSTALLED1216)
#error "Select exactly one installed replay layout"
#elif defined(SKR_REPLAY_INSTALLED1280) && SKR_REPLAY_INSTALLED1280 == 1
#define REPLAY_INSTALLED_MIB 1280
#define REPLAY_INSTALLED_OWNER ReplayInstalled1280
#define replay_installed_prepare replay_installed1280_prepare
#define replay_installed_close replay_installed1280_close
#elif defined(SKR_REPLAY_INSTALLED1216) && SKR_REPLAY_INSTALLED1216 == 1
#define REPLAY_INSTALLED_MIB 1216
#define REPLAY_INSTALLED_OWNER ReplayInstalled1216
#define replay_installed_prepare replay_installed1216_prepare
#define replay_installed_close replay_installed1216_close
#else
#error "Installed replay requires an explicit layout"
#endif

#define REPLAY_LAYOUT_STR_(value) #value
#define REPLAY_LAYOUT_STR(value) REPLAY_LAYOUT_STR_(value)
#define REPLAY_INSTALLED_ARG REPLAY_LAYOUT_STR(REPLAY_INSTALLED_MIB)
#define REPLAY_INSTALLED_NAME "installed" REPLAY_INSTALLED_ARG

#include "skrillex/machine.h"
#include <stddef.h>
#include <stdint.h>

/* A hosted-only memory owner. There is no installer mailbox, wire profile,
 * lease, capability report or code-execution entry point in this adapter. */
typedef struct REPLAY_INSTALLED_OWNER {
    SkrMachine *machine;
    uint8_t *allocation;
    size_t mapped_bytes;
    uint64_t e820_ram_bytes;
    uint32_t initrd_at, initrd_size;
    uint32_t kernel_init_size;
} REPLAY_INSTALLED_OWNER;
typedef REPLAY_INSTALLED_OWNER ReplayInstalled;

/* Owner and machine must be zeroed, non-overlapping and live until close.
 * Supply separate, immutable and readable inputs.
 * The caller must validate input identities and command policy separately.
 * A native ELF still requires the normal native loader and RNG setup. */
int replay_installed_prepare(ReplayInstalled *out, SkrMachine *machine,
                             unsigned requested_mib,
                             const uint8_t *kernel, size_t kernel_bytes,
                             const uint8_t *initrd, size_t initrd_bytes, const char *cmdline);
/* Dispose all devices before close. On success the machine is reset. */
int replay_installed_close(ReplayInstalled *owner);
#endif
