/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"

#include <stdint.h>

enum {
    EXPECTED_KERNEL_BYTES = 0x01088200,
    EXPECTED_INITRAMFS_BYTES = 209
};

static uint64_t input64(const volatile uint32_t *mailbox, unsigned low) {
    return mailbox[low] | (uint64_t)mailbox[low + 1] << 32;
}

static int span_valid(uint64_t address, uint64_t size) {
    return address && size && address <= UINTPTR_MAX && size <= SIZE_MAX &&
           size - 1 <= UINTPTR_MAX - address;
}

static int spans_overlap(uint64_t a, uint64_t a_size,
                         uint64_t b, uint64_t b_size) {
    return a <= b + b_size - 1 && b <= a + a_size - 1;
}

int skr_linux_direct_runtime_decode_inputs(
    uintptr_t runtime, const volatile uint32_t *mailbox,
    SkrLinuxDirectInputs *inputs, volatile uint32_t **stop) {
    if (!runtime || !mailbox || !inputs || !stop ||
        runtime > UINTPTR_MAX - SKR_LINUX_DIRECT_RUNTIME_BYTES ||
        mailbox[SKR_LD_I_MAGIC] != SKR_LINUX_DIRECT_INPUT_MAGIC ||
        mailbox[SKR_LD_I_ABI_VERSION] != 1 ||
        mailbox[SKR_LD_I_WORD_COUNT] != SKR_LINUX_DIRECT_INPUT_WORDS ||
        mailbox[SKR_LD_I_PROFILE] != SKR_LINUX_DIRECT_PROFILE ||
        mailbox[SKR_LD_I_GENERATION] != 1 ||
        mailbox[SKR_LD_I_FLAGS] != 0 ||
        mailbox[SKR_LD_I_RESERVED_117] != 0 ||
        mailbox[SKR_LD_I_RESERVED_118] != 0 ||
        mailbox[SKR_LD_I_RESERVED_119] != 0)
        return 0;

    const uint64_t kernel = input64(mailbox, SKR_LD_I_KERNEL_POINTER_LO);
    const uint64_t kernel_size = input64(mailbox, SKR_LD_I_KERNEL_BYTES_LO);
    const uint64_t initramfs = input64(mailbox,
                                       SKR_LD_I_INITRAMFS_POINTER_LO);
    const uint64_t initramfs_size = input64(mailbox,
                                            SKR_LD_I_INITRAMFS_BYTES_LO);
    const uint64_t guest = input64(mailbox, SKR_LD_I_GUEST_POINTER_LO);
    const uint64_t guest_size = input64(mailbox, SKR_LD_I_GUEST_BYTES_LO);
    const uint64_t stop_address = input64(mailbox, SKR_LD_I_STOP_POINTER_LO);
    const uintptr_t expected_stop = runtime + SKR_LINUX_DIRECT_MAILBOX_OFFSET +
        SKR_LINUX_DIRECT_STOP_WORD * sizeof(uint32_t);

    if (!span_valid(kernel, kernel_size) ||
        !span_valid(initramfs, initramfs_size) ||
        !span_valid(guest, guest_size) ||
        kernel_size != EXPECTED_KERNEL_BYTES ||
        initramfs_size != EXPECTED_INITRAMFS_BYTES ||
        guest_size != SKR_LINUX_DIRECT_GUEST_BYTES || (guest & 0xfff) ||
        stop_address != expected_stop ||
        mailbox[SKR_LD_I_STOP_VALUE] != SKR_LINUX_DIRECT_STOP_VALUE ||
        spans_overlap(kernel, kernel_size, runtime,
                      SKR_LINUX_DIRECT_RUNTIME_BYTES) ||
        spans_overlap(initramfs, initramfs_size, runtime,
                      SKR_LINUX_DIRECT_RUNTIME_BYTES) ||
        spans_overlap(guest, guest_size, runtime,
                      SKR_LINUX_DIRECT_RUNTIME_BYTES) ||
        spans_overlap(kernel, kernel_size, initramfs, initramfs_size) ||
        spans_overlap(guest, guest_size, kernel, kernel_size) ||
        spans_overlap(guest, guest_size, initramfs, initramfs_size))
        return 0;

    *inputs = (SkrLinuxDirectInputs) {
        .kernel = (const uint8_t *)(uintptr_t)kernel,
        .kernel_size = (size_t)kernel_size,
        .initramfs = (const uint8_t *)(uintptr_t)initramfs,
        .initramfs_size = (size_t)initramfs_size,
        .guest = (uint8_t *)(uintptr_t)guest,
        .guest_size = (size_t)guest_size,
        .generation = mailbox[SKR_LD_I_GENERATION]
    };
    *stop = (volatile uint32_t *)expected_stop;
    return 1;
}

volatile uint32_t *skr_linux_direct_runtime_write_stop_word(
    volatile uint32_t *mailbox) {
    if (!mailbox) return NULL;
    volatile uint32_t *stop = mailbox + SKR_LINUX_DIRECT_STOP_WORD;
    *stop = SKR_LINUX_DIRECT_STOP_VALUE;
    return stop;
}

SkrLinuxDirectStatus skr_linux_direct_runtime_apply_stack_evidence(
    SkrLinuxDirectReport *report, int guard_ok, size_t high_water) {
    if (!report) return SKR_LINUX_DIRECT_INVALID_ARGUMENT;
    if (!guard_ok || high_water > SKR_LINUX_DIRECT_STACK_USABLE_BYTES) {
        report->words[SKR_LD_R_STATUS] = SKR_LINUX_DIRECT_MACHINE_REJECTED;
        report->words[SKR_LD_R_STOP_REASON] = SKR_LINUX_DIRECT_STOP_NONE;
        report->words[SKR_LD_R_FLAGS] = 0;
        report->words[SKR_LD_R_CRC32C] = skr_linux_direct_report_crc32c(
            report->words, SKR_LINUX_DIRECT_REPORT_CRC_WORD);
    }
    return (SkrLinuxDirectStatus)report->words[SKR_LD_R_STATUS];
}
