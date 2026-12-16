/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the freestanding guest stage with real AArch64 translations in
 * a hosted process. No register, EL3 or board status is synthesized here. */
#include "../tools/exoboot/linux_direct16_session.h"
#include "skrillex/x64_run.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BANKS = 3, BANK = 512 * 1024 * 1024, ALIGN = SKR_LINUX_DIRECT16_ALIGNMENT };

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    uint8_t *staging = aligned_alloc(ALIGN, 3 * ALIGN);
    assert(staging);
    uint8_t *kernel = staging + ALIGN, *initrd = kernel + ALIGN;
    size_t size = fread(kernel, 1, ALIGN, file);
    assert(size == 4096 && !ferror(file) && feof(file));
    fclose(file);
    initrd[0] = 'I';
    SkrLinuxDirect16RamDescriptor banks[BANKS] = {0};
    SkrLinuxDirect16BackingView views[BANKS];
    for (unsigned i = 0; i < BANKS; ++i) {
        uint8_t *data = aligned_alloc(ALIGN, BANK);
        assert(data);
        banks[i].guest_base = (BANK + ALIGN) * (uint64_t)i;
        banks[i].backing_physical = (uintptr_t)data;
        banks[i].bytes = BANK;
        views[i] = (SkrLinuxDirect16BackingView){(uintptr_t)data, data, BANK};
        data[BANK - 1] = 0x4b;
    }
    const SkrLinuxDirect16Inputs source = {
        .kernel = kernel, .kernel_size = size, .kernel_reservation_size = ALIGN,
        .initramfs = initrd, .initramfs_size = 1, .initramfs_reservation_size = ALIGN,
        .ram = banks, .ram_count = BANKS, .lease_generation = 1,
        .generation = SKR_LINUX_DIRECT16_GENERATION, .lease_digest = {0x12345678}
    };
    const uintptr_t base = (uintptr_t)staging;
    uint8_t *mailbox = staging + SKR_LINUX_DIRECT16_MAILBOX_OFFSET;
    memset(mailbox, 0, SKR_LINUX_DIRECT16_MAILBOX_BYTES);
    assert(!skr_linux_direct16_encode_inputs(base, &source, mailbox,
                                            SKR_LINUX_DIRECT16_MAILBOX_BYTES));
    SkrLinuxDirect16Inputs in;
    SkrLinuxDirect16RamDescriptor decoded[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    volatile uint8_t *stop;
    assert(!skr_linux_direct16_decode_inputs(base, mailbox, SKR_LINUX_DIRECT16_MAILBOX_BYTES,
                                            &in, decoded, &stop));
    Console console = {(volatile uint32_t *)mailbox, mailbox + SERIAL_OFFSET};
    volatile uint32_t *m = console.words;
    SkrLinuxDirect16Report report = {0};
    assert(ld16_run_guest(base, &in, views, BANKS - 1, &console, &report) == BAD_INPUT);
    assert(!m[TX_LENGTH] && !m[STATE] && views[0].bytes[BANK - 1] == 0x4b);
    unsigned result = ld16_run_guest(base, &in, views, BANKS, &console, &report);
    printf("stage=%u layout=%u status=%u retired=%u calls=%u serial=%u\n",
           result, m[LAYOUT_STATUS], m[GUEST_STATUS], m[RETIRED], m[CALLS], m[TX_LENGTH]);
    fflush(stdout);
    assert(result == TERMINAL && m[GUEST_STATUS] == SKR_X64_RUN_HALTED);
    assert(m[RETIRED] == 13 && m[CALLS] == 1 && !m[ACCOUNTING] && !m[TX_OVERFLOW]);
    assert(!memcmp(views[1].bytes + 0x1ffc, (uint8_t[8]){0}, 8));
    assert(m[TX_LENGTH] == 2 && !memcmp(console.serial, "cI", 2));
    assert(skr_linux_direct16_report_valid(&report));
    assert(report.words[SKR_LD16_R_INPUT_CRC32C] == in.input_crc32c);
    assert(report.words[SKR_LD16_R_DESCRIPTOR_CRC32C] == in.descriptor_crc32c);
    assert(!m[CURRENT_EL] && !m[SKR_LINUX_DIRECT16_STOP_WORD]);
    for (unsigned i = 0; i < BANKS; ++i) {
        assert(views[i].bytes[BANK - 1] == 0);
        free(views[i].bytes);
    }
    free(staging);
    puts("Hosted LD16 Fixed128 split DS BTS and LOCK BTR, boot handoff, three cleared banks, COM1 cI, HLT PASS");
    return 0;
}
