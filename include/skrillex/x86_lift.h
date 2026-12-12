/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X86_LIFT_H
#define SKRILLEX_X86_LIFT_H

#include "skrillex/usir.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SkrX86LiftEnd {
    SKR_X86_LIFT_INPUT_END = 0,
    SKR_X86_LIFT_DIRECT_BRANCH,
    SKR_X86_LIFT_CONDITIONAL_BRANCH,
    SKR_X86_LIFT_INTERPRETER_FALLBACK,
    SKR_X86_LIFT_INSTRUCTION_LIMIT,
    SKR_X86_LIFT_MEMORY_BOUNDARY,
    SKR_X86_LIFT_MEMORY_INSTRUCTION
} SkrX86LiftEnd;

#define SKR_X86_NO_ADDRESS_REGISTER 8u

/*
 * The effective address is displacement + base + (index << scale_shift),
 * modulo 2^32. An absent register contributes zero.
 */
typedef struct SkrX86MemoryAccess {
    uint32_t displacement;
    uint8_t base_register;
    uint8_t index_register;
    uint8_t scale_shift;
    uint8_t width;
    uint8_t is_store;
} SkrX86MemoryAccess;

typedef struct SkrX86LiftResult {
    UsirStatus status;
    SkrX86LiftEnd end;
    size_t bytes_consumed;
    size_t instruction_count;
    size_t stop_offset;
    uint8_t stop_opcode;
    uint32_t fallthrough_pc;
    uint32_t branch_pc;
    /* Width is zero unless the block contains one isolated memory access. */
    SkrX86MemoryAccess memory_access;
} SkrX86LiftResult;

/*
 * Lift a bounded IA-32 basic-block prefix into USIR.
 *
 * The unprefixed 32-bit subset includes MOV register, immediate and memory
 * forms, LEA, register-register ADD/SUB/XOR/AND/OR/CMP/TEST, immediate-EAX
 * forms, and relative JMP/Jcc. Each memory instruction forms its own block.
 * A prior prefix dispatches to that instruction's PC without consuming it.
 * Unsupported instructions after a lifted prefix dispatch to their original
 * PC for the legacy interpreter.
 */
UsirStatus skr_x86_lift_block(const uint8_t *code,
                              size_t code_size,
                              uint32_t guest_pc,
                              UsirProgram *program,
                              SkrX86LiftResult *result);

const char *skr_x86_lift_end_name(SkrX86LiftEnd end);

#ifdef __cplusplus
}
#endif

#endif
