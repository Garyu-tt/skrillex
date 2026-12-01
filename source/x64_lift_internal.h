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
    SKR_X64_SYSTEM_READ_CR2,
    SKR_X64_SYSTEM_READ_CR3,
    SKR_X64_SYSTEM_WRITE_CR3,
    SKR_X64_SYSTEM_READ_CS,
    SKR_X64_SYSTEM_READ_SS,
    SKR_X64_SYSTEM_WRITE_SS,
    SKR_X64_SYSTEM_JUMP_FAR
} SkrX64SystemOpcode;

typedef struct SkrX64SystemInstruction {
    SkrX64SystemOpcode opcode;
    size_t length;
    SkrX64MemoryAccess address;
    unsigned register_index;
    unsigned incomplete;
} SkrX64SystemInstruction;

/* The system dispatcher handles these instructions outside the USIR lifter. */
SkrX64SystemInstruction skr_x64_decode_system(const uint8_t *code, size_t size,
                                             uint64_t pc);

#endif
