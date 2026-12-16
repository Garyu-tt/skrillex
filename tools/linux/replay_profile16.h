/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_REPLAY_PROFILE16_H
#define SKRILLEX_REPLAY_PROFILE16_H

#include "skrillex/linux_direct16.h"

enum { REPLAY_PROFILE16_MAX_BANKS = 6 };

typedef struct ReplayProfile16 {
    SkrLinuxDirect16Layout layout;
    SkrLinuxDirect16BackingView backing[REPLAY_PROFILE16_MAX_BANKS];
    void *reservations[REPLAY_PROFILE16_MAX_BANKS];
} ReplayProfile16;

/* Linux host only. Start with a zero-initialized owner and an empty machine.
 * On success the machine borrows sparse RAM until replay_profile16_close().
 * Input files and cmdline are copied, and need not outlive this call.
 * Returns 1 on success or 0 with errno set and the machine unchanged. */
int replay_profile16_prepare(ReplayProfile16 *p, SkrMachine *machine,
                             const uint8_t *kernel, size_t kernel_size,
                             const uint8_t *initrd, size_t initrd_size,
                             unsigned ram_mib, const char *cmdline);
void replay_profile16_close(ReplayProfile16 *p);

#endif
