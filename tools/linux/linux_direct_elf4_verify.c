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
    if (argc != 3 && argc != 4) {
        fprintf(stderr, "usage: %s pinned-bzImage smoke-initramfs [report.bin]\n",
                argv[0]);
        return 2;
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
    if (argc == 4 && !write_report(argv[3], &report)) {
        fputs("linux-direct: report write failed\n", stderr);
        free(guest); free(initramfs); free(kernel);
        return 2;
    }
    const int passed = skr_linux_direct_report_passed(&report);
    free(guest); free(initramfs); free(kernel);
    return passed ? 0 : 3;
}
