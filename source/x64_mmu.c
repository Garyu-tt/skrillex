/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "x64_mmu_internal.h"
#include <string.h>

#define PAGE_PRESENT (UINT64_C(1) << 0)
#define PAGE_WRITE   (UINT64_C(1) << 1)
#define PAGE_USER    (UINT64_C(1) << 2)
#define PAGE_ACCESSED (UINT8_C(1) << 5)
#define PAGE_DIRTY    (UINT8_C(1) << 6)
#define PAGE_PS      (UINT64_C(1) << 7)
#define PAGE_PAT_LARGE (UINT64_C(1) << 12)
#define PAGE_NX      (UINT64_C(1) << 63)
#define PAGE_FRAME   UINT64_C(0x000ffffffffff000)
#define CR0_REQUIRED (SKR_X64_CR0_PE | SKR_X64_CR0_NE | SKR_X64_CR0_PG)
#define CR3_CACHE_FLAGS (UINT64_C(3) << 3)

enum { PAGE_TABLE_LEVELS = 4 };

typedef struct PageWalkEntry {
    uint64_t address;
    uint8_t low_byte;
} PageWalkEntry;

typedef struct PageWalk {
    PageWalkEntry entries[PAGE_TABLE_LEVELS];
    unsigned count;
} PageWalk;

static uint64_t physical_address_mask(unsigned bits) {
    if (bits < 32 || bits > 52) return 0;
    return (UINT64_C(1) << bits) - 1;
}

uint64_t skr_x64_mmu_read_cr0(const SkrX64MmuConfig *config) {
    if (!config) return 0;
    return CR0_REQUIRED | SKR_X64_CR0_ET |
           (config->write_protect ? SKR_X64_CR0_WP : 0) |
           (config->cr0_extra_flags & SKR_X64_CR0_EXTRA_FLAGS);
}

SkrX64MmuStatus skr_x64_mmu_load_cr0(SkrX64MmuConfig *config, uint64_t value) {
    if (!config) return SKR_X64_MMU_INVALID_ARGUMENT;
    if ((value & ~(SKR_X64_CR0_ET | SKR_X64_CR0_WP | SKR_X64_CR0_EXTRA_FLAGS)) != CR0_REQUIRED)
        return SKR_X64_MMU_INVALID_CONFIG;
    config->write_protect = (value & SKR_X64_CR0_WP) != 0;
    config->cr0_extra_flags = value & SKR_X64_CR0_EXTRA_FLAGS;
    return SKR_X64_MMU_OK;
}

SkrX64MmuStatus skr_x64_mmu_load_cr3(SkrX64MmuConfig *config, uint64_t value) {
    if (!config) return SKR_X64_MMU_INVALID_ARGUMENT;
    const uint64_t mask = physical_address_mask(config->physical_address_bits);
    if (!mask || (value & ~mask)) return SKR_X64_MMU_INVALID_CONFIG;
    config->cr3 = value & (PAGE_FRAME | CR3_CACHE_FLAGS);
    return SKR_X64_MMU_OK;
}

static int valid_cr4(uint64_t value) {
    uint64_t permitted = SKR_X64_CR4_PSE | SKR_X64_CR4_PGE;
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    /* Boot probe only: preserve OS control bits without promising SSE. */
    permitted |= SKR_X64_CR4_OSFXSR | SKR_X64_CR4_OSXMMEXCPT;
#endif
    return (value & ~permitted) == SKR_X64_CR4_PAE;
}

uint64_t skr_x64_mmu_read_cr4(const SkrX64MmuConfig *config) {
    if (!config) return 0;
    return config->cr4 ? config->cr4 : SKR_X64_CR4_PAE;
}

SkrX64MmuStatus skr_x64_mmu_load_cr4(SkrX64MmuConfig *config, uint64_t value) {
    if (!config) return SKR_X64_MMU_INVALID_ARGUMENT;
    if (!valid_cr4(value)) return SKR_X64_MMU_INVALID_CONFIG;
    config->cr4 = value;
    return SKR_X64_MMU_OK;
}

static int canonical48(uint64_t linear) {
    uint64_t upper = linear >> 47;
    return upper == 0 || upper == UINT64_C(0x1ffff);
}

static SkrMachineStatus read_table_entry(const SkrMachine *machine,
                                          uint64_t address, uint64_t *entry) {
    const uint8_t *bytes;
    SkrMachineStatus status = skr_machine_ram_span(
        machine, address, sizeof *entry, SKR_MACHINE_READ, &bytes);
    if (status != SKR_MACHINE_OK) return status;

    /* Copy only the checked RAM span, without host alignment or aliasing
     * assumptions. Fixed byte order lets the compiler fold this into a
     * native load (and byte swap on a big-endian host), rather than a loop. */
    uint8_t little_endian[sizeof *entry];
#if defined(__GNUC__) || defined(__clang__)
    /* Keep this fixed copy inline under the freestanding -fno-builtin profile. */
    __builtin_memcpy(little_endian, bytes, sizeof little_endian);
#else
    memcpy(little_endian, bytes, sizeof little_endian);
#endif
    *entry = (uint64_t)little_endian[0] |
             (uint64_t)little_endian[1] << 8 |
             (uint64_t)little_endian[2] << 16 |
             (uint64_t)little_endian[3] << 24 |
             (uint64_t)little_endian[4] << 32 |
             (uint64_t)little_endian[5] << 40 |
             (uint64_t)little_endian[6] << 48 |
             (uint64_t)little_endian[7] << 56;
    return SKR_MACHINE_OK;
}

static SkrX64MmuStatus page_fault(SkrX64MmuResult *result, uint32_t flags) {
    result->page_fault_error = flags;
    return SKR_X64_MMU_PAGE_FAULT;
}

static SkrX64MmuStatus walk_pages(const SkrMachine *machine,
                                  const SkrX64MmuConfig *config,
                                  uint64_t linear, SkrX64MmuAccess access,
                                  unsigned cpl, SkrX64MmuResult *result,
                                  PageWalk *walk) {
    if (!result) return SKR_X64_MMU_INVALID_ARGUMENT;
    *result = (SkrX64MmuResult){.linear_address = linear};
    if (!machine || !config || cpl > 3 || (unsigned)access > SKR_X64_MMU_EXECUTE)
        return SKR_X64_MMU_INVALID_ARGUMENT;
    const uint64_t physical_mask = physical_address_mask(config->physical_address_bits);
    if (!physical_mask || (config->cr3 & ~physical_mask) ||
        (config->cr0_extra_flags & ~SKR_X64_CR0_EXTRA_FLAGS) ||
        !valid_cr4(skr_x64_mmu_read_cr4(config)))
        return SKR_X64_MMU_INVALID_CONFIG;
    if (!canonical48(linear)) return SKR_X64_MMU_NONCANONICAL;

    uint64_t table = config->cr3 & PAGE_FRAME;
    uint64_t allowed = PAGE_WRITE | PAGE_USER;
    uint64_t denied = 0;
    uint64_t reserved = PAGE_FRAME & ~physical_mask;
    if (!config->nx_enabled) reserved |= PAGE_NX;

    uint32_t request = 0;
    if (access == SKR_X64_MMU_WRITE) request |= SKR_X64_MMU_PF_WRITE;
    if (cpl == 3) request |= SKR_X64_MMU_PF_USER;
    if (access == SKR_X64_MMU_EXECUTE && config->nx_enabled)
        request |= SKR_X64_MMU_PF_INSTRUCTION;
    uint32_t reserved_error = request | SKR_X64_MMU_PF_PRESENT |
                              SKR_X64_MMU_PF_RESERVED;

    for (unsigned shift = 39; ; shift -= 9) {
        result->table_address = table + (((linear >> shift) & UINT64_C(0x1ff)) * 8);
        uint64_t entry;
        result->machine_status = read_table_entry(machine, result->table_address, &entry);
        if (result->machine_status != SKR_MACHINE_OK) return SKR_X64_MMU_TABLE_ACCESS;
        if (result->table_levels < 4)
            result->table_pages[result->table_levels++] = result->table_address >> 12;
        if (!(entry & PAGE_PRESENT)) return page_fault(result, request);

        int large = shift != 12 && (entry & PAGE_PS);
        if ((entry & reserved) || (large && (shift == 39 ||
                                              (shift == 30 && !config->allow_1g_pages))))
            return page_fault(result, reserved_error);

        if (walk)
            walk->entries[walk->count++] = (PageWalkEntry){
                result->table_address, (uint8_t)entry
            };
        allowed &= entry;
        denied |= entry & PAGE_NX;
        if (shift == 12 || large) {
            uint64_t page_size = UINT64_C(1) << shift;
            uint64_t offset_mask = page_size - 1;
            uint64_t reserved_alignment = PAGE_FRAME & offset_mask & ~PAGE_PAT_LARGE;
            if (entry & reserved_alignment) return page_fault(result, reserved_error);

            if ((cpl == 3 && !(allowed & PAGE_USER)) ||
                (access == SKR_X64_MMU_WRITE && !(allowed & PAGE_WRITE) &&
                 (cpl == 3 || config->write_protect)) ||
                (access == SKR_X64_MMU_EXECUTE && denied))
                return page_fault(result, request | SKR_X64_MMU_PF_PRESENT);

            result->physical_address = (entry & PAGE_FRAME & ~offset_mask) |
                                       (linear & offset_mask);
            result->page_size = page_size;
            return SKR_X64_MMU_OK;
        }
        table = entry & PAGE_FRAME;
    }
}

SkrX64MmuStatus skr_x64_mmu_probe(const SkrMachine *machine,
                                  const SkrX64MmuConfig *config,
                                  uint64_t linear, SkrX64MmuAccess access,
                                  unsigned cpl, SkrX64MmuResult *result) {
    return walk_pages(machine, config, linear, access, cpl, result, NULL);
}

SkrX64MmuStatus skr_x64_mmu_stage_ad(const SkrMachine *machine,
                                     const SkrX64MmuConfig *config,
                                     uint64_t linear, SkrX64MmuAccess access,
                                     unsigned cpl, SkrX64MmuResult *result,
                                     SkrX64MmuAdUpdates *updates) {
    PageWalk walk = {0};
    SkrX64MmuStatus status = walk_pages(machine, config, linear, access, cpl,
                                        result, &walk);
    if (status != SKR_X64_MMU_OK) return status;

    for (unsigned i = 0; i < walk.count; ++i) {
        uint8_t bits = PAGE_ACCESSED;
        if (i + 1 == walk.count && access == SKR_X64_MMU_WRITE)
            bits |= PAGE_DIRTY;
        const PageWalkEntry *entry = &walk.entries[i];
        if ((entry->low_byte & bits) == bits) continue;

        uint8_t *target;
        result->machine_status = updates->count == SKR_X64_MMU_MAX_AD_UPDATES
            ? SKR_MACHINE_RANGE
            : skr_machine_ram_write_span(machine, entry->address, sizeof(uint64_t),
                                         &target);
        if (result->machine_status != SKR_MACHINE_OK) {
            result->table_address = entry->address;
            result->physical_address = 0;
            result->page_size = 0;
            return SKR_X64_MMU_AD_UPDATE_FAILED;
        }
        updates->entries[updates->count++] = (SkrX64MmuAdUpdate){target, bits};
    }
    return SKR_X64_MMU_OK;
}

void skr_x64_mmu_apply_ad(const SkrX64MmuAdUpdates *updates) {
    /* A/D live in the first byte of every little-endian paging entry. */
    for (size_t i = 0; i < updates->count; ++i) {
#ifdef SKR_X64_VCPU_THREADS
        /* Another vCPU may have unmapped the entry since the walk; bits set in
         * a non-present entry would corrupt what the guest keeps there. */
        uint8_t seen = __atomic_load_n(updates->entries[i].target, __ATOMIC_RELAXED);
        while ((seen & 1u) &&
               !__atomic_compare_exchange_n(updates->entries[i].target, &seen,
                   (uint8_t)(seen | updates->entries[i].mask), 0,
                   __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {}
#else
        *updates->entries[i].target |= updates->entries[i].mask;
#endif
    }
}

int skr_x64_mmu_tables_disjoint(const SkrMachine *machine,
                                const SkrX64MmuConfig *config,
                                uint64_t linear, SkrX64MmuAccess access,
                                unsigned cpl, const uint8_t *ram, size_t size) {
    PageWalk walk = {0};
    SkrX64MmuResult result;
    if (!ram || !size || walk_pages(machine, config, linear, access, cpl,
                                    &result, &walk) != SKR_X64_MMU_OK)
        return 0;
    for (unsigned i = 0; i < walk.count; ++i) {
        const uint8_t *entry;
        if (skr_machine_ram_span(machine, walk.entries[i].address, sizeof(uint64_t),
                                  SKR_MACHINE_READ, &entry) != SKR_MACHINE_OK)
            return 0;
        const uintptr_t a = (uintptr_t)ram, b = (uintptr_t)entry;
        if (a <= b ? b - a < size : a - b < sizeof(uint64_t)) return 0;
    }
    return 1;
}

void skr_x64_mmu_overlay_ad(const SkrX64MmuAdUpdates *updates, const uint8_t *source,
                            uint8_t *copy, size_t size) {
    for (size_t i = 0; i < updates->count; ++i) {
        const SkrX64MmuAdUpdate *update = &updates->entries[i];
        for (size_t offset = 0; offset < size; ++offset) {
            if (source + offset == update->target) copy[offset] |= update->mask;
        }
    }
}

SkrX64MmuStatus skr_x64_mmu_touch(const SkrMachine *machine,
                                  const SkrX64MmuConfig *config,
                                  uint64_t linear, SkrX64MmuAccess access,
                                  unsigned cpl, SkrX64MmuResult *result) {
    SkrX64MmuAdUpdates updates = {0};
    SkrX64MmuStatus status = skr_x64_mmu_stage_ad(machine, config, linear, access,
                                                cpl, result, &updates);
    if (status == SKR_X64_MMU_OK) skr_x64_mmu_apply_ad(&updates);
    return status;
}

const char *skr_x64_mmu_status_name(SkrX64MmuStatus status) {
    switch (status) {
        case SKR_X64_MMU_OK: return "ok";
        case SKR_X64_MMU_INVALID_ARGUMENT: return "invalid paging probe argument";
        case SKR_X64_MMU_INVALID_CONFIG: return "invalid paging configuration";
        case SKR_X64_MMU_NONCANONICAL: return "noncanonical linear address";
        case SKR_X64_MMU_PAGE_FAULT: return "guest page fault";
        case SKR_X64_MMU_TABLE_ACCESS: return "paging table not readable from RAM";
        case SKR_X64_MMU_AD_UPDATE_FAILED: return "cannot update paging bits in RAM";
        default: return "unknown paging probe status";
    }
}
