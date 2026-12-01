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
    SKR_X86_LIFT_INSTRUCTION_LIMIT
} SkrX86LiftEnd;

typedef struct SkrX86LiftResult {
    UsirStatus status;
    SkrX86LiftEnd end;
    size_t bytes_consumed;
    size_t instruction_count;
    size_t stop_offset;
    uint8_t stop_opcode;
    uint32_t fallthrough_pc;
    uint32_t branch_pc;
} SkrX86LiftResult;

/*
 * Lift a bounded IA-32 basic-block prefix into USIR.
 *
 * The current verified subset is deliberately small: MOV r32,imm32,
 * register-register MOV/ADD/SUB/XOR/AND/OR/CMP/TEST, immediate-EAX forms,
 * and relative JMP/Jcc block exits. Unsupported instructions after a lifted
 * prefix dispatch back to the legacy interpreter at their original PC.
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
