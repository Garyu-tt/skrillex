/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic interop fixture. No platform, CPU execution or physical memory. */
#include "../tools/exoboot/linux_direct16_completion.h"
#include "../tools/exoboot/linux_direct16_lease_wire.h"
#include "linux_direct16_lease_fixture.h"
#include "skrillex/linux_direct16_report.h"

#include <assert.h>
#include <stdio.h>
#if defined(_WIN32) && !defined(__CYGWIN__)
#include <fcntl.h>
#include <io.h>
#endif

#ifdef NDEBUG
#error Assertions are required for the completion regression
#endif

#define RUNTIME UINT64_C(0xb0200000)
#define TABLE_BASE UINT64_C(0xb0229000)
#define LENGTH UINT64_C(0x60000000)
static uint8_t page[SKR_LINUX_DIRECT16_MAILBOX_BYTES];
static SkrLinuxDirect16RamDescriptor decoded[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
static SkrLinuxDirect16Inputs in;
static SkrLinuxDirect16Report report;

static void put(uint8_t *snapshot, unsigned index, uint32_t value) {
    skr_linux_direct16_store_le32(snapshot + index * 4, value);
}

static int valid(const uint8_t *snapshot, uint64_t ttbr0) {
    SkrLinuxDirect16Report observed;
    /* All negative report cases below must still pass the generic codec. */
    assert(skr_linux_direct16_report_decode(snapshot, sizeof page, &observed) ==
           SKR_LINUX_DIRECT16_OK);
    return ld16_completion_valid(&in, &observed, snapshot, sizeof page, ttbr0);
}

static SkrLinuxDirect16Inputs test_inputs(const SkrLinuxDirect16RamDescriptor *ram, size_t count) {
    /* The single-bank inputs match linux_direct16_abi_map_regression.c. */
    SkrLinuxDirect16Inputs vector = {
        .generation = SKR_LINUX_DIRECT16_GENERATION,
        .lease_generation = UINT64_C(0x100000011),
        .kernel = (const uint8_t *)(uintptr_t)0xb4000000,
        .kernel_size = 15128968, .kernel_reservation_size = 0x2000000,
        .initramfs = (const uint8_t *)(uintptr_t)0xb6000000,
        .initramfs_size = 209, .initramfs_reservation_size = 0x200000,
        .ram = ram, .ram_count = count
    };
    for (unsigned i = 0; i < 8; ++i)
        vector.lease_digest[i] = 0x04030201u + i * 0x04040404u;
    return vector;
}

static int fixture(const SkrLinuxDirect16RamDescriptor *ram, size_t count,
                   uint32_t guest_end, uint32_t tcr, const Ld16BoardLease *lease) {
    const SkrLinuxDirect16Inputs vector = test_inputs(ram, count);
    /* Decode the peer's actual request. The independent vector also binds the
     * initial zero state outside the request, including the stop word. */
    uint8_t expected[sizeof page] = {0};
    assert(!skr_linux_direct16_encode_inputs(RUNTIME, &vector, expected, sizeof expected));
    if (!lease) memcpy(page, expected, sizeof page);
    volatile uint8_t *stop = NULL;
    if (skr_linux_direct16_decode_inputs(RUNTIME, page, sizeof page, &in, decoded, &stop))
        return 0;
    if (lease) {
        SkrLinuxDirectCacheMmuSpan spans[SKR_LD16_MMU_MAX_SPANS];
        const size_t n = ld16_decoded_spans(RUNTIME, &in, spans, SKR_LD16_MMU_MAX_SPANS);
        if (!ld16_lease_matches(lease, &in, spans, n)) return 0;
    }
    if (memcmp(page, expected, sizeof page)) return 0;
    SkrLinuxDirect16Layout layout = {
        .ram_count = in.ram_count, .total_usable_bytes = LENGTH, .guest_end = guest_end,
        .boot_required_end = 0x04c00000, .initrd_address = guest_end - 4096,
        .initrd_size = in.initramfs_size, .e820_count = 2 * in.ram_count + 1, .installer_capable = 1
    };
    memcpy(layout.ram, decoded, in.ram_count * sizeof *decoded);
    assert(skr_linux_direct16_report_init(&report, &in, &layout, SKR_LINUX_DIRECT16_OK));
    assert(!skr_linux_direct16_report_encode(&report, page, sizeof page));
    assert(skr_linux_direct16_report_valid(&report) && !valid(page, TABLE_BASE));

    uint32_t *r = report.words;
    r[SKR_LD16_R_RUNTIME_STATUS] = TERMINAL;
    r[SKR_LD16_R_MMFR0_LO] = 2;
    r[SKR_LD16_R_PARANGE] = 2;
    r[SKR_LD16_R_TCR_LO] = tcr;
    r[SKR_LD16_R_TTBR0_LO] = TABLE_BASE;
    r[SKR_LD16_R_MAIR_LO] = 0x44ff;
    r[SKR_LD16_R_SCTLR_LO] = 0x30c51835;
    r[SKR_LD16_R_STACK_LEASE] = 0xf0000;
    r[SKR_LD16_R_STACK_USABLE] = 0xef000;
    r[SKR_LD16_R_STACK_HIGH_WATER] = 0x12000;
    r[SKR_LD16_R_STACK_GUARD_OK] = 1;
    assert(!skr_linux_direct16_report_finalize(&report));
    assert(!skr_linux_direct16_report_encode(&report, page, sizeof page));
    put(page, STATE, TERMINAL);
    put(page, CURRENT_EL, 12);
    put(page, GUEST_STATUS, SKR_X64_RUN_HALTED);
    put(page, RETIRED, 13);
    put(page, CALLS, 1);
    put(page, RIP, 0x01000240);
    put(page, OPCODE, 0xf4);
    put(page, TX_LENGTH, 2);
    memcpy(page + SERIAL_OFFSET, "cI", 2);
    put(page, TX_CRC, skr_linux_direct16_crc32c(page + SERIAL_OFFSET, RING));
    put(page, STACK_USED, 0x12000);
    put(page, GUARD_OK, 1);
    put(page, MIDR, 0x411fd071);
    put(page, CPUECTLR, 0x40);
    assert(skr_linux_direct16_write_stop_word(page, sizeof page) == stop);
    assert(valid(page, TABLE_BASE));
    return 1;
}

static void mutate_report(unsigned index, uint32_t value) {
    uint8_t changed[sizeof page];
    memcpy(changed, page, sizeof page);
    SkrLinuxDirect16Report bad = report;
    assert(bad.words[index] != value);
    bad.words[index] = value;
    assert(!skr_linux_direct16_report_finalize(&bad));
    assert(!skr_linux_direct16_report_encode(&bad, changed, sizeof changed));
    assert(!valid(changed, TABLE_BASE));
}

static void check_refusals(void) {
    assert(!valid(page, TABLE_BASE + 4096));
    assert(!ld16_completion_valid(NULL, &report, page, sizeof page, TABLE_BASE));
    assert(!ld16_completion_valid(&in, NULL, page, sizeof page, TABLE_BASE));
    assert(!ld16_completion_valid(&in, &report, NULL, sizeof page, TABLE_BASE));
    assert(!ld16_completion_valid(&in, &report, page, sizeof page - 1, TABLE_BASE));
    assert(!ld16_completion_valid(&in, &report, page, sizeof page + 1, TABLE_BASE));
    const unsigned fields[] = {
        SKR_LD16_R_STATUS, SKR_LD16_R_RUNTIME_STATUS, SKR_LD16_R_DESCRIPTOR_CRC32C,
        SKR_LD16_R_INPUT_CRC32C, SKR_LD16_R_LEASE_GENERATION_HI, SKR_LD16_R_LEASE_DIGEST + 7,
        SKR_LD16_R_STORAGE_GENERATION_LO, SKR_LD16_R_STORAGE_STATUS,
        SKR_LD16_R_INITRD_BYTES, SKR_LD16_R_E820_COUNT, SKR_LD16_R_PARANGE,
        SKR_LD16_R_MMFR0_LO, SKR_LD16_R_TCR_HI, SKR_LD16_R_TTBR0_HI,
        SKR_LD16_R_MAIR_LO, SKR_LD16_R_MAIR_HI, SKR_LD16_R_SCTLR_LO, SKR_LD16_R_SCTLR_HI,
        SKR_LD16_R_STACK_LEASE, SKR_LD16_R_STACK_USABLE, SKR_LD16_R_STACK_HIGH_WATER,
        SKR_LD16_R_STACK_GUARD_OK, SKR_LD16_R_ALLOCATION_CALLS,
        SKR_LD16_R_MAXIMUM_PHYSICAL_END_HI
    };
    for (size_t i = 0; i < sizeof fields / sizeof *fields; ++i)
        mutate_report(fields[i], report.words[fields[i]] ^ 1u);
    mutate_report(SKR_LD16_R_DESCRIPTOR_COUNT, 2);
    mutate_report(SKR_LD16_R_FLAGS, report.words[SKR_LD16_R_FLAGS] |
                                  SKR_LINUX_DIRECT16_REPORT_F_REFERENCE_ONLY);
    mutate_report(SKR_LD16_R_GUEST_END_LO, 0x60200000);
    mutate_report(SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO, 0x60200000);
    mutate_report(SKR_LD16_R_MMFR0_LO, 0xf0000002);
    mutate_report(SKR_LD16_R_TCR_LO, 0x80803519);
    mutate_report(SKR_LD16_R_TCR_LO, 0x80823519);
    mutate_report(SKR_LD16_R_TTBR0_LO, TABLE_BASE + 4096);

    const unsigned snapshot_fields[] = {
        SKR_LD16_I_LEASE_DIGEST, SKR_LINUX_DIRECT16_DESCRIPTOR_WORD + 3,
        STATE, CURRENT_EL, 338, 339, 344, MMU_STATUS, LAYOUT_STATUS, GUEST_STATUS,
        RETIRED, CALLS, ACCOUNTING, MIDR, CPUECTLR, GUARD_OK, STACK_USED,
        TX_CRC, TX_OVERFLOW, SKR_LINUX_DIRECT16_STOP_WORD, SERIAL_OFFSET / 4
    };
    uint8_t changed[sizeof page];
    for (size_t i = 0; i < sizeof snapshot_fields / sizeof *snapshot_fields; ++i) {
        memcpy(changed, page, sizeof page);
        put(changed, snapshot_fields[i], ld16_snapshot_word(page, snapshot_fields[i]) ? 0 : 1);
        assert(!valid(changed, TABLE_BASE));
    }
    memcpy(changed, page, sizeof page);
    put(changed, TX_LENGTH, 1);
    assert(!valid(changed, TABLE_BASE));
    /* A wrapped ring is not a complete serial transcript. */
    put(changed, TX_LENGTH, RING + 2);
    assert(valid(changed, TABLE_BASE));
    const uint32_t invalid_tables[] = {0xb0201000, 0xb0202000, TABLE_BASE + 1, 0xb02fb000};
    for (size_t i = 0; i < sizeof invalid_tables / sizeof *invalid_tables; ++i) {
        SkrLinuxDirect16Report bad = report;
        bad.words[SKR_LD16_R_TTBR0_LO] = invalid_tables[i];
        assert(!skr_linux_direct16_report_finalize(&bad));
        assert(!skr_linux_direct16_report_encode(&bad, changed, sizeof changed));
        assert(!valid(changed, invalid_tables[i]));
    }
    assert(valid(page, TABLE_BASE));
}

/* Test-side expectation for sixteen 96 MiB banks with 2 MiB gaps. Never
 * infer the expected bank count, placement or order from the input page. */
static int fragmented_fixture(const Ld16BoardLease *observed) {
    Ld16BoardLease lease = ld16_test_lease;
    SkrLinuxDirect16RamDescriptor banks[16];
    lease.span_count = LD16_FIXED_SPANS + 16;
    for (size_t i = 0; i < 16; ++i) {
        const uint64_t guest = i * UINT64_C(0x06200000);
        const uint64_t physical = UINT64_C(0x100400000) + guest;
        banks[i] = (SkrLinuxDirect16RamDescriptor){guest, physical, 0x06000000, 0, 0};
        lease.guest_base[i] = guest;
        lease.spans[LD16_FIXED_SPANS + i] =
            (SkrLinuxDirectCacheMmuSpan){physical, 0x06000000, 0};
    }
    if (observed) {
        const SkrLinuxDirect16Inputs expected = test_inputs(banks, 16);
        return ld16_lease_matches(observed, &expected, lease.spans, lease.span_count) &&
               !memcmp(observed->manifest.kernel, lease.manifest.kernel, 32) &&
               !memcmp(observed->manifest.initramfs, lease.manifest.initramfs, 32);
    }
    return fixture(banks, 16, 0x61e00000, 0x80813519, &lease);
}

int main(int argc, char **argv) {
    const SkrLinuxDirect16RamDescriptor bank = {0, UINT64_C(0x100000000), LENGTH, 0, 0};
    const int fragmented = argc == 2 && !strcmp(argv[1], "--transaction-fragmented");
    const int transaction = fragmented || (argc == 2 && !strcmp(argv[1], "--transaction"));
    const int check_lease = argc == 2 && !strcmp(argv[1], "--check-lease");
#if defined(_WIN32) && !defined(__CYGWIN__)
    if ((transaction || check_lease) && _setmode(_fileno(stdin), _O_BINARY) == -1) return 2;
    if (transaction && _setmode(_fileno(stdout), _O_BINARY) == -1) return 2;
#endif
    if (check_lease) {
        uint8_t pair[LD16_LEASE_PAIR_BYTES];
        Ld16BoardLease lease;
        if (fread(pair, 1, sizeof pair, stdin) != sizeof pair ||
            fgetc(stdin) != EOF || ferror(stdin)) return 2;
        return !(ld16_lease_decode_pair(pair, sizeof pair, ld16_test_lease.generation,
                                      ld16_test_lease.digest, &lease) && fragmented_fixture(&lease));
    }
    if (transaction && (fread(page, 1, sizeof page, stdin) != sizeof page ||
                        fgetc(stdin) != EOF || ferror(stdin))) return 2;
    const int ok = fragmented ? fragmented_fixture(NULL) :
        fixture(&bank, 1, LENGTH, 0x80813519, transaction ? &ld16_test_lease : NULL);
    if (!ok) {
        fputs("Expected a fresh ABI2 high-bank test request\n", stderr);
        return 1;
    }
    if (transaction || (argc == 2 && !strcmp(argv[1], "--emit")))
        return fwrite(page, 1, sizeof page, stdout) != sizeof page || fflush(stdout) != 0;
    if (argc != 1 && (argc != 2 || strcmp(argv[1], "--emit-virt"))) return 2;
    check_refusals();
    const SkrLinuxDirect16RamDescriptor low[] = {
        {0,          0x80000000, 0x20000000, 0, 0},
        {0x20200000, 0xc0000000, 0x20000000, 0, 0},
        {0x40400000, 0xe0000000, 0x20000000, 0, 0}
    };
    assert(fixture(low, 3, 0x60400000, 0x80803519, NULL));
    if (argc == 2)
        return fwrite(page, 1, sizeof page, stdout) != sizeof page || fflush(stdout) != 0;
    mutate_report(SKR_LD16_R_TOTAL_USABLE_LO, 0x60200000);
    mutate_report(SKR_LD16_R_INITRD_ADDRESS, 0x20000000);
    mutate_report(SKR_LD16_R_BOOT_REQUIRED_END_LO, 0x20200000);
    puts("LD16 synthetic A57 completion, lease, EL3 register binding and COM1: PASS");
    return 0;
}
