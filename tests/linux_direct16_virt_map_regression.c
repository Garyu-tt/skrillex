/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../tools/exoboot/linux_direct16_virt.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RUNTIME UINT64_C(0xb0200000)
#define TABLES UINT64_C(0xb0208000)
#define XN (UINT64_C(1) << 54)

static SkrLinuxDirectCacheMmuTables tables;

static int build(const SkrLinuxDirectCacheMmuSpan *spans, uint64_t address) {
    uint64_t tcr = 0;
    int ok = skr_linux_direct16_mmu_build(&tables, address, spans, LD16_VIRT_SPANS, 2, &tcr);
    assert(tcr == (ok ? UINT64_C(0x80803519) : 0));
    return ok;
}

static void check_map(const SkrLinuxDirectCacheMmuSpan *spans) {
    memset(&tables, 0xa5, sizeof tables);
    assert(build(spans, TABLES));
    static SkrLinuxDirectCacheMmuTables previous;
    assert(skr_linux_direct_cache_mmu_build_spans(
        &previous, TABLES, spans, LD16_VIRT_SPANS, LD16_VIRT_SPANS, 2));
    assert(!memcmp(&previous, &tables, sizeof tables));
    for (size_t i = 0; i < 512; ++i) {
        const uint64_t l1 = i == 2 ? TABLES + 0x3003 : i == 3 ? TABLES + 0x4003 : 0;
        assert(tables.l1[i] == l1);
        /* Only mailbox page 1 is non-cacheable and execute-never. */
        const uint64_t page = RUNTIME + i * 0x1000;
        assert(tables.l3_runtime[i] == (page | (i == 1 ? XN | 0x747 : 0x743)));
    }
    /* Check every 2 MiB block, including unmapped holes and the last block
     * ending exactly at 4 GiB. Derive the expected map independently. */
    for (size_t block = 0; block < 2048; ++block) {
        const uint64_t pa = (uint64_t)block << 21;
        uint64_t entry = 0;
        if (pa == RUNTIME)
            entry = TABLES + 0x5003;
        else if (pa >= 0xb0400000 && pa < 0xb0c00000)
            entry = pa | 0x741;
        else if ((pa >= 0x80000000 && pa < 0xa0000000) ||
                 (pa >= 0xb4000000 && pa < 0xb6200000) || pa >= 0xc0000000)
            entry = pa | XN | 0x741;
        assert(tables.l2[block / 512][block % 512] == entry);
    }
}

int main(void) {
    SkrLinuxDirect16RamDescriptor banks[] = {
        {0,          0x80000000, 0x20000000, 0, 0},
        {0x20200000, 0xc0000000, 0x20000000, 0, 0},
        {0x40400000, 0xe0000000, 0x20000000, 0, 0}
    };
    const SkrLinuxDirect16Inputs in = {
        .kernel = (const uint8_t *)(uintptr_t)0xb4000000,
        .kernel_size = 0x100001, .kernel_reservation_size = 0x2000000,
        .initramfs = (const uint8_t *)(uintptr_t)0xb6000000,
        .initramfs_size = 209, .initramfs_reservation_size = 0x200000,
        .ram = banks, .ram_count = 3, .lease_generation = 1,
        .generation = SKR_LINUX_DIRECT16_GENERATION, .lease_digest = {1}
    };
    SkrLinuxDirectCacheMmuSpan spans[LD16_VIRT_SPANS];
    assert(ld16_virt_spans(RUNTIME, &in, spans));
    assert(spans[0].address == RUNTIME && spans[0].size == 0x200000);
    assert(spans[1].address == 0xb0400000 && spans[1].size == 0x800000);
    assert(spans[2].address == 0xb4000000 && spans[2].size == 0x2000000);
    assert(spans[3].address == 0xb6000000 && spans[3].size == 0x200000);
    for (size_t i = 0; i < LD16_VIRT_BANKS; ++i) {
        assert(spans[i + 4].address == banks[i].backing_physical);
        assert(spans[i + 4].size == banks[i].bytes);
    }
    check_map(spans);
    assert(!build(spans, TABLES + 1));
    assert(!build(spans, RUNTIME));
    assert(!build(spans, RUNTIME + SKR_LINUX_DIRECT16_MAILBOX_OFFSET));
    assert(!build(spans, RUNTIME - 0x1000));
    assert(!build(spans, RUNTIME + 0x1fb000));
    for (size_t i = 0; i < LD16_VIRT_SPANS; ++i) {
        spans[i].executable ^= 1;
        assert(!build(spans, TABLES));
        spans[i].executable ^= 1;
    }
    ++spans[6].size;
    assert(!build(spans, TABLES));
    --spans[6].size;
    spans[2].address = 0xb0bfffff;
    assert(!build(spans, TABLES));
    spans[2].address = RUNTIME + 0x1000;
    assert(!build(spans, TABLES));

    assert(!ld16_virt_spans(RUNTIME, NULL, spans));
    assert(!ld16_virt_spans(RUNTIME, &in, NULL));
    assert(!ld16_virt_spans(RUNTIME + 0x200000, &in, spans));
#define REJECT(field, value) do { \
        SkrLinuxDirect16Inputs bad = in; \
        bad.field = (value); \
        assert(!ld16_virt_spans(RUNTIME, &bad, spans)); \
    } while (0)
    REJECT(flags, 1);
    REJECT(ram, NULL);
    REJECT(ram_count, 2);
    REJECT(storage_service, in.kernel);
    REJECT(storage_service_reservation_size, 0x200000);
    REJECT(storage_generation, 1);
    REJECT(kernel, in.initramfs);
    REJECT(initramfs, in.kernel);
    REJECT(kernel_size, 0);
    REJECT(initramfs_size, 0);
    REJECT(kernel_size, in.kernel_reservation_size + 1);
    REJECT(initramfs_size, in.initramfs_reservation_size + 1);
    REJECT(kernel_reservation_size, 0x2200000);
    REJECT(initramfs_reservation_size, 0x400000);
#undef REJECT
    banks[0].flags = 1;
    assert(!ld16_virt_spans(RUNTIME, &in, spans));
    banks[0].flags = 0;
    banks[1].reserved = 1;
    assert(!ld16_virt_spans(RUNTIME, &in, spans));
    banks[1].reserved = 0;
    banks[2].backing_physical = banks[1].backing_physical;
    assert(!ld16_virt_spans(RUNTIME, &in, spans));
    banks[2].backing_physical = 0xe0000000;
    banks[1].guest_base = 0x20000000;
    assert(!ld16_virt_spans(RUNTIME, &in, spans));
    banks[1].guest_base = 0x20200000;
    ++banks[2].bytes;
    assert(!ld16_virt_spans(RUNTIME, &in, spans));
    puts("Profile16 virt EL3 map, mailbox attributes and span refusals: PASS");
    return 0;
}
