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

/* The CPU advances TSC once per retired instruction. The original lab
 * clock is 1:1, LD16 uses an 8:1 CPU-to-device ratio from reset.
 * elapsed is local to one call, phase persists across all calls.
 * IA32_TSC is guest-writable and cannot measure elapsed time. */
enum { SKR_LD16_CYCLES_PER_TICK = 8, SKR_REPLAY_MAX_CYCLES_PER_TICK = 4096 };
_Static_assert(SKR_X64_RTC_HZ == SKR_X64_UART16550_TICK_HZ, "device clock mismatch");
/* A local APIC in front of the PIC (--apic). Ticks are device ticks; peek asks
 * whether an interrupt would be deliverable with that PIC after `ticks` more,
 * without changing the live APIC. */
typedef struct SkrLinuxReplayApic {
    void (*advance)(void *context, uint64_t ticks);
    uint64_t (*deadline)(void *context); /* 0: no timer interrupt is coming. */
    int (*peek)(void *context, SkrX64Pic8259 *pic, uint64_t ticks, uint8_t *vector);
    void *context;
} SkrLinuxReplayApic;
typedef struct SkrLinuxReplayClock {
    SkrX64Pit8254 *pit;
    SkrX64Pic8259 *pic;
    SkrX64Rtc *rtc;
    SkrX64Uart16550 *uart;
    uint64_t elapsed;
    unsigned phase;
    int divided;
    /* 0 keeps the 8:1 LD16 ratio. A larger value slows guest time against
     * retired instructions, so that stock service timeouts stay reachable. */
    unsigned cycles_per_tick;
    const SkrLinuxReplayApic *apic; /* NULL: the PIC alone. */
    int probe; /* A copy made to find a deadline: leave the APIC alone. */
} SkrLinuxReplayClock;

static inline unsigned skr_linux_replay_cycles_per_tick(const SkrLinuxReplayClock *clock) {
    return clock->cycles_per_tick ? clock->cycles_per_tick : SKR_LD16_CYCLES_PER_TICK;
}

static inline void skr_linux_replay_sync(SkrLinuxReplayClock *clock, uint64_t retired) {
    /* Deltas never exceed one bounded replay slice. */
    uint64_t ticks = retired - clock->elapsed;
    clock->elapsed = retired;
    if (clock->divided) {
        const unsigned per_tick = skr_linux_replay_cycles_per_tick(clock);
        ticks += clock->phase;
        clock->phase = (unsigned)(ticks % per_tick);
        ticks /= per_tick;
    }
    if (!ticks) return;
    (void)skr_x64_pit8254_advance(clock->pit, clock->pic, ticks);
    if (clock->rtc) skr_x64_rtc_advance(clock->rtc, clock->pic, ticks);
    if (clock->uart) skr_x64_uart16550_advance(clock->uart, ticks);
    if (clock->apic) clock->apic->advance(clock->apic->context, ticks);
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
static inline int skr_linux_replay_clock_wake(SkrLinuxReplayClock *clock,
    SkrX64SystemState *state, SkrLinuxReplayIdle *idle) {
    SkrX64Pit8254 *pit = clock->pit;
    SkrX64Pic8259 *pic = clock->pic;
    SkrX64Rtc *rtc = clock->rtc;
    SkrX64Uart16550 *uart = clock->uart;
    if (!state->halted || state->interrupt_shadow ||
        !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF))
        return 0;
    uint8_t vector;
    const SkrLinuxReplayApic *apic = clock->apic;
    if (apic ? apic->peek(apic->context, pic, 0, &vector)
             : skr_x64_pic8259_peek(pic, &vector)) {
        if (idle) ++idle->pending_wakes;
        return 1;
    }
    /* Test distinct deadlines in order. An earlier masked event must not
     * prevent the later eligible IRQ, or advance time on its own. */
    const uint64_t timer = skr_x64_pit8254_deadline(pit);
    const uint64_t serial = uart ? skr_x64_uart16550_deadline(uart) : 0;
    const uint64_t local = apic ? apic->deadline(apic->context) : 0;
    uint64_t deadlines[] = {timer, skr_x64_rtc_deadline(rtc), serial, local};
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
        if (!(apic ? apic->peek(apic->context, &next_pic, ticks, &vector)
                   : skr_x64_pic8259_peek(&next_pic, &vector))) continue;
        if (!idle) return 1;
        *pit = next_pit;
        if (rtc) { next_rtc.pic = pic; *rtc = next_rtc; }
        /* Commit once through the original callback, never the probe's. */
        if (uart) skr_x64_uart16550_advance(uart, ticks);
        *pic = next_pic;
        if (apic && !clock->probe) apic->advance(apic->context, ticks);
        /* An actual advance ends exactly on a peripheral edge. A queued
         * IRQ above consumes no time and therefore preserves phase. */
        state->tsc += clock->divided ? ticks * skr_linux_replay_cycles_per_tick(clock) - clock->phase : ticks;
        clock->phase = 0;
        idle->ticks += ticks;
        /* At a shared deadline the PIC resolves priority and masks. */
        if (ticks == local) ++idle->pit_wakes; /* The APIC timer. */
        else if (ticks == serial && vector == pic->master.vector_base + SKR_X64_UART16550_COM1_IRQ)
            ++idle->uart_wakes;
        else if (ticks == timer && vector == pic->master.vector_base &&
                 !(pic->master.imr & 1)) ++idle->pit_wakes;
        else ++idle->rtc_wakes;
        return 1;
    }
    return 0;
}

static inline int skr_linux_replay_wake(
    SkrX64Pit8254 *pit, SkrX64Pic8259 *pic, SkrX64SystemState *state,
    SkrLinuxReplayIdle *idle, SkrX64Rtc *rtc, SkrX64Uart16550 *uart) {
    SkrLinuxReplayClock clock = {.pit = pit, .pic = pic, .rtc = rtc, .uart = uart};
    return skr_linux_replay_clock_wake(&clock, state, idle);
}

#endif
