/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_MMU_H
#define SKRILLEX_X64_MMU_H

#include "skrillex/machine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SkrX64MmuAccess {
    SKR_X64_MMU_READ = 0,
    SKR_X64_MMU_WRITE,
    SKR_X64_MMU_EXECUTE
} SkrX64MmuAccess;

typedef enum SkrX64MmuStatus {
    SKR_X64_MMU_OK = 0,
    SKR_X64_MMU_INVALID_ARGUMENT,
    SKR_X64_MMU_INVALID_CONFIG,
    SKR_X64_MMU_NONCANONICAL,
    SKR_X64_MMU_PAGE_FAULT,
    SKR_X64_MMU_TABLE_ACCESS,
    SKR_X64_MMU_AD_UPDATE_FAILED
} SkrX64MmuStatus;

typedef enum SkrX64MmuPageFault {
    SKR_X64_MMU_PF_PRESENT = 1u << 0,
    SKR_X64_MMU_PF_WRITE = 1u << 1,
    SKR_X64_MMU_PF_USER = 1u << 2,
    SKR_X64_MMU_PF_RESERVED = 1u << 3,
    SKR_X64_MMU_PF_INSTRUCTION = 1u << 4
} SkrX64MmuPageFault;

typedef struct SkrX64MmuConfig {
    uint64_t cr3;
    unsigned physical_address_bits;
    unsigned write_protect;   /* CR0.WP */
    unsigned nx_enabled;      /* EFER.NXE */
    unsigned allow_1g_pages;  /* CPUID Page1GB */
    uint64_t cr4;             /* Zero uses the prepared default, CR4.PAE. */
    uint64_t cr0_extra_flags; /* CR0.MP/AM and diagnostic EM/TS. */
} SkrX64MmuConfig;

typedef struct SkrX64MmuResult {
    uint64_t linear_address;   /* Input address, including on failure. */
    uint64_t physical_address; /* Valid on OK. */
    uint64_t page_size;        /* Valid on OK. */
    uint64_t table_address;    /* Last paging entry read, or one that failed access. */
    uint32_t page_fault_error; /* Valid on PAGE_FAULT. */
    SkrMachineStatus machine_status; /* Valid on TABLE_ACCESS or AD_UPDATE_FAILED. */
    uint64_t table_pages[4];   /* Physical page numbers of the tables walked. */
    unsigned table_levels;
} SkrX64MmuResult;

#define SKR_X64_CR0_PE (UINT64_C(1) << 0)
#define SKR_X64_CR0_MP (UINT64_C(1) << 1)
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#define SKR_X64_CR0_EM (UINT64_C(1) << 2)
#define SKR_X64_CR0_TS (UINT64_C(1) << 3)
#endif
#define SKR_X64_CR0_ET (UINT64_C(1) << 4)
#define SKR_X64_CR0_NE (UINT64_C(1) << 5)
#define SKR_X64_CR0_WP (UINT64_C(1) << 16)
#define SKR_X64_CR0_AM (UINT64_C(1) << 18)
#define SKR_X64_CR0_PG (UINT64_C(1) << 31)
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#define SKR_X64_CR0_EXTRA_FLAGS (SKR_X64_CR0_MP | SKR_X64_CR0_EM | SKR_X64_CR0_TS | SKR_X64_CR0_AM)
#define SKR_X64_CR4_OSFXSR (UINT64_C(1) << 9)
#define SKR_X64_CR4_OSXMMEXCPT (UINT64_C(1) << 10)
#else
#define SKR_X64_CR0_EXTRA_FLAGS (SKR_X64_CR0_MP | SKR_X64_CR0_AM)
#endif
#define SKR_X64_CR4_PSE (UINT64_C(1) << 4)
#define SKR_X64_CR4_PAE (UINT64_C(1) << 5)
#define SKR_X64_CR4_PGE (UINT64_C(1) << 7)

/*
 * Read the prepared long-mode CR0 image. PE, ET, NE and PG read as one.
 * WP controls supervisor write protection. MP and AM affect readback
 * only. A null config returns zero. Guest writes may change WP, MP and
 * AM. ET writes are ignored. Other bits must match the prepared image.
 * A failed write leaves config unchanged.
 */
uint64_t skr_x64_mmu_read_cr0(const SkrX64MmuConfig *config);
SkrX64MmuStatus skr_x64_mmu_load_cr0(SkrX64MmuConfig *config, uint64_t value);

/*
 * Load CR3 for a guest CPL0 MOV in the four-level profile with PCID and LAM
 * disabled. Bits at and above the configured physical-address width are
 * reserved and cause INVALID_CONFIG. A successful load replaces cr3 with the
 * root frame and PWT/PCD bits 3 and 4 for register readback. The other low
 * bits are ignored on the write. The next uncached page walk checks the root
 * backing. On failure config is unchanged. Caller-supplied probe
 * configurations are accepted separately.
 */
SkrX64MmuStatus skr_x64_mmu_load_cr3(SkrX64MmuConfig *config, uint64_t value);

/*
 * Read the prepared CR4 image (PAE if the config's CR4 is zero). A null
 * config returns zero. A guest write must keep PAE set and may change PSE
 * and PGE. Four-level page sizes come from the paging entries and the active
 * 1-GiB page capability. The uncached walk treats global and ordinary pages
 * alike. All other CR4 bits must be zero. A failed write leaves config unchanged.
 */
uint64_t skr_x64_mmu_read_cr4(const SkrX64MmuConfig *config);
SkrX64MmuStatus skr_x64_mmu_load_cr4(SkrX64MmuConfig *config, uint64_t value);

/*
 * Probe one linear byte in ordinary 48-bit, four-level guest paging. The
 * selected profile has PCID, LAM, SMEP, SMAP, protection keys and CET disabled.
 * The low 12 bits of CR3 do not affect this uncached walk. Physical address
 * widths from 32 to 52 are supported. CPL 3 gives user access; CPL 0-2 gives
 * supervisor access.
 *
 * The probe reads page tables from RAM only and leaves A/D bits and TLB state
 * untouched. The caller serializes page-table changes and checks backing and
 * permissions for the final physical access separately. A multi-byte access
 * crossing a page boundary needs a probe of each page it touches.
 *
 * A noncanonical address is not a page fault. Its exception vector depends
 * on the caller's instruction context. A table access failure reports an
 * emulator RAM-mapping failure rather than an architectural page fault.
 */
SkrX64MmuStatus skr_x64_mmu_probe(const SkrMachine *machine,
                                  const SkrX64MmuConfig *config,
                                  uint64_t linear, SkrX64MmuAccess access,
                                  unsigned cpl, SkrX64MmuResult *result);

/*
 * Apply the probe's paging checks to one linear byte, then set accessed on
 * each traversed entry and dirty on the leaf for a write. All needed writes
 * to table RAM are checked before any update. Entries with the required bits
 * already set need only be readable. Faults leave table bytes unchanged.
 *
 * This serialized operation models the A/D effects of a successful walk. It
 * performs no access to the translated page and leaves TLB state untouched.
 * The caller orders this operation with the underlying guest access and
 * serializes page-table changes for the entire call.
 */
SkrX64MmuStatus skr_x64_mmu_touch(const SkrMachine *machine,
                                  const SkrX64MmuConfig *config,
                                  uint64_t linear, SkrX64MmuAccess access,
                                  unsigned cpl, SkrX64MmuResult *result);
const char *skr_x64_mmu_status_name(SkrX64MmuStatus status);

#ifdef __cplusplus
}
#endif

#endif
