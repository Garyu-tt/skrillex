/* SPDX-License-Identifier: GPL-3.0-or-later */
/* QEMU virt test addresses only. No device ownership or physical lease. */
#include "../tools/exoboot/linux_direct16_completion.h"
#include "../tools/exoboot/linux_direct16_virt.h"
#include <errno.h>
#include <stdlib.h>
#include "skrillex/x64_run.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES];

static uint32_t word(unsigned n) {
    return skr_linux_direct16_load_le32(mailbox + 4 * n);
}

static int prepare(void) {
    const SkrLinuxDirect16RamDescriptor banks[] = {
        {.guest_base=0,          .backing_physical=0x80000000, .bytes=0x20000000},
        {.guest_base=0x20200000, .backing_physical=0xc0000000, .bytes=0x20000000},
        {.guest_base=0x40400000, .backing_physical=0xe0000000, .bytes=0x20000000},
    };
    struct stat kernel, initrd;
    uint8_t lease[32];
    if (stat("kernel", &kernel) || stat("initrd", &initrd) ||
        fread(lease, 1, sizeof lease, stdin) != sizeof lease) return 1;
    SkrLinuxDirect16Inputs inputs = {
        .kernel = (const uint8_t *)(uintptr_t)0xb4000000,
        .kernel_size = (size_t)kernel.st_size,
        .kernel_reservation_size = 0x02000000,
        .initramfs = (const uint8_t *)(uintptr_t)0xb6000000,
        .initramfs_size = (size_t)initrd.st_size,
        .initramfs_reservation_size = 0x00200000,
        .ram = banks, .ram_count = sizeof banks / sizeof *banks,
        .lease_generation = 1, .generation = SKR_LINUX_DIRECT16_GENERATION
    };
    for (unsigned i = 0; i < 8; ++i)
        inputs.lease_digest[i] = skr_linux_direct16_load_le32(lease + i * 4);
    SkrLinuxDirect16Status status = skr_linux_direct16_encode_inputs(
        0xb0200000, &inputs, mailbox, sizeof mailbox);
    if (status != SKR_LINUX_DIRECT16_OK) {
        fprintf(stderr, "LD16 virt input refused (%d)\n", status);
        return 1;
    }
    return fwrite(mailbox, 1, sizeof mailbox, stdout) != sizeof mailbox;
}

int main(int argc, char **argv) {
    if (argc == 1) return prepare();
    if (argc != 3 || strcmp(argv[1], "verify")) return 1;
    char *end;
    errno = 0;
    const uint64_t ttbr0 = strtoull(argv[2], &end, 0);
    uint8_t original[sizeof mailbox];
    if (errno || end == argv[2] || *end ||
        fread(original, 1, sizeof original, stdin) != sizeof original ||
        fread(mailbox, 1, sizeof mailbox, stdin) != sizeof mailbox ||
        fgetc(stdin) != EOF || ferror(stdin)) return 1;
    SkrLinuxDirect16Inputs inputs;
    SkrLinuxDirect16RamDescriptor banks[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    SkrLinuxDirectCacheMmuSpan spans[LD16_VIRT_SPANS];
    volatile uint8_t *stop = NULL;
    int issued = skr_linux_direct16_decode_inputs(SKR_LD_CACHE_MMU_PROFILE14_RUNTIME,
        original, sizeof original, &inputs, banks, &stop) == SKR_LINUX_DIRECT16_OK &&
        ld16_virt_spans(SKR_LD_CACHE_MMU_PROFILE14_RUNTIME, &inputs, spans);
    SkrLinuxDirect16Report report;
    int valid = skr_linux_direct16_report_decode(mailbox, sizeof mailbox,
                                                 &report) == SKR_LINUX_DIRECT16_OK;
    int bound = valid && issued &&
        !memcmp(original + 4 * SKR_LINUX_DIRECT16_INPUT_WORD,
                mailbox + 4 * SKR_LINUX_DIRECT16_INPUT_WORD,
                4 * (SKR_LINUX_DIRECT16_TELEMETRY_WORD - SKR_LINUX_DIRECT16_INPUT_WORD)) &&
        word(SKR_LD16_R_DESCRIPTOR_COUNT) == word(SKR_LD16_I_DESCRIPTOR_COUNT) &&
        word(SKR_LD16_R_DESCRIPTOR_CRC32C) == word(SKR_LD16_I_DESCRIPTOR_CRC32C) &&
        word(SKR_LD16_R_INPUT_CRC32C) == word(SKR_LD16_I_INPUT_CRC32C) &&
        !memcmp(mailbox + SKR_LD16_R_LEASE_GENERATION_LO * 4,
                mailbox + SKR_LD16_I_LEASE_GENERATION_LO * 4, 2 * 4 + 32);
    int complete = bound && ld16_completion_valid(&inputs, &report, mailbox, sizeof mailbox, ttbr0);
    printf("{\"report_valid\":%d,\"report_bound\":%d,\"a57_complete\":%d,"
           "\"halted\":%d,\"serial_crc_valid\":%d}\n",
           valid, bound, complete, word(347) == SKR_X64_RUN_HALTED,
           word(357) == skr_linux_direct16_crc32c(mailbox + 0x600, 0xa00));
    return 0;
}
