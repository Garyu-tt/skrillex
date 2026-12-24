/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/linux/replay_budget.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    assert(SKR_LINUX_REPLAY_MAX_RETIRED == UINT64_C(3200000000));
    assert(SKR_LINUX_REPLAY_MAX_CALLS == UINT64_C(440000));
    assert(SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED == UINT64_C(8000000000));
    assert(SKR_LINUX_REPLAY_EXTENDED_MAX_CALLS == UINT64_C(1100000));
    assert(SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED == UINT64_C(720000000000));
    assert(SKR_LINUX_REPLAY_GRAPHICS_MAX_CALLS == UINT64_C(99000000));
    assert(SKR_LINUX_REPLAY_SLICE == UINT64_C(8192));
    assert(SKR_LINUX_REPLAY_MAX_CALLS * SKR_LINUX_REPLAY_SLICE ==
           UINT64_C(3604480000));

    uint64_t total = UINT64_C(2147483645);
    assert(skr_linux_replay_account(&total, SKR_LINUX_REPLAY_MAX_RETIRED, 7));
    assert(total == UINT64_C(2147483652));

    total = UINT64_C(4294967293);
    assert(skr_linux_replay_account(&total, SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED, 7));
    assert(total == UINT64_C(4294967300));
    total = SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED - 2;
    assert(!skr_linux_replay_account(&total, SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED, 3));
    assert(total == SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED - 2);
    assert(skr_linux_replay_account(&total, SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED, 2));
    assert(total == SKR_LINUX_REPLAY_EXTENDED_MAX_RETIRED);

    assert(skr_linux_replay_account(&total, SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED, 1));
    assert(total == UINT64_C(8000000001));
    total = SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED - 2;
    assert(!skr_linux_replay_account(&total, SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED, 3));
    assert(total == SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED - 2);
    assert(skr_linux_replay_account(&total, SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED, 2));
    assert(total == SKR_LINUX_REPLAY_GRAPHICS_MAX_RETIRED);

    total = UINT64_C(3101022400);
    assert(skr_linux_replay_account(&total, SKR_LINUX_REPLAY_MAX_RETIRED, 32));
    assert(total == UINT64_C(3101022432));

    uint64_t before = total;
    assert(!skr_linux_replay_account(&total, total + 4, 5));
    assert(total == before);
    assert(!skr_linux_replay_account(&total, total - 1, 0));
    assert(total == before);
    assert(!skr_linux_replay_account(NULL, total, 0));

    assert(!skr_linux_replay_progress_due(100, 109, 10));
    assert(skr_linux_replay_progress_due(100, 110, 10));
    assert(!skr_linux_replay_progress_due(110, 109, 1));
    assert(!skr_linux_replay_progress_due(UINT64_MAX - 4, UINT64_MAX, 6));
    assert(skr_linux_replay_progress_due(UINT64_MAX - 4, UINT64_MAX, 4));
    assert(!skr_linux_replay_progress_due(0, UINT64_MAX, 0));

    puts("Linux replay 64-bit bounds and checked accounting: PASS");
    return 0;
}
