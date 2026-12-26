/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One host thread per guest CPU. Included by replay_system.c, whose port map
 * and device helpers it uses.
 *
 * One lock covers every device: PIC, PIT, RTC, UART, PCI, MMIO, the APIC bus
 * and the clock. Guest code, translation caches and TLBs are per thread and
 * take no lock. Time comes from the host clock, so runs are not repeatable;
 * the retired-instruction clock cannot drive several CPUs. */
#ifndef SKR_LINUX_REPLAY_SMP_H
#define SKR_LINUX_REPLAY_SMP_H

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <time.h>

#include "skrillex/x64_ap_boot.h"

#ifndef SKR_X64_NATIVE_FIXED_CACHE
#error The threaded runner needs the per-thread fixed cache
#endif

/* The longest a halted CPU sleeps before it looks at the clock again. */
enum { SMP_IDLE_NS = 2000000, SMP_BOOT_SLICE = 1000 };

typedef struct SmpMachine SmpMachine;

typedef struct SmpCpu {
    SmpMachine *smp;
    unsigned index;
    pthread_t thread;
    pthread_cond_t wake;
    int waiting;  /* Asleep on wake; guarded by the lock. */
    int pending;  /* The APIC bus has an interrupt for this CPU; atomic. */
    SkrX64InterruptSource bus_source, source;
    SkrX64Lapic lapic;
    SkrX64TscClock tsc;
    SkrX64SystemConfig system;
    SkrX64SystemState state;
    SkrX64RunResult result;
    SkrX64RunStatus status;
    uint64_t retired, calls, halts, startups;
} SmpCpu;

struct SmpMachine {
    pthread_mutex_t lock;
    SkrMachine *machine;
    ReplayDevices *devices;
    const ReplayConfig *config;
    SkrX64MmuConfig paging;
    SkrLinuxReplayApic apic_clock;
    SkrLinuxReplayClock clock;
    SkrLinuxReplayHostClock host_clock;
    uint64_t total, calls; /* Atomic. */
    int stop;              /* Atomic. */
    unsigned count;
    SmpCpu *failed; /* The CPU that stopped the run; guarded by the lock. */
    const char *failure;
    SmpCpu cpu[SKR_X64_APIC_BUS_MAX_CPUS];
};

/* The CPU whose MMIO access the APIC page answers. */
static _Thread_local unsigned smp_current;

static int smp_stopped(const SmpMachine *m) {
    return __atomic_load_n(&m->stop, __ATOMIC_ACQUIRE);
}

/* Unlock after a change that may have raised an interrupt or a start-up. */
static void smp_unlock(SmpMachine *m) {
    for (unsigned i = 0; i < m->count; ++i) {
        SmpCpu *c = &m->cpu[i];
        const int pending = skr_x64_apic_bus_pending(&m->devices->apic, i);
        __atomic_store_n(&c->pending, pending, __ATOMIC_RELEASE);
        if (c->waiting && (pending || m->devices->apic.cpu[i].state == SKR_X64_APIC_CPU_STARTING))
            pthread_cond_signal(&c->wake);
    }
    pthread_mutex_unlock(&m->lock);
}

/* Stop every CPU. The lock must be held. */
static void smp_stop(SmpMachine *m, SmpCpu *cpu, const char *failure) {
    if (!smp_stopped(m)) {
        m->failed = cpu;
        m->failure = failure;
    }
    __atomic_store_n(&m->stop, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < m->count; ++i) pthread_cond_broadcast(&m->cpu[i].wake);
}

static void smp_fail(SmpCpu *c, const char *failure) {
    pthread_mutex_lock(&c->smp->lock);
    smp_stop(c->smp, c, failure);
    smp_unlock(c->smp);
}

static void smp_mmio_guard(void *context, int enter) {
    SmpMachine *m = context;
    if (enter) {
        pthread_mutex_lock(&m->lock);
        m->devices->apic.current = smp_current;
    } else smp_unlock(m);
}

static SkrMachineStatus smp_ports(void *opaque, uint16_t port, unsigned width,
                                  unsigned write, uint32_t *value) {
    SmpCpu *c = opaque;
    SmpMachine *m = c->smp;
    uint64_t sampled;
    pthread_mutex_lock(&m->lock);
    const SkrMachineStatus status =
        skr_linux_replay_host_tsc_read(&m->host_clock, &sampled)
            ? port_devices(m->devices, port, width, write, value)
            : SKR_MACHINE_DEVICE_FAULT;
    smp_unlock(m);
    return status;
}

/* The CPU polls this before every block: without a pending interrupt it takes
 * no lock. */
static int smp_peek(void *context, uint8_t *vector) {
    SmpCpu *c = context;
    if (!__atomic_load_n(&c->pending, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&c->smp->lock);
    const int offered = c->bus_source.peek(c->bus_source.context, vector);
    if (!offered) __atomic_store_n(&c->pending, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&c->smp->lock);
    return offered;
}

static int smp_accept(void *context, unsigned vector) {
    SmpCpu *c = context;
    SmpMachine *m = c->smp;
    pthread_mutex_lock(&m->lock);
    int accepted = c->bus_source.accept(c->bus_source.context, vector);
    /* A PIC line that dropped since the offer is a spurious interrupt on
     * hardware: the CPU still takes it, and nothing goes into service. */
    if (!accepted && m->devices->apic.cpu[c->index].offered_external) accepted = 1;
    smp_unlock(m);
    return accepted;
}

static int smp_tsc_read(void *context, uint64_t *value) {
    SmpMachine *m = ((SmpCpu *)context)->smp;
    pthread_mutex_lock(&m->lock);
    const int ok = skr_linux_replay_host_tsc_read(&m->host_clock, value);
    smp_unlock(m);
    return ok;
}

static int smp_tsc_write(void *context, uint64_t value) {
    SmpMachine *m = ((SmpCpu *)context)->smp;
    pthread_mutex_lock(&m->lock);
    const int ok = skr_linux_replay_host_tsc_write(&m->host_clock, value);
    smp_unlock(m);
    return ok;
}

/* Nanoseconds until this CPU's APIC timer fires, at most SMP_IDLE_NS. */
static uint64_t smp_idle_ns(const SmpMachine *m, unsigned index) {
    const SkrX64Apic *a = &m->devices->apic.cpu[index];
    if (!a->current_count || (a->lvt_timer & (1u << 16))) return SMP_IDLE_NS;
    const unsigned code = (a->divide & 3u) | ((a->divide >> 1) & 4u);
    const uint64_t cycles = (uint64_t)a->current_count * (code == 7 ? 1u : 2u << code);
    const uint64_t hz = (uint64_t)SKR_X64_RTC_HZ * APIC_PER_TICK;
    const uint64_t ns = cycles * SKR_REPLAY_NS_PER_SECOND / hz + 1;
    return ns < SMP_IDLE_NS ? ns : SMP_IDLE_NS;
}

/* Sleep on wake for at most ns. The lock must be held. */
static void smp_sleep(SmpCpu *c, uint64_t ns) {
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_nsec += (long)ns;
    if (until.tv_nsec >= 1000000000) {
        until.tv_nsec -= 1000000000;
        ++until.tv_sec;
    }
    c->waiting = 1;
    (void)pthread_cond_timedwait(&c->wake, &c->smp->lock, &until);
    c->waiting = 0;
}

/* HLT with interrupts enabled: wait for one, advancing the device clock. */
static void smp_halt(SmpCpu *c) {
    SmpMachine *m = c->smp;
    uint64_t sampled;
    ++c->halts;
    pthread_mutex_lock(&m->lock);
    if (!skr_linux_replay_host_tsc_read(&m->host_clock, &sampled))
        smp_stop(m, c, "clock");
    else if (!skr_x64_apic_bus_pending(&m->devices->apic, c->index) && !smp_stopped(m) &&
             m->devices->apic.cpu[c->index].state == SKR_X64_APIC_CPU_RUNNING)
        smp_sleep(c, smp_idle_ns(m, c->index));
    smp_unlock(m);
}

/* Run guest code until the machine stops or this CPU is reset by INIT. */
static void smp_run(SmpCpu *c, SkrX64FixedCacheSession *session) {
    SmpMachine *m = c->smp;
    const ReplayConfig *config = m->config;
    uint64_t previous_progress = 0;
    while (!smp_stopped(m)) {
        if (!c->index && (config->service || config->receive)) {
            pthread_mutex_lock(&m->lock);
            const int served =
                (!config->service || config->service(config->service_context, 0)) &&
                (!config->receive || config->receive(&m->devices->uart, config->context));
            if (!served) smp_stop(m, c, "host service");
            smp_unlock(m);
            if (!served) return;
        }
        if (c->index && __atomic_load_n(&m->devices->apic.cpu[c->index].state,
                                        __ATOMIC_RELAXED) != SKR_X64_APIC_CPU_RUNNING)
            return;
        const uint64_t total = __atomic_load_n(&m->total, __ATOMIC_RELAXED);
        if (total >= config->budget ||
            __atomic_add_fetch(&m->calls, 1, __ATOMIC_RELAXED) > config->max_calls) {
            smp_fail(c, NULL);
            return;
        }
        const uint64_t left = config->budget - total;
        const uint64_t slice = left < SKR_LINUX_REPLAY_SLICE ? left : SKR_LINUX_REPLAY_SLICE;
        const uint64_t old_rip = c->state.rip, old_count = c->state.registers[1];
        const uint64_t start = old_rip >> 63 ? UINT64_C(0xffff800000000000) : 0;
        if (!canonical(old_rip)) {
            smp_fail(c, "non-canonical RIP");
            return;
        }
        ++c->calls;
        c->status = skr_x64_fixed_session_run(session, m->machine, &m->paging, &c->system, start,
            (size_t)(UINT64_C(1) << 47), &c->state, (size_t)slice, &c->result);
        c->retired += c->result.instructions;
        const uint64_t now = __atomic_add_fetch(&m->total, c->result.instructions,
                                                __ATOMIC_RELAXED);
        if (!c->index && skr_linux_replay_progress_due(previous_progress, now,
                                                       config->interval)) {
            if (config->progress)
                config->progress(config->context, now, c->calls, c->state.rip);
            previous_progress = now;
        }
        if (c->status == SKR_X64_RUN_HALTED) {
            if (c->state.halted && !c->state.interrupt_shadow &&
                (c->state.rflags & SKR_X64_INTERRUPT_RFLAGS_IF)) {
                smp_halt(c);
                continue;
            }
            /* CLI; HLT parks an application processor until the next INIT. */
            if (!c->index) smp_fail(c, "halted with interrupts off");
            return;
        }
        if (c->status == SKR_X64_RUN_BUDGET_EXHAUSTED &&
            (c->result.instructions ||
             (c->state.rip == old_rip && c->state.registers[1] < old_count)))
            continue;
        if (c->status == SKR_X64_RUN_INVALID_PC && canonical(c->state.rip) &&
            (c->state.rip >> 63) != (start >> 63))
            continue;
        smp_fail(c, skr_x64_run_status_name(c->status));
        return;
    }
}

/* An application processor: wait for SIPI, start through 16/32-bit code, run. */
static void smp_application(SmpCpu *c, SkrX64FixedCacheSession *session) {
    SmpMachine *m = c->smp;
    for (;;) {
        uint32_t address = 0;
        pthread_mutex_lock(&m->lock);
        while (!smp_stopped(m) &&
               !skr_x64_apic_bus_take_startup(&m->devices->apic, c->index, &address))
            smp_sleep(c, 100000000);
        smp_unlock(m);
        if (smp_stopped(m)) return;
        ++c->startups;
        SkrX64ApBoot boot;
        skr_x64_ap_boot_reset(&boot, m->machine, &m->paging, c->index, address);
        SkrX64ApStatus status;
        do {
            status = skr_x64_ap_boot_run(&boot, SMP_BOOT_SLICE);
            if (status == SKR_X64_AP_PAUSED) sched_yield();
        } while ((status == SKR_X64_AP_PAUSED || status == SKR_X64_AP_RUNNING) &&
                 !smp_stopped(m));
        if (smp_stopped(m)) return;
        if (!skr_x64_ap_boot_state(&boot, &c->state)) {
            fprintf(stderr, "smp cpu%u start-up stopped status=%d at=%llx steps=%llu\n",
                    c->index, (int)status, (unsigned long long)boot.fault_address,
                    (unsigned long long)boot.steps);
            smp_fail(c, "processor start-up");
            return;
        }
        fprintf(stderr, "smp cpu%u started at=%x entry=%llx steps=%llu\n", c->index, address,
                (unsigned long long)c->state.rip, (unsigned long long)boot.steps);
        c->lapic = (SkrX64Lapic){.mapped = 1,
            .base_msr = SKR_X64_LAPIC_BASE | SKR_X64_APIC_BASE_GLOBAL_ENABLE};
        smp_run(c, session);
    }
}

static void *smp_thread(void *opaque) {
    SmpCpu *c = opaque;
    SkrX64FixedCacheSession session = {0};
    smp_current = c->index;
    if (!skr_x64_fixed_session_begin(&session)) {
        smp_fail(c, "translation cache");
        return NULL;
    }
    if (c->index) smp_application(c, &session);
    else smp_run(c, &session);
    if (!skr_x64_fixed_session_end(&session)) smp_fail(c, "translation cache release");
    return NULL;
}

static int smp_execute(SkrMachine *machine, ReplayDevices *serial,
                       const ReplayConfig *config, ReplayExecution *out) {
    static SmpMachine smp;
    SmpMachine *m = &smp;
    const unsigned count = config->cpus;
    if (!config->apic || !config->host_clock || config->profile16 ||
        config->mode != SKR_X64_RUN_NATIVE || count > SKR_X64_APIC_BUS_MAX_CPUS)
        return 0;
    const SkrX64InterruptSource pic_source = skr_x64_pic8259_source(&serial->pic);
    if (!skr_x64_apic_bus_init(&serial->apic, count, &pic_source) ||
        skr_x64_apic_bus_map(&serial->apic, machine) != SKR_MACHINE_OK)
        return 0;
    *m = (SmpMachine){.machine = machine, .devices = serial, .config = config,
                      .paging = replay_paging(0), .count = count};
    /* The retired-instruction fields stay zero: the host clock drives devices. */
    m->apic_clock = (SkrLinuxReplayApic){.advance = apic_advance, .deadline = apic_deadline,
                                         .peek = apic_peek, .context = &serial->apic};
    m->clock = (SkrLinuxReplayClock){.pit = &serial->pit, .pic = &serial->pic, .rtc = &serial->rtc,
        .uart = &serial->uart, .divided = !!config->cycles_per_tick,
        .cycles_per_tick = config->cycles_per_tick, .apic = &m->apic_clock};
    m->host_clock = (SkrLinuxReplayHostClock){.source = config->host_clock, .devices = &m->clock};
    pthread_condattr_t attributes;
    if (pthread_mutex_init(&m->lock, NULL) || pthread_condattr_init(&attributes) ||
        pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC))
        return 0;
    for (unsigned i = 0; i < count; ++i) {
        SmpCpu *c = &m->cpu[i];
        c->smp = m;
        c->index = i;
        if (pthread_cond_init(&c->wake, &attributes)) return 0;
        c->bus_source = skr_x64_apic_bus_source(&serial->apic, i);
        c->source = (SkrX64InterruptSource){.context = c, .peek = smp_peek, .accept = smp_accept};
        c->tsc = (SkrX64TscClock){.read = smp_tsc_read, .write = smp_tsc_write, .context = c};
        c->system = (SkrX64SystemConfig){
#ifdef SKR_X64_SYSTEM_CANONICAL_PAIR
            .canonical_pair = 0,
#endif
            .idt = {.cs = 16, .ss = 24, .gdtr_base = GDT, .gdtr_limit = 31, .gdtr_loaded = 1},
            .lapic = &c->lapic, .port_io = smp_ports, .port_io_context = c,
            .interrupt_source = &c->source, .advertise_apic = 1, .apic_id = i,
            .tsc_clock = &c->tsc
        };
    }
    pthread_condattr_destroy(&attributes);
    SmpCpu *boot = &m->cpu[0];
    boot->lapic = (SkrX64Lapic){.mapped = 1,
        .base_msr = SKR_X64_LAPIC_BASE | SKR_X64_APIC_BASE_BSP |
                    SKR_X64_APIC_BASE_GLOBAL_ENABLE};
    boot->state = (SkrX64SystemState){
        .registers = {[4] = STACK, [6] = BOOT},
        .rip = config->entry,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS
    };
    machine->mmio_guard = smp_mmio_guard;
    machine->mmio_guard_context = m;
    unsigned created = 1;
    int ok = 1;
    for (; created < count; ++created)
        if (pthread_create(&m->cpu[created].thread, NULL, smp_thread, &m->cpu[created])) {
            ok = 0;
            break;
        }
    if (ok) (void)smp_thread(boot);
    pthread_mutex_lock(&m->lock);
    smp_stop(m, boot, NULL); /* No effect when a CPU already stopped the run. */
    smp_unlock(m);
    for (unsigned i = 1; i < created; ++i) pthread_join(m->cpu[i].thread, NULL);
    machine->mmio_guard = NULL;
    for (unsigned i = 0; i < count; ++i) {
        const SmpCpu *c = &m->cpu[i];
        fprintf(stderr, "smp cpu%u retired=%llu calls=%llu halts=%llu startups=%llu rip=%llx\n",
                i, (unsigned long long)c->retired, (unsigned long long)c->calls,
                (unsigned long long)c->halts, (unsigned long long)c->startups,
                (unsigned long long)c->state.rip);
    }
    const SmpCpu *shown = m->failed && m->failure ? m->failed : boot;
    if (m->failure)
        fprintf(stderr, "smp stopped by cpu%u: %s\n", shown->index, m->failure);
    *out = (ReplayExecution){.state = shown->state, .result = shown->result,
        .status = m->failure ? shown->status : SKR_X64_RUN_BUDGET_EXHAUSTED,
        .retired = m->total, .calls = m->calls,
        .clock_error = m->host_clock.error};
    for (unsigned i = 0; i < count; ++i) pthread_cond_destroy(&m->cpu[i].wake);
    pthread_mutex_destroy(&m->lock);
    return ok;
}

#endif
