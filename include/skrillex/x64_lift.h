/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_LIFT_H
#define SKRILLEX_X64_LIFT_H

#include "skrillex/usir.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_MAX_BLOCK_INSTRUCTIONS 64u

typedef enum SkrX64LiftEnd {
    SKR_X64_LIFT_INPUT_END = 0,
    SKR_X64_LIFT_DIRECT_BRANCH,
    SKR_X64_LIFT_CONDITIONAL_BRANCH,
    SKR_X64_LIFT_RETURN,
    SKR_X64_LIFT_UNSUPPORTED,
    SKR_X64_LIFT_INSTRUCTION_LIMIT
} SkrX64LiftEnd;

typedef struct SkrX64LiftResult {
    UsirStatus status;
    SkrX64LiftEnd end;
    size_t bytes_consumed;
    size_t instruction_count;
    size_t stop_offset;
    uint8_t stop_opcode;
    uint64_t fallthrough_pc;
    uint64_t branch_pc;
} SkrX64LiftResult;

/*
 * Lift a bounded x86-64 register-only block into an initialized USIR program.
 * Supported forms include 32/64-bit MOV, ADD, SUB, AND, OR and XOR, direct
 * relative JMP/Jcc and NOP. The register array follows x86 encoding order.
 * A 32-bit register write zero-extends to the full 64-bit guest register.
 *
 * Unprefixed near RET (C3) marks completion of a freestanding entry point.
 * The block dispatches to the following PC and leaves RAX as the result.
 * This entry contract does not read or advance a guest stack.
 *
 * An unsupported or truncated instruction after a valid prefix dispatches
 * to the first unhandled guest PC. With no valid prefix the result is
 * USIR_STATUS_UNSUPPORTED and the program is empty. stop_offset and
 * stop_opcode identify the point where lifting stopped, including the first
 * byte of a terminating branch or return. At input end stop_opcode is zero.
 * fallthrough_pc is the next sequential address. branch_pc is the address
 * used by a taken branch or the sequential address for other endings.
 * Addresses retain their full 64-bit width.
 */
UsirStatus skr_x64_lift_block(const uint8_t *code, size_t code_size,
                            uint64_t guest_pc, UsirProgram *program,
                            SkrX64LiftResult *result);

#ifdef __cplusplus
}
#endif

#endif
