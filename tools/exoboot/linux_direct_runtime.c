/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"

#include <stddef.h>
#include <stdint.h>

enum {
    STACK_LEASE_OFFSET = 0x00100000,
    STACK_GUARD_END = 0x00101000,
    STACK_TOP_OFFSET = 0x001f0000,
    STACK_PATTERN = 0xa5,
    A57_CACHE_LINE_BYTES = 64
};

_Static_assert(SKR_LD_I_RESERVED_119 - SKR_LD_I_MAGIC + 1 ==
                   SKR_LINUX_DIRECT_INPUT_WORDS,
               "profile14 input word count");
_Static_assert(SKR_LINUX_DIRECT_REPORT_WORDS <= SKR_LINUX_DIRECT_INPUT_WORD,
               "profile14 report/input separation");
_Static_assert(SKR_LINUX_DIRECT_STOP_WORD * sizeof(uint32_t) < 0x1000,
               "profile14 mailbox fits before vectors");
_Static_assert(STACK_TOP_OFFSET - STACK_LEASE_OFFSET ==
                   SKR_LINUX_DIRECT_STACK_LEASE_BYTES,
               "profile14 stack lease");
_Static_assert(STACK_TOP_OFFSET - STACK_GUARD_END ==
                   SKR_LINUX_DIRECT_STACK_USABLE_BYTES,
               "profile14 usable stack");

void *memcpy(void *destination, const void *source, size_t size) {
    uint8_t *out = destination;
    const uint8_t *in = source;
    for (size_t i = 0; i < size; ++i) out[i] = in[i];
    return destination;
}

void *memset(void *destination, int value, size_t size) {
    uint8_t *out = destination;
    for (size_t i = 0; i < size; ++i) out[i] = (uint8_t)value;
    return destination;
}

void *memmove(void *destination, const void *source, size_t size) {
    uint8_t *out = destination;
    const uint8_t *in = source;
    if ((uintptr_t)out < (uintptr_t)in) return memcpy(out, in, size);
    while (size) {
        --size;
        out[size] = in[size];
    }
    return destination;
}

int memcmp(const void *left, const void *right, size_t size) {
    const uint8_t *a = left;
    const uint8_t *b = right;
    for (size_t i = 0; i < size; ++i) {
        if (a[i] != b[i]) return (int)a[i] - (int)b[i];
    }
    return 0;
}

static void barrier(void) {
    __asm__ volatile("dsb sy" ::: "memory");
}

static void clean_data_cache(const void *memory, size_t size) {
    uintptr_t line = (uintptr_t)memory & ~(uintptr_t)(A57_CACHE_LINE_BYTES - 1);
    const uintptr_t end = (uintptr_t)memory + size;
    while (line < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(line) : "memory");
        line += A57_CACHE_LINE_BYTES;
    }
    barrier();
}

static void publish_report(volatile uint32_t *mailbox,
                           const SkrLinuxDirectReport *report) {
    for (unsigned i = 1; i < SKR_LINUX_DIRECT_REPORT_WORDS; ++i)
        mailbox[i] = report->words[i];
    barrier();
    mailbox[SKR_LD_R_MAGIC] = report->words[SKR_LD_R_MAGIC];
    barrier();
}

static void publish_and_clean(volatile uint32_t *mailbox,
                              const SkrLinuxDirectReport *report) {
    publish_report(mailbox, report);
    clean_data_cache((const void *)mailbox,
                     (SKR_LD_RT_REPORT_CRC32C + 1) * sizeof(uint32_t));
}

static void publish_and_clean_stop(volatile uint32_t *mailbox) {
    volatile uint32_t *stop =
        skr_linux_direct_runtime_write_stop_word(mailbox);
    clean_data_cache((const void *)stop, sizeof *stop);
}

void linux_direct_runtime_main(uint8_t *runtime) {
    volatile uint32_t *mailbox =
        (volatile uint32_t *)(runtime + SKR_LINUX_DIRECT_MAILBOX_OFFSET);
    SkrLinuxDirectReport report;
    SkrLinuxDirectInputs inputs;
    volatile uint32_t *stop = NULL;

    mailbox[SKR_LD_RT_STACK_LEASE] = SKR_LINUX_DIRECT_STACK_LEASE_BYTES;
    mailbox[SKR_LD_RT_STACK_USABLE] = SKR_LINUX_DIRECT_STACK_USABLE_BYTES;
    if (!skr_linux_direct_runtime_decode_inputs(
            (uintptr_t)runtime, mailbox, &inputs, &stop) ||
        stop != mailbox + SKR_LINUX_DIRECT_STOP_WORD) {
        (void)skr_linux_direct_elf4(NULL, &report);
        mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_INPUT_REJECTED;
        mailbox[SKR_LD_RT_STATUS] = SKR_LINUX_DIRECT_INVALID_ARGUMENT;
        mailbox[SKR_LD_RT_REPORT_CRC32C] =
            report.words[SKR_LD_R_CRC32C];
        publish_and_clean(mailbox, &report);
        publish_and_clean_stop(mailbox);
        return;
    }

    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_INPUT_ACCEPTED;
    barrier();
    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_RUNNING;
    (void)skr_linux_direct_elf4(&inputs, &report);

    const uint8_t *lease = runtime + STACK_LEASE_OFFSET;
    const uint8_t *guard_end = runtime + STACK_GUARD_END;
    const uint8_t *stack_top = runtime + STACK_TOP_OFFSET;
    const uint8_t *first_changed = lease;
    while (first_changed < stack_top && *first_changed == STACK_PATTERN)
        ++first_changed;
    const size_t high_water = (size_t)(stack_top - first_changed);
    int guard_ok = 1;
    for (const uint8_t *p = lease; p < guard_end; ++p) {
        if (*p != STACK_PATTERN) guard_ok = 0;
    }
    mailbox[SKR_LD_RT_STACK_HIGH_WATER] = (uint32_t)high_water;
    mailbox[SKR_LD_RT_STACK_GUARD_OK] = (uint32_t)guard_ok;
    mailbox[SKR_LD_RT_ALLOCATION_CALLS] = 0;
    mailbox[SKR_LD_RT_STATUS] =
        skr_linux_direct_runtime_apply_stack_evidence(
            &report, guard_ok, high_water);
    mailbox[SKR_LD_RT_REPORT_CRC32C] = report.words[SKR_LD_R_CRC32C];
    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_REPORT_FINALIZED;
    publish_report(mailbox, &report);

    /* Clean the complete immutable report before the host observes stop. */
    mailbox[SKR_LD_RT_STATE] = SKR_LINUX_DIRECT_RUNTIME_STOP_REQUESTED;
    clean_data_cache((const void *)mailbox,
                     (SKR_LD_RT_REPORT_CRC32C + 1) * sizeof(uint32_t));
    publish_and_clean_stop(mailbox);
}
