/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TOOLS_LINUX_REPLAY_CLOCK_H
#define SKR_TOOLS_LINUX_REPLAY_CLOCK_H

#include "replay_budget.h"
#include "skrillex/x64_pit8254.h"
#include "skrillex/x64_rtc.h"
#include "skrillex/x64_run.h"
#include "skrillex/x64_uart16550.h"

typedef struct SkrLinuxReplayIdle {
    uint64_t ticks;
    uint64_t pit_wakes;
    uint64_t rtc_wakes;
    uint64_t pending_wakes;
    uint64_t uart_wakes;
} SkrLinuxReplayIdle;

/* One diagnostic tick per retired instruction. The cursor is local to one
 * runner call. IA32_TSC is guest-writable and cannot measure elapsed time. */
typedef struct SkrLinuxReplayClock {
    SkrX64Pit8254 *pit;
    SkrX64Pic8259 *pic;
    SkrX64Rtc *rtc;
    SkrX64Uart16550 *uart;
    uint64_t elapsed;
} SkrLinuxReplayClock;

static inline void skr_linux_replay_sync(SkrLinuxReplayClock *clock, uint64_t retired) {
    const uint64_t ticks = retired - clock->elapsed;
    if (!ticks) return;
    (void)skr_x64_pit8254_advance(clock->pit, clock->pic, ticks);
    if (clock->rtc) skr_x64_rtc_advance(clock->rtc, clock->pic, ticks);
    if (clock->uart) skr_x64_uart16550_advance(clock->uart, ticks);
    clock->elapsed = retired;
}

static inline int skr_linux_replay_commit_slice(
    SkrLinuxReplayClock *clock, uint64_t *total, uint64_t budget,
    uint64_t slice, const SkrX64RunResult *result) {
    if (result->instructions < clock->elapsed || result->instructions > slice ||
        !skr_linux_replay_account(total, budget, result->instructions))
        return 0;
    skr_linux_replay_sync(clock, result->instructions);
    return 1;
}

static inline void skr_linux_replay_probe_irq4(void *pic, unsigned level) {
    (void)skr_x64_pic8259_set_irq(pic, SKR_X64_UART16550_COM1_IRQ, level);
}

/* A NULL idle counter requests an observation at the call/instruction
 * limit. Never advance the live clock or raise a live IRQ in that case.
 * System commits the PIC acknowledgment and HLT exit on interrupt entry. */
static inline int skr_linux_replay_wake(
    SkrX64Pit8254 *pit, SkrX64Pic8259 *pic, SkrX64SystemState *state,
    SkrLinuxReplayIdle *idle, SkrX64Rtc *rtc, SkrX64Uart16550 *uart) {
    if (!state->halted || state->interrupt_shadow ||
        !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF))
        return 0;
    uint8_t vector;
    if (skr_x64_pic8259_peek(pic, &vector)) {
        if (idle) ++idle->pending_wakes;
        return 1;
    }
    /* Test distinct deadlines in order. An earlier masked event must not
     * prevent the later eligible IRQ, or advance time on its own. */
    const uint64_t timer = pit->armed ? pit->counter : 0;
    const uint64_t serial = uart ? skr_x64_uart16550_deadline(uart) : 0;
    uint64_t deadlines[] = {timer, skr_x64_rtc_deadline(rtc), serial};
    const unsigned count = sizeof deadlines / sizeof deadlines[0];
    for (unsigned i = 1; i < count; ++i) {
        const uint64_t d = deadlines[i];
        unsigned j = i;
        while (j && deadlines[j - 1] > d) {
            deadlines[j] = deadlines[j - 1];
            --j;
        }
        deadlines[j] = d;
    }
    for (unsigned i = 0; i < count; ++i) {
        const uint64_t ticks = deadlines[i];
        if (!ticks || (i && ticks == deadlines[i - 1])) continue;
        SkrX64Pit8254 next_pit = *pit;
        SkrX64Pic8259 next_pic = *pic;
        SkrX64Rtc next_rtc;
        (void)skr_x64_pit8254_advance(&next_pit, &next_pic, ticks);
        if (rtc) {
            next_rtc = *rtc;
            skr_x64_rtc_advance(&next_rtc, &next_pic, ticks);
        }
        if (uart && uart->set_irq) {
            SkrX64Uart16550 probe = *uart;
            /* Reconnecting a live callback can deassert the original line. */
            probe.set_irq = skr_linux_replay_probe_irq4;
            probe.irq_context = &next_pic;
            skr_x64_uart16550_advance(&probe, ticks);
        }
        if (!skr_x64_pic8259_peek(&next_pic, &vector)) continue;
        if (!idle) return 1;
        *pit = next_pit;
        if (rtc) { next_rtc.pic = pic; *rtc = next_rtc; }
        /* Commit once through the original callback, never the probe's. */
        if (uart) skr_x64_uart16550_advance(uart, ticks);
        *pic = next_pic;
        state->tsc += ticks;
        idle->ticks += ticks;
        /* At a shared deadline the PIC resolves priority and masks. */
        if (ticks == serial && vector == pic->master.vector_base + SKR_X64_UART16550_COM1_IRQ)
            ++idle->uart_wakes;
        else if (ticks == timer && vector == pic->master.vector_base &&
                 !(pic->master.imr & 1)) ++idle->pit_wakes;
        else ++idle->rtc_wakes;
        return 1;
    }
    return 0;
}

#endif
