/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_RUN_H
#define SKRILLEX_X64_RUN_H

#include "skrillex/native_code.h"
#include "skrillex/machine.h"
#include "skrillex/x64_mmu.h"

typedef enum SkrX64RunMode {
    SKR_X64_RUN_REFERENCE = 0,
    SKR_X64_RUN_NATIVE
} SkrX64RunMode;

typedef enum SkrX64RunStatus {
    SKR_X64_RUN_OK = 0,
    SKR_X64_RUN_INVALID_ARGUMENT,
    SKR_X64_RUN_NATIVE_UNAVAILABLE,
    SKR_X64_RUN_OUT_OF_MEMORY,
    SKR_X64_RUN_INVALID_PC,
    SKR_X64_RUN_UNSUPPORTED_GUEST,
    SKR_X64_RUN_BUDGET_EXHAUSTED,
    SKR_X64_RUN_TRANSLATION_FAILED,
    SKR_X64_RUN_EXECUTION_FAILED,
    SKR_X64_RUN_MEMORY_FAULT,
    SKR_X64_RUN_PAGE_FAULT
} SkrX64RunStatus;

typedef struct SkrX64RunResult {
    UsirMachine machine;
    uint64_t guest_pc;
    size_t instructions;
    size_t native_blocks;
    size_t cache_hits;
    size_t invalidated_blocks;
    size_t mmio_accesses;
    uint64_t memory_address;
    uint8_t memory_width;
    unsigned stop_opcode;
    UsirStatus ir_status;
    SkrNativeCodeStatus native_status;
    SkrMachineStatus memory_status;
    SkrX64MmuStatus mmu_status;
    SkrX64MmuResult mmu;
} SkrX64RunResult;

/*
 * Run an immutable, contiguous freestanding AMD64 code span from guest entry.
 * Registers and flags start at zero. A near RET completes this entry routine
 * with RAX as its result. Native mode propagates failures. No guest stack,
 * memory access or operating system services are provided by this entry point.
 */
SkrX64RunStatus skr_x64_run_code(const uint8_t *code, size_t code_size,
                                 uint64_t code_start, uint64_t entry,
                                 size_t instruction_budget, SkrX64RunMode mode,
                                 SkrX64RunResult *result);

/*
 * Use a serialized physical bus for instruction fetch and staged data access.
 * The executable interval must be contained in one RAM mapping. Data MOV
 * accesses can target RAM only. Pass NULL for zero-initialized registers.
 */
SkrX64RunStatus skr_x64_run_machine(const SkrMachine *machine,
                                    uint64_t code_start, size_t code_size,
                                    uint64_t entry,
                                    const uint64_t initial_registers[16],
                                    size_t instruction_budget, SkrX64RunMode mode,
                                    SkrX64RunResult *result);

/*
 * Opt in to serialized device access in the flat Machine profile. An isolated
 * MOV to or from MMIO is a checked bus operation. Native fragments are used
 * for RAM and register blocks only. CPU and DMA activity must be serialized.
 */
SkrX64RunStatus skr_x64_run_machine_io(const SkrMachine *machine,
                                       uint64_t code_start, size_t code_size,
                                       uint64_t entry,
                                       const uint64_t initial_registers[16],
                                       size_t instruction_budget, SkrX64RunMode mode,
                                       SkrX64RunResult *result);

/*
 * Execute a bounded linear code interval through four-level guest paging.
 * Decoding probes without A/D effects. Execution sets Accessed on selected
 * fetch pages and on checked operands, and Dirty on write leaves. A RAM
 * operand and the corresponding paging changes are staged across both
 * spans before any write. MMIO uses one translated page and updates paging
 * entries before the serialized device callback. No TLB is used.
 * On PAGE_FAULT, guest_pc is the instruction start and mmu.linear_address
 * identifies the failing fetch or data address.
 */
SkrX64RunStatus skr_x64_run_machine_paged(const SkrMachine *machine,
                                          const SkrX64MmuConfig *paging,
                                          unsigned cpl, uint64_t code_start,
                                          size_t code_size, uint64_t entry,
                                          const uint64_t initial_registers[16],
                                          size_t instruction_budget, SkrX64RunMode mode,
                                          SkrX64RunResult *result);
const char *skr_x64_run_status_name(SkrX64RunStatus status);

#endif
