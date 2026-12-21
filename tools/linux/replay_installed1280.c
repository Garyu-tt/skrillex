/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "replay_installed.h"
#include "skrillex/linux_bzimage.h"
#include "skrillex/linux_direct16.h"
#include "replay_rng_seed.h"
#include <string.h>
#include <sys/mman.h>

enum {
    MIB = 1024 * 1024, SIZE = REPLAY_INSTALLED_MIB * MIB, BANK = 512 * MIB,
    LEAF = SKR_LINUX_DIRECT16_ALIGNMENT, PAGE = SKR_LINUX_DIRECT16_PAGE_BYTES,
    KBASE = SKR_LINUX_DIRECT16_KERNEL_BASE,
    BIOS = 0xa0000, BIOS_END = 0x100000,
    B1 = BANK + LEAF, B2 = B1 + BANK + LEAF,
    LAST = SIZE - 2 * BANK, TOP = B2 + LAST, RESERVED = BANK - LAST
};
_Static_assert(LEAF == 2 * MIB && PAGE == 4096, "geometry");
_Static_assert(LAST > 0 && LAST < BANK && LAST % LEAF == 0, "last bank geometry");
_Static_assert(TOP + RESERVED == 0x60400000 && TOP < SKR_LINUX_DIRECT16_GUEST_POLICY_LIMIT,
               "guest boundary");
_Static_assert(KBASE >= BIOS_END && KBASE < BANK, "kernel placement");
_Static_assert(REPLAY_RNG_SEED_ADDRESS + REPLAY_RNG_SEED_RECORD_BYTES < BIOS, "low setup_data");
_Static_assert(SKR_LINUX_DIRECT16_COMMAND_LINE + PAGE <= REPLAY_RNG_SEED_ADDRESS, "command page");
_Static_assert(SKR_LINUX_DIRECT16_BOOT_PARAMS + PAGE <= SKR_LINUX_DIRECT16_COMMAND_LINE, "params");
_Static_assert(SKR_LINUX_DIRECT16_PD3 + PAGE <= SKR_LINUX_DIRECT16_STACK - PAGE, "stack");
_Static_assert(SKR_LINUX_DIRECT16_STACK < SKR_LINUX_DIRECT16_BOOT_PARAMS, "stack top");

typedef struct Bank { uint32_t base, bytes; } Bank;
static const Bank banks[] = {{0, BANK}, {B1, BANK}, {B2, LAST}};
static const SkrLinuxE820Entry e820[] = {
    {0, BIOS, SKR_LINUX_E820_RAM},
    {BIOS, BIOS_END - BIOS, SKR_LINUX_E820_RESERVED},
    {BIOS_END, BANK - BIOS_END, SKR_LINUX_E820_RAM},
    {BANK, LEAF, SKR_LINUX_E820_RESERVED},
    {B1, BANK, SKR_LINUX_E820_RAM},
    {B1 + BANK, LEAF, SKR_LINUX_E820_RESERVED},
    {B2, LAST, SKR_LINUX_E820_RAM},
    {TOP, RESERVED, SKR_LINUX_E820_RESERVED}
};

static int overlaps(const void *p, size_t n, const void *q, size_t m) {
    const uintptr_t a = (uintptr_t)p, b = (uintptr_t)q;
    return n > UINTPTR_MAX - a || m > UINTPTR_MAX - b || (a < b + m && b < a + n);
}

/* Highest page-aligned span wholly inside one bank, strictly above the
 * rounded kernel initialization region and below the header limit. */
static uint32_t select_initrd(size_t len, uint64_t required, uint32_t maximum) {
    const uint64_t ceiling = (uint64_t)maximum + 1;
    const uint64_t rounded = (len + PAGE - 1) & ~(uint64_t)(PAGE - 1);
    for (size_t i = sizeof banks / sizeof banks[0]; i-- > 0;) {
        uint64_t start = banks[i].base, end = start + banks[i].bytes;
        if (start < required) start = required;
        if (end > ceiling) end = ceiling;
        end &= ~(uint64_t)(PAGE - 1);
        if (end >= start && end - start >= rounded) return (uint32_t)(end - rounded);
    }
    return 0;
}

static void low_tables(uint8_t *ram) {
    static const uint32_t pd[] = {SKR_LINUX_DIRECT16_PD0, SKR_LINUX_DIRECT16_PD1,
                                   SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3};
    /* A new anonymous mapping is zero-filled. PD0 and PD1 are separated by GDT. */
    skr_linux_direct16_store_le64(ram + SKR_LINUX_DIRECT16_PML4, SKR_LINUX_DIRECT16_PDPT | 3u);
    for (unsigned i = 0; i < 4; ++i)
        skr_linux_direct16_store_le64(ram + SKR_LINUX_DIRECT16_PDPT + 8 * i, pd[i] | 3u);
    for (size_t i = 0; i < sizeof banks / sizeof banks[0]; ++i)
        for (uint32_t at = banks[i].base; at < banks[i].base + banks[i].bytes; at += LEAF) {
            const unsigned leaf = at / LEAF;
            skr_linux_direct16_store_le64(ram + pd[leaf / 512] + 8 * (leaf % 512), at | 0x83u);
        }
    skr_linux_direct16_store_le64(ram + SKR_LINUX_DIRECT16_GDT + 16, UINT64_C(0x00af9b000000ffff));
    skr_linux_direct16_store_le64(ram + SKR_LINUX_DIRECT16_GDT + 24, UINT64_C(0x00cf93000000ffff));
}

int replay_installed_prepare(ReplayInstalled *out, SkrMachine *machine,
                             unsigned requested_mib,
                             const uint8_t *kernel, size_t kernel_bytes,
                             const uint8_t *initrd, size_t initrd_bytes, const char *cmdline) {
    if (!out || !machine || out->allocation || out->mapped_bytes || out->machine ||
        machine->region_count || overlaps(out, sizeof *out, machine, sizeof *machine) ||
        requested_mib != REPLAY_INSTALLED_MIB || sizeof(size_t) < 8 || !kernel || !initrd || !cmdline ||
        !kernel_bytes || kernel_bytes > 128 * MIB || !initrd_bytes || initrd_bytes > BANK ||
        overlaps(kernel, kernel_bytes, initrd, initrd_bytes) ||
        overlaps(machine, sizeof *machine, kernel, kernel_bytes) ||
        overlaps(machine, sizeof *machine, initrd, initrd_bytes) ||
        overlaps(out, sizeof *out, kernel, kernel_bytes) || overlaps(out, sizeof *out, initrd, initrd_bytes))
        return 0;
    SkrLinuxBzImage info;
    if (skr_linux_bzimage_inspect_header(kernel, kernel_bytes, kernel_bytes, &info) != SKR_LINUX_BZIMAGE_OK ||
        !info.relocatable_kernel || !info.kernel_alignment ||
        (info.kernel_alignment & (info.kernel_alignment - 1)) || KBASE % info.kernel_alignment ||
        info.preferred_address != KBASE || !info.init_size || info.init_size > BANK - KBASE ||
        info.protected_size > info.init_size) return 0;
    const size_t n = strnlen(cmdline, PAGE);
    const uint32_t max = skr_linux_direct16_load_le32(kernel + 0x238);
    if (n == PAGE || n > (max ? max : 255u) ||
        overlaps(machine, sizeof *machine, cmdline, n + 1) || overlaps(out, sizeof *out, cmdline, n + 1) ||
        overlaps(cmdline, n + 1, kernel, kernel_bytes) || overlaps(cmdline, n + 1, initrd, initrd_bytes)) return 0;
    const uint64_t required = (KBASE + (uint64_t)info.init_size + LEAF - 1) & ~(uint64_t)(LEAF - 1);
    const uint32_t at = select_initrd(initrd_bytes, required, skr_linux_direct16_load_le32(kernel + 0x22c));
    if (!at) return 0;
    const SkrLinuxBzImageOptions options = {
        .command_line_address = SKR_LINUX_DIRECT16_COMMAND_LINE,
        .initrd_address = at, .initrd_size = (uint32_t)initrd_bytes
    };
    uint8_t page[SKR_LINUX_BOOT_PARAMS_BYTES];
    if (skr_linux_bzimage_build_zero_page_options(kernel, kernel_bytes, kernel_bytes,
            e820, sizeof e820 / sizeof e820[0], &options, page) != SKR_LINUX_BZIMAGE_OK) return 0;

    /* No padded installer allocations. Admit the full selected size even
     * when anonymous pages have not been touched. No host executable mapping. */
    ReplayInstalled tmp = {
        .mapped_bytes = SIZE, .e820_ram_bytes = SIZE - (BIOS_END - BIOS),
        .kernel_init_size = info.init_size, .initrd_at = at, .initrd_size = (uint32_t)initrd_bytes
    };
    uint8_t *ram = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ram == MAP_FAILED) return 0;
    SkrMachine candidate = {0};
    tmp.allocation = ram;
    size_t offset = 0;
    for (size_t i = 0; i < sizeof banks / sizeof banks[0]; ++i) {
        if (skr_machine_map_ram(&candidate, banks[i].base, ram + offset, banks[i].bytes,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) != SKR_MACHINE_OK) goto fail;
        offset += banks[i].bytes;
    }
    uint8_t *disk;
    if (offset != SIZE ||
        skr_machine_ram_write_span(&candidate, at, initrd_bytes, &disk) != SKR_MACHINE_OK) goto fail;
    memcpy(disk, initrd, initrd_bytes);
    memcpy(ram + KBASE, kernel + info.protected_offset, info.protected_size);
    memcpy(ram + SKR_LINUX_DIRECT16_BOOT_PARAMS, page, sizeof page);
    memcpy(ram + SKR_LINUX_DIRECT16_COMMAND_LINE, cmdline, n + 1);
    low_tables(ram);
    *machine = candidate;
    tmp.machine = machine;
    *out = tmp;
    return 1;
fail:
    /* Leave only a cleanup owner if the kernel refuses to unmap. */
    if (munmap(ram, SIZE) != 0)
        *out = (ReplayInstalled){.allocation = ram, .mapped_bytes = SIZE};
    return 0;
}

int replay_installed_close(ReplayInstalled *owner) {
    if (!owner || !owner->allocation || owner->mapped_bytes != SIZE ||
        munmap(owner->allocation, owner->mapped_bytes)) return 0;
    if (owner->machine) *owner->machine = (SkrMachine){0};
    *owner = (ReplayInstalled){0};
    return 1;
}
