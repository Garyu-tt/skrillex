/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "skrillex/block_cache.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const uint32_t accepted_words[SKR_LINUX_DIRECT_REPORT_WORDS] = {
    0x34524b53,0x00000001,0x00000057,0x00000010,0x0000000e,0x00000001,
    0x00000001,0x000001ff,0x000927c0,0x000846c8,0x00000000,0x0000292d,
    0x00000006,0x00000000,0x00000000,0x00000001,0x00000001,0x0000000e,
    0x00000001,0x00000000,0x01000000,0x00000000,0x00000000,0x00000000,
    0x00000000,0x00000000,0x00000000,0x00000000,0x00000000,0x00000000,
    0x04b807f5,0x00000000,0x04ba0d50,0x00000000,0x00000046,0x01c38349,
    0x464c457f,0x464c457f,0x01000000,0x00000000,0xd540850b,0xfbf1beba,
    0x3ded6b29,0x65b9d024,0x9b23fbcb,0x3e90e7dc,0x0845ac7a,0xd86bc861,
    0x1d4f4689,0x3301bd15,0xc214524d,0xab0e44c3,0x3d79cf54,0x9bc0bb14,
    0x711ab222,0x4b548d40,0x01088200,0x00004000,0x01084200,0x00004200,
    0x01000000,0x02084200,0x03be2000,0x04be2000,0x04c00000,0x000000d1,
    0x04c000d1,0x00000000,0x05000000,0x05000000,0x00000000,0x0009f000,
    0x0009f000,0x00100000,0x00100000,0x05000000,0x00070000,0x00071000,
    0x00072000,0x00073000,0x0008f000,0x00090000,0x00091000,0x00000000,
    0x00000000,0x00000000,0x6682f6a2
};

static int write_accepted_report(const char *path) {
    FILE *file = fopen(path, "wb");
    if (!file) return 0;
    int ok = 1;
    for (unsigned word = 0; word < SKR_LINUX_DIRECT_REPORT_WORDS; ++word) {
        const uint32_t value = accepted_words[word];
        const uint8_t bytes[4] = {
            (uint8_t)value, (uint8_t)(value >> 8),
            (uint8_t)(value >> 16), (uint8_t)(value >> 24)
        };
        if (fwrite(bytes, 1, sizeof bytes, file) != sizeof bytes) ok = 0;
    }
    if (fclose(file)) ok = 0;
    return ok;
}

static void refresh_crc(SkrLinuxDirectReport *report) {
    report->words[SKR_LD_R_CRC32C] = skr_linux_direct_report_crc32c(
        report->words, SKR_LINUX_DIRECT_REPORT_CRC_WORD);
}

static void put64(uint32_t *words, unsigned low, uint64_t value) {
    words[low] = (uint32_t)value;
    words[low + 1] = (uint32_t)(value >> 32);
}

static unsigned mismatched_prepare_calls;
static unsigned matched_stop_calls;
static SkrMachineStatus mismatched_prepare(
    void *context, SkrMachine *machine, uint8_t *guest, size_t guest_size) {
    (void)context;
    (void)machine;
    (void)guest;
    (void)guest_size;
    ++mismatched_prepare_calls;
    return SKR_MACHINE_OK;
}

static SkrMachineStatus matched_stop(void *context, unsigned runner_started) {
    (void)context;
    (void)runner_started;
    ++matched_stop_calls;
    return SKR_MACHINE_OK;
}

static SkrMachineStatus unowned_port(
    void *context, uint16_t port, unsigned width, unsigned write,
    uint32_t *value) {
    (void)context;
    (void)port;
    (void)width;
    (void)write;
    (void)value;
    return SKR_MACHINE_UNMAPPED;
}

static void verify_runtime_input_abi(void) {
    enum {
        RUNTIME = 0x40000000,
        KERNEL = 0x40200000,
        INITRAMFS = 0x41300000,
        GUEST = 0x41400000
    };
    uint32_t valid[160] = {0};
    valid[SKR_LD_I_MAGIC] = SKR_LINUX_DIRECT_INPUT_MAGIC;
    valid[SKR_LD_I_ABI_VERSION] = 1;
    valid[SKR_LD_I_WORD_COUNT] = SKR_LINUX_DIRECT_INPUT_WORDS;
    valid[SKR_LD_I_PROFILE] = SKR_LINUX_DIRECT_PROFILE;
    valid[SKR_LD_I_GENERATION] = 1;
    put64(valid, SKR_LD_I_KERNEL_POINTER_LO, KERNEL);
    put64(valid, SKR_LD_I_KERNEL_BYTES_LO, 0x01088200);
    put64(valid, SKR_LD_I_INITRAMFS_POINTER_LO, INITRAMFS);
    put64(valid, SKR_LD_I_INITRAMFS_BYTES_LO, 209);
    put64(valid, SKR_LD_I_GUEST_POINTER_LO, GUEST);
    put64(valid, SKR_LD_I_GUEST_BYTES_LO, SKR_LINUX_DIRECT_GUEST_BYTES);
    const uintptr_t expected_stop = RUNTIME + SKR_LINUX_DIRECT_MAILBOX_OFFSET +
        SKR_LINUX_DIRECT_STOP_WORD * sizeof(uint32_t);
    put64(valid, SKR_LD_I_STOP_POINTER_LO, expected_stop);
    valid[SKR_LD_I_STOP_VALUE] = SKR_LINUX_DIRECT_STOP_VALUE;

    SkrLinuxDirectInputs inputs;
    volatile uint32_t *stop = NULL;
    assert(skr_linux_direct_runtime_decode_inputs(
        RUNTIME, valid, &inputs, &stop));
    assert((uintptr_t)inputs.kernel == KERNEL &&
           inputs.kernel_size == 0x01088200);
    assert((uintptr_t)inputs.initramfs == INITRAMFS &&
           inputs.initramfs_size == 209);
    assert((uintptr_t)inputs.guest == GUEST &&
           inputs.guest_size == SKR_LINUX_DIRECT_GUEST_BYTES);
    assert((uintptr_t)stop == expected_stop);

    uint32_t stop_mailbox[160] = {0};
    stop_mailbox[SKR_LINUX_DIRECT_STOP_WORD - 1] = UINT32_C(0x11223344);
    stop_mailbox[SKR_LINUX_DIRECT_STOP_WORD + 1] = UINT32_C(0x55667788);
    volatile uint32_t *published_stop =
        skr_linux_direct_runtime_write_stop_word(stop_mailbox);
    assert(published_stop == stop_mailbox + SKR_LINUX_DIRECT_STOP_WORD);
    assert(*published_stop == SKR_LINUX_DIRECT_STOP_VALUE);
    assert(stop_mailbox[SKR_LINUX_DIRECT_STOP_WORD - 1] ==
           UINT32_C(0x11223344));
    assert(stop_mailbox[SKR_LINUX_DIRECT_STOP_WORD + 1] ==
           UINT32_C(0x55667788));
    assert(!skr_linux_direct_runtime_write_stop_word(NULL));

    uint32_t rejected[160];
    memcpy(rejected, valid, sizeof rejected);
    put64(rejected, SKR_LD_I_INITRAMFS_POINTER_LO, KERNEL + 0x1000);
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    put64(rejected, SKR_LD_I_STOP_POINTER_LO, expected_stop + 4);
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    rejected[SKR_LD_I_STOP_VALUE] ^= 1;
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    rejected[SKR_LD_I_RESERVED_119] = 1;
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    put64(rejected, SKR_LD_I_GUEST_POINTER_LO, RUNTIME + 0x1000);
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    put64(rejected, SKR_LD_I_GUEST_POINTER_LO, GUEST + 1);
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    put64(rejected, SKR_LD_I_GUEST_BYTES_LO,
          SKR_LINUX_DIRECT_GUEST_BYTES - 1);
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));

    memcpy(rejected, valid, sizeof rejected);
    put64(rejected, SKR_LD_I_GUEST_BYTES_LO,
          SKR_LINUX_DIRECT_GUEST_BYTES + 1);
    assert(!skr_linux_direct_runtime_decode_inputs(
        RUNTIME, rejected, &inputs, &stop));
}

int main(int argc, char **argv) {
    if (argc > 2) {
        fprintf(stderr, "usage: %s [accepted-report.bin]\n", argv[0]);
        return 2;
    }
    verify_runtime_input_abi();

    SkrLinuxDirectReport overlap_report;
    const SkrLinuxDirectInputs overlapping_images = {
        .kernel = (const uint8_t *)(uintptr_t)UINT64_C(0x100000000),
        .kernel_size = 0x01088200,
        .initramfs = (const uint8_t *)(uintptr_t)UINT64_C(0x100001000),
        .initramfs_size = 209,
        .guest = (uint8_t *)(uintptr_t)UINT64_C(0x200000000),
        .guest_size = SKR_LINUX_DIRECT_GUEST_BYTES,
        .generation = 1
    };
    assert(skr_linux_direct_elf4(&overlapping_images, &overlap_report) ==
           SKR_LINUX_DIRECT_INVALID_ARGUMENT);
    assert(skr_linux_direct_report_valid(&overlap_report));
    SkrLinuxDirectInputs undersized_guest = overlapping_images;
    undersized_guest.initramfs =
        (const uint8_t *)(uintptr_t)UINT64_C(0x102000000);
    undersized_guest.guest_size = SKR_LINUX_DIRECT_GUEST_BYTES - 1;
    const SkrLinuxDirectPlatform matched_platform = {
        .prepare = mismatched_prepare,
        .stop = matched_stop
    };
    assert(skr_linux_direct_elf4_platform(
               &undersized_guest, &matched_platform, &overlap_report) ==
           SKR_LINUX_DIRECT_INVALID_ARGUMENT);
    assert(!mismatched_prepare_calls && !matched_stop_calls &&
           skr_linux_direct_report_valid(&overlap_report));
    const SkrLinuxDirectPlatform mismatched_platform = {
        .prepare = mismatched_prepare
    };
    assert(skr_linux_direct_elf4_platform(
               &overlapping_images, &mismatched_platform, &overlap_report) ==
           SKR_LINUX_DIRECT_INVALID_ARGUMENT);
    assert(!mismatched_prepare_calls &&
           skr_linux_direct_report_valid(&overlap_report));
    const SkrLinuxDirectPlatform unowned_port_platform = {
        .port_io = unowned_port
    };
    assert(skr_linux_direct_elf4_platform(
               &overlapping_images, &unowned_port_platform, &overlap_report) ==
           SKR_LINUX_DIRECT_INVALID_ARGUMENT);
    assert(skr_linux_direct_report_valid(&overlap_report));
    /* Numeric words 34333231,38373635 serialize as ASCII "12345678". */
    const uint32_t crc_vector[] = {UINT32_C(0x34333231),
                                   UINT32_C(0x38373635)};
    assert(skr_linux_direct_report_crc32c(crc_vector, 2) ==
           UINT32_C(0x6087809a));
    assert(skr_linux_direct_report_crc32c(NULL, 0) == 0);

    SkrLinuxDirectReport accepted;
    memcpy(accepted.words, accepted_words, sizeof accepted.words);
    assert(skr_linux_direct_report_valid(&accepted));
    assert(skr_linux_direct_report_passed(&accepted));

    SkrLinuxDirectReport stack_ok = accepted;
    assert(skr_linux_direct_runtime_apply_stack_evidence(
               &stack_ok, 1, SKR_LINUX_DIRECT_STACK_USABLE_BYTES) ==
           SKR_LINUX_DIRECT_PASS);
    assert(!memcmp(&stack_ok, &accepted, sizeof accepted));

    SkrLinuxDirectReport guard_rejected = accepted;
    assert(skr_linux_direct_runtime_apply_stack_evidence(
               &guard_rejected, 0, 1) ==
           SKR_LINUX_DIRECT_MACHINE_REJECTED);
    assert(guard_rejected.words[SKR_LD_R_STATUS] ==
           SKR_LINUX_DIRECT_MACHINE_REJECTED);
    assert(guard_rejected.words[SKR_LD_R_STOP_REASON] ==
           SKR_LINUX_DIRECT_STOP_NONE);
    assert(!guard_rejected.words[SKR_LD_R_FLAGS]);
    assert(skr_linux_direct_report_valid(&guard_rejected));
    assert(!skr_linux_direct_report_passed(&guard_rejected));

    SkrLinuxDirectReport high_water_rejected = accepted;
    assert(skr_linux_direct_runtime_apply_stack_evidence(
               &high_water_rejected, 1,
               SKR_LINUX_DIRECT_STACK_USABLE_BYTES + 1) ==
           SKR_LINUX_DIRECT_MACHINE_REJECTED);
    assert(skr_linux_direct_report_valid(&high_water_rejected));
    assert(!skr_linux_direct_report_passed(&high_water_rejected));

    for (unsigned word = 0; word < SKR_LINUX_DIRECT_REPORT_WORDS; ++word) {
        SkrLinuxDirectReport corrupted = accepted;
        corrupted.words[word] ^= UINT32_C(0x00010001);
        assert(!skr_linux_direct_report_valid(&corrupted));
        assert(!skr_linux_direct_report_passed(&corrupted));
    }

    /* Recomputing the CRC cannot bless an invariant change or incoherent
     * mutable evidence. Exercise every payload word independently. */
    for (unsigned word = 0; word < SKR_LINUX_DIRECT_REPORT_CRC_WORD; ++word) {
        SkrLinuxDirectReport forged = accepted;
        if (word == SKR_LD_R_RETIRED_LO)
            forged.words[word] = SKR_LINUX_DIRECT_INSTRUCTION_BUDGET + 1;
        else if (word == SKR_LD_R_RUNNER_CALLS)
            forged.words[word] = 0;
        else
            forged.words[word] ^= 1;
        refresh_crc(&forged);
        assert(!skr_linux_direct_report_passed(&forged));
    }

    SkrBlockCache cache = SKR_BLOCK_CACHE_INITIALIZER;
    assert(skr_block_cache_init(&cache, 0, 1) ==
           SKR_BLOCK_CACHE_INVALID_ARGUMENT);
    assert(skr_block_cache_entry_count(&cache) == 0);
    assert(skr_block_cache_byte_count(&cache) == 0);

    const uint8_t code[] = {
        0x48, 0xc7, 0xc0, 0x2a, 0x00, 0x00, 0x00, 0xc3
    };
    SkrX64RunResult run;
    assert(skr_x64_run_code(code, sizeof code, 0x1000, 0x1000, 8,
                            SKR_X64_RUN_REFERENCE, &run) == SKR_X64_RUN_OK);
    assert(run.machine.registers[0] == 42);
    assert(skr_x64_run_code(code, sizeof code, 0x1000, 0x1000, 8,
                            SKR_X64_RUN_NATIVE, &run) ==
           SKR_X64_RUN_INVALID_ARGUMENT);

    if (argc == 2 && !write_accepted_report(argv[1])) {
        fputs("failed to write canonical accepted report\n", stderr);
        return 1;
    }
    puts("Linux direct report, no-heap cache and reference-only mode: PASS");
    return 0;
}
