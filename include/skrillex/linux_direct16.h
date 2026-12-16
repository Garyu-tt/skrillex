/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_DIRECT16_H
#define SKRILLEX_LINUX_DIRECT16_H

#include <stddef.h>
#include <stdint.h>

#include "skrillex/machine.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SKR_LINUX_DIRECT16_PROFILE = 16,
    SKR_LINUX_DIRECT16_ABI_VERSION = 2,
    SKR_LINUX_DIRECT16_GENERATION = 1,
    SKR_LINUX_DIRECT16_MAX_DESCRIPTORS = 16,
    SKR_LINUX_DIRECT16_DESCRIPTOR_WORDS = 8,
    SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES = 32,
    SKR_LINUX_DIRECT16_REPORT_WORDS = 128,
    SKR_LINUX_DIRECT16_REPORT_CRC_WORD = 127,
    SKR_LINUX_DIRECT16_PROGRESS_WORD = 128,
    SKR_LINUX_DIRECT16_PROGRESS_WORDS = 8,
    SKR_LINUX_DIRECT16_INPUT_WORD = 160,
    SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS = 48,
    SKR_LINUX_DIRECT16_DESCRIPTOR_WORD = 208,
    SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS = 128,
    SKR_LINUX_DIRECT16_TELEMETRY_WORD = 336,
    SKR_LINUX_DIRECT16_TELEMETRY_WORDS = 32,
    SKR_LINUX_DIRECT16_STOP_WORD = 368,
    SKR_LINUX_DIRECT16_SNAPSHOT_WORDS = 369,
    SKR_LINUX_DIRECT16_MAILBOX_BYTES = 4096,
    SKR_LINUX_DIRECT16_RUNTIME_BYTES = 0x00200000,
    SKR_LINUX_DIRECT16_MAILBOX_OFFSET = 0x1000,
    SKR_LINUX_DIRECT16_ALIGNMENT = 0x00200000,
    SKR_LINUX_DIRECT16_PAGE_BYTES = 0x1000,
    SKR_LINUX_DIRECT16_E820_MAX_ENTRIES = 33,
    SKR_LINUX_DIRECT16_MAX_PHYSICAL_EXCLUSIONS = 64,
    SKR_LINUX_DIRECT16_PD_COUNT = 4,
    SKR_LINUX_DIRECT16_PD_ENTRIES = 512,
    SKR_LINUX_DIRECT16_KERNEL_BASE = 0x01000000,
    SKR_LINUX_DIRECT16_PML4 = 0x00070000,
    SKR_LINUX_DIRECT16_PDPT = 0x00071000,
    SKR_LINUX_DIRECT16_PD0 = 0x00072000,
    SKR_LINUX_DIRECT16_GDT = 0x00073000,
    SKR_LINUX_DIRECT16_PD1 = 0x00074000,
    SKR_LINUX_DIRECT16_PD2 = 0x00075000,
    SKR_LINUX_DIRECT16_PD3 = 0x00076000,
    SKR_LINUX_DIRECT16_STACK = 0x0008f000,
    SKR_LINUX_DIRECT16_BOOT_PARAMS = 0x00090000,
    SKR_LINUX_DIRECT16_COMMAND_LINE = 0x00091000,
    SKR_LINUX_DIRECT16_LOW_BOOT_END = 0x00092000
};

#define SKR_LINUX_DIRECT16_INPUT_MAGIC UINT32_C(0x3631444c) /* "LD16" */
#define SKR_LINUX_DIRECT16_REPORT_MAGIC UINT32_C(0x36524b53) /* "SKR6" */
#define SKR_LINUX_DIRECT16_STOP_VALUE UINT32_C(0x504f5453) /* "STOP" */
#define SKR_LINUX_DIRECT16_GUEST_ADDRESS_LIMIT UINT64_C(0x100000000)
#define SKR_LINUX_DIRECT16_GUEST_POLICY_LIMIT UINT64_C(0xe0000000)
#define SKR_LINUX_DIRECT16_INSTALLER_BYTES UINT64_C(0x60000000)
#define SKR_LINUX_DIRECT16_TARGET_BYTES UINT64_C(0xc0000000)

typedef enum SkrLinuxDirect16InputWord {
    SKR_LD16_I_MAGIC = 160,
    SKR_LD16_I_ABI_VERSION = 161,
    SKR_LD16_I_HEADER_WORDS = 162,
    SKR_LD16_I_PROFILE = 163,
    SKR_LD16_I_GENERATION = 164,
    SKR_LD16_I_FLAGS = 165,
    SKR_LD16_I_DESCRIPTOR_COUNT = 166,
    SKR_LD16_I_DESCRIPTOR_STRIDE = 167,
    SKR_LD16_I_TOTAL_USABLE_LO = 168,
    SKR_LD16_I_TOTAL_USABLE_HI = 169,
    SKR_LD16_I_GUEST_END_LO = 170,
    SKR_LD16_I_GUEST_END_HI = 171,
    SKR_LD16_I_DESCRIPTOR_CRC32C = 172,
    SKR_LD16_I_INPUT_CRC32C = 173,
    SKR_LD16_I_LEASE_GENERATION_LO = 174,
    SKR_LD16_I_LEASE_GENERATION_HI = 175,
    SKR_LD16_I_LEASE_DIGEST = 176,
    SKR_LD16_I_KERNEL_POINTER_LO = 184,
    SKR_LD16_I_KERNEL_POINTER_HI = 185,
    SKR_LD16_I_KERNEL_BYTES_LO = 186,
    SKR_LD16_I_KERNEL_BYTES_HI = 187,
    SKR_LD16_I_KERNEL_RESERVATION_LO = 188,
    SKR_LD16_I_KERNEL_RESERVATION_HI = 189,
    SKR_LD16_I_INITRAMFS_POINTER_LO = 190,
    SKR_LD16_I_INITRAMFS_POINTER_HI = 191,
    SKR_LD16_I_INITRAMFS_BYTES_LO = 192,
    SKR_LD16_I_INITRAMFS_BYTES_HI = 193,
    SKR_LD16_I_INITRAMFS_RESERVATION_LO = 194,
    SKR_LD16_I_INITRAMFS_RESERVATION_HI = 195,
    SKR_LD16_I_STORAGE_POINTER_LO = 196,
    SKR_LD16_I_STORAGE_POINTER_HI = 197,
    SKR_LD16_I_STORAGE_RESERVATION_LO = 198,
    SKR_LD16_I_STORAGE_RESERVATION_HI = 199,
    SKR_LD16_I_STORAGE_GENERATION_LO = 200,
    SKR_LD16_I_STORAGE_GENERATION_HI = 201,
    SKR_LD16_I_STOP_POINTER_LO = 202,
    SKR_LD16_I_STOP_POINTER_HI = 203,
    SKR_LD16_I_STOP_VALUE = 204,
    SKR_LD16_I_RESERVED_205 = 205,
    SKR_LD16_I_RESERVED_206 = 206,
    SKR_LD16_I_RESERVED_207 = 207
} SkrLinuxDirect16InputWord;

typedef enum SkrLinuxDirect16ReportWord {
    SKR_LD16_R_MAGIC = 0,
    SKR_LD16_R_ABI_VERSION = 1,
    SKR_LD16_R_WORD_COUNT = 2,
    SKR_LD16_R_PROFILE = 3,
    SKR_LD16_R_GENERATION = 4,
    SKR_LD16_R_STATUS = 5,
    SKR_LD16_R_FLAGS = 6,
    SKR_LD16_R_DESCRIPTOR_COUNT = 7,
    SKR_LD16_R_DESCRIPTOR_CRC32C = 8,
    SKR_LD16_R_INPUT_CRC32C = 9,
    SKR_LD16_R_TOTAL_USABLE_LO = 10,
    SKR_LD16_R_TOTAL_USABLE_HI = 11,
    SKR_LD16_R_GUEST_END_LO = 12,
    SKR_LD16_R_GUEST_END_HI = 13,
    SKR_LD16_R_BOOT_REQUIRED_END_LO = 14,
    SKR_LD16_R_BOOT_REQUIRED_END_HI = 15,
    SKR_LD16_R_INITRD_ADDRESS = 16,
    SKR_LD16_R_INITRD_BYTES = 17,
    SKR_LD16_R_E820_COUNT = 18,
    SKR_LD16_R_PD_COUNT = 19,
    SKR_LD16_R_LEASE_GENERATION_LO = 20,
    SKR_LD16_R_LEASE_GENERATION_HI = 21,
    SKR_LD16_R_LEASE_DIGEST = 22,
    SKR_LD16_R_STORAGE_GENERATION_LO = 30,
    SKR_LD16_R_STORAGE_GENERATION_HI = 31,
    SKR_LD16_R_STORAGE_STATUS = 32,
    SKR_LD16_R_MMFR0_LO = 33,
    SKR_LD16_R_MMFR0_HI = 34,
    SKR_LD16_R_PARANGE = 35,
    SKR_LD16_R_TCR_LO = 36,
    SKR_LD16_R_TCR_HI = 37,
    SKR_LD16_R_TTBR0_LO = 38,
    SKR_LD16_R_TTBR0_HI = 39,
    SKR_LD16_R_MAIR_LO = 40,
    SKR_LD16_R_MAIR_HI = 41,
    SKR_LD16_R_SCTLR_LO = 42,
    SKR_LD16_R_SCTLR_HI = 43,
    SKR_LD16_R_STACK_LEASE = 44,
    SKR_LD16_R_STACK_USABLE = 45,
    SKR_LD16_R_STACK_HIGH_WATER = 46,
    SKR_LD16_R_STACK_GUARD_OK = 47,
    SKR_LD16_R_ALLOCATION_CALLS = 48,
    SKR_LD16_R_RUNTIME_STATUS = 49,
    SKR_LD16_R_PML4 = 50,
    SKR_LD16_R_PDPT = 51,
    SKR_LD16_R_PD0 = 52,
    SKR_LD16_R_PD1 = 53,
    SKR_LD16_R_PD2 = 54,
    SKR_LD16_R_PD3 = 55,
    SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO = 56,
    SKR_LD16_R_MAXIMUM_PHYSICAL_END_HI = 57,
    SKR_LD16_R_RESERVED_START = 58,
    SKR_LD16_R_CRC32C = 127
} SkrLinuxDirect16ReportWord;

enum {
    SKR_LINUX_DIRECT16_REPORT_F_LAYOUT = 1u << 0,
    SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE = 1u << 1,
    SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB = 1u << 2,
    SKR_LINUX_DIRECT16_REPORT_F_REFERENCE_ONLY = 1u << 3,
    SKR_LINUX_DIRECT16_REPORT_F_ALLOWED = (1u << 4) - 1
};

typedef enum SkrLinuxDirect16Status {
    SKR_LINUX_DIRECT16_OK = 0,
    SKR_LINUX_DIRECT16_INVALID_ARGUMENT,
    SKR_LINUX_DIRECT16_INVALID_CONTRACT,
    SKR_LINUX_DIRECT16_CRC_MISMATCH,
    SKR_LINUX_DIRECT16_UNALIGNED,
    SKR_LINUX_DIRECT16_RANGE,
    SKR_LINUX_DIRECT16_OVERLAP,
    SKR_LINUX_DIRECT16_CAPACITY,
    SKR_LINUX_DIRECT16_IMAGE_REJECTED,
    SKR_LINUX_DIRECT16_NO_SPACE,
    SKR_LINUX_DIRECT16_MACHINE_REJECTED
} SkrLinuxDirect16Status;

typedef struct SkrLinuxDirect16RamDescriptor {
    uint64_t guest_base;
    uint64_t backing_physical;
    uint64_t bytes;
    uint32_t flags;
    uint32_t reserved;
} SkrLinuxDirect16RamDescriptor;

typedef struct SkrLinuxDirect16Inputs {
    const uint8_t *kernel;
    size_t kernel_size;
    size_t kernel_reservation_size;
    const uint8_t *initramfs;
    size_t initramfs_size;
    size_t initramfs_reservation_size;
    const volatile uint8_t *storage_service;
    size_t storage_service_reservation_size;
    uint64_t storage_generation;
    const SkrLinuxDirect16RamDescriptor *ram;
    size_t ram_count;
    uint64_t lease_generation;
    uint32_t generation;
    uint32_t flags;
    uint32_t descriptor_crc32c;
    uint32_t input_crc32c;
    uint32_t lease_digest[8];
} SkrLinuxDirect16Inputs;

typedef struct SkrLinuxDirect16PhysicalRange {
    uint64_t base;
    uint64_t bytes;
} SkrLinuxDirect16PhysicalRange;

/* A host/runtime mapping view is deliberately separate from physical lease metadata. */
typedef struct SkrLinuxDirect16BackingView {
    uint64_t backing_physical;
    uint8_t *bytes;
    size_t size;
} SkrLinuxDirect16BackingView;

typedef struct SkrLinuxDirect16E820Entry {
    uint64_t address;
    uint64_t size;
    uint32_t type;
} SkrLinuxDirect16E820Entry;

enum {
    SKR_LINUX_DIRECT16_E820_RAM = 1,
    SKR_LINUX_DIRECT16_E820_RESERVED = 2
};

typedef struct SkrLinuxDirect16PageTables {
    uint64_t pml4[512];
    uint64_t pdpt[512];
    uint64_t pd[SKR_LINUX_DIRECT16_PD_COUNT][SKR_LINUX_DIRECT16_PD_ENTRIES];
} SkrLinuxDirect16PageTables;

typedef struct SkrLinuxDirect16Layout {
    SkrLinuxDirect16RamDescriptor ram[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    size_t ram_count;
    uint64_t total_usable_bytes;
    uint64_t guest_end;
    uint64_t boot_required_end;
    uint32_t initrd_address;
    uint32_t initrd_size;
    SkrLinuxDirect16E820Entry e820[SKR_LINUX_DIRECT16_E820_MAX_ENTRIES];
    size_t e820_count;
    SkrLinuxDirect16PageTables tables;
    unsigned installer_capable;
    unsigned target_3gib;
} SkrLinuxDirect16Layout;

typedef struct SkrLinuxDirect16Report {
    uint32_t words[SKR_LINUX_DIRECT16_REPORT_WORDS];
} SkrLinuxDirect16Report;

#ifdef __cplusplus
static_assert(sizeof(SkrLinuxDirect16RamDescriptor) ==
              SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES,
              "profile16 RAM descriptor ABI size");
static_assert(SKR_LINUX_DIRECT16_STOP_WORD * sizeof(uint32_t) == 0x5c0,
              "profile16 STOP offset");
static_assert(SKR_LINUX_DIRECT16_SNAPSHOT_WORDS * sizeof(uint32_t) == 1476,
              "profile16 snapshot size");
static_assert(SKR_LINUX_DIRECT16_REPORT_CRC_WORD + 1 ==
              SKR_LINUX_DIRECT16_REPORT_WORDS,
              "profile16 report CRC is final word");
static_assert(SKR_LINUX_DIRECT16_INPUT_WORD +
                  SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS ==
              SKR_LINUX_DIRECT16_DESCRIPTOR_WORD,
              "profile16 descriptor table follows input header");
static_assert(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD +
                  SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS ==
              SKR_LINUX_DIRECT16_TELEMETRY_WORD,
              "profile16 telemetry follows descriptor table");
static_assert(SKR_LINUX_DIRECT16_TELEMETRY_WORD +
                  SKR_LINUX_DIRECT16_TELEMETRY_WORDS ==
              SKR_LINUX_DIRECT16_STOP_WORD,
              "profile16 STOP follows telemetry");
#else
_Static_assert(sizeof(SkrLinuxDirect16RamDescriptor) ==
               SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES,
               "profile16 RAM descriptor ABI size");
_Static_assert(SKR_LINUX_DIRECT16_STOP_WORD * sizeof(uint32_t) == 0x5c0,
               "profile16 STOP offset");
_Static_assert(SKR_LINUX_DIRECT16_SNAPSHOT_WORDS * sizeof(uint32_t) == 1476,
               "profile16 snapshot size");
_Static_assert(SKR_LINUX_DIRECT16_REPORT_CRC_WORD + 1 ==
               SKR_LINUX_DIRECT16_REPORT_WORDS,
               "profile16 report CRC is final word");
_Static_assert(SKR_LINUX_DIRECT16_INPUT_WORD +
                   SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS ==
               SKR_LINUX_DIRECT16_DESCRIPTOR_WORD,
               "profile16 descriptor table follows input header");
_Static_assert(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD +
                   SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS ==
               SKR_LINUX_DIRECT16_TELEMETRY_WORD,
               "profile16 telemetry follows descriptor table");
_Static_assert(SKR_LINUX_DIRECT16_TELEMETRY_WORD +
                   SKR_LINUX_DIRECT16_TELEMETRY_WORDS ==
               SKR_LINUX_DIRECT16_STOP_WORD,
               "profile16 STOP follows telemetry");
#endif

uint32_t skr_linux_direct16_load_le32(const volatile uint8_t bytes[4]);
uint64_t skr_linux_direct16_load_le64(const volatile uint8_t bytes[8]);
void skr_linux_direct16_store_le32(uint8_t bytes[4], uint32_t value);
void skr_linux_direct16_store_le64(uint8_t bytes[8], uint64_t value);
uint32_t skr_linux_direct16_crc32c(const void *bytes, size_t size);
uint32_t skr_linux_direct16_crc32c_words_le(const uint32_t *words,
                                           size_t word_count);

/* Report words are native integers in-process and canonical LE bytes on wire. */
SkrLinuxDirect16Status skr_linux_direct16_report_finalize(
    SkrLinuxDirect16Report *report);
int skr_linux_direct16_report_valid(const SkrLinuxDirect16Report *report);
SkrLinuxDirect16Status skr_linux_direct16_report_encode(
    const SkrLinuxDirect16Report *report, uint8_t *wire, size_t wire_size);
SkrLinuxDirect16Status skr_linux_direct16_report_decode(
    const volatile uint8_t *wire, size_t wire_size,
    SkrLinuxDirect16Report *report);

/*
 * Encode or decode the input block in a 4 KiB profile16 mailbox. The wire
 * representation is explicitly little-endian. The descriptor CRC covers the
 * active descriptors only. The input CRC covers all 48 header words and all
 * 16 descriptor slots with its own word treated as zero; inactive slots must
 * be zero. Runtime, asset, service and backing reservations are checked for
 * overlap before success. Failure leaves every caller-owned output unchanged.
 */
SkrLinuxDirect16Status skr_linux_direct16_encode_inputs(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
    uint8_t *mailbox, size_t mailbox_size);
SkrLinuxDirect16Status skr_linux_direct16_decode_inputs(
    uintptr_t runtime, volatile uint8_t *mailbox, size_t mailbox_size,
    SkrLinuxDirect16Inputs *inputs,
    SkrLinuxDirect16RamDescriptor descriptors[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS],
    volatile uint8_t **stop);
volatile uint8_t *skr_linux_direct16_write_stop_word(
    volatile uint8_t *mailbox, size_t mailbox_size);

/*
 * Build the phase-1 guest plan. Guest RAM is capped below 0xe0000000 and each
 * descriptor boundary is separated by a non-present gap of at least 2 MiB.
 * Runtime is the exact 2 MiB runtime reservation base. The input descriptor
 * and full-input CRC fields must match the canonical ABI2 encoding bound to
 * that runtime. Physical exclusions are owner-provided carveouts in addition
 * to runtime/staging/service spans. Failure leaves layout unchanged.
 */
SkrLinuxDirect16Status skr_linux_direct16_build_layout(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
    const SkrLinuxDirect16PhysicalRange *physical_exclusions,
    size_t exclusion_count, SkrLinuxDirect16Layout *layout);

/*
 * Mapping and scatter access require explicit caller-owned virtual views;
 * backing_physical is never cast to a host pointer. Refusal is atomic.
 */
SkrLinuxDirect16Status skr_linux_direct16_map_machine(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    SkrMachine *machine);
SkrLinuxDirect16Status skr_linux_direct16_scatter_read(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    uint64_t guest_address, void *bytes, size_t size);
SkrLinuxDirect16Status skr_linux_direct16_scatter_write(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count,
    uint64_t guest_address, const void *bytes, size_t size);
SkrLinuxDirect16Status skr_linux_direct16_scatter_zero(
    const SkrLinuxDirect16Layout *layout,
    const SkrLinuxDirect16BackingView *backing, size_t backing_count);

const char *skr_linux_direct16_status_name(SkrLinuxDirect16Status status);

#ifdef __cplusplus
}
#endif

#endif
