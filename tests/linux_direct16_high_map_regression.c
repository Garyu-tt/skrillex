/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic EL3 table geometry only. These spans are not a board lease. */
#include "../tools/exoboot/linux_direct_cache_mmu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef SkrLinuxDirectCacheMmuSpan Span;
typedef SkrLinuxDirectCacheMmuTables Tables;
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define PAGE UINT64_C(0x1000)
#define BLOCK UINT64_C(0x200000)
#define RUNTIME UINT64_C(0xb0200000)
#define TABLES (RUNTIME + 8 * PAGE)
#define LIMIT32 (UINT64_C(1) << 32)
#define LIMIT36 (UINT64_C(1) << 36)
#define LIMIT39 (UINT64_C(1) << 39)
#define XN (UINT64_C(1) << 54)
#define UNTOUCHED UINT64_C(0x89abcdef12345678)

static Tables tables, saved;
static const Span high[] = {
    {RUNTIME, BLOCK, 1}, {0xb0400000, 0x800000, 1},
    {0xb4000000, 0x2000000, 0}, {0xb6000000, BLOCK, 0},
    /* Deliberately unordered. One bank crosses L1[4] -> L1[5]. */
    {UINT64_C(0x160000000), 0x20000000, 0}, {0xe5000000, 0x8000000, 0},
    {LIMIT32, 0x20000000, 0}, {UINT64_C(0x130000000), 0x20000000, 0}
};

static void check_tcr(void) {
    const struct { uint64_t end, expected; unsigned minimum; } cases[] = {
        {0, 0, 0}, {BLOCK, 0x80803519, 0},
        {LIMIT32, 0x80803519, 0}, {LIMIT32 + 1, 0x80813519, 1},
        {UINT64_C(0x180000000), 0x80813519, 1},
        {LIMIT36, 0x80813519, 1}, {LIMIT36 + 1, 0x80823519, 2},
        {LIMIT39, 0x80823519, 2}, {LIMIT39 + 1, 0, 0}, {UINT64_MAX, 0, 0}
    };
    for (unsigned pa = 0; pa < 16; ++pa) {
        for (unsigned granule = 0; granule < 16; ++granule) {
            /* Unrelated MMFR0 fields must not change the selected PS. */
            const uint64_t mmfr0 = ((uint64_t)granule << 28) | 0x1120u | pa;
            for (size_t i = 0; i < COUNT(cases); ++i) {
                uint64_t tcr = UNTOUCHED;
                const int valid = !granule && pa <= 6 && pa >= cases[i].minimum &&
                                  cases[i].expected != 0;
                assert(skr_linux_direct16_tcr_plan(mmfr0, cases[i].end, &tcr) == valid);
                assert(tcr == (valid ? cases[i].expected : UNTOUCHED));
            }
        }
    }
    assert(!skr_linux_direct16_tcr_plan(2, LIMIT39, NULL));
}

/* Follow physical table descriptors with bounds and type checks before
 * reading any slots. The L1 number need not equal the L2 pool index. */
static void check_walk(const Span *spans, size_t count, uint64_t base) {
    unsigned used = 0;
    for (size_t i = 0; i < 512; ++i) {
        const uint64_t start = (uint64_t)i << 30;
        int present = 0;
        for (size_t k = 0; k < count; ++k)
            if (spans[k].address < start + (UINT64_C(1) << 30) &&
                spans[k].address + spans[k].size > start)
                present = 1;
        const uint64_t l1 = tables.l1[i];
        if (!present) {
            assert(l1 == 0); /* Includes all low aliases of high banks. */
            continue;
        }
        assert((l1 & (PAGE - 1)) == 3);
        const uint64_t child = l1 - 3;
        assert(child >= base + PAGE && child <= base + 4 * PAGE);
        const unsigned pool = (unsigned)((child - base) / PAGE - 1);
        assert(!(used & (1u << pool)));
        used |= 1u << pool;
        for (size_t j = 0; j < 512; ++j) {
            const uint64_t address = start + j * BLOCK;
            const uint64_t l2 = tables.l2[pool][j];
            if (address == RUNTIME) {
                assert(l2 == base + 5 * PAGE + 3);
                for (size_t page = 0; page < 512; ++page) {
                    const uint64_t pa = address + page * PAGE;
                    const uint64_t flags = page == 1 ? XN | 0x747 : 0x743;
                    assert(tables.l3_runtime[page] == (pa | flags));
                }
                continue;
            }
            uint64_t expected = 0;
            for (size_t k = 1; k < count; ++k)
                if (address >= spans[k].address && address < spans[k].address + spans[k].size)
                    expected = address | 0x741 | (k == 1 ? 0 : XN);
            assert(l2 == expected);
        }
    }
}

static void accept(const Span *spans, size_t count, uint64_t base,
                   uint64_t mmfr0, uint64_t expected) {
    uint64_t tcr = UNTOUCHED;
    memset(&tables, 0xa5, sizeof tables);
    assert(skr_linux_direct16_mmu_build(&tables, base, spans, count, mmfr0, &tcr) == 1);
    assert(tcr == expected);
    check_walk(spans, count, base);
}

static void reject(const Span *spans, size_t count, uint64_t base, uint64_t mmfr0) {
    uint64_t tcr = UNTOUCHED;
    assert(skr_linux_direct16_mmu_build(&tables, base, spans, count, mmfr0, &tcr) == 0);
    assert(tcr == UNTOUCHED && !memcmp(&tables, &saved, sizeof tables));
}

int main(void) {
    check_tcr();
    accept(high, COUNT(high), TABLES, 1, 0x80813519);
    Span spans[21] = {0};
    memcpy(spans, high, sizeof high);
    spans[4] = (Span){LIMIT32 - BLOCK, BLOCK, 0};
    accept(spans, 5, RUNTIME + 2 * PAGE, 0, 0x80803519);
    /* Sparse L1 indices 2, 63, 64 and 511. */
    spans[4] = (Span){LIMIT36 - BLOCK, 2 * BLOCK, 0};
    spans[5] = (Span){LIMIT39 - BLOCK, BLOCK, 0};
    accept(spans, 6, RUNTIME + 506 * PAGE, 2, 0x80823519);
    memcpy(&saved, &tables, sizeof saved);
    reject(spans, 6, TABLES, 1);
    spans[5].size += BLOCK;
    reject(spans, 6, TABLES, 6);

    for (size_t i = 4; i < COUNT(spans); ++i)
        spans[i] = (Span){LIMIT32 + 2 * (i - 4) * BLOCK, BLOCK, 0};
    accept(spans, 20, TABLES, 6, 0x80813519);
    memcpy(&saved, &tables, sizeof saved);
    reject(spans, 21, TABLES, 6);
    reject(high, 4, TABLES, 1);
    reject(NULL, 5, TABLES, 1);
    reject(high, COUNT(high), TABLES, 0);
    reject(high, COUNT(high), TABLES, 7);
    reject(high, COUNT(high), TABLES, 0xf0000001);
    reject(high, COUNT(high), TABLES + 1, 1);
    reject(high, COUNT(high), RUNTIME, 1);
    reject(high, COUNT(high), RUNTIME + PAGE, 1);
    reject(high, COUNT(high), RUNTIME + 507 * PAGE, 1);
    reject(high, COUNT(high), UINT64_MAX - PAGE + 1, 1);
    uint64_t tcr = UNTOUCHED;
    assert(!skr_linux_direct16_mmu_build(NULL, TABLES, high, COUNT(high), 1, &tcr));
    assert(tcr == UNTOUCHED);
    assert(!skr_linux_direct16_mmu_build(&tables, TABLES, high, COUNT(high), 1, NULL));
    assert(!memcmp(&tables, &saved, sizeof tables));

    memcpy(spans, high, sizeof high);
    spans[COUNT(high)] = (Span){LIMIT36, BLOCK, 0};
    reject(spans, COUNT(high) + 1, TABLES, 2); /* Fifth L1 window. */
    for (size_t i = 0; i < COUNT(high); ++i) {
        spans[i].executable ^= 1;
        reject(spans, COUNT(high), TABLES, 2);
        spans[i] = high[i];
        ++spans[i].address;
        reject(spans, COUNT(high), TABLES, 2);
        spans[i] = high[i];
        --spans[i].size;
        reject(spans, COUNT(high), TABLES, 2);
        spans[i] = high[i];
        spans[i].size = 0;
        reject(spans, COUNT(high), TABLES, 2);
        spans[i] = high[i];
    }
#define INVALID(index, member, value) do { \
        spans[index].member = (value); \
        reject(spans, COUNT(high), TABLES, 2); \
        spans[index] = high[index]; \
    } while (0)
    INVALID(0, address, RUNTIME - BLOCK);
    INVALID(0, size, 2 * BLOCK);
    INVALID(1, address, 0xb1000000);
    INVALID(1, size, BLOCK);
    INVALID(2, address, UINT64_C(0x120000000));
    INVALID(3, address, UINT64_C(0x120000000));
    INVALID(3, address, 0xb5e00000); /* Tail of reserved kernel span. */
    INVALID(5, address, 0xb4000000);
    INVALID(5, address, RUNTIME);
    INVALID(6, address, 0xb0400000);
    INVALID(6, address, UINT64_MAX - BLOCK + 1);
    INVALID(7, address, UINT64_C(0x14fe00000)); /* Partial overlap in high RAM. */
    INVALID(7, address, high[6].address);
    INVALID(7, executable, 2);
#undef INVALID
    puts("LD16 EL3 high PA table walk, sparse windows, TCR and refusal atomicity: PASS");
    return 0;
}
