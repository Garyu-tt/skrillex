/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_DIRECT16_BOOT_H
#define SKRILLEX_LINUX_DIRECT16_BOOT_H

#include "skrillex/linux_direct16.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Populate an already validated Profile16 layout using its original inputs.
 * Supply layout->ram_count zero-initialized guest backing views, disjoint
 * from the input assets, command line and layout. The command line includes
 * a NUL within the first 4 KiB. Returns 1 on success, 0 on refusal.
 */
int skr_linux_direct16_populate(const SkrLinuxDirect16Layout *layout,
                                const SkrLinuxDirect16BackingView *backing,
                                const SkrLinuxDirect16Inputs *inputs,
                                const char *cmdline);

#ifdef __cplusplus
}
#endif

#endif
