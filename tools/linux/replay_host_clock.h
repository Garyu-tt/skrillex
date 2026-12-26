/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TOOLS_LINUX_REPLAY_HOST_CLOCK_H
#define SKR_TOOLS_LINUX_REPLAY_HOST_CLOCK_H

#include "replay_clock.h"

enum { SKR_REPLAY_HOST_IDLE_MAX_NS = 10000000 };
#define SKR_REPLAY_NS_PER_SECOND UINT64_C(1000000000)

/* The wait must block or yield until its requested duration or an external
 * wake, never spin. It may return early for input/signals. The replay asks for
 * at most 10ms; host scheduling can delay actual delivery. */
typedef struct SkrLinuxReplayHostTimeSource {
    int (*now_ns)(void *context, uint64_t *value);
    int (*wait_ns)(void *context, uint64_t requested);
    void *context;
} SkrLinuxReplayHostTimeSource;

typedef enum SkrLinuxReplayClockError {
    SKR_REPLAY_CLOCK_OK = 0,
    SKR_REPLAY_CLOCK_PROVIDER,
    SKR_REPLAY_CLOCK_BACKWARD,
    SKR_REPLAY_CLOCK_OVERFLOW,
    SKR_REPLAY_CLOCK_WAIT
} SkrLinuxReplayClockError;

typedef struct SkrLinuxReplayHostClock {
    const SkrLinuxReplayHostTimeSource *source;
    SkrLinuxReplayClock *devices;
    uint64_t last_ns, cycles, fraction, offset;
    uint64_t waits, wait_ns;
    unsigned initialized;
    SkrLinuxReplayClockError error;
} SkrLinuxReplayHostClock;

static inline int skr_linux_replay_host_clock_fail(SkrLinuxReplayHostClock *clock,
                                                   SkrLinuxReplayClockError error) {
    if (!clock->error) clock->error = error;
    return 0;
}

/* CPU ticks and peripheral input ticks share one sampled clock. Architectural
 * TSC offset/wrap never affects peripheral time. Validate every arithmetic
 * operation before committing a timestamp or advancing a live device. */
static inline int skr_linux_replay_host_tsc_read(void *context, uint64_t *value) {
    SkrLinuxReplayHostClock *clock = context;
    if (clock->error) return 0;
    uint64_t now;
    if (!clock->source->now_ns(clock->source->context, &now))
        return skr_linux_replay_host_clock_fail(clock, SKR_REPLAY_CLOCK_PROVIDER);
    if (!clock->initialized) {
        clock->last_ns = now;
        clock->initialized = 1;
        *value = clock->cycles + clock->offset;
        return 1;
    }
    if (now < clock->last_ns)
        return skr_linux_replay_host_clock_fail(clock, SKR_REPLAY_CLOCK_BACKWARD);
    const uint64_t ratio = clock->devices->divided ? SKR_LD16_CYCLES_PER_TICK : 1;
    const uint64_t hz = SKR_X64_RTC_HZ * ratio;
    const uint64_t delta = now - clock->last_ns;
    const uint64_t seconds = delta / SKR_REPLAY_NS_PER_SECOND;
    /* hz <= 9545456 and the remainder < 1e9, so this product fits uint64. */
    const uint64_t fraction = delta % SKR_REPLAY_NS_PER_SECOND * hz + clock->fraction;
    const uint64_t extra = fraction / SKR_REPLAY_NS_PER_SECOND;
    if (seconds > UINT64_MAX / hz || seconds * hz > UINT64_MAX - extra ||
        clock->cycles > UINT64_MAX - seconds * hz - extra)
        return skr_linux_replay_host_clock_fail(clock, SKR_REPLAY_CLOCK_OVERFLOW);
    const uint64_t cycles = clock->cycles + seconds * hz + extra;
    const uint64_t ticks = cycles / ratio - clock->cycles / ratio;
    clock->cycles = cycles;
    clock->fraction = fraction % SKR_REPLAY_NS_PER_SECOND;
    clock->last_ns = now;
    if (ticks) {
        SkrLinuxReplayClock *devices = clock->devices;
        (void)skr_x64_pit8254_advance(devices->pit, devices->pic, ticks);
        if (devices->rtc) skr_x64_rtc_advance(devices->rtc, devices->pic, ticks);
        if (devices->uart) skr_x64_uart16550_advance(devices->uart, ticks);
        if (devices->apic) devices->apic->advance(devices->apic->context, ticks);
    }
    *value = cycles + clock->offset;
    return 1;
}

static inline int skr_linux_replay_host_tsc_write(void *context, uint64_t value) {
    SkrLinuxReplayHostClock *clock = context;
    uint64_t sampled;
    if (!skr_linux_replay_host_tsc_read(clock, &sampled)) return 0;
    clock->offset = value - clock->cycles;
    return 1;
}

/* Reuse the qualified deterministic deadline selection on isolated copies.
 * UART advancement only updates its timeout/IRQ; redirect that callback too.
 * No live peripheral, callback, TSC or retirement counter is advanced here. */
static inline uint64_t skr_linux_replay_host_deadline(const SkrLinuxReplayClock *clock) {
    SkrX64Pit8254 pit = *clock->pit;
    SkrX64Pic8259 pic = *clock->pic;
    SkrX64Rtc rtc;
    SkrX64Uart16550 uart;
    SkrLinuxReplayClock probe = *clock;
    probe.pit = &pit; probe.pic = &pic; probe.probe = 1;
    if (clock->rtc) { rtc = *clock->rtc; rtc.pic = &pic; probe.rtc = &rtc; }
    if (clock->uart) {
        uart = *clock->uart;
        if (uart.set_irq) {
            uart.set_irq = skr_linux_replay_probe_irq4;
            uart.irq_context = &pic;
        }
        probe.uart = &uart;
    }
    SkrX64SystemState state = {.halted = 1,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF};
    SkrLinuxReplayIdle idle = {0};
    return skr_linux_replay_clock_wake(&probe, &state, &idle) ? idle.ticks : 0;
}

/* One bounded wait, then return to the CPU-owned event/input pump. Return 0
 * for noninterruptible HLT, 1 to retry, -1 for a sticky provider failure. */
static inline int skr_linux_replay_host_wait(SkrLinuxReplayHostClock *clock,
    SkrX64SystemState *state, SkrLinuxReplayIdle *idle) {
    if (!state->halted || state->interrupt_shadow ||
        !(state->rflags & SKR_X64_INTERRUPT_RFLAGS_IF)) return 0;
    uint64_t sampled;
    if (!skr_linux_replay_host_tsc_read(clock, &sampled)) return -1;
    state->tsc = sampled;
    uint8_t vector;
    const SkrLinuxReplayApic *apic = clock->devices->apic;
    if (apic ? apic->peek(apic->context, clock->devices->pic, 0, &vector)
             : skr_x64_pic8259_peek(clock->devices->pic, &vector)) {
        ++idle->pending_wakes;
        return 1;
    }
    uint64_t ns = SKR_REPLAY_HOST_IDLE_MAX_NS;
    const uint64_t ticks = skr_linux_replay_host_deadline(clock->devices);
    /* Larger deadlines cannot shorten the 10ms input/service polling bound. */
    if (ticks && ticks <= (uint64_t)SKR_X64_RTC_HZ / 100 + 1) {
        const uint64_t ratio = clock->devices->divided ? SKR_LD16_CYCLES_PER_TICK : 1;
        const uint64_t hz = SKR_X64_RTC_HZ * ratio;
        const uint64_t cycles = ticks * ratio - clock->cycles % ratio;
        const uint64_t numerator = cycles * SKR_REPLAY_NS_PER_SECOND - clock->fraction;
        const uint64_t deadline_ns = numerator / hz + !!(numerator % hz);
        if (deadline_ns < ns) ns = deadline_ns;
    }
    if (!ns || clock->waits == UINT64_MAX || clock->wait_ns > UINT64_MAX - ns) {
        skr_linux_replay_host_clock_fail(clock, SKR_REPLAY_CLOCK_OVERFLOW);
        return -1;
    }
    if (!clock->source->wait_ns(clock->source->context, ns)) {
        skr_linux_replay_host_clock_fail(clock, SKR_REPLAY_CLOCK_WAIT);
        return -1;
    }
    ++clock->waits;
    clock->wait_ns += ns;
    if (!skr_linux_replay_host_tsc_read(clock, &sampled)) return -1;
    state->tsc = sampled;
    return 1;
}

static inline const char *skr_linux_replay_clock_error_name(SkrLinuxReplayClockError error) {
    static const char *const names[] = {"none", "provider", "backward time", "overflow", "wait"};
    return (unsigned)error < sizeof names / sizeof names[0] ? names[error] : "unknown";
}

#endif
