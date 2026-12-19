/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small hosted benchmark of real checked page walks; not a guest benchmark. */
#define _POSIX_C_SOURCE 200809L
#include "x64_mmu_internal.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { PAGE = 4096, TABLES = 4 * PAGE };
#define PRESENT UINT64_C(1)
#define WRITABLE UINT64_C(2)
#define USER UINT64_C(4)
#define ACCESSED UINT64_C(32)
#define DIRTY UINT64_C(64)
#define LARGE UINT64_C(128)
#define TABLE_BASE UINT64_C(0x1000)
#define FRAME_BASE UINT64_C(0x100000000)

typedef struct Fixture {
    SkrMachine machine;
    SkrX64MmuConfig config;
    /* Deliberately unaligned host backing; guest tables remain aligned. */
    uint8_t backing[TABLES + 1];
} Fixture;

static void put(uint8_t *p, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(value >> (8u*i));
}

static void init(Fixture *f, uint64_t page_size) {
    memset(f, 0, sizeof *f);
    uint8_t *ram = f->backing + 1;
    assert(skr_machine_map_ram(&f->machine, TABLE_BASE, ram, TABLES,
        SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    f->config = (SkrX64MmuConfig){.cr3 = TABLE_BASE, .physical_address_bits = 52,
        .write_protect = 1, .nx_enabled = 1, .allow_1g_pages = 1};
    const uint64_t flags = PRESENT | WRITABLE | USER | ACCESSED | DIRTY;
    put(ram, (TABLE_BASE + PAGE) | flags);
    put(ram + PAGE, (TABLE_BASE + 2*PAGE) | flags);
    put(ram + 2*PAGE, (TABLE_BASE + 3*PAGE) | flags);
    const unsigned level = page_size == PAGE ? 3 : page_size == UINT64_C(0x200000) ? 2 : 1;
    for (unsigned i = 0; i < 512; ++i)
        put(ram + level*PAGE + 8*i, (FRAME_BASE + i*page_size) | flags |
            (level == 3 ? 0 : LARGE));
}

static uint64_t nanoseconds(void) {
    struct timespec value;
    assert(clock_gettime(CLOCK_MONOTONIC, &value) == 0);
    return (uint64_t)value.tv_sec * UINT64_C(1000000000) + (uint64_t)value.tv_nsec;
}

static void measure(const char *name, uint64_t page_size, unsigned stage,
                    unsigned iterations) {
    Fixture fixture;
    init(&fixture, page_size);
    uint64_t checksum = 0;
    const uint64_t before = nanoseconds();
    for (unsigned i = 0; i < iterations; ++i) {
        const uint64_t index = (i * 17u) & 511u;
        const uint64_t offset = i & 2047u;
        const uint64_t address = index*page_size + offset;
        const SkrX64MmuAccess access = i & 1u ? SKR_X64_MMU_EXECUTE : SKR_X64_MMU_WRITE;
        SkrX64MmuResult result;
        SkrX64MmuStatus status;
        if (stage) {
            SkrX64MmuAdUpdates updates = {0};
            status = skr_x64_mmu_stage_ad(&fixture.machine, &fixture.config,
                address, access, 3, &result, &updates);
            assert(!updates.count); /* Model steady, already-accessed mappings. */
            skr_x64_mmu_apply_ad(&updates);
        } else {
            status = skr_x64_mmu_probe(&fixture.machine, &fixture.config,
                address, access, 3, &result);
        }
        assert(status == SKR_X64_MMU_OK);
        assert(result.physical_address == FRAME_BASE + index*page_size + offset);
        assert(result.page_size == page_size);
        checksum += result.physical_address ^ result.page_size;
    }
    const uint64_t elapsed = nanoseconds() - before;
    printf("{\"workload\":\"%s\",\"iterations\":%u,\"elapsed_ns\":%" PRIu64
           ",\"ns_per_walk\":%.3f,\"checksum\":\"%016" PRIx64 "\"}\n",
           name, iterations, elapsed, (double)elapsed/iterations, checksum);
}

int main(int argc, char **argv) {
    unsigned iterations = 1000000;
    if (argc == 2) {
        char *end;
        unsigned long value = strtoul(argv[1], &end, 10);
        if (!argv[1][0] || *end || !value || value > 20000000) return 2;
        iterations = (unsigned)value;
    } else if (argc != 1) return 2;
    measure("probe-4k", PAGE, 0, iterations);
    measure("stage-ad-4k", PAGE, 1, iterations);
    measure("probe-2m", UINT64_C(0x200000), 0, iterations);
    measure("probe-1g", UINT64_C(0x40000000), 0, iterations);
    return 0;
}
