/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_DIRECT_H
#define SKRILLEX_LINUX_DIRECT_H

#include <stddef.h>
#include <stdint.h>
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
#include "skrillex/native_stage_clock.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SKR_LINUX_DIRECT_PROFILE = 14,
    SKR_LINUX_DIRECT_REPORT_WORDS = 87,
    SKR_LINUX_DIRECT_REPORT_CRC_WORD = 86,
    SKR_LINUX_DIRECT_GUEST_BYTES = 0x05000000,
    SKR_LINUX_DIRECT_INSTRUCTION_BUDGET = 600000,
    SKR_LINUX_DIRECT_RUNTIME_BYTES = 0x00200000,
    SKR_LINUX_DIRECT_MAILBOX_OFFSET = 0x1000,
    SKR_LINUX_DIRECT_INPUT_WORD = 96,
    SKR_LINUX_DIRECT_INPUT_WORDS = 24,
    SKR_LINUX_DIRECT_PROGRESS_WORD = 88,
    SKR_LINUX_DIRECT_PROGRESS_WORDS = 8,
    SKR_LINUX_DIRECT_RUNTIME_WORD = 120,
    SKR_LINUX_DIRECT_STOP_WORD = 136,
    SKR_LINUX_DIRECT_STACK_LEASE_BYTES = 0x000f0000,
    SKR_LINUX_DIRECT_STACK_GUARD_BYTES = 0x00001000,
    SKR_LINUX_DIRECT_STACK_USABLE_BYTES = 0x000ef000
};

#define SKR_LINUX_DIRECT_REPORT_MAGIC UINT32_C(0x34524b53) /* "SKR4" */
#define SKR_LINUX_DIRECT_INPUT_MAGIC UINT32_C(0x3431444c)  /* "LD14" */
#define SKR_LINUX_DIRECT_PROGRESS_MAGIC UINT32_C(0x3250444c) /* "LDP2" */
#define SKR_LINUX_DIRECT_STOP_VALUE UINT32_C(0x504f5453)   /* "STOP" */

typedef enum SkrLinuxDirectInputWord {
    SKR_LD_I_MAGIC = 96,
    SKR_LD_I_ABI_VERSION = 97,
    SKR_LD_I_WORD_COUNT = 98,
    SKR_LD_I_PROFILE = 99,
    SKR_LD_I_GENERATION = 100,
    SKR_LD_I_FLAGS = 101,
    SKR_LD_I_KERNEL_POINTER_LO = 102,
    SKR_LD_I_KERNEL_POINTER_HI = 103,
    SKR_LD_I_KERNEL_BYTES_LO = 104,
    SKR_LD_I_KERNEL_BYTES_HI = 105,
    SKR_LD_I_INITRAMFS_POINTER_LO = 106,
    SKR_LD_I_INITRAMFS_POINTER_HI = 107,
    SKR_LD_I_INITRAMFS_BYTES_LO = 108,
    SKR_LD_I_INITRAMFS_BYTES_HI = 109,
    SKR_LD_I_GUEST_POINTER_LO = 110,
    SKR_LD_I_GUEST_POINTER_HI = 111,
    SKR_LD_I_GUEST_BYTES_LO = 112,
    SKR_LD_I_GUEST_BYTES_HI = 113,
    SKR_LD_I_STOP_POINTER_LO = 114,
    SKR_LD_I_STOP_POINTER_HI = 115,
    SKR_LD_I_STOP_VALUE = 116,
    SKR_LD_I_RESERVED_117 = 117,
    SKR_LD_I_RESERVED_118 = 118,
    SKR_LD_I_RESERVED_119 = 119
} SkrLinuxDirectInputWord;

typedef enum SkrLinuxDirectRuntimeWord {
    SKR_LD_RT_STATE = 120,
    SKR_LD_RT_CURRENT_EL = 121,
    SKR_LD_RT_EXCEPTION = 122,
    SKR_LD_RT_ESR_LO = 123,
    SKR_LD_RT_ESR_HI = 124,
    SKR_LD_RT_ELR_OFFSET_LO = 125,
    SKR_LD_RT_ELR_OFFSET_HI = 126,
    SKR_LD_RT_FAR_LO = 127,
    SKR_LD_RT_FAR_HI = 128,
    SKR_LD_RT_STACK_LEASE = 129,
    SKR_LD_RT_STACK_USABLE = 130,
    SKR_LD_RT_STACK_HIGH_WATER = 131,
    SKR_LD_RT_STACK_GUARD_OK = 132,
    SKR_LD_RT_ALLOCATION_CALLS = 133,
    SKR_LD_RT_STATUS = 134,
    SKR_LD_RT_REPORT_CRC32C = 135
} SkrLinuxDirectRuntimeWord;

typedef enum SkrLinuxDirectRuntimeState {
    SKR_LINUX_DIRECT_RUNTIME_ENTRY = 1,
    SKR_LINUX_DIRECT_RUNTIME_INPUT_ACCEPTED = 2,
    SKR_LINUX_DIRECT_RUNTIME_RUNNING = 3,
    SKR_LINUX_DIRECT_RUNTIME_REPORT_FINALIZED = 4,
    SKR_LINUX_DIRECT_RUNTIME_STOP_REQUESTED = 5,
    SKR_LINUX_DIRECT_RUNTIME_INPUT_REJECTED = 0x100,
    SKR_LINUX_DIRECT_RUNTIME_EXCEPTION = 0x101,
    SKR_LINUX_DIRECT_RUNTIME_ICACHE_REJECTED = 0x102,
    SKR_LINUX_DIRECT_RUNTIME_CACHE_MMU_REJECTED = 0x103
} SkrLinuxDirectRuntimeState;

#ifdef SKR_LINUX_DIRECT_PROGRESS
typedef enum SkrLinuxDirectProgressPhase {
    SKR_LINUX_DIRECT_PROGRESS_RUNTIME_ENTRY = 1,
    SKR_LINUX_DIRECT_PROGRESS_ICACHE_READY,
    SKR_LINUX_DIRECT_PROGRESS_CALL_BOUNDARY,
    SKR_LINUX_DIRECT_PROGRESS_REPORT_INITIALIZED,
    SKR_LINUX_DIRECT_PROGRESS_HASH_BEGIN,
    SKR_LINUX_DIRECT_PROGRESS_HASH_PROGRESS,
    SKR_LINUX_DIRECT_PROGRESS_HASH_DONE,
    SKR_LINUX_DIRECT_PROGRESS_GUEST_ZERO_PROGRESS,
    SKR_LINUX_DIRECT_PROGRESS_GUEST_ZERO_DONE,
    SKR_LINUX_DIRECT_PROGRESS_KERNEL_COPY_PROGRESS,
    SKR_LINUX_DIRECT_PROGRESS_LAYOUT_DONE,
    SKR_LINUX_DIRECT_PROGRESS_RUNNER_BEGIN,
    SKR_LINUX_DIRECT_PROGRESS_RUNNER,
    SKR_LINUX_DIRECT_PROGRESS_RUNNER_RETURN,
    SKR_LINUX_DIRECT_PROGRESS_FINALIZE,
    SKR_LINUX_DIRECT_PROGRESS_ICACHE_FAILED,
#ifdef SKR_LINUX_DIRECT_CACHE_MMU
    SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_BEGIN = 17,
    SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_READY = 18,
    SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_FAILED = 19
#endif
} SkrLinuxDirectProgressPhase;

#ifdef SKR_LINUX_DIRECT_CACHE_MMU
#define SKR_LINUX_DIRECT_PROGRESS_LAST \
    SKR_LINUX_DIRECT_PROGRESS_CACHE_MMU_FAILED
#else
#define SKR_LINUX_DIRECT_PROGRESS_LAST \
    SKR_LINUX_DIRECT_PROGRESS_ICACHE_FAILED
#endif

typedef struct SkrLinuxDirectProgress {
    uint32_t phase;
    uint32_t runner_status;
    uint64_t retired;
    uint32_t runner_calls;
    uint32_t heartbeat;
    uint64_t rip;
} SkrLinuxDirectProgress;

typedef void (*SkrLinuxDirectProgressObserver)(
    void *context, const SkrLinuxDirectProgress *progress);
#endif

typedef enum SkrLinuxDirectStatus {
    SKR_LINUX_DIRECT_NOT_RUN = 0,
    SKR_LINUX_DIRECT_PASS = 1,
    SKR_LINUX_DIRECT_INVALID_ARGUMENT = 0x100,
    SKR_LINUX_DIRECT_HASH_MISMATCH,
    SKR_LINUX_DIRECT_IMAGE_REJECTED,
    SKR_LINUX_DIRECT_LAYOUT_REJECTED,
    SKR_LINUX_DIRECT_MACHINE_REJECTED,
    SKR_LINUX_DIRECT_RUNNER_STOP,
    SKR_LINUX_DIRECT_NO_PROGRESS,
    SKR_LINUX_DIRECT_BUDGET_EXHAUSTED,
    SKR_LINUX_DIRECT_PREDICATE_FAILED
} SkrLinuxDirectStatus;

typedef enum SkrLinuxDirectStopReason {
    SKR_LINUX_DIRECT_STOP_NONE = 0,
    SKR_LINUX_DIRECT_STOP_REQUESTED_CHECKPOINT = 1,
    SKR_LINUX_DIRECT_STOP_RUNNER = 2,
    SKR_LINUX_DIRECT_STOP_NO_PROGRESS = 3,
    SKR_LINUX_DIRECT_STOP_BUDGET = 4
} SkrLinuxDirectStopReason;

typedef enum SkrLinuxDirectReportWord {
    SKR_LD_R_MAGIC = 0,
    SKR_LD_R_ABI_VERSION = 1,
    SKR_LD_R_WORD_COUNT = 2,
    SKR_LD_R_HEADER_WORDS = 3,
    SKR_LD_R_PROFILE = 4,
    SKR_LD_R_STATUS = 5,
    SKR_LD_R_STOP_REASON = 6,
    SKR_LD_R_FLAGS = 7,
    SKR_LD_R_BUDGET = 8,
    SKR_LD_R_RETIRED_LO = 9,
    SKR_LD_R_RETIRED_HI = 10,
    SKR_LD_R_RUNNER_CALLS = 11,
    SKR_LD_R_RUNNER_STATUS = 12,
    SKR_LD_R_RUN_MODE = 13,
    SKR_LD_R_CACHE_ENTRIES = 14,
    SKR_LD_R_GENERATION = 15,
    SKR_LD_R_PAGE_FAULT_SEEN = 16,
    SKR_LD_R_EXCEPTION_VECTOR = 17,
    SKR_LD_R_EXCEPTION_ENTRIES = 18,
    SKR_LD_R_INTERRUPT_STATUS = 19,
    SKR_LD_R_CR2_LO = 20,
    SKR_LD_R_CR2_HI = 21,
    SKR_LD_R_PAGE_FAULT_ACTIVE = 22,
    SKR_LD_R_PAGE_FAULT_RETURN_RSP_LO = 23,
    SKR_LD_R_PAGE_FAULT_RETURN_RSP_HI = 24,
    SKR_LD_R_PENDING_EXCEPTION = 25,
    SKR_LD_R_STOP_OPCODE = 26,
    SKR_LD_R_IR_STATUS = 27,
    SKR_LD_R_MMU_STATUS = 28,
    SKR_LD_R_MEMORY_STATUS = 29,
    SKR_LD_R_RIP_LO = 30,
    SKR_LD_R_RIP_HI = 31,
    SKR_LD_R_RSP_LO = 32,
    SKR_LD_R_RSP_HI = 33,
    SKR_LD_R_RFLAGS_LO = 34,
    SKR_LD_R_STOP_BYTES = 35,
    SKR_LD_R_ELF4 = 36,
    SKR_LD_R_EXPECTED_ELF4 = 37,
    SKR_LD_R_EXPECTED_CR2_LO = 38,
    SKR_LD_R_EXPECTED_CR2_HI = 39,
    SKR_LD_R_KERNEL_SHA256 = 40,
    SKR_LD_R_INITRAMFS_SHA256 = 48,
    SKR_LD_R_KERNEL_BYTES = 56,
    SKR_LD_R_PROTECTED_OFFSET = 57,
    SKR_LD_R_PROTECTED_BYTES = 58,
    SKR_LD_R_ENTRY_OFFSET = 59,
    SKR_LD_R_KERNEL_BASE = 60,
    SKR_LD_R_KERNEL_END = 61,
    SKR_LD_R_INIT_SIZE = 62,
    SKR_LD_R_KERNEL_RESERVATION_END = 63,
    SKR_LD_R_INITRAMFS_BASE = 64,
    SKR_LD_R_INITRAMFS_BYTES = 65,
    SKR_LD_R_INITRAMFS_END = 66,
    SKR_LD_R_GUEST_BASE = 67,
    SKR_LD_R_GUEST_BYTES = 68,
    SKR_LD_R_GUEST_END = 69,
    SKR_LD_R_LOW_RAM_BASE = 70,
    SKR_LD_R_LOW_RAM_END = 71,
    SKR_LD_R_RESERVED_BASE = 72,
    SKR_LD_R_RESERVED_END = 73,
    SKR_LD_R_HIGH_RAM_BASE = 74,
    SKR_LD_R_HIGH_RAM_END = 75,
    SKR_LD_R_PML4 = 76,
    SKR_LD_R_PDPT = 77,
    SKR_LD_R_PD = 78,
    SKR_LD_R_GDT = 79,
    SKR_LD_R_STACK = 80,
    SKR_LD_R_BOOT_PARAMS = 81,
    SKR_LD_R_COMMAND_LINE = 82,
    SKR_LD_R_RESERVED_83 = 83,
    SKR_LD_R_RESERVED_84 = 84,
    SKR_LD_R_RESERVED_85 = 85,
    SKR_LD_R_CRC32C = 86
} SkrLinuxDirectReportWord;

enum {
    SKR_LINUX_DIRECT_F_HASHES = 1u << 0,
    SKR_LINUX_DIRECT_F_LAYOUT = 1u << 1,
    SKR_LINUX_DIRECT_F_PAGE_FAULT = 1u << 2,
    SKR_LINUX_DIRECT_F_ELF4 = 1u << 3,
    SKR_LINUX_DIRECT_F_NO_PENDING = 1u << 4,
    SKR_LINUX_DIRECT_F_CHECKPOINT = 1u << 5,
    SKR_LINUX_DIRECT_F_BOUNDED = 1u << 6,
    SKR_LINUX_DIRECT_F_REFERENCE = 1u << 7,
    SKR_LINUX_DIRECT_F_CACHE_ZERO = 1u << 8,
    SKR_LINUX_DIRECT_F_NATIVE = 1u << 9,
    SKR_LINUX_DIRECT_F_REFERENCE_PASS_MASK =
        SKR_LINUX_DIRECT_F_HASHES | SKR_LINUX_DIRECT_F_LAYOUT |
        SKR_LINUX_DIRECT_F_PAGE_FAULT | SKR_LINUX_DIRECT_F_ELF4 |
        SKR_LINUX_DIRECT_F_NO_PENDING | SKR_LINUX_DIRECT_F_CHECKPOINT |
        SKR_LINUX_DIRECT_F_BOUNDED | SKR_LINUX_DIRECT_F_REFERENCE |
        SKR_LINUX_DIRECT_F_CACHE_ZERO,
    SKR_LINUX_DIRECT_F_NATIVE_PASS_MASK =
        SKR_LINUX_DIRECT_F_HASHES | SKR_LINUX_DIRECT_F_LAYOUT |
        SKR_LINUX_DIRECT_F_PAGE_FAULT | SKR_LINUX_DIRECT_F_ELF4 |
        SKR_LINUX_DIRECT_F_NO_PENDING | SKR_LINUX_DIRECT_F_CHECKPOINT |
        SKR_LINUX_DIRECT_F_BOUNDED | SKR_LINUX_DIRECT_F_CACHE_ZERO |
        SKR_LINUX_DIRECT_F_NATIVE,
    /* Source-compatible name for the established reference ABI. */
    SKR_LINUX_DIRECT_F_PASS_MASK = SKR_LINUX_DIRECT_F_REFERENCE_PASS_MASK
};

typedef struct SkrLinuxDirectInputs {
    const uint8_t *kernel;
    size_t kernel_size;
    const uint8_t *initramfs;
    size_t initramfs_size;
    uint8_t *guest;
    size_t guest_size;
    uint32_t generation;
} SkrLinuxDirectInputs;

typedef struct SkrLinuxDirectReport {
    uint32_t words[SKR_LINUX_DIRECT_REPORT_WORDS];
} SkrLinuxDirectReport;

SkrLinuxDirectStatus skr_linux_direct_elf4(const SkrLinuxDirectInputs *inputs,
                                           SkrLinuxDirectReport *report);
#ifdef SKR_LINUX_DIRECT_PROGRESS
SkrLinuxDirectStatus skr_linux_direct_elf4_progress(
    const SkrLinuxDirectInputs *inputs, SkrLinuxDirectReport *report,
    SkrLinuxDirectProgressObserver observer, void *observer_context);
#ifdef SKR_X64_NATIVE_PROFILE
/* Separate terminal diagnostic extension, outside the legacy 137 words. */
#define SKR_LD_PROFILE_OFFSET 0x400u
#define SKR_LD_PROFILE_WORDS 40u
#define SKR_LD_PROFILE_MAGIC UINT32_C(0x3150444c)
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
#define SKR_LD_TIMING_OFFSET 0x600u
#define SKR_LD_TIMING_WORDS 25u
void skr_linux_direct_timing_observe(void *context,const SkrStageClock *timing);
#endif
#ifdef SKR_X64_NATIVE_PROFILE_LIVE
#define SKR_LD_LIVE_OFFSET 0x500u
#define SKR_LD_LIVE_WORDS 44u
#define SKR_LD_LIVE_MAGIC UINT32_C(0x3156504c)
/* Single producer, invoked only at completed runner boundaries. */
void skr_linux_direct_live_observe(void *context,const uint8_t *profile,
                                   size_t capacity,uint32_t generation);
#endif
SkrLinuxDirectStatus skr_linux_direct_elf4_profile(
    const SkrLinuxDirectInputs *inputs,SkrLinuxDirectReport *report,
    SkrLinuxDirectProgressObserver observer,void *observer_context,
    uint8_t *profile,size_t capacity);
#endif
void skr_linux_direct_progress_encode(
    uint32_t words[SKR_LINUX_DIRECT_PROGRESS_WORDS], uint32_t sequence,
    const SkrLinuxDirectProgress *progress);
int skr_linux_direct_progress_valid(
    const uint32_t words[SKR_LINUX_DIRECT_PROGRESS_WORDS]);
int skr_linux_direct_progress_newer(
    const uint32_t previous[SKR_LINUX_DIRECT_PROGRESS_WORDS],
    const uint32_t current[SKR_LINUX_DIRECT_PROGRESS_WORDS]);
int skr_linux_direct_progress_return_due(
    size_t call_budget, uint32_t runner_calls, uint32_t runner_status);
#endif
uint32_t skr_linux_direct_report_crc32c(const uint32_t *words, size_t word_count);
int skr_linux_direct_report_valid(const SkrLinuxDirectReport *report);
int skr_linux_direct_report_passed(const SkrLinuxDirectReport *report);
const char *skr_linux_direct_status_name(SkrLinuxDirectStatus status);
int skr_linux_direct_runtime_decode_inputs(
    uintptr_t runtime, const volatile uint32_t *mailbox,
    SkrLinuxDirectInputs *inputs, volatile uint32_t **stop);
volatile uint32_t *skr_linux_direct_runtime_write_stop_word(
    volatile uint32_t *mailbox);
SkrLinuxDirectStatus skr_linux_direct_runtime_apply_stack_evidence(
    SkrLinuxDirectReport *report, int guard_ok, size_t high_water);

#ifdef __cplusplus
}
#endif

#endif
