/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_LIFT_INTERNAL_H
#define SKRILLEX_X64_LIFT_INTERNAL_H

#include "skrillex/x64_lift.h"

typedef enum SkrX64SystemOpcode {
    SKR_X64_SYSTEM_NONE,
    SKR_X64_SYSTEM_CLI,
    SKR_X64_SYSTEM_STI,
    SKR_X64_SYSTEM_HLT,
    SKR_X64_SYSTEM_IRETQ,
    SKR_X64_SYSTEM_LIDT,
    SKR_X64_SYSTEM_LGDT,
    SKR_X64_SYSTEM_SGDT,
    SKR_X64_SYSTEM_READ_CR0,
    SKR_X64_SYSTEM_WRITE_CR0,
    SKR_X64_SYSTEM_READ_CR2,
    SKR_X64_SYSTEM_READ_CR3,
    SKR_X64_SYSTEM_WRITE_CR3,
    SKR_X64_SYSTEM_READ_SEGMENT,
    SKR_X64_SYSTEM_WRITE_DATA_SEGMENT,
    SKR_X64_SYSTEM_WRITE_SS,
    SKR_X64_SYSTEM_JUMP_FAR,
    SKR_X64_SYSTEM_LOAD_TR,
    SKR_X64_SYSTEM_READ_TR,
    SKR_X64_SYSTEM_USER_RET,
    SKR_X64_SYSTEM_RDMSR,
    SKR_X64_SYSTEM_WRMSR,
    SKR_X64_SYSTEM_SYSCALL,
    SKR_X64_SYSTEM_SYSRETQ,
    SKR_X64_SYSTEM_SWAPGS,
    SKR_X64_SYSTEM_CPUID,
    SKR_X64_SYSTEM_INVLPG
} SkrX64SystemOpcode;

typedef enum SkrX64SegmentRegister {
    SKR_X64_SEG_ES,
    SKR_X64_SEG_CS,
    SKR_X64_SEG_SS,
    SKR_X64_SEG_DS,
    SKR_X64_SEG_FS,
    SKR_X64_SEG_GS
} SkrX64SegmentRegister;

typedef struct SkrX64SystemInstruction {
    SkrX64SystemOpcode opcode;
    size_t length;
    SkrX64MemoryAccess address;
    unsigned register_index;
    SkrX64SegmentRegister segment_register;
    unsigned operand16;
    unsigned incomplete;
} SkrX64SystemInstruction;

/* The system dispatcher handles these instructions outside the USIR lifter. */
SkrX64SystemInstruction skr_x64_decode_system(const uint8_t *code, size_t size,
                                             uint64_t pc);

/*
 * System Mode permits FS/GS memory MOV. A CPL3 RET consumes a checked stack
 * operand in the dispatcher instead of ending a freestanding block.
 */
UsirStatus skr_x64_lift_system_block(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    int user_mode, UsirProgram *program,
                                    SkrX64LiftResult *result);

#endif
