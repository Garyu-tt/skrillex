/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_UEFI_X64_SERVICES_H
#define SKRILLEX_UEFI_X64_SERVICES_H
#include "skrillex/uefi_x64_tables.h"

enum { SKR_UEFI_X64_SERVICE_CODE_BYTES = 128 };

/* Prepare executable guest bytes and guest pointers for an early fixture.
 * CalculateCrc32 supports contiguous checked guest RAM, lengths 1..65536.
 * Other callable slots return EFI_UNSUPPORTED, and the reserved slot is zero.
 * The caller maps code as guest RX. This function never maps host executable
 * pages, dereferences guest addresses, or executes guest-provided callbacks.
 */
int skr_uefi_x64_prepare_services(uint64_t guest_base,
    uint8_t code[SKR_UEFI_X64_SERVICE_CODE_BYTES],
    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT]);
#endif
