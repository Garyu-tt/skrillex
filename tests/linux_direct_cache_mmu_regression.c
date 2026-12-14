/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct.h"
#include "../tools/exoboot/linux_direct_cache_mmu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    RUNTIME_L2 = 385,
    NATIVE_ARENA_L2_FIRST = 386,
    NATIVE_ARENA_L2_LAST = 389,
    KERNEL_L2_FIRST = 416,
    KERNEL_L2_LAST = 424,
    GUEST_L2_FIRST = 296,
    GUEST_L2_LAST = 335
};

#define RUNTIME_ADDRESS UINT64_C(0xb0200000)
#define TABLE_ADDRESS UINT64_C(0xb0208000)
#define KERNEL_ADDRESS UINT64_C(0xb4000000)
#define INITRAMFS_ADDRESS UINT64_C(0xb5100000)
#define GUEST_ADDRESS UINT64_C(0xe5000000)

static SkrLinuxDirectCacheMmuTables tables;

static SkrLinuxDirectCacheMmuSpan valid_spans[4] = {
    {RUNTIME_ADDRESS, SKR_LINUX_DIRECT_RUNTIME_BYTES, 1},
    {KERNEL_ADDRESS, UINT64_C(0x01088200), 0},
    {INITRAMFS_ADDRESS, 209, 0},
    {GUEST_ADDRESS, SKR_LINUX_DIRECT_GUEST_BYTES, 0}
};

static SkrLinuxDirectCacheMmuSpan profile15_spans[5] = {
    {RUNTIME_ADDRESS, SKR_LINUX_DIRECT_RUNTIME_BYTES, 1},
    {SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA,
     SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES, 1},
    {KERNEL_ADDRESS, UINT64_C(0x01088200), 0},
    {INITRAMFS_ADDRESS, 209, 0},
    {GUEST_ADDRESS, SKR_LINUX_DIRECT_GUEST_BYTES, 0}
};

static uint64_t block_descriptor(uint64_t address, int executable) {
    return address | SKR_LD_CACHE_MMU_BLOCK_DESCRIPTOR |
        (executable ? 0 : SKR_LD_CACHE_MMU_BLOCK_XN);
}

static uint64_t page_descriptor(uint64_t address, int noncacheable,
                                int executable) {
    return address | (noncacheable ?
        SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC :
        SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_WBWA) |
        (executable ? 0 : SKR_LD_CACHE_MMU_BLOCK_XN);
}

static void verify_exact_profile14_map(void) {
    assert(_Alignof(SkrLinuxDirectCacheMmuTables) == 0x1000);
    assert(sizeof tables == 6 * 0x1000);
    assert(skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, valid_spans, 4));

    assert(tables.l1[0] == 0 && tables.l1[1] == 0);
    assert(tables.l1[2] == ((TABLE_ADDRESS + 0x3000) |
                            SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR));
    assert(tables.l1[3] == ((TABLE_ADDRESS + 0x4000) |
                            SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR));
    for (size_t entry = 4; entry < SKR_LD_CACHE_MMU_TABLE_ENTRIES; ++entry)
        assert(tables.l1[entry] == 0);

    size_t valid_l2 = 0;
    for (size_t l1 = 0; l1 < SKR_LD_CACHE_MMU_L2_TABLES; ++l1) {
        for (size_t l2 = 0; l2 < SKR_LD_CACHE_MMU_TABLE_ENTRIES; ++l2) {
            const uint64_t descriptor = tables.l2[l1][l2];
            if (descriptor) ++valid_l2;
            if (l1 == 2 && l2 == RUNTIME_L2) {
                assert(descriptor == ((TABLE_ADDRESS + 0x5000) |
                                      SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR));
            } else if (l1 == 2 && l2 >= KERNEL_L2_FIRST &&
                       l2 <= KERNEL_L2_LAST) {
                const uint64_t address = UINT64_C(0x80000000) +
                    l2 * SKR_LD_CACHE_MMU_BLOCK_BYTES;
                assert(descriptor == block_descriptor(address, 0));
                assert(descriptor & SKR_LD_CACHE_MMU_BLOCK_XN);
            } else if (l1 == 3 && l2 >= GUEST_L2_FIRST &&
                       l2 <= GUEST_L2_LAST) {
                const uint64_t address = UINT64_C(0xc0000000) +
                    l2 * SKR_LD_CACHE_MMU_BLOCK_BYTES;
                assert(descriptor == block_descriptor(address, 0));
                assert(descriptor & SKR_LD_CACHE_MMU_BLOCK_XN);
            } else {
                assert(descriptor == 0);
            }
        }
    }
    /* Runtime + nine kernel/initramfs blocks + forty guest blocks. */
    assert(valid_l2 == 50);

    size_t valid_l3 = 0;
    size_t noncacheable_l3 = 0;
    for (size_t page = 0; page < SKR_LD_CACHE_MMU_TABLE_ENTRIES; ++page) {
        const uint64_t address = RUNTIME_ADDRESS +
            page * SKR_LD_CACHE_MMU_PAGE_BYTES;
        const uint64_t descriptor = tables.l3_runtime[page];
        if (descriptor) ++valid_l3;
        if (page == 1) {
            assert(address == SKR_LD_CACHE_MMU_PROFILE14_MAILBOX);
            assert(descriptor == page_descriptor(address, 1, 0));
            assert(descriptor & SKR_LD_CACHE_MMU_BLOCK_XN);
            assert((descriptor & UINT64_C(0x1c)) == UINT64_C(0x4));
            ++noncacheable_l3;
        } else {
            assert(descriptor == page_descriptor(address, 0, 1));
            assert(!(descriptor & SKR_LD_CACHE_MMU_BLOCK_XN));
            assert((descriptor & UINT64_C(0x1c)) == 0);
        }
    }
    assert(valid_l3 == SKR_LD_CACHE_MMU_TABLE_ENTRIES);
    assert(noncacheable_l3 == 1);
}

static void verify_exact_profile15_map(void) {
    assert(skr_linux_direct_cache_mmu_profile15_layout(profile15_spans, 5));
    /* The legacy builder must refuse every secondary executable mapping. */
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, profile15_spans, 5));
    assert(skr_linux_direct_cache_mmu_build_profile15(
        &tables, TABLE_ADDRESS, profile15_spans, 5));

    size_t valid_l2 = 0;
    for (size_t l1 = 0; l1 < SKR_LD_CACHE_MMU_L2_TABLES; ++l1) {
        for (size_t l2 = 0; l2 < SKR_LD_CACHE_MMU_TABLE_ENTRIES; ++l2) {
            const uint64_t descriptor = tables.l2[l1][l2];
            if (descriptor) ++valid_l2;
            if (l1 == 2 && l2 >= NATIVE_ARENA_L2_FIRST &&
                l2 <= NATIVE_ARENA_L2_LAST) {
                const uint64_t address = UINT64_C(0x80000000) +
                    l2 * SKR_LD_CACHE_MMU_BLOCK_BYTES;
                assert(descriptor == block_descriptor(address, 1));
                assert(!(descriptor & SKR_LD_CACHE_MMU_BLOCK_XN));
            }
        }
    }
    /* Profile14's fifty entries plus four exact native-arena blocks. */
    assert(valid_l2 == 54);
    assert(tables.l3_runtime[1] ==
        page_descriptor(SKR_LD_CACHE_MMU_PROFILE14_MAILBOX, 1, 0));
}

static void verify_layout_rejections(void) {
    SkrLinuxDirectCacheMmuSpan spans[4];

    assert(skr_linux_direct_cache_mmu_profile14_layout(valid_spans, 4));
    memcpy(spans, valid_spans, sizeof spans);
    spans[1].address = UINT64_C(0x70000000);
    assert(!skr_linux_direct_cache_mmu_profile14_layout(spans, 4));
    memcpy(spans, valid_spans, sizeof spans);
    ++spans[1].size;
    assert(!skr_linux_direct_cache_mmu_profile14_layout(spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS + 1, spans, 4));
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, RUNTIME_ADDRESS - 0x1000, spans, 4));
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, RUNTIME_ADDRESS + UINT64_C(0x1fb000), spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    ++spans[0].address;
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    spans[1].address = RUNTIME_ADDRESS + 0x1000;
    spans[1].size = 1;
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    spans[1].executable = 1;
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    spans[2].address = 0;
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    spans[3].address = UINT64_C(0xfff00000);
    spans[3].size = UINT64_C(0x00200000);
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, spans, 4));

    memcpy(spans, valid_spans, sizeof spans);
    spans[3].address = UINT64_C(0xfff00000);
    spans[3].size = UINT64_C(0x00100000);
    assert(skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, spans, 4));
    assert(tables.l2[3][511] ==
           block_descriptor(UINT64_C(0xffe00000), 0));

    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, valid_spans, 0));
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, profile15_spans, 5));
    assert(!skr_linux_direct_cache_mmu_build(
        &tables, TABLE_ADDRESS, profile15_spans, 6));

    SkrLinuxDirectCacheMmuSpan native_spans[5];
    memcpy(native_spans, profile15_spans, sizeof native_spans);
    ++native_spans[1].size;
    assert(!skr_linux_direct_cache_mmu_profile15_layout(native_spans, 5));
    assert(!skr_linux_direct_cache_mmu_build_profile15(
        &tables, TABLE_ADDRESS, native_spans, 5));
    memcpy(native_spans, profile15_spans, sizeof native_spans);
    native_spans[1].executable = 0;
    assert(!skr_linux_direct_cache_mmu_profile15_layout(native_spans, 5));
    assert(!skr_linux_direct_cache_mmu_build_profile15(
        &tables, TABLE_ADDRESS, native_spans, 5));
    memcpy(native_spans, profile15_spans, sizeof native_spans);
    native_spans[1].address += SKR_LD_CACHE_MMU_BLOCK_BYTES;
    assert(!skr_linux_direct_cache_mmu_profile15_layout(native_spans, 5));
    assert(!skr_linux_direct_cache_mmu_build_profile15(
        &tables, TABLE_ADDRESS, native_spans, 5));
}

/* Both profiles share the six-page table placement contract. Neither
 * may use the shared mailbox/STOP page for translation-table storage. */
static void verify_table_placement(void) {
    for (size_t page = 0; page < 512; ++page) {
        const uint64_t address = RUNTIME_ADDRESS + page * UINT64_C(0x1000);
        /* Pages 0 and 1 intersect the mailbox; pages 507..511 overflow. */
        const int expected = page >= 2 && page <= 506;
        assert(skr_linux_direct_cache_mmu_build(
            &tables, address, valid_spans, 4) == expected);
        assert(skr_linux_direct_cache_mmu_build_profile15(
            &tables, address, profile15_spans, 5) == expected);
    }
}

int main(void) {
    assert(SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_BEGIN == 17);
    assert(SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_READY == 18);
    assert(SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_FAILED == 19);
    assert(SKR_LINUX_DIRECT_PROGRESS_LAST == 19);
    assert(SKR_LD_CACHE_MMU_BLOCK_DESCRIPTOR == UINT64_C(0x741));
    assert(SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_WBWA == UINT64_C(0x743));
    assert(SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC == UINT64_C(0x747));
    assert(SKR_LD_CACHE_MMU_BLOCK_XN == (UINT64_C(1) << 54));
    verify_exact_profile14_map();
    verify_exact_profile15_map();
    verify_layout_rejections();
    verify_table_placement();
    puts("Linux direct A57 EL3 cache/MMU table builder: PASS");
    return 0;
}
