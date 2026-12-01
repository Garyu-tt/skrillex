/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_RUN_H
#define SKRILLEX_X64_RUN_H

#include "skrillex/native_code.h"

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
    SKR_X64_RUN_EXECUTION_FAILED
} SkrX64RunStatus;

typedef struct SkrX64RunResult {
    UsirMachine machine;
    uint64_t guest_pc;
    size_t instructions;
    size_t native_blocks;
    size_t cache_hits;
    unsigned stop_opcode;
    UsirStatus ir_status;
    SkrNativeCodeStatus native_status;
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
const char *skr_x64_run_status_name(SkrX64RunStatus status);

#endif
