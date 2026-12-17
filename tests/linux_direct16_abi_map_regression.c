/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent wire-format interoperability vector. No guest memory access. */
#include "../tools/exoboot/linux_direct16_virt.h"
#include "../tools/exoboot/linux_direct16_receiver.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RUNTIME UINT64_C(0xb0200000)
#define TABLE_BASE (RUNTIME + 0x8000)
#define HIGH UINT64_C(0x100000000)
#define LENGTH UINT64_C(0x60000000)

static SkrLinuxDirectCacheMmuTables tables;
static uint8_t page[SKR_LINUX_DIRECT16_MAILBOX_BYTES];

/* Compare pure data against an independently spelled-out test vector. No
 * platform owner is implemented or linked, and no physical view is built. */
static void check_binding(const SkrLinuxDirect16Inputs *in,
                          const SkrLinuxDirectCacheMmuSpan *spans, size_t count) {
    const Ld16BoardLease expected = {
        .generation = UINT64_C(0x100000011),
        .digest = {0x04030201,0x08070605,0x0c0b0a09,0x100f0e0d,
                   0x14131211,0x18171615,0x1c1b1a19,0x201f1e1d},
        .kernel_size = 15128968, .initramfs_size = 209,
        .manifest = {.kernel = {1}, .initramfs = {2}},
        .span_count = 5,
        .spans = {{RUNTIME,0x200000,1}, {0xb0400000,0x800000,1},
                  {0xb4000000,0x2000000,0}, {0xb6000000,0x200000,0},
                  {HIGH,LENGTH,0}}
    };
    assert(ld16_lease_matches(&expected, in, spans, count));
    assert(!ld16_lease_matches(NULL, in, spans, count));
    assert(!ld16_lease_matches(&expected, in, spans, count - 1));
    assert(!ld16_lease_matches(&expected, in, spans, SIZE_MAX));
    Ld16BoardLease copy;
#define REJECT(change) do { \
        copy = expected; \
        change; \
        assert(!ld16_lease_matches(&copy, in, spans, count)); \
    } while (0)
    REJECT(copy.generation ^= HIGH);
    REJECT(copy.span_count--);
    REJECT(copy.kernel_size--);
    REJECT(copy.initramfs_size++);
    REJECT(copy.manifest.kernel[0] = 0);
    REJECT(copy.manifest.initramfs[0] = 0);
    REJECT(copy.guest_base[0] = 0x200000);
    for (size_t i = 0; i < 8; ++i)
        REJECT(copy.digest[i] ^= 1);
    for (size_t i = 0; i < count; ++i) {
        REJECT(copy.spans[i].address ^= HIGH);
        REJECT(copy.spans[i].size--);
        REJECT(copy.spans[i].executable ^= 1);
    }
#undef REJECT
    puts("LD16 independent lease binding: generation, digest, assets, full reservations and permissions PASS");
}

int main(int argc, char **argv) {
    const SkrLinuxDirect16RamDescriptor bank = {0, HIGH, LENGTH, 0, 0};
    SkrLinuxDirect16Inputs vector = {
        .generation = SKR_LINUX_DIRECT16_GENERATION,
        .lease_generation = UINT64_C(0x100000011),
        .kernel = (const uint8_t *)(uintptr_t)0xb4000000,
        .kernel_size = 15128968, .kernel_reservation_size = 0x2000000,
        .initramfs = (const uint8_t *)(uintptr_t)0xb6000000,
        .initramfs_size = 209, .initramfs_reservation_size = 0x200000,
        .ram = &bank, .ram_count = 1
    };
    for (unsigned i = 0; i < 8; ++i)
        vector.lease_digest[i] = 0x04030201u + i * 0x04040404u;
    assert(skr_linux_direct16_encode_inputs(RUNTIME, &vector, page, sizeof page) ==
           SKR_LINUX_DIRECT16_OK);
    uint8_t saved[sizeof page];
    memcpy(saved, page, sizeof saved);
    if (argc != 1) {
        if (argc != 2 || strcmp(argv[1], "--compare") ||
            fread(page, 1, sizeof page, stdin) != sizeof page ||
            fgetc(stdin) != EOF || ferror(stdin)) return 2;
        if (memcmp(saved, page, sizeof saved)) {
            fputs("ABI2 producer does not match the high bank vector\n", stderr);
            return 1;
        }
    }

    SkrLinuxDirect16Inputs in;
    SkrLinuxDirect16RamDescriptor banks[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    volatile uint8_t *stop = NULL;
    assert(skr_linux_direct16_decode_inputs(RUNTIME, page, sizeof page - 1,
           &in, banks, &stop) == SKR_LINUX_DIRECT16_INVALID_ARGUMENT);
    const unsigned fields[] = {SKR_LD16_I_LEASE_DIGEST, SKR_LINUX_DIRECT16_DESCRIPTOR_WORD + 3};
    for (unsigned i = 0; i < 2; ++i) {
        page[fields[i] * 4] ^= 1;
        assert(skr_linux_direct16_decode_inputs(RUNTIME, page, sizeof page,
               &in, banks, &stop) == SKR_LINUX_DIRECT16_CRC_MISMATCH && !stop);
        page[fields[i] * 4] ^= 1;
    }
    assert(skr_linux_direct16_decode_inputs(RUNTIME, page, sizeof page,
           &in, banks, &stop) == SKR_LINUX_DIRECT16_OK);
    assert(stop == page + 4 * SKR_LINUX_DIRECT16_STOP_WORD);
    assert(in.lease_generation == vector.lease_generation &&
           !memcmp(in.lease_digest, vector.lease_digest, sizeof in.lease_digest));

    SkrLinuxDirectCacheMmuSpan spans[SKR_LD16_MMU_MAX_SPANS] = {0};
    assert(!ld16_virt_spans(RUNTIME, &in, spans)); /* Wrong platform. */
    assert(!ld16_decoded_spans(RUNTIME, &in, spans, 4) && !spans[0].address);
    size_t count = ld16_decoded_spans(RUNTIME, &in, spans, SKR_LD16_MMU_MAX_SPANS);
    assert(count == 5 && spans[2].size == 0x2000000 && spans[3].size == 0x200000 &&
           spans[4].address == HIGH && spans[4].size == LENGTH);
    check_binding(&in, spans, count);
    uint64_t tcr = 0;
    assert(!skr_linux_direct16_mmu_build(&tables, TABLE_BASE, spans, count, 0, &tcr));
    assert(!tables.l1[2] && !tcr);
    assert(skr_linux_direct16_mmu_build(&tables, TABLE_BASE, spans, count, 2, &tcr));
    assert(tcr == 0x80813519 && !tables.l1[0] && !tables.l1[1] && !tables.l1[3]);
    for (size_t i = 0; i < 1024; ++i) {
        uint64_t child = tables.l1[4 + i / 512];
        assert(child >= TABLE_BASE + 0x1003 && child <= TABLE_BASE + 0x4003 &&
               (child & 0xfff) == 3);
        size_t slot = (size_t)((child - TABLE_BASE - 3) / 4096 - 1);
        uint64_t expected = i < 768 ?
            (HIGH + (uint64_t)i * 0x200000) | (UINT64_C(1) << 54) | 0x741 : 0;
        assert(tables.l2[slot][i % 512] == expected);
    }
    assert(!memcmp(saved, page, sizeof page));
    puts("LD16 ABI2 high bank, CRCs, STOP, TCR and XN blocks: PASS");
    return 0;
}
