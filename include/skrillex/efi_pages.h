/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_EFI_PAGES_H
#define SKRILLEX_EFI_PAGES_H

#include "skrillex/machine.h"

enum { SKR_EFI_PAGE_BYTES = 4096, SKR_EFI_MAX_PAGES = 64 };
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
/* UEFI 2.10 section 7.2. Only AllocateAnyPages + EfiLoaderData are supported. */
uint64_t skr_efi_allocate_pages(SkrEfiPages *pages,
                                uint64_t mode, uint64_t type, uint64_t count, uint64_t output);
uint64_t skr_efi_free_pages(SkrEfiPages *pages, uint64_t address, uint64_t count);
uint64_t skr_efi_get_memory_map(const SkrEfiPages *pages,
                                uint64_t size, uint64_t map, uint64_t key,
                                uint64_t stride, uint64_t version);
#endif
