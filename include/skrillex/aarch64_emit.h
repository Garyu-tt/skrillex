/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_AARCH64_EMIT_H
#define SKRILLEX_AARCH64_EMIT_H

#include "skrillex/usir.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Minimal executable AArch64 backend for straight-line scalar USIR.
 *
 * The generated code is a no-argument AAPCS64 function. SSA values occupy
 * caller-saved x1..x17, and RETURN moves an i32/i64 value to w0/x0 before
 * emitting RET. The byte stream is always little-endian, independently of
 * the host byte order.
 */
#define SKR_AARCH64_MAX_SSA_VALUES 17u
#define SKR_AARCH64_MACHINE_MAX_SSA_VALUES 4095u

typedef enum SkrAarch64EmitStatus {
    SKR_AARCH64_EMIT_OK = 0,
    SKR_AARCH64_EMIT_INVALID_ARGUMENT,
    SKR_AARCH64_EMIT_INVALID_PROGRAM,
    SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
    SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
    SKR_AARCH64_EMIT_UNSUPPORTED_FORM,
    SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
    SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL
} SkrAarch64EmitStatus;

typedef struct SkrAarch64EmitResult {
    SkrAarch64EmitStatus status;
    size_t code_size;
    size_t instruction_count;
    size_t failing_instruction;
    UsirOpcode failing_opcode;
    char error[192];
} SkrAarch64EmitResult;

/*
 * Buffer contract shared by both emitter entry points:
 *
 * - output == NULL is valid only with output_capacity == 0 and requests a
 *   sizing-only pass.
 * - output != NULL with output_capacity == 0 is a valid buffer that is too
 *   small; output == NULL with nonzero capacity is an invalid argument.
 * - If output_capacity is too small, no output bytes are written and a
 *   non-NULL result reports the required code_size.
 * - result may be NULL. The returned SkrAarch64EmitStatus is authoritative;
 *   when result is supplied its diagnostic fields are reset on each call.
 */
SkrAarch64EmitStatus skr_aarch64_emit(const UsirProgram *program,
                                      uint8_t *output,
                                      size_t output_capacity,
                                      SkrAarch64EmitResult *result);

/*
 * Stateful ABI for lifted guest blocks.
 *
 * The generated function has the signature below, requires a non-null
 * machine, and returns a UsirStatus in w0 (OK, UNDEFINED_VALUE, or
 * MEMORY_FAULT for the supported subset). It keeps the machine pointer in x17
 * and stores scalar SSA values in a bounded, 16-byte-aligned stack spill frame.
 * It accepts i32/i64 scalar register, arithmetic, flag, and dispatch
 * operations plus checked i8/i16/i32/i64 LOAD/STORE through the flat machine
 * memory window. Memory bytes are assembled explicitly in little-endian order,
 * so unaligned guest addresses are supported without unaligned host word
 * accesses. Before executing the block it clears
 * machine->exception and machine->exited, matching usir_execute(). Every exit
 * restores SP. The caller owns executable-memory permissions and instruction
 * cache synchronization.
 */
typedef UsirStatus (*SkrAarch64MachineFunction)(UsirMachine *machine);

SkrAarch64EmitStatus skr_aarch64_emit_machine(
    const UsirProgram *program,
    uint8_t *output,
    size_t output_capacity,
    SkrAarch64EmitResult *result);

int skr_aarch64_opcode_is_supported(UsirOpcode opcode);
int skr_aarch64_machine_opcode_is_supported(UsirOpcode opcode);
const char *skr_aarch64_emit_status_name(SkrAarch64EmitStatus status);

#ifdef __cplusplus
}
#endif

#endif
