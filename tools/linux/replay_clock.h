/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TOOLS_LINUX_REPLAY_CLOCK_H
#define SKR_TOOLS_LINUX_REPLAY_CLOCK_H

#include "replay_budget.h"
#include "skrillex/x64_pit8254.h"
#include "skrillex/x64_rtc.h"
#include "skrillex/x64_run.h"

typedef struct SkrLinuxReplayIdle {
    uint64_t ticks;
    uint64_t pit_wakes;
    uint64_t rtc_wakes;
    uint64_t pending_wakes;
} SkrLinuxReplayIdle;

/* One diagnostic PIT tick per retired instruction at slice boundaries.
 * IA32_TSC is guest-writable and cannot serve as an elapsed-time counter. */
static inline int skr_linux_replay_commit_slice(
    SkrX64Pit8254 *pit, SkrX64Pic8259 *pic, uint64_t *total,
    uint64_t budget, uint64_t slice, const SkrX64RunResult *result) {
    if (result->instructions > slice ||
        !skr_linux_replay_account(total, budget, result->instructions))
        return 0;
    (void)skr_x64_pit8254_advance(pit, pic, result->instructions);
    return 1;
}

/* Call only when a further runner call fits both limits. Do not acknowledge
 * the PIC or clear HLT here: System commits both during interrupt entry. */
static inline int skr_linux_replay_wake(
    SkrX64Pit8254 *pit, SkrX64Pic8259 *pic, SkrX64SystemState *state,
    SkrLinuxReplayIdle *idle, SkrX64Rtc *rtc) {
    if (!state->halted || state->interrupt_shadow ||
        !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF))
        return 0;
    uint8_t vector;
    if (skr_x64_pic8259_peek(pic, &vector)) {
        ++idle->pending_wakes;
        return 1;
    }
    /* Test both deadlines in order. An earlier masked event must not
     * prevent the later eligible IRQ, or advance time on its own. */
    const uint64_t timer = pit->armed ? pit->counter : 0;
    const uint64_t clock = skr_x64_rtc_deadline(rtc);
    const uint64_t deadlines[] = {timer < clock ? timer : clock, timer < clock ? clock : timer};
    for (unsigned i = 0; i < 2; ++i) {
        const uint64_t ticks = deadlines[i];
        if (!ticks || (i && ticks == deadlines[0])) continue;
        SkrX64Pit8254 next_pit = *pit;
        SkrX64Pic8259 next_pic = *pic;
        SkrX64Rtc next_rtc;
        (void)skr_x64_pit8254_advance(&next_pit, &next_pic, ticks);
        if (rtc) {
            next_rtc = *rtc;
            skr_x64_rtc_advance(&next_rtc, &next_pic, ticks);
        }
        if (!skr_x64_pic8259_peek(&next_pic, &vector)) continue;
        *pit = next_pit;
        *pic = next_pic;
        if (rtc) { next_rtc.pic = pic; *rtc = next_rtc; }
        state->tsc += ticks;
        idle->ticks += ticks;
        if (ticks == timer) ++idle->pit_wakes;
        else ++idle->rtc_wakes;
        return 1;
    }
    return 0;
}

#endif
