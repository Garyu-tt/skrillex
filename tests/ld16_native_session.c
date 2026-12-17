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

#ifdef SKR_LINUX_DIRECT16_STORAGE
#include "ld16_storage_peer.h"
#endif

int main(int argc, char **argv) {
#ifdef SKR_LINUX_DIRECT16_STORAGE
    const int high = 0;
    const int segmented = argc == 4 && !strcmp(argv[3], "--segmented");
    assert(argc == 3 || segmented);
    char *end;
    const uint64_t iso = strtoull(argv[2], &end, 10);
    assert(*argv[2] && !*end);
    const uint64_t generation = UINT64_C(0x100000011) + !iso;
    uint8_t *service = aligned_alloc(ALIGN, ALIGN);
    assert(service);
    SkrLd16Storage storage = {0};
    const uint64_t raw_bytes = segmented ? UINT64_C(16) << 30 : 4096;
    assert(skr_ld16_storage_init(&storage, generation, raw_bytes, !!iso, iso,
            service + 0x10000, service + 0x20000, SKR_LD16_BOUNCE_BYTES, exchange, NULL));
#else
    const int high = argc == 3 && !strcmp(argv[2], "--high-bank");
    assert(argc == 2 || high);
#endif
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
    /* Hosted backing is separate from ABI2 physical metadata. Exercise the
     * full-width single-bank layout without mapping any device addresses. */
    const unsigned count = high ? 1u : BANKS;
    const size_t bytes = high ? SKR_LINUX_DIRECT16_INSTALLER_BYTES : BANK;
    for (unsigned i = 0; i < count; ++i) {
        uint8_t *data = aligned_alloc(ALIGN, bytes);
        assert(data);
        banks[i].guest_base = (BANK + ALIGN) * (uint64_t)i;
        banks[i].backing_physical = high ? UINT64_C(0x100000000) : (uintptr_t)data;
        banks[i].bytes = bytes;
        views[i] = (SkrLinuxDirect16BackingView){banks[i].backing_physical, data, bytes};
        data[bytes - 1] = 0x4b;
    }
    const SkrLinuxDirect16Inputs source = {
        .kernel = kernel, .kernel_size = size, .kernel_reservation_size = ALIGN,
        .initramfs = initrd, .initramfs_size = 1, .initramfs_reservation_size = ALIGN,
#ifdef SKR_LINUX_DIRECT16_STORAGE
        .storage_service = service, .storage_service_reservation_size = ALIGN,
        .storage_generation = generation,
#endif
        .ram = banks, .ram_count = count, .lease_generation = 1,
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
    assert(ld16_run_guest(base, &in, views, count - 1, &console, &report) == BAD_INPUT);
    assert(!m[TX_LENGTH] && !m[STATE] && views[0].bytes[bytes - 1] == 0x4b);
#ifdef SKR_LINUX_DIRECT16_STORAGE
    assert(ld16_run_guest(base, &in, views, BANKS, &console, &report) == BAD_INPUT);
    ++storage.generation;
    assert(ld16_run_guest_storage(base, &in, views, BANKS, &console, &report, &storage) == BAD_INPUT);
    --storage.generation;
    uint8_t *saved = storage.bounce[1];
    storage.bounce[1] = kernel;
    assert(ld16_run_guest_storage(base, &in, views, BANKS, &console, &report, &storage) == BAD_INPUT);
    storage.bounce[1] = service + ALIGN - SKR_LD16_BOUNCE_BYTES + 1;
    assert(ld16_run_guest_storage(base, &in, views, BANKS, &console, &report, &storage) == BAD_INPUT);
    storage.bounce[1] = storage.bounce[0] + 1;
    assert(ld16_run_guest_storage(base, &in, views, BANKS, &console, &report, &storage) == BAD_INPUT);
    storage.bounce[1] = saved;
    ++storage.sequence;
    assert(ld16_run_guest_storage(base, &in, views, BANKS, &console, &report, &storage) == BAD_INPUT);
    --storage.sequence;
    assert(!storage.sequence && !m[STATE] && views[0].bytes[BANK - 1] == 0x4b);
    unsigned result = ld16_run_guest_storage(base, &in, views, BANKS, &console, &report, &storage);
#else
    if (high) {
        assert(in.ram_count == 1 && decoded[0].backing_physical == UINT64_C(0x100000000));
        SkrLinuxDirect16BackingView truncated = views[0];
        truncated.backing_physical = (uint32_t)truncated.backing_physical;
        assert(ld16_run_guest(base, &in, &truncated, 1, &console, &report) == BAD_LAYOUT);
        assert(!m[TX_LENGTH] && !m[STATE] && views[0].bytes[bytes - 1] == 0x4b);
    }
    unsigned result = ld16_run_guest(base, &in, views, count, &console, &report);
#endif
    fprintf(stderr, "stage=%u layout=%u status=%u retired=%u calls=%u serial=%u\n",
           result, m[LAYOUT_STATUS], m[GUEST_STATUS], m[RETIRED], m[CALLS], m[TX_LENGTH]);
    fflush(stderr);
    assert(result == TERMINAL && m[GUEST_STATUS] == SKR_X64_RUN_HALTED);
    assert(!m[ACCOUNTING] && !m[TX_OVERFLOW]);
#ifdef SKR_LINUX_DIRECT16_STORAGE
    assert(!storage.quarantined && storage.sequence == (iso ? 3u : 1u));
    const size_t payload = segmented ? 2048 : 512;
    assert(m[TX_LENGTH] == (iso ? 14u : 5u + payload) + (segmented ? 1u : 0u));
    assert(report.words[SKR_LD16_R_STORAGE_GENERATION_LO] == (uint32_t)generation);
    assert(report.words[SKR_LD16_R_STORAGE_GENERATION_HI] == (uint32_t)(generation >> 32));
    fprintf(stderr, "COM1=");
    for (unsigned i = 0; i < m[TX_LENGTH]; ++i)
        fprintf(stderr, "%02x", console.serial[i]);
    fputc('\n', stderr);
    free(service);
#else
    assert(m[RETIRED] == 13 && m[CALLS] == 1);
    assert(!memcmp(high ? views[0].bytes + 0x20201ffc : views[1].bytes + 0x1ffc,
                   (uint8_t[8]){0}, 8));
    assert(m[TX_LENGTH] == 2 && !memcmp(console.serial, "cI", 2));
#endif
    assert(skr_linux_direct16_report_valid(&report));
    assert(report.words[SKR_LD16_R_INPUT_CRC32C] == in.input_crc32c);
    assert(report.words[SKR_LD16_R_DESCRIPTOR_CRC32C] == in.descriptor_crc32c);
    assert(!m[CURRENT_EL] && !m[SKR_LINUX_DIRECT16_STOP_WORD]);
    assert(report.words[SKR_LD16_R_DESCRIPTOR_COUNT] == count);
    assert(report.words[SKR_LD16_R_TOTAL_USABLE_LO] == SKR_LINUX_DIRECT16_INSTALLER_BYTES);
    for (unsigned i = 0; i < count; ++i) {
        assert(views[i].bytes[bytes - 1] == 0);
        free(views[i].bytes);
    }
    free(staging);
#ifndef SKR_LINUX_DIRECT16_STORAGE
    puts(high ? "Hosted LD16 Fixed128 1536 MiB at 4 GiB, truncation refused before clear, COM1 cI, HLT PASS" :
                "Hosted LD16 Fixed128 split DS BTS and LOCK BTR, boot handoff, three cleared banks, COM1 cI, HLT PASS");
#endif
    return 0;
}
