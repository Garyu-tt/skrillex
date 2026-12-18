/* SPDX-License-Identifier: GPL-2.0-or-later */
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
    SKR_X64_SYSTEM_LOAD_LDTR,
    SKR_X64_SYSTEM_READ_TR,
    SKR_X64_SYSTEM_PUSH_REGISTER,
    SKR_X64_SYSTEM_PUSH_MEMORY,
    SKR_X64_SYSTEM_POP_MEMORY,
    SKR_X64_SYSTEM_PUSH_IMMEDIATE,
    SKR_X64_SYSTEM_CALL_NEAR,
    SKR_X64_SYSTEM_RETURN_NEAR,
    SKR_X64_SYSTEM_RETURN_FAR,
    SKR_X64_SYSTEM_RDMSR,
    SKR_X64_SYSTEM_WRMSR,
    SKR_X64_SYSTEM_SYSCALL,
    SKR_X64_SYSTEM_SYSRETQ,
    SKR_X64_SYSTEM_SWAPGS,
    SKR_X64_SYSTEM_CPUID,
    SKR_X64_SYSTEM_RDTSC,
    SKR_X64_SYSTEM_INVLPG,
    SKR_X64_SYSTEM_MOVE_STRING,
    SKR_X64_SYSTEM_POP_REGISTER,
    SKR_X64_SYSTEM_READ_DR,
    SKR_X64_SYSTEM_WRITE_DR,
    SKR_X64_SYSTEM_READ_CR4,
    SKR_X64_SYSTEM_WRITE_CR4,
    SKR_X64_SYSTEM_POP_FLAGS,
    SKR_X64_SYSTEM_JUMP_NEAR_REGISTER,
    SKR_X64_SYSTEM_STORE_STRING,
    SKR_X64_SYSTEM_COMPARE_STRING,
    SKR_X64_SYSTEM_SCAN_STRING,
    SKR_X64_SYSTEM_CALL_NEAR_REGISTER,
    SKR_X64_SYSTEM_CALL_NEAR_MEMORY,
    SKR_X64_SYSTEM_LEAVE,
    SKR_X64_SYSTEM_PUSH_FLAGS,
    SKR_X64_SYSTEM_MULTIPLY,
    SKR_X64_SYSTEM_DIVIDE,
    SKR_X64_SYSTEM_JUMP_NEAR_MEMORY,
    SKR_X64_SYSTEM_PORT_IN,
    SKR_X64_SYSTEM_PORT_OUT,
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    SKR_X64_SYSTEM_INT3,
    SKR_X64_SYSTEM_LFENCE,
    SKR_X64_SYSTEM_MFENCE,
#endif
    SKR_X64_SYSTEM_FNINIT,
    SKR_X64_SYSTEM_FNCLEX,
    SKR_X64_SYSTEM_FNSTSW_AX,
    SKR_X64_SYSTEM_FNSTSW_MEMORY,
    SKR_X64_SYSTEM_FNSTCW_MEMORY,
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    SKR_X64_SYSTEM_FWAIT,
    SKR_X64_SYSTEM_FLDCW_MEMORY,
    SKR_X64_SYSTEM_FNSAVE_MEMORY,
    SKR_X64_SYSTEM_FRSTOR_MEMORY,
    SKR_X64_SYSTEM_FLD1,
    SKR_X64_SYSTEM_FLDZ,
    SKR_X64_SYSTEM_FCHS,
    SKR_X64_SYSTEM_FABS,
    SKR_X64_SYSTEM_FXCH,
    SKR_X64_SYSTEM_FLD_REGISTER,
    SKR_X64_SYSTEM_FADD_REGISTER,
    SKR_X64_SYSTEM_FST_REGISTER,
    SKR_X64_SYSTEM_FSTP_REGISTER,
    SKR_X64_SYSTEM_FLD_REAL_MEMORY,
    SKR_X64_SYSTEM_FST_REAL_MEMORY,
    SKR_X64_SYSTEM_FXSAVE_MEMORY,
    SKR_X64_SYSTEM_FXRESTORE64_MEMORY,
    SKR_X64_SYSTEM_FXSAVE64_MEMORY,
    SKR_X64_SYSTEM_FSTP_REAL_MEMORY,
    SKR_X64_SYSTEM_VERW_MEMORY,
    SKR_X64_SYSTEM_MOVD_XMM_REGISTER,
    SKR_X64_SYSTEM_MOVD_XMM_MEMORY,
    SKR_X64_SYSTEM_PUNPCKLDQ_REGISTER,
    SKR_X64_SYSTEM_MOVQ_XMM_REGISTER,
    SKR_X64_SYSTEM_MOVQ_XMM_MEMORY,
    SKR_X64_SYSTEM_PAND_REGISTER,
    SKR_X64_SYSTEM_MOVQ_XMM_GPR,
    SKR_X64_SYSTEM_PUNPCKLQDQ_REGISTER,
    SKR_X64_SYSTEM_MOVUPS_XMM_STORE,
    SKR_X64_SYSTEM_MOVQ_XMM_STORE
#endif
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
    uint64_t immediate;
    unsigned register_index;
    unsigned debug_register;
    SkrX64SegmentRegister segment_register;
    SkrX64AddressSegment source_segment;
    uint8_t width;  /* Operand width in bytes. */
    uint8_t signed_operand;
    uint8_t repeat; /* 0: none, 1: F3 REP/REPE, 2: F2 REPNE. */
    unsigned port_from_dx;
    unsigned operand16;
    unsigned address32;
    unsigned incomplete;
} SkrX64SystemInstruction;

/* The system dispatcher handles these instructions outside the USIR lifter. */
SkrX64SystemInstruction skr_x64_decode_system(const uint8_t *code, size_t size,
                                             uint64_t pc);

/*
 * System Mode permits FS/GS memory MOV. The dispatcher handles architectural
 * near RET using the guest stack.
 */
UsirStatus skr_x64_lift_system_block(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    UsirProgram *program,
                                    SkrX64LiftResult *result);

#endif
