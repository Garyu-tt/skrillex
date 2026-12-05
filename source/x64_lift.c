/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "x64_lift_internal.h"

#include <string.h>

enum { X64_MAX_INSTRUCTION_BYTES = 15 };

typedef enum InstructionKind {
    X64_NOP,
    X64_MOV_IMMEDIATE,
    X64_MOV_REGISTER,
    X64_MOV_EXTEND,
    X64_CMOV,
    X64_SETCC,
    X64_MEMORY,
    X64_LEA,
    X64_ALU_REGISTER,
    X64_ALU_IMMEDIATE,
    X64_MULTIPLY_IMMEDIATE,
    X64_MULTIPLY_REGISTER,
    X64_WIDE_MULTIPLY,
    X64_BIT_TEST_IMMEDIATE,
    X64_BIT_TEST_REGISTER,
    X64_BIT_TEST_SET_IMMEDIATE,
    X64_BIT_SCAN_FORWARD,
    X64_BIT_SCAN_REVERSE,
    X64_SIGN_ACCUMULATOR_PAIR,
    X64_NEGATE,
    X64_SHIFT,
    X64_ROTATE_LEFT_IMMEDIATE,
    X64_ROTATE_RIGHT_IMMEDIATE,
    X64_SET_DIRECTION,
    X64_JMP,
    X64_JCC,
    X64_RETURN
} InstructionKind;

typedef enum IntegerFlags {
    X64_FLAGS_ALU,
    X64_FLAGS_PRESERVE_CARRY,
    X64_FLAGS_UNCHANGED,
    X64_FLAGS_ADD_CARRY,
    X64_FLAGS_SUBTRACT_BORROW
} IntegerFlags;

typedef struct DecodedInstruction {
    InstructionKind kind;
    size_t length;
    unsigned width;
    unsigned destination;
    unsigned source;
    unsigned source_width;
    unsigned destination_shift;
    unsigned source_shift;
    unsigned condition;
    uint64_t immediate;
    UsirOpcode operation;
    IntegerFlags integer_flags;
    unsigned compare_only;
    unsigned alu_uses_immediate;
    unsigned alu_memory_source;
    unsigned conditional_move;
    unsigned conditional_set;
    unsigned compare_exchange;
    unsigned add_exchange;
    unsigned memory_bit_immediate;
    unsigned shift_from_cl;
    unsigned narrow_shift_family;
    unsigned rotate_family;
    unsigned rotate_through_carry;
    unsigned memory_sar_one;
    unsigned memory_negate;
    unsigned wide_multiply; /* 1 = unsigned MUL, 2 = signed IMUL. */
    SkrX64MemoryAccess memory_access;
} DecodedInstruction;

static uint64_t read_le(const uint8_t *bytes, unsigned count) {
    uint64_t value = 0;
    for (unsigned index = 0; index < count; ++index)
        value |= (uint64_t)bytes[index] << (8u * index);
    return value;
}

static uint64_t sign_extend(uint64_t value, unsigned width) {
    uint64_t sign = UINT64_C(1) << (width - 1);
    return (value ^ sign) - sign;
}

static UsirOpcode register_alu(unsigned opcode) {
    switch (opcode) {
    case 0x01: case 0x03: return USIR_OP_IADD;
    case 0x08: case 0x09: case 0x0a: case 0x0b: return USIR_OP_IOR;
    case 0x18: case 0x19: case 0x1a: case 0x1b: return USIR_OP_ISUB;
    case 0x20: case 0x21: case 0x22: case 0x23: return USIR_OP_IAND;
    case 0x28: case 0x29: case 0x2a: case 0x2b: return USIR_OP_ISUB;
    case 0x30: case 0x31: case 0x32: case 0x33: return USIR_OP_IXOR;
    case 0x38: case 0x39: case 0x3a: case 0x3b: return USIR_OP_ISUB;
    case 0x84: case 0x85: return USIR_OP_IAND;
    default: return USIR_OP_INVALID;
    }
}

static UsirOpcode immediate_alu(unsigned group) {
    static const UsirOpcode operations[] = {
        USIR_OP_IADD, USIR_OP_IOR, USIR_OP_INVALID, USIR_OP_ISUB,
        USIR_OP_IAND, USIR_OP_ISUB, USIR_OP_IXOR, USIR_OP_ISUB
    };
    return operations[group];
}

static int decode_memory_address(const uint8_t *code, size_t size,
                                 size_t *position, unsigned modrm,
                                 unsigned rex, uint64_t instruction_pc,
                                 unsigned trailing_bytes,
                                 SkrX64MemoryAccess *out) {
    unsigned mod = modrm >> 6;
    unsigned base = modrm & 7u;
    int rip_relative = mod == 0 && base == 5;
    SkrX64MemoryAccess address = {
        .base_register = SKR_X64_NO_ADDRESS_REGISTER,
        .index_register = SKR_X64_NO_ADDRESS_REGISTER,
    };

    if (base == 4) {
        if (*position == size) return 0;
        unsigned sib = code[(*position)++];
        base = sib & 7u;
        unsigned index = ((sib >> 3) & 7u) | ((rex & 2u) << 2);
        if (index != 4) {
            address.index_register = (uint8_t)index;
            address.scale_shift = (uint8_t)(sib >> 6);
        }
    }

    /* For mod=00 the raw base field 101 is special even with REX.B. */
    if (mod != 0 || base != 5)
        address.base_register = (uint8_t)(base | ((rex & 1u) << 3));
    if (mod != 0 || address.base_register == SKR_X64_NO_ADDRESS_REGISTER) {
        unsigned count = mod == 1 ? 1 : 4;
        if (size - *position < count) return 0;
        address.displacement = sign_extend(read_le(code + *position, count), count * 8);
        *position += count;
    }
    if (rip_relative) address.displacement += instruction_pc + (uint64_t)*position + trailing_bytes;

    *out = address;
    return 1;
}

SkrX64SystemInstruction skr_x64_decode_system(const uint8_t *code, size_t size,
                                             uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    if (!size) return decoded;
    switch (code[0]) {
        case 0xfa:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_CLI, .length = 1};
        case 0xfb:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_STI, .length = 1};
        case 0xf4:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_HLT, .length = 1};
        case 0xc3:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_RETURN_NEAR, .length = 1};
        case 0x9d:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_POP_FLAGS, .length = 1};
    }
    if (size >= 2 && code[0] == 0x48 && code[1] == 0xcf)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_IRETQ, .length = 2};

    size_t position = 0;
    unsigned operand16 = 0, address32 = 0;
    uint8_t repeat = 0;
    SkrX64AddressSegment source_segment = SKR_X64_ADDRESS_FLAT;
    for (;;) {
        const unsigned prefix = code[position];
        if (prefix == 0x66 && !operand16) operand16 = 1;
        else if (prefix == 0xf3 && !repeat) repeat = 1;
        else if (prefix == 0x67 && !address32) address32 = 1;
        else if ((prefix == 0x64 || prefix == 0x65) && source_segment == SKR_X64_ADDRESS_FLAT)
            source_segment = prefix == 0x64 ? SKR_X64_ADDRESS_FS : SKR_X64_ADDRESS_GS;
        else break;
        if (++position == size) goto incomplete;
    }
    unsigned rex = 0;
    if ((code[position] & 0xf0u) == 0x40u) {
        rex = code[position++];
        if (position == size) goto incomplete;
    }
    const unsigned primary = code[position++];
    /* FF /6 qword memory PUSH ignores REX.R; REX.X/B extend the address.
       Only this operation accepts address-size override in this dispatcher. */
    if (primary == 0xff && !operand16 && !repeat) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position];
        if ((modrm & 0x38u) == 0x30u && (modrm >> 6) != 3u) {
            ++position;
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            if (position > X64_MAX_INSTRUCTION_BYTES) return (SkrX64SystemInstruction){0};
            decoded.opcode = SKR_X64_SYSTEM_PUSH_MEMORY;
            decoded.length = position;
            decoded.address32 = address32;
            decoded.source_segment = source_segment;
            return decoded;
        }
    }
    if (address32) return decoded;
    const int move_string = primary == 0xa4 || primary == 0xa5;
    const int store_string = (primary == 0xaa || primary == 0xab) &&
                             source_segment == SKR_X64_ADDRESS_FLAT;
    if ((move_string || store_string) && (!rex || rex == 0x48)) {
        decoded.opcode = move_string ? SKR_X64_SYSTEM_MOVE_STRING : SKR_X64_SYSTEM_STORE_STRING;
        decoded.length = position;
        decoded.width = !(primary & 1u) ? 1 : rex ? 8 : operand16 ? 2 : 4;
        decoded.repeat = repeat;
        decoded.source_segment = source_segment;
        return decoded;
    }
    if (repeat || source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
    const int immediate_port = primary >= 0xe4 && primary <= 0xe7;
    const int dx_port = primary >= 0xec && primary <= 0xef;
    if (!rex && (immediate_port || dx_port)) {
        if (immediate_port && position == size) goto incomplete;
        decoded.opcode = (primary & 2u) ? SKR_X64_SYSTEM_PORT_OUT : SKR_X64_SYSTEM_PORT_IN;
        decoded.port_from_dx = dx_port;
        if (immediate_port) decoded.immediate = code[position++];
        decoded.length = position;
        decoded.width = !(primary & 1u) ? 1 : operand16 ? 2 : 4;
        return decoded;
    }
    if (primary == 0xc9) {
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_LEAVE,
                                         .length = position, .operand16 = operand16 && !(rex & 8u)};
    }
    if (!rex && primary == 0x9c)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_PUSH_FLAGS,
                                         .length = position, .operand16 = operand16};
    /* F6/F7 MUL and IMUL are ordinary lifted arithmetic, not system helpers. */
    /* DIV/IDIV share a checked arithmetic helper with precise #DE delivery. */
    if (primary == 0xf6 || primary == 0xf7) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position];
        const unsigned group = (modrm >> 3) & 7u;
        if (group >= 6) {
            ++position;
            decoded.opcode = SKR_X64_SYSTEM_DIVIDE;
            decoded.width = primary == 0xf6 ? 1 : (rex & 8u) ? 8 : operand16 ? 2 : 4;
            decoded.divide_signed = group == 7;
            decoded.divide_memory = (modrm >> 6) != 3u;
            if (decoded.divide_memory) {
                if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                           &decoded.address)) goto incomplete;
            } else {
                decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
                if (decoded.width == 1 && !rex && decoded.register_index >= 4) {
                    decoded.register_index -= 4;
                    decoded.register_shift = 8;
                }
            }
            if (position > X64_MAX_INSTRUCTION_BYTES) return (SkrX64SystemInstruction){0};
            decoded.length = position;
            return decoded;
        }
    }
    if (!operand16 && primary >= 0x50 && primary <= 0x5f) {
        decoded.opcode = (primary & 8u) ? SKR_X64_SYSTEM_POP_REGISTER : SKR_X64_SYSTEM_PUSH_REGISTER;
        decoded.register_index = (primary & 7u) | ((rex & 1u) << 3);
        decoded.length = position;
        return decoded;
    }
    if (!operand16 && !rex && (primary == 0x6a || primary == 0x68 || primary == 0xe8)) {
        const unsigned count = primary == 0x6a ? 1 : 4;
        if (size - position < count) goto incomplete;
        decoded.opcode = primary == 0xe8 ? SKR_X64_SYSTEM_CALL_NEAR : SKR_X64_SYSTEM_PUSH_IMMEDIATE;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        decoded.length = position + count;
        return decoded;
    }
    if (!operand16 && rex == 0x48 && primary == 0xcb)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_RETURN_FAR, .length = position};
    if (primary == 0x8c || primary == 0x8e || (!operand16 && primary == 0xff)) {
        if (rex & 4u) return decoded;
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        const unsigned segment = (modrm >> 3) & 7u;
        if (primary == 0xff) {
            if (segment == 2u || segment == 4u) {
                if ((modrm >> 6) == 3u) {
                    decoded.opcode = segment == 2u ? SKR_X64_SYSTEM_CALL_NEAR_REGISTER
                                                    : SKR_X64_SYSTEM_JUMP_NEAR_REGISTER;
                    decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
                } else {
                    if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                               &decoded.address))
                        goto incomplete;
                    decoded.opcode = segment == 2u ? SKR_X64_SYSTEM_CALL_NEAR_MEMORY
                                                    : SKR_X64_SYSTEM_JUMP_NEAR_MEMORY;
                }
            } else {
                if ((modrm >> 6) == 3u || segment != 5u || !(rex & 8u)) return decoded;
                if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                    goto incomplete;
                decoded.opcode = SKR_X64_SYSTEM_JUMP_FAR;
            }
        } else {
            if ((modrm >> 6) != 3u || segment > SKR_X64_SEG_GS ||
                (primary == 0x8e && segment == SKR_X64_SEG_CS))
                return decoded;
            if (primary == 0x8c) decoded.opcode = SKR_X64_SYSTEM_READ_SEGMENT;
            else if (segment == SKR_X64_SEG_SS) decoded.opcode = SKR_X64_SYSTEM_WRITE_SS;
            else decoded.opcode = SKR_X64_SYSTEM_WRITE_DATA_SEGMENT;
            decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.segment_register = (SkrX64SegmentRegister)segment;
            decoded.operand16 = operand16 && !(rex & 8u);
        }
        decoded.length = position;
        return decoded;
    }
    if (primary != 0x0f) return decoded;
    if (position == size) goto incomplete;
    const unsigned opcode = code[position++];
    if (!operand16 && !rex) {
        switch (opcode) {
            case 0x05: decoded.opcode = SKR_X64_SYSTEM_SYSCALL; break;
            case 0x30: decoded.opcode = SKR_X64_SYSTEM_WRMSR; break;
            case 0x32: decoded.opcode = SKR_X64_SYSTEM_RDMSR; break;
            case 0xa2: decoded.opcode = SKR_X64_SYSTEM_CPUID; break;
        }
    } else if (!operand16 && (rex & 8u) && opcode == 0x07) {
        decoded.opcode = SKR_X64_SYSTEM_SYSRETQ;
    }
    if (decoded.opcode != SKR_X64_SYSTEM_NONE) {
        decoded.length = position;
        return decoded;
    }
    if ((operand16 && opcode != 0x00) ||
        (opcode != 0x00 && opcode != 0x01 && opcode != 0x20 && opcode != 0x22 &&
         opcode != 0x21 && opcode != 0x23) ||
        (rex & 4u))
        return decoded;
    if (position == size) goto incomplete;
    const unsigned modrm = code[position++];
    if (opcode == 0x01 && modrm == 0xf8 && !rex && !operand16)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_SWAPGS, .length = position};
    if (opcode == 0x00 && (modrm >> 6) == 3u) {
        unsigned group = (modrm >> 3) & 7u;
        if (group == 1) {
            decoded.opcode = SKR_X64_SYSTEM_READ_TR;
            decoded.operand16 = operand16 && !(rex & 8u);
        } else if (group == 2 && !operand16) {
            decoded.opcode = SKR_X64_SYSTEM_LOAD_LDTR;
        } else if (group == 3 && !operand16) {
            decoded.opcode = SKR_X64_SYSTEM_LOAD_TR;
        }
    } else if (opcode == 0x01 && (modrm >> 6) != 3u) {
        SkrX64SystemOpcode system;
        switch ((modrm >> 3) & 7u) {
            case 0: system = SKR_X64_SYSTEM_SGDT; break;
            case 2: system = SKR_X64_SYSTEM_LGDT; break;
            case 3: system = SKR_X64_SYSTEM_LIDT; break;
            case 7: system = SKR_X64_SYSTEM_INVLPG; break;
            default: return decoded;
        }
        if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
            goto incomplete;
        decoded.opcode = system;
    } else if ((opcode == 0x21 || opcode == 0x23) && (modrm >> 6) == 3u) {
        decoded.opcode = opcode == 0x21 ? SKR_X64_SYSTEM_READ_DR : SKR_X64_SYSTEM_WRITE_DR;
        decoded.debug_register = (modrm >> 3) & 7u;
    } else if ((opcode == 0x20 || opcode == 0x22) && (modrm & 0xf8u) == 0xc0u) {
        decoded.opcode = opcode == 0x20 ? SKR_X64_SYSTEM_READ_CR0 : SKR_X64_SYSTEM_WRITE_CR0;
    } else if (opcode == 0x20 && (modrm & 0xf8u) == 0xd0u) {
        decoded.opcode = SKR_X64_SYSTEM_READ_CR2;
    } else if ((opcode == 0x20 || opcode == 0x22) && (modrm & 0xf8u) == 0xd8u) {
        decoded.opcode = opcode == 0x20 ? SKR_X64_SYSTEM_READ_CR3 : SKR_X64_SYSTEM_WRITE_CR3;
    } else if ((opcode == 0x20 || opcode == 0x22) && (modrm & 0xf8u) == 0xe0u) {
        decoded.opcode = opcode == 0x20 ? SKR_X64_SYSTEM_READ_CR4 : SKR_X64_SYSTEM_WRITE_CR4;
    }
    if (decoded.opcode != SKR_X64_SYSTEM_NONE) {
        decoded.length = position;
        decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
    }
    return decoded;

incomplete:
    decoded.incomplete = 1;
    return decoded;
}

typedef enum DecodeStatus {
    DECODE_SUPPORTED,
    DECODE_UNSUPPORTED,
    DECODE_INCOMPLETE
} DecodeStatus;

static unsigned byte_register_shift(unsigned *index, unsigned rex) {
    if (rex || *index < 4) return 0;
    *index -= 4;
    return 8;
}

static DecodeStatus decode(const uint8_t *code, size_t size, uint64_t instruction_pc,
                            int system_mode, DecodedInstruction *out) {
    const int repeat_prefix = code[0] == 0xf3;
    if (repeat_prefix) {
        static const uint8_t endbr64[] = {0xf3, 0x0f, 0x1e, 0xfa};
        const size_t count = size < sizeof endbr64 ? size : sizeof endbr64;
        if (memcmp(code, endbr64, count) == 0) {
            if (count < sizeof endbr64) return DECODE_INCOMPLETE;
            /* CET is disabled in this AMD64 profile. */
            *out = (DecodedInstruction){.kind = X64_NOP, .length = sizeof endbr64};
            return DECODE_SUPPORTED;
        }
    }

    size_t position = 1;
    unsigned rex = 0;
    unsigned opcode = code[0];
    unsigned segment = SKR_X64_ADDRESS_FLAT;
    unsigned operand16 = 0, address32 = 0;
    const int locked = opcode == 0xf0;
    const int cs_padding = opcode == 0x2e;
    while (cs_padding && opcode == 0x2e) {
        /* There must still be room for both the XOR opcode and ModR/M. */
        if (position >= X64_MAX_INSTRUCTION_BYTES - 1) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
    }
    if (locked || repeat_prefix) {
        if (locked && !system_mode) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
    }
    while (!cs_padding) {
        if (opcode == 0x66 && !operand16) operand16 = 1;
        else if (system_mode && opcode == 0x67 && !address32) address32 = 1;
        else if (system_mode && segment == SKR_X64_ADDRESS_FLAT &&
                 (opcode == 0x64 || opcode == 0x65))
            segment = opcode == 0x64 ? SKR_X64_ADDRESS_FS : SKR_X64_ADDRESS_GS;
        else break;
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
    }
    /* Linux alignment padding: one or more 66, then 2E 0F 1F /0.
       Repeated prefixes are accepted only for this no-access NOP. */
    int cs_long_nop = 0;
    if (system_mode && operand16 && position == 2 &&
        (opcode == 0x66 || opcode == 0x2e)) {
        while (opcode == 0x66) {
            if (position >= X64_MAX_INSTRUCTION_BYTES - 3) return DECODE_UNSUPPORTED;
            if (position == size) return DECODE_INCOMPLETE;
            opcode = code[position++];
        }
        if (opcode != 0x2e) return DECODE_UNSUPPORTED;
        if (position >= X64_MAX_INSTRUCTION_BYTES - 2) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
        if (opcode != 0x0f) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        if (code[position] != 0x1f) return DECODE_UNSUPPORTED;
        cs_long_nop = 1;
    }
    if ((opcode & 0xf0u) == 0x40u) {
        if (cs_padding && position >= X64_MAX_INSTRUCTION_BYTES - 1) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        rex = opcode;
        opcode = code[position++];
    }
    if (cs_padding && (opcode < 0x30 || opcode > 0x33)) return DECODE_UNSUPPORTED;
    if (opcode == 0x0f && position == size) return DECODE_INCOMPLETE;
    const unsigned secondary = opcode == 0x0f ? code[position] : 0;
    const int bit_scan_forward = secondary == 0xbc;
    const int bit_scan_reverse = secondary == 0xbd;
    /* BMI1 is disabled in this profile, so F3 0F BC executes as BSF. */
    if (repeat_prefix && !bit_scan_forward) return DECODE_UNSUPPORTED;
    const int locked_compare_exchange = locked && secondary == 0xb1;
    const int locked_add_exchange = locked && secondary == 0xc1;
    const int memory_bit_modify = system_mode && (rex & 8u) &&
                                  (secondary == 0xab || (locked && secondary == 0xb3));
    const int memory_bit_test = system_mode && !locked && secondary == 0xa3 && (rex & 8u);
    const int locked_bit_immediate = locked && system_mode && (rex & 8u) && secondary == 0xba;
    const int locked_byte_immediate = locked && opcode == 0x80;
    const int locked_dword_add_immediate = locked && opcode == 0x83 && !(rex & 8u);
    const int locked_qword_add_immediate = system_mode && locked && opcode == 0x81 && (rex & 8u);
    if (locked && (operand16 || segment != SKR_X64_ADDRESS_FLAT ||
                   (opcode != 0x01 && opcode != 0xff && !locked_compare_exchange && !locked_add_exchange &&
                    !memory_bit_modify && !locked_bit_immediate && !locked_byte_immediate && !locked_dword_add_immediate && !locked_qword_add_immediate)))
        return DECODE_UNSUPPORTED;
    const int cmov = (secondary & 0xf0u) == 0x40u;
    const int setcc = (secondary & 0xf0u) == 0x90u;
    const int long_nop = secondary == 0x1f;
    const int prefetch = system_mode && secondary == 0x18;
    if (address32 && !prefetch) return DECODE_UNSUPPORTED;
    const int movzx = secondary == 0xb6 || secondary == 0xb7;
    const int movsxd = opcode == 0x63;
    const int extend_move = movzx || secondary == 0xbe || secondary == 0xbf || movsxd;
    const int byte_move = opcode == 0x88 || opcode == 0x8a || opcode == 0xc6;
    const int sized_move = opcode == 0x89 || opcode == 0x8b || opcode == 0xc7;
    const int move = byte_move || sized_move;
    const int byte_compare = opcode == 0x38 || opcode == 0x3a || opcode == 0x84;
    const int sized_compare = opcode == 0x39 || opcode == 0x3b || opcode == 0x85;
    const int compare = byte_compare || sized_compare;
    const int sbb_modrm = opcode >= 0x18 && opcode <= 0x1b;
    const int sbb_accumulator = opcode == 0x1c || opcode == 0x1d;
    const int sub_modrm = opcode >= 0x28 && opcode <= 0x2b;
    const int xor_modrm = opcode == 0x31 || opcode == 0x33;
    const int byte_or = opcode == 0x08 || opcode == 0x0a;
    const int word_memory_alu = (opcode == 0x01 || opcode == 0x09) && operand16 && !(rex & 8u);
    const int register_destination_alu =
        opcode == 0x03 || opcode == 0x0b || opcode == 0x23 ||
        ((opcode == 0x22 || opcode == 0x33) && !operand16 && segment == SKR_X64_ADDRESS_FLAT) ||
        ((sbb_modrm || sub_modrm) && (opcode & 2u));
    const int qword_memory_or = opcode == 0x09 && (rex & 8u);
    /* The early Linux percpu flags use GS with a RIP-relative dword store. */
    const int gs_dword_or = system_mode && opcode == 0x09 && segment == SKR_X64_ADDRESS_GS &&
                            !operand16 && !(rex & 8u);
    const int gs_qword_add = system_mode && opcode == 0x01 && segment == SKR_X64_ADDRESS_GS &&
                             !operand16 && (rex & 8u);
    const int register_source_rmw = opcode == 0x01 || opcode == 0x08 || word_memory_alu || qword_memory_or || gs_dword_or ||
        ((sbb_modrm || sub_modrm) && !(opcode & 2u));
    const int immediate_group = opcode == 0x80 || opcode == 0x81 || opcode == 0x83;
    const int test_group = opcode == 0xf6 || opcode == 0xf7;
    const int byte_shift = opcode == 0xc0 || opcode == 0xd0 || opcode == 0xd2;
    const int system_rotate = system_mode && segment == SKR_X64_ADDRESS_FLAT && !locked &&
        ((byte_shift && !operand16) || opcode == 0xc1 || opcode == 0xd1 || opcode == 0xd3);
    const int system_narrow_shift = system_mode && segment == SKR_X64_ADDRESS_FLAT && !locked &&
        ((byte_shift && !operand16) ||
         (operand16 && !(rex & 8u) &&
          (opcode == 0xc1 || opcode == 0xd1 || opcode == 0xd3)));
    /* Group 1 accumulator short forms: 04/05, 0c/0d, ... 3c/3d. */
    const int system_accumulator_alu = system_mode && !locked &&
        segment == SKR_X64_ADDRESS_FLAT && ((opcode & 0xc6u) == 0x04u) &&
        (!(operand16 && !(opcode & 1u)));
    const int accumulator_adc = system_accumulator_alu && ((opcode >> 3) & 7u) == 2u;
    const int or_al = opcode == 0x0c;
    const int cmp_al = opcode == 0x3c;
    const int multiply_immediate = opcode == 0x69 || opcode == 0x6b;
    const int multiply_register = secondary == 0xaf;
    const int bit_test_immediate = opcode == 0x0f && code[position] == 0xba;
    const int extend_accumulator = opcode == 0x98;
    const int sign_accumulator_pair = opcode == 0x99;
    const int byte_register_immediate = opcode >= 0xb0 && opcode <= 0xb7;
    const int byte_operand =
        byte_register_immediate || byte_move || byte_compare || byte_or || opcode == 0x80 || opcode == 0xa8 || opcode == 0xf6 ||
        opcode == 0x18 || opcode == 0x1a || opcode == 0x1c ||
        opcode == 0x20 || opcode == 0x22 || opcode == 0x28 || opcode == 0x2a ||
        opcode == 0x30 || opcode == 0x32 || or_al || cmp_al ||
        (system_accumulator_alu && !(opcode & 1u));
    if ((segment != SKR_X64_ADDRESS_FLAT && !move && !compare && !immediate_group &&
         !test_group && !register_destination_alu && !sbb_modrm && !sub_modrm && !cmov &&
         !extend_move && !multiply_immediate && !multiply_register && !prefetch && !gs_dword_or && !gs_qword_add && opcode != 0xff) ||
        (operand16 && !sized_move && !sized_compare && !immediate_group && opcode != 0xf7 &&
         opcode != 0xa9 && !system_accumulator_alu && !register_destination_alu && !sbb_modrm && !sub_modrm && !sbb_accumulator &&
         !cmov && !setcc && !long_nop && !extend_move && !cmp_al && opcode != 0x25 && opcode != 0x3d &&
         !xor_modrm && !bit_test_immediate && !bit_scan_forward && !bit_scan_reverse &&
         !byte_or && !word_memory_alu && !byte_register_immediate && !extend_accumulator &&
         !sign_accumulator_pair &&
         !(opcode == 0x90 && !rex) && opcode != 0xc1 &&
         !(system_mode && opcode == 0xd1) && !system_narrow_shift && !system_rotate &&
         !((multiply_immediate || multiply_register) && ((rex & 8u) ||
            (system_mode && segment == SKR_X64_ADDRESS_FLAT)))))
        return DECODE_UNSUPPORTED;

    DecodedInstruction decoded = {0};
    decoded.width = byte_operand ? 8 : rex & 8u ? 64 : operand16 ? 16 : 32;
    unsigned reg_extension = (rex & 4u) << 1;
    unsigned rm_extension = (rex & 1u) << 3;
    if (locked_compare_exchange || locked_add_exchange || memory_bit_modify || memory_bit_test) {
        ++position; /* Two-byte memory opcode. */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm >> 6) == 3u) {
            /* Linux decompressor: BT r64,r64. Only the register form of
               unlocked qword BT is added; memory forms retain their path. */
            if (!memory_bit_test) return DECODE_UNSUPPORTED;
            decoded.kind = X64_BIT_TEST_REGISTER;
            decoded.source = (modrm & 7u) | rm_extension;
            decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        } else {
        if (!decode_memory_address(code, size, &position, modrm, rex,
                                   instruction_pc, 0, &decoded.memory_access))
            return DECODE_INCOMPLETE;
        decoded.kind = X64_MEMORY;
        decoded.source = ((modrm >> 3) & 7u) | reg_extension;
        decoded.memory_access.width = (uint8_t)(decoded.width / 8);
        decoded.memory_access.is_store = !memory_bit_test;
        decoded.memory_access.is_read_modify_write = !memory_bit_test;
        decoded.memory_access.is_read_only_alu = memory_bit_test;
        decoded.compare_exchange = locked_compare_exchange;
        decoded.add_exchange = locked_add_exchange;
        if (memory_bit_modify || memory_bit_test) {
            decoded.memory_access.is_bit_string = 1;
            decoded.memory_access.data_register = (uint8_t)decoded.source;
        }
        if (memory_bit_modify) decoded.operation = secondary == 0xb3 ? USIR_OP_IXOR : USIR_OP_IOR;
        if (locked_add_exchange) decoded.operation = USIR_OP_IADD;
        }
    } else if (opcode >= 0xb0 && opcode <= 0xbf) {
        unsigned count = decoded.width / 8;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_MOV_IMMEDIATE;
        decoded.destination = (opcode & 7u) | rm_extension;
        if (byte_register_immediate)
            decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        decoded.immediate = read_le(code + position, count);
        position += count;
    } else if (multiply_immediate || multiply_register) {
        if (multiply_register) ++position; /* 0F AF */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const unsigned count = !multiply_immediate ? 0 : opcode == 0x6b ? 1 :
                               decoded.width == 16 ? 2 : 4;
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        decoded.alu_uses_immediate = multiply_immediate;
        if ((modrm >> 6) != 3u) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, count, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.operation = USIR_OP_IMUL;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.data_register = (uint8_t)decoded.destination;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_read_only_alu = 1;
        } else {
            if (segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = multiply_immediate ? X64_MULTIPLY_IMMEDIATE : X64_MULTIPLY_REGISTER;
            decoded.source = (modrm & 7u) | rm_extension;
        }
        if (count) {
            if (size - position < count) return DECODE_INCOMPLETE;
            decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
            position += count;
        }
    } else if (bit_test_immediate) {
        ++position; /* 0F BA */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const unsigned extension = (modrm >> 3) & 7u;
        if (locked && ((modrm >> 6) == 3u || extension != 5u)) return DECODE_UNSUPPORTED;
        if ((modrm >> 6) != 3u) {
            if (!system_mode || decoded.width != 64 || (extension != 5u && extension != 6u))
                return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 1, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = 8;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_read_modify_write = 1;
            decoded.memory_bit_immediate = 1;
            decoded.operation = extension == 6u ? USIR_OP_IXOR : USIR_OP_IOR;
        } else {
            if (extension != 4u && extension != 5u) return DECODE_UNSUPPORTED;
            decoded.kind = extension == 4u ? X64_BIT_TEST_IMMEDIATE : X64_BIT_TEST_SET_IMMEDIATE;
            decoded.source = (modrm & 7u) | rm_extension;
        }
        if (position == size) return DECODE_INCOMPLETE;
        /* Immediate offsets address a bit in the operand, never another qword. */
        decoded.immediate = code[position++] & (decoded.width - 1);
    } else if (bit_scan_forward || bit_scan_reverse) {
        ++position; /* 0F BC / 0F BD */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm >> 6) != 3u) return DECODE_UNSUPPORTED;
        decoded.kind = bit_scan_reverse ? X64_BIT_SCAN_REVERSE : X64_BIT_SCAN_FORWARD;
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        decoded.source = (modrm & 7u) | rm_extension;
    } else if (extend_accumulator) {
        decoded.kind = X64_MOV_EXTEND;
        decoded.source_width = decoded.width / 2;
        decoded.operation = USIR_OP_SIGN_EXTEND;
    } else if (sign_accumulator_pair) {
        decoded.kind = X64_SIGN_ACCUMULATOR_PAIR;
    } else if (opcode == 0x8d) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        if ((modrm >> 6) == 3u) return DECODE_UNSUPPORTED;
        if (!decode_memory_address(code, size, &position, modrm, rex,
                                   instruction_pc, 0, &decoded.memory_access))
            return DECODE_INCOMPLETE;
        decoded.kind = X64_LEA;
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
    } else if (system_accumulator_alu || (opcode & 0xc7u) == 0x05u || sbb_accumulator || or_al || cmp_al) {
        unsigned group = (opcode >> 3) & 7u;
        decoded.operation = accumulator_adc ? USIR_OP_IADD : immediate_alu(group);
        if (decoded.operation == USIR_OP_INVALID) return DECODE_UNSUPPORTED;
        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_ALU_IMMEDIATE;
        decoded.compare_only = group == 7;
        if (accumulator_adc) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
        if (sbb_accumulator) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (opcode == 0xa8 || opcode == 0xa9) {
        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_ALU_IMMEDIATE;
        decoded.operation = USIR_OP_IAND;
        decoded.compare_only = 1;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (system_rotate && position < size && (code[position] >> 6) == 3u &&
               ((code[position] >> 3) & 7u) <= 3u) {
        const unsigned modrm = code[position++];
        decoded.kind = (modrm & 8u) ? X64_ROTATE_RIGHT_IMMEDIATE : X64_ROTATE_LEFT_IMMEDIATE;
        if (byte_shift) decoded.width = 8;
        decoded.destination = (modrm & 7u) | rm_extension;
        if (byte_shift) decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        decoded.rotate_family = 1;
        decoded.rotate_through_carry = (modrm & 0x10u) != 0;
        if (opcode == 0xd2 || opcode == 0xd3) decoded.shift_from_cl = 1;
        else if (opcode == 0xc0 || opcode == 0xc1) {
            if (position == size) return DECODE_INCOMPLETE;
            decoded.immediate = code[position++] & (decoded.width == 64 ? 63u : 31u);
        } else decoded.immediate = 1;
    } else if (system_rotate && position == size) {
        return DECODE_INCOMPLETE;
    } else if (system_narrow_shift && position < size &&
               (code[position] >> 6) == 3u &&
               (((code[position] >> 3) & 7u) == 4u ||
                ((code[position] >> 3) & 7u) == 5u ||
                ((code[position] >> 3) & 7u) == 7u)) {
        const unsigned modrm = code[position++];
        const unsigned group = (modrm >> 3) & 7u;
        decoded.kind = X64_SHIFT;
        decoded.width = byte_shift ? 8 : 16;
        decoded.operation = group == 4 ? USIR_OP_SHL : group == 5 ? USIR_OP_LSHR : USIR_OP_ASHR;
        decoded.destination = (modrm & 7u) | rm_extension;
        if (byte_shift) decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        decoded.narrow_shift_family = 1;
        if (opcode == 0xd2 || opcode == 0xd3) decoded.shift_from_cl = 1;
        else if (opcode == 0xc0 || opcode == 0xc1) {
            if (position == size) return DECODE_INCOMPLETE;
            decoded.immediate = code[position++] & 31u;
        } else decoded.immediate = 1;
    } else if (system_narrow_shift && position == size) {
        return DECODE_INCOMPLETE;
    } else if (opcode == 0xc0 || (system_mode && opcode == 0xd0)) {
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm & 0xf8u) != 0xe8u) return DECODE_UNSUPPORTED;
        if (opcode == 0xc0 && position == size) return DECODE_INCOMPLETE;
        decoded.kind = X64_SHIFT;
        decoded.width = 8;
        decoded.operation = USIR_OP_LSHR;
        decoded.destination = (modrm & 7u) | rm_extension;
        decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        decoded.immediate = opcode == 0xd0 ? 1u : code[position++] & 31u;
    } else if (opcode == 0xc1 || opcode == 0xd1 || opcode == 0xd3) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        if ((modrm >> 6) != 3u) {
            /* Real Linux stop: flat word SAR r/m16,1. Stage RAM before flags/write. */
            if (!system_mode || opcode != 0xd1 || decoded.width != 16 ||
                (modrm & 0x38u) != 0x38u || segment != SKR_X64_ADDRESS_FLAT || locked)
                return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_sar_one = 1;
            decoded.memory_access.width = 2;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_read_modify_write = 1;
            decoded.memory_access.is_ram_only = 1;
            goto complete;
        }
        const unsigned operation = (modrm & 0xf8u);
        decoded.destination = (modrm & 7u) | rm_extension;
        if ((opcode == 0xc1 || (system_mode && opcode == 0xd1 && decoded.width == 64)) &&
            (operation == 0xc0u || operation == 0xc8u)) {
            decoded.kind = operation == 0xc0u ? X64_ROTATE_LEFT_IMMEDIATE : X64_ROTATE_RIGHT_IMMEDIATE;
            if (opcode == 0xd1) decoded.immediate = 1;
            else {
                if (position == size) return DECODE_INCOMPLETE;
                decoded.immediate = code[position++] & (decoded.width == 64 ? 63u : 31u);
            }
            goto complete;
        }
        const int word_shr = system_mode && decoded.width == 16 &&
                             opcode == 0xc1 && (modrm >> 6) == 3u && operation == 0xe8u;
        if ((operand16 && !word_shr) || (operation != 0xe0u && operation != 0xe8u && operation != 0xf8u))
            return DECODE_UNSUPPORTED;
        decoded.kind = X64_SHIFT;
        decoded.operation = operation == 0xe0u ? USIR_OP_SHL
                            : operation == 0xe8u ? USIR_OP_LSHR : USIR_OP_ASHR;
        if (opcode == 0xd3) {
            decoded.shift_from_cl = 1;
        } else if (opcode == 0xc1) {
            if (position == size) return DECODE_INCOMPLETE;
            decoded.immediate = code[position++] & (decoded.width == 64 ? 63u : 31u);
        } else {
            decoded.immediate = 1;
        }
    } else if (immediate_group || test_group) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        unsigned group = (modrm >> 3) & 7u;
        const int to_memory = (modrm >> 6) != 3u;
        const int byte_memory_or = opcode == 0x80 && group == 1 && to_memory;
        const int byte_and = opcode == 0x80 && group == 4;
        if ((locked_dword_add_immediate || locked_qword_add_immediate) &&
            (!to_memory || group != 0)) return DECODE_UNSUPPORTED;
        if (locked_byte_immediate && !byte_memory_or && !(byte_and && to_memory))
            return DECODE_UNSUPPORTED;
        /* Complete unlocked Group 1 immediate family in System mode.
           Keep the old non-System admission policy and LOCK allowlist separate. */
        const int system_group1 = system_mode && immediate_group && !locked &&
                                  segment == SKR_X64_ADDRESS_FLAT &&
                                  !(opcode == 0x80 && operand16);
        const int adc = group == 2 && (system_group1 ||
                         (opcode == 0x83 && (decoded.width == 32 ||
                          (system_mode && decoded.width == 64 && !to_memory))));
        const int sbb = immediate_group && group == 3;
        const int byte_register_or_xor = opcode == 0x80 && (group == 1 || group == 6) && !to_memory;
        const int word_and_imm8 = system_mode && opcode == 0x83 && group == 4;
        const int word_register_logical = !to_memory && decoded.width == 16 &&
            ((opcode == 0x81 && (group == 1 || group == 4)) || word_and_imm8);
        const int byte_memory_sub = opcode == 0x80 && group == 5 && to_memory;
        const int byte_memory_add_or_xor = opcode == 0x80 && (group == 0 || group == 6) && to_memory &&
                                           !operand16 && segment == SKR_X64_ADDRESS_FLAT;
        const int dword_and_imm32 = system_mode && opcode == 0x81 && decoded.width == 32 &&
                                    segment == SKR_X64_ADDRESS_FLAT && !locked;
        const int memory_and = group == 4 && to_memory &&
                               ((opcode == 0x83 && decoded.width >= 32) || dword_and_imm32);
        const int dword_or_imm32 = system_mode && opcode == 0x81 && decoded.width == 32 &&
                                   segment == SKR_X64_ADDRESS_FLAT && !locked;
        const int memory_or = group == 1 && to_memory &&
                              ((opcode == 0x83 && decoded.width >= 32) || dword_or_imm32);
        const int rmw_group = (system_group1 && group != 7) ||
                              adc || sbb || byte_and || byte_memory_sub || byte_memory_or || byte_memory_add_or_xor ||
                              (opcode == 0x83 && (group == 0 || group == 5)) || locked_qword_add_immediate ||
                              memory_and || memory_or;
        if (!test_group && (to_memory || operand16 || opcode == 0x80) &&
            group != 7 && !rmw_group && !byte_register_or_xor && !word_register_logical)
            return DECODE_UNSUPPORTED;
        if (!to_memory && segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
        /* F6/F7 /2 NOT and /3 NEG: shared unary semantics, all widths.
           Keep existing non-System and segmented policies unchanged. */
        if (system_mode && test_group && (group == 2 || group == 3) &&
            segment == SKR_X64_ADDRESS_FLAT && !locked &&
            !(opcode == 0xf6 && operand16)) {
            decoded.operation = group == 2 ? USIR_OP_IXOR : USIR_OP_ISUB;
            decoded.integer_flags = group == 2 ? X64_FLAGS_UNCHANGED : X64_FLAGS_ALU;
            decoded.immediate = UINT64_MAX;
            if (to_memory) {
                if (!decode_memory_address(code, size, &position, modrm, rex,
                                           instruction_pc, 0, &decoded.memory_access))
                    return DECODE_INCOMPLETE;
                decoded.kind = X64_MEMORY;
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.is_store = 1;
                decoded.memory_access.is_read_modify_write = 1;
                decoded.memory_access.is_ram_only = 1;
                decoded.alu_uses_immediate = 1;
                decoded.memory_negate = group == 3;
            } else {
                decoded.kind = group == 2 ? X64_ALU_IMMEDIATE : X64_NEGATE;
                decoded.destination = (modrm & 7u) | rm_extension;
                if (byte_operand)
                    decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            }
            goto complete;
        }
        if (system_mode && test_group && (group == 4 || group == 5) &&
            segment == SKR_X64_ADDRESS_FLAT && !locked &&
            !(opcode == 0xf6 && operand16)) {
            decoded.wide_multiply = group - 3;
            if (to_memory) {
                if (!decode_memory_address(code, size, &position, modrm, rex,
                                           instruction_pc, 0, &decoded.memory_access))
                    return DECODE_INCOMPLETE;
                decoded.kind = X64_MEMORY;
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.is_read_only_alu = 1;
                decoded.memory_access.is_ram_only = 1;
            } else {
                decoded.kind = X64_WIDE_MULTIPLY;
                decoded.source = (modrm & 7u) | rm_extension;
                if (byte_operand)
                    decoded.source_shift = byte_register_shift(&decoded.source, rex);
            }
            goto complete;
        }
        if (opcode == 0xf7 && group == 3 && !to_memory) {
            decoded.kind = X64_NEGATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            decoded.operation = USIR_OP_ISUB;
            goto complete;
        }
        if (opcode == 0xf7 && group == 2 && !to_memory && !operand16) {
            decoded.kind = X64_ALU_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            decoded.operation = USIR_OP_IXOR;
            decoded.immediate = UINT64_MAX;
            decoded.integer_flags = X64_FLAGS_UNCHANGED;
            goto complete;
        }
        if (test_group && group != 0) return DECODE_UNSUPPORTED;
        decoded.operation = test_group ? USIR_OP_IAND : adc ? USIR_OP_IADD : immediate_alu(group);
        if (decoded.operation == USIR_OP_INVALID) return DECODE_UNSUPPORTED;
        if (adc) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
        if (sbb) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        const unsigned count = opcode == 0x81 || opcode == 0xf7
            ? (decoded.width == 16 ? 2 : 4) : 1;
        if (to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, count, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = rmw_group;
            decoded.memory_access.is_read_modify_write = rmw_group;
            decoded.memory_access.is_read_only_alu = !rmw_group;
            decoded.alu_uses_immediate = 1;
        } else {
            decoded.kind = X64_ALU_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (byte_operand)
                decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        }
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        decoded.compare_only = test_group || group == 7;
        position += count;
    } else if (opcode == 0xff) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        const unsigned group = (modrm >> 3) & 7u;
        if (group > 1) return DECODE_UNSUPPORTED;
        if ((modrm >> 6) != 3u) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_read_modify_write = 1;
            decoded.alu_uses_immediate = 1;
        } else {
            if (locked || segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = X64_ALU_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
        }
        decoded.operation = group ? USIR_OP_ISUB : USIR_OP_IADD;
        decoded.immediate = 1;
        decoded.integer_flags = X64_FLAGS_PRESERVE_CARRY;
    } else if (opcode == 0xc6 || opcode == 0xc7) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        if (modrm & 0x38u) return DECODE_UNSUPPORTED;

        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        const int to_memory = (modrm >> 6) != 3u;
        if (to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, count, &decoded.memory_access))
                return DECODE_INCOMPLETE;
        } else if (segment != SKR_X64_ADDRESS_FLAT) {
            return DECODE_UNSUPPORTED;
        }
        if (size - position < count) return DECODE_INCOMPLETE;
        uint64_t immediate = read_le(code + position, count);
        if (decoded.width == 64) immediate = sign_extend(immediate, 32);
        position += count;

        if (to_memory) {
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = 1;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_immediate_store = 1;
            decoded.memory_access.store_value = immediate;
        } else {
            decoded.kind = X64_MOV_IMMEDIATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (byte_move) decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            decoded.immediate = immediate;
        }
    } else if (move ||
               (decoded.operation = register_alu(opcode)) != USIR_OP_INVALID) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        unsigned rm = (modrm & 7u) | rm_extension;
        unsigned reg = ((modrm >> 3) & 7u) | reg_extension;
        const unsigned reg_shift = byte_operand ? byte_register_shift(&reg, rex) : 0;
        if (sbb_modrm) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        if ((modrm & 0xc0u) != 0xc0u) {
            if (cs_padding || (!move && !compare && !register_destination_alu && !register_source_rmw))
                return DECODE_UNSUPPORTED;
            if (gs_dword_or && (modrm & 0xc7u) != 0x05u) return DECODE_UNSUPPORTED;
            if (gs_qword_add && (modrm & 0xc7u) != 0x05u) {
                /* Early Linux also indexes the GS table by eight-byte slots. */
                if ((modrm & 0xc7u) != 0x04u) return DECODE_UNSUPPORTED;
                if (position == size) return DECODE_INCOMPLETE;
                const unsigned sib = code[position];
                const unsigned index = ((sib >> 3) & 7u) | ((rex & 2u) << 2);
                if ((sib & 0xc7u) != 0xc5u || index == 4u) return DECODE_UNSUPPORTED;
            }
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.source = decoded.destination = reg;
            decoded.source_shift = decoded.destination_shift = reg_shift;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = !compare && (opcode & 2u) == 0;
            decoded.memory_access.is_read_modify_write = (uint8_t)register_source_rmw;
            decoded.memory_access.is_read_only_alu = (uint8_t)(compare || register_destination_alu);
            decoded.memory_access.data_register = (uint8_t)reg;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.register_shift = (uint8_t)reg_shift;
            decoded.alu_memory_source = (opcode & 2u) != 0;
            decoded.compare_only = (unsigned)compare;
        } else if (locked || segment != SKR_X64_ADDRESS_FLAT || word_memory_alu) {
            return DECODE_UNSUPPORTED;
        } else {
            const unsigned rm_shift = byte_operand ? byte_register_shift(&rm, rex) : 0;
            decoded.kind = move ? X64_MOV_REGISTER : X64_ALU_REGISTER;
            decoded.destination = opcode & 2u ? reg : rm;
            decoded.source = opcode & 2u ? rm : reg;
            decoded.destination_shift = opcode & 2u ? reg_shift : rm_shift;
            decoded.source_shift = opcode & 2u ? rm_shift : reg_shift;
            decoded.compare_only = (unsigned)compare;
        }
    } else if (setcc) {
        ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        decoded.condition = secondary & 15u;
        if ((modrm >> 6) == 3u) {
            decoded.kind = X64_SETCC;
            decoded.destination = (modrm & 7u) | rm_extension;
            decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
        } else {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.conditional_set = 1;
            decoded.memory_access.width = 1;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_ram_only = 1;
        }
    } else if (prefetch) {
        ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm >> 6) == 3u || (modrm & 0x38u) > 0x18u)
            return DECODE_UNSUPPORTED;
        /* PREFETCHh is a non-faulting cache hint. Decode the full address
           encoding without issuing a guest data read or touching MMIO. */
        SkrX64MemoryAccess ignored;
        if (!decode_memory_address(code, size, &position, modrm, rex, instruction_pc, 0, &ignored))
            return DECODE_INCOMPLETE;
        if (position > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
        decoded.kind = X64_NOP;
    } else if (cmov || long_nop || extend_move) {
        if (opcode == 0x0f) ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const int to_memory = (modrm >> 6) != 3u;
        if (long_nop && (modrm & 0x38u)) return DECODE_UNSUPPORTED;
        /* Reject known overlength CS NOPs before a truncated displacement
           can incorrectly turn the decode into a guest fetch fault. */
        if (cs_long_nop && to_memory) {
            const unsigned mod = modrm >> 6, rm = modrm & 7u;
            size_t required = position + (rm == 4u);
            if (mod == 1u) required += 1;
            else if (mod == 2u || (mod == 0u && rm == 5u)) required += 4;
            else if (mod == 0u && rm == 4u && position < size &&
                     (code[position] & 7u) == 5u) required += 4;
            if (required > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
        }
        if (to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex, instruction_pc,
                                       0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
        } else if (segment != SKR_X64_ADDRESS_FLAT) {
            return DECODE_UNSUPPORTED;
        }
        if (extend_move) {
            decoded.source_width = movsxd ? (decoded.width == 64 ? 32 : decoded.width)
                                          : (secondary & 1u) ? 16 : 8;
            const int widens = decoded.source_width < decoded.width;
            if (!widens && !movsxd) return DECODE_UNSUPPORTED;
            decoded.kind = to_memory ? X64_MEMORY : widens ? X64_MOV_EXTEND : X64_MOV_REGISTER;
            decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
            decoded.operation = movzx ? USIR_OP_ZERO_EXTEND : USIR_OP_SIGN_EXTEND;
            if (to_memory) {
                decoded.memory_access.width = (uint8_t)(decoded.source_width / 8);
                if (widens) {
                    decoded.memory_access.load_register_width = (uint8_t)(decoded.width / 8);
                    decoded.memory_access.load_sign_extend = !movzx;
                }
                decoded.memory_access.data_register = (uint8_t)decoded.destination;
                decoded.memory_access.segment = (uint8_t)segment;
            } else {
                decoded.source = (modrm & 7u) | rm_extension;
                if (decoded.source_width == 8)
                    decoded.source_shift = byte_register_shift(&decoded.source, rex);
            }
        } else if (cmov) {
            decoded.kind = to_memory ? X64_MEMORY : X64_CMOV;
            decoded.conditional_move = 1;
            decoded.condition = secondary & 15u;
            decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
            decoded.source = (modrm & 7u) | rm_extension;
            if (to_memory) {
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.is_read_only_alu = 1;
                decoded.memory_access.segment = (uint8_t)segment;
            }
        }
    } else if (!rex && (opcode == 0xe9 || opcode == 0xeb || opcode == 0x0f ||
                       (opcode & 0xf0u) == 0x70u)) {
        unsigned count = 1;
        if (opcode == 0xe9 || opcode == 0xeb) {
            decoded.kind = X64_JMP;
            count = opcode == 0xe9 ? 4 : 1;
        } else {
            decoded.kind = X64_JCC;
            if (opcode == 0x0f) {
                if (position == size) return DECODE_INCOMPLETE;
                if ((code[position] & 0xf0u) != 0x80u) return DECODE_UNSUPPORTED;
                opcode = code[position++];
                count = 4;
            }
            decoded.condition = opcode & 15u;
        }
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.immediate = sign_extend(read_le(code + position, count), count * 8);
        position += count;
    } else if (!rex && (opcode == 0xfc || opcode == 0xfd)) {
        decoded.kind = X64_SET_DIRECTION;
        decoded.immediate = opcode == 0xfd;
    } else if (!rex && (opcode == 0x90 || opcode == 0xc3)) {
        decoded.kind = opcode == 0xc3 ? X64_RETURN : X64_NOP;
    } else {
        return DECODE_UNSUPPORTED;
    }
complete:
    if (cs_long_nop && position > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
    decoded.length = position;
    *out = decoded;
    return DECODE_SUPPORTED;
}

static UsirValue constant(UsirProgram *program, unsigned width, uint64_t value) {
    return usir_emit_value(program, USIR_OP_CONSTANT, usir_type_integer(width),
                           NULL, 0, value, 0);
}

static UsirValue read_register(UsirProgram *program, unsigned width,
                               unsigned index) {
    return usir_emit_value(program, USIR_OP_GET_REGISTER,
                           usir_type_integer(width), NULL, 0, 0, index);
}

static int set_register(UsirProgram *program, unsigned index, UsirValue value) {
    return value && usir_emit_effect(program, USIR_OP_SET_REGISTER,
                                    &value, 1, 0, index) == USIR_STATUS_OK;
}

static UsirValue read_move_register(UsirProgram *program, unsigned width,
                                    unsigned index, unsigned shift) {
    if (width >= 32) return read_register(program, width, index);
    return usir_emit_value(program, USIR_OP_GET_REGISTER_SLICE, usir_type_integer(width),
                           NULL, 0, shift, index);
}

static int write_move_register(UsirProgram *program, unsigned width, unsigned index,
                               unsigned shift, UsirValue value) {
    if (width >= 32) return set_register(program, index, value);
    return value && usir_emit_effect(program, USIR_OP_SET_REGISTER_SLICE,
                                     &value, 1, shift, index) == USIR_STATUS_OK;
}

static int set_flag(UsirProgram *program, UsirFlag flag, UsirValue value) {
    return value && usir_emit_effect(program, USIR_OP_SET_FLAG,
                                    &value, 1, 0, (uint32_t)flag) == USIR_STATUS_OK;
}

static UsirValue binary(UsirProgram *program, UsirOpcode operation,
                        unsigned width, UsirValue left, UsirValue right) {
    UsirValue inputs[] = {left, right};
    return usir_emit_value(program, operation, usir_type_integer(width),
                           inputs, 2, 0, 0);
}

uint64_t skr_x64_memory_address(const SkrX64MemoryAccess *access,
                                const UsirMachine *machine) {
    uint64_t address = access->displacement;
    if (access->base_register != SKR_X64_NO_ADDRESS_REGISTER)
        address += machine->registers[access->base_register];
    if (access->index_register != SKR_X64_NO_ADDRESS_REGISTER)
        address += machine->registers[access->index_register] << access->scale_shift;
    if (access->is_bit_string) {
        const uint64_t bit_offset = machine->registers[access->data_register];
        const uint64_t sign_fill = UINT64_C(0) - (bit_offset >> 63);
        /* Signed floor division by 64, then scale the qword index by eight. */
        const uint64_t qword_index = (bit_offset >> 6) | (sign_fill << 58);
        address += qword_index << 3;
    }
    return address;
}

static UsirValue emit_effective_address(UsirProgram *program,
                                        const SkrX64MemoryAccess *access, unsigned width) {
    UsirValue sum = 0;
    if (access->base_register != SKR_X64_NO_ADDRESS_REGISTER) {
        sum = read_register(program, width, access->base_register);
        if (!sum) return 0;
    }
    if (access->index_register != SKR_X64_NO_ADDRESS_REGISTER) {
        UsirValue index = access->base_register == access->index_register
                              ? sum : read_register(program, width, access->index_register);
        if (!index) return 0;
        for (unsigned shift = 0; shift < access->scale_shift; ++shift) {
            index = binary(program, USIR_OP_IADD, width, index, index);
            if (!index) return 0;
        }
        sum = sum ? binary(program, USIR_OP_IADD, width, sum, index) : index;
        if (!sum) return 0;
    }
    if (sum && !access->displacement) return sum;
    uint64_t offset = width == 32 ? (uint32_t)access->displacement : access->displacement;
    UsirValue displacement = constant(program, width, offset);
    if (!displacement) return 0;
    return sum ? binary(program, USIR_OP_IADD, width, sum, displacement)
               : displacement;
}

static UsirValue emit_integer_alu(UsirProgram *program, unsigned width,
                                 UsirOpcode operation, IntegerFlags flags,
                                 UsirValue left, UsirValue right);

static int lift_conditional_move(UsirProgram *program, const DecodedInstruction *instruction,
                                 UsirValue source);

static int lift_multiply(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue source);

static int lift_wide_multiply(UsirProgram *program, const DecodedInstruction *instruction,
                              UsirValue source);

static UsirValue emit_setcc_value(UsirProgram *program, unsigned condition);

static int lift_extend_move(UsirProgram *program, const DecodedInstruction *instruction,
                            UsirValue source) {
    if (!source) return 0;
    UsirValue value = usir_emit_value(program, instruction->operation,
                                      usir_type_integer(instruction->width), &source, 1, 0, 0);
    return write_move_register(program, instruction->width, instruction->destination, 0, value);
}

static int lift_compare_exchange(UsirProgram *program, UsirValue address,
                                 UsirValue prior, unsigned width, unsigned source_register) {
    const UsirType operand_type = usir_type_integer(width);
    const UsirType i64 = usir_type_integer(64);
    const UsirValue accumulator = read_register(program, width, 0);
    const UsirValue source = read_register(program, width, source_register);
    if (!source || !emit_integer_alu(program, width, USIR_OP_ISUB, X64_FLAGS_ALU,
                                      accumulator, prior))
        return 0;
    const UsirValue matched = binary(program, USIR_OP_ICMP_EQ, 1, accumulator, prior);
    const UsirValue memory_choice[] = {matched, source, prior};
    const UsirValue store[] = {
        address, usir_emit_value(program, USIR_OP_SELECT, operand_type, memory_choice, 3, 0, 0)
    };
    /* A match preserves all of RAX. Only a mismatch writes EAX or RAX. */
    const UsirValue full_accumulator = width == 64 ? accumulator : read_register(program, 64, 0);
    const UsirValue observed = width == 64 ? prior
        : usir_emit_value(program, USIR_OP_ZERO_EXTEND, i64, &prior, 1, 0, 0);
    const UsirValue accumulator_choice[] = {matched, full_accumulator, observed};
    const UsirValue next_accumulator =
        usir_emit_value(program, USIR_OP_SELECT, i64, accumulator_choice, 3, 0, 0);
    /* A failed comparison also writes the checked destination. */
    return store[1] && next_accumulator &&
           usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK &&
           set_register(program, 0, next_accumulator);
}

static int emit_bit_test_flags(UsirProgram *program, UsirValue bit) {
    if (!set_flag(program, USIR_FLAG_CARRY, bit)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_OVERFLOW, USIR_FLAG_SIGN, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    }
    return 1;
}

static int lift_memory_bit_test(UsirProgram *program, UsirValue address,
                                UsirValue prior, const DecodedInstruction *instruction) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    const UsirOpcode operation = instruction->operation;
    UsirValue mask;
    if (instruction->memory_bit_immediate) {
        mask = constant(program, 64, UINT64_C(1) << instruction->immediate);
    } else {
        const UsirValue index = read_register(program, 64, access->data_register);
        const UsirValue shift = binary(program, USIR_OP_IAND, 64, index, constant(program, 64, 63));
        mask = binary(program, USIR_OP_SHL, 64, constant(program, 64, 1), shift);
    }
    const UsirValue selected = binary(program, USIR_OP_IAND, 64, prior, mask);
    const UsirValue old_bit = binary(program, USIR_OP_ICMP_EQ, 1, selected, mask);
    if (!emit_bit_test_flags(program, old_bit)) return 0;
    if (!access->is_store) return 1;
    /* XOR clears only an already-set selected bit. */
    const UsirValue operand = operation == USIR_OP_IXOR ? selected : mask;
    const UsirValue value = binary(program, operation, 64, prior, operand);
    const UsirValue store[] = {address, value};
    return value && usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK;
}

static int set_common_flags(UsirProgram *program, unsigned width, UsirValue value,
                            UsirValue condition);

static int lift_memory_sar_one(UsirProgram *program, UsirValue address, UsirValue prior) {
    const UsirValue one = constant(program, 16, 1);
    const UsirValue shifted = binary(program, USIR_OP_ASHR, 16, prior, one);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT,
                                            usir_type_integer(1), &prior, 1, 0, 0);
    if (!shifted || !set_common_flags(program, 16, shifted, 0) ||
        !set_flag(program, USIR_FLAG_CARRY, carry) ||
        !set_flag(program, USIR_FLAG_OVERFLOW, constant(program, 1, 0)) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                         USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
        return 0;
    const UsirValue store[] = {address, shifted};
    return usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK;
}

static int lift_memory(UsirProgram *program, const DecodedInstruction *instruction) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    const unsigned width = instruction->width;
    /* The dispatcher projects a checked FS/GS or bit-string operand to offset zero. */
    UsirValue address = access->segment == SKR_X64_ADDRESS_FLAT && !access->is_bit_string
                            ? emit_effective_address(program, access, 64) : constant(program, 64, 0);
    if (!address) return 0;
    UsirValue prior = 0;
    if (!access->is_store || access->is_read_modify_write) {
        prior = usir_emit_value(
            program, USIR_OP_LOAD, usir_type_integer(access->width * 8u),
            &address, 1, 0, 0);
        if (instruction->wide_multiply)
            return lift_wide_multiply(program, instruction, prior);
        if (instruction->memory_sar_one)
            return lift_memory_sar_one(program, address, prior);
        if (instruction->compare_exchange)
            return lift_compare_exchange(program, address, prior, width, instruction->source);
        if (access->is_bit_string || instruction->memory_bit_immediate)
            return lift_memory_bit_test(program, address, prior, instruction);
        if (access->load_register_width) return lift_extend_move(program, instruction, prior);
        if (access->is_read_only_alu && instruction->conditional_move)
            return lift_conditional_move(program, instruction, prior);
        if (access->is_read_only_alu) {
            if (instruction->operation == USIR_OP_IMUL) return lift_multiply(program, instruction, prior);
            UsirValue other = instruction->alu_uses_immediate
                ? constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)))
                : read_move_register(program, width, instruction->source, instruction->source_shift);
            UsirValue left = instruction->alu_memory_source ? other : prior;
            UsirValue right = instruction->alu_memory_source ? prior : other;
            UsirValue value = emit_integer_alu(program, width, instruction->operation,
                                              instruction->integer_flags, left, right);
            return value && (instruction->compare_only ||
                             write_move_register(program, width, instruction->destination,
                                                 instruction->destination_shift, value));
        }
        if (!access->is_store)
            return write_move_register(program, width, instruction->destination,
                                       instruction->destination_shift, prior);
    }
    UsirValue value;
    if (instruction->conditional_set)
        value = emit_setcc_value(program, instruction->condition);
    else if (instruction->alu_uses_immediate)
        value = constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)));
    else if (access->is_immediate_store)
        value = constant(program, width, access->store_value);
    else
        value = read_move_register(program, width, instruction->source, instruction->source_shift);
    if (instruction->memory_negate)
        value = emit_integer_alu(program, width, USIR_OP_ISUB, X64_FLAGS_ALU,
                                 constant(program, width, 0), prior);
    else if (access->is_read_modify_write)
        value = emit_integer_alu(program, width, instruction->operation,
                                 instruction->integer_flags, prior, value);
    UsirValue inputs[] = {address, value};
    return value && usir_emit_effect(program, USIR_OP_STORE, inputs, 2, 0, 0) == USIR_STATUS_OK &&
           (!instruction->add_exchange || write_move_register(program, width, instruction->source, 0, prior));
}

static UsirValue read_flag(UsirProgram *program, UsirFlag flag) {
    return usir_emit_value(program, USIR_OP_GET_FLAG, usir_type_integer(1),
                           NULL, 0, 0, (uint32_t)flag);
}

static UsirValue branch_condition(UsirProgram *program, unsigned condition) {
    UsirValue value;
    UsirValue other;
    /* Each odd x86 condition code negates the preceding even condition. */
    switch (condition >> 1) {
    case 0: value = read_flag(program, USIR_FLAG_OVERFLOW); break;
    case 1: value = read_flag(program, USIR_FLAG_CARRY); break;
    case 2: value = read_flag(program, USIR_FLAG_ZERO); break;
    case 3:
        value = read_flag(program, USIR_FLAG_CARRY);
        other = read_flag(program, USIR_FLAG_ZERO);
        value = binary(program, USIR_OP_IOR, 1, value, other);
        break;
    case 4: value = read_flag(program, USIR_FLAG_SIGN); break;
    case 5: value = read_flag(program, USIR_FLAG_PARITY); break;
    default:
        value = read_flag(program, USIR_FLAG_SIGN);
        other = read_flag(program, USIR_FLAG_OVERFLOW);
        value = binary(program, USIR_OP_IXOR, 1, value, other);
        if (condition >= 14) {
            other = read_flag(program, USIR_FLAG_ZERO);
            value = binary(program, USIR_OP_IOR, 1, value, other);
        }
        break;
    }
    if (value && (condition & 1u)) {
        UsirValue one = constant(program, 1, 1);
        if (!one) return 0;
        value = binary(program, USIR_OP_IXOR, 1, value, one);
    }
    return value;
}

static int lift_conditional_move(UsirProgram *program, const DecodedInstruction *instruction,
                                 UsirValue source) {
    const unsigned width = instruction->width;
    const unsigned dest = instruction->destination;
    UsirValue inputs[] = {branch_condition(program, instruction->condition), source,
                          read_move_register(program, width, dest, 0)};
    UsirValue selected = usir_emit_value(program, USIR_OP_SELECT,
                                         usir_type_integer(width), inputs, 3, 0, 0);
    return write_move_register(program, width, dest, 0, selected);
}

static UsirValue emit_setcc_value(UsirProgram *program, unsigned condition) {
    const UsirValue inputs[] = {branch_condition(program, condition),
                                 constant(program, 8, 1), constant(program, 8, 0)};
    return usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(8), inputs, 3, 0, 0);
}

static int lift_setcc(UsirProgram *program, const DecodedInstruction *instruction) {
    UsirValue selected = emit_setcc_value(program, instruction->condition);
    return write_move_register(program, 8, instruction->destination,
                               instruction->destination_shift, selected);
}

static int set_flag_when(UsirProgram *program, UsirValue condition, UsirFlag flag, UsirValue value) {
    if (!condition) return set_flag(program, flag, value);
    UsirValue inputs[] = {condition, value};
    return usir_emit_effect(program, USIR_OP_SET_FLAG_IF, inputs, 2, 0, flag) == USIR_STATUS_OK;
}

static int set_common_flags(UsirProgram *program, unsigned width, UsirValue value,
                            UsirValue condition) {
    UsirType i1 = usir_type_integer(1);
    UsirValue zero = constant(program, width, 0);
    if (!zero) return 0;
    UsirValue zf = binary(program, USIR_OP_ICMP_EQ, 1, value, zero);
    UsirValue sf = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                   &value, 1, width - 1, 0);
    UsirValue pf = usir_emit_value(program, USIR_OP_PARITY8, i1, &value, 1, 0, 0);
    return set_flag_when(program, condition, USIR_FLAG_ZERO, zf) &&
           set_flag_when(program, condition, USIR_FLAG_SIGN, sf) &&
           set_flag_when(program, condition, USIR_FLAG_PARITY, pf);
}

static UsirValue emit_integer_alu(UsirProgram *program, unsigned width,
                                 UsirOpcode operation, IntegerFlags flags,
                                 UsirValue left, UsirValue right) {
    if (!left || !right) return 0;
    const UsirValue ordinary = binary(program, operation, width, left, right);
    UsirValue value = ordinary;
    if (flags == X64_FLAGS_UNCHANGED) return value;
    UsirValue carry_in = 0;
    if (flags == X64_FLAGS_ADD_CARRY || flags == X64_FLAGS_SUBTRACT_BORROW) {
        carry_in = read_flag(program, USIR_FLAG_CARRY);
        const UsirValue one = constant(program, width, 1);
        const UsirValue adjusted = binary(program, operation, width, ordinary, one);
        const UsirValue inputs[] = {carry_in, adjusted, ordinary};
        value = usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(width), inputs, 3, 0, 0);
    }
    if (!value || !set_common_flags(program, width, value, 0)) return 0;

    if (operation == USIR_OP_IADD || operation == USIR_OP_ISUB) {
        UsirType i1 = usir_type_integer(1);
        const UsirValue inputs[] = {left, right, value};
        if (flags != X64_FLAGS_PRESERVE_CARRY) {
            const UsirValue carry_inputs[] = {left, right, ordinary};
            UsirValue cf = operation == USIR_OP_IADD
                               ? usir_emit_value(program, USIR_OP_CARRY_ADD, i1, carry_inputs, 3, 0, 0)
                               : binary(program, USIR_OP_ICMP_ULT, 1, left, right);
            if (carry_in) {
                /* The extra step wraps at all ones for ADC, or at zero for SBB. */
                const int add = flags == X64_FLAGS_ADD_CARRY;
                const UsirValue boundary = add ? constant(program, width, UINT64_MAX >> (64 - width)) : right;
                const UsirValue equal = binary(program, USIR_OP_ICMP_EQ, 1, add ? ordinary : left, boundary);
                const UsirValue extra = binary(program, USIR_OP_IAND, 1, carry_in, equal);
                cf = binary(program, USIR_OP_IOR, 1, cf, extra);
            }
            if (!set_flag(program, USIR_FLAG_CARRY, cf)) return 0;
        }
        UsirOpcode overflow = operation == USIR_OP_IADD
                                  ? USIR_OP_OVERFLOW_ADD : USIR_OP_OVERFLOW_SUB;
        UsirValue of = usir_emit_value(program, overflow, i1, inputs, 3, 0, 0);
        UsirValue af = usir_emit_value(program, USIR_OP_AUX_CARRY, i1, inputs, 3, 0, 0);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, of) ||
            !set_flag(program, USIR_FLAG_AUXILIARY, af))
            return 0;
    } else {
        UsirValue zero = constant(program, 1, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, zero) ||
            !set_flag(program, USIR_FLAG_OVERFLOW, zero) ||
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
            return 0;
    }
    return value;
}

static int lift_alu(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned dest = instruction->destination;
    UsirValue left = read_move_register(program, width, dest, instruction->destination_shift);
    UsirValue right;
    if (instruction->kind == X64_NEGATE) {
        right = left;
        left = constant(program, width, 0);
    } else if (instruction->kind == X64_ALU_IMMEDIATE) {
        right = constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)));
    } else {
        right = instruction->source == dest && instruction->source_shift == instruction->destination_shift
            ? left : read_move_register(program, width, instruction->source, instruction->source_shift);
    }
    UsirValue value = emit_integer_alu(program, width, instruction->operation,
                                       instruction->integer_flags, left, right);
    return value && (instruction->compare_only ||
                     write_move_register(program, width, dest, instruction->destination_shift, value));
}

static UsirValue multiply_immediate_overflow(UsirProgram *program, unsigned width,
                                              UsirValue source, uint64_t multiplier) {
    if (!multiplier) return constant(program, 1, 0);
    const uint64_t sign = UINT64_C(1) << (width - 1);
    const uint64_t max = sign - 1;
    const int negative = (multiplier >> 63) != 0;
    const uint64_t magnitude = negative ? 0 - multiplier : multiplier;
    const uint64_t lower_magnitude = (negative ? max : sign) / magnitude;
    uint64_t upper = (negative ? sign : max) / magnitude;
    if (upper > max) upper = max;
    /* Bias signed operands into unsigned order. Only sources in this range fit. */
    const UsirValue biased = binary(program, USIR_OP_IXOR, width, source,
                                   constant(program, width, sign));
    const UsirValue below = binary(program, USIR_OP_ICMP_ULT, 1, biased,
                                  constant(program, width, sign - lower_magnitude));
    const UsirValue above = binary(program, USIR_OP_ICMP_ULT, 1,
                                  constant(program, width, sign + upper), biased);
    return binary(program, USIR_OP_IOR, 1, below, above);
}

static UsirValue multiply_qword_high(UsirProgram *program, UsirValue left, UsirValue right) {
    const UsirValue split = constant(program, 64, 32);
    const UsirValue mask = constant(program, 64, UINT32_MAX);
    const UsirValue left_high = binary(program, USIR_OP_ASHR, 64, left, split);
    const UsirValue right_high = binary(program, USIR_OP_ASHR, 64, right, split);
    const UsirValue left_low = binary(program, USIR_OP_IAND, 64, left, mask);
    const UsirValue right_low = binary(program, USIR_OP_IAND, 64, right, mask);

    /* Each signed high half times an unsigned low half fits i64 even after
       adding an unsigned 32-bit carry. Recover each carry with a signed shift. */
    const UsirValue low_product = binary(program, USIR_OP_IMUL, 64, left_low, right_low);
    const UsirValue low_carry = binary(program, USIR_OP_LSHR, 64, low_product, split);
    const UsirValue left_cross = binary(program, USIR_OP_IMUL, 64, left_high, right_low);
    const UsirValue left_sum = binary(program, USIR_OP_IADD, 64, left_cross, low_carry);
    const UsirValue left_carry = binary(program, USIR_OP_ASHR, 64, left_sum, split);
    const UsirValue left_remainder = binary(program, USIR_OP_IAND, 64, left_sum, mask);
    const UsirValue right_cross = binary(program, USIR_OP_IMUL, 64, left_low, right_high);
    const UsirValue right_sum = binary(program, USIR_OP_IADD, 64, right_cross, left_remainder);
    const UsirValue right_carry = binary(program, USIR_OP_ASHR, 64, right_sum, split);
    const UsirValue carries = binary(program, USIR_OP_IADD, 64, left_carry, right_carry);
    const UsirValue high_product = binary(program, USIR_OP_IMUL, 64, left_high, right_high);
    return binary(program, USIR_OP_IADD, 64, high_product, carries);
}

/* Both signed and unsigned products use the same low word. The signed
   64-bit high half can be converted to unsigned by adding the other
   operand for each negative input, modulo 2^64. */
static UsirValue multiply_unsigned_qword_high(UsirProgram *program, UsirValue a,
                                               UsirValue b, UsirValue high) {
    const UsirValue shift = constant(program, 64, 63);
    const UsirValue a_sign = binary(program, USIR_OP_ASHR, 64, a, shift);
    const UsirValue b_sign = binary(program, USIR_OP_ASHR, 64, b, shift);
    const UsirValue corr_a = binary(program, USIR_OP_IAND, 64, a_sign, b);
    const UsirValue corr_b = binary(program, USIR_OP_IAND, 64, b_sign, a);
    return binary(program, USIR_OP_IADD, 64,
                  binary(program, USIR_OP_IADD, 64, high, corr_a), corr_b);
}

/* A low architectural lane is merged explicitly in 64-bit USIR so
   writing AX or DX does not require an implicit narrowing operation. */
static int write_product_lane(UsirProgram *program, unsigned reg, unsigned width,
                              UsirValue value) {
    if (width == 64 || width == 32) return set_register(program, reg, value);
    const uint64_t mask = UINT64_MAX >> (64 - width);
    const UsirValue prior = read_register(program, 64, reg);
    const UsirValue upper = binary(program, USIR_OP_IAND, 64, prior,
                                   constant(program, 64, ~mask));
    const UsirValue low = binary(program, USIR_OP_IAND, 64, value,
                                 constant(program, 64, mask));
    return set_register(program, reg, binary(program, USIR_OP_IOR, 64, upper, low));
}

static int lift_wide_multiply(UsirProgram *program, const DecodedInstruction *instruction,
                              UsirValue source) {
    const unsigned width = instruction->width;
    const int signed_product = instruction->wide_multiply == 2;
    const UsirValue accumulator = read_move_register(program, width, 0, 0);
    UsirValue a = accumulator, b = source;
    if (!a || !b) return 0;
    if (width < 64) {
        const UsirOpcode ext = signed_product ? USIR_OP_SIGN_EXTEND : USIR_OP_ZERO_EXTEND;
        a = usir_emit_value(program, ext, usir_type_integer(64), &accumulator, 1, 0, 0);
        b = usir_emit_value(program, ext, usir_type_integer(64), &source, 1, 0, 0);
    }
    const UsirValue product = binary(program, USIR_OP_IMUL, 64, a, b);
    const UsirValue mask = constant(program, 64, UINT64_MAX >> (64 - width));
    const UsirValue low = binary(program, USIR_OP_IAND, 64, product, mask);
    UsirValue high;
    if (width == 64) {
        high = multiply_qword_high(program, a, b);
        if (!signed_product) high = multiply_unsigned_qword_high(program, a, b, high);
    } else {
        high = binary(program, USIR_OP_IAND, 64,
            binary(program, USIR_OP_LSHR, 64, product, constant(program, 64, width)), mask);
    }
    UsirValue expected_high = constant(program, 64, 0);
    if (signed_product) {
        const UsirValue shifted = width == 64 ? low :
            binary(program, USIR_OP_SHL, 64, low, constant(program, 64, 64 - width));
        const UsirValue sign = binary(program, USIR_OP_ASHR, 64, shifted,
                                      constant(program, 64, 63));
        expected_high = binary(program, USIR_OP_IAND, 64, sign, mask);
    }
    const UsirValue fits = binary(program, USIR_OP_ICMP_EQ, 1, high, expected_high);
    const UsirValue overflow = binary(program, USIR_OP_IXOR, 1, fits, constant(program, 1, 1));
    if (!set_flag(program, USIR_FLAG_CARRY, overflow) ||
        !set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_SIGN, USIR_FLAG_ZERO, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i)
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    /* Byte MUL/IMUL writes AX, not AL and DL. */
    if (width == 8) return write_product_lane(program, 0, 16, product);
    return write_product_lane(program, 0, width, low) &&
           write_product_lane(program, 2, width, high);
}

static UsirValue multiply_register_overflow(UsirProgram *program, unsigned width,
                                            UsirValue left, UsirValue right, UsirValue product) {
    UsirValue full_or_high;
    UsirValue sign_extension;
    if (width <= 32) {
        const UsirType i64 = usir_type_integer(64);
        const UsirValue wide_left = usir_emit_value(program, USIR_OP_SIGN_EXTEND, i64, &left, 1, 0, 0);
        const UsirValue wide_right = usir_emit_value(program, USIR_OP_SIGN_EXTEND, i64, &right, 1, 0, 0);
        full_or_high = binary(program, USIR_OP_IMUL, 64, wide_left, wide_right);
        sign_extension = usir_emit_value(program, USIR_OP_SIGN_EXTEND, i64, &product, 1, 0, 0);
    } else {
        full_or_high = multiply_qword_high(program, left, right);
        sign_extension = binary(program, USIR_OP_ASHR, 64, product, constant(program, 64, 63));
    }
    const UsirValue fits = binary(program, USIR_OP_ICMP_EQ, 1, full_or_high, sign_extension);
    return binary(program, USIR_OP_IXOR, 1, fits, constant(program, 1, 1));
}

static int lift_multiply(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue source) {
    const unsigned width = instruction->width;
    const int immediate = instruction->alu_uses_immediate;
    const int same_register = instruction->kind == X64_MULTIPLY_REGISTER &&
                              instruction->destination == instruction->source;
    const UsirValue factor = immediate
        ? constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)))
        : same_register ? source : read_move_register(program, width, instruction->destination, 0);
    const UsirValue value = binary(program, USIR_OP_IMUL, width, source, factor);
    if (!value) return 0;
    const UsirValue overflow = immediate
        ? multiply_immediate_overflow(program, width, source, instruction->immediate)
        : multiply_register_overflow(program, width, source, factor, value);
    if (!set_flag(program, USIR_FLAG_CARRY, overflow) ||
        !set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_SIGN, USIR_FLAG_ZERO, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    }
    return write_move_register(program, width, instruction->destination, 0, value);
}

static int lift_bit_test_register(UsirProgram *program, const DecodedInstruction *instruction) {
    const UsirValue source = read_register(program, 64, instruction->source);
    const UsirValue index = read_register(program, 64, instruction->destination);
    const UsirValue shift = binary(program, USIR_OP_IAND, 64, index, constant(program, 64, 63));
    const UsirValue mask = binary(program, USIR_OP_SHL, 64, constant(program, 64, 1), shift);
    const UsirValue selected = binary(program, USIR_OP_IAND, 64, source, mask);
    const UsirValue bit = binary(program, USIR_OP_ICMP_EQ, 1, selected, mask);
    return bit && emit_bit_test_flags(program, bit);
}

static int lift_bit_test_immediate(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned reg = instruction->source;
    UsirValue source = read_move_register(program, width, reg, 0);
    if (!source) return 0;
    UsirValue bit = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                    &source, 1, instruction->immediate, 0);
    if (!emit_bit_test_flags(program, bit)) return 0;
    if (instruction->kind == X64_BIT_TEST_SET_IMMEDIATE) {
        UsirValue mask = constant(program, width, UINT64_C(1) << instruction->immediate);
        UsirValue value = binary(program, USIR_OP_IOR, width, source, mask);
        return write_move_register(program, width, reg, 0, value);
    }
    return 1;
}

static int lift_bit_scan(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const int reverse = instruction->kind == X64_BIT_SCAN_REVERSE;
    const unsigned dest = instruction->destination;
    const UsirType i64 = usir_type_integer(64);
    const UsirValue zero = constant(program, 64, 0);
    const UsirValue prior = read_register(program, 64, dest);
    UsirValue candidates = instruction->source == dest ? prior
        : read_register(program, 64, instruction->source);
    if (width < 64)
        candidates = binary(program, USIR_OP_IAND, 64, candidates,
                            constant(program, 64, UINT64_MAX >> (64 - width)));
    const UsirValue source_zero = binary(program, USIR_OP_ICMP_EQ, 1, candidates, zero);
    UsirValue index = zero;
    /* BSF prefers the low half; BSR prefers the high half whenever it is nonempty. */
    for (unsigned step = width / 2; step; step /= 2) {
        const UsirValue distance = constant(program, 64, step);
        const UsirValue shifted = binary(program, USIR_OP_LSHR, 64, candidates, distance);
        UsirValue skip;
        if (reverse) {
            skip = binary(program, USIR_OP_ICMP_ULT, 1, zero, shifted);
        } else {
            const UsirValue mask = constant(program, 64, (UINT64_C(1) << step) - 1);
            const UsirValue lower = binary(program, USIR_OP_IAND, 64, candidates, mask);
            skip = binary(program, USIR_OP_ICMP_EQ, 1, lower, zero);
        }
        const UsirValue candidates_choice[] = {skip, shifted, candidates};
        const UsirValue distance_choice[] = {skip, distance, zero};
        candidates = usir_emit_value(program, USIR_OP_SELECT, i64, candidates_choice, 3, 0, 0);
        const UsirValue increment = usir_emit_value(program, USIR_OP_SELECT, i64, distance_choice, 3, 0, 0);
        index = binary(program, USIR_OP_IOR, 64, index, increment);
    }

    if (!set_flag(program, USIR_FLAG_ZERO, source_zero)) return 0;
    static const UsirFlag undefined[] = {
        USIR_FLAG_CARRY, USIR_FLAG_OVERFLOW, USIR_FLAG_SIGN, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG,
                             NULL, 0, 0, undefined[i]) != USIR_STATUS_OK) return 0;
    }
    if (width == 16) {
        const UsirValue upper = binary(program, USIR_OP_IAND, 64, prior,
                                       constant(program, 64, ~UINT64_C(0xffff)));
        index = binary(program, USIR_OP_IOR, 64, upper, index);
    }
    /* On zero input, keep the full destination as our deterministic undefined value. */
    const UsirValue result_choice[] = {source_zero, prior, index};
    return set_register(program, dest,
                        usir_emit_value(program, USIR_OP_SELECT, i64, result_choice, 3, 0, 0));
}

static UsirValue shift_overflow_at_one(UsirProgram *program, const DecodedInstruction *instruction,
                                       UsirValue old, UsirValue shifted, UsirValue carry) {
    if (instruction->operation == USIR_OP_ASHR) return constant(program, 1, 0);
    const int left = instruction->operation == USIR_OP_SHL;
    UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                     left ? &shifted : &old, 1, instruction->width - 1, 0);
    return left ? binary(program, USIR_OP_IXOR, 1, sign, carry) : sign;
}

static int lift_shift_cl(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue old) {
    const unsigned width = instruction->width;
    const int left = instruction->operation == USIR_OP_SHL;
    const UsirType i1 = usir_type_integer(1);
    const UsirValue zero = constant(program, width, 0);
    const UsirValue one = constant(program, width, 1);
    const UsirValue mask = constant(program, width, width - 1);
    const UsirValue count = binary(program, USIR_OP_IAND, width, read_register(program, width, 1), mask);
    const UsirValue nonzero = binary(program, USIR_OP_ICMP_ULT, 1, zero, count);
    const UsirValue single = binary(program, USIR_OP_ICMP_EQ, 1, count, one);
    const UsirValue multiple = binary(program, USIR_OP_ICMP_ULT, 1, one, count);
    const UsirValue shifted = binary(program, instruction->operation, width, old, count);
    if (!nonzero || !single || !multiple || !shifted ||
        !set_common_flags(program, width, shifted, nonzero)) return 0;

    /* Mask the carry's auxiliary shift too, so count zero never faults. */
    const UsirValue displacement = binary(program, USIR_OP_ISUB, width,
                                          left ? zero : count, left ? count : one);
    const UsirValue carry_distance = binary(program, USIR_OP_IAND, width, displacement, mask);
    const UsirValue carry_source = binary(program, USIR_OP_LSHR, width, old, carry_distance);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                           &carry_source, 1, 0, 0);
    const UsirValue overflow = shift_overflow_at_one(program, instruction, old, shifted, carry);
    return set_flag_when(program, nonzero, USIR_FLAG_CARRY, carry) &&
           set_flag_when(program, single, USIR_FLAG_OVERFLOW, overflow) &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &multiple, 1,
                            0, USIR_FLAG_OVERFLOW) == USIR_STATUS_OK &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &nonzero, 1,
                            0, USIR_FLAG_AUXILIARY) == USIR_STATUS_OK &&
           set_register(program, instruction->destination, shifted);
}

static int lift_shift_right_narrow(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned count = (unsigned)instruction->immediate;
    if (!count) return 1;
    const unsigned lane = instruction->destination_shift;
    const unsigned dest = instruction->destination;
    const uint64_t lane_mask = ((UINT64_C(1) << width) - 1) << lane;
    const UsirValue old = read_register(program, 64, dest);
    const UsirValue source = binary(program, USIR_OP_IAND, 64, old, constant(program, 64, lane_mask));
    const UsirValue shifted = binary(program, USIR_OP_LSHR, 64, source, constant(program, 64, lane + count));
    /* A nonzero logical right shift leaves the narrow sign bit clear. */
    if (!shifted || !set_common_flags(program, 64, shifted, 0) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
        return 0;
    const UsirType i1 = usir_type_integer(1);
    if (count < width) {
        const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, lane + count - 1, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, carry)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_CARRY) != USIR_STATUS_OK) {
        return 0;
    }
    if (count == 1) {
        const UsirValue overflow = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, lane + width - 1, 0);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) {
        return 0;
    }
    const UsirValue neighbors = binary(program, USIR_OP_IAND, 64, old, constant(program, 64, ~lane_mask));
    const UsirValue value = lane ? binary(program, USIR_OP_SHL, 64, shifted, constant(program, 64, lane)) : shifted;
    return set_register(program, dest, binary(program, USIR_OP_IOR, 64, neighbors, value));
}

/* Narrow Group 2 uses widened USIR values: x86 masks counts to five
   bits, not to the operand width. Widening avoids an out-of-range host
   shift and handles 8/16-bit operands with counts above their width. */
static int lift_narrow_shift_family(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width, lane = instruction->destination_shift;
    const unsigned dest = instruction->destination;
    const uint64_t mask_bits = UINT64_MAX >> (64 - width);
    const int left = instruction->operation == USIR_OP_SHL;
    const int arithmetic = instruction->operation == USIR_OP_ASHR;
    const UsirType i1 = usir_type_integer(1);
    const UsirValue zero = constant(program, 64, 0), one = constant(program, 64, 1);
    const UsirValue mask = constant(program, 64, mask_bits);
    const UsirValue narrow = read_move_register(program, width, dest, lane);
    const UsirValue old = usir_emit_value(program, arithmetic ? USIR_OP_SIGN_EXTEND : USIR_OP_ZERO_EXTEND,
        usir_type_integer(64), &narrow, 1, 0, 0);
    const UsirValue count = instruction->shift_from_cl ?
        binary(program, USIR_OP_IAND, 64, read_register(program, 64, 1), constant(program, 64, 31)) :
        constant(program, 64, instruction->immediate);
    const UsirValue nonzero = binary(program, USIR_OP_ICMP_ULT, 1, zero, count);
    const UsirValue single = binary(program, USIR_OP_ICMP_EQ, 1, count, one);
    const UsirValue multiple = binary(program, USIR_OP_ICMP_ULT, 1, one, count);
    const UsirValue shifted = binary(program, USIR_OP_IAND, 64,
        binary(program, instruction->operation, 64, old, count), mask);
    const UsirValue sf = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &shifted, 1, width-1, 0);
    const UsirValue pf = usir_emit_value(program, USIR_OP_PARITY8, i1, &shifted, 1, 0, 0);
    const UsirValue zf = binary(program, USIR_OP_ICMP_EQ, 1, shifted, zero);
    const UsirValue distance = binary(program, USIR_OP_IAND, 64,
        binary(program, USIR_OP_ISUB, 64, left ? constant(program,64,width) : count,
               left ? count : one), constant(program,64,63));
    const UsirValue carry_source = binary(program, USIR_OP_LSHR, 64, old, distance);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &carry_source, 1, 0, 0);
    const UsirValue old_sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1,width-1,0);
    const UsirValue overflow = arithmetic ? constant(program,1,0) :
        left ? binary(program,USIR_OP_IXOR,1,sf,carry) : old_sign;
    if (!set_flag_when(program,nonzero,USIR_FLAG_SIGN,sf) ||
        !set_flag_when(program,nonzero,USIR_FLAG_ZERO,zf) ||
        !set_flag_when(program,nonzero,USIR_FLAG_PARITY,pf) ||
        !set_flag_when(program,single,USIR_FLAG_OVERFLOW,overflow) ||
        usir_emit_effect(program,USIR_OP_UNDEFINE_FLAG_IF,&multiple,1,0,USIR_FLAG_OVERFLOW)!=USIR_STATUS_OK ||
        usir_emit_effect(program,USIR_OP_UNDEFINE_FLAG_IF,&nonzero,1,0,USIR_FLAG_AUXILIARY)!=USIR_STATUS_OK)
        return 0;
    if (arithmetic) {
        if (!set_flag_when(program,nonzero,USIR_FLAG_CARRY,carry)) return 0;
    } else {
        const UsirValue in_range = binary(program,USIR_OP_ICMP_ULT,1,count,constant(program,64,width));
        const UsirValue valid = binary(program,USIR_OP_IAND,1,nonzero,in_range);
        const UsirValue invalid = binary(program,USIR_OP_IXOR,1,in_range,constant(program,1,1));
        if (!set_flag_when(program,valid,USIR_FLAG_CARRY,carry) ||
            usir_emit_effect(program,USIR_OP_UNDEFINE_FLAG_IF,&invalid,1,0,USIR_FLAG_CARRY)!=USIR_STATUS_OK)
            return 0;
    }
    const UsirValue neighbors = binary(program,USIR_OP_IAND,64,read_register(program,64,dest),
        constant(program,64,~(mask_bits<<lane)));
    const UsirValue value = lane ? binary(program,USIR_OP_SHL,64,shifted,constant(program,64,lane)) : shifted;
    return set_register(program,dest,binary(program,USIR_OP_IOR,64,neighbors,value));
}

static int lift_shift(UsirProgram *program, const DecodedInstruction *instruction) {
    if (instruction->narrow_shift_family) return lift_narrow_shift_family(program,instruction);
    const unsigned width = instruction->width;
    if (width == 8 || width == 16) return lift_shift_right_narrow(program, instruction);
    const unsigned dest = instruction->destination;
    const unsigned count = (unsigned)instruction->immediate;
    const UsirValue old = read_register(program, width, dest);
    if (instruction->shift_from_cl) return old && lift_shift_cl(program, instruction, old);
    if (!old || !count) return set_register(program, dest, old);

    const UsirValue amount = constant(program, width, count);
    if (!amount) return 0;
    const int left = instruction->operation == USIR_OP_SHL;
    const UsirValue shifted = binary(program, instruction->operation, width, old, amount);
    if (!shifted || !set_common_flags(program, width, shifted, 0)) return 0;
    const UsirType i1 = usir_type_integer(1);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1,
                                           &old, 1, left ? width - count : count - 1, 0);
    if (!set_flag(program, USIR_FLAG_CARRY, carry) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                         USIR_FLAG_AUXILIARY) != USIR_STATUS_OK)
        return 0;
    if (count == 1) {
        const UsirValue overflow = shift_overflow_at_one(program, instruction, old, shifted, carry);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                                USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) {
        return 0;
    }
    return set_register(program, dest, shifted);
}

/* One widened rotate lowering for every System register width/count form.
   The masked instruction count governs flags; its modulo-width distance
   governs the data rotation. Neither shift can reach the host word size. */
/* RCL/RCR rotate a width+1-bit ring represented by two limbs. Compose
   constant power-of-two steps selected by the effective count. */
static UsirValue select_integer(UsirProgram *p, unsigned width, UsirValue test,
                                UsirValue yes, UsirValue no) {
    const UsirValue inputs[] = {test,yes,no};
    return usir_emit_value(p,USIR_OP_SELECT,usir_type_integer(width),inputs,3,0,0);
}
static int lift_rotate_carry_family(UsirProgram *p, const DecodedInstruction *insn) {
    const unsigned w=insn->width, lane=insn->destination_shift, dest=insn->destination;
    const int rightward=insn->kind==X64_ROTATE_RIGHT_IMMEDIATE;
    const uint64_t bits=UINT64_MAX>>(64-w);
    const UsirType i1=usir_type_integer(1);
    const UsirValue zero=constant(p,64,0), one=constant(p,64,1), mask=constant(p,64,bits);
    const UsirValue prior=read_register(p,64,dest);
    UsirValue value=binary(p,USIR_OP_IAND,64,
        lane?binary(p,USIR_OP_LSHR,64,prior,constant(p,64,lane)):prior,mask);
    const UsirValue count=insn->shift_from_cl?
        binary(p,USIR_OP_IAND,64,read_register(p,64,1),constant(p,64,w==64?63:31)):
        constant(p,64,insn->immediate);
    UsirValue distance=count;
    if (w<32) {
        const UsirValue modulus=constant(p,64,w+1);
        for (unsigned k=0;k<(w==8?3u:1u);++k) {
            const UsirValue small=binary(p,USIR_OP_ICMP_ULT,1,distance,modulus);
            const UsirValue reduced=binary(p,USIR_OP_ISUB,64,distance,modulus);
            distance=select_integer(p,64,small,distance,reduced);
        }
    }
    const UsirValue active=binary(p,USIR_OP_ICMP_ULT,1,zero,distance);
    const UsirValue cf=usir_emit_value(p,USIR_OP_GET_FLAG,i1,&active,1,0,USIR_FLAG_CARRY);
    UsirValue carry=select_integer(p,64,cf,one,zero);
    for (unsigned k=1,bit=0;k<=w && k<=32;k*=2,++bit) {
        const UsirValue enabled=usir_emit_value(p,USIR_OP_EXTRACT_BIT,i1,&distance,1,bit,0);
        const UsirValue shifted=binary(p,rightward?USIR_OP_LSHR:USIR_OP_SHL,64,value,constant(p,64,k));
        const UsirValue inserted=binary(p,USIR_OP_SHL,64,carry,constant(p,64,rightward?w-k:k-1));
        UsirValue next=binary(p,USIR_OP_IOR,64,shifted,inserted);
        if (k>1) {
            const UsirValue wrapped=binary(p,rightward?USIR_OP_SHL:USIR_OP_LSHR,64,value,
                                           constant(p,64,w+1-k));
            next=binary(p,USIR_OP_IOR,64,next,wrapped);
        }
        next=binary(p,USIR_OP_IAND,64,next,mask);
        const UsirValue out=binary(p,USIR_OP_IAND,64,
            binary(p,USIR_OP_LSHR,64,value,constant(p,64,rightward?k-1:w-k)),one);
        value=select_integer(p,64,enabled,next,value);
        carry=select_integer(p,64,enabled,out,carry);
    }
    const UsirValue carry_bit=usir_emit_value(p,USIR_OP_EXTRACT_BIT,i1,&carry,1,0,0);
    const UsirValue msb=usir_emit_value(p,USIR_OP_EXTRACT_BIT,i1,&value,1,w-1,0);
    const UsirValue second=rightward?
        usir_emit_value(p,USIR_OP_EXTRACT_BIT,i1,&value,1,w-2,0):carry_bit;
    const UsirValue of=binary(p,USIR_OP_IXOR,1,msb,second);
    const UsirValue single=binary(p,USIR_OP_ICMP_EQ,1,count,one);
    const UsirValue multiple=binary(p,USIR_OP_IAND,1,active,
        binary(p,USIR_OP_ICMP_ULT,1,one,count));
    if (!set_flag_when(p,active,USIR_FLAG_CARRY,carry_bit) ||
        !set_flag_when(p,single,USIR_FLAG_OVERFLOW,of) ||
        usir_emit_effect(p,USIR_OP_UNDEFINE_FLAG_IF,&multiple,1,0,USIR_FLAG_OVERFLOW)!=USIR_STATUS_OK)
        return 0;
    if (w>=32) return set_register(p,dest,value);
    const UsirValue neighbors=binary(p,USIR_OP_IAND,64,prior,constant(p,64,~(bits<<lane)));
    if (lane) value=binary(p,USIR_OP_SHL,64,value,constant(p,64,lane));
    return set_register(p,dest,binary(p,USIR_OP_IOR,64,neighbors,value));
}

static int lift_rotate_family(UsirProgram *program, const DecodedInstruction *instruction) {
    if (instruction->rotate_through_carry) return lift_rotate_carry_family(program,instruction);
    const unsigned width = instruction->width, lane = instruction->destination_shift;
    const unsigned dest = instruction->destination;
    const int rightward = instruction->kind == X64_ROTATE_RIGHT_IMMEDIATE;
    const uint64_t mask_bits = UINT64_MAX >> (64 - width);
    const UsirType i1 = usir_type_integer(1);
    const UsirValue zero = constant(program,64,0), one = constant(program,64,1);
    const UsirValue mask = constant(program,64,mask_bits);
    const UsirValue prior = read_register(program,64,dest);
    const UsirValue source = binary(program,USIR_OP_IAND,64,
        lane ? binary(program,USIR_OP_LSHR,64,prior,constant(program,64,lane)) : prior,mask);
    const UsirValue count = instruction->shift_from_cl ?
        binary(program,USIR_OP_IAND,64,read_register(program,64,1),
               constant(program,64,width==64?63u:31u)) :
        constant(program,64,instruction->immediate);
    const UsirValue distance_mask = constant(program,64,width-1);
    const UsirValue distance = binary(program,USIR_OP_IAND,64,count,distance_mask);
    const UsirValue complement = binary(program,USIR_OP_IAND,64,
        binary(program,USIR_OP_ISUB,64,zero,distance),distance_mask);
    const UsirValue left = binary(program,USIR_OP_SHL,64,source,rightward?complement:distance);
    const UsirValue right = binary(program,USIR_OP_LSHR,64,source,rightward?distance:complement);
    const UsirValue value = binary(program,USIR_OP_IAND,64,
        binary(program,USIR_OP_IOR,64,left,right),mask);
    const UsirValue nonzero = binary(program,USIR_OP_ICMP_ULT,1,zero,count);
    const UsirValue single = binary(program,USIR_OP_ICMP_EQ,1,count,one);
    const UsirValue multiple = binary(program,USIR_OP_ICMP_ULT,1,one,count);
    const UsirValue msb = usir_emit_value(program,USIR_OP_EXTRACT_BIT,i1,&value,1,width-1,0);
    const UsirValue carry = rightward ? msb :
        usir_emit_value(program,USIR_OP_EXTRACT_BIT,i1,&value,1,0,0);
    const UsirValue second = rightward ?
        usir_emit_value(program,USIR_OP_EXTRACT_BIT,i1,&value,1,width-2,0) : carry;
    const UsirValue overflow = binary(program,USIR_OP_IXOR,1,msb,second);
    if (!set_flag_when(program,nonzero,USIR_FLAG_CARRY,carry) ||
        !set_flag_when(program,single,USIR_FLAG_OVERFLOW,overflow) ||
        usir_emit_effect(program,USIR_OP_UNDEFINE_FLAG_IF,&multiple,1,0,USIR_FLAG_OVERFLOW)!=USIR_STATUS_OK)
        return 0;
    if (width >= 32) return set_register(program,dest,value);
    const UsirValue neighbors = binary(program,USIR_OP_IAND,64,prior,constant(program,64,~(mask_bits<<lane)));
    const UsirValue placed = lane ? binary(program,USIR_OP_SHL,64,value,constant(program,64,lane)) : value;
    return set_register(program,dest,binary(program,USIR_OP_IOR,64,neighbors,placed));
}

static int lift_rotate_immediate(UsirProgram *program, const DecodedInstruction *instruction) {
    if (instruction->rotate_family) return lift_rotate_family(program,instruction);
    const unsigned width = instruction->width;
    const int rightward = instruction->kind == X64_ROTATE_RIGHT_IMMEDIATE;
    const unsigned value_width = width == 16 ? 64 : width;
    const unsigned dest = instruction->destination;
    const unsigned count = (unsigned)instruction->immediate;
    const UsirValue old = read_register(program, value_width, dest);
    if (!old) return 0;
    if (!count) return width != 32 || set_register(program, dest, old);

    /* A full word rotation retains the operand and still updates CF. */
    const unsigned distance = count & (width - 1);
    const UsirType i1 = usir_type_integer(1);
    const unsigned carry_bit = rightward ? (distance + width - 1) & (width - 1)
                                         : (width - distance) & (width - 1);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, carry_bit, 0);
    if (!set_flag(program, USIR_FLAG_CARRY, carry)) return 0;
    if (count == 1) {
        const unsigned sign_bit = rightward ? width - 1 : width - 2;
        const UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &old, 1, sign_bit, 0);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, binary(program, USIR_OP_IXOR, 1, sign, carry)))
            return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                                USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) {
        return 0;
    }
    if (!distance) return 1;

    const UsirValue word_mask = width == 16 ? constant(program, value_width, UINT64_C(0xffff)) : 0;
    const UsirValue source = width == 16 ? binary(program, USIR_OP_IAND, value_width, old, word_mask) : old;
    const unsigned left_distance = rightward ? width - distance : distance;
    const UsirValue left = binary(program, USIR_OP_SHL, value_width, source,
                                   constant(program, value_width, left_distance));
    const UsirValue right = binary(program, USIR_OP_LSHR, value_width, source,
                                    constant(program, value_width, width - left_distance));
    UsirValue value = binary(program, USIR_OP_IOR, value_width, left, right);
    if (width == 16) {
        const UsirValue upper = binary(program, USIR_OP_IAND, value_width, old,
                                      constant(program, value_width, ~UINT64_C(0xffff)));
        const UsirValue word = binary(program, USIR_OP_IAND, value_width, value, word_mask);
        value = binary(program, USIR_OP_IOR, value_width, upper, word);
    }
    return set_register(program, dest, value);
}

static int lift_register_effect(UsirProgram *program,
                                const DecodedInstruction *instruction) {
    switch (instruction->kind) {
    case X64_MOV_IMMEDIATE:
        return write_move_register(program, instruction->width, instruction->destination,
                                   instruction->destination_shift,
                                   constant(program, instruction->width, instruction->immediate));
    case X64_MOV_REGISTER:
        return write_move_register(program, instruction->width, instruction->destination,
                                   instruction->destination_shift,
                                   read_move_register(program, instruction->width, instruction->source,
                                                      instruction->source_shift));
    case X64_MOV_EXTEND:
        return lift_extend_move(program, instruction,
                                read_move_register(program, instruction->source_width,
                                                   instruction->source, instruction->source_shift));
    case X64_CMOV:
        return lift_conditional_move(program, instruction,
                                     read_move_register(program, instruction->width,
                                                        instruction->source, 0));
    case X64_SETCC:
        return lift_setcc(program, instruction);
    case X64_LEA:
        return set_register(program, instruction->destination,
                            emit_effective_address(program, &instruction->memory_access,
                                                   instruction->width));
    case X64_ALU_REGISTER:
    case X64_ALU_IMMEDIATE:
    case X64_NEGATE:
        return lift_alu(program, instruction);
    case X64_MULTIPLY_IMMEDIATE:
    case X64_MULTIPLY_REGISTER:
        return lift_multiply(program, instruction,
                             read_move_register(program, instruction->width, instruction->source, 0));
    case X64_WIDE_MULTIPLY:
        return lift_wide_multiply(program, instruction,
            read_move_register(program, instruction->width, instruction->source,
                               instruction->source_shift));
    case X64_BIT_TEST_REGISTER:
        return lift_bit_test_register(program, instruction);
    case X64_BIT_TEST_IMMEDIATE:
    case X64_BIT_TEST_SET_IMMEDIATE:
        return lift_bit_test_immediate(program, instruction);
    case X64_BIT_SCAN_FORWARD:
    case X64_BIT_SCAN_REVERSE:
        return lift_bit_scan(program, instruction);
    case X64_SIGN_ACCUMULATOR_PAIR: {
        const unsigned width = instruction->width;
        UsirValue source = read_move_register(program, width, 0, 0);
        if (!source) return 0;
        UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                        &source, 1, width - 1, 0);
        UsirValue ones = constant(program, width, UINT64_MAX >> (64 - width));
        UsirValue zero = constant(program, width, 0);
        if (!sign || !ones || !zero) return 0;
        UsirValue inputs[] = {sign, ones, zero};
        UsirValue value = usir_emit_value(program, USIR_OP_SELECT, usir_type_integer(width),
                                         inputs, 3, 0, 0);
        return write_move_register(program, width, 2, 0, value);
    }
    case X64_SHIFT:
        return lift_shift(program, instruction);
    case X64_ROTATE_LEFT_IMMEDIATE:
    case X64_ROTATE_RIGHT_IMMEDIATE:
        return lift_rotate_immediate(program, instruction);
    case X64_SET_DIRECTION:
        return set_flag(program, USIR_FLAG_DIRECTION,
                        constant(program, 1, instruction->immediate));
    default:
        return 1;
    }
}

typedef enum LiftProfile {
    X64_FLAT,
    X64_SYSTEM
} LiftProfile;

static UsirStatus lift_block_limit(const uint8_t *code, size_t code_size,
                                   uint64_t guest_pc, size_t instruction_limit,
                                   LiftProfile profile, UsirProgram *program,
                                   SkrX64LiftResult *result) {
    SkrX64LiftResult local_result;
    if (!result) result = &local_result;
    *result = (SkrX64LiftResult){.fallthrough_pc = guest_pc, .branch_pc = guest_pc};
    if (program) usir_program_reset(program);
    if (!code || !code_size || !program || !instruction_limit ||
        instruction_limit > SKR_X64_MAX_BLOCK_INSTRUCTIONS) {
        result->status = USIR_STATUS_INVALID_PROGRAM;
        return result->status;
    }

    size_t position = 0;
    UsirValue condition = 0;
    while (position < code_size && result->instruction_count < instruction_limit) {
        result->stop_offset = position;
        result->stop_opcode = code[position];
        DecodedInstruction instruction;
        DecodeStatus decoded = decode(code + position, code_size - position,
                                      guest_pc + (uint64_t)position, profile != X64_FLAT,
                                      &instruction);
        if (decoded != DECODE_SUPPORTED ||
            (profile == X64_SYSTEM && instruction.kind == X64_RETURN)) {
            result->needs_more = decoded == DECODE_INCOMPLETE;
            result->end = SKR_X64_LIFT_UNSUPPORTED;
            if (!result->instruction_count) {
                result->status = USIR_STATUS_UNSUPPORTED;
                return result->status;
            }
            break;
        }
        if (instruction.kind == X64_MEMORY && result->instruction_count) {
            /* Publish the prefix independently of a possibly faulting operand. */
            result->end = SKR_X64_LIFT_MEMORY_BOUNDARY;
            break;
        }
        position += instruction.length;
        ++result->instruction_count;
        result->fallthrough_pc = guest_pc + (uint64_t)position;
        result->branch_pc = result->fallthrough_pc;
        if (instruction.kind == X64_MEMORY) {
            if (!lift_memory(program, &instruction)) goto emit_failed;
            result->end = SKR_X64_LIFT_MEMORY_INSTRUCTION;
            result->memory_access = instruction.memory_access;
            break;
        }
        if (instruction.kind == X64_JMP || instruction.kind == X64_JCC ||
            instruction.kind == X64_RETURN) {
            if (instruction.kind == X64_JCC) {
                result->end = SKR_X64_LIFT_CONDITIONAL_BRANCH;
                condition = branch_condition(program, instruction.condition);
                if (!condition) goto emit_failed;
            } else {
                result->end = instruction.kind == X64_JMP
                                  ? SKR_X64_LIFT_DIRECT_BRANCH : SKR_X64_LIFT_RETURN;
            }
            result->branch_pc += instruction.immediate;
            break;
        }
        if (!lift_register_effect(program, &instruction)) goto emit_failed;
    }

    if (result->end == SKR_X64_LIFT_INPUT_END) {
        result->stop_offset = position;
        result->stop_opcode = position < code_size ? code[position] : 0;
        if (position < code_size) result->end = SKR_X64_LIFT_INSTRUCTION_LIMIT;
    }
    result->bytes_consumed = position;
    UsirValue address = constant(program, 64, result->branch_pc);
    if (!address) goto emit_failed;
    UsirStatus status;
    if (condition) {
        UsirValue fallthrough = constant(program, 64, result->fallthrough_pc);
        if (!fallthrough) goto emit_failed;
        UsirValue inputs[] = {condition, address, fallthrough};
        status = usir_emit_effect(program, USIR_OP_DISPATCH_IF, inputs, 3, 0, 0);
    } else {
        status = usir_emit_effect(program, USIR_OP_DISPATCH, &address, 1, 0, 0);
    }
    if (status != USIR_STATUS_OK) goto emit_failed;
    return USIR_STATUS_OK;

emit_failed:
    result->status = program->status;
    usir_program_reset(program);
    result->bytes_consumed = 0;
    result->instruction_count = 0;
    result->memory_access.width = 0;
    return result->status;
}

UsirStatus skr_x64_lift_block_limit(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    UsirProgram *program, SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit,
                            X64_FLAT, program, result);
}

UsirStatus skr_x64_lift_system_block(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    UsirProgram *program,
                                    SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit, X64_SYSTEM, program, result);
}

UsirStatus skr_x64_lift_block(const uint8_t *code, size_t code_size,
                            uint64_t guest_pc, UsirProgram *program,
                            SkrX64LiftResult *result) {
    return skr_x64_lift_block_limit(code, code_size, guest_pc,
                                   SKR_X64_MAX_BLOCK_INSTRUCTIONS, program, result);
}
