/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_UEFI_X64_MEMORY_H
#define SKRILLEX_UEFI_X64_MEMORY_H
#include <stddef.h>
#include <stdint.h>

/* Bounded early-boot fixture; callers supply page backing and perform guest
 * pointer checks. It is not a full platform memory map or ExitBootServices. */
enum { SKR_EFI_PAGE_BYTES=4096, SKR_EFI_ARENA_MAX_PAGES=16384,
       SKR_EFI_ANY=0, SKR_EFI_MAX_ADDRESS=1, SKR_EFI_ADDRESS=2,
       SKR_EFI_CONVENTIONAL=7, SKR_EFI_DESCRIPTOR_BYTES=40 };
#define SKR_EFI_ERROR(n) (UINT64_C(0x8000000000000000) | (n))
#define SKR_EFI_INVALID SKR_EFI_ERROR(2)
#define SKR_EFI_SMALL SKR_EFI_ERROR(5)
#define SKR_EFI_NO_MEMORY SKR_EFI_ERROR(9)
#define SKR_EFI_NOT_FOUND SKR_EFI_ERROR(14)
typedef struct SkrEfiArena {
    uint64_t base, key;
    size_t pages;
    uint8_t owner[SKR_EFI_ARENA_MAX_PAGES];
} SkrEfiArena;

int skr_efi_arena_init(SkrEfiArena*,uint64_t base,size_t pages);
uint64_t skr_efi_allocate_pages(SkrEfiArena*,uint32_t mode,uint32_t type,uint64_t pages,uint64_t *address);
uint64_t skr_efi_free_pages(SkrEfiArena*,uint64_t address,uint64_t pages);
/* Pool allocations occupy whole pages in this fixture, 4KiB aligned. */
uint64_t skr_efi_allocate_pool(SkrEfiArena*,uint32_t type,uint64_t bytes,uint64_t *address);
uint64_t skr_efi_free_pool(SkrEfiArena*,uint64_t address);
/* On SMALL, only *length changes. Emits little-endian descriptors in address order. */
uint64_t skr_efi_arena_map(const SkrEfiArena*,uint8_t *map,size_t *length,uint64_t *key);
#endif
