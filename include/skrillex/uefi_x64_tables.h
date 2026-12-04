/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_UEFI_X64_TABLES_H
#define SKRILLEX_UEFI_X64_TABLES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SKR_UEFI_X64_HEADER_BYTES = 24,
    SKR_UEFI_X64_SYSTEM_BYTES = 120,
    SKR_UEFI_X64_BOOT_SLOT_COUNT = 44,
    SKR_UEFI_X64_BOOT_BYTES = 24 + 8 * SKR_UEFI_X64_BOOT_SLOT_COUNT,
    SKR_UEFI_X64_RUNTIME_SLOT_COUNT = 14,
    SKR_UEFI_X64_RUNTIME_BYTES = 24 + 8 * SKR_UEFI_X64_RUNTIME_SLOT_COUNT,
    SKR_UEFI_X64_RT_GET_VARIABLE = 6,
    SKR_UEFI_X64_CONFIG_ENTRY_BYTES = 24,
    SKR_UEFI_X64_LOADED_IMAGE_BYTES = 96,
    SKR_UEFI_X64_BS_GET_MEMORY_MAP = 4,
    SKR_UEFI_X64_BS_HANDLE_PROTOCOL = 16,
    SKR_UEFI_X64_BS_RESERVED = 17,
    SKR_UEFI_X64_BS_EXIT_BOOT_SERVICES = 26,
    SKR_UEFI_X64_BS_LOCATE_PROTOCOL = 37,
    SKR_UEFI_X64_BS_CALCULATE_CRC32 = 40
};

#define SKR_UEFI_X64_SYSTEM_SIGNATURE UINT64_C(0x5453595320494249)
#define SKR_UEFI_X64_BOOT_SIGNATURE UINT64_C(0x56524553544f4f42)
#define SKR_UEFI_X64_RUNTIME_SIGNATURE UINT64_C(0x56524553544e5552)
#define SKR_UEFI_X64_REVISION_2_0 UINT32_C(0x00020000)

typedef struct SkrUefiX64SystemPointers {
    uint64_t vendor;
    uint32_t firmware_revision;
    uint64_t con_in_handle, con_in;
    uint64_t con_out_handle, con_out;
    uint64_t stderr_handle, stderr_protocol;
    uint64_t runtime_services, boot_services;
    uint64_t config_count, config_table;
} SkrUefiX64SystemPointers;

/*
 * Encode UEFI 2.0 x64 ABI bytes with little-endian fields and a table
 * CRC32. Addresses are low-half guest virtual addresses. No host
 * pointers are embedded, mapped, called, or dereferenced.
 *
 * The boot table caller supplies guest stub addresses in UEFI order.
 * Only the reserved slot is zero. A missing implementation can reference
 * a guest EFI_UNSUPPORTED stub; the encoder does not implement that stub.
 * Console handle/protocol pairs may both be zero for an early fixture.
 * Failures leave the output untouched.
 */
int skr_uefi_x64_system_table(const SkrUefiX64SystemPointers *pointers,
                              uint8_t out[SKR_UEFI_X64_SYSTEM_BYTES]);
int skr_uefi_x64_boot_table(const uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT],
                            uint8_t out[SKR_UEFI_X64_BOOT_BYTES]);

/* Serialize slot addresses only; no runtime service is implemented here. */
int skr_uefi_x64_runtime_table(const uint64_t slots[SKR_UEFI_X64_RUNTIME_SLOT_COUNT],
                               uint8_t out[SKR_UEFI_X64_RUNTIME_BYTES]);

/* In-memory image fixture only: no parent, source device, file path,
 * load options, or unload callback. Code/data are EFI loader types. */
extern const uint8_t skr_uefi_x64_loaded_image_guid[16];
int skr_uefi_x64_loaded_image(uint64_t system_table, uint64_t image_base,
                              uint64_t image_size,
                              uint8_t out[SKR_UEFI_X64_LOADED_IMAGE_BYTES]);

enum { SKR_UEFI_X64_ENTRY_STACK_BYTES = 40 };
typedef struct SkrUefiX64Entry {
    uint64_t registers[16]; /* AMD64 order: RCX=handle, RDX=system table, RSP=stack. */
    uint8_t stack[SKR_UEFI_X64_ENTRY_STACK_BYTES];
} SkrUefiX64Entry;

/* Prepare one Microsoft x64 ABI entrance: return qword and four home slots.
 * The caller maps stack at registers[4], chooses RX guest return code and
 * transfers to the checked EFI image entry. No memory mapping is performed.
 */
int skr_uefi_x64_prepare_entry(uint64_t image_handle, uint64_t system_table,
                                uint64_t stack_top, uint64_t return_pc,
                                SkrUefiX64Entry *out);

#ifdef __cplusplus
}
#endif

#endif
