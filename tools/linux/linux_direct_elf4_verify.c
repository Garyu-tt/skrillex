/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "skrillex/linux_direct.h"
#include "skrillex/machine.h"
#include "skrillex/usir.h"
#include "skrillex/x64_run.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef SKR_LINUX_DIRECT_PROGRESS
typedef struct ProgressAudit {
    uint32_t phases;
    uint32_t last_heartbeat;
    uint32_t last_runner_calls;
    uint64_t last_runner_retired;
    size_t records;
    int invalid;
} ProgressAudit;

static int runner_phase(uint32_t phase) {
    return phase == SKR_LINUX_DIRECT_PROGRESS_RUNNER_BEGIN ||
           phase == SKR_LINUX_DIRECT_PROGRESS_RUNNER ||
           phase == SKR_LINUX_DIRECT_PROGRESS_RUNNER_RETURN ||
           phase == SKR_LINUX_DIRECT_PROGRESS_FINALIZE;
}

static void audit_progress(void *opaque,
                           const SkrLinuxDirectProgress *progress) {
    ProgressAudit *audit = opaque;
    if (!progress || progress->phase > 31 ||
        progress->heartbeat <= audit->last_heartbeat ||
        progress->runner_calls < audit->last_runner_calls ||
        (runner_phase(progress->phase) &&
         progress->retired < audit->last_runner_retired)) {
        audit->invalid = 1;
        return;
    }
    audit->phases |= UINT32_C(1) << progress->phase;
    audit->last_heartbeat = progress->heartbeat;
    audit->last_runner_calls = progress->runner_calls;
    if (runner_phase(progress->phase))
        audit->last_runner_retired = progress->retired;
    ++audit->records;
}

static int progress_audit_passed(const ProgressAudit *audit) {
    const uint32_t required =
        (UINT32_C(1) << SKR_LINUX_DIRECT_PROGRESS_HASH_PROGRESS) |
        (UINT32_C(1) << SKR_LINUX_DIRECT_PROGRESS_GUEST_ZERO_PROGRESS) |
        (UINT32_C(1) << SKR_LINUX_DIRECT_PROGRESS_KERNEL_COPY_PROGRESS) |
        (UINT32_C(1) << SKR_LINUX_DIRECT_PROGRESS_RUNNER_BEGIN) |
        (UINT32_C(1) << SKR_LINUX_DIRECT_PROGRESS_RUNNER_RETURN) |
        (UINT32_C(1) << SKR_LINUX_DIRECT_PROGRESS_FINALIZE);
    return audit && !audit->invalid && audit->records &&
        (audit->phases & required) == required;
}
#endif

#ifdef SKR_LINUX_DIRECT_STACK_AUDIT
#include <pthread.h>

enum {
    AUDIT_STACK_BYTES = 0x0f0000,
    AUDIT_GUARD_BYTES = 0x1000,
    AUDIT_PATTERN = 0xa5
};

static _Thread_local unsigned *audited_allocations;
void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);

void *__wrap_malloc(size_t size) {
    if (audited_allocations) {
        ++*audited_allocations;
        return NULL;
    }
    return __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size) {
    if (audited_allocations) {
        ++*audited_allocations;
        return NULL;
    }
    return __real_calloc(count, size);
}

void *__wrap_realloc(void *memory, size_t size) {
    if (audited_allocations) {
        ++*audited_allocations;
        return NULL;
    }
    return __real_realloc(memory, size);
}

typedef struct AuditTask {
    SkrLinuxDirectInputs inputs;
    SkrLinuxDirectReport report;
    SkrLinuxDirectStatus status;
    unsigned allocation_calls;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    ProgressAudit progress;
#endif
} AuditTask;

static void *run_audited(void *opaque) {
    AuditTask *task = opaque;
    audited_allocations = &task->allocation_calls;
#ifdef SKR_LINUX_DIRECT_PROGRESS
    task->status = skr_linux_direct_elf4_progress(
        &task->inputs, &task->report, audit_progress, &task->progress);
#else
    task->status = skr_linux_direct_elf4(&task->inputs, &task->report);
#endif
    audited_allocations = NULL;
    return NULL;
}
#endif

#define PLATFORM_MMIO_BASE UINT64_C(0xfed00000)
enum {
    PLATFORM_MMIO_BYTES = 0x1000,
    PLATFORM_KERNEL_ENTRY = 0x01000200
};

typedef enum PlatformAuditPhase {
    PLATFORM_NEW = 0,
    PLATFORM_PREPARED,
    PLATFORM_STOPPED
} PlatformAuditPhase;

typedef struct PlatformAudit {
    uint8_t *guest;
    size_t guest_size;
    SkrMachine *machine;
    SkrX64InterruptSource source;
    SkrMachineStatus prepare_result;
    SkrMachineStatus stop_result;
    PlatformAuditPhase phase;
    unsigned device_live;
    unsigned sequence;
    unsigned prepare_order;
    unsigned port_order;
    unsigned route_order;
    unsigned peek_order;
    unsigned stop_order;
    unsigned prepare_calls;
    unsigned stop_calls;
    unsigned port_calls;
    unsigned route_calls;
    unsigned peek_calls;
    unsigned accept_calls;
    unsigned mmio_reads;
    unsigned stop_runner_started;
    unsigned force_interrupt_probe;
    unsigned invalid;
} PlatformAudit;

static int platform_mmio_read(void *context, uint64_t offset,
                              uint8_t *bytes, size_t size) {
    PlatformAudit *audit = context;
    (void)offset;
    if (!audit || !bytes || !size || audit->phase != PLATFORM_PREPARED ||
        !audit->device_live) {
        if (audit) audit->invalid = 1;
        return 0;
    }
    ++audit->mmio_reads;
    memset(bytes, 0, size);
    return 1;
}

static int platform_mmio_write(void *context, uint64_t offset,
                               const uint8_t *bytes, size_t size) {
    PlatformAudit *audit = context;
    (void)offset;
    if (!audit || !bytes || !size || audit->phase != PLATFORM_PREPARED ||
        !audit->device_live) {
        if (audit) audit->invalid = 1;
        return 0;
    }
    return 1;
}

static SkrMachineStatus platform_prepare(void *opaque, SkrMachine *machine,
                                         uint8_t *guest, size_t guest_size) {
    PlatformAudit *audit = opaque;
    if (!audit || !machine || guest != audit->guest ||
        guest_size != audit->guest_size || audit->phase != PLATFORM_NEW ||
        audit->prepare_calls)
        return SKR_MACHINE_INVALID_ARGUMENT;
    audit->prepare_calls = 1;
    audit->prepare_order = ++audit->sequence;
    audit->phase = PLATFORM_PREPARED;
    audit->device_live = 1;
    audit->machine = machine;
    const uint8_t *span = NULL;
    if (skr_machine_ram_span(
            machine, 0, guest_size,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE,
            &span) != SKR_MACHINE_OK ||
        span != guest ||
        skr_machine_ram_span(
            machine, guest_size - 1, 1,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE,
            &span) != SKR_MACHINE_OK ||
        span != guest + guest_size - 1 ||
        skr_machine_ram_span(machine, guest_size, 1,
                             SKR_MACHINE_READ, &span) != SKR_MACHINE_UNMAPPED)
        return SKR_MACHINE_INVALID_ARGUMENT;
    const SkrMachineStatus map = skr_machine_map_mmio(
        machine, PLATFORM_MMIO_BASE, PLATFORM_MMIO_BYTES,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE, audit,
        platform_mmio_read, platform_mmio_write);
    if (map == SKR_MACHINE_OK && audit->force_interrupt_probe) {
        guest[PLATFORM_KERNEL_ENTRY] = 0xfb;     /* STI */
        guest[PLATFORM_KERNEL_ENTRY + 1] = 0xf4; /* HLT */
    }
    return map == SKR_MACHINE_OK ? audit->prepare_result : map;
}

static SkrMachineStatus platform_stop(void *opaque, unsigned runner_started) {
    PlatformAudit *audit = opaque;
    if (!audit || audit->stop_calls || audit->phase != PLATFORM_PREPARED ||
        !audit->device_live)
        return SKR_MACHINE_INVALID_ARGUMENT;
    audit->stop_calls = 1;
    audit->stop_order = ++audit->sequence;
    audit->stop_runner_started = runner_started;
    uint8_t mmio = 0xff;
    if (!audit->machine || !audit->prepare_order ||
        audit->stop_order <= audit->prepare_order ||
        skr_machine_read(
            audit->machine, PLATFORM_MMIO_BASE, &mmio, 1) != SKR_MACHINE_OK ||
        mmio)
        audit->invalid = 1;
    audit->machine = NULL;
    audit->device_live = 0;
    audit->phase = PLATFORM_STOPPED;
    return audit->invalid ? SKR_MACHINE_INVALID_ARGUMENT : audit->stop_result;
}

static SkrMachineStatus platform_ports(void *opaque, uint16_t port,
                                       unsigned width, unsigned write,
                                       uint32_t *value) {
    PlatformAudit *audit = opaque;
    (void)port;
    (void)width;
    (void)write;
    if (!audit || !value || audit->phase != PLATFORM_PREPARED ||
        !audit->device_live) {
        if (audit) audit->invalid = 1;
        return SKR_MACHINE_INVALID_ARGUMENT;
    }
    ++audit->port_calls;
    if (!audit->port_order) audit->port_order = ++audit->sequence;
    *value ^= UINT32_C(0xa5a55a5a);
    return SKR_MACHINE_UNMAPPED;
}

static void platform_route(void *opaque, SkrX64Lapic *lapic) {
    PlatformAudit *audit = opaque;
    if (!audit || !lapic || audit->phase != PLATFORM_PREPARED ||
        !audit->device_live) {
        if (audit) audit->invalid = 1;
        return;
    }
    ++audit->route_calls;
    if (!audit->route_order) audit->route_order = ++audit->sequence;
}

static int platform_interrupt_peek(void *opaque, uint8_t *vector) {
    PlatformAudit *audit = opaque;
    if (!audit || !vector || audit->phase != PLATFORM_PREPARED ||
        !audit->device_live) {
        if (audit) audit->invalid = 1;
        return 0;
    }
    ++audit->peek_calls;
    if (!audit->peek_order) audit->peek_order = ++audit->sequence;
    return 0;
}

static int platform_interrupt_accept(void *opaque, unsigned vector) {
    PlatformAudit *audit = opaque;
    (void)vector;
    if (audit) {
        ++audit->accept_calls;
        audit->invalid = 1;
    }
    return 0;
}

static SkrLinuxDirectStatus run_platform(
    const SkrLinuxDirectInputs *inputs, PlatformAudit *audit,
    SkrLinuxDirectReport *report) {
    audit->source = (SkrX64InterruptSource){
        .context = audit,
        .peek = platform_interrupt_peek,
        .accept = platform_interrupt_accept
    };
    const SkrLinuxDirectPlatform platform = {
        .prepare = platform_prepare,
        .stop = platform_stop,
        .lifecycle_context = audit,
        .port_io = platform_ports,
        .port_io_context = audit,
        .route_interrupts = platform_route,
        .route_context = audit,
        .interrupt_source = &audit->source
    };
    return skr_linux_direct_elf4_platform(inputs, &platform, report);
}

static int platform_cleanup_complete(const PlatformAudit *audit) {
    return audit && audit->phase == PLATFORM_STOPPED &&
        !audit->device_live && !audit->machine && !audit->invalid &&
        audit->prepare_calls == 1 && audit->stop_calls == 1 &&
        audit->prepare_order && audit->stop_order > audit->prepare_order &&
        audit->mmio_reads == 1;
}

static int platform_runtime_ordered(const PlatformAudit *audit) {
    return platform_cleanup_complete(audit) && audit->route_calls &&
        !audit->accept_calls &&
        audit->route_order > audit->prepare_order &&
        audit->route_order < audit->stop_order &&
        (!audit->port_calls ||
         (audit->port_order > audit->prepare_order &&
          audit->port_order < audit->stop_order)) &&
        (!audit->peek_calls ||
         (audit->peek_order > audit->prepare_order &&
          audit->peek_order < audit->stop_order));
}

static int platform_audit_passed(
    const SkrLinuxDirectInputs *inputs, SkrLinuxDirectStatus baseline_status,
    const SkrLinuxDirectReport *baseline) {
    PlatformAudit equivalent = {
        .guest = inputs->guest, .guest_size = inputs->guest_size,
        .prepare_result = SKR_MACHINE_OK, .stop_result = SKR_MACHINE_OK
    };
    SkrLinuxDirectReport equivalent_report;
    const SkrLinuxDirectStatus equivalent_status =
        run_platform(inputs, &equivalent, &equivalent_report);
    if (equivalent_status != baseline_status ||
        memcmp(&equivalent_report, baseline, sizeof *baseline) ||
        equivalent.stop_runner_started != 1 ||
        !equivalent.port_calls || !platform_runtime_ordered(&equivalent))
        return 0;

    PlatformAudit interrupt_probe = {
        .guest = inputs->guest, .guest_size = inputs->guest_size,
        .prepare_result = SKR_MACHINE_OK, .stop_result = SKR_MACHINE_OK,
        .force_interrupt_probe = 1
    };
    SkrLinuxDirectReport interrupt_report;
    if (run_platform(inputs, &interrupt_probe, &interrupt_report) !=
            SKR_LINUX_DIRECT_PREDICATE_FAILED ||
        !skr_linux_direct_report_valid(&interrupt_report) ||
        interrupt_probe.stop_runner_started != 1 ||
        !interrupt_probe.peek_calls || interrupt_probe.accept_calls ||
        !platform_runtime_ordered(&interrupt_probe))
        return 0;

    PlatformAudit prepare_failure = {
        .guest = inputs->guest, .guest_size = inputs->guest_size,
        .prepare_result = SKR_MACHINE_DEVICE_FAULT,
        .stop_result = SKR_MACHINE_OK
    };
    SkrLinuxDirectReport prepare_report;
    if (run_platform(inputs, &prepare_failure, &prepare_report) !=
            SKR_LINUX_DIRECT_MACHINE_REJECTED ||
        !skr_linux_direct_report_valid(&prepare_report) ||
        prepare_report.words[SKR_LD_R_MEMORY_STATUS] !=
            SKR_MACHINE_DEVICE_FAULT ||
        prepare_failure.stop_runner_started || prepare_failure.port_calls ||
        prepare_failure.route_calls || prepare_failure.peek_calls ||
        prepare_failure.accept_calls ||
        !platform_cleanup_complete(&prepare_failure))
        return 0;

    PlatformAudit cleanup_failure = {
        .guest = inputs->guest, .guest_size = inputs->guest_size,
        .prepare_result = SKR_MACHINE_DEVICE_FAULT,
        .stop_result = SKR_MACHINE_PERMISSION
    };
    SkrLinuxDirectReport cleanup_report;
    if (run_platform(inputs, &cleanup_failure, &cleanup_report) !=
            SKR_LINUX_DIRECT_MACHINE_REJECTED ||
        !skr_linux_direct_report_valid(&cleanup_report) ||
        cleanup_report.words[SKR_LD_R_MEMORY_STATUS] !=
            SKR_MACHINE_PERMISSION ||
        cleanup_failure.stop_runner_started || cleanup_failure.port_calls ||
        cleanup_failure.route_calls || cleanup_failure.peek_calls ||
        cleanup_failure.accept_calls ||
        !platform_cleanup_complete(&cleanup_failure))
        return 0;

    PlatformAudit stop_failure = {
        .guest = inputs->guest, .guest_size = inputs->guest_size,
        .prepare_result = SKR_MACHINE_OK,
        .stop_result = SKR_MACHINE_DEVICE_FAULT
    };
    SkrLinuxDirectReport stop_report;
    if (run_platform(inputs, &stop_failure, &stop_report) !=
            SKR_LINUX_DIRECT_MACHINE_REJECTED ||
        !skr_linux_direct_report_valid(&stop_report) ||
        stop_report.words[SKR_LD_R_MEMORY_STATUS] !=
            SKR_MACHINE_DEVICE_FAULT ||
        stop_failure.stop_runner_started != 1 ||
        !platform_runtime_ordered(&stop_failure))
        return 0;
    return 1;
}

static uint8_t *read_file(const char *path, size_t expected) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    uint8_t *bytes = malloc(expected ? expected : 1);
    const int ok = bytes && fread(bytes, 1, expected, file) == expected &&
                   fgetc(file) == EOF && !ferror(file);
    if (fclose(file) || !ok) {
        free(bytes);
        return NULL;
    }
    return bytes;
}

static int write_report(const char *path, const SkrLinuxDirectReport *report) {
    FILE *file = fopen(path, "wb");
    if (!file) return 0;
    int ok = 1;
    for (unsigned i = 0; i < SKR_LINUX_DIRECT_REPORT_WORDS; ++i) {
        const uint32_t value = report->words[i];
        const uint8_t bytes[4] = {
            (uint8_t)value, (uint8_t)(value >> 8),
            (uint8_t)(value >> 16), (uint8_t)(value >> 24)
        };
        if (fwrite(bytes, 1, sizeof bytes, file) != sizeof bytes) ok = 0;
    }
    if (fclose(file)) ok = 0;
    return ok;
}

int main(int argc, char **argv) {
    const char *report_path = NULL;
    int platform_audit = 0;
    if (argc < 3 || argc > 5) {
        fprintf(stderr, "usage: %s pinned-bzImage smoke-initramfs [report.bin] [--platform]\n",
                argv[0]);
        return 2;
    }
    for (int i = 3; i < argc; ++i) {
        if (!strcmp(argv[i], "--platform") && !platform_audit)
            platform_audit = 1;
        else if (!strcmp(argv[i], "--platform") ||
                 (argv[i][0] == '-' && argv[i][1] == '-')) {
            fprintf(stderr, "usage: %s pinned-bzImage smoke-initramfs [report.bin] [--platform]\n",
                    argv[0]);
            return 2;
        } else if (!report_path)
            report_path = argv[i];
        else {
            fprintf(stderr, "usage: %s pinned-bzImage smoke-initramfs [report.bin] [--platform]\n",
                    argv[0]);
            return 2;
        }
    }
    enum { KERNEL_BYTES = 0x01088200, INITRAMFS_BYTES = 209 };
    uint8_t *kernel = read_file(argv[1], KERNEL_BYTES);
    uint8_t *initramfs = read_file(argv[2], INITRAMFS_BYTES);
    uint8_t *guest = malloc(SKR_LINUX_DIRECT_GUEST_BYTES);
    if (!kernel || !initramfs || !guest) {
        fputs("linux-direct: exact input read/allocation failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 2;
    }
    const SkrLinuxDirectInputs inputs = {
        .kernel = kernel, .kernel_size = KERNEL_BYTES,
        .initramfs = initramfs, .initramfs_size = INITRAMFS_BYTES,
        .guest = guest, .guest_size = SKR_LINUX_DIRECT_GUEST_BYTES,
        .generation = 1
    };
    SkrLinuxDirectReport report;
    SkrLinuxDirectStatus status;
#ifdef SKR_LINUX_DIRECT_STACK_AUDIT
    void *stack = NULL;
    if (posix_memalign(&stack, 4096, AUDIT_STACK_BYTES)) stack = NULL;
    if (!stack) {
        fputs("linux-direct: audit stack allocation failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 2;
    }
    memset(stack, AUDIT_PATTERN, AUDIT_STACK_BYTES);
    AuditTask task = {.inputs = inputs};
    pthread_attr_t attr;
    pthread_t thread;
    int thread_error = pthread_attr_init(&attr);
    if (!thread_error) thread_error = pthread_attr_setguardsize(&attr, 0);
    if (!thread_error)
        thread_error = pthread_attr_setstack(&attr, stack, AUDIT_STACK_BYTES);
    if (!thread_error) thread_error = pthread_create(&thread, &attr, run_audited, &task);
    (void)pthread_attr_destroy(&attr);
    if (!thread_error) thread_error = pthread_join(thread, NULL);
    size_t first_changed = 0;
    const uint8_t *stack_bytes = stack;
    while (first_changed < AUDIT_STACK_BYTES &&
           stack_bytes[first_changed] == AUDIT_PATTERN)
        ++first_changed;
    const size_t high_water = first_changed == AUDIT_STACK_BYTES
        ? 0 : AUDIT_STACK_BYTES - first_changed;
    int canary_ok = 1;
    for (size_t i = 0; i < AUDIT_GUARD_BYTES; ++i)
        if (stack_bytes[i] != AUDIT_PATTERN) canary_ok = 0;
    fprintf(stderr,
            "linux-direct stack_lease=%u stack_high_water=%zu guard=%s "
            "allocation_calls=%u\n",
            AUDIT_STACK_BYTES, high_water, canary_ok ? "intact" : "CORRUPT",
            task.allocation_calls);
    fprintf(stderr,
            "linux-direct stack_contract instructions=%zu types=%zu "
            "values=%zu borrowed_total=%zu machine=%zu system_state=%zu "
            "run_result=%zu\n",
            sizeof(UsirInstruction) * 1024u,
            sizeof(UsirType) * 4096u,
            sizeof(uint64_t) * 4097u,
            sizeof(UsirInstruction) * 1024u +
                sizeof(UsirType) * 4096u +
                sizeof(uint64_t) * 4097u,
            sizeof(SkrMachine), sizeof(SkrX64SystemState),
            sizeof(SkrX64RunResult));
    report = task.report;
    status = task.status;
    free(stack);
    if (thread_error || !canary_ok ||
        high_water > AUDIT_STACK_BYTES - AUDIT_GUARD_BYTES ||
        task.allocation_calls
#ifdef SKR_LINUX_DIRECT_PROGRESS
        || !progress_audit_passed(&task.progress)
#endif
        ) {
        fputs("linux-direct: stack/allocation audit failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 4;
    }
#else
#ifdef SKR_LINUX_DIRECT_PROGRESS
    ProgressAudit progress = {0};
    status = skr_linux_direct_elf4_progress(
        &inputs, &report, audit_progress, &progress);
    if (!progress_audit_passed(&progress)) {
        fputs("linux-direct: progress observer audit failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 4;
    }
#else
    status = skr_linux_direct_elf4(&inputs, &report);
#endif
#endif
    fprintf(stderr,
        "linux-direct status=%s stop=%" PRIu32 " retired=%" PRIu32
        " calls=%" PRIu32 " runner=%" PRIu32 " rip=%08" PRIx32 "%08" PRIx32
        " bytes=%08" PRIx32 " cr2=%08" PRIx32 "%08" PRIx32
        " elf4=%08" PRIx32 " flags=%03" PRIx32 " crc32c=%08" PRIx32 "\n",
        skr_linux_direct_status_name(status), report.words[SKR_LD_R_STOP_REASON],
        report.words[SKR_LD_R_RETIRED_LO], report.words[SKR_LD_R_RUNNER_CALLS],
        report.words[SKR_LD_R_RUNNER_STATUS], report.words[SKR_LD_R_RIP_HI],
        report.words[SKR_LD_R_RIP_LO], report.words[SKR_LD_R_STOP_BYTES],
        report.words[SKR_LD_R_CR2_HI], report.words[SKR_LD_R_CR2_LO],
        report.words[SKR_LD_R_ELF4], report.words[SKR_LD_R_FLAGS],
        report.words[SKR_LD_R_CRC32C]);
    if (platform_audit &&
        !platform_audit_passed(&inputs, status, &report)) {
        fputs("linux-direct: platform lifecycle/equivalence audit failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 4;
    }
    if (platform_audit)
        fputs("linux-direct platform RAM/lifecycle, port/interrupt "
              "composition and report equivalence: PASS\n", stderr);
    if (report_path && !write_report(report_path, &report)) {
        fputs("linux-direct: report write failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 2;
    }
    const int passed = skr_linux_direct_report_passed(&report);
    free(guest); free(initramfs); free(kernel);
    return passed ? 0 : 3;
}
