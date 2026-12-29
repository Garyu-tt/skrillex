/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "x64_lift_internal.h"

#include <string.h>
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
#include "skrillex/x86_softfloat.h"
#endif

enum { X64_MAX_INSTRUCTION_BYTES = 15 };

typedef enum InstructionKind {
    X64_NOP,
    X64_MOV_IMMEDIATE,
    X64_MOV_REGISTER,
    X64_EXCHANGE_REGISTER,
    X64_MOV_EXTEND,
    X64_CMOV,
    X64_SETCC,
    X64_MEMORY,
    X64_LEA,
    X64_ALU_REGISTER,
    X64_ALU_IMMEDIATE,
    X64_MULTIPLY_IMMEDIATE,
    X64_MULTIPLY_REGISTER,
    X64_BIT_TEST_IMMEDIATE,
    X64_BIT_TEST_REGISTER,
    X64_BIT_SCAN_FORWARD,
    X64_BIT_SCAN_REVERSE,
    X64_SIGN_ACCUMULATOR_PAIR,
    X64_BYTE_SWAP,
    X64_NEGATE,
    X64_SHIFT,
    X64_ROTATE_LEFT,
    X64_ROTATE_RIGHT,
    X64_CLEAR_CARRY, /* immediate: 0 CLC, 1 STC, 2 CMC */
    X64_COMPARE_EXCHANGE_REGISTER,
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
    unsigned compare_exchange_pair;
    unsigned exchange;
    unsigned memory_bit_immediate;
    unsigned shift_from_cl;
    unsigned memory_shift;
    unsigned memory_rotate; /* 1 = ROL, 2 = ROR (RCL, RCR with through_carry) */
    unsigned through_carry;
    unsigned memory_negate;
    unsigned double_shift;
    unsigned memory_bit_scan;
    unsigned memory_bit_scan_reverse;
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
    case 0x01: case 0x03: case 0x10: case 0x11: case 0x12: case 0x13: return USIR_OP_IADD;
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

/* Address-size and FS/GS overrides change only where a ModRM memory operand is,
 * not what the instruction does, so they are handled here once for every family
 * instead of in each decoder. Returns the position of the wanted prefix (0x67, or
 * 0x64/0x65 when wanted is 0x64) if a ModRM memory operand follows, else -1. */
static int memory_prefix_at(const uint8_t *code, size_t size, unsigned wanted) {
    size_t p = 0;
    int at = -1;
    for (; p < size && p < X64_MAX_INSTRUCTION_BYTES; ++p) {
        const unsigned b = code[p];
        const int hit = wanted == 0x67 ? b == 0x67 : b == 0x64 || b == 0x65;
        if (hit) {
            if (at >= 0) return -1;
            at = (int)p;
        } else if (b != 0x66 && b != 0x67 && b != 0xf0 && b != 0xf2 && b != 0xf3 &&
                   b != 0x2e && b != 0x36 && b != 0x3e && b != 0x26 && b != 0x64 && b != 0x65) {
            break;
        }
    }
    if (at < 0) return -1;
    if (p < size && (code[p] & 0xf0u) == 0x40u) ++p;
    if (p >= size) return -1;
    unsigned op = code[p++];
    int has_modrm;
    if (op == 0x0f) {
        if (p >= size) return -1;
        op = code[p++];
        if (op == 0x38 || op == 0x3a) {
            ++p;
            has_modrm = 1;
        } else {
            has_modrm = !((op >= 0x05 && op <= 0x0b) || op == 0x0e || (op >= 0x30 && op <= 0x37) ||
                          op == 0x77 || (op >= 0x80 && op <= 0x8f) || (op >= 0xa0 && op <= 0xa2) ||
                          (op >= 0xa8 && op <= 0xaa) || (op >= 0xc8 && op <= 0xcf));
        }
    } else {
        has_modrm = (op < 0x40 && (op & 7u) < 4u) || op == 0x63 || op == 0x69 || op == 0x6b ||
                    (op >= 0x80 && op <= 0x8f) || op == 0xc0 || op == 0xc1 || op == 0xc6 ||
                    op == 0xc7 || (op >= 0xd0 && op <= 0xd3) || (op >= 0xd8 && op <= 0xdf) ||
                    op == 0xf6 || op == 0xf7 || op == 0xfe || op == 0xff;
    }
    return has_modrm && p < size && (code[p] >> 6) != 3u ? at : -1;
}

/* Copy of the instruction bytes without the prefix at position `at`. */
static size_t without_prefix(const uint8_t *code, size_t size, int at, uint8_t *out) {
    const size_t n = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    memcpy(out, code, (size_t)at);
    memcpy(out + at, code + at + 1, n - (size_t)at - 1);
    return n - 1;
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

static unsigned byte_register_shift(unsigned *index, unsigned rex);

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static int mmx_binary_opcode(unsigned mmx) {
    return (mmx >= 0x60 && mmx <= 0x6b) || (mmx >= 0x74 && mmx <= 0x76) ||
           (mmx >= 0xd1 && mmx <= 0xd3) || mmx == 0xe1 || mmx == 0xe2 ||
           (mmx >= 0xf1 && mmx <= 0xf3) || mmx == 0xd5 || mmx == 0xe5 || mmx == 0xf5 ||
           mmx == 0xfc || mmx == 0xfd || mmx == 0xfe ||
           mmx == 0xf8 || mmx == 0xf9 || mmx == 0xfa ||
           mmx == 0xec || mmx == 0xed || mmx == 0xe8 || mmx == 0xe9 ||
           mmx == 0xdc || mmx == 0xdd || mmx == 0xd8 || mmx == 0xd9 ||
           mmx == 0xdb || mmx == 0xdf || mmx == 0xeb || mmx == 0xef || mmx == 0xe4 ||
           mmx == 0xd4 || mmx == 0xfb || mmx == 0xda || mmx == 0xde || mmx == 0xea ||
           mmx == 0xee || mmx == 0xe0 || mmx == 0xe3 || mmx == 0xf4 || mmx == 0xf6;
}

static SkrX64SystemInstruction decode_system_regular(const uint8_t *code, size_t size,
                                                     uint64_t pc) {
#else
static SkrX64SystemInstruction decode_system_forms(const uint8_t *code, size_t size,
                                                   uint64_t pc) {
#endif
    SkrX64SystemInstruction decoded = {0};
    if (!size) return decoded;
    switch (code[0]) {
        case 0xfa:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_CLI, .length = 1};
        case 0xfb:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_STI, .length = 1};
        case 0xf4:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_HLT, .length = 1};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        case 0xcc:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_INT3, .length = 1};
        case 0x9b:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_FWAIT, .length = 1};
#endif
        case 0xc3:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_RETURN_NEAR, .length = 1};
        case 0x9d:
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_POP_FLAGS, .length = 1};
        case 0xc2:
            if (size < 3) break;
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_RETURN_NEAR, .length = 3,
                                             .immediate = (uint64_t)code[1] | (uint64_t)code[2] << 8};
    }
    if (size >= 2 && code[0] == 0x48 && code[1] == 0xcf)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_IRETQ, .length = 2};
    /* Legacy REP RET is a two-byte near return, not a counted operation.
     * Reuse the ordinary transactional stack pop and target validation. */
    if (size >= 2 && code[0] == 0xf3 && code[1] == 0xc3)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_RETURN_NEAR, .length = 2};

    /* CET/IBT is disabled in this system profile. The DS/NOTRACK
     * prefix on near indirect CALL/JMP therefore retains ordinary semantics. */
    const int notrack = code[0] == 0x3e;
    /* A CS override does not change a direct near call in long mode.
     * Count it in the return PC and in the relative target calculation. */
    const int cs_call = code[0] == 0x2e && (size == 1 || code[1] == 0xe8);
    /* A direct rel32 CALL with a final REX.W uses a 64-bit return slot
     * even after operand-size padding (ELF TLS general-dynamic sequence).
     * Consume that prefix train only for E8. Keep the ordinary prefix
     * policy for every other instruction, including PUSH and FF /2. */
    size_t position = notrack || cs_call ? 1 : 0;
    if (code[0] == 0x66 || (code[0] & 0xf8u) == 0x48u) {
        size_t padding = 0;
        while (padding < size && code[padding] == 0x66) {
            if (++padding > X64_MAX_INSTRUCTION_BYTES - 6) return decoded;
        }
        if (padding == size) goto incomplete;
        if ((code[padding] & 0xf8u) == 0x48u) {
            if (padding + 1 == size) goto incomplete;
            if (code[padding + 1] == 0xe8) position = padding + 1;
        }
    }
    if (position == size) goto incomplete;
    unsigned operand16 = 0;
    unsigned address32 = 0;
    uint8_t repeat = 0;
    SkrX64AddressSegment source_segment = SKR_X64_ADDRESS_FLAT;
    for (;;) {
        const unsigned prefix = code[position];
        if (notrack) break; /* only optional REX, then FF /2 or /4 */
        if (prefix == 0x66 && !operand16) operand16 = 1;
        else if (prefix == 0x67 && !address32) address32 = 1;
        else if (prefix == 0xf3 && !repeat) repeat = 1;
        else if (prefix == 0xf2 && !repeat) repeat = 2;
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
    /* Address-size override is implemented for the two x87 word stores.
     * Direct near rel32 CALL has no address-size-dependent operand in long
     * mode: keep its 64-bit target/stack and count 67 in the return PC.
     * The ordinary CALL prefix checks below still apply. */
    if (address32 && primary != 0xd9 && primary != 0xdd && primary != 0xe8) return decoded;
    if (notrack && primary != 0xff) return decoded;
    const int move_string = primary == 0xa4 || primary == 0xa5;
    const int store_string = (primary == 0xaa || primary == 0xab) &&
                             source_segment == SKR_X64_ADDRESS_FLAT;
    const int compare_string = primary == 0xa6 || primary == 0xa7;
    const int scan_string = (primary == 0xae || primary == 0xaf) &&
                            source_segment == SKR_X64_ADDRESS_FLAT;
    if ((primary == 0xac || primary == 0xad) && (!rex || rex == 0x48)) {
        decoded.opcode = SKR_X64_SYSTEM_LOAD_STRING;
        decoded.length = position;
        decoded.width = !(primary & 1u) ? 1 : rex ? 8 : operand16 ? 2 : 4;
        decoded.repeat = repeat ? 1 : 0;
        decoded.source_segment = source_segment;
        return decoded;
    }
    if ((primary == 0x9e || primary == 0x9f) && !repeat) {
        decoded.opcode = primary == 0x9e ? SKR_X64_SYSTEM_SAHF : SKR_X64_SYSTEM_LAHF;
        decoded.length = position;
        decoded.width = 1;
        return decoded;
    }
    if (primary == 0xd7 && !repeat) {
        decoded.opcode = SKR_X64_SYSTEM_XLAT;
        decoded.length = position;
        decoded.width = 1;
        decoded.source_segment = source_segment;
        return decoded;
    }
    if ((move_string || store_string || compare_string || scan_string) &&
        (!rex || rex == 0x48)) {
        decoded.opcode = move_string ? SKR_X64_SYSTEM_MOVE_STRING :
                         store_string ? SKR_X64_SYSTEM_STORE_STRING :
                         compare_string ? SKR_X64_SYSTEM_COMPARE_STRING : SKR_X64_SYSTEM_SCAN_STRING;
        decoded.length = position;
        decoded.width = !(primary & 1u) ? 1 : rex ? 8 : operand16 ? 2 : 4;
        decoded.repeat = (move_string || store_string) && repeat ? 1 : repeat;
        decoded.source_segment = source_segment;
        return decoded;
    }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    if (primary == 0xd8 && !repeat && !rex && !address32 && !operand16 &&
        source_segment == SKR_X64_ADDRESS_FLAT) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        if ((modrm & 0xf8u) != 0xc0u) return decoded;
        decoded.opcode = SKR_X64_SYSTEM_FADD_REGISTER;
        decoded.immediate = modrm;
        decoded.length = position;
        return decoded;
    }
#endif
    /* These no-wait environment forms have fixed operands. REX.B/X still
     * participate in memory addressing. */
    if (!repeat && (primary == 0xdb || primary == 0xdf ||
                                  primary == 0xdd || primary == 0xd9)) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        if (source_segment == SKR_X64_ADDRESS_FLAT) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
            if (primary == 0xdd && !operand16 && !rex && !address32 &&
                (modrm & 0xf0u) == 0xd0u) {
                decoded.opcode = (modrm & 8u) ? SKR_X64_SYSTEM_FSTP_REGISTER : SKR_X64_SYSTEM_FST_REGISTER;
                decoded.immediate = modrm;
                decoded.length = position;
                return decoded;
            }
            if (primary == 0xd9 && !operand16 && !rex && !address32 &&
                (modrm & 0xf0u) == 0xc0u) {
                decoded.opcode = (modrm & 8u) ? SKR_X64_SYSTEM_FXCH : SKR_X64_SYSTEM_FLD_REGISTER;
                decoded.immediate = modrm;
                decoded.length = position;
                return decoded;
            }
            if (primary == 0xd9 && !operand16 && !rex &&
                (modrm == 0xe0u || modrm == 0xe1u || modrm == 0xe8u || modrm == 0xeeu)) {
                decoded.opcode = modrm == 0xe0u ? SKR_X64_SYSTEM_FCHS :
                                 modrm == 0xe1u ? SKR_X64_SYSTEM_FABS :
                                 modrm == 0xe8u ? SKR_X64_SYSTEM_FLD1 : SKR_X64_SYSTEM_FLDZ;
                decoded.immediate = modrm;
                decoded.length = position;
                return decoded;
            }
#endif
            if (primary == 0xdb && (modrm == 0xe3 || modrm == 0xe2))
                return (SkrX64SystemInstruction){.opcode = modrm == 0xe3 ? SKR_X64_SYSTEM_FNINIT :
                                                      SKR_X64_SYSTEM_FNCLEX, .length = position};
            if (primary == 0xdf && modrm == 0xe0)
                return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_FNSTSW_AX, .length = position};
        }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
        if (primary == 0xdb && (modrm >> 6) != 3u && !operand16 && !address32 &&
            ((modrm & 0x38u) == 0x28u || (modrm & 0x38u) == 0x38u)) {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            decoded.opcode = (modrm & 0x38u) == 0x28u ? SKR_X64_SYSTEM_FLD_REAL_MEMORY :
                                                       SKR_X64_SYSTEM_FSTP_REAL_MEMORY;
            decoded.width = 10;
            decoded.source_segment = source_segment;
            decoded.immediate = UINT64_C(0x300) | modrm;
            decoded.length = position;
            return decoded;
        }
        if ((primary == 0xd9 || primary == 0xdd) && (modrm >> 6) != 3u &&
            ((modrm & 0x38u) == 0 || (modrm & 0x38u) == 0x10u || (modrm & 0x38u) == 0x18u) &&
            !operand16 && !address32 &&
            ((modrm & 0x38u) == 0 || source_segment == SKR_X64_ADDRESS_FLAT)) {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            decoded.opcode = (modrm & 0x38u) == 0 ? SKR_X64_SYSTEM_FLD_REAL_MEMORY :
                             (modrm & 0x38u) == 0x10u ? SKR_X64_SYSTEM_FST_REAL_MEMORY :
                                                        SKR_X64_SYSTEM_FSTP_REAL_MEMORY;
            decoded.width = primary == 0xd9 ? 4 : 8;
            decoded.source_segment = source_segment;
            decoded.immediate = ((primary & 7u) << 8) | modrm;
            decoded.length = position;
            return decoded;
        }
        if ((primary == 0xdd || primary == 0xd9) && (modrm >> 6) != 3u && !operand16 &&
            ((modrm & 0x38u) == 0x20u || (modrm & 0x38u) == 0x30u)) {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            const unsigned save = (modrm & 0x38u) == 0x30u;
            decoded.opcode = primary == 0xd9 ?
                (save ? SKR_X64_SYSTEM_FNSTENV_MEMORY : SKR_X64_SYSTEM_FLDENV_MEMORY) :
                (save ? SKR_X64_SYSTEM_FNSAVE_MEMORY : SKR_X64_SYSTEM_FRSTOR_MEMORY);
            decoded.address32 = address32;
            decoded.source_segment = source_segment;
            decoded.length = position;
            return decoded;
        }
        const unsigned fldcw = primary == 0xd9 && (modrm & 0x38u) == 0x28u;
#else
        const unsigned fldcw = 0;
#endif
        if ((primary == 0xdd || primary == 0xd9) && (modrm >> 6) != 3u &&
            ((modrm & 0x38u) == 0x38u || fldcw)) {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            decoded.address32 = address32;
            decoded.opcode = primary == 0xdd ? SKR_X64_SYSTEM_FNSTSW_MEMORY :
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
                             fldcw ? SKR_X64_SYSTEM_FLDCW_MEMORY :
#endif
                             SKR_X64_SYSTEM_FNSTCW_MEMORY;
            decoded.source_segment = source_segment;
            decoded.length = position;
            return decoded;
        }
        return decoded;
    }
    if (!repeat && !notrack && !(rex & 4u) && (primary == 0xff || primary == 0x8f)) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position];
        if ((modrm >> 6) == 3u && (modrm & 0x38u) == (primary == 0xff ? 0x30u : 0)) {
            decoded.operand16 = operand16 && !(rex & 8u);
            decoded.opcode = primary == 0xff ? SKR_X64_SYSTEM_PUSH_REGISTER
                                             : SKR_X64_SYSTEM_POP_REGISTER;
            decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.length = position + 1;
            return decoded;
        }
        if ((modrm >> 6) != 3u && (modrm & 0x38u) == (primary == 0xff ? 0x30u : 0)) {
            ++position;
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            decoded.opcode = primary == 0xff ? SKR_X64_SYSTEM_PUSH_MEMORY : SKR_X64_SYSTEM_POP_MEMORY;
            decoded.operand16 = operand16; /* long-mode stack operand size defaults to 64 */
            decoded.source_segment = source_segment;
            decoded.length = position;
            return decoded;
        }
    }
    /* Group 3 /4../7 uses the same implicit accumulator pair for both
     * register and memory operands. REX.R does not extend group numbers. */
    if ((primary == 0xf6 || primary == 0xf7) && !repeat) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position];
        if (modrm & 0x20u) {
            ++position;
            decoded.width = primary == 0xf6 ? 1 : rex & 8u ? 8 : operand16 ? 2 : 4;
            if ((modrm >> 6) == 3u) {
                if (source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
                decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
                if (decoded.width == 1)
                    decoded.address.register_shift = (uint8_t)byte_register_shift(&decoded.register_index, rex);
            } else {
                if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                    goto incomplete;
                decoded.address.width = decoded.width;
                decoded.source_segment = source_segment;
            }
            decoded.opcode = modrm & 0x10u ? SKR_X64_SYSTEM_DIVIDE : SKR_X64_SYSTEM_MULTIPLY;
            decoded.signed_operand = (modrm >> 3) & 1u;
            decoded.length = position;
            return decoded;
        }
    }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    /* NP selects MMX, whereas 66/F2/F3 select different SIMD encodings.
     * MMX registers alias the eight physical x87 registers: REX.R and a
     * register-form REX.B cannot extend that bank. REX.B/X still extend
     * GPR operands and memory addressing. Defined address/segment overrides
     * are handled by the isolated MMX prefix fallback below. */
    if (primary == 0x0f && !operand16 && repeat && position + 1 < size &&
        code[position] == 0xd6 && (code[position + 1] >> 6) == 3u &&
        source_segment == SKR_X64_ADDRESS_FLAT) {
        const unsigned modrm = code[position + 1];
        position += 2;
        if (repeat == 1) { /* MOVQ2DQ xmm, mm */
            decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
            decoded.immediate = modrm & 7u;
            decoded.opcode = SKR_X64_SYSTEM_MOVQ2DQ;
        } else { /* MOVDQ2Q mm, xmm */
            decoded.register_index = (modrm >> 3) & 7u;
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.opcode = SKR_X64_SYSTEM_MOVDQ2Q;
        }
        decoded.width = 8;
        decoded.length = position;
        return decoded;
    }
    if (primary == 0x0f && !operand16 && !repeat) {
        if (position == size) goto incomplete;
        const unsigned mmx = code[position];
        if (mmx >= 0x71 && mmx <= 0x73) {
            ++position;
            if (position == size) goto incomplete;
            const unsigned modrm = code[position++];
            const unsigned group = (modrm >> 3) & 7u;
            if ((modrm >> 6) != 3u || source_segment != SKR_X64_ADDRESS_FLAT ||
                (group != 2u && group != 4u && group != 6u) ||
                (mmx == 0x73 && group == 4u)) return decoded;
            if (position == size) goto incomplete;
            /* Immediate shifts use ModRM.r/m as the physical MMX destination;
             * neither REX.B nor REX.R extends this bank or the group field. */
            const unsigned operation = (group == 2u ? 0xd0u : group == 4u ? 0xe0u : 0xf0u)
                                       + mmx - 0x70u;
            decoded.register_index = modrm & 7u;
            decoded.immediate = ((uint64_t)operation << 8) | code[position++];
            decoded.width = 8;
            decoded.opcode = SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE;
            decoded.length = position;
            return decoded;
        }
        if (mmx_binary_opcode(mmx)) {
            ++position;
            if (position == size) goto incomplete;
            const unsigned modrm = code[position++];
            decoded.register_index = (modrm >> 3) & 7u;
            decoded.immediate = (uint64_t)mmx << 8;
            decoded.width = 8;
            if ((modrm >> 6) == 3u) {
                if (source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
                decoded.immediate |= modrm & 7u;
                decoded.opcode = SKR_X64_SYSTEM_MMX_ALU_REGISTER;
            } else {
                if (!decode_memory_address(code,size,&position,modrm,rex,pc,0,
                                           &decoded.address)) goto incomplete;
                /* Original MMX low-unpack forms consume only m32. The high
                 * forms, comparisons and packs require the complete m64. */
                if (mmx >= 0x60 && mmx <= 0x62) decoded.width = 4;
                decoded.source_segment = source_segment;
                decoded.opcode = SKR_X64_SYSTEM_MMX_ALU_MEMORY;
            }
            decoded.length = position;
            return decoded;
        }
        if (mmx == 0x70 || mmx == 0xd7) {
            ++position;
            if (position == size) goto incomplete;
            const unsigned modrm = code[position++];
            if (mmx == 0xd7) {
                if ((modrm >> 6) != 3u || source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
                decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
                decoded.immediate = modrm & 7u;
                decoded.opcode = SKR_X64_SYSTEM_PMOVMSKB_MMX;
            } else {
                decoded.register_index = (modrm >> 3) & 7u;
                if ((modrm >> 6) == 3u) {
                    if (source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
                    decoded.immediate = modrm & 7u;
                    decoded.opcode = SKR_X64_SYSTEM_MMX_ALU_REGISTER;
                } else {
                    if (!decode_memory_address(code, size, &position, modrm, rex, pc, 1,
                                               &decoded.address)) goto incomplete;
                    decoded.source_segment = source_segment;
                    decoded.opcode = SKR_X64_SYSTEM_MMX_ALU_MEMORY;
                }
                if (position == size) goto incomplete;
                decoded.immediate |= (uint64_t)(((unsigned)code[position++] << 8) | 0x70u) << 8;
            }
            decoded.width = 8;
            decoded.length = position;
            return decoded;
        }
        if (mmx == 0x77 && source_segment == SKR_X64_ADDRESS_FLAT)
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_EMMS,
                                             .length = position + 1};
        if (mmx == 0xe7) { /* MOVNTQ m64,mm; the register form is #UD. */
            ++position;
            if (position == size) goto incomplete;
            const unsigned modrm = code[position++];
            if ((modrm >> 6) == 3u) return decoded;
            decoded.register_index = (modrm >> 3) & 7u;
            decoded.width = 8;
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                       &decoded.address)) goto incomplete;
            decoded.source_segment = source_segment;
            decoded.opcode = SKR_X64_SYSTEM_MMX_STORE_MEMORY;
            decoded.length = position;
            return decoded;
        }
        if (mmx == 0x6e || mmx == 0x7e || mmx == 0x6f || mmx == 0x7f) {
            ++position;
            if (position == size) goto incomplete;
            const unsigned modrm = code[position++];
            const unsigned gpr = mmx == 0x6e || mmx == 0x7e;
            const unsigned store = mmx == 0x7e || mmx == 0x7f;
            decoded.register_index = (modrm >> 3) & 7u;
            decoded.width = gpr && !(rex & 8u) ? 4 : 8;
            if ((modrm >> 6) == 3u) {
                if (source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
                decoded.immediate = (modrm & 7u) | (gpr ? ((rex & 1u) << 3) : 0);
                decoded.opcode = gpr ? (store ? SKR_X64_SYSTEM_MOVD_GPR_MMX :
                                               SKR_X64_SYSTEM_MOVD_MMX_GPR) :
                                       SKR_X64_SYSTEM_MOVQ_MMX_REGISTER;
                if (!gpr && store) {
                    unsigned destination = (unsigned)decoded.immediate;
                    decoded.immediate = decoded.register_index;
                    decoded.register_index = destination;
                }
            } else {
                if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                           &decoded.address)) goto incomplete;
                decoded.source_segment = source_segment;
                decoded.opcode = store ? SKR_X64_SYSTEM_MMX_STORE_MEMORY :
                                         SKR_X64_SYSTEM_MMX_LOAD_MEMORY;
            }
            decoded.length = position;
            return decoded;
        }
    }
    /* F3 selects the observed MOVQ / MOVDQU loads here, not REP. Keep
     * the admitted opcodes and MOVDQU memory form explicit before the
     * generic repeat refusal so no other opcode gains F3. */
    if (repeat == 1 && primary == 0x0f && !operand16 && !(rex & 8u) &&
        source_segment == SKR_X64_ADDRESS_FLAT) {
        if (position == size) goto incomplete;
        const unsigned opcode = code[position++];
        if (opcode != 0x7e && opcode != 0x6f) return decoded;
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        if (opcode == 0x6f && (modrm >> 6) == 3u) return decoded;
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        if ((modrm >> 6) == 3u) {
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.opcode = SKR_X64_SYSTEM_MOVQ_XMM_REGISTER;
        } else {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                       &decoded.address)) goto incomplete;
            decoded.opcode = opcode == 0x6f ? SKR_X64_SYSTEM_MOVDQU_XMM_MEMORY :
                                             SKR_X64_SYSTEM_MOVQ_XMM_MEMORY;
        }
        decoded.length = position;
        return decoded;
    }
#endif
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
    if (primary >= 0x50 && primary <= 0x5f) {
        decoded.operand16 = operand16 && !(rex & 8u);
        decoded.opcode = (primary & 8u) ? SKR_X64_SYSTEM_POP_REGISTER : SKR_X64_SYSTEM_PUSH_REGISTER;
        decoded.register_index = (primary & 7u) | ((rex & 1u) << 3);
        decoded.length = position;
        return decoded;
    }
    if (!rex && (primary == 0x6a || primary == 0x68 || (primary == 0xe8 && !operand16))) {
        const unsigned count = primary == 0x6a ? 1 : operand16 ? 2 : 4;
        decoded.operand16 = operand16;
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
            if (notrack && segment != 2u && segment != 4u) return decoded;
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
        } else if ((modrm >> 6) != 3u) {
            if (segment > SKR_X64_SEG_GS ||
                (primary == 0x8e && (segment == SKR_X64_SEG_CS || segment == SKR_X64_SEG_SS)))
                return decoded;
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            decoded.opcode = primary == 0x8c ? SKR_X64_SYSTEM_STORE_SEGMENT_MEMORY
                                             : SKR_X64_SYSTEM_LOAD_SEGMENT_MEMORY;
            decoded.segment_register = (SkrX64SegmentRegister)segment;
        } else {
            if (segment > SKR_X64_SEG_GS ||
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
    if (opcode == 0xa0 || opcode == 0xa1 || opcode == 0xa8 || opcode == 0xa9) {
        decoded.opcode = opcode & 1u ? SKR_X64_SYSTEM_POP_SEGMENT : SKR_X64_SYSTEM_PUSH_SEGMENT;
        decoded.segment_register = opcode < 0xa8 ? SKR_X64_SEG_FS : SKR_X64_SEG_GS;
        decoded.operand16 = operand16 && !(rex & 8u);
        decoded.length = position;
        return decoded;
    }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    /* Legacy ORPS/XORPS are 128-bit bitwise operations. REX.W is ignored;
     * register operands share the existing integer-vector operations. */
    if (!operand16 && (opcode == 0x56 || opcode == 0x57)) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        if ((modrm >> 6) == 3u) {
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.opcode = opcode == 0x56 ? SKR_X64_SYSTEM_POR_REGISTER :
                                             SKR_X64_SYSTEM_PXOR_REGISTER;
        } else {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                       &decoded.address)) goto incomplete;
            decoded.opcode = opcode == 0x56 ? SKR_X64_SYSTEM_ORPS_XMM_MEMORY :
                                             SKR_X64_SYSTEM_XORPS_XMM_MEMORY;
        }
        decoded.length = position;
        return decoded;
    }
    /* Memory half loads stay here. Register half moves are handled by
     * decode_sse_move with the full legacy prefix scan. */
    if ((((opcode == 0x10 || opcode == 0x11 || opcode == 0x12 || opcode == 0x16 || opcode == 0x28 || opcode == 0x29 || opcode == 0x2b) && !operand16) ||
         ((opcode == 0x6f || opcode == 0x7f || opcode == 0x12 || opcode == 0x16) && operand16)) &&
        (!(rex & 8u) || opcode == 0x28 || opcode == 0x29 || opcode == 0x2b || opcode == 0x7f)) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        if ((modrm >> 6) == 3u) {
            if (opcode != 0x6f && opcode != 0x28 && opcode != 0x29) return decoded;
            decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
            /* MOVAPS 0F 29 reverses the register direction; REX.W is ignored. */
            if (opcode == 0x29) {
                const unsigned source = decoded.register_index;
                decoded.register_index = (unsigned)decoded.immediate;
                decoded.immediate = source;
            }
            decoded.opcode = SKR_X64_SYSTEM_MOVDQA_REGISTER;
            decoded.length = position;
            return decoded;
        }
        if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                   &decoded.address)) goto incomplete;
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        decoded.opcode = opcode == 0x6f ? SKR_X64_SYSTEM_MOVDQA_XMM_MEMORY :
                         opcode == 0x12 ? (operand16 ? SKR_X64_SYSTEM_MOVLPD_XMM_MEMORY :
                                                      SKR_X64_SYSTEM_MOVLPS_XMM_MEMORY) :
                         opcode == 0x16 ? (operand16 ? SKR_X64_SYSTEM_MOVHPD_XMM_MEMORY :
                                                      SKR_X64_SYSTEM_MOVHPS_XMM_MEMORY) :
                         opcode == 0x10 ? SKR_X64_SYSTEM_MOVUPS_XMM_MEMORY :
                         opcode == 0x28 ? SKR_X64_SYSTEM_MOVAPS_XMM_MEMORY :
                         /* MOVDQA m128 shares the aligned transactional store.
                          * Its mandatory 66 selects XMM; REX.W is ignored. */
                         opcode == 0x29 || opcode == 0x2b || opcode == 0x7f ? SKR_X64_SYSTEM_MOVAPS_XMM_STORE :
                                         SKR_X64_SYSTEM_MOVUPS_XMM_STORE;
        decoded.length = position;
        return decoded;
    }
    /* Legacy shuffles used by musl and the stock Ubuntu loader.
     * The mandatory 66 selects SHUFPD and REX.W does not change its lanes.
     * SHUFPS memory uses the shared permutation decoder below; VEX/EVEX
     * forms remain outside this legacy path. */
    if (opcode == 0xc6 && (operand16 || !(rex & 8u))) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        if ((modrm >> 6) == 3u) {
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
        } else {
            if (!operand16) return decoded;
            /* The immediate belongs to the instruction for RIP-relative EA. */
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 1,
                                       &decoded.address)) goto incomplete;
        }
        if (position == size) goto incomplete;
        decoded.immediate |= (uint64_t)code[position++] << 8;
        decoded.opcode = !operand16 ? SKR_X64_SYSTEM_SHUFPS_REGISTER :
                         (modrm >> 6) == 3u ? SKR_X64_SYSTEM_SHUFPD_REGISTER :
                                             SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY;
        decoded.length = position;
        return decoded;
    }
    /* Legacy SSE2 unsigned-byte minimum used by the original Ubuntu loader.
     * REX.W is ignored; the unprefixed MMX and VEX/EVEX forms stay separate. */
    if (operand16 && opcode == 0xda) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        if ((modrm >> 6) == 3u) {
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.opcode = SKR_X64_SYSTEM_PMINUB_REGISTER;
        } else {
            if (!decode_memory_address(code,size,&position,modrm,rex,pc,0,&decoded.address))
                goto incomplete;
            decoded.opcode = SKR_X64_SYSTEM_PMINUB_XMM_MEMORY;
        }
        decoded.length = position;
        return decoded;
    }
    /* Immediate dword, qword and byte-vector shifts used by the pinned copy and
     * strcmp loops. ModR/M.reg is a group number, not an XMM destination. */
    if (operand16 && (opcode == 0x72 || opcode == 0x73)) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        const unsigned group = (modrm >> 3) & 7u;
        const unsigned qword = opcode == 0x73 && (group == 2u || group == 6u);
        const unsigned right_group = opcode == 0x72 || qword ? 2u : 3u;
        if ((modrm >> 6) != 3u || (group != right_group + 4 && group != right_group) || (rex & 12u))
            return decoded;
        if (position == size) goto incomplete;
        decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
        decoded.immediate = code[position++];
        decoded.opcode = qword ?
                         (group == 6u ? SKR_X64_SYSTEM_PSLLQ_REGISTER : SKR_X64_SYSTEM_PSRLQ_REGISTER) : opcode == 0x72 ?
                         (group == 6u ? SKR_X64_SYSTEM_PSLLD_REGISTER : SKR_X64_SYSTEM_PSRLD_REGISTER) :
                         (group == 7u ? SKR_X64_SYSTEM_PSLLDQ_REGISTER : SKR_X64_SYSTEM_PSRLDQ_REGISTER);
        decoded.length = position;
        return decoded;
    }
    /* MASKMOVDQU: ModR/M.reg is the data, r/m the byte mask, DS:RDI the
     * destination. Only the register form exists. */
    if (operand16 && opcode == 0xf7) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        if ((modrm >> 6) != 3u || source_segment != SKR_X64_ADDRESS_FLAT) return decoded;
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
        decoded.opcode = SKR_X64_SYSTEM_MASKMOVDQU;
        decoded.length = position;
        return decoded;
    }
    /* The observed startup sequence needs only these legacy SSE2 forms.
     * 66 selects XMM here, not a 16-bit operand. REX.W is only admitted for
     * the observed MOVQ GPR transfers. PCMPEQB also reads aligned m128 in
     * strcmp. Other REX.W forms and vector logic memory operands stay closed. */
    if (operand16 &&
         (opcode == 0x6e || opcode == 0x60 || opcode == 0x61 || opcode == 0x62 ||
          opcode == 0x6c || opcode == 0x70 || opcode == 0x7e || opcode == 0xdb || opcode == 0xd6 ||
          opcode == 0xef || opcode == 0x74 || opcode == 0x76 || opcode == 0xd4 || opcode == 0xd7 || opcode == 0xf8 || opcode == 0xeb)) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        const unsigned register_operand = (modrm >> 6) == 3u;
        /* REX.W is ignored by PMOVMSKB and MOVQ 0F D6, and turns MOVD
         * xmm,m32 into MOVQ xmm,m64. */
        if (((rex & 8u) && !((opcode == 0x6e || opcode == 0x7e) && register_operand) &&
             opcode != 0x6e && opcode != 0xd6 && opcode != 0xd7) ||
            (opcode == 0x7e && !register_operand) ||
            ((opcode == 0x60 || opcode == 0x61 || opcode == 0x62 || opcode == 0x6c ||
               opcode == 0x70 || opcode == 0xdb || opcode == 0xef ||
               opcode == 0x76 || opcode == 0xd4 || opcode == 0xd7 || opcode == 0xf8 || opcode == 0xeb) && !register_operand) ||
            0) return decoded;
        decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
        if (opcode == 0xd6 && register_operand) {
            /* MOVQ xmm/m64,xmm: ModR/M r/m is the destination. */
            decoded.immediate = decoded.register_index;
            decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
            decoded.opcode = SKR_X64_SYSTEM_MOVQ_XMM_REGISTER;
            decoded.length = position;
            return decoded;
        }
        if (register_operand) {
            /* ModR/M r/m is a GPR for MOVD/MOVQ transfers, an XMM otherwise. */
            decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
            if (opcode == 0x70) {
                if (position == size) goto incomplete;
                /* Low byte names the source XMM; high byte selects dwords. */
                decoded.immediate |= (uint64_t)code[position++] << 8;
            }
            decoded.opcode = opcode == 0x6e ? (rex & 8u ? SKR_X64_SYSTEM_MOVQ_XMM_GPR :
                                                         SKR_X64_SYSTEM_MOVD_XMM_REGISTER) :
                             opcode == 0x60 ? SKR_X64_SYSTEM_PUNPCKLBW_REGISTER :
                             opcode == 0x61 ? SKR_X64_SYSTEM_PUNPCKLWD_REGISTER :
                             opcode == 0x62 ? SKR_X64_SYSTEM_PUNPCKLDQ_REGISTER :
                             opcode == 0x6c ? SKR_X64_SYSTEM_PUNPCKLQDQ_REGISTER :
                             opcode == 0x70 ? SKR_X64_SYSTEM_PSHUFD_REGISTER :
                             opcode == 0x7e ? (rex & 8u ? SKR_X64_SYSTEM_MOVQ_GPR_XMM :
                                                         SKR_X64_SYSTEM_MOVD_GPR_XMM) :
                             opcode == 0xef ? SKR_X64_SYSTEM_PXOR_REGISTER :
                             opcode == 0x74 ? SKR_X64_SYSTEM_PCMPEQB_REGISTER :
                             opcode == 0x76 ? SKR_X64_SYSTEM_PCMPEQD_REGISTER :
                             opcode == 0xd4 ? SKR_X64_SYSTEM_PADDQ_REGISTER :
                             opcode == 0xd7 ? SKR_X64_SYSTEM_PMOVMSKB_REGISTER :
                             opcode == 0xf8 ? SKR_X64_SYSTEM_PSUBB_REGISTER :
                             opcode == 0xeb ? SKR_X64_SYSTEM_POR_REGISTER :
                                              SKR_X64_SYSTEM_PAND_REGISTER;
        } else {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0,
                                       &decoded.address)) goto incomplete;
            decoded.opcode = opcode == 0x6e ? (rex & 8u ? SKR_X64_SYSTEM_MOVQ_XMM_MEMORY :
                                                        SKR_X64_SYSTEM_MOVD_XMM_MEMORY) :
                             opcode == 0x74 ? SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY :
                                             SKR_X64_SYSTEM_MOVQ_XMM_STORE;
        }
        decoded.length = position;
        return decoded;
    }
    /* Dispatch only the supported VERW form; the other 0F 00 groups
       must fall through to the pre-existing descriptor instructions. */
    if (opcode == 0x00 && !operand16 && !repeat && !rex &&
        source_segment == SKR_X64_ADDRESS_FLAT && position < size &&
        code[position] == 0x2du) {
        const unsigned modrm=code[position++];
        if (!decode_memory_address(code,size,&position,modrm,0,pc,0,&decoded.address))
            goto incomplete;
        decoded.opcode=SKR_X64_SYSTEM_VERW_MEMORY;
        decoded.length=position;
        return decoded;
    }
    if (opcode == 0xae && !operand16 && !repeat &&
        source_segment == SKR_X64_ADDRESS_FLAT) {
        if (position == size) goto incomplete;
        const unsigned modrm = code[position++];
        if (!rex && modrm == 0xe8u)
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_LFENCE, .length = position};
        /* The single-vCPU replay uses the same conservative host barrier
           for either exact guest fence form. */
        if (!rex && (modrm == 0xf0u || modrm == 0xf8u))
            return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_MFENCE, .length = position};
        const unsigned group = (modrm >> 3) & 7u;
        if ((modrm >> 6) != 3u && group == 7u) {
            if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
                goto incomplete;
            decoded.opcode = SKR_X64_SYSTEM_CLFLUSH_MEMORY;
            decoded.length = position;
            return decoded;
        }
        if ((modrm >> 6) == 3u || group > 3u) return decoded;
        if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.address))
            goto incomplete;
        /* REX.W selects the FX pointer layout; it does not widen MXCSR.
         * REX.R does not extend an opcode group, while B/X still address RAM. */
        decoded.opcode = group == 3u ? SKR_X64_SYSTEM_STMXCSR_MEMORY :
                         group == 2u ? SKR_X64_SYSTEM_LDMXCSR_MEMORY :
                         group == 1u ? ((rex & 8u) ? SKR_X64_SYSTEM_FXRESTORE64_MEMORY :
                                                     SKR_X64_SYSTEM_FXRESTORE_MEMORY) :
                                       ((rex & 8u) ? SKR_X64_SYSTEM_FXSAVE64_MEMORY :
                                                     SKR_X64_SYSTEM_FXSAVE_MEMORY);
        decoded.length = position;
        return decoded;
    }
#endif
    /* These legacy implicit-register forms keep their register widths and
     * identities under operand-size override and ordinary REX prefixes. */
    switch (opcode) {
        case 0x30: decoded.opcode = SKR_X64_SYSTEM_WRMSR; break;
        case 0x32: decoded.opcode = SKR_X64_SYSTEM_RDMSR; break;
        case 0xa2: decoded.opcode = SKR_X64_SYSTEM_CPUID; break;
        case 0x31: decoded.opcode = SKR_X64_SYSTEM_RDTSC; break;
        case 0x05:
            if (!operand16 && !rex) decoded.opcode = SKR_X64_SYSTEM_SYSCALL;
            break;
        case 0x07:
            if (!operand16 && (rex & 8u)) decoded.opcode = SKR_X64_SYSTEM_SYSRETQ;
            break;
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


#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
/* Fixed x87 arithmetic opcodes ignore operand size and REX.W/R. Qualify one
 * prefix per group; repeated/conflicting prefixes remain outside this lane.
 * Address-size, FS/GS and REX.B/X affect only the memory address. */
static SkrX64SystemInstruction decode_x87_arithmetic(const uint8_t *code, size_t size,
                                                     uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t position = 0;
    unsigned seen = 0, rex = 0, address32 = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (position < bounded) {
        const unsigned byte = code[position];
        unsigned group;
        if ((byte & 0xf0u) == 0x40u) { group = 16u; rex = byte; }
        else {
            switch (byte) {
            case 0xf0: group = 1u; locked = 1; break;
            case 0x66: group = 2u; break;
            case 0x67: group = 4u; address32 = 1; break;
            case 0x64: group = 8u; segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: group = 8u; segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e: group = 8u; break;
            default: goto opcode;
            }
            if (rex) return decoded; /* Only a final REX is qualified. */
        }
        if (seen & group) return decoded;
        seen |= group;
        ++position;
    }
opcode:
    if (position == bounded) goto incomplete;
    const unsigned primary = code[position++];
    if (primary < 0xd8 || primary > 0xdf) return decoded;
    if (position == bounded) goto incomplete;
    const unsigned modrm = code[position++], group = (modrm >> 3) & 7u;
    const unsigned conversion = (modrm >> 6) != 3u &&
        ((primary == 0xdb && (group == 0u || group == 2u || group == 3u)) ||
         (primary == 0xdf && (group == 0u || group == 2u || group == 3u || group == 5u || group == 7u)) ||
         ((primary == 0xd9 || primary == 0xdd) && (group == 2u || group == 3u)));
    const unsigned register_operation = (modrm >> 6) == 3u &&
        ((primary == 0xd9 && ((modrm >= 0xe8u && modrm <= 0xeeu) || modrm == 0xe5u ||
                              modrm == 0xf6u || modrm == 0xf7u || modrm == 0xd0u ||
                              group < 2u || modrm == 0xe0u || modrm == 0xe1u)) ||
         (primary == 0xdd && (group == 0u || group == 2u || group == 3u)) ||
         ((primary == 0xda || primary == 0xdb) && group < 4u));
    const unsigned transform = primary == 0xd9u &&
        (modrm == 0xf4u || modrm == 0xfdu || modrm == 0xf5u || modrm == 0xf8u);
    if ((modrm >> 6) == 3u) {
        const int valid = register_operation || transform || primary == 0xd8 ||
            (primary == 0xdc && group != 2u && group != 3u) ||
            (primary == 0xde && (group != 2u && group != 3u)) ||
            (primary == 0xde && modrm == 0xd9) ||
            (primary == 0xdd && (group == 4u || group == 5u)) ||
            (primary == 0xda && modrm == 0xe9) ||
            ((primary == 0xdb || primary == 0xdf) && (group == 5u || group == 6u)) ||
            (primary == 0xd9 && (modrm == 0xfa || modrm == 0xfc || modrm == 0xe4));
        if (!valid) return decoded;
    } else {
        if (!conversion && primary != 0xd8 && primary != 0xdc && primary != 0xda && primary != 0xde)
            return decoded;
        if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 0,
                                   &decoded.address)) goto incomplete;
        decoded.width = primary == 0xdc || primary == 0xdd || (primary == 0xdf && group >= 5u) ? 8u :
                        primary == 0xde || primary == 0xdf ? 2u : 4u;
        decoded.address.address32 = (uint8_t)address32;
        decoded.address.width = decoded.width;
        decoded.source_segment = segment;
    }
    decoded.opcode = locked ? SKR_X64_SYSTEM_X87_ARITHMETIC_LOCK_UD :
                    conversion ? SKR_X64_SYSTEM_X87_CONVERSION :
                    register_operation ? SKR_X64_SYSTEM_X87_REGISTER :
                    transform ? SKR_X64_SYSTEM_X87_TRANSFORM : SKR_X64_SYSTEM_X87_ARITHMETIC;
    decoded.immediate = ((primary & 7u) << 8) | modrm;
    decoded.length = position;
    return decoded;
incomplete:
    decoded = (SkrX64SystemInstruction){0};
    decoded.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return decoded;
}
#endif

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
/* Admit defined MMX memory address/segment overrides and reject LOCK with
 * architectural #UD. Reuse the regular decoder's opcode/operand authority;
 * the removed-prefix count advances its start PC, preserving the original
 * RIP-relative instruction end. This does not widen any other SIMD family.
 * Register-only address/segment overrides and repeated prefix groups remain
 * outside this profile (Intel SDM Vol. 1, 9.6.9, Table 9-3). */
static SkrX64SystemInstruction decode_mmx_prefixes(const uint8_t *code, size_t size,
                                                   uint64_t pc) {
    SkrX64SystemInstruction none = {0};
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t removed = 0;
    unsigned address32 = 0, segment_seen = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (removed < bounded) {
        const unsigned byte = code[removed];
        if (byte == 0x67) {
            if (address32) return none;
            address32 = 1;
        } else if (byte == 0xf0) {
            if (locked) return none;
            locked = 1;
        } else if (byte == 0x26 || byte == 0x2e || byte == 0x36 || byte == 0x3e ||
                   byte == 0x64 || byte == 0x65) {
            if (segment_seen) return none;
            segment_seen = 1;
            if (byte == 0x64) segment = SKR_X64_ADDRESS_FS;
            if (byte == 0x65) segment = SKR_X64_ADDRESS_GS;
        } else break;
        ++removed;
    }
    if (!removed) return none;
    size_t position = removed;
    if (position == bounded) goto incomplete;
    if ((code[position] & 0xf0u) == 0x40u) ++position;
    if (position == bounded) goto incomplete;
    if (code[position++] != 0x0f) return none;
    if (position == bounded) goto incomplete;
    const unsigned mmx = code[position];
    if (!mmx_binary_opcode(mmx) && mmx != 0x6e && mmx != 0x7e &&
        mmx != 0x6f && mmx != 0x7f && mmx != 0x77 && mmx != 0xe7 &&
        (mmx < 0x71 || mmx > 0x73)) return none;
    SkrX64SystemInstruction decoded = decode_system_regular(
        code + removed, bounded - removed, pc + removed);
    if (decoded.incomplete) {
        none.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
        return none;
    }
    switch (decoded.opcode) {
    case SKR_X64_SYSTEM_EMMS:
    case SKR_X64_SYSTEM_MOVD_MMX_GPR:
    case SKR_X64_SYSTEM_MOVD_GPR_MMX:
    case SKR_X64_SYSTEM_MOVQ_MMX_REGISTER:
    case SKR_X64_SYSTEM_MMX_LOAD_MEMORY:
    case SKR_X64_SYSTEM_MMX_STORE_MEMORY:
    case SKR_X64_SYSTEM_MMX_ALU_REGISTER:
    case SKR_X64_SYSTEM_MMX_ALU_MEMORY:
    case SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE:
        if (address32 || segment_seen) {
            if (decoded.opcode != SKR_X64_SYSTEM_MMX_LOAD_MEMORY &&
                decoded.opcode != SKR_X64_SYSTEM_MMX_STORE_MEMORY &&
                decoded.opcode != SKR_X64_SYSTEM_MMX_ALU_MEMORY) return none;
            decoded.address.address32 = (uint8_t)address32;
            decoded.source_segment = segment;
        }
        decoded.invalid_mmx_lock = (uint8_t)locked;
        decoded.length += removed;
        return decoded;
    default:
        return none;
    }
incomplete:
    none.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return none;
}
#endif

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
/* Floating logical/unpack instructions are bit transfers: reuse the complete
 * XMM integer executor. MOVMSK uses its existing sign-mask executor with a
 * four/eight-byte component width instead of PMOVMSKB's default byte width. */
static SkrX64SystemInstruction decode_sse_bits(const uint8_t *code, size_t size,
                                               uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    if (!size) return decoded;
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t position = 0;
    unsigned rex = 0, address32 = 0, operand66 = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) rex = byte;
        else {
            switch (byte) {
            case 0x66: operand66 = 1; break;
            case 0xf2: case 0xf3: return decoded;
            case 0xf0: locked = 1; break;
            case 0x67: address32 = 1; break;
            case 0x64: segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e:
                segment = SKR_X64_ADDRESS_FLAT; break;
            default: goto opcode;
            }
            rex = 0;
        }
        ++position;
    }
opcode:
    if (position + 3 > X64_MAX_INSTRUCTION_BYTES) return decoded;
    if (position == bounded) goto incomplete;
    if (code[position++] != 0x0f) return decoded;
    if (position == bounded) goto incomplete;
    const unsigned operation = code[position++];
    if (operation != 0x14 && operation != 0x15 && operation != 0x50 &&
        (operation < 0x54 || operation > 0x57)) return decoded;
    if (position == bounded) goto incomplete;
    const unsigned modrm = code[position++];
    decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    decoded.width = 16;
    if ((modrm >> 6) == 3u) {
        decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
        decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_REGISTER;
    } else {
        if (operation == 0x50) return (SkrX64SystemInstruction){0};
        if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 0,
                                   &decoded.address)) goto incomplete;
        decoded.address.address32 = (uint8_t)address32;
        decoded.address.width = 16;
        decoded.source_segment = segment;
        decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_MEMORY;
    }
    if (operation == 0x50) {
        decoded.opcode = SKR_X64_SYSTEM_PMOVMSKB_REGISTER;
        decoded.width = operand66 ? 8 : 4;
    } else {
        const unsigned integer_operation = operation == 0x14 ? (operand66 ? 0x6c : 0x62) :
            operation == 0x15 ? (operand66 ? 0x6d : 0x6a) :
            operation == 0x54 ? 0xdb : operation == 0x55 ? 0xdf : operation == 0x56 ? 0xeb : 0xef;
        decoded.immediate |= (uint64_t)integer_operation << 8;
    }
    if (locked) decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD;
    decoded.length = position;
    return decoded;
incomplete:
    decoded = (SkrX64SystemInstruction){0};
    decoded.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return decoded;
}

static int sse_integer_binary_opcode(unsigned op) {
    return mmx_binary_opcode(op) || op == 0x6c || op == 0x6d || op == 0xd4 || op == 0xfb ||
           op == 0xe4 || op == 0xf4 || op == 0xe0 || op == 0xe3 ||
           op == 0xda || op == 0xde || op == 0xea || op == 0xee || op == 0xf6;
}

/* SSE2 packed integers share lane arithmetic with MMX, but use XMM state and
 * SIMD control gates. Keep their mandatory 66 separate from MMX aliases. */
static SkrX64SystemInstruction decode_sse_integer(const uint8_t *code, size_t size,
                                                 uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t position = 0;
    unsigned rex = 0, operand66 = 0, address32 = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) rex = byte;
        else {
            switch (byte) {
            case 0x66: operand66 = 1; break;
            case 0xf2: case 0xf3: return decoded;
            case 0xf0: locked = 1; break;
            case 0x67: address32 = 1; break;
            case 0x64: segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e:
                segment = SKR_X64_ADDRESS_FLAT; break;
            default: goto opcode;
            }
            rex = 0;
        }
        ++position;
    }
opcode:
    if (!operand66 || position + 3 > X64_MAX_INSTRUCTION_BYTES) return decoded;
    if (position == bounded) goto incomplete;
    if (code[position++] != 0x0f) return decoded;
    if (position == bounded) goto incomplete;
    unsigned operation = code[position++];
    const int immediate_shift = operation >= 0x71 && operation <= 0x73;
    if (!immediate_shift && !sse_integer_binary_opcode(operation)) return decoded;
    if (position == bounded) goto incomplete;
    const unsigned modrm = code[position++];
    decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    decoded.width = 16;
    if (immediate_shift) {
        const unsigned group = (modrm >> 3) & 7u;
        if ((modrm >> 6) != 3u) return decoded;
        if (operation == 0x73 && (group == 3u || group == 7u)) operation = group == 3u ? 0x100 : 0x101;
        else {
            if ((group != 2u && group != 4u && group != 6u) || (operation == 0x73 && group == 4u)) return decoded;
            operation = (group == 2u ? 0xd0 : group == 4u ? 0xe0 : 0xf0) | (operation & 3u);
        }
        if (position == bounded) goto incomplete;
        decoded.register_index = (modrm & 7u) | ((rex & 1u) << 3);
        decoded.immediate = code[position++];
        decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_SHIFT_IMMEDIATE;
    } else if ((modrm >> 6) == 3u) {
        decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
        decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_REGISTER;
    } else {
        if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 0,
                                   &decoded.address)) goto incomplete;
        decoded.address.address32 = (uint8_t)address32;
        decoded.address.width = 16;
        decoded.source_segment = segment;
        decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_MEMORY;
    }
    decoded.immediate |= (uint64_t)operation << 8;
    if (locked) decoded.opcode = SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD;
    decoded.length = position;
    return decoded;
incomplete:
    decoded = (SkrX64SystemInstruction){0};
    decoded.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return decoded;
}

static SkrX64SystemInstruction decode_sse_permute(const uint8_t *code, size_t size,
                                                 uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t position = 0;
    unsigned rex = 0, mandatory = 0, address32 = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) rex = byte;
        else {
            switch (byte) {
            case 0x66: case 0xf2: case 0xf3:
                if (mandatory && mandatory != byte) return decoded;
                mandatory = byte; break;
            case 0xf0: locked = 1; break;
            case 0x67: address32 = 1; break;
            case 0x64: segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e:
                segment = SKR_X64_ADDRESS_FLAT; break;
            default: goto opcode;
            }
            rex = 0;
        }
        ++position;
    }
opcode:
    if (position + 4 > X64_MAX_INSTRUCTION_BYTES) return decoded;
    if (position == bounded) goto incomplete;
    if (code[position++] != 0x0f) return decoded;
    if (position == bounded) goto incomplete;
    const unsigned operation = code[position++];
    if (operation == 0xc6) {
        /* SHUFPS selects from both old destination and source. SHUFPD keeps
         * its existing 66-prefixed path; F2/F3 do not select a legacy form. */
        if (mandatory) return decoded;
    } else {
        if (!mandatory || (operation != 0x70 && operation != 0xc4 && operation != 0xc5)) return decoded;
        if (operation != 0x70 && mandatory != 0x66) return decoded;
    }
    if (position == bounded) goto incomplete;
    const unsigned modrm = code[position++];
    decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    decoded.repeat = operation == 0xc6 ? SKR_X64_PERMUTE_PACKED_SINGLE :
                     operation == 0xc4 ? SKR_X64_PERMUTE_INSERT_WORD :
                     operation == 0xc5 ? SKR_X64_PERMUTE_EXTRACT_WORD :
                     mandatory == 0xf2 ? SKR_X64_PERMUTE_LOW_WORDS :
                     mandatory == 0xf3 ? SKR_X64_PERMUTE_HIGH_WORDS : SKR_X64_PERMUTE_DWORDS;
    decoded.width = operation == 0xc4 ? 2 : 16;
    if ((modrm >> 6) == 3u) {
        decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
        decoded.opcode = SKR_X64_SYSTEM_SSE_PERMUTE_REGISTER;
    } else {
        /* Legacy PEXTRW has a GPR destination and register-only XMM source. */
        if (operation == 0xc5) return decoded;
        if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 1,
                                   &decoded.address)) goto incomplete;
        decoded.address.address32 = (uint8_t)address32;
        decoded.address.width = decoded.width;
        decoded.source_segment = segment;
        decoded.opcode = SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY;
    }
    if (position == bounded) goto incomplete;
    decoded.immediate |= (uint64_t)code[position++] << 8;
    if (locked) decoded.opcode = SKR_X64_SYSTEM_SSE_PERMUTE_LOCK_UD;
    decoded.length = position;
    return decoded;
incomplete:
    decoded = (SkrX64SystemInstruction){0};
    decoded.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return decoded;
}

/* Legacy scalar/packed moves are bit transfers, independent of SoftFloat.
 * The low/high m64 stores accept NP (PS) or 66 (PD). REX.W selects
 * the 64-bit width only for MOVD/MOVQ from XMM to memory. */
static SkrX64SystemInstruction decode_sse_move(const uint8_t *code, size_t size,
                                               uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t position = 0;
    unsigned rex = 0, address32 = 0, mandatory = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) rex = byte;
        else {
            switch (byte) {
            case 0x66: case 0xf2: case 0xf3:
                if (mandatory && mandatory != byte) return decoded;
                mandatory = byte; break;
            case 0xf0: locked = 1; break;
            case 0x67: address32 = 1; break;
            case 0x64: segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e:
                segment = SKR_X64_ADDRESS_FLAT; break;
            default: goto opcode;
            }
            rex = 0; /* A later legacy prefix makes preceding REX ineffective. */
        }
        ++position;
    }
opcode:
    if (position + 3 > X64_MAX_INSTRUCTION_BYTES) return decoded;
    /* Preserve other decoders' truncation rules until the operation is
     * known. NP 0F 10/11 (MOVUPS) also needs the full FS/GS and 67 path. */
    if (!mandatory && bounded - position < 2) return decoded;
    if (position == bounded) goto incomplete;
    if (code[position++] != 0x0f) return decoded;
    if (position == bounded) goto incomplete;
    const unsigned operation = code[position++];
    const unsigned scalar_or_unaligned = operation == 0x10 || operation == 0x11;
    const unsigned non_temporal = mandatory == 0x66 && (operation == 0xe7 || operation == 0x2b);
    /* Only the register form of 66 0F 7F; its memory form keeps its decoder. */
    const unsigned reversed_register = mandatory == 0x66 && operation == 0x7f &&
                                       position < bounded && (code[position] >> 6) == 3u;
    const unsigned aligned = mandatory == 0x66 && (operation == 0x28 || operation == 0x29 || non_temporal);
    const unsigned integer_unaligned = mandatory == 0xf3 && (operation == 0x6f || operation == 0x7f);
    const unsigned xmm_extract = mandatory == 0x66 && operation == 0x7e;
    const unsigned half_store = (!mandatory || mandatory == 0x66) &&
                                (operation == 0x13 || operation == 0x17);
    /* NP 0F 12/16 with mod=3 transfer opposite halves between XMMs.
     * REX.W and REX.X have no effect. Leave memory forms to the existing
     * MOVLPS/MOVHPS decoder and keep mandatory-prefix aliases separate. */
    const unsigned half_register = !mandatory && (operation == 0x12 || operation == 0x16);
    if (!scalar_or_unaligned && !aligned && !integer_unaligned && !xmm_extract &&
        !half_store && !half_register && !reversed_register)
        return decoded;
    const unsigned store = operation == 0x11 || operation == 0x29 || operation == 0x7f ||
                           non_temporal || xmm_extract || half_store;
    if (position == bounded) goto incomplete;
    const unsigned modrm = code[position++];
    if (half_register && (modrm >> 6) != 3u) return decoded;
    decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    decoded.width = half_store || half_register ? 8 : xmm_extract ? ((rex & 8u) ? 8 : 4) :
                    !scalar_or_unaligned || !mandatory || mandatory == 0x66 ? 16 :
                    mandatory == 0xf2 ? 8 : 4;
    decoded.alignment = aligned ? 16 : 0;
    if ((modrm >> 6) == 3u) {
        /* 66 0F 7E mod=3 names a GPR, not a second XMM. Keep its
         * existing decoder and register semantics (including refusals). */
        if (xmm_extract) return (SkrX64SystemInstruction){0};
        /* These stores have no register form. Reuse the no-operand #UD dispatch,
         * which must precede CR0/CR4 checks just as an illegal LOCK does. */
        if (non_temporal || half_store) {
            decoded.opcode = SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD;
            decoded.length = position;
            return decoded;
        }
        decoded.immediate = (modrm & 7u) | ((rex & 1u) << 3);
        if (store) {
            const unsigned source = decoded.register_index;
            decoded.register_index = (unsigned)decoded.immediate;
            decoded.immediate = source;
        }
        decoded.opcode = !half_register ? SKR_X64_SYSTEM_SSE_MOVE_REGISTER :
                         operation == 0x16 ? SKR_X64_SYSTEM_MOVLHPS_REGISTER :
                                             SKR_X64_SYSTEM_MOVHLPS_REGISTER;
    } else {
        if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 0,
                                   &decoded.address)) goto incomplete;
        decoded.address.address32 = (uint8_t)address32;
        decoded.source_segment = segment;
        /* For m64 stores immediate is the source byte offset within XMM.
         * No encoded immediate follows the address. */
        if (half_store && operation == 0x17) decoded.immediate = 8;
        decoded.opcode = store ? SKR_X64_SYSTEM_SSE_MOVE_STORE : SKR_X64_SYSTEM_SSE_MOVE_LOAD;
    }
    if (locked) decoded.opcode = SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD;
    decoded.length = position;
    return decoded;
incomplete:
    decoded = (SkrX64SystemInstruction){0};
    decoded.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return decoded;
}
#endif

#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
/* The arithmetic prefix scan is isolated from every existing opcode family.
 * One mandatory-prefix kind is qualified (repeating that kind is harmless).
 * Conflicting 66/F2/F3, VEX/EVEX and overlong instructions remain refused. */
static SkrX64SystemInstruction decode_sse_float(const uint8_t *code, size_t size,
                                                uint64_t pc) {
    SkrX64SystemInstruction decoded = {0};
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    size_t position = 0;
    unsigned rex = 0, address32 = 0, mandatory = 0, locked = 0;
    SkrX64AddressSegment segment = SKR_X64_ADDRESS_FLAT;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) rex = byte;
        else {
            switch (byte) {
            case 0x66: case 0xf2: case 0xf3:
                if (mandatory && mandatory != byte) return decoded;
                mandatory = byte; break;
            case 0xf0: locked = 1; break;
            case 0x67: address32 = 1; break;
            case 0x64: segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e:
                segment = SKR_X64_ADDRESS_FLAT; break;
            default: goto opcode;
            }
            /* A legacy prefix following REX makes that REX ineffective. */
            rex = 0;
        }
        ++position;
    }
opcode:
    if (position + 3 > X64_MAX_INSTRUCTION_BYTES) return decoded;
    if (position == bounded) goto incomplete;
    if (code[position++] != 0x0f) return decoded;
    if (position == bounded) goto incomplete;
    unsigned operation, conversion = 0, packed_conversion = 0;
    const unsigned arithmetic_opcode = code[position++];
    switch (arithmetic_opcode) {
    case 0x58: operation = SKR_X86_FLOAT_ADD; break;
    case 0x5c: operation = SKR_X86_FLOAT_SUBTRACT; break;
    case 0x59: operation = SKR_X86_FLOAT_MULTIPLY; break;
    case 0x5e: operation = SKR_X86_FLOAT_DIVIDE; break;
    case 0x51: operation = SKR_X86_FLOAT_SQRT; break;
    case 0x52: case 0x53:
        if (mandatory != 0 && mandatory != 0xf3) return decoded;
        operation = arithmetic_opcode == 0x53 ? SKR_X86_FLOAT_RECIPROCAL :
            SKR_X86_FLOAT_RECIPROCAL_SQRT;
        break;
    case 0x5d: operation = SKR_X86_FLOAT_MINIMUM; break;
    case 0x5f: operation = SKR_X86_FLOAT_MAXIMUM; break;
    case 0xc2: operation = SKR_X86_FLOAT_CMP_EQ; break;
    case 0x2e: case 0x2f:
        if (mandatory == 0xf2 || mandatory == 0xf3) return decoded;
        operation = arithmetic_opcode == 0x2e ? SKR_X86_FLOAT_UCOMI : SKR_X86_FLOAT_COMI;
        break;
    case 0x2a: case 0x2c: case 0x2d:
        if (mandatory != 0xf2 && mandatory != 0xf3) return decoded;
        conversion = 1;
        operation = (arithmetic_opcode == 0x2a ? 0u : arithmetic_opcode == 0x2d ? 4u : 8u) +
            (mandatory == 0xf2 ? 2u : 0u) + ((rex >> 3) & 1u);
        break;
    case 0x5a:
        conversion = 1;
        packed_conversion = mandatory == 0 || mandatory == 0x66;
        operation = mandatory == 0 || mandatory == 0xf3 ?
            SKR_X86_CONVERT_F32_F64 : SKR_X86_CONVERT_F64_F32;
        break;
    case 0x5b:
        if (mandatory == 0xf2) return decoded;
        conversion = packed_conversion = 1;
        operation = mandatory == 0 ? SKR_X86_CONVERT_I32_F32 :
            mandatory == 0x66 ? SKR_X86_CONVERT_F32_I32 : SKR_X86_CONVERT_TRUNC_F32_I32;
        break;
    case 0xe6:
        if (!mandatory) return decoded;
        conversion = packed_conversion = 1;
        operation = mandatory == 0xf3 ? SKR_X86_CONVERT_I32_F64 :
            mandatory == 0xf2 ? SKR_X86_CONVERT_F64_I32 : SKR_X86_CONVERT_TRUNC_F64_I32;
        break;
    default: return decoded;
    }
    if (position == bounded) goto incomplete;
    const unsigned modrm = code[position++];
    decoded.register_index = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    decoded.width = mandatory == 0x66 || mandatory == 0xf2 ? 8 : 4;
    decoded.repeat = mandatory == 0xf3 ? 1 : mandatory == 0xf2 ? 2 : 0;
    if (!conversion && (operation == SKR_X86_FLOAT_COMI || operation == SKR_X86_FLOAT_UCOMI))
        decoded.repeat = decoded.width == 4 ? 1 : 2;
    if (packed_conversion) {
        decoded.width = operation == SKR_X86_CONVERT_F64_I32 ||
            operation == SKR_X86_CONVERT_TRUNC_F64_I32 || operation == SKR_X86_CONVERT_F64_F32 ? 8 : 4;
        decoded.repeat = operation == SKR_X86_CONVERT_I32_F64 || operation == SKR_X86_CONVERT_F32_F64 ? 8 : 4;
    } else if (conversion) {
        decoded.repeat = arithmetic_opcode == 0x2a ? decoded.width :
            arithmetic_opcode == 0x5a ? (decoded.width == 4 ? 8 : 4) : rex & 8u ? 8 : 4;
        if (arithmetic_opcode == 0x2a) decoded.width = rex & 8u ? 8 : 4;
    }
    /* Bit 7 identifies vector conversions; the low nibble remains the source register. */
    decoded.immediate = ((uint64_t)operation << 8) | (packed_conversion ? 0x80u : 0u);
    if ((modrm >> 6) == 3u) {
        decoded.immediate |= (modrm & 7u) | ((rex & 1u) << 3);
        decoded.opcode = conversion ? SKR_X64_SYSTEM_SSE_CONVERT_REGISTER : SKR_X64_SYSTEM_SSE_FLOAT_REGISTER;
    } else {
        if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, arithmetic_opcode == 0xc2,
                                   &decoded.address)) goto incomplete;
        decoded.address.address32 = (uint8_t)address32;
        decoded.address.width = decoded.repeat ? decoded.width : 16;
        if (packed_conversion)
            decoded.address.width = decoded.width == 4 && decoded.repeat == 8 ? 8 : 16;
        decoded.source_segment = segment;
        decoded.opcode = conversion ? SKR_X64_SYSTEM_SSE_CONVERT_MEMORY : SKR_X64_SYSTEM_SSE_FLOAT_MEMORY;
    }
    if (arithmetic_opcode == 0xc2) {
        if (position == bounded) goto incomplete;
        decoded.immediate += (uint64_t)(code[position++] & 7u) << 8;
    }
    if (locked) decoded.opcode = SKR_X64_SYSTEM_SSE_FLOAT_LOCK_UD;
    decoded.length = position;
    return decoded;
incomplete:
    /* A 15-byte prefix/displacement exhaustion cannot become a valid form. */
    decoded = (SkrX64SystemInstruction){0};
    decoded.incomplete = bounded < X64_MAX_INSTRUCTION_BYTES;
    return decoded;
}

#endif

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static SkrX64SystemInstruction decode_system_forms(const uint8_t *code, size_t size,
                                                   uint64_t pc) {
#ifdef SKR_DIAGNOSTIC_X87_SOFTFLOAT
    const SkrX64SystemInstruction x87 = decode_x87_arithmetic(code, size, pc);
    if (x87.opcode != SKR_X64_SYSTEM_NONE || x87.incomplete) return x87;
#endif
    /* Select the complete prefix/address path before older ORPS/XORPS aliases. */
    SkrX64SystemInstruction decoded = decode_sse_bits(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
    /* MOVDQU's earlier load alias must also use the complete move path. */
    decoded = decode_sse_move(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
    decoded = decode_system_regular(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
    decoded = decode_mmx_prefixes(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
    decoded = decode_sse_integer(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
    decoded = decode_sse_permute(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
    return decode_sse_float(code, size, pc);
#else
    return decoded;
#endif
}
#endif

SkrX64SystemInstruction skr_x64_decode_system(const uint8_t *code, size_t size,
                                             uint64_t pc) {
    /* A process host decodes this on every system call: not through every form. */
    if (size >= 2 && code[0] == 0x0f && code[1] == 0x05)
        return (SkrX64SystemInstruction){.opcode = SKR_X64_SYSTEM_SYSCALL, .length = 2};
    /* The same for REP MOVS/STOS, a C library's copy and fill: F3, at most a
     * REX.W, then the opcode, with no other prefix. */
    if (size >= 2 && code[0] == 0xf3) {
        const unsigned at = code[1] == 0x48 ? 2 : 1;
        const unsigned op = at < size ? code[at] : 0;
        if (op == 0xa4 || op == 0xa5 || op == 0xaa || op == 0xab)
            return (SkrX64SystemInstruction){
                .opcode = op < 0xaa ? SKR_X64_SYSTEM_MOVE_STRING : SKR_X64_SYSTEM_STORE_STRING,
                .length = at + 1, .width = !(op & 1u) ? 1 : at == 2 ? 8 : 4,
                .repeat = 1, .source_segment = SKR_X64_ADDRESS_FLAT};
    }
    SkrX64SystemInstruction decoded = decode_system_forms(code, size, pc);
    if (decoded.opcode != SKR_X64_SYSTEM_NONE || decoded.incomplete) return decoded;
    static const unsigned overrides[] = {0x67, 0x64};
    for (unsigned i = 0; i < 2; ++i) {
        const int at = memory_prefix_at(code, size, overrides[i]);
        if (at < 0) continue;
        uint8_t plain[X64_MAX_INSTRUCTION_BYTES];
        const size_t n = without_prefix(code, size, at, plain);
        SkrX64SystemInstruction inner = skr_x64_decode_system(plain, n, pc + 1);
        if (inner.incomplete) return inner;
        if (inner.opcode == SKR_X64_SYSTEM_NONE || inner.length >= X64_MAX_INSTRUCTION_BYTES)
            continue;
        ++inner.length;
        if (overrides[i] == 0x67) {
            inner.address32 = 1;
            inner.address.address32 = 1;
        } else {
            /* System executors add the base selected by source_segment. */
            inner.source_segment = code[at] == 0x64 ? SKR_X64_ADDRESS_FS : SKR_X64_ADDRESS_GS;
            inner.address.segment = (uint8_t)inner.source_segment;
        }
        return inner;
    }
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

static DecodeStatus decode_regular(const uint8_t *code, size_t size, uint64_t instruction_pc,
                            int system_mode, DecodedInstruction *out) {
    /* Linux alignment NOP: one or more 66 prefixes, CS override,
     * and 0F 1F /0. Decode its length without touching the operand. */
    if (system_mode && code[0] == 0x66) {
        size_t p = 1;
        while (p < size && p < X64_MAX_INSTRUCTION_BYTES && code[p] == 0x66)
            ++p;
        if (p >= X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
        if (p == size) return DECODE_INCOMPLETE;
        if (code[p] == 0x2e) {
            if (p + 4 > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
            ++p;
            if (p == size) return DECODE_INCOMPLETE;
            if (code[p++] != 0x0f) return DECODE_UNSUPPORTED;
            if (p == size) return DECODE_INCOMPLETE;
            if (code[p++] != 0x1f) return DECODE_UNSUPPORTED;
            if (p == size) return DECODE_INCOMPLETE;
            const unsigned modrm = code[p++];
            if (modrm & 0x38u) return DECODE_UNSUPPORTED;
            const unsigned mod = modrm >> 6;
            unsigned base = modrm & 7u;
            if (mod != 3u && base == 4u) {
                const unsigned min_disp = mod == 1u ? 1u : mod == 2u ? 4u : 0u;
                if (p + 1 + min_disp > X64_MAX_INSTRUCTION_BYTES)
                    return DECODE_UNSUPPORTED;
                if (p == size) return DECODE_INCOMPLETE;
                base = code[p++] & 7u;
            }
            const unsigned disp = mod == 1u ? 1u :
                                  mod == 2u || (mod == 0u && base == 5u) ? 4u : 0u;
            if (p + disp > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
            if (size - p < disp) return DECODE_INCOMPLETE;
            *out = (DecodedInstruction){.kind = X64_NOP, .length = p + disp};
            return DECODE_SUPPORTED;
        }
    }
    const int repeat_prefix = code[0] == 0xf3;
    if (repeat_prefix) {
        if (size >= 2 && code[1] == 0xc3) {
            /* Preserve the application's terminal-RET contract for REP RET. */
            *out = (DecodedInstruction){.kind = X64_RETURN, .length = 2};
            return DECODE_SUPPORTED;
        }
        if (system_mode && size >= 2 && code[1] == 0x90) {
            /* PAUSE is a spin-loop hint. It retires normally, unlike HLT. */
            *out = (DecodedInstruction){.kind = X64_NOP, .length = 2};
            return DECODE_SUPPORTED;
        }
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
    unsigned operand16 = 0;
    unsigned locked = 0, ds = 0;
    const int cs_padding = opcode == 0x2e;
    while (cs_padding && opcode == 0x2e) {
        /* There must still be room for both the XOR opcode and ModR/M. */
        if (position >= X64_MAX_INSTRUCTION_BYTES - 1) return DECODE_UNSUPPORTED;
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
    }
    if (repeat_prefix) {
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
    }
    while (!cs_padding) {
        if (opcode == 0x66 && !operand16) operand16 = 1;
        else if (system_mode && opcode == 0xf0 && !locked && !repeat_prefix)
            locked = 1;
        /* In 64-bit mode DS has base zero. Keep it in the decoded length
         * for RIP-relative addresses. The system decoder owns NOTRACK. */
        else if (system_mode && !ds && segment == SKR_X64_ADDRESS_FLAT &&
                 opcode == 0x3e) ds = 1;
        else if (system_mode && !ds && segment == SKR_X64_ADDRESS_FLAT &&
                 (opcode == 0x64 || opcode == 0x65))
            segment = opcode == 0x64 ? SKR_X64_ADDRESS_FS : SKR_X64_ADDRESS_GS;
        else break;
        if (position == size) return DECODE_INCOMPLETE;
        opcode = code[position++];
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
    if (repeat_prefix && opcode == 0x0f && secondary == 0x1e &&
        !operand16 && !ds && segment == SKR_X64_ADDRESS_FLAT) {
        if (position + 1 == size) return DECODE_INCOMPLETE;
        if ((code[position + 1] & 0xf8u) == 0xc8u) {
            /* RDSSPD/Q is a NOP when shadow stacks are disabled, including
             * CPUs without CET (Intel SDM Vol. 2, RDSSPD/RDSSPQ). Our CPUID
             * hides CET and the MMU rejects CR4.CET. Preserve the entire
             * destination register even for the nominal r32 encoding. */
            *out = (DecodedInstruction){.kind = X64_NOP, .length = position + 2};
            return DECODE_SUPPORTED;
        }
        return DECODE_UNSUPPORTED;
    }
    const int byte_swap = secondary >= 0xc8 && secondary <= 0xcf;
    const int bit_scan_forward = secondary == 0xbc;
    const int bit_scan_reverse = secondary == 0xbd;
    /* BMI1 and ABM are not advertised in this profile, so F3 0F BC executes as
     * BSF and F3 0F BD as BSR, as on a processor without TZCNT/LZCNT. PCRE2
     * probes for LZCNT by running it on zero and reading the result. */
    if (repeat_prefix && !bit_scan_forward && !bit_scan_reverse) return DECODE_UNSUPPORTED;
    const int locked_compare_exchange = locked && (secondary == 0xb0 || secondary == 0xb1);
    const int memory_cmpxchg = system_mode && !locked &&
        (secondary == 0xb0 || secondary == 0xb1);
    const int xadd = system_mode && (secondary == 0xc0 || secondary == 0xc1);
    const int exchange = xadd || (system_mode && (opcode == 0x86 || opcode == 0x87));
    const int accumulator_exchange = system_mode && opcode >= 0x90 && opcode <= 0x97;
    const int bit_test_immediate = secondary == 0xba;
    const int memory_bit_modify = system_mode &&
        (secondary == 0xab || secondary == 0xb3 || secondary == 0xbb);
    const int memory_bit_test = system_mode && !locked && secondary == 0xa3;
    /* Group 1 selects the same ALU operations as the primary opcode map.
     * LOCK requires a memory destination and an actual RMW. The ModR/M
     * checks below exclude registers and immediate CMP. On this single
     * vCPU, stage_data validates all RAM before the instruction commits. */
    const int alu_modrm = system_mode && !cs_padding && opcode < 0x40 && (opcode & 7u) < 4;
    const int alu_rmw = alu_modrm && opcode < 0x38 && !(opcode & 2u);
    const int immediate_group = opcode == 0x80 || opcode == 0x81 || opcode == 0x83;
    if (locked && !exchange && !alu_rmw && !immediate_group &&
        !bit_test_immediate && !memory_bit_modify &&
        ((operand16 && !(system_mode && locked_compare_exchange) && opcode != 0xff && opcode != 0xf7) ||
         segment != SKR_X64_ADDRESS_FLAT ||
         (opcode != 0xff && opcode != 0xfe && opcode != 0xf6 && opcode != 0xf7 &&
          !locked_compare_exchange)))
        return DECODE_UNSUPPORTED;
    const int cmov = (secondary & 0xf0u) == 0x40u;
    const int setcc = (secondary & 0xf0u) == 0x90u;
    const int long_nop = secondary == 0x1f;
    const int prefetch_t0 = system_mode && secondary == 0x18;
    const int movzx = secondary == 0xb6 || secondary == 0xb7;
    const int movsxd = opcode == 0x63;
    const int extend_move = movzx || secondary == 0xbe || secondary == 0xbf || movsxd;
    const int byte_move = opcode == 0x88 || opcode == 0x8a || opcode == 0xc6;
    const int sized_move = opcode == 0x89 || opcode == 0x8b || opcode == 0xc7;
    const int move = byte_move || sized_move;
    const int byte_compare = opcode == 0x38 || opcode == 0x3a || opcode == 0x84;
    const int sized_compare = opcode == 0x39 || opcode == 0x3b || opcode == 0x85;
    const int compare = byte_compare || sized_compare;
    /* APM vol. 3, primary opcode map: each of the eight integer groups
     * has four ModR/M encodings (direction, size) and two accumulator
     * encodings. Keep the smaller application profile. */
    const int flat_system = system_mode && !locked && !cs_padding &&
                            segment == SKR_X64_ADDRESS_FLAT;
    const int group2 = (opcode & 0xfeu) == 0xc0 || (opcode & 0xfcu) == 0xd0;
    const int double_shift = system_mode && (secondary & 0xf6u) == 0xa4u;
    const int alu_accumulator = flat_system && (opcode & 0xc6u) == 0x04;
    const int word_register_immediate = flat_system && opcode >= 0xb8 && opcode <= 0xbf;
    const int adc_modrm = system_mode && opcode >= 0x10 && opcode <= 0x13;
    const int adc_accumulator = system_mode && (opcode == 0x14 || opcode == 0x15);
    if (!system_mode && opcode >= 0x10 && opcode <= 0x13) return DECODE_UNSUPPORTED;
    const int sbb_modrm = opcode >= 0x18 && opcode <= 0x1b;
    const int sbb_accumulator = opcode == 0x1c || opcode == 0x1d;
    const int sub_modrm = opcode >= 0x28 && opcode <= 0x2b;
    const int xor_modrm = opcode == 0x31 || opcode == 0x33;
    const int byte_or = opcode == 0x08 || opcode == 0x0a;
    const int word_memory_alu = (opcode == 0x01 || opcode == 0x09) && operand16 && !(rex & 8u);
    const int register_destination_alu =
        (alu_modrm && !compare && (opcode & 2u)) ||
        opcode == 0x03 || opcode == 0x0b || opcode == 0x23 ||
        ((opcode == 0x22 || opcode == 0x33) && !operand16 && segment == SKR_X64_ADDRESS_FLAT) ||
        ((adc_modrm || sbb_modrm || sub_modrm) && (opcode & 2u));
    const int qword_memory_or = opcode == 0x09 && (rex & 8u);
    const int register_source_rmw = opcode == 0x01 || opcode == 0x08 || word_memory_alu ||
        alu_rmw || qword_memory_or ||
        ((adc_modrm || sbb_modrm || sub_modrm) && !(opcode & 2u));
    const int test_group = opcode == 0xf6 || opcode == 0xf7;
    const int or_al = opcode == 0x0c;
    const int cmp_al = opcode == 0x3c;
    const int multiply_immediate = opcode == 0x69 || opcode == 0x6b;
    const int multiply_register = secondary == 0xaf;
    const int extend_accumulator = opcode == 0x98;
    const int sign_accumulator_pair = opcode == 0x99;
    const int byte_register_immediate = opcode >= 0xb0 && opcode <= 0xb7;
    /* FE /0 and /1 use byte operands, including with REX.W. Keep the
     * existing application/prefix profile; System Mode needs this form
     * for the Linux printk recursion counter. */
    const int byte_inc_dec = system_mode && opcode == 0xfe;
    /* Admit only plain System Mode word INC/DEC through the existing FF
     * group. Keep LOCK, FS/GS and 66+REX.W outside this word profile. */
    const int word_inc_dec = system_mode && operand16 && opcode == 0xff &&
                            !(rex & 8u) && segment == SKR_X64_ADDRESS_FLAT;
    const int byte_operand =
        (exchange && (opcode == 0x86 || secondary == 0xc0)) ||
        ((alu_modrm || alu_accumulator) && !(opcode & 1u)) ||
        ((memory_cmpxchg || locked_compare_exchange) && secondary == 0xb0) || byte_register_immediate || byte_move || byte_compare ||
        byte_or || opcode == 0x80 || opcode == 0xa8 || opcode == 0xf6 ||
        opcode == 0x10 || opcode == 0x12 || opcode == 0x14 ||
        opcode == 0x18 || opcode == 0x1a || opcode == 0x1c ||
        opcode == 0x20 || opcode == 0x22 || opcode == 0x28 || opcode == 0x2a ||
        opcode == 0x30 || opcode == 0x32 || or_al || cmp_al || byte_inc_dec;
    if ((segment != SKR_X64_ADDRESS_FLAT && !move && !compare && !immediate_group &&
         !test_group && !register_destination_alu && !adc_modrm && !sbb_modrm && !sub_modrm && !cmov &&
         !extend_move && !multiply_immediate && !multiply_register && !alu_modrm && !memory_cmpxchg &&
         !exchange && !group2 && !double_shift && !bit_scan_forward && !bit_scan_reverse &&
         !bit_test_immediate && !memory_bit_modify && !memory_bit_test && opcode != 0xff) ||
        (operand16 && !word_inc_dec && !exchange && !accumulator_exchange &&
         !alu_modrm && !alu_accumulator && !word_register_immediate && !memory_cmpxchg &&
         !(system_mode && locked_compare_exchange) &&
         !sized_move && !sized_compare && !immediate_group && opcode != 0xf7 &&
         opcode != 0xa9 && !register_destination_alu && !adc_modrm && !sbb_modrm && !sub_modrm && !sbb_accumulator && !adc_accumulator &&
         !cmov && !setcc && !long_nop && !extend_move && !cmp_al && opcode != 0x25 && opcode != 0x3d &&
         !xor_modrm && !bit_test_immediate && !memory_bit_modify && !memory_bit_test && !bit_scan_forward && !bit_scan_reverse &&
         !byte_or && !word_memory_alu && !byte_register_immediate && !extend_accumulator &&
         !sign_accumulator_pair && !(byte_swap && (rex & 8u)) &&
         !(opcode == 0x90 && !rex) && opcode != 0xc1 && opcode != 0xd1 &&
         !(system_mode && group2) && !double_shift &&
         !(flat_system && (multiply_register || multiply_immediate)) &&
         !((multiply_immediate || multiply_register) && (rex & 8u))))
        return DECODE_UNSUPPORTED;

    DecodedInstruction decoded = {0};
    decoded.width = byte_operand ? 8 : rex & 8u ? 64 : operand16 ? 16 : 32;
    unsigned reg_extension = (rex & 4u) << 1;
    unsigned rm_extension = (rex & 1u) << 3;
    if (accumulator_exchange) {
        decoded.destination = (opcode & 7u) | rm_extension;
        /* 90 without REX.B is a NOP, including preservation of upper RAX. */
        decoded.kind = decoded.destination ? X64_EXCHANGE_REGISTER : X64_NOP;
    } else if (locked_compare_exchange || memory_cmpxchg || exchange ||
               memory_bit_modify || memory_bit_test) {
        if (opcode == 0x0f) ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];

        if (exchange && (modrm >> 6) == 3u) {
            if (locked || segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = X64_EXCHANGE_REGISTER;
            decoded.source = ((modrm >> 3) & 7u) | reg_extension;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (decoded.width == 8) {
                decoded.source_shift = byte_register_shift(&decoded.source, rex);
                decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            }
            if (xadd) decoded.operation = USIR_OP_IADD;
        } else if (memory_cmpxchg && (modrm >> 6) == 3u) {
            if (segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = X64_COMPARE_EXCHANGE_REGISTER;
            decoded.source = ((modrm >> 3) & 7u) | reg_extension;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (decoded.width == 8) {
                decoded.source_shift = byte_register_shift(&decoded.source, rex);
                decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            }
        } else if ((modrm >> 6) == 3u) {
            if (locked || segment != SKR_X64_ADDRESS_FLAT ||
                (!memory_bit_test && !memory_bit_modify)) return DECODE_UNSUPPORTED;
            decoded.kind = X64_BIT_TEST_REGISTER;
            decoded.operation = memory_bit_test ? USIR_OP_INVALID :
                                secondary == 0xb3 ? USIR_OP_IAND :
                                secondary == 0xbb ? USIR_OP_IXOR : USIR_OP_IOR;
            decoded.source = (modrm & 7u) | rm_extension;
            decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        } else {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0,
                                       &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.source = ((modrm >> 3) & 7u) | reg_extension;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = !memory_bit_test;
            decoded.memory_access.is_read_modify_write = !memory_bit_test;
            decoded.memory_access.is_read_only_alu = memory_bit_test;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.compare_exchange = locked_compare_exchange || memory_cmpxchg;
            /* Memory XCHG is implicitly locked. Both encodings use the
             * serialized single-vCPU RAM RMW path, never a device callback. */
            decoded.exchange = exchange;
            if (exchange) decoded.memory_access.is_ram_only = 1;
            if (decoded.compare_exchange || exchange) {
                if (decoded.width == 8)
                    decoded.source_shift = byte_register_shift(&decoded.source, rex);
                decoded.memory_access.data_register = (uint8_t)decoded.source;
                decoded.memory_access.register_shift = (uint8_t)decoded.source_shift;
            }
            if (memory_bit_modify || memory_bit_test) {
                decoded.memory_access.is_bit_string = 1;
                decoded.memory_access.is_ram_only = 1;
                decoded.memory_access.data_register =
                    (uint8_t)decoded.source;
            }
            if (memory_bit_modify)
                decoded.operation = secondary == 0xb3 ? USIR_OP_IAND :
                                    secondary == 0xbb ? USIR_OP_IXOR :
                                                        USIR_OP_IOR;
            if (xadd)
                decoded.operation = USIR_OP_IADD;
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
        const unsigned count = !multiply_immediate ? 0 : opcode == 0x6b ? 1 : decoded.width == 16 ? 2 : 4;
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
        /* BT is read-only. BTS, BTR and BTC use the same checked memory
         * transaction with or without LOCK on this single-vCPU machine. */
        if (locked && ((modrm >> 6) == 3u || extension < 5u))
            return DECODE_UNSUPPORTED;
        if ((modrm >> 6) != 3u) {
            if (!system_mode || extension < 4u)
                return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 1, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = extension != 4u;
            decoded.memory_access.is_read_modify_write = extension != 4u;
            decoded.memory_access.is_read_only_alu = extension == 4u;
            decoded.memory_access.is_ram_only = 1;
            decoded.memory_bit_immediate = 1;
            decoded.operation = extension == 5u ? USIR_OP_IOR :
                                extension == 7u ? USIR_OP_IXOR : USIR_OP_IAND;
        } else {
            if (segment != SKR_X64_ADDRESS_FLAT || extension < 4u ||
                (!system_mode && extension > 5u)) return DECODE_UNSUPPORTED;
            decoded.kind = X64_BIT_TEST_IMMEDIATE;
            decoded.operation = extension == 4u ? USIR_OP_INVALID :
                                extension == 5u ? USIR_OP_IOR :
                                extension == 6u ? USIR_OP_IAND : USIR_OP_IXOR;
            decoded.source = (modrm & 7u) | rm_extension;
        }
        if (position == size) return DECODE_INCOMPLETE;
        /* Immediate offsets address a bit in the operand, never another qword. */
        decoded.immediate = code[position++] & (decoded.width - 1);
    } else if (bit_scan_forward || bit_scan_reverse) {
        ++position; /* 0F BC / 0F BD */
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        decoded.destination = ((modrm >> 3) & 7u) | reg_extension;
        if ((modrm >> 6) == 3u) {
            if (segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
            decoded.kind = bit_scan_reverse ? X64_BIT_SCAN_REVERSE : X64_BIT_SCAN_FORWARD;
            decoded.source = (modrm & 7u) | rm_extension;
        } else {
            if (!system_mode) return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_bit_scan = 1;
            decoded.memory_bit_scan_reverse = bit_scan_reverse;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_read_only_alu = 1;
        }
    } else if (byte_swap) {
        /* Opcode-embedded register: REX.B selects the high bank; R/X are ignored. */
        ++position;
        decoded.kind = X64_BYTE_SWAP;
        decoded.destination = (secondary & 7u) | rm_extension;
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
    } else if (alu_accumulator || (opcode & 0xc7u) == 0x05u || sbb_accumulator || adc_accumulator || or_al || cmp_al) {
        unsigned group = (opcode >> 3) & 7u;
        decoded.operation = adc_accumulator ? USIR_OP_IADD : immediate_alu(group);
        if (decoded.operation == USIR_OP_INVALID) return DECODE_UNSUPPORTED;
        const unsigned count = decoded.width < 32 ? decoded.width / 8 : 4;
        if (size - position < count) return DECODE_INCOMPLETE;
        decoded.kind = X64_ALU_IMMEDIATE;
        decoded.compare_only = group == 7;
        if (sbb_accumulator) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        if (adc_accumulator) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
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
    } else if (group2 || double_shift) {
        /* Group 2 encodes the source of the count in the opcode, independent
         * of operand size, selected operation and the ModR/M address. */
        if (double_shift) ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const unsigned reg = (modrm >> 3) & 7u;
        const unsigned group = double_shift ? ((secondary & 8u) ? 5 : 4) : reg;
        const int memory = (modrm >> 6) != 3u;
        const unsigned imm8 = double_shift ? !(secondary & 1u) : opcode == 0xc0 || opcode == 0xc1;
        decoded.shift_from_cl = double_shift ? !imm8 : opcode == 0xd2 || opcode == 0xd3;
        if (double_shift) {
            decoded.double_shift = 1;
            decoded.source = reg | reg_extension;
        } else if (!(opcode & 1u)) decoded.width = 8;
        if (!memory && segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
        if (group <= 3 && (group <= 1 || system_mode)) {
            decoded.through_carry = group >> 1;
            if (memory) {
                if (!system_mode) return DECODE_UNSUPPORTED;
                if (!decode_memory_address(code, size, &position, modrm, rex,
                                           instruction_pc, imm8, &decoded.memory_access))
                    return DECODE_INCOMPLETE;
                decoded.kind = X64_MEMORY;
                decoded.memory_rotate = group & 1u ? 2u : 1u;
                decoded.memory_access.segment = (uint8_t)segment;
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.is_store = 1;
                decoded.memory_access.is_read_modify_write = 1;
                decoded.memory_access.is_ram_only = 1;
            } else {
                if ((decoded.width == 8 || decoded.shift_from_cl) && !flat_system)
                    return DECODE_UNSUPPORTED;
                decoded.kind = group & 1u ? X64_ROTATE_RIGHT : X64_ROTATE_LEFT;
                decoded.destination = (modrm & 7u) | rm_extension;
                if (decoded.width == 8)
                    decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            }
        } else {
            if (group != 4 && group != 5 && group != 7) return DECODE_UNSUPPORTED;
            /* Keep the existing non-system decoder's operand profile. */
            if (!system_mode && (memory || operand16 ||
                (decoded.width == 8 && !(opcode == 0xc0 && group == 5))))
                return DECODE_UNSUPPORTED;
            decoded.operation = group == 4 ? USIR_OP_SHL : group == 5 ? USIR_OP_LSHR : USIR_OP_ASHR;
            if (memory) {
                if (!decode_memory_address(code, size, &position, modrm, rex,
                                           instruction_pc, imm8, &decoded.memory_access))
                    return DECODE_INCOMPLETE;
                decoded.kind = X64_MEMORY;
                decoded.memory_shift = 1;
                decoded.memory_access.segment = (uint8_t)segment;
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.is_store = 1;
                decoded.memory_access.is_read_modify_write = 1;
                decoded.memory_access.is_ram_only = 1;
            } else {
                decoded.kind = X64_SHIFT;
                decoded.destination = (modrm & 7u) | rm_extension;
                if (decoded.width == 8)
                    decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            }
        }
        if (imm8 && position == size) return DECODE_INCOMPLETE;
        if (!decoded.shift_from_cl)
            decoded.immediate = imm8 ? code[position++] & (decoded.width == 64 ? 63u : 31u) : 1u;
    } else if (immediate_group || test_group) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        unsigned group = (modrm >> 3) & 7u;
        const int to_memory = (modrm >> 6) != 3u;
        const int byte_memory_or = opcode == 0x80 && group == 1 && to_memory;
        const int byte_and = opcode == 0x80 && group == 4;
        if (locked && (!to_memory || group == 7 || (test_group && group != 2 && group != 3)))
            return DECODE_UNSUPPORTED;
        const int adc = immediate_group && group == 2 &&
            (system_mode || (opcode == 0x83 && decoded.width == 32));
        const int sbb = immediate_group && group == 3;
        const int byte_register_or_xor = opcode == 0x80 && (group == 1 || group == 6) && !to_memory;
        const int word_register_logical = !to_memory && decoded.width == 16 &&
            ((opcode == 0x81 && (group == 1 || group == 4)) ||
             (opcode == 0x83 && group == 4));
        const int byte_memory_sub = opcode == 0x80 && group == 5 && to_memory;
        const int byte_memory_add_or_xor = opcode == 0x80 && (group == 0 || group == 6) && to_memory &&
                                           !operand16 && segment == SKR_X64_ADDRESS_FLAT;
        const int rmw_group = system_mode ? immediate_group && group != 7 :
            adc || sbb || byte_and || byte_memory_sub || byte_memory_or || byte_memory_add_or_xor ||
            (opcode == 0x83 && (group == 0 || group == 5 ||
             (to_memory && decoded.width >= 32 && (group == 1 || group == 4))));
        if (!test_group && (to_memory || operand16 || opcode == 0x80) &&
            group != 7 && !rmw_group && !byte_register_or_xor && !word_register_logical)
            return DECODE_UNSUPPORTED;
        if (!to_memory && segment != SKR_X64_ADDRESS_FLAT) return DECODE_UNSUPPORTED;
        /* System Mode also needs F6 /3 for Linux's NEG r12b. Keep the
         * register-only profile; REX.W does not widen a byte operand. */
        if ((opcode == 0xf7 || (system_mode && opcode == 0xf6)) && group == 3 && !to_memory) {
            decoded.kind = X64_NEGATE;
            decoded.destination = (modrm & 7u) | rm_extension;
            if (byte_operand)
                decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            decoded.operation = USIR_OP_ISUB;
            goto complete;
        }
        if (system_mode && (opcode == 0xf6 || opcode == 0xf7) && group == 3 && to_memory) {
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.is_store = 1;
            decoded.memory_access.is_read_modify_write = 1;
            decoded.memory_access.is_ram_only = 1;
            decoded.operation = USIR_OP_ISUB;
            decoded.memory_negate = 1;
            goto complete;
        }
        if (group == 2 && ((opcode == 0xf7 && !operand16) ||
                           (system_mode && (opcode == 0xf6 || opcode == 0xf7)))) {
            if (to_memory) {
                if (!decode_memory_address(code, size, &position, modrm, rex,
                                           instruction_pc, 0, &decoded.memory_access))
                    return DECODE_INCOMPLETE;
                decoded.kind = X64_MEMORY;
                decoded.memory_access.width = (uint8_t)(decoded.width / 8);
                decoded.memory_access.segment = (uint8_t)segment;
                decoded.memory_access.is_store = 1;
                decoded.memory_access.is_read_modify_write = 1;
                decoded.memory_access.is_ram_only = 1;
                decoded.alu_uses_immediate = 1;
            } else {
                decoded.kind = X64_ALU_IMMEDIATE;
                decoded.destination = (modrm & 7u) | rm_extension;
                if (byte_operand)
                    decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
            }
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
            decoded.memory_access.is_ram_only = (uint8_t)locked;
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
    } else if (opcode == 0xff || byte_inc_dec) {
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
            if (byte_inc_dec)
                decoded.destination_shift = byte_register_shift(&decoded.destination, rex);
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
               (decoded.operation = alu_modrm && opcode < 4 ? USIR_OP_IADD :
                                    register_alu(opcode)) != USIR_OP_INVALID) {
        if (position == size) return DECODE_INCOMPLETE;
        unsigned modrm = code[position++];
        unsigned rm = (modrm & 7u) | rm_extension;
        unsigned reg = ((modrm >> 3) & 7u) | reg_extension;
        const unsigned reg_shift = byte_operand ? byte_register_shift(&reg, rex) : 0;
        if (sbb_modrm) decoded.integer_flags = X64_FLAGS_SUBTRACT_BORROW;
        if (adc_modrm) decoded.integer_flags = X64_FLAGS_ADD_CARRY;
        if ((modrm & 0xc0u) != 0xc0u) {
            if (cs_padding || (!move && !compare && !register_destination_alu && !register_source_rmw))
                return DECODE_UNSUPPORTED;
            if (!decode_memory_address(code, size, &position, modrm, rex,
                                       instruction_pc, 0, &decoded.memory_access))
                return DECODE_INCOMPLETE;
            decoded.kind = X64_MEMORY;
            decoded.source = decoded.destination = reg;
            decoded.source_shift = decoded.destination_shift = reg_shift;
            decoded.memory_access.width = (uint8_t)(decoded.width / 8);
            decoded.memory_access.is_store = !compare && (opcode & 2u) == 0;
            decoded.memory_access.is_read_modify_write = (uint8_t)register_source_rmw;
            decoded.memory_access.is_ram_only = (uint8_t)locked;
            decoded.memory_access.is_read_only_alu = (uint8_t)(compare || register_destination_alu);
            decoded.memory_access.data_register = (uint8_t)reg;
            decoded.memory_access.segment = (uint8_t)segment;
            decoded.memory_access.register_shift = (uint8_t)reg_shift;
            decoded.alu_memory_source = (opcode & 2u) != 0;
            decoded.compare_only = (unsigned)compare;
        } else if (locked || segment != SKR_X64_ADDRESS_FLAT || (word_memory_alu && !alu_modrm)) {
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
    } else if (prefetch_t0) {
        /* PREFETCHT0 m8 is an ignorable locality hint. Consume its
         * addressing bytes without translating or touching guest memory. */
        ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        if ((modrm & 0x20u) != 0u || (modrm >> 6) == 3u || (rex & 4u))
            return DECODE_UNSUPPORTED;
        SkrX64MemoryAccess ignored = {0};
        if (!decode_memory_address(code, size, &position, modrm, rex,
                                   instruction_pc, 0, &ignored))
            return DECODE_INCOMPLETE;
        decoded.kind = X64_NOP;
    } else if (cmov || long_nop || extend_move) {
        if (opcode == 0x0f) ++position;
        if (position == size) return DECODE_INCOMPLETE;
        const unsigned modrm = code[position++];
        const int to_memory = (modrm >> 6) != 3u;
        if (long_nop && (modrm & 0x38u)) return DECODE_UNSUPPORTED;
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
            /* 66 0F B7/BF move a word into a word register. */
            if (!widens && !movsxd && decoded.source_width != 16) return DECODE_UNSUPPORTED;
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
                       (opcode & 0xf0u) == 0x70u || (system_mode && opcode >= 0xe0 && opcode <= 0xe3))) {
        unsigned count = 1;
        if (opcode == 0xe9 || opcode == 0xeb) {
            decoded.kind = X64_JMP;
            count = opcode == 0xe9 ? 4 : 1;
        } else if (opcode >= 0xe0 && opcode <= 0xe3) {
            decoded.kind = X64_JCC;
            /* 16 JRCXZ, 17 LOOPNE, 18 LOOPE, 19 LOOP. */
            decoded.condition = opcode == 0xe3 ? 16u : 17u + (opcode - 0xe0u);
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
    } else if (position == 1 && (opcode == 0xf8 || (system_mode && (opcode == 0xf9 || opcode == 0xf5)))) {
        decoded.kind = X64_CLEAR_CARRY;
        decoded.immediate = opcode == 0xf9 ? 1 : opcode == 0xf5 ? 2 : 0;
    } else if (!rex && (opcode == 0xfc || opcode == 0xfd)) {
        decoded.kind = X64_SET_DIRECTION;
        decoded.immediate = opcode == 0xfd;
    } else if (!rex && (opcode == 0x90 || opcode == 0xc3)) {
        decoded.kind = opcode == 0xc3 ? X64_RETURN : X64_NOP;
    } else {
        return DECODE_UNSUPPORTED;
    }
complete:
    if (position > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
    decoded.length = position;
    *out = decoded;
    return DECODE_SUPPORTED;
}

/* A scoped fallback keeps new prefix/address-size handling out of existing
 * opcode families. CMPXCHG8B is System Mode only. The regular decoder runs
 * first, so supported hot instructions acquire no second prefix scan. */
static DecodeStatus decode_compare_exchange_pair(const uint8_t *code, size_t size,
                                                  uint64_t pc, DecodedInstruction *out) {
    size_t position = 0;
    unsigned rex = 0, address32 = 0, segment = SKR_X64_ADDRESS_FLAT;
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) {
            rex = byte;
        } else {
            switch (byte) {
            case 0x67: address32 = 1; break;
            case 0x64: segment = SKR_X64_ADDRESS_FS; break;
            case 0x65: segment = SKR_X64_ADDRESS_GS; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e:
                segment = SKR_X64_ADDRESS_FLAT; break;
            case 0x66: case 0xf0: case 0xf2: case 0xf3: break;
            default: goto opcode;
            }
            /* REX must directly precede the opcode; a later legacy prefix
             * makes an earlier REX ineffective. 66 never changes m64 here. */
            rex = 0;
        }
        ++position;
    }
opcode:
    if (position + 3 > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
    if (position == bounded) return DECODE_INCOMPLETE;
    if (code[position++] != 0x0f) return DECODE_UNSUPPORTED;
    if (position == bounded) return DECODE_INCOMPLETE;
    if (code[position++] != 0xc7 || (rex & 8u)) return DECODE_UNSUPPORTED;
    if (position == bounded) return DECODE_INCOMPLETE;
    const unsigned modrm = code[position++];
    if ((modrm & 0x38u) != 8u || (modrm >> 6) == 3u) return DECODE_UNSUPPORTED;
    DecodedInstruction instruction = {.kind = X64_MEMORY, .width = 64, .compare_exchange_pair = 1};
    if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 0,
                               &instruction.memory_access))
        return bounded == X64_MAX_INSTRUCTION_BYTES ? DECODE_UNSUPPORTED : DECODE_INCOMPLETE;
    instruction.length = position;
    instruction.memory_access.width = 8;
    instruction.memory_access.is_store = 1;
    instruction.memory_access.is_read_modify_write = 1;
    instruction.memory_access.is_ram_only = 1;
    instruction.memory_access.address32 = (uint8_t)address32;
    instruction.memory_access.segment = (uint8_t)segment;
    *out = instruction;
    return DECODE_SUPPORTED;
}

/* LEA consumes an address encoding but never accesses memory or adds a
 * segment base. Keep its complete prefix handling scoped to this opcode. */
static DecodeStatus decode_lea(const uint8_t *code, size_t size, uint64_t pc,
                                DecodedInstruction *out) {
    size_t position = 0;
    unsigned rex = 0, operand16 = 0, address32 = 0, locked = 0;
    const size_t bounded = size < X64_MAX_INSTRUCTION_BYTES ? size : X64_MAX_INSTRUCTION_BYTES;
    while (position < bounded) {
        const unsigned byte = code[position];
        if ((byte & 0xf0u) == 0x40u) {
            rex = byte;
        } else {
            switch (byte) {
            case 0x66: operand16 = 1; break;
            case 0x67: address32 = 1; break;
            case 0xf0: locked = 1; break;
            case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: case 0x65:
            case 0xf2: case 0xf3: break;
            default: goto opcode;
            }
            /* A legacy prefix after REX makes that earlier REX ineffective. */
            rex = 0;
        }
        ++position;
    }
opcode:
    if (position + 2 > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
    if (position == bounded) return DECODE_INCOMPLETE;
    if (code[position++] != 0x8d) return DECODE_UNSUPPORTED;
    if (position == bounded) return DECODE_INCOMPLETE;
    const unsigned modrm = code[position++];
    if (locked || (modrm >> 6) == 3u) return DECODE_UNSUPPORTED;
    DecodedInstruction instruction = {.kind = X64_LEA,
        .width = rex & 8u ? 64 : operand16 ? 16 : 32,
        .destination = ((modrm >> 3) & 7u) | ((rex & 4u) << 1)};
    if (!decode_memory_address(code, bounded, &position, modrm, rex, pc, 0,
                               &instruction.memory_access))
        return bounded == X64_MAX_INSTRUCTION_BYTES ? DECODE_UNSUPPORTED : DECODE_INCOMPLETE;
    instruction.length = position;
    instruction.memory_access.address32 = (uint8_t)address32;
    *out = instruction;
    return DECODE_SUPPORTED;
}

/* 0F 18..1F never access memory or fault on a processor without MPX/CET:
 * prefetches, reserved hint NOPs and ENDBR. Only the length matters. */
static DecodeStatus decode_hint_nop(const uint8_t *code, size_t size, DecodedInstruction *out) {
    size_t p = 0;
    while (p < size && p < X64_MAX_INSTRUCTION_BYTES &&
           (code[p] == 0x66 || code[p] == 0x67 || code[p] == 0xf2 || code[p] == 0xf3 ||
            code[p] == 0x2e || code[p] == 0x3e || code[p] == 0x26 || code[p] == 0x36 ||
            code[p] == 0x64 || code[p] == 0x65))
        ++p;
    if (p < size && (code[p] & 0xf0u) == 0x40u) ++p;
    if (size - p < 2 || code[p] != 0x0f ||
        ((code[p + 1] & 0xf8u) != 0x18u && code[p + 1] != 0x0du))
        return DECODE_UNSUPPORTED;
    const int prefetchw = code[p + 1] == 0x0du; /* 0F 0D: memory operand only */
    p += 2;
    if (p == size) return DECODE_INCOMPLETE;
    const unsigned modrm = code[p++], mod = modrm >> 6;
    if (prefetchw && mod == 3u) return DECODE_UNSUPPORTED;
    unsigned base = modrm & 7u;
    if (mod != 3u && base == 4u) {
        if (p == size) return DECODE_INCOMPLETE;
        base = code[p++] & 7u;
    }
    const size_t displacement = mod == 1u ? 1u : mod == 2u || (mod == 0u && base == 5u) ? 4u : 0u;
    if (p + displacement > X64_MAX_INSTRUCTION_BYTES) return DECODE_UNSUPPORTED;
    if (size - p < displacement) return DECODE_INCOMPLETE;
    *out = (DecodedInstruction){.kind = X64_NOP, .length = p + displacement};
    return DECODE_SUPPORTED;
}

/* MOVNTI is an ordinary store on a single strongly ordered vCPU. */
static DecodeStatus decode_non_temporal_store(const uint8_t *code, size_t size, uint64_t pc,
                                              DecodedInstruction *out) {
    size_t position = 0;
    unsigned rex = 0;
    if (size && (code[0] & 0xf0u) == 0x40u) rex = code[position++];
    if (size - position < 2 || code[position] != 0x0f || code[position + 1] != 0xc3)
        return DECODE_UNSUPPORTED;
    position += 2;
    if (position == size) return DECODE_INCOMPLETE;
    const unsigned modrm = code[position++];
    if ((modrm >> 6) == 3u) return DECODE_UNSUPPORTED;
    DecodedInstruction decoded = {.kind = X64_MEMORY, .width = rex & 8u ? 64 : 32};
    if (!decode_memory_address(code, size, &position, modrm, rex, pc, 0, &decoded.memory_access))
        return DECODE_INCOMPLETE;
    decoded.source = ((modrm >> 3) & 7u) | ((rex & 4u) << 1);
    decoded.memory_access.width = (uint8_t)(decoded.width / 8);
    decoded.memory_access.is_store = 1;
    decoded.memory_access.data_register = (uint8_t)decoded.source;
    decoded.length = position;
    *out = decoded;
    return DECODE_SUPPORTED;
}

static DecodeStatus decode_forms(const uint8_t *code, size_t size, uint64_t pc,
                                  int system_mode, DecodedInstruction *out) {
    const DecodeStatus status = decode_regular(code, size, pc, system_mode, out);
    if (status != DECODE_UNSUPPORTED || !system_mode) return status;
    const DecodeStatus hint = decode_hint_nop(code, size, out);
    if (hint != DECODE_UNSUPPORTED) return hint;
    const DecodeStatus store = decode_non_temporal_store(code, size, pc, out);
    if (store != DECODE_UNSUPPORTED) return store;
    const DecodeStatus lea = decode_lea(code, size, pc, out);
    if (lea != DECODE_UNSUPPORTED) return lea;
    return decode_compare_exchange_pair(code, size, pc, out);
}

static DecodeStatus decode(const uint8_t *code, size_t size, uint64_t pc,
                           int system_mode, DecodedInstruction *out) {
    const DecodeStatus status = decode_forms(code, size, pc, system_mode, out);
    if (status != DECODE_UNSUPPORTED || !system_mode) return status;
    static const unsigned overrides[] = {0x67, 0x64};
    for (unsigned i = 0; i < 2; ++i) {
        const int at = memory_prefix_at(code, size, overrides[i]);
        if (at < 0) continue;
        uint8_t plain[X64_MAX_INSTRUCTION_BYTES];
        const size_t n = without_prefix(code, size, at, plain);
        DecodedInstruction inner;
        /* pc + 1 keeps RIP-relative targets and the next PC of the original bytes. */
        const DecodeStatus retried = decode(plain, n, pc + 1, system_mode, &inner);
        if (retried == DECODE_INCOMPLETE) return retried;
        if (retried != DECODE_SUPPORTED || (inner.kind != X64_MEMORY && inner.kind != X64_NOP) ||
            inner.length >= X64_MAX_INSTRUCTION_BYTES)
            return DECODE_UNSUPPORTED;
        ++inner.length;
        if (overrides[i] == 0x67) inner.memory_access.address32 = 1;
        else inner.memory_access.segment =
                 (uint8_t)(code[at] == 0x64 ? SKR_X64_ADDRESS_FS : SKR_X64_ADDRESS_GS);
        *out = inner;
        return DECODE_SUPPORTED;
    }
    return status;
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
        const unsigned bits = access->width * 8u;
        const unsigned shift = bits == 16 ? 4 : bits == 32 ? 5 : 6;
        const uint64_t bit_offset = sign_extend(
            machine->registers[access->data_register] & (UINT64_MAX >> (64 - bits)), bits);
        const uint64_t sign_fill = UINT64_C(0) - (bit_offset >> 63);
        /* Signed floor division by operand bits, then scale by operand bytes. */
        const uint64_t word_index = (bit_offset >> shift) | (sign_fill << (64 - shift));
        address += word_index * access->width;
    }
    return access->address32 ? (uint32_t)address : address;
}

static UsirValue emit_effective_address(UsirProgram *program,
                                        const SkrX64MemoryAccess *access, unsigned width) {
    UsirValue sum = 0;
    if (access->base_register != SKR_X64_NO_ADDRESS_REGISTER) {
        sum = read_move_register(program, width, access->base_register, 0);
        if (!sum) return 0;
    }
    if (access->index_register != SKR_X64_NO_ADDRESS_REGISTER) {
        UsirValue index = access->base_register == access->index_register
                              ? sum : read_move_register(program, width, access->index_register, 0);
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

static UsirValue emit_setcc_value(UsirProgram *program, unsigned condition);

static int lift_extend_move(UsirProgram *program, const DecodedInstruction *instruction,
                            UsirValue source) {
    if (!source) return 0;
    UsirValue value = usir_emit_value(program, instruction->operation,
                                      usir_type_integer(instruction->width), &source, 1, 0, 0);
    return write_move_register(program, instruction->width, instruction->destination, 0, value);
}

/* Sets the CMP flags and returns the value the destination receives and the
 * value RAX (or AL/AX) holds afterwards. */
static int emit_compare_exchange(UsirProgram *program, UsirValue prior, unsigned width,
                                 UsirValue source, UsirValue *stored, UsirValue *next_accumulator) {
    const UsirType operand_type = usir_type_integer(width);
    const UsirValue accumulator = read_move_register(program, width, 0, 0);
    if (!prior || !source || !emit_integer_alu(program, width, USIR_OP_ISUB, X64_FLAGS_ALU,
                                               accumulator, prior))
        return 0;
    const UsirValue matched = binary(program, USIR_OP_ICMP_EQ, 1, accumulator, prior);
    const UsirValue destination_choice[] = {matched, source, prior};
    *stored = usir_emit_value(program, USIR_OP_SELECT, operand_type, destination_choice, 3, 0, 0);
    if (width < 32) {
        /* A byte/word mismatch replaces only AL/AX; upper RAX bits survive. */
        const UsirValue accumulator_choice[] = {matched, accumulator, prior};
        *next_accumulator = usir_emit_value(program, USIR_OP_SELECT, operand_type,
                                            accumulator_choice, 3, 0, 0);
    } else {
        /* A match preserves all of RAX. A mismatch writes EAX or RAX. */
        const UsirType i64 = usir_type_integer(64);
        const UsirValue full_accumulator =
            width == 64 ? accumulator : read_register(program, 64, 0);
        const UsirValue observed = width == 64 ? prior
            : usir_emit_value(program, USIR_OP_ZERO_EXTEND, i64, &prior, 1, 0, 0);
        const UsirValue accumulator_choice[] = {matched, full_accumulator, observed};
        *next_accumulator = usir_emit_value(program, USIR_OP_SELECT, i64,
                                            accumulator_choice, 3, 0, 0);
    }
    return *stored && *next_accumulator;
}

static int write_compare_exchange_accumulator(UsirProgram *program, unsigned width,
                                              UsirValue value) {
    return width < 32 ? write_move_register(program, width, 0, 0, value)
                      : set_register(program, 0, value);
}

static int lift_compare_exchange(UsirProgram *program, UsirValue address,
                                 UsirValue prior, unsigned width, unsigned source_register,
                                 unsigned source_shift, uint64_t site_pc, uint32_t site) {
    UsirValue stored = 0, next_accumulator = 0;
    if (!emit_compare_exchange(program, prior, width,
                               read_move_register(program, width, source_register, source_shift),
                               &stored, &next_accumulator))
        return 0;
    /* A failed comparison also writes the checked destination. */
    const UsirValue store[] = {address, stored};
    return (site ? usir_emit_effect(program, USIR_OP_GUEST_STORE, store, 2, site_pc, site)
                 : usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0)) == USIR_STATUS_OK &&
           write_compare_exchange_accumulator(program, width, next_accumulator);
}

static int lift_compare_exchange_register(UsirProgram *program,
                                          const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const UsirValue prior = read_move_register(program, width, instruction->destination,
                                               instruction->destination_shift);
    const UsirValue source = read_move_register(program, width, instruction->source,
                                                instruction->source_shift);
    UsirValue stored = 0, next_accumulator = 0;
    if (!emit_compare_exchange(program, prior, width, source, &stored, &next_accumulator))
        return 0;
    if (width == 32) {
        /* A failed 32-bit register CMPXCHG leaves the destination untouched,
         * upper half included (hardware-checked), unlike an ordinary write. */
        const UsirType i64 = usir_type_integer(64);
        const UsirValue matched = binary(program, USIR_OP_ICMP_EQ, 1,
                                         read_move_register(program, 32, 0, 0), prior);
        const UsirValue choice[] = {
            matched, usir_emit_value(program, USIR_OP_ZERO_EXTEND, i64, &source, 1, 0, 0),
            read_register(program, 64, instruction->destination)};
        const UsirValue full = usir_emit_value(program, USIR_OP_SELECT, i64, choice, 3, 0, 0);
        /* The destination is written last: CMPXCHG EAX,reg leaves reg's value. */
        return full && write_compare_exchange_accumulator(program, width, next_accumulator) &&
               set_register(program, instruction->destination, full);
    }
    return write_compare_exchange_accumulator(program, width, next_accumulator) &&
           write_move_register(program, width, instruction->destination,
                               instruction->destination_shift, stored);
}

static int lift_compare_exchange_pair(UsirProgram *program, UsirValue address, UsirValue prior) {
    const UsirType i64 = usir_type_integer(64);
    const UsirValue mask = constant(program, 64, UINT32_MAX);
    const UsirValue count = constant(program, 64, 32);
    const UsirValue a = read_register(program, 64, 0);
    const UsirValue d = read_register(program, 64, 2);
    const UsirValue b = read_register(program, 64, 3);
    const UsirValue c = read_register(program, 64, 1);
    const UsirValue compare = binary(program, USIR_OP_IOR, 64,
        binary(program, USIR_OP_SHL, 64, d, count), binary(program, USIR_OP_IAND, 64, a, mask));
    const UsirValue replacement = binary(program, USIR_OP_IOR, 64,
        binary(program, USIR_OP_SHL, 64, c, count), binary(program, USIR_OP_IAND, 64, b, mask));
    const UsirValue matched = binary(program, USIR_OP_ICMP_EQ, 1, compare, prior);
    const UsirValue memory_choice[] = {matched, replacement, prior};
    const UsirValue a_choice[] = {matched, a, binary(program, USIR_OP_IAND, 64, prior, mask)};
    const UsirValue d_choice[] = {matched, d, binary(program, USIR_OP_LSHR, 64, prior, count)};
    const UsirValue next_a = usir_emit_value(program, USIR_OP_SELECT, i64, a_choice, 3, 0, 0);
    const UsirValue next_d = usir_emit_value(program, USIR_OP_SELECT, i64, d_choice, 3, 0, 0);
    const UsirValue store[] = {address, usir_emit_value(program, USIR_OP_SELECT, i64, memory_choice, 3, 0, 0)};
    /* A mismatch still writes the checked operand, and zero-extends EAX/EDX.
     * A match preserves all 64 bits of both. Other flags/definedness survive.
     * Both LOCK forms use the existing serialized single-vCPU staged RAM RMW;
     * there is no device callback or partial operand commit on a fault. */
    return next_a && next_d && store[1] &&
           usir_emit_effect(program, USIR_OP_STORE, store, 2, 0, 0) == USIR_STATUS_OK &&
           set_register(program, 0, next_a) && set_register(program, 2, next_d) &&
           set_flag(program, USIR_FLAG_ZERO, matched);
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

/* guest_site nonzero is the GUEST_STORE auxiliary; zero writes through STORE. */
static int lift_bit_test(UsirProgram *program, UsirValue address,
                         UsirValue prior, const DecodedInstruction *instruction,
                         uint64_t site_pc, uint32_t guest_site) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    const UsirOpcode operation = instruction->operation;
    const int memory = instruction->kind == X64_MEMORY;
    const unsigned width = instruction->width;
    if (!memory) prior = read_move_register(program, width, instruction->source, 0);
    if (!prior) return 0;
    UsirValue mask;
    if (instruction->memory_bit_immediate || instruction->kind == X64_BIT_TEST_IMMEDIATE) {
        mask = constant(program, width, UINT64_C(1) << instruction->immediate);
    } else {
        const unsigned reg = memory ? access->data_register : instruction->destination;
        const UsirValue index = read_move_register(program, width, reg, 0);
        const UsirValue shift = binary(program, USIR_OP_IAND, width, index, constant(program, width, width - 1));
        mask = binary(program, USIR_OP_SHL, width, constant(program, width, 1), shift);
    }
    const UsirValue selected = binary(program, USIR_OP_IAND, width, prior, mask);
    const UsirValue old_bit = binary(program, USIR_OP_ICMP_EQ, 1, selected, mask);
    if (!emit_bit_test_flags(program, old_bit)) return 0;
    if (memory ? !access->is_store : operation == USIR_OP_INVALID) return 1;
    /* BTR clears the selected bit; BTC toggles it. */
    UsirValue operand = mask;
    if (operation == USIR_OP_IAND)
        operand = binary(program, USIR_OP_IXOR, width, mask,
                         constant(program, width, UINT64_MAX >> (64 - width)));
    const UsirValue value = binary(program, operation, width, prior, operand);
    if (!memory) return value && write_move_register(program, width, instruction->source, 0, value);
    const UsirValue store[] = {address, value};
    return value && usir_emit_effect(program, guest_site ? USIR_OP_GUEST_STORE : USIR_OP_STORE,
                                     store, 2, guest_site ? site_pc : 0,
                                     guest_site) == USIR_STATUS_OK;
}

static UsirValue shift_value(UsirProgram *program, const DecodedInstruction *instruction, UsirValue prior);
static UsirValue rotate_value(UsirProgram *program, const DecodedInstruction *instruction,
                              int rightward, UsirValue old);

static int lift_bit_scan(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue memory_value);

/* A memory instruction that only reads ordinary memory and then writes registers
 * or flags: it may run inside a block and leave before itself on a TLB miss.
 * FS/GS and bit-string operands need state the block does not hold. */
static int guest_load_candidate(const DecodedInstruction *instruction) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    return !access->is_store && !access->is_read_modify_write && !access->is_bit_string &&
           !instruction->memory_bit_scan && !instruction->compare_exchange &&
           !instruction->compare_exchange_pair;
}

static int guest_store_candidate(const DecodedInstruction *instruction) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    return access->is_store && !access->is_read_modify_write && !access->is_bit_string &&
           !instruction->memory_bit_immediate && !instruction->compare_exchange &&
           !instruction->compare_exchange_pair;
}

/* A LOCK prefix among the legacy prefixes. */
static int locked_encoding(const uint8_t *code, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        const uint8_t byte = code[i];
        if (byte == 0xf0) return 1;
        if (byte != 0x66 && byte != 0x67 && byte != 0xf2 && byte != 0xf3 && byte != 0x2e &&
            byte != 0x36 && byte != 0x3e && byte != 0x26 && byte != 0x64 && byte != 0x65)
            break;
    }
    return 0;
}

/* A read-modify-write of one operand: add, inc, btr and the like. A block never
 * reaches MMIO, so the RAM-only forms qualify too.
 *
 * LOCK, XCHG and CMPXCHG join them where the guest is serialized: its threads
 * take turns between blocks, so a whole block is atomic to them and a plain
 * load and store suffice. That is not atomic against another process sharing
 * the page, and neither is the path they take otherwise without vCPU threads. */
static int guest_rmw_candidate(const DecodedInstruction *instruction, const uint8_t *code) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    if (!access->is_store || !access->is_read_modify_write || access->is_bit_string ||
        instruction->memory_bit_scan || instruction->compare_exchange_pair)
        return 0;
#if defined(SKR_X64_SERIALIZED_GUEST) && !defined(SKR_X64_VCPU_THREADS)
    (void)code;
    return 1;
#else
    return !instruction->exchange && !instruction->compare_exchange &&
           !locked_encoding(code, instruction->length);
#endif
}

/* PUSH r64, CALL rel32, POP r64, LEAVE and near RET in 64-bit mode touch only the
 * stack. Returns the length of one of the plain encodings, or zero. */
static size_t stack_access_length(const uint8_t *code, size_t size, uint64_t pc) {
    if (size >= 1 && (code[0] & 0xf8u) == 0x50u) return 1;
    if (size >= 2 && (code[0] & 0xf0u) == 0x40u && (code[1] & 0xf8u) == 0x50u) return 2;
    if (size >= 5 && code[0] == 0xe8) {
        /* A non-canonical target stays with the path that reports it. */
        const uint64_t target =
            pc + 5 + (uint64_t)(int64_t)(int32_t)read_le(code + 1, 4);
        return (target >> 47) == 0 || (target >> 47) == 0x1ffff ? 5 : 0;
    }
    if (size >= 1 && ((code[0] & 0xf8u) == 0x58u || code[0] == 0xc3 || code[0] == 0xc9))
        return 1;
    if (size >= 2 && (code[0] & 0xf0u) == 0x40u && (code[1] & 0xf8u) == 0x58u) return 2;
    return 0;
}

static int lift_stack_access(UsirProgram *program, const uint8_t *code, size_t length,
                             uint64_t site_pc, uint32_t site_index, uint32_t position,
                             UsirValue *target) {
    const uint8_t opcode = length == 5 ? code[0] : code[length - 1];
    if (opcode == 0xe8 || (opcode & 0xf8u) == 0x50u) {
        UsirValue stack = read_move_register(program, 64, 4, 0);
        UsirValue eight = constant(program, 64, 8);
        if (!stack || !eight) return 0;
        UsirValue next = binary(program, USIR_OP_ISUB, 64, stack, eight);
        /* PUSH RSP stores the value from before the instruction. */
        UsirValue value =
            opcode == 0xe8 ? constant(program, 64, site_pc + length)
                           : read_move_register(program, 64,
                                 (opcode & 7u) | (length == 2 ? (code[0] & 1u) << 3 : 0), 0);
        if (!next || !value) return 0;
        UsirValue inputs[] = {next, value};
        return usir_emit_effect(program, USIR_OP_GUEST_STORE, inputs, 2, site_pc,
                                site_index | position << 16) == USIR_STATUS_OK &&
               write_move_register(program, 64, 4, 0, next);
    }
    const int leave = opcode == 0xc9, returning = opcode == 0xc3;
    UsirValue base = read_move_register(program, 64, leave ? 5 : 4, 0);
    if (!base) return 0;
    UsirValue value = usir_emit_value(
        program, USIR_OP_GUEST_LOAD, usir_type_integer(64), &base, 1, site_pc,
        site_index | (returning ? USIR_GUEST_LOAD_CANONICAL : 0));
    UsirValue eight = constant(program, 64, 8);
    if (!value || !eight) return 0;
    UsirValue next = binary(program, USIR_OP_IADD, 64, base, eight);
    if (!next || !write_move_register(program, 64, 4, 0, next)) return 0;
    if (returning) {
        *target = value;
        return 1;
    }
    const unsigned destination =
        leave ? 5u : (opcode & 7u) | (length == 2 ? (code[0] & 1u) << 3 : 0);
    return write_move_register(program, 64, destination, 0, value);
}

/* Near CALL and JMP through a flat memory operand: load the target, which has to
 * be canonical, then push the return address for CALL. Either access can leave
 * before the instruction, which the interpreter then executes and reports. */
static int lift_indirect_transfer(UsirProgram *program, const SkrX64SystemInstruction *instruction,
                                  uint64_t site_pc, uint32_t site_index, uint32_t position,
                                  UsirValue *target) {
    UsirValue address = emit_effective_address(program, &instruction->address, 64);
    if (instruction->address.address32)
        address = binary(program, USIR_OP_IAND, 64, address, constant(program, 64, UINT32_MAX));
    if (!address) return 0;
    UsirValue value = usir_emit_value(program, USIR_OP_GUEST_LOAD, usir_type_integer(64),
                                      &address, 1, site_pc,
                                      site_index | USIR_GUEST_LOAD_CANONICAL);
    if (!value) return 0;
    if (instruction->opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY) {
        /* An RSP-based operand was read with the stack pointer before the push. */
        UsirValue stack = read_move_register(program, 64, 4, 0);
        UsirValue eight = constant(program, 64, 8);
        if (!stack || !eight) return 0;
        UsirValue next = binary(program, USIR_OP_ISUB, 64, stack, eight);
        UsirValue pushed = constant(program, 64, site_pc + instruction->length);
        if (!next || !pushed) return 0;
        UsirValue inputs[] = {next, pushed};
        if (usir_emit_effect(program, USIR_OP_GUEST_STORE, inputs, 2, site_pc,
                             site_index | position << 16) != USIR_STATUS_OK ||
            !write_move_register(program, 64, 4, 0, next)) return 0;
    }
    *target = value;
    return 1;
}

#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
/* CALL or JMP through a register, as the last instruction of a block that
 * reached it. A non-canonical target leaves before the instruction, for the
 * interpreter to fault. */
static int lift_register_transfer(UsirProgram *program, const SkrX64SystemInstruction *instruction,
                                  uint64_t site_pc, uint32_t site_index, uint32_t position,
                                  UsirValue *target) {
    UsirValue value = read_move_register(program, 64, instruction->register_index & 15u, 0);
    UsirValue bias = constant(program, 64, UINT64_C(0x0000800000000000));
    UsirValue count = constant(program, 64, 48);
    UsirValue zero = constant(program, 64, 0);
    if (!value || !bias || !count || !zero) return 0;
    UsirValue high = binary(program, USIR_OP_LSHR, 64,
                            binary(program, USIR_OP_IADD, 64, value, bias), count);
    UsirValue inputs[] = {zero, high};
    UsirValue outside = high ? usir_emit_value(program, USIR_OP_ICMP_ULT, usir_type_integer(1),
                                               inputs, 2, 0, 0) : 0;
    if (!outside || usir_emit_effect(program, USIR_OP_SIDE_EXIT_IF, &outside, 1, site_pc,
                                     site_index | USIR_SIDE_EXIT_REPEATS) != USIR_STATUS_OK)
        return 0;
    if (instruction->opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER) {
        /* The target was read before the push, as CALL RSP needs. */
        UsirValue stack = read_move_register(program, 64, 4, 0);
        UsirValue eight = constant(program, 64, 8);
        if (!stack || !eight) return 0;
        UsirValue next = binary(program, USIR_OP_ISUB, 64, stack, eight);
        UsirValue pushed = constant(program, 64, site_pc + instruction->length);
        if (!next || !pushed) return 0;
        UsirValue store[] = {next, pushed};
        if (usir_emit_effect(program, USIR_OP_GUEST_STORE, store, 2, site_pc,
                             site_index | position << 16) != USIR_STATUS_OK ||
            !write_move_register(program, 64, 4, 0, next)) return 0;
    }
    *target = value;
    return 1;
}
#endif

#ifdef SKR_X64_XMM_BLOCKS
/* The XMM moves and bitwise operations a block can hold. These are the ones
 * whose whole effect is data movement: no MXCSR, no flags, and no faults beyond
 * those of a plain access. CR0 and CR4 must allow SSE, which the define's user,
 * a runtime for user programs, guarantees. */
typedef struct XmmPlan {
    enum { XMM_NONE, XMM_LOAD, XMM_STORE, XMM_REGISTERS, XMM_TO_GPR, XMM_FROM_GPR, XMM_FLOAT,
           XMM_MASK } kind;
    /* XMM_REGISTERS: operation is a UsirXmmKind with imm8; from_memory reads
     * `bytes` of the source into the scratch vector first. */
    unsigned immediate;
    unsigned bytes, reg, source, operation;
    int aligned, high;
    /* XMM_FLOAT: operation is a UsirFloatKind, flags its USIR_FLOAT_* bits.
     * from_memory reads `bytes` of the source there; integer_register means
     * the source is a general register. */
    unsigned flags;
    int from_memory, integer_register;
} XmmPlan;

#ifdef SKR_X64_XMM_FLOAT_BLOCKS
/* SSE arithmetic, comparison and conversion the host's FPU can do. MXCSR and
 * every operand on which x86 differs are checked when the block runs. CMPps
 * and the reciprocals stay with the interpreter. */
static void float_plan(const SkrX64SystemInstruction *in, XmmPlan *p) {
    const int memory = in->opcode == SKR_X64_SYSTEM_SSE_FLOAT_MEMORY ||
                       in->opcode == SKR_X64_SYSTEM_SSE_CONVERT_MEMORY;
    const unsigned operation = (unsigned)(in->immediate >> 8);
    p->from_memory = memory;
    if (in->opcode == SKR_X64_SYSTEM_SSE_CONVERT_REGISTER ||
        in->opcode == SKR_X64_SYSTEM_SSE_CONVERT_MEMORY) {
        if (in->immediate & 0x80u) return; /* packed */
        if (operation <= SKR_X86_CONVERT_I64_F64) {
            p->operation = USIR_FLOAT_FROM_INT;
            p->flags = (operation >= SKR_X86_CONVERT_I32_F64 ? USIR_FLOAT_DOUBLE : 0) |
                       (operation & 1u ? USIR_FLOAT_WIDE : 0);
            p->bytes = operation & 1u ? 8 : 4;
            p->integer_register = !memory;
        } else if (operation <= SKR_X86_CONVERT_TRUNC_F64_I64) {
            const unsigned within = operation - SKR_X86_CONVERT_F32_I32;
            p->operation = operation >= SKR_X86_CONVERT_TRUNC_F32_I32 ? USIR_FLOAT_TRUNCATE
                                                                     : USIR_FLOAT_TO_INT;
            p->flags = (within & 2u ? USIR_FLOAT_DOUBLE : 0) | (within & 1u ? USIR_FLOAT_WIDE : 0);
            p->bytes = within & 2u ? 8 : 4;
        } else if (operation == SKR_X86_CONVERT_F32_F64) {
            p->operation = USIR_FLOAT_WIDEN;
            p->bytes = 4;
        } else {
            p->operation = USIR_FLOAT_NARROW;
            p->flags = USIR_FLOAT_DOUBLE;
            p->bytes = 8;
        }
    } else {
        switch ((SkrX86FloatOperation)operation) {
        case SKR_X86_FLOAT_ADD: p->operation = USIR_FLOAT_ADD; break;
        case SKR_X86_FLOAT_SUBTRACT: p->operation = USIR_FLOAT_SUB; break;
        case SKR_X86_FLOAT_MULTIPLY: p->operation = USIR_FLOAT_MUL; break;
        case SKR_X86_FLOAT_DIVIDE: p->operation = USIR_FLOAT_DIV; break;
        case SKR_X86_FLOAT_SQRT: p->operation = USIR_FLOAT_SQRT; break;
        case SKR_X86_FLOAT_MINIMUM: p->operation = USIR_FLOAT_MIN; break;
        case SKR_X86_FLOAT_MAXIMUM: p->operation = USIR_FLOAT_MAX; break;
        case SKR_X86_FLOAT_COMI:
        case SKR_X86_FLOAT_UCOMI: p->operation = USIR_FLOAT_COMPARE; break;
        default: return;
        }
        p->flags = in->width == 8 ? USIR_FLOAT_DOUBLE : 0;
        p->bytes = in->width;
        if (!in->repeat) {
            p->flags |= USIR_FLOAT_PACKED;
            if (memory) p->bytes = 16;
        }
    }
    if (memory && (in->address32 || in->address.address32)) return;
    p->kind = XMM_FLOAT;
}
#endif

/* A register or 128-bit memory source of one of the operations in UsirXmmKind. */
static void packed_plan(XmmPlan *p, unsigned kind, unsigned immediate, int memory) {
    p->kind = XMM_REGISTERS;
    p->operation = kind;
    p->immediate = immediate;
    p->from_memory = memory;
    if (memory) p->aligned = 1;
}

static void integer_plan(XmmPlan *p, unsigned opcode_byte, int memory) {
    if (usir_xmm_integer_supported(opcode_byte))
        packed_plan(p, USIR_XMM_INTEGER, opcode_byte, memory);
}

static void shift_plan(XmmPlan *p, unsigned opcode_byte, unsigned count) {
    if (!usir_xmm_shift_supported(opcode_byte)) return;
    packed_plan(p, USIR_XMM_SHIFT, opcode_byte, 0);
    p->source = count > 255u ? 255u : count;
}

/* The integer, shuffle and half-register moves, all without MXCSR or flags. */
static void vector_plan(const SkrX64SystemInstruction *in, XmmPlan *p) {
    const unsigned select = (unsigned)(in->immediate >> 8) & 0xffu;
    const unsigned operation = (unsigned)(in->immediate >> 8);
    switch (in->opcode) {
    case SKR_X64_SYSTEM_SSE_INTEGER_REGISTER: integer_plan(p, operation, 0); break;
    case SKR_X64_SYSTEM_SSE_INTEGER_MEMORY: integer_plan(p, operation, 1); break;
    case SKR_X64_SYSTEM_SSE_INTEGER_SHIFT_IMMEDIATE:
        shift_plan(p, operation >= 0x100u ? operation - 0x100u : operation,
                   (unsigned)in->immediate & 0xffu);
        break;
    case SKR_X64_SYSTEM_PSLLD_REGISTER: shift_plan(p, 0xf2, (unsigned)in->immediate); break;
    case SKR_X64_SYSTEM_PSRLD_REGISTER: shift_plan(p, 0xd2, (unsigned)in->immediate); break;
    case SKR_X64_SYSTEM_PSLLQ_REGISTER: shift_plan(p, 0xf3, (unsigned)in->immediate); break;
    case SKR_X64_SYSTEM_PSRLQ_REGISTER: shift_plan(p, 0xd3, (unsigned)in->immediate); break;
    case SKR_X64_SYSTEM_PSRLDQ_REGISTER: shift_plan(p, 0, (unsigned)in->immediate); break;
    case SKR_X64_SYSTEM_PSLLDQ_REGISTER: shift_plan(p, 1, (unsigned)in->immediate); break;
    case SKR_X64_SYSTEM_PUNPCKLBW_REGISTER: integer_plan(p, 0x60, 0); break;
    case SKR_X64_SYSTEM_PUNPCKLWD_REGISTER: integer_plan(p, 0x61, 0); break;
    case SKR_X64_SYSTEM_PUNPCKLDQ_REGISTER: integer_plan(p, 0x62, 0); break;
    case SKR_X64_SYSTEM_PADDQ_REGISTER: integer_plan(p, 0xd4, 0); break;
    case SKR_X64_SYSTEM_PSUBB_REGISTER: integer_plan(p, 0xf8, 0); break;
    case SKR_X64_SYSTEM_PCMPEQB_REGISTER: integer_plan(p, 0x74, 0); break;
    case SKR_X64_SYSTEM_PCMPEQD_REGISTER: integer_plan(p, 0x76, 0); break;
    case SKR_X64_SYSTEM_PCMPEQB_XMM_MEMORY: integer_plan(p, 0x74, 1); break;
    case SKR_X64_SYSTEM_PMINUB_REGISTER: integer_plan(p, 0xda, 0); break;
    case SKR_X64_SYSTEM_PMINUB_XMM_MEMORY: integer_plan(p, 0xda, 1); break;
    case SKR_X64_SYSTEM_ORPS_XMM_MEMORY: integer_plan(p, 0xeb, 1); break;
    case SKR_X64_SYSTEM_XORPS_XMM_MEMORY: integer_plan(p, 0xef, 1); break;
    case SKR_X64_SYSTEM_PSHUFD_REGISTER:
        packed_plan(p, USIR_XMM_SHUFFLE32, select, 0); break;
    case SKR_X64_SYSTEM_SHUFPS_REGISTER: packed_plan(p, USIR_XMM_SHUFPS, select, 0); break;
    case SKR_X64_SYSTEM_SHUFPD_REGISTER: packed_plan(p, USIR_XMM_SHUFPD, select, 0); break;
    case SKR_X64_SYSTEM_SHUFPD_XMM_MEMORY: packed_plan(p, USIR_XMM_SHUFPD, select, 1); break;
    case SKR_X64_SYSTEM_SSE_PERMUTE_REGISTER:
    case SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY: {
        const int memory = in->opcode == SKR_X64_SYSTEM_SSE_PERMUTE_MEMORY;
        if (memory && in->width != 16) break;
        if (in->repeat == SKR_X64_PERMUTE_PACKED_SINGLE)
            packed_plan(p, USIR_XMM_SHUFPS, select, memory);
        else if (in->repeat == SKR_X64_PERMUTE_DWORDS)
            packed_plan(p, USIR_XMM_SHUFFLE32, select, memory);
        else if (in->repeat == SKR_X64_PERMUTE_LOW_WORDS)
            packed_plan(p, USIR_XMM_SHUFFLE_LOW16, select, memory);
        else if (in->repeat == SKR_X64_PERMUTE_HIGH_WORDS)
            packed_plan(p, USIR_XMM_SHUFFLE_HIGH16, select, memory);
        break;
    }
    case SKR_X64_SYSTEM_MOVLHPS_REGISTER: packed_plan(p, USIR_XMM_UNPACK_LOW64, 0, 0); break;
    case SKR_X64_SYSTEM_MOVHLPS_REGISTER: packed_plan(p, USIR_XMM_HIGH_TO_LOW, 0, 0); break;
    case SKR_X64_SYSTEM_MOVLPD_XMM_MEMORY:
    case SKR_X64_SYSTEM_MOVLPS_XMM_MEMORY:
        packed_plan(p, USIR_XMM_MOVE_LOW64, 0, 1); p->bytes = 8; p->aligned = 0; break;
    case SKR_X64_SYSTEM_MOVHPD_XMM_MEMORY:
    case SKR_X64_SYSTEM_MOVHPS_XMM_MEMORY:
        packed_plan(p, USIR_XMM_UNPACK_LOW64, 0, 1); p->bytes = 8; p->aligned = 0; break;
    default: break;
    }
}

static XmmPlan xmm_plan(const SkrX64SystemInstruction *in) {
    XmmPlan p = {.kind = XMM_NONE, .bytes = 16, .reg = in->register_index & 15u,
                 .source = (unsigned)(in->immediate & 15u)};
    switch (in->opcode) {
    case SKR_X64_SYSTEM_SSE_MOVE_LOAD:
        p.kind = XMM_LOAD; p.bytes = in->width; p.aligned = in->alignment == 16; break;
    case SKR_X64_SYSTEM_SSE_MOVE_STORE:
        p.kind = XMM_STORE; p.bytes = in->width; p.aligned = in->alignment == 16;
        p.high = in->width == 8 && in->immediate == 8; break;
    case SKR_X64_SYSTEM_MOVAPS_XMM_MEMORY:
    case SKR_X64_SYSTEM_MOVDQA_XMM_MEMORY: p.kind = XMM_LOAD; p.aligned = 1; break;
    case SKR_X64_SYSTEM_MOVUPS_XMM_MEMORY:
    case SKR_X64_SYSTEM_MOVDQU_XMM_MEMORY: p.kind = XMM_LOAD; break;
    case SKR_X64_SYSTEM_MOVD_XMM_MEMORY: p.kind = XMM_LOAD; p.bytes = 4; break;
    case SKR_X64_SYSTEM_MOVQ_XMM_MEMORY: p.kind = XMM_LOAD; p.bytes = 8; break;
    case SKR_X64_SYSTEM_MOVAPS_XMM_STORE: p.kind = XMM_STORE; p.aligned = 1; break;
    case SKR_X64_SYSTEM_MOVUPS_XMM_STORE: p.kind = XMM_STORE; break;
    case SKR_X64_SYSTEM_MOVQ_XMM_STORE: p.kind = XMM_STORE; p.bytes = 8; break;
    case SKR_X64_SYSTEM_SSE_MOVE_REGISTER:
        p.kind = XMM_REGISTERS;
        p.operation = in->width == 4 ? USIR_XMM_MOVE_LOW32
                    : in->width == 8 ? USIR_XMM_MOVE_LOW64 : USIR_XMM_MOVE;
        break;
    case SKR_X64_SYSTEM_MOVDQA_REGISTER: p.kind = XMM_REGISTERS; p.operation = USIR_XMM_MOVE; break;
    case SKR_X64_SYSTEM_MOVQ_XMM_REGISTER: p.kind = XMM_REGISTERS; p.operation = USIR_XMM_MOVQ; break;
    case SKR_X64_SYSTEM_PXOR_REGISTER: p.kind = XMM_REGISTERS; p.operation = USIR_XMM_XOR; break;
    case SKR_X64_SYSTEM_POR_REGISTER: p.kind = XMM_REGISTERS; p.operation = USIR_XMM_OR; break;
    case SKR_X64_SYSTEM_PAND_REGISTER: p.kind = XMM_REGISTERS; p.operation = USIR_XMM_AND; break;
    case SKR_X64_SYSTEM_PUNPCKLQDQ_REGISTER:
        p.kind = XMM_REGISTERS; p.operation = USIR_XMM_UNPACK_LOW64; break;
    /* PMOVMSKB, MOVMSKPS, MOVMSKPD: how string functions read a comparison. */
    case SKR_X64_SYSTEM_PMOVMSKB_REGISTER:
        p.kind = XMM_MASK; p.operation = in->width ? in->width : 1; break;
    case SKR_X64_SYSTEM_MOVD_GPR_XMM:
    case SKR_X64_SYSTEM_MOVQ_GPR_XMM:
        p.kind = XMM_TO_GPR; p.bytes = in->opcode == SKR_X64_SYSTEM_MOVQ_GPR_XMM ? 8 : 4; break;
    case SKR_X64_SYSTEM_MOVD_XMM_REGISTER:
    case SKR_X64_SYSTEM_MOVQ_XMM_GPR:
        p.kind = XMM_FROM_GPR; p.bytes = in->opcode == SKR_X64_SYSTEM_MOVQ_XMM_GPR ? 8 : 4; break;
#ifdef SKR_X64_XMM_FLOAT_BLOCKS
    case SKR_X64_SYSTEM_SSE_FLOAT_REGISTER:
    case SKR_X64_SYSTEM_SSE_FLOAT_MEMORY:
    case SKR_X64_SYSTEM_SSE_CONVERT_REGISTER:
    case SKR_X64_SYSTEM_SSE_CONVERT_MEMORY:
        float_plan(in, &p);
        break;
#endif
    default: vector_plan(in, &p); break;
    }
    if ((p.kind == XMM_LOAD || p.kind == XMM_STORE ||
         (p.kind == XMM_REGISTERS && p.from_memory)) &&
        (in->address32 || in->address.address32 ||
         (p.bytes != 4 && p.bytes != 8 && p.bytes != 16)))
        p.kind = XMM_NONE;
    return p;
}

int skr_x64_xmm_liftable(const SkrX64SystemInstruction *instruction) {
    return xmm_plan(instruction).kind != XMM_NONE;
}

static UsirValue xmm_address(UsirProgram *program, const SkrX64SystemInstruction *in) {
    UsirValue address = emit_effective_address(program, &in->address, 64);
    const int fs = in->source_segment == SKR_X64_ADDRESS_FS ||
                   in->address.segment == SKR_X64_ADDRESS_FS;
    const int gs = !fs && (in->source_segment == SKR_X64_ADDRESS_GS ||
                           in->address.segment == SKR_X64_ADDRESS_GS);
    if (address && (fs || gs)) {
        UsirValue base = usir_emit_value(program, USIR_OP_SEGMENT_BASE, usir_type_integer(64),
                                         NULL, 0, 0, (uint32_t)gs);
        address = base ? binary(program, USIR_OP_IADD, 64, address, base) : 0;
    }
    return address;
}

/* The memory operand of the next operation, into UsirMachine.xmm_scratch. */
static int lift_scratch(UsirProgram *program, const SkrX64SystemInstruction *in,
                        unsigned bytes, int aligned, uint64_t site_pc, uint32_t site_index) {
    UsirValue address = xmm_address(program, in);
    if (!address || usir_emit_effect(program, USIR_OP_XMM_LOAD, &address, 1, site_pc,
                                     site_index | USIR_XMM_LOAD_SCRATCH) != USIR_STATUS_OK)
        return 0;
    program->instructions[program->instruction_count - 1].reserved =
        (uint8_t)(USIR_XMM(0, bytes) | (aligned ? USIR_XMM_ALIGNED : 0));
    return 1;
}

#ifdef SKR_X64_XMM_FLOAT_BLOCKS
static int lift_float(UsirProgram *program, const SkrX64SystemInstruction *in, const XmmPlan *p,
                      uint64_t site_pc, uint32_t site_index) {
    unsigned flags = p->flags;
    /* MXCSR cannot change inside a block: the first operation checks it. */
    int checked = 0;
    for (size_t i = 0; i < program->instruction_count && !checked; ++i)
        checked = program->instructions[i].opcode == USIR_OP_XMM_FLOAT ||
                  program->instructions[i].opcode == USIR_OP_XMM_FLOAT_VALUE;
    if (!checked) flags |= USIR_FLOAT_CHECK_MXCSR;

    UsirValue source = 0;
    const UsirType integer = usir_type_integer(p->bytes * 8);
    if (p->from_memory && (flags & USIR_FLOAT_PACKED)) {
        if (!lift_scratch(program, in, 16, 1, site_pc, site_index)) return 0;
        flags |= USIR_FLOAT_SCRATCH;
    } else if (p->from_memory) {
        UsirValue address = xmm_address(program, in);
        if (!address) return 0;
        source = usir_emit_value(program, USIR_OP_GUEST_LOAD, integer, &address, 1, site_pc,
                                 site_index);
        if (!source) return 0;
    } else if (p->integer_register) {
        source = read_move_register(program, p->bytes * 8, (unsigned)(in->immediate & 15u), 0);
        if (!source) return 0;
    }
    if (source) flags |= USIR_FLOAT_VALUE;

    const unsigned kind = p->operation;
    const int value = kind == USIR_FLOAT_COMPARE || kind == USIR_FLOAT_TO_INT ||
                      kind == USIR_FLOAT_TRUNCATE;
    const unsigned destination = kind == USIR_FLOAT_TO_INT || kind == USIR_FLOAT_TRUNCATE
                                     ? 0 : p->reg;
    const uint32_t auxiliary =
        site_index | USIR_FLOAT(destination, source || p->from_memory
                                                 ? 0 : (unsigned)(in->immediate & 15u), kind);
    const unsigned width = kind == USIR_FLOAT_COMPARE ? 32 : p->flags & USIR_FLOAT_WIDE ? 64 : 32;
    UsirValue result = 0;
    if (value) {
        result = usir_emit_value(program, USIR_OP_XMM_FLOAT_VALUE, usir_type_integer(width),
                                 &source, source ? 1u : 0u, site_pc, auxiliary);
        if (!result) return 0;
    } else if (usir_emit_effect(program, USIR_OP_XMM_FLOAT, &source, source ? 1u : 0u, site_pc,
                                auxiliary) != USIR_STATUS_OK)
        return 0;
    program->instructions[program->instruction_count - 1].reserved = (uint8_t)flags;

    if (kind == USIR_FLOAT_TO_INT || kind == USIR_FLOAT_TRUNCATE)
        return write_move_register(program, width, p->reg, 0, result);
    if (kind != USIR_FLOAT_COMPARE) return 1;
    const UsirType bit = usir_type_integer(1);
    UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, bit, &result, 1, 0, 0);
    UsirValue zero = usir_emit_value(program, USIR_OP_EXTRACT_BIT, bit, &result, 1, 6, 0);
    UsirValue clear = constant(program, 1, 0);
    return set_flag(program, USIR_FLAG_CARRY, carry) && set_flag(program, USIR_FLAG_ZERO, zero) &&
           set_flag(program, USIR_FLAG_PARITY, clear) &&
           set_flag(program, USIR_FLAG_AUXILIARY, clear) &&
           set_flag(program, USIR_FLAG_SIGN, clear) && set_flag(program, USIR_FLAG_OVERFLOW, clear);
}
#endif

static int lift_xmm(UsirProgram *program, const SkrX64SystemInstruction *in,
                    uint64_t site_pc, uint32_t site_index, uint32_t position) {
    const XmmPlan p = xmm_plan(in);
    if (p.kind == XMM_REGISTERS) {
        unsigned source = p.source;
        if (p.from_memory) {
            if (!lift_scratch(program, in, p.bytes, p.aligned, site_pc, site_index)) return 0;
            source = USIR_XMM_SCRATCH;
        }
        return usir_emit_effect(program, USIR_OP_XMM_OP, NULL, 0, 0,
                                p.reg | source << 8 | p.operation << 16 |
                                    p.immediate << 24) == USIR_STATUS_OK;
    }
    if (p.kind == XMM_MASK) {
        UsirValue value = usir_emit_value(program, USIR_OP_XMM_GET, usir_type_integer(32), NULL, 0,
                                          0, p.source | USIR_XMM_GET_MASK(p.operation));
        return value && write_move_register(program, 32, p.reg, 0, value);
    }
    if (p.kind == XMM_TO_GPR) {
        UsirValue value = usir_emit_value(program, USIR_OP_XMM_GET,
                                          usir_type_integer(p.bytes * 8), NULL, 0, 0, p.reg);
        return value && write_move_register(program, p.bytes * 8,
                                            (unsigned)(in->immediate & 15u), 0, value);
    }
    if (p.kind == XMM_FROM_GPR) {
        UsirValue value = read_move_register(program, p.bytes * 8,
                                             (unsigned)(in->immediate & 15u), 0);
        return value && usir_emit_effect(program, USIR_OP_XMM_SET, &value, 1, 0, p.reg) ==
                            USIR_STATUS_OK;
    }
#ifdef SKR_X64_XMM_FLOAT_BLOCKS
    if (p.kind == XMM_FLOAT)
        return lift_float(program, in, &p, site_pc, site_index);
#endif
    UsirValue address = xmm_address(program, in);
    const int store = p.kind == XMM_STORE;
    if (!address ||
        usir_emit_effect(program, store ? USIR_OP_XMM_STORE : USIR_OP_XMM_LOAD, &address, 1,
                         site_pc, site_index | (store ? position << 16 : 0)) != USIR_STATUS_OK)
        return 0;
    program->instructions[program->instruction_count - 1].reserved =
        (uint8_t)(USIR_XMM(p.reg, p.bytes) | (p.aligned ? USIR_XMM_ALIGNED : 0) |
                  (p.high ? USIR_XMM_HIGH : 0));
    return 1;
}

/* One-operand MUL, IMUL, DIV and IDIV of 32 and 64 bits. The 8- and 16-bit
 * forms write parts of registers and are rare: the interpreter keeps them. */
static int multiply_divide_liftable(const SkrX64SystemInstruction *in, int opens_block) {
    if (in->opcode == SKR_X64_SYSTEM_MULTIPLY) return in->width >= 4;
    /* A division that the block cannot do leaves before itself, so the block it
     * leaves for starts there and must go to the interpreter. */
    return in->opcode == SKR_X64_SYSTEM_DIVIDE && in->width >= 4 && !opens_block;
}

static UsirValue extend_to_qword(UsirProgram *program, int is_signed, UsirValue value) {
    return value ? usir_emit_value(program, is_signed ? USIR_OP_SIGN_EXTEND : USIR_OP_ZERO_EXTEND,
                                   usir_type_integer(64), &value, 1, 0, 0)
                 : 0;
}

static UsirValue negated(UsirProgram *program, UsirValue flag) {
    return flag ? binary(program, USIR_OP_IXOR, 1, flag, constant(program, 1, 1)) : 0;
}

/* The low 32 bits of a qword, zero-extended: a 32-bit register write. */
static UsirValue low_dword(UsirProgram *program, UsirValue value) {
    return binary(program, USIR_OP_IAND, 64, value, constant(program, 64, UINT32_MAX));
}

static int lift_multiply_divide(UsirProgram *program, const SkrX64SystemInstruction *in,
                                uint64_t site_pc, uint32_t site_index) {
    const unsigned width = in->width * 8u;
    const int is_signed = in->signed_operand != 0;
    UsirValue operand;
    if (in->address.width) {
        const UsirValue address = xmm_address(program, in);
        operand = address ? usir_emit_value(program, USIR_OP_GUEST_LOAD, usir_type_integer(width),
                                            &address, 1, site_pc, site_index)
                          : 0;
    } else {
        operand = read_move_register(program, width, in->register_index & 15u, 0);
    }
    const UsirValue rax = read_move_register(program, width, 0, 0);
    if (!operand || !rax) return 0;

    if (in->opcode == SKR_X64_SYSTEM_MULTIPLY) {
        UsirValue low, high, overflow;
        if (width == 64) {
            low = binary(program, USIR_OP_IMUL, 64, rax, operand);
            high = binary(program, is_signed ? USIR_OP_SMULH : USIR_OP_UMULH, 64, rax, operand);
            if (!low || !high) return 0;
            overflow = negated(program, binary(program, USIR_OP_ICMP_EQ, 1, high,
                is_signed ? binary(program, USIR_OP_ASHR, 64, low, constant(program, 64, 63))
                          : constant(program, 64, 0)));
        } else {
            const UsirValue product = binary(program, USIR_OP_IMUL, 64,
                extend_to_qword(program, is_signed, rax),
                extend_to_qword(program, is_signed, operand));
            if (!product) return 0;
            low = low_dword(program, product);
            high = binary(program, USIR_OP_LSHR, 64, product, constant(program, 64, 32));
            overflow = negated(program, binary(program, USIR_OP_ICMP_EQ, 1,
                is_signed ? product : high,
                is_signed ? binary(program, USIR_OP_ASHR, 64,
                                   binary(program, USIR_OP_SHL, 64, product,
                                          constant(program, 64, 32)),
                                   constant(program, 64, 32))
                          : constant(program, 64, 0)));
        }
        if (!low || !high || !overflow ||
            !set_register(program, 0, low) || !set_register(program, 2, high) ||
            !set_flag(program, USIR_FLAG_CARRY, overflow) ||
            !set_flag(program, USIR_FLAG_OVERFLOW, overflow))
            return 0;
    } else {
        const UsirValue rdx = read_move_register(program, width, 2, 0);
        if (!rdx) return 0;
        UsirValue dividend, divisor, quotient, remainder, leave;
        if (width == 64) {
            /* Only a dividend that fits in 64 bits: CQO or a cleared RDX. */
            dividend = rax;
            divisor = operand;
            UsirValue fits = binary(program, USIR_OP_ICMP_EQ, 1, rdx,
                is_signed ? binary(program, USIR_OP_ASHR, 64, rax, constant(program, 64, 63))
                          : constant(program, 64, 0));
            fits = binary(program, USIR_OP_IAND, 1, fits, negated(program,
                binary(program, USIR_OP_ICMP_EQ, 1, divisor, constant(program, 64, 0))));
            if (is_signed) /* INT64_MIN / -1 */
                fits = binary(program, USIR_OP_IAND, 1, fits, negated(program,
                    binary(program, USIR_OP_IAND, 1,
                        binary(program, USIR_OP_ICMP_EQ, 1, rax,
                               constant(program, 64, UINT64_C(1) << 63)),
                        binary(program, USIR_OP_ICMP_EQ, 1, divisor,
                               constant(program, 64, UINT64_MAX)))));
            leave = negated(program, fits);
        } else {
            dividend = binary(program, USIR_OP_IOR, 64,
                binary(program, USIR_OP_SHL, 64, extend_to_qword(program, 0, rdx),
                       constant(program, 64, 32)),
                extend_to_qword(program, 0, rax));
            divisor = extend_to_qword(program, is_signed, operand);
            const UsirValue zero = divisor ? binary(program, USIR_OP_ICMP_EQ, 1, divisor,
                                                    constant(program, 64, 0))
                                           : 0;
            if (is_signed) {
                /* The quotient has to survive truncation to 32 bits. */
                const UsirValue q = binary(program, USIR_OP_SDIV, 64, dividend, divisor);
                const UsirValue back = binary(program, USIR_OP_ASHR, 64,
                    binary(program, USIR_OP_SHL, 64, q, constant(program, 64, 32)),
                    constant(program, 64, 32));
                leave = binary(program, USIR_OP_IOR, 1, zero,
                    negated(program, binary(program, USIR_OP_ICMP_EQ, 1, q, back)));
            } else {
                /* EDX < divisor, which a zero divisor also fails. */
                leave = negated(program, binary(program, USIR_OP_ICMP_ULT, 1,
                                                extend_to_qword(program, 0, rdx), divisor));
            }
        }
        if (!dividend || !divisor || !leave ||
            usir_emit_effect(program, USIR_OP_SIDE_EXIT_IF, &leave, 1, site_pc,
                             site_index | USIR_SIDE_EXIT_REPEATS) != USIR_STATUS_OK)
            return 0;
        quotient = binary(program, is_signed ? USIR_OP_SDIV : USIR_OP_UDIV, 64, dividend, divisor);
        remainder = binary(program, USIR_OP_ISUB, 64, dividend,
                           binary(program, USIR_OP_IMUL, 64, quotient, divisor));
        if (width == 32) {
            quotient = low_dword(program, quotient);
            remainder = low_dword(program, remainder);
        }
        if (!quotient || !remainder || !set_register(program, 0, quotient) ||
            !set_register(program, 2, remainder) ||
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_CARRY) !=
                USIR_STATUS_OK ||
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, USIR_FLAG_OVERFLOW) !=
                USIR_STATUS_OK)
            return 0;
    }
    static const UsirFlag undefined[] = {
        USIR_FLAG_SIGN, USIR_FLAG_ZERO, USIR_FLAG_AUXILIARY, USIR_FLAG_PARITY
    };
    for (size_t i = 0; i < sizeof undefined / sizeof undefined[0]; ++i)
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, undefined[i]) !=
            USIR_STATUS_OK)
            return 0;
    return 1;
}
#endif

/* site_index nonzero selects USIR_OP_GUEST_LOAD for a candidate. */
static int lift_memory(UsirProgram *program, const DecodedInstruction *instruction,
                       uint64_t site_pc, uint32_t site_index, uint32_t position) {
    const SkrX64MemoryAccess *access = &instruction->memory_access;
    const unsigned width = instruction->width;
    /* The dispatcher projects a checked FS/GS or bit-string operand to offset zero. */
    /* A guest access computes its own linear address, segment base included. */
    const int linear = !access->is_bit_string &&
                       (access->segment == SKR_X64_ADDRESS_FLAT || site_index);
    UsirValue address = linear ? emit_effective_address(program, access, 64)
                               : constant(program, 64, 0);
    if (access->address32 && linear)
        address = binary(program, USIR_OP_IAND, 64, address, constant(program, 64, UINT32_MAX));
    if (address && linear && access->segment != SKR_X64_ADDRESS_FLAT) {
        UsirValue base = usir_emit_value(program, USIR_OP_SEGMENT_BASE, usir_type_integer(64),
                                         NULL, 0, 0, access->segment == SKR_X64_ADDRESS_GS);
        address = base ? binary(program, USIR_OP_IADD, 64, address, base) : 0;
    }
    if (!address) return 0;
    UsirValue prior = 0;
    if (!access->is_store || access->is_read_modify_write) {
        prior = usir_emit_value(
            program, site_index ? USIR_OP_GUEST_LOAD : USIR_OP_LOAD,
            usir_type_integer(access->width * 8u), &address, 1,
            site_index ? site_pc : 0,
            site_index && access->is_read_modify_write
                ? site_index | position << 16 | USIR_GUEST_LOAD_WRITE : site_index);
        if (instruction->memory_bit_scan)
            return prior && lift_bit_scan(program, instruction, prior);
        if (instruction->compare_exchange)
            return lift_compare_exchange(program, address, prior, width, instruction->source,
                                         instruction->source_shift, site_pc,
                                         site_index ? site_index | position << 16 : 0);
        if (instruction->compare_exchange_pair)
            return lift_compare_exchange_pair(program, address, prior);
        if (access->is_bit_string || instruction->memory_bit_immediate)
            return lift_bit_test(program, address, prior, instruction, site_pc,
                                 site_index ? site_index | position << 16 : 0);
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
    if (instruction->memory_shift)
        value = shift_value(program, instruction, prior);
    else if (instruction->memory_rotate)
        value = rotate_value(program, instruction, instruction->memory_rotate == 2u, prior);
    else if (instruction->memory_negate)
        value = constant(program, width, 0);
    else if (instruction->conditional_set)
        value = emit_setcc_value(program, instruction->condition);
    else if (instruction->alu_uses_immediate)
        value = constant(program, width, instruction->immediate & (UINT64_MAX >> (64 - width)));
    else if (access->is_immediate_store)
        value = constant(program, width, access->store_value);
    else
        value = read_move_register(program, width, instruction->source, instruction->source_shift);
    if (access->is_read_modify_write && !instruction->memory_shift && !instruction->memory_rotate &&
        (!instruction->exchange || instruction->operation == USIR_OP_IADD))
        value = emit_integer_alu(program, width, instruction->operation, instruction->integer_flags,
                                 instruction->memory_negate ? value : prior,
                                 instruction->memory_negate ? prior : value);
    UsirValue inputs[] = {address, value};
    /* A guest store: plain, or the second half of a read-modify-write. */
    const UsirStatus stored =
        !value ? USIR_STATUS_INVALID_PROGRAM
        : site_index
            ? usir_emit_effect(program, USIR_OP_GUEST_STORE, inputs, 2, site_pc,
                               site_index | position << 16)
            : usir_emit_effect(program, USIR_OP_STORE, inputs, 2, 0, 0);
    return value && stored == USIR_STATUS_OK &&
           (!instruction->exchange || write_move_register(program, width, instruction->source,
                                                          instruction->source_shift, prior));
}

static UsirValue read_flag(UsirProgram *program, UsirFlag flag) {
    return usir_emit_value(program, USIR_OP_GET_FLAG, usir_type_integer(1),
                           NULL, 0, 0, (uint32_t)flag);
}

static UsirValue branch_condition(UsirProgram *program, unsigned condition) {
    UsirValue value;
    UsirValue other;
    if (condition == 16u)
        return binary(program, USIR_OP_ICMP_EQ, 1, read_move_register(program, 64, 1, 0),
                      constant(program, 64, 0));
    if (condition > 16u) {
        /* LOOP decrements RCX without touching any flag. */
        const UsirValue count = binary(program, USIR_OP_ISUB, 64,
                                       read_move_register(program, 64, 1, 0), constant(program, 64, 1));
        if (!count || !set_register(program, 1, count)) return 0;
        value = binary(program, USIR_OP_IXOR, 1,
                       binary(program, USIR_OP_ICMP_EQ, 1, count, constant(program, 64, 0)),
                       constant(program, 1, 1));
        if (condition == 19u) return value;
        other = read_flag(program, USIR_FLAG_ZERO);
        if (condition == 17u)
            other = binary(program, USIR_OP_IXOR, 1, other, constant(program, 1, 1));
        return binary(program, USIR_OP_IAND, 1, value, other);
    }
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

static UsirValue multiply_register_overflow(UsirProgram *program, unsigned width,
                                            UsirValue left, UsirValue right, UsirValue product) {
    UsirValue full_or_high;
    UsirValue sign_extension;
    if (width == 16 || width == 32) {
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


static int lift_bit_scan(UsirProgram *program, const DecodedInstruction *instruction,
                         UsirValue memory_value) {
    const unsigned width = instruction->width;
    const int reverse = instruction->kind == X64_BIT_SCAN_REVERSE ||
                        instruction->memory_bit_scan_reverse;
    const unsigned dest = instruction->destination;
    const UsirType i64 = usir_type_integer(64);
    const UsirValue zero = constant(program, 64, 0);
    const UsirValue prior = read_register(program, 64, dest);
    if (!zero || !prior) return 0;
    UsirValue candidates = memory_value;
    if (!memory_value)
        candidates = instruction->source == dest ? prior : read_register(program, 64, instruction->source);
    else if (width < 64)
        candidates = usir_emit_value(program, USIR_OP_ZERO_EXTEND, i64, &memory_value, 1, 0, 0);
    if (!candidates) return 0;
    if (width < 64) {
        const UsirValue mask = constant(program, 64, UINT64_MAX >> (64 - width));
        if (!mask) return 0;
        candidates = binary(program, USIR_OP_IAND, 64, candidates, mask);
        if (!candidates) return 0;
    }
    const UsirValue source_zero = binary(program, USIR_OP_ICMP_EQ, 1, candidates, zero);
    if (!source_zero) return 0;
    /* A zero source takes the old destination below, whatever this gives. */
    UsirValue index = usir_emit_value(program, reverse ? USIR_OP_CLZ : USIR_OP_CTZ, i64,
                                      &candidates, 1, 0, 0);
    if (!index) return 0;
    if (reverse) {
        const UsirValue top = constant(program, 64, 63);
        if (!top) return 0;
        index = binary(program, USIR_OP_IXOR, 64, index, top);
        if (!index) return 0;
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
        const UsirValue mask = constant(program, 64, ~UINT64_C(0xffff));
        if (!mask) return 0;
        const UsirValue upper = binary(program, USIR_OP_IAND, 64, prior, mask);
        if (!upper) return 0;
        index = binary(program, USIR_OP_IOR, 64, upper, index);
        if (!index) return 0;
    }
    /* On zero input, keep the full destination as our deterministic undefined value. */
    const UsirValue result_choice[] = {source_zero, prior, index};
    const UsirValue result = usir_emit_value(program, USIR_OP_SELECT, i64, result_choice, 3, 0, 0);
    return set_register(program, dest, result);
}

static UsirValue shift_overflow_at_one(UsirProgram *program, const DecodedInstruction *instruction,
                                       UsirValue old, UsirValue shifted, UsirValue carry) {
    if (instruction->operation == USIR_OP_ASHR) return constant(program, 1, 0);
    const int left = instruction->operation == USIR_OP_SHL;
    UsirValue sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                     left ? &shifted : &old, 1, instruction->width - 1, 0);
    if (left) return binary(program, USIR_OP_IXOR, 1, sign, carry);
    if (!instruction->double_shift) return sign;
    const UsirValue new_sign = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                               &shifted, 1, instruction->width - 1, 0);
    return binary(program, USIR_OP_IXOR, 1, sign, new_sign);
}

/* Only the word forms can have an effective count greater than the
 * destination width. In that case SHLD/SHRD leave both the data and
 * arithmetic flags undefined. Choose the source as deterministic data. */
static int undefined_double_shift_flags(UsirProgram *program, UsirValue predicate) {
    static const UsirFlag flags[] = {
        USIR_FLAG_CARRY, USIR_FLAG_OVERFLOW, USIR_FLAG_ZERO,
        USIR_FLAG_PARITY, USIR_FLAG_SIGN, USIR_FLAG_AUXILIARY
    };
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; ++i) {
        const UsirStatus status = predicate ?
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &predicate, 1, 0, flags[i]) :
            usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0, flags[i]);
        if (status != USIR_STATUS_OK) return 0;
    }
    return 1;
}

/* Intel SDM vol. 2, SAL/SAR/SHL/SHR. Mask CL to five or six bits,
 * even for byte and word operations. USIR, in contrast, requires every
 * shift distance to be strictly below the operand width, also in the
 * unused arm of a SELECT. */
static UsirValue shift_cl(UsirProgram *program, const DecodedInstruction *instruction,
                          UsirValue old) {
    const unsigned width = instruction->width;
    const int left = instruction->operation == USIR_OP_SHL;
    const int arithmetic = instruction->operation == USIR_OP_ASHR;
    const UsirType type = usir_type_integer(width);
    const UsirValue zero = constant(program, width, 0);
    const UsirValue one = constant(program, width, 1);
    const UsirValue last = constant(program, width, width - 1);
    const UsirValue mask = width < 32 ? constant(program, width, 31) : last;
    const UsirValue count = binary(program, USIR_OP_IAND, width,
                                   read_move_register(program, width, 1, 0), mask);
    const UsirValue nonzero = binary(program, USIR_OP_ICMP_ULT, 1, zero, count);
    const UsirValue single = binary(program, USIR_OP_ICMP_EQ, 1, count, one);
    const UsirValue multiple = binary(program, USIR_OP_ICMP_ULT, 1, one, count);
    const UsirValue distance = width < 32 ? binary(program, USIR_OP_IAND, width, count, last) : count;
    UsirValue shifted = binary(program, instruction->operation, width, old, distance);
    UsirValue other = 0;
    if (instruction->double_shift) {
        other = read_move_register(program, width, instruction->source, 0);
        const UsirValue reverse = binary(program, USIR_OP_IAND, width, last,
                                         binary(program, USIR_OP_ISUB, width, zero, count));
        const UsirValue bits = binary(program, left ? USIR_OP_LSHR : USIR_OP_SHL,
                                      width, other, reverse);
        const UsirValue merge[] = {nonzero, bits, zero};
        shifted = binary(program, USIR_OP_IOR, width, shifted,
                         usir_emit_value(program, USIR_OP_SELECT, type, merge, 3, 0, 0));
    }
    const UsirValue displacement = binary(program, USIR_OP_ISUB, width,
                                          left ? zero : count, left ? count : one);
    UsirValue carry_distance = binary(program, USIR_OP_IAND, width, displacement, last);
    UsirValue large = 0;
    if (width < 32) {
        large = binary(program, USIR_OP_ICMP_ULT, 1, last, count);
        const UsirValue fill = arithmetic ? binary(program, USIR_OP_ASHR, width, old, last) : other ? other : zero;
        const UsirValue select_value[] = {large, fill, shifted};
        shifted = usir_emit_value(program, USIR_OP_SELECT, type, select_value, 3, 0, 0);
        if (arithmetic) {
            /* Repeated SAR keeps shifting out the original sign bit. */
            const UsirValue select_distance[] = {large, last, carry_distance};
            carry_distance = usir_emit_value(program, USIR_OP_SELECT, type, select_distance, 3, 0, 0);
        }
    }
    if (!nonzero || !single || !multiple || !shifted || !carry_distance ||
        !set_common_flags(program, width, shifted, nonzero)) return 0;
    const UsirValue source = binary(program, USIR_OP_LSHR, width, old, carry_distance);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1),
                                           &source, 1, 0, 0);
    const UsirValue overflow = shift_overflow_at_one(program, instruction, old, shifted, carry);
    if (!set_flag_when(program, nonzero, USIR_FLAG_CARRY, carry) ||
        (large && !arithmetic && !instruction->double_shift &&
         usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &large, 1,
                          0, USIR_FLAG_CARRY) != USIR_STATUS_OK) ||
        !set_flag_when(program, single, USIR_FLAG_OVERFLOW, overflow) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &multiple, 1,
                         0, USIR_FLAG_OVERFLOW) != USIR_STATUS_OK ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &nonzero, 1,
                         0, USIR_FLAG_AUXILIARY) != USIR_STATUS_OK) return 0;
    if (width == 16 && instruction->double_shift) {
        const UsirValue invalid = binary(program, USIR_OP_ICMP_ULT, 1, constant(program, width, width), count);
        if (!invalid || !undefined_double_shift_flags(program, invalid)) return 0;
    }
    return shifted;
}

static UsirValue shift_value(UsirProgram *program, const DecodedInstruction *instruction,
                             UsirValue prior) {
    if (!prior) return 0;
    if (instruction->shift_from_cl) return shift_cl(program, instruction, prior);
    const unsigned count = (unsigned)instruction->immediate;
    if (!count) return prior;
    const unsigned width = instruction->width;
    const int left = instruction->operation == USIR_OP_SHL;
    const int logical_fill = count >= width && instruction->operation != USIR_OP_ASHR &&
                             !instruction->double_shift;
    const unsigned distance = count < width ? count : width - 1;
    UsirValue value;
    if (instruction->double_shift && count >= width) {
        if (count > width && !undefined_double_shift_flags(program, 0)) return 0;
        value = read_move_register(program, width, instruction->source, 0);
        if (count > width) return value;
    } else if (logical_fill) {
        value = constant(program, width, 0);
    } else {
        value = binary(program, instruction->operation, width, prior, constant(program, width, distance));
        if (instruction->double_shift) {
            const UsirValue other = read_move_register(program, width, instruction->source, 0);
            const UsirValue bits = binary(program, left ? USIR_OP_LSHR : USIR_OP_SHL,
                                          width, other, constant(program, width, width - count));
            value = binary(program, USIR_OP_IOR, width, value, bits);
        }
    }
    if (!value || !set_common_flags(program, width, value, 0) ||
        usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                         USIR_FLAG_AUXILIARY) != USIR_STATUS_OK) return 0;
    UsirValue carry = 0;
    if (logical_fill) {
        if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                             USIR_FLAG_CARRY) != USIR_STATUS_OK) return 0;
    } else {
        const unsigned index = left ? width - count : count >= width ? width - 1 : count - 1;
        carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, usir_type_integer(1), &prior, 1, index, 0);
        if (!set_flag(program, USIR_FLAG_CARRY, carry)) return 0;
    }
    if (count == 1) {
        const UsirValue overflow = shift_overflow_at_one(program, instruction, prior, value, carry);
        if (!set_flag(program, USIR_FLAG_OVERFLOW, overflow)) return 0;
    } else if (usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG, NULL, 0, 0,
                                USIR_FLAG_OVERFLOW) != USIR_STATUS_OK) return 0;
    return value;
}

static int lift_shift(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned dest = instruction->destination, shift = instruction->destination_shift;
    const UsirValue prior = read_move_register(program, width, dest, shift);
    const UsirValue value = shift_value(program, instruction, prior);
    return value && write_move_register(program, width, dest, shift, value);
}
static int set_flag_when(UsirProgram *program, UsirValue condition, UsirFlag flag, UsirValue value);

/* RCL/RCR rotate the operand together with CF (width + 1 bits). Every shift
 * amount stays below the operand width: USIR faults on larger amounts. */
static UsirValue rotate_carry_value(UsirProgram *program, const DecodedInstruction *instruction,
                                    int rightward, UsirValue old) {
    const unsigned width = instruction->width;
    const UsirType i1 = usir_type_integer(1), type = usir_type_integer(width);
    const unsigned count_bits = width == 64 ? 63u : 31u;
#define K(x) constant(program, width, (x))
#define OP(o, a, b) binary(program, (o), width, (a), (b))
#define PICK(c, a, b) usir_emit_value(program, USIR_OP_SELECT, type, (UsirValue[]){(c), (a), (b)}, 3, 0, 0)
    UsirValue count;
    if (instruction->shift_from_cl) {
        const UsirValue cl = read_move_register(program, width, 1, 0);
        count = OP(USIR_OP_IAND, cl, K(count_bits));
    } else {
        count = K(instruction->immediate & count_bits);
    }
    /* Byte and word counts wrap modulo width + 1. */
    UsirValue distance = count;
    if (width < 32) {
        for (unsigned multiple = width == 8 ? 3u : 1u; multiple; --multiple) {
            const UsirValue step = K(multiple * (width + 1u));
            const UsirValue below = binary(program, USIR_OP_ICMP_ULT, 1, distance, step);
            distance = PICK(below, distance, OP(USIR_OP_ISUB, distance, step));
        }
    }
    const UsirValue carry_flag = usir_emit_value(program, USIR_OP_GET_FLAG, i1, NULL, 0, 0,
                                                 USIR_FLAG_CARRY);
    /* One-bit values cannot be zero-extended in USIR; select 1 or 0 instead. */
    const UsirValue carry_in = PICK(carry_flag, K(1), K(0));
    const UsirValue idle = binary(program, USIR_OP_ICMP_EQ, 1, distance, K(0));
    const UsirValue minus_one = OP(USIR_OP_IAND, OP(USIR_OP_ISUB, distance, K(1)), K(width - 1u));
    const UsirValue complement = OP(USIR_OP_IAND, OP(USIR_OP_ISUB, K(width), distance), K(width - 1u));
    const UsirOpcode toward = rightward ? USIR_OP_LSHR : USIR_OP_SHL;
    const UsirOpcode wrap = rightward ? USIR_OP_SHL : USIR_OP_LSHR;
    /* Each two-step shift makes a total amount of `width` produce zero. */
    const UsirValue near = OP(toward, OP(toward, old, minus_one), K(1));
    const UsirValue carried = OP(USIR_OP_SHL, carry_in, rightward ? complement : minus_one);
    const UsirValue far = OP(wrap, OP(wrap, old, complement), K(1));
    const UsirValue joined = OP(USIR_OP_IOR, OP(USIR_OP_IOR, near, carried), far);
    const UsirValue out = OP(USIR_OP_IAND,
                             OP(USIR_OP_LSHR, old, rightward ? minus_one : complement), K(1));
    const UsirValue value = PICK(idle, old, joined);
    const UsirValue carry_value = PICK(idle, carry_in, out);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &carry_value, 1, 0, 0);
    const UsirValue nonzero = binary(program, USIR_OP_ICMP_ULT, 1, K(0), count);
    const UsirValue single = binary(program, USIR_OP_ICMP_EQ, 1, count, K(1));
    const UsirValue multiple = binary(program, USIR_OP_ICMP_ULT, 1, K(1), count);
    const UsirValue top = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &value, 1, width - 1, 0);
    const UsirValue other = rightward
        ? usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &value, 1, width - 2, 0)
        : carry;
    const UsirValue overflow = binary(program, USIR_OP_IXOR, 1, top, other);
#undef PICK
#undef OP
#undef K
    return value && nonzero && single && multiple && carry && overflow &&
           set_flag_when(program, nonzero, USIR_FLAG_CARRY, carry) &&
           set_flag_when(program, single, USIR_FLAG_OVERFLOW, overflow) &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &multiple, 1,
                            0, USIR_FLAG_OVERFLOW) == USIR_STATUS_OK ? value : 0;
}

static UsirValue rotate_value(UsirProgram *program, const DecodedInstruction *instruction,
                              int rightward, UsirValue old) {
    const unsigned width = instruction->width;
    if (instruction->through_carry)
        return rotate_carry_value(program, instruction, rightward, old);
    const UsirType i1 = usir_type_integer(1);
    const UsirValue zero = constant(program, width, 0);
    const UsirValue one = constant(program, width, 1);
    const UsirValue mask = constant(program, width, width - 1);
    /* The count is masked to 5 bits (6 for qwords) before the flag rules, and the
     * data moves by that count modulo the operand width. Read CL before any write. */
    const unsigned count_bits = width == 64 ? 63u : 31u;
    const UsirValue count = instruction->shift_from_cl
        ? binary(program, USIR_OP_IAND, width, read_move_register(program, width, 1, 0),
                 constant(program, width, count_bits))
        : constant(program, width, instruction->immediate & count_bits);
    const UsirValue distance = binary(program, USIR_OP_IAND, width, count, mask);
    /* Both shifts must be in range even when distance is zero. */
    const UsirValue reverse = binary(program, USIR_OP_IAND, width,
                                     binary(program, USIR_OP_ISUB, width, zero, distance), mask);
    const UsirValue left = binary(program, USIR_OP_SHL, width, old, rightward ? reverse : distance);
    const UsirValue right = binary(program, USIR_OP_LSHR, width, old, rightward ? distance : reverse);
    const UsirValue value = binary(program, USIR_OP_IOR, width, left, right);
    const UsirValue nonzero = binary(program, USIR_OP_ICMP_ULT, 1, zero, count);
    const UsirValue single = binary(program, USIR_OP_ICMP_EQ, 1, count, one);
    const UsirValue multiple = binary(program, USIR_OP_ICMP_ULT, 1, one, count);
    const UsirValue carry = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &value, 1,
                                           rightward ? width - 1 : 0, 0);
    /* At count one, ROR compares the top two result bits, ROL the two ends. */
    const UsirValue other = usir_emit_value(program, USIR_OP_EXTRACT_BIT, i1, &value, 1,
                                           rightward ? width - 2 : width - 1, 0);
    const UsirValue overflow = binary(program, USIR_OP_IXOR, 1, other, carry);
    return value && nonzero && single && multiple && carry && overflow &&
           set_flag_when(program, nonzero, USIR_FLAG_CARRY, carry) &&
           set_flag_when(program, single, USIR_FLAG_OVERFLOW, overflow) &&
           usir_emit_effect(program, USIR_OP_UNDEFINE_FLAG_IF, &multiple, 1,
                            0, USIR_FLAG_OVERFLOW) == USIR_STATUS_OK ? value : 0;
}

static int lift_rotate_cl(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const unsigned dest = instruction->destination, shift = instruction->destination_shift;
    const UsirValue old = read_move_register(program, width, dest, shift);
    const UsirValue value = rotate_value(program, instruction,
                                         instruction->kind == X64_ROTATE_RIGHT, old);
    return value && write_move_register(program, width, dest, shift, value);
}

static int lift_rotate_immediate(UsirProgram *program, const DecodedInstruction *instruction) {
    const unsigned width = instruction->width;
    const int rightward = instruction->kind == X64_ROTATE_RIGHT;
    const unsigned value_width = width == 16 ? 64 : width;
    const unsigned dest = instruction->destination;
    const unsigned count = (unsigned)instruction->immediate;
    const UsirValue old = read_move_register(program, value_width, dest, instruction->destination_shift);
    if (!old) return 0;
    if (!count) return width != 32 || set_register(program, dest, old);

    /* A full byte or word rotation retains the operand and still updates CF. */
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
    return write_move_register(program, value_width, dest, instruction->destination_shift, value);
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
    case X64_EXCHANGE_REGISTER: {
        const unsigned width = instruction->width;
        const UsirValue old = read_move_register(program, width, instruction->destination,
                                                instruction->destination_shift);
        UsirValue value = read_move_register(program, width, instruction->source,
                                             instruction->source_shift);
        if (instruction->operation == USIR_OP_IADD)
            value = emit_integer_alu(program, width, USIR_OP_IADD, X64_FLAGS_ALU, old, value);
        /* Both inputs precede either write. For XADD r,r the sum wins. */
        return old && value &&
               write_move_register(program, width, instruction->source, instruction->source_shift, old) &&
               write_move_register(program, width, instruction->destination, instruction->destination_shift, value);
    }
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
    case X64_LEA: {
        /* EA32 wraps before a 64-bit destination is zero-extended. A word
         * destination needs only the low 16 bits of the sum and preserves
         * every other destination bit. LEA never dereferences that sum. */
        const unsigned width = instruction->memory_access.address32 && instruction->width == 64
                                   ? 32 : instruction->width;
        UsirValue address = emit_effective_address(program, &instruction->memory_access, width);
        if (address && width != instruction->width)
            address = usir_emit_value(program, USIR_OP_ZERO_EXTEND,
                usir_type_integer(instruction->width), &address, 1, 0, 0);
        return write_move_register(program, instruction->width, instruction->destination, 0, address);
    }
    case X64_ALU_REGISTER:
    case X64_ALU_IMMEDIATE:
    case X64_NEGATE:
        return lift_alu(program, instruction);
    case X64_MULTIPLY_IMMEDIATE:
    case X64_MULTIPLY_REGISTER:
        return lift_multiply(program, instruction,
                             read_move_register(program, instruction->width, instruction->source, 0));
    case X64_BIT_TEST_REGISTER:
    case X64_BIT_TEST_IMMEDIATE:
        return lift_bit_test(program, 0, 0, instruction, 0, 0);
    case X64_BIT_SCAN_FORWARD:
    case X64_BIT_SCAN_REVERSE:
        return lift_bit_scan(program, instruction, 0);
    case X64_BYTE_SWAP: {
        const unsigned width = instruction->width;
        const unsigned dest = instruction->destination;
        const uint64_t masks[] = {UINT64_C(0x00ff00ff00ff00ff),
                                  UINT64_C(0x0000ffff0000ffff),
                                  UINT64_C(0x00000000ffffffff)};
        UsirValue value = read_register(program, width, dest);
        for (unsigned stage = 0, distance = 8; distance < width; ++stage, distance *= 2) {
            const uint64_t width_mask = width == 32 ? UINT32_MAX : UINT64_MAX;
            const UsirValue mask = constant(program, width, masks[stage] & width_mask);
            const UsirValue count = constant(program, width, distance);
            const UsirValue low = binary(program, USIR_OP_IAND, width, value, mask);
            const UsirValue high = binary(program, USIR_OP_LSHR, width, value, count);
            value = binary(program, USIR_OP_IOR, width,
                           binary(program, USIR_OP_SHL, width, low, count),
                           binary(program, USIR_OP_IAND, width, high, mask));
        }
        return set_register(program, dest, value);
    }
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
    case X64_ROTATE_LEFT:
    case X64_ROTATE_RIGHT:
        return instruction->shift_from_cl || instruction->through_carry
                   ? lift_rotate_cl(program, instruction)
                                          : lift_rotate_immediate(program, instruction);
    case X64_CLEAR_CARRY:
        if (instruction->immediate == 2)
            return set_flag(program, USIR_FLAG_CARRY,
                            binary(program, USIR_OP_IXOR, 1, read_flag(program, USIR_FLAG_CARRY),
                                   constant(program, 1, 1)));
        return set_flag(program, USIR_FLAG_CARRY, constant(program, 1, instruction->immediate));
    case X64_COMPARE_EXCHANGE_REGISTER:
        return lift_compare_exchange_register(program, instruction);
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

#ifndef SKR_X64_SUPERBLOCK
#define SKR_X64_SUPERBLOCK 1
#endif
#if SKR_X64_SUPERBLOCK
enum { SUPERBLOCK_EXITS = 8 };
/* Whether a block may continue past a conditional branch into the instruction
 * at `position`: it must be one the block keeps, lie on the block's first page
 * (nothing is fetched further on behalf of a path that may never run), and not
 * be a transfer the system interpreter has to take. */
static int superblock_continues(const uint8_t *code, size_t code_size, size_t position,
                                uint64_t guest_pc) {
    if (position >= code_size) return 0;
    const uint64_t pc = guest_pc + (uint64_t)position;
    const size_t page_left = 4096 - (size_t)(pc & 0xfff);
    const size_t room = code_size - position < page_left ? code_size - position : page_left;
    if ((pc ^ guest_pc) >> 12) return 0;
    if (stack_access_length(code + position, room, pc)) return 1;
#ifdef SKR_X64_XMM_BLOCKS
    const SkrX64SystemInstruction vector = skr_x64_decode_system(code + position, room, pc);
    if (vector.length && skr_x64_xmm_liftable(&vector)) return 1;
#endif
    DecodedInstruction next;
    if (decode(code + position, room, pc, 1, &next) != DECODE_SUPPORTED ||
        next.kind == X64_RETURN)
        return 0;
    return next.kind != X64_MEMORY || guest_load_candidate(&next) ||
           guest_store_candidate(&next) ||
           guest_rmw_candidate(&next, code + position);
}
#endif

static UsirStatus lift_block_limit(const uint8_t *code, size_t code_size,
                                   uint64_t guest_pc, size_t instruction_limit,
                                   LiftProfile profile, int guest_loads,
                                   UsirProgram *program, SkrX64LiftResult *result) {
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
    UsirValue returned = 0;
#if SKR_X64_SUPERBLOCK
    /* Instructions up to and including the last branch continued past. */
    size_t continued_at = 0;
    unsigned continued = 0;
#endif
    uint32_t transfer_kind = 0; /* USIR_DISPATCH_CALL or _RETURN */
    uint64_t string_pc = 0;
    while (position < code_size && result->instruction_count < instruction_limit) {
        result->stop_offset = position;
        result->stop_opcode = code[position];
        /* guest_loads 2 also lifts a stack access that opens the block, and a
         * memory access that opens one with room for something to follow it. */
        const size_t stack =
            guest_loads && (result->instruction_count || guest_loads == 2)
                ? stack_access_length(code + position, code_size - position,
                                      guest_pc + (uint64_t)position)
                : 0;
        if (stack) {
            if (!lift_stack_access(program, code + position, stack,
                                   guest_pc + (uint64_t)position,
                                   result->instruction_count
                                       ? (uint32_t)result->instruction_count
                                       : SKR_X64_FIRST_SITE,
                                   (uint32_t)position, &returned))
                goto emit_failed;
            const int calls = stack == 5;
            const uint64_t displacement =
                calls ? (uint64_t)(int64_t)(int32_t)read_le(code + position + 1, 4) : 0;
            position += stack;
            ++result->instruction_count;
            result->fallthrough_pc = guest_pc + (uint64_t)position;
            result->branch_pc = result->fallthrough_pc;
            if (returned || calls) {
                transfer_kind = calls ? USIR_DISPATCH_CALL : USIR_DISPATCH_RETURN;
                result->branch_pc += displacement;
                result->end = SKR_X64_LIFT_DIRECT_BRANCH;
                break;
            }
            continue;
        }
        DecodedInstruction instruction;
        DecodeStatus decoded = decode(code + position, code_size - position,
                                      guest_pc + (uint64_t)position, profile != X64_FLAT,
                                      &instruction);
        if (decoded == DECODE_UNSUPPORTED && guest_loads &&
            (result->instruction_count || (guest_loads == 2 && instruction_limit > 1))) {
            const SkrX64SystemInstruction transfer = skr_x64_decode_system(
                code + position, code_size - position, guest_pc + (uint64_t)position);
#ifdef SKR_X64_SYSCALL_EXIT
            /* SYSCALL ends the block without retiring in it. Its bytes are
             * part of the block, so a changed instruction drops the block. */
            if (transfer.opcode == SKR_X64_SYSTEM_SYSCALL && transfer.length &&
                profile == X64_SYSTEM && result->instruction_count) {
                transfer_kind = USIR_DISPATCH_SYSCALL;
                result->branch_pc = guest_pc + (uint64_t)position;
                result->fallthrough_pc = result->branch_pc;
                position += transfer.length;
                result->end = SKR_X64_LIFT_SYSCALL;
                break;
            }
#endif
#ifdef SKR_X64_STRING_EXITS
            /* F3, at most a REX.W, then MOVS or STOS: no other prefix, so no
             * segment or address size to honour. It ends the block. */
            if (profile == X64_SYSTEM && transfer.length &&
                (transfer.opcode == SKR_X64_SYSTEM_MOVE_STRING ||
                 transfer.opcode == SKR_X64_SYSTEM_STORE_STRING) &&
                code[position] == 0xf3 &&
                (transfer.length == 2 || (transfer.length == 3 && code[position + 1] == 0x48))) {
                string_pc = guest_pc + (uint64_t)position;
                transfer_kind = USIR_DISPATCH_STRING |
                    (transfer.width |
                     (transfer.opcode == SKR_X64_SYSTEM_MOVE_STRING
                          ? USIR_DISPATCH_STRING_COPY : 0u)) << USIR_DISPATCH_STRING_SHIFT;
                position += transfer.length;
                ++result->instruction_count;
                result->fallthrough_pc = guest_pc + (uint64_t)position;
                result->branch_pc = result->fallthrough_pc;
                result->end = SKR_X64_LIFT_DIRECT_BRANCH;
                break;
            }
#endif
            if ((transfer.opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY ||
                 transfer.opcode == SKR_X64_SYSTEM_JUMP_NEAR_MEMORY) &&
                transfer.address.segment == SKR_X64_ADDRESS_FLAT) {
                if (!lift_indirect_transfer(program, &transfer, guest_pc + (uint64_t)position,
                                            result->instruction_count
                                                ? (uint32_t)result->instruction_count
                                                : SKR_X64_FIRST_SITE,
                                            (uint32_t)position, &returned))
                    goto emit_failed;
                if (transfer.opcode == SKR_X64_SYSTEM_CALL_NEAR_MEMORY)
                    transfer_kind = USIR_DISPATCH_CALL;
                position += transfer.length;
                ++result->instruction_count;
                result->fallthrough_pc = guest_pc + (uint64_t)position;
                result->branch_pc = result->fallthrough_pc;
                result->end = SKR_X64_LIFT_DIRECT_BRANCH;
                break;
            }
#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
            if (result->instruction_count &&
                (transfer.opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER ||
                 transfer.opcode == SKR_X64_SYSTEM_JUMP_NEAR_REGISTER)) {
                if (!lift_register_transfer(program, &transfer, guest_pc + (uint64_t)position,
                                            (uint32_t)result->instruction_count,
                                            (uint32_t)position, &returned))
                    goto emit_failed;
                if (transfer.opcode == SKR_X64_SYSTEM_CALL_NEAR_REGISTER)
                    transfer_kind = USIR_DISPATCH_CALL;
                position += transfer.length;
                ++result->instruction_count;
                result->fallthrough_pc = guest_pc + (uint64_t)position;
                result->branch_pc = result->fallthrough_pc;
                result->end = SKR_X64_LIFT_DIRECT_BRANCH;
                break;
            }
#endif
#ifdef SKR_X64_XMM_BLOCKS
            if (transfer.length &&
                multiply_divide_liftable(&transfer, !result->instruction_count)) {
                if (!lift_multiply_divide(program, &transfer, guest_pc + (uint64_t)position,
                                          result->instruction_count
                                              ? (uint32_t)result->instruction_count
                                              : SKR_X64_FIRST_SITE))
                    goto emit_failed;
                position += transfer.length;
                ++result->instruction_count;
                result->fallthrough_pc = guest_pc + (uint64_t)position;
                result->branch_pc = result->fallthrough_pc;
                continue;
            }
            if (transfer.length && skr_x64_xmm_liftable(&transfer)) {
                if (!lift_xmm(program, &transfer, guest_pc + (uint64_t)position,
                              result->instruction_count ? (uint32_t)result->instruction_count
                                                        : SKR_X64_FIRST_SITE,
                              (uint32_t)position))
                    goto emit_failed;
                position += transfer.length;
                ++result->instruction_count;
                result->fallthrough_pc = guest_pc + (uint64_t)position;
                result->branch_pc = result->fallthrough_pc;
                continue;
            }
#endif
        }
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
        if (instruction.kind == X64_MEMORY && guest_loads &&
            (result->instruction_count || (guest_loads == 2 && instruction_limit > 1)) &&
            (guest_load_candidate(&instruction) || guest_store_candidate(&instruction) ||
             guest_rmw_candidate(&instruction, code + position))) {
            if (!lift_memory(program, &instruction, guest_pc + (uint64_t)position,
                             result->instruction_count ? (uint32_t)result->instruction_count
                                                       : SKR_X64_FIRST_SITE,
                             (uint32_t)position))
                goto emit_failed;
            position += instruction.length;
            ++result->instruction_count;
            result->fallthrough_pc = guest_pc + (uint64_t)position;
            result->branch_pc = result->fallthrough_pc;
            continue;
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
            if (!lift_memory(program, &instruction, 0, 0, 0)) goto emit_failed;
            result->end = SKR_X64_LIFT_MEMORY_INSTRUCTION;
            result->memory_access = instruction.memory_access;
            if (instruction.memory_access.is_read_modify_write &&
                (instruction.exchange ||
                 locked_encoding(code + position - instruction.length, instruction.length)))
                result->memory_access.is_read_modify_write = SKR_X64_MEMORY_ATOMIC;
            break;
        }
        if (instruction.kind == X64_JMP || instruction.kind == X64_JCC ||
            instruction.kind == X64_RETURN) {
            if (instruction.kind == X64_JCC) {
                result->end = SKR_X64_LIFT_CONDITIONAL_BRANCH;
                condition = branch_condition(program, instruction.condition);
                if (!condition) goto emit_failed;
#if SKR_X64_SUPERBLOCK
                if (guest_loads && continued < SUPERBLOCK_EXITS &&
                    result->instruction_count < instruction_limit &&
                    superblock_continues(code, code_size, position, guest_pc)) {
                    const uint64_t taken = result->branch_pc +
                                           (uint64_t)instruction.immediate;
                    if (usir_emit_effect(program, USIR_OP_SIDE_EXIT_IF, &condition, 1,
                                         taken, (uint32_t)result->instruction_count) !=
                        USIR_STATUS_OK)
                        goto emit_failed;
                    condition = 0;
                    result->end = SKR_X64_LIFT_INPUT_END;
                    ++continued;
                    continued_at = result->instruction_count;
                    continue;
                }
#endif
            } else {
                result->end = instruction.kind == X64_JMP
                                  ? SKR_X64_LIFT_DIRECT_BRANCH : SKR_X64_LIFT_RETURN;
            }
            result->branch_pc += instruction.immediate;
            break;
        }
        if (!lift_register_effect(program, &instruction)) goto emit_failed;
    }

#if SKR_X64_SUPERBLOCK
    /* Only an ending identified by its own bytes keeps the cached block on the
     * short path. Otherwise stop at the last branch continued past. */
    if (continued_at && result->end != SKR_X64_LIFT_DIRECT_BRANCH &&
#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
        !(result->end == SKR_X64_LIFT_UNSUPPORTED && !result->needs_more) &&
#endif
        result->end != SKR_X64_LIFT_CONDITIONAL_BRANCH &&
        !(result->end == SKR_X64_LIFT_INPUT_END && position < code_size &&
          result->instruction_count == instruction_limit))
        return lift_block_limit(code, code_size, guest_pc, continued_at, profile,
                                guest_loads, program, result);
#endif

    if (result->end == SKR_X64_LIFT_INPUT_END) {
        result->stop_offset = position;
        result->stop_opcode = position < code_size ? code[position] : 0;
        if (position < code_size) result->end = SKR_X64_LIFT_INSTRUCTION_LIMIT;
    }
    result->bytes_consumed = position;
    UsirValue address = returned ? returned : constant(program, 64, result->branch_pc);
    if (!address) goto emit_failed;
    UsirStatus status;
#ifdef SKR_X64_CHAIN_LINKS
    const uint32_t retires = (uint32_t)result->instruction_count; /* for the exit's count */
#else
    const uint32_t retires = 0;
#endif
    if (condition) {
        UsirValue fallthrough = constant(program, 64, result->fallthrough_pc);
        if (!fallthrough) goto emit_failed;
        UsirValue inputs[] = {condition, address, fallthrough};
        status = usir_emit_effect(program, USIR_OP_DISPATCH_IF, inputs, 3, 0, retires);
    } else {
        status = usir_emit_effect(program, USIR_OP_DISPATCH, &address, 1,
                                  transfer_kind == USIR_DISPATCH_CALL ? result->fallthrough_pc
                                                                      : string_pc,
                                  retires | transfer_kind);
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
                            X64_FLAT, 0, program, result);
}

UsirStatus skr_x64_lift_system_block(const uint8_t *code, size_t code_size,
                                    uint64_t guest_pc, size_t instruction_limit,
                                    UsirProgram *program,
                                    SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit, X64_SYSTEM, 0, program, result);
}

UsirStatus skr_x64_lift_system_block_guest_memory(const uint8_t *code, size_t code_size,
                                                uint64_t guest_pc, size_t instruction_limit,
                                                UsirProgram *program,
                                                SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit, X64_SYSTEM, 1,
                            program, result);
}

UsirStatus skr_x64_lift_system_block_stack_first(const uint8_t *code, size_t code_size,
                                               uint64_t guest_pc, size_t instruction_limit,
                                               UsirProgram *program,
                                               SkrX64LiftResult *result) {
    return lift_block_limit(code, code_size, guest_pc, instruction_limit, X64_SYSTEM, 2,
                            program, result);
}

size_t skr_x64_stack_access_length(const uint8_t *code, size_t size, uint64_t pc) {
    return stack_access_length(code, size, pc);
}

UsirStatus skr_x64_lift_block(const uint8_t *code, size_t code_size,
                            uint64_t guest_pc, UsirProgram *program,
                            SkrX64LiftResult *result) {
    return skr_x64_lift_block_limit(code, code_size, guest_pc,
                                   SKR_X64_MAX_BLOCK_INSTRUCTIONS, program, result);
}
