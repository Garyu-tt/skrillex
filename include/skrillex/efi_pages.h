/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_EFI_PAGES_H
#define SKRILLEX_EFI_PAGES_H

#include "skrillex/machine.h"

enum { SKR_EFI_PAGE_BYTES = 4096, SKR_EFI_MAX_PAGES = 8192 + 16 };
/* Ownership values used in the registry's allocated[] entries. Zero is free. */
enum { SKR_EFI_OWNER_PAGE = 1, SKR_EFI_OWNER_POOL = 2, SKR_EFI_OWNER_CODE = 3 };
typedef struct SkrEfiPages {
    const SkrMachine *machine;
    uint64_t base, key;
    unsigned count;
    uint8_t allocated[SKR_EFI_MAX_PAGES];
} SkrEfiPages;

/* Supply dedicated backing for ONE previously unmapped conventional-RAM arena.
 * Zero-initialize pages. Machine and backing must outlive the registry.
 * Calls use identity-mapped guest physical addresses, serialized by the caller. */
SkrMachineStatus skr_efi_pages_map(SkrEfiPages *pages, SkrMachine *machine,
                                   uint64_t base, uint8_t *ram, unsigned count);
/* UEFI 2.10 section 7.2. Any/Max for EfiLoaderData, exact address for EfiLoaderCode.
 * Allocation records ownership and type only. The mapped backing stays RW/NX. */
uint64_t skr_efi_allocate_pages(SkrEfiPages *pages,
                                uint64_t mode, uint64_t type, uint64_t count, uint64_t output);
uint64_t skr_efi_free_pages(SkrEfiPages *pages, uint64_t address, uint64_t count);
uint64_t skr_efi_get_memory_map(const SkrEfiPages *pages,
                                uint64_t size, uint64_t map, uint64_t key,
                                uint64_t stride, uint64_t version);
/* Offsets in the x64 EFI_BOOT_SERVICES table. The launcher selects a slot
 * only after resolving a guest service entry. Stack and output pointers must
 * be in an identity-mapped guest ABI address space owned by that launcher.
 * Return the EFI status for RAX; the runner handles the guest RET. */
enum { SKR_EFI_ALLOCATE_PAGES_SLOT = 40, SKR_EFI_FREE_PAGES_SLOT = 48,
       SKR_EFI_GET_MEMORY_MAP_SLOT = 56, SKR_EFI_ALLOCATE_POOL_SLOT = 64,
       SKR_EFI_FREE_POOL_SLOT = 72 };
uint64_t skr_efi_call_page_service(SkrEfiPages *pages, unsigned slot,
                                   const uint64_t registers[16]);
#endif
