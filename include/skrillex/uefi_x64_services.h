/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_UEFI_X64_SERVICES_H
#define SKRILLEX_UEFI_X64_SERVICES_H
#include "skrillex/uefi_x64_tables.h"

enum { SKR_UEFI_X64_SERVICE_CODE_BYTES = 288 };

/* Prepare executable guest bytes and guest pointers for an early fixture.
 * CalculateCrc32 supports contiguous checked guest RAM, lengths 1..65536.
 * Other callable slots return EFI_UNSUPPORTED, and the reserved slot is zero.
 * The caller maps code as guest RX. This function never maps host executable
 * pages, dereferences guest addresses, or executes guest-provided callbacks.
 */
int skr_uefi_x64_prepare_services(uint64_t guest_base,
    uint8_t code[SKR_UEFI_X64_SERVICE_CODE_BYTES],
    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT]);
/* Opt-in immutable fixture: also expose one caller-specified conventional,
 * write-back RAM range through GetMemoryMap with key 1, revision 1. The
 * caller owns the VM's actual map and must supply a matching, nonreserved
 * range. Guest buffers must be writable and nonoverlapping on success.
 * No allocator, platform discovery, map mutation or ExitBootServices.
 */
int skr_uefi_x64_prepare_static_map_services(uint64_t guest_base,
    uint64_t physical_start, uint64_t page_count,
    uint8_t code[SKR_UEFI_X64_SERVICE_CODE_BYTES],
    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT]);
#endif
