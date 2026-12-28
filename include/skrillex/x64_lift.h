/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X64_LIFT_H
#define SKRILLEX_X64_LIFT_H

#include "skrillex/usir.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_MAX_BLOCK_INSTRUCTIONS 64u
#define SKR_X64_NO_ADDRESS_REGISTER 16u

typedef enum SkrX64LiftEnd {
    SKR_X64_LIFT_INPUT_END = 0,
    SKR_X64_LIFT_DIRECT_BRANCH,
    SKR_X64_LIFT_CONDITIONAL_BRANCH,
    SKR_X64_LIFT_RETURN,
    SKR_X64_LIFT_UNSUPPORTED,
    SKR_X64_LIFT_INSTRUCTION_LIMIT,
    SKR_X64_LIFT_MEMORY_BOUNDARY,
    SKR_X64_LIFT_MEMORY_INSTRUCTION,
    SKR_X64_LIFT_SYSCALL
} SkrX64LiftEnd;

typedef enum SkrX64AddressSegment {
    SKR_X64_ADDRESS_FLAT = 0,
    SKR_X64_ADDRESS_FS,
    SKR_X64_ADDRESS_GS
} SkrX64AddressSegment;

/*
 * The effective offset is displacement + base + (index << scale_shift),
 * modulo 2^64. An absent register contributes zero. RIP-relative plans
 * include the following RIP in displacement and have no base register.
 * A bit string adds width * floor(signed bit offset / (8 * width)).
 * The bit offset comes from the low operand-width bits of data_register.
 * The machine supplies the register state immediately before the access.
 * System Mode applies the selected segment base when checking linear memory
 * and gives isolated FS/GS and bit-string instructions an operand buffer at
 * address zero.
 */
enum { SKR_X64_MEMORY_ATOMIC = 2 };

typedef struct SkrX64MemoryAccess {
    uint64_t displacement;
    uint8_t base_register;
    uint8_t index_register;
    uint8_t scale_shift;
    uint8_t width;
    uint8_t is_store;
    uint8_t data_register;
    uint8_t segment;
    /* Reads the RAM operand before its staged store: 1, or
     * SKR_X64_MEMORY_ATOMIC for LOCK and for XCHG with memory. */
    uint8_t is_read_modify_write;
    uint8_t register_shift; /* Eight for AH, CH, DH or BH. */
    uint8_t is_immediate_store;
    uint8_t is_read_only_alu; /* The ALU instruction consumes a checked RAM read. */
    uint8_t load_register_width; /* Widening destination bytes, or zero for an ordinary access. */
    uint8_t load_sign_extend;
    uint8_t is_bit_string; /* Word/dword/qword RAM operand with a signed bit offset in data_register. */
    uint8_t is_ram_only; /* This operand cannot be dispatched to an MMIO device. */
    uint8_t address32; /* Truncate the effective offset before adding FS/GS. */
    uint64_t store_value; /* Immediate operand at the destination width. */
} SkrX64MemoryAccess;

typedef struct SkrX64LiftResult {
    UsirStatus status;
    SkrX64LiftEnd end;
    size_t bytes_consumed;
    size_t instruction_count;
    size_t stop_offset;
    uint8_t stop_opcode;
    uint8_t needs_more; /* incomplete encoding at stop_offset */
    uint64_t fallthrough_pc;
    uint64_t branch_pc;
    /* Width is zero unless the block contains one isolated memory access. */
    SkrX64MemoryAccess memory_access;
} SkrX64LiftResult;

/*
 * Lift a bounded x86-64 block into an initialized USIR program. Supported
 * forms include 32/64-bit register integer operations, direct relative
 * JMP/Jcc, NOP, MOV and widening moves, and checked RAM read-modify-write integer operations.
 * Narrow MOV preserves the destination bits outside the operand.
 * A 32-bit register write zero-extends to the full 64-bit guest register.
 * The register array follows x86 encoding order. Each memory instruction
 * forms its own block. A preceding block dispatches to it without consuming
 * the instruction. Memory offsets use the 64-bit ModR/M and SIB encodings
 * without legacy prefixes, segment overrides, or address-size overrides.
 *
 * Unprefixed near RET (C3) marks completion of a freestanding entry point.
 * The block dispatches to the following PC and leaves RAX as the result.
 * This entry contract does not read or advance a guest stack.
 *
 * An unsupported or truncated instruction after a valid prefix dispatches
 * to the first unhandled guest PC. With no valid prefix the result is
 * USIR_STATUS_UNSUPPORTED and the program is empty. stop_offset and
 * stop_opcode identify the point where lifting stopped, including the first
 * byte of a terminating branch or return. needs_more distinguishes an
 * incomplete encoding from an unsupported opcode or form.
 * At input end stop_opcode is zero.
 * fallthrough_pc is the next sequential address. branch_pc is the address
 * used by a taken branch or the sequential address for other endings.
 * Addresses retain their full 64-bit width.
 */
UsirStatus skr_x64_lift_block(const uint8_t *code, size_t code_size,
                            uint64_t guest_pc, UsirProgram *program,
                            SkrX64LiftResult *result);

/* As above, bounded to 1 through SKR_X64_MAX_BLOCK_INSTRUCTIONS instructions. */
UsirStatus skr_x64_lift_block_limit(const uint8_t *code, size_t code_size,
                                  uint64_t guest_pc, size_t instruction_limit,
                                  UsirProgram *program, SkrX64LiftResult *result);

/* Evaluate the unsegmented offset of a valid nonzero-width memory plan. */
uint64_t skr_x64_memory_address(const SkrX64MemoryAccess *access,
                                const UsirMachine *machine);

#ifdef __cplusplus
}
#endif

#endif
