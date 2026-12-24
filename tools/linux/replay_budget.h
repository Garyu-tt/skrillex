/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TOOLS_LINUX_REPLAY_BUDGET_H
#define SKR_TOOLS_LINUX_REPLAY_BUDGET_H

#include <stdint.h>

#define SKR_LINUX_REPLAY_MAX_RETIRED UINT64_C(3200000000)
#define SKR_LINUX_REPLAY_MAX_CALLS UINT64_C(440000)
#define SKR_LINUX_REPLAY_SLICE UINT64_C(8192)
/* Explicitly selected by the hosted CLI for stock-kernel cold boots.
 * Existing callers and the accepted RAM-host launch scripts retain their
 * original limits. This remains finite and uses the same checked accounting. */
#define SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED UINT64_C(8000000000)
#define SKR_LINUX_REPLAY_EXTENDED_MAX_CALLS UINT64_C(1100000)
/* Separate opt-in for cold boots that continue into the guest desktop. */
/* G13 spent 8.8e9 instructions before the first client window could map.
 * G15 reached the desktop client and then ran into the 3.3e6 call ceiling. */
/* A stock KDE session (systemd, SDDM, Plasma) needs far more than the client
 * window runs above; the wall-clock timeout of the launcher stays in force. */
#define SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED UINT64_C(720000000000)
#define SKR_LINUX_REPLAY_GRAPHICS_MAX_CALLS UINT64_C(99000000)

_Static_assert(SKR_LINUX_REPLAY_MAX_CALLS * SKR_LINUX_REPLAY_SLICE >=
               SKR_LINUX_REPLAY_MAX_RETIRED,
               "runner-call capacity must cover the retirement limit");
_Static_assert(SKR_LINUX_REPLAY_EXTENDED_MAX_CALLS * SKR_LINUX_REPLAY_SLICE >=
               SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED,
               "extended runner-call capacity must cover the retirement limit");
_Static_assert(SKR_LINUX_REPLAY_GRAPHICS_MAX_CALLS * SKR_LINUX_REPLAY_SLICE >=
               SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED,
               "graphics runner-call capacity must cover the retirement limit");

static inline int skr_linux_replay_account(uint64_t *total, uint64_t budget,
                                           uint64_t committed)
{
    if (!total || *total > budget || committed > budget - *total)
        return 0;
    *total += committed;
    return 1;
}

static inline int skr_linux_replay_progress_due(uint64_t previous,
                                                uint64_t current,
                                                uint64_t interval)
{
    return interval && current >= previous && current - previous >= interval;
}

#endif
