/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_DIRECT_CACHE_MMU_H
#define SKRILLEX_LINUX_DIRECT_CACHE_MMU_H

#include <stddef.h>
#include <stdint.h>

enum {
    SKR_LD_CACHE_MMU_TABLE_ENTRIES = 512,
    SKR_LD_CACHE_MMU_L2_TABLES = 4,
    SKR_LD_CACHE_MMU_TABLE_BYTES = 0x1000,
    SKR_LD_CACHE_MMU_PAGE_BYTES = 0x1000,
    SKR_LD_CACHE_MMU_BLOCK_BYTES = 0x200000,
    SKR_LD_CACHE_MMU_MAILBOX_OFFSET = 0x1000,
    SKR_LD_CACHE_MMU_PROFILE14_SPANS = 4,
    SKR_LD_CACHE_MMU_PROFILE15_SPANS = 5,
    SKR_LD_CACHE_MMU_MAX_SPANS = SKR_LD_CACHE_MMU_PROFILE14_SPANS
};

#define SKR_LD_CACHE_MMU_ADDRESS_LIMIT UINT64_C(0x100000000)
#define SKR_LD_CACHE_MMU_PROFILE14_RUNTIME UINT64_C(0xb0200000)
#define SKR_LD_CACHE_MMU_PROFILE14_MAILBOX UINT64_C(0xb0201000)
#define SKR_LD_CACHE_MMU_PROFILE14_KERNEL UINT64_C(0xb4000000)
#define SKR_LD_CACHE_MMU_PROFILE14_INITRAMFS UINT64_C(0xb5100000)
#define SKR_LD_CACHE_MMU_PROFILE14_GUEST UINT64_C(0xe5000000)
#define SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA UINT64_C(0xb0400000)
#define SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES UINT64_C(0x00800000)
#define SKR_LD_CACHE_MMU_PROFILE14_KERNEL_BYTES UINT64_C(0x01088200)
#define SKR_LD_CACHE_MMU_PROFILE14_INITRAMFS_BYTES UINT64_C(209)
#define SKR_LD_CACHE_MMU_PROFILE14_GUEST_BYTES UINT64_C(0x05000000)
#define SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR UINT64_C(0x3)
/* Valid block | AttrIdx0 | AP[1] RES1 for the EL3 one-VA-range regime |
 * inner-shareable | access flag.  AP[1] must not be simplified away. */
#define SKR_LD_CACHE_MMU_BLOCK_DESCRIPTOR UINT64_C(0x741)
#define SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_WBWA UINT64_C(0x743)
/* Valid page | AttrIdx1 (Normal Non-cacheable) | AP[1] RES1 |
 * inner-shareable | access flag. */
#define SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC UINT64_C(0x747)
/* EL3 stage-1 has one execute-never bit in a block/page descriptor: bit 54. */
#define SKR_LD_CACHE_MMU_BLOCK_XN (UINT64_C(1) << 54)

typedef struct SkrLinuxDirectCacheMmuSpan {
    uint64_t address;
    uint64_t size;
    uint32_t executable;
} SkrLinuxDirectCacheMmuSpan;

/* Six fixed 4 KiB pages: one 39-bit L1, one L2 for each GiB below 4 GiB,
 * and one L3 which splits the executable runtime block. Only L1 entries
 * which contain an explicitly requested span are made valid; this is storage
 * capacity, not a blanket low-memory mapping. */
typedef struct SkrLinuxDirectCacheMmuTables {
    _Alignas(SKR_LD_CACHE_MMU_TABLE_BYTES)
        uint64_t l1[SKR_LD_CACHE_MMU_TABLE_ENTRIES];
    _Alignas(SKR_LD_CACHE_MMU_TABLE_BYTES)
        uint64_t l2[SKR_LD_CACHE_MMU_L2_TABLES]
                   [SKR_LD_CACHE_MMU_TABLE_ENTRIES];
    _Alignas(SKR_LD_CACHE_MMU_TABLE_BYTES)
        uint64_t l3_runtime[SKR_LD_CACHE_MMU_TABLE_ENTRIES];
} SkrLinuxDirectCacheMmuTables;

typedef struct SkrLinuxDirectCacheMmuReadback {
    uint64_t midr;
    uint64_t mmfr0;
    uint64_t cpuectlr_before;
    uint64_t cpuectlr;
    uint64_t sctlr_before;
    uint64_t sctlr;
    uint64_t ttbr0;
    uint64_t tcr;
    uint64_t mair;
} SkrLinuxDirectCacheMmuReadback;

typedef enum SkrLinuxDirectCacheMmuStatus {
    SKR_LD_CACHE_MMU_OK = 0,
    SKR_LD_CACHE_MMU_UNSUPPORTED_EL = 1,
    SKR_LD_CACHE_MMU_UNSUPPORTED_CPU = 2,
    SKR_LD_CACHE_MMU_SMPEN_FAILED = 3,
    SKR_LD_CACHE_MMU_UNSUPPORTED_GRANULE = 4,
    SKR_LD_CACHE_MMU_ACTIVE_CONTROL = 5,
    SKR_LD_CACHE_MMU_INVALID_LAYOUT = 6,
    SKR_LD_CACHE_MMU_READBACK_FAILED = 7
} SkrLinuxDirectCacheMmuStatus;

_Static_assert(sizeof(SkrLinuxDirectCacheMmuTables) ==
                   (2 + SKR_LD_CACHE_MMU_L2_TABLES) *
                       SKR_LD_CACHE_MMU_TABLE_BYTES,
               "cache/MMU tables must occupy exactly six pages");
_Static_assert(offsetof(SkrLinuxDirectCacheMmuTables, l2) ==
                   SKR_LD_CACHE_MMU_TABLE_BYTES,
               "cache/MMU L2 tables must follow the L1 page");
_Static_assert(offsetof(SkrLinuxDirectCacheMmuTables, l3_runtime) ==
                   (1 + SKR_LD_CACHE_MMU_L2_TABLES) *
                       SKR_LD_CACHE_MMU_TABLE_BYTES,
               "cache/MMU runtime L3 must follow all L2 pages");
_Static_assert(SKR_LD_CACHE_MMU_PAGE_BYTES == SKR_LD_CACHE_MMU_TABLE_BYTES,
               "cache/MMU page and table geometry must agree");
_Static_assert(SKR_LD_CACHE_MMU_PROFILE14_RUNTIME +
                       SKR_LD_CACHE_MMU_MAILBOX_OFFSET ==
                   SKR_LD_CACHE_MMU_PROFILE14_MAILBOX,
               "profile14 mailbox page address");
_Static_assert(SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA ==
                   SKR_LD_CACHE_MMU_PROFILE14_RUNTIME +
                       SKR_LD_CACHE_MMU_BLOCK_BYTES,
               "profile15 native arena must follow the runtime block");
_Static_assert((SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA &
                    (SKR_LD_CACHE_MMU_BLOCK_BYTES - 1)) == 0 &&
                   (SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES &
                    (SKR_LD_CACHE_MMU_BLOCK_BYTES - 1)) == 0,
               "profile15 native arena must use whole EL3 L2 blocks");
_Static_assert(SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA +
                       SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES <=
                   SKR_LD_CACHE_MMU_PROFILE14_KERNEL,
               "profile15 native arena must not overlap the kernel asset");

static inline int skr_linux_direct_cache_mmu_span_valid(
    const SkrLinuxDirectCacheMmuSpan *span) {
    return span && span->address && span->size && span->executable <= 1 &&
           span->address < SKR_LD_CACHE_MMU_ADDRESS_LIMIT &&
           span->size <= SKR_LD_CACHE_MMU_ADDRESS_LIMIT - span->address;
}

static inline int skr_linux_direct_cache_mmu_profile14_layout(
    const SkrLinuxDirectCacheMmuSpan *spans, size_t span_count) {
    return spans && span_count == SKR_LD_CACHE_MMU_PROFILE14_SPANS &&
        spans[0].address == SKR_LD_CACHE_MMU_PROFILE14_RUNTIME &&
        spans[0].size == SKR_LD_CACHE_MMU_BLOCK_BYTES &&
        spans[0].executable == 1 &&
        spans[1].address == SKR_LD_CACHE_MMU_PROFILE14_KERNEL &&
        spans[1].size == SKR_LD_CACHE_MMU_PROFILE14_KERNEL_BYTES &&
        spans[1].executable == 0 &&
        spans[2].address == SKR_LD_CACHE_MMU_PROFILE14_INITRAMFS &&
        spans[2].size == SKR_LD_CACHE_MMU_PROFILE14_INITRAMFS_BYTES &&
        spans[2].executable == 0 &&
        spans[3].address == SKR_LD_CACHE_MMU_PROFILE14_GUEST &&
        spans[3].size == SKR_LD_CACHE_MMU_PROFILE14_GUEST_BYTES &&
        spans[3].executable == 0;
}

/* Profile15 retains every profile14 address and adds the bounded executable
 * arena used by the freestanding native backend. Keep this as an exact
 * layout predicate: an arbitrary caller-controlled span must never become
 * executable merely by setting its executable bit. */
static inline int skr_linux_direct_cache_mmu_profile15_layout(
    const SkrLinuxDirectCacheMmuSpan *spans, size_t span_count) {
    return spans && span_count == SKR_LD_CACHE_MMU_PROFILE15_SPANS &&
        spans[0].address == SKR_LD_CACHE_MMU_PROFILE14_RUNTIME &&
        spans[0].size == SKR_LD_CACHE_MMU_BLOCK_BYTES &&
        spans[0].executable == 1 &&
        spans[1].address == SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA &&
        spans[1].size == SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES &&
        spans[1].executable == 1 &&
        spans[2].address == SKR_LD_CACHE_MMU_PROFILE14_KERNEL &&
        spans[2].size == SKR_LD_CACHE_MMU_PROFILE14_KERNEL_BYTES &&
        spans[2].executable == 0 &&
        spans[3].address == SKR_LD_CACHE_MMU_PROFILE14_INITRAMFS &&
        spans[3].size == SKR_LD_CACHE_MMU_PROFILE14_INITRAMFS_BYTES &&
        spans[3].executable == 0 &&
        spans[4].address == SKR_LD_CACHE_MMU_PROFILE14_GUEST &&
        spans[4].size == SKR_LD_CACHE_MMU_PROFILE14_GUEST_BYTES &&
        spans[4].executable == 0;
}

static inline uint64_t skr_linux_direct_cache_mmu_block_start(
    const SkrLinuxDirectCacheMmuSpan *span) {
    return span->address &
        ~(uint64_t)(SKR_LD_CACHE_MMU_BLOCK_BYTES - 1);
}

static inline uint64_t skr_linux_direct_cache_mmu_block_end(
    const SkrLinuxDirectCacheMmuSpan *span) {
    return (span->address + span->size + SKR_LD_CACHE_MMU_BLOCK_BYTES - 1) &
        ~(uint64_t)(SKR_LD_CACHE_MMU_BLOCK_BYTES - 1);
}

/* Build an identity map without touching architectural state. spans[0] is
 * the executable runtime and must contain the complete fixed table object;
 * its mailbox/STOP page is mapped Normal Non-cacheable and XN through the
 * dedicated L3. Every remaining span is data-only and uses L2 blocks. */
static inline int skr_linux_direct_cache_mmu_build_spans(
    SkrLinuxDirectCacheMmuTables *tables, uint64_t table_address,
    const SkrLinuxDirectCacheMmuSpan *spans, size_t span_count,
    size_t span_limit, size_t executable_spans) {
    if (!tables || !spans || !span_count ||
        !executable_spans || executable_spans > 2 ||
        executable_spans > span_count || span_count > span_limit ||
        (table_address & (SKR_LD_CACHE_MMU_TABLE_BYTES - 1)) ||
        table_address >= SKR_LD_CACHE_MMU_ADDRESS_LIMIT ||
        sizeof *tables > SKR_LD_CACHE_MMU_ADDRESS_LIMIT - table_address)
        return 0;

    for (size_t span = 0; span < span_count; ++span) {
        if (!skr_linux_direct_cache_mmu_span_valid(&spans[span]) ||
            spans[span].executable != (span < executable_spans))
            return 0;
    }
    if ((spans[0].address & (SKR_LD_CACHE_MMU_BLOCK_BYTES - 1)) ||
        spans[0].size != SKR_LD_CACHE_MMU_BLOCK_BYTES)
        return 0;

    const uint64_t runtime_end = spans[0].address + spans[0].size;
    /* The variable native plan must reserve entry and mailbox ahead of
     * the tables. Legacy placement is fixed by the linker script. */
    if (executable_spans == 2 && table_address < spans[0].address +
            SKR_LD_CACHE_MMU_MAILBOX_OFFSET + SKR_LD_CACHE_MMU_PAGE_BYTES)
        return 0;
    if (table_address < spans[0].address ||
        table_address + sizeof *tables > runtime_end)
        return 0;

    for (size_t left = 0; left < span_count; ++left) {
        const uint64_t left_start =
            skr_linux_direct_cache_mmu_block_start(&spans[left]);
        const uint64_t left_end =
            skr_linux_direct_cache_mmu_block_end(&spans[left]);
        if (left_end > SKR_LD_CACHE_MMU_ADDRESS_LIMIT ||
            left_end <= left_start)
            return 0;
        for (size_t right = left + 1; right < span_count; ++right) {
            const uint64_t right_start =
                skr_linux_direct_cache_mmu_block_start(&spans[right]);
            const uint64_t right_end =
                skr_linux_direct_cache_mmu_block_end(&spans[right]);
            if (spans[left].executable != spans[right].executable &&
                left_start < right_end && right_start < left_end)
                return 0;
        }
    }

    for (size_t entry = 0; entry < SKR_LD_CACHE_MMU_TABLE_ENTRIES; ++entry) {
        tables->l1[entry] = 0;
        for (size_t l2 = 0; l2 < SKR_LD_CACHE_MMU_L2_TABLES; ++l2)
            tables->l2[l2][entry] = 0;
        tables->l3_runtime[entry] = 0;
    }

    for (size_t span = 0; span < span_count; ++span) {
        const uint64_t end =
            skr_linux_direct_cache_mmu_block_end(&spans[span]);
        const uint64_t permissions = spans[span].executable ? 0 :
            SKR_LD_CACHE_MMU_BLOCK_XN;
        for (uint64_t block =
                 skr_linux_direct_cache_mmu_block_start(&spans[span]);
             block < end; block += SKR_LD_CACHE_MMU_BLOCK_BYTES) {
            const size_t l1 = (size_t)(block >> 30);
            const size_t l2 =
                (size_t)((block >> 21) &
                         (SKR_LD_CACHE_MMU_TABLE_ENTRIES - 1));
            if (l1 >= SKR_LD_CACHE_MMU_L2_TABLES) return 0;
            uint64_t descriptor = block |
                SKR_LD_CACHE_MMU_BLOCK_DESCRIPTOR | permissions;
            if (span == 0) {
                const uint64_t l3_address = table_address +
                    offsetof(SkrLinuxDirectCacheMmuTables, l3_runtime);
                descriptor = l3_address |
                    SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR;
                for (size_t page = 0;
                     page < SKR_LD_CACHE_MMU_TABLE_ENTRIES; ++page) {
                    const uint64_t page_address = block +
                        page * SKR_LD_CACHE_MMU_PAGE_BYTES;
                    const uint64_t attributes =
                        page * SKR_LD_CACHE_MMU_PAGE_BYTES ==
                                SKR_LD_CACHE_MMU_MAILBOX_OFFSET ?
                            SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_NC |
                                SKR_LD_CACHE_MMU_BLOCK_XN :
                            SKR_LD_CACHE_MMU_PAGE_DESCRIPTOR_WBWA;
                    tables->l3_runtime[page] = page_address | attributes;
                }
            }
            if (tables->l2[l1][l2] &&
                tables->l2[l1][l2] != descriptor)
                return 0;
            tables->l2[l1][l2] = descriptor;
            const uint64_t l2_address = table_address +
                offsetof(SkrLinuxDirectCacheMmuTables, l2) +
                l1 * SKR_LD_CACHE_MMU_TABLE_BYTES;
            tables->l1[l1] = l2_address |
                SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR;
        }
    }
    return 1;
}

static inline int skr_linux_direct_cache_mmu_build(
    SkrLinuxDirectCacheMmuTables *tables, uint64_t table_address,
    const SkrLinuxDirectCacheMmuSpan *spans, size_t span_count) {
    return skr_linux_direct_cache_mmu_build_spans(tables, table_address, spans,
        span_count, SKR_LD_CACHE_MMU_MAX_SPANS, 1);
}

static inline int skr_linux_direct_cache_mmu_build_profile15(
    SkrLinuxDirectCacheMmuTables *tables, uint64_t table_address,
    const SkrLinuxDirectCacheMmuSpan *spans, size_t span_count) {
    if (!skr_linux_direct_cache_mmu_profile15_layout(spans, span_count))
        return 0;

    const SkrLinuxDirectCacheMmuSpan profile14[] = {
        spans[0], spans[2], spans[3], spans[4]
    };
    if (!skr_linux_direct_cache_mmu_build(
            tables, table_address, profile14,
            sizeof profile14 / sizeof profile14[0]))
        return 0;

    const SkrLinuxDirectCacheMmuSpan *arena = &spans[1];
    const uint64_t end =
        skr_linux_direct_cache_mmu_block_end(arena);
    for (uint64_t block = skr_linux_direct_cache_mmu_block_start(arena);
         block < end; block += SKR_LD_CACHE_MMU_BLOCK_BYTES) {
        const size_t l1 = (size_t)(block >> 30);
        const size_t l2 = (size_t)((block >> 21) &
            (SKR_LD_CACHE_MMU_TABLE_ENTRIES - 1));
        if (l1 >= SKR_LD_CACHE_MMU_L2_TABLES || tables->l2[l1][l2])
            return 0;
        tables->l2[l1][l2] =
            block | SKR_LD_CACHE_MMU_BLOCK_DESCRIPTOR;
        const uint64_t l2_address = table_address +
            offsetof(SkrLinuxDirectCacheMmuTables, l2) +
            l1 * SKR_LD_CACHE_MMU_TABLE_BYTES;
        tables->l1[l1] =
            l2_address | SKR_LD_CACHE_MMU_TABLE_DESCRIPTOR;
    }
    return 1;
}

#ifdef SKR_LINUX_DIRECT_CACHE_MMU
struct SkrLinuxDirectInputs;
struct SkrLinuxDirectProgress;
SkrLinuxDirectCacheMmuStatus skr_linux_direct_cache_mmu_prepare(
    uint32_t current_el, SkrLinuxDirectCacheMmuReadback *readback);
#ifdef SKR_LINUX_DIRECT16_VIRT
struct SkrLinuxDirect16Inputs;
SkrLinuxDirectCacheMmuStatus skr_linux_direct16_mmu_enable(
    uint32_t current_el, uint8_t *runtime, const struct SkrLinuxDirect16Inputs *inputs,
    SkrLinuxDirectCacheMmuReadback *readback);
#else
SkrLinuxDirectCacheMmuStatus skr_linux_direct_cache_mmu_enable(
    uint32_t current_el, uint8_t *runtime,
    const struct SkrLinuxDirectInputs *inputs,
    SkrLinuxDirectCacheMmuReadback *readback);
#endif
void skr_linux_direct_cache_mmu_progress(
    uint32_t phase, SkrLinuxDirectCacheMmuStatus status,
    const SkrLinuxDirectCacheMmuReadback *readback,
    struct SkrLinuxDirectProgress *progress);
#endif

#endif
