/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "aarch64_tlb_probe.h"
#include "skrillex/aarch64_emit.h"
#include "x64_lift_internal.h" /* SKR_X64_FIRST_SITE */

#include <stddef.h>
#include <string.h>

#ifdef SKR_AARCH64_STATIC_REGS
#define AARCH64_STATIC_REGS 1
#else
#define AARCH64_STATIC_REGS 0
#endif

enum {
    AARCH64_MACHINE_FLAGS_OFFSET = 256,
    AARCH64_MACHINE_DEFINED_FLAGS_OFFSET = 264,
    AARCH64_MACHINE_MEMORY_OFFSET = 272,
    AARCH64_MACHINE_MEMORY_SIZE_OFFSET = 280,
    AARCH64_MACHINE_NEXT_PC_OFFSET = 288,
    AARCH64_MACHINE_EXCEPTION_OFFSET = 296,
    AARCH64_MACHINE_EXITED_OFFSET = 300,
    AARCH64_MACHINE_MEMORY_BASE_OFFSET = 304,
    AARCH64_MACHINE_LOAD_TABLE_OFFSET = 312,
    AARCH64_MACHINE_SIDE_EXIT_OFFSET = 320,
    AARCH64_MACHINE_STORE_TABLE_OFFSET = 328,
    AARCH64_MACHINE_MISS_CONTEXT_OFFSET = 336,
    AARCH64_MACHINE_MISS_HANDLER_OFFSET = 344,
    AARCH64_MACHINE_SEGMENT_BASE_OFFSET = 352,
    AARCH64_MACHINE_XMM_OFFSET = 368,
    AARCH64_MACHINE_CHAIN_LEFT_OFFSET = 376,
    AARCH64_MACHINE_CHAIN_TABLE_OFFSET = 384,
    AARCH64_MACHINE_MXCSR_OFFSET = 392,
    AARCH64_MACHINE_SCRATCH_OFFSET = 400,
#ifdef SKR_X64_CHAIN_LINKS
    AARCH64_CHAIN_COUNT_WORDS = 3,
    AARCH64_CHAIN_LINK_WORDS = 11, /* on top of the counting words */
#else
    AARCH64_CHAIN_COUNT_WORDS = 0,
    AARCH64_CHAIN_LINK_WORDS = 0,
#endif
    AARCH64_GUEST_REFILL_WORDS = AARCH64_STATIC_REGS ? 6 : 18,
#ifdef SKR_X64_VCPU_THREADS
    AARCH64_GUEST_ORDER_WORDS = 1, /* one dmb per guest load and store */
#else
    AARCH64_GUEST_ORDER_WORDS = 0,
#endif
    AARCH64_MACHINE_SET_FLAG_WORDS = 5,
    AARCH64_MACHINE_UNDEFINE_FLAG_WORDS = 3,
    AARCH64_MACHINE_FLAG_GUARD_WORDS = 2
};

#if UINTPTR_MAX == UINT64_MAX
_Static_assert(offsetof(UsirMachine, registers) == 0,
               "AArch64 machine ABI register offset changed");
_Static_assert(offsetof(UsirMachine, flags) ==
                   AARCH64_MACHINE_FLAGS_OFFSET,
               "AArch64 machine ABI flags offset changed");
_Static_assert(offsetof(UsirMachine, defined_flags) ==
                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET,
               "AArch64 machine ABI defined_flags offset changed");
_Static_assert(offsetof(UsirMachine, memory) ==
                   AARCH64_MACHINE_MEMORY_OFFSET,
               "AArch64 machine ABI memory offset changed");
_Static_assert(offsetof(UsirMachine, memory_size) ==
                   AARCH64_MACHINE_MEMORY_SIZE_OFFSET,
               "AArch64 machine ABI memory_size offset changed");
_Static_assert(offsetof(UsirMachine, next_pc) ==
                   AARCH64_MACHINE_NEXT_PC_OFFSET,
               "AArch64 machine ABI next_pc offset changed");
_Static_assert(offsetof(UsirMachine, exception) ==
                   AARCH64_MACHINE_EXCEPTION_OFFSET,
               "AArch64 machine ABI exception offset changed");
_Static_assert(offsetof(UsirMachine, exited) ==
                   AARCH64_MACHINE_EXITED_OFFSET,
               "AArch64 machine ABI exited offset changed");
_Static_assert(offsetof(UsirMachine, memory_base) ==
                   AARCH64_MACHINE_MEMORY_BASE_OFFSET,
               "AArch64 machine ABI memory_base offset changed");
#endif

static void reset_result(SkrAarch64EmitResult *result) {
    memset(result, 0, sizeof *result);
    result->status = SKR_AARCH64_EMIT_OK;
    result->failing_instruction = SIZE_MAX;
    result->failing_opcode = USIR_OP_INVALID;
}

/* Keep emission diagnostics independent of hosted printf. */
static size_t append_emit_text(char *out, size_t capacity, size_t used,
                               const char *text, size_t limit) {
    if (!capacity || used >= capacity)
        return used;
    while (limit && used < capacity - 1 && *text) {
        out[used++] = *text++;
        --limit;
    }
    out[used] = '\0';
    return used;
}

static SkrAarch64EmitStatus fail_emit_detail(SkrAarch64EmitResult *result,
                                             SkrAarch64EmitStatus status,
                                             size_t instruction, UsirOpcode opcode,
                                             const char *prefix, const char *detail,
                                             size_t detail_limit) {
    result->status = status;
    result->failing_instruction = instruction;
    result->failing_opcode = opcode;
    size_t used = append_emit_text(result->error, sizeof result->error, 0,
                                   prefix, SIZE_MAX);
    (void)append_emit_text(result->error, sizeof result->error, used,
                           detail, detail_limit);
    return status;
}

static SkrAarch64EmitStatus fail_emit(SkrAarch64EmitResult *result,
                                      SkrAarch64EmitStatus status,
                                      size_t instruction,
                                      UsirOpcode opcode,
                                      const char *message) {
    return fail_emit_detail(result, status, instruction, opcode, "", message, SIZE_MAX);
}

static int scalar_width(UsirType type) {
    return type.kind == USIR_TYPE_INTEGER && type.lanes == 1 &&
           (type.bits == 32 || type.bits == 64);
}

static UsirType value_type(const UsirProgram *program, UsirValue value) {
    return program->value_types[value - 1];
}

static int add_words(size_t *total, size_t count) {
    if (*total > SIZE_MAX - count) return 0;
    *total += count;
    return 1;
}

static uint64_t guest_store_guarded(const UsirInstruction *instruction) {
    return instruction->immediate - ((instruction->auxiliary >> 16) & 0x3fffu) - 7;
}

/* As guest_store_guarded, for a store that may be 16 bytes long: the window
 * starts eight bytes earlier and is compared as eight bytes longer. */
static uint64_t xmm_store_guarded(const UsirInstruction *instruction) {
    return guest_store_guarded(instruction) - 8;
}

/* A constant is a movz or a movn of the first halfword that differs from the
 * background (all zeros or all ones), then a movk for each further one. */
static inline __attribute__((always_inline)) size_t constant_code(uint64_t value, unsigned bits, unsigned destination,
                            uint32_t words[4]) {
    if (bits == 32) value &= UINT32_MAX;
    if (!(value >> 16)) { /* most constants */
        words[0] = (bits == 64 ? UINT32_C(0xd2800000) : UINT32_C(0x52800000)) |
                   (uint32_t)value << 5 | destination;
        return 1;
    }
    unsigned zeros = 0, ones = 0;
    for (unsigned shift = 0; shift < bits; shift += 16) {
        const uint32_t part = (uint32_t)(value >> shift) & 0xffffu;
        zeros += !part;
        ones += part == 0xffffu;
    }
    const uint32_t background = ones > zeros ? 0xffffu : 0;
    const uint32_t wide = bits == 64 ? UINT32_C(0x80000000) : 0;
    const uint32_t first = background ? UINT32_C(0x12800000) : UINT32_C(0x52800000);
    size_t count = 0;
    for (unsigned shift = 0; shift < bits; shift += 16) {
        const uint32_t part = (uint32_t)(value >> shift) & 0xffffu;
        if (part == background) continue;
        const uint32_t base = count ? UINT32_C(0x72800000) : first;
        const uint32_t imm = !count && background ? part ^ 0xffffu : part;
        words[count++] = wide | base | (shift / 16) << 21 | imm << 5 | destination;
    }
    if (!count) words[count++] = wide | first | destination;
    return count;
}

static size_t constant_word_count(uint64_t value, unsigned bits) {
    uint32_t words[4];
    return constant_code(value, bits, 0, words);
}

int skr_aarch64_opcode_is_supported(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_CONSTANT:
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_UMULH:
    case USIR_OP_SMULH:
    case USIR_OP_UDIV:
    case USIR_OP_SDIV:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
    case USIR_OP_RETURN:
        return 1;
    default:
        return 0;
    }
}

int skr_aarch64_machine_opcode_is_supported(UsirOpcode opcode) {
    switch (opcode) {
    case USIR_OP_CONSTANT:
    case USIR_OP_GET_REGISTER:
    case USIR_OP_SET_REGISTER:
    case USIR_OP_GET_REGISTER_SLICE:
    case USIR_OP_SET_REGISTER_SLICE:
    case USIR_OP_GET_FLAG:
    case USIR_OP_SET_FLAG:
    case USIR_OP_UNDEFINE_FLAG:
    case USIR_OP_SET_FLAG_IF:
    case USIR_OP_UNDEFINE_FLAG_IF:
    case USIR_OP_IADD:
    case USIR_OP_ISUB:
    case USIR_OP_IMUL:
    case USIR_OP_UMULH:
    case USIR_OP_SMULH:
    case USIR_OP_UDIV:
    case USIR_OP_SDIV:
    case USIR_OP_IAND:
    case USIR_OP_IOR:
    case USIR_OP_IXOR:
    case USIR_OP_SHL:
    case USIR_OP_LSHR:
    case USIR_OP_ASHR:
    case USIR_OP_ICMP_EQ:
    case USIR_OP_ICMP_ULT:
    case USIR_OP_SELECT:
    case USIR_OP_ZERO_EXTEND:
    case USIR_OP_SIGN_EXTEND:
    case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD:
    case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY:
    case USIR_OP_PARITY8:
    case USIR_OP_CTZ:
    case USIR_OP_CLZ:
    case USIR_OP_EXTRACT_BIT:
    case USIR_OP_LOAD:
    case USIR_OP_GUEST_LOAD:
    case USIR_OP_SEGMENT_BASE:
    case USIR_OP_STORE:
    case USIR_OP_GUEST_STORE:
    case USIR_OP_XMM_LOAD:
    case USIR_OP_XMM_STORE:
    case USIR_OP_XMM_OP:
    case USIR_OP_XMM_GET:
    case USIR_OP_XMM_SET:
    case USIR_OP_XMM_FLOAT:
    case USIR_OP_XMM_FLOAT_VALUE:
    case USIR_OP_SIDE_EXIT_IF:
    case USIR_OP_DISPATCH:
    case USIR_OP_DISPATCH_IF:
        return 1;
    default:
        return 0;
    }
}

static SkrAarch64EmitStatus preflight(const UsirProgram *program,
                                      SkrAarch64EmitResult *result) {
    char validation_error[192];
    UsirStatus validation =
        usir_validate(program, validation_error, sizeof validation_error);
    if (validation != USIR_STATUS_OK) {
        return fail_emit_detail(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                                USIR_OP_INVALID, "invalid USIR: ", validation_error, 160);
    }

    size_t words = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        size_t emitted = 0;

        if (!skr_aarch64_opcode_is_supported(opcode)) {
            return fail_emit_detail(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE, index,
                                    opcode, "unsupported USIR opcode ", usir_opcode_name(opcode),
                                    SIZE_MAX);
        }

        switch (opcode) {
        case USIR_OP_CONSTANT:
            if (!scalar_width(instruction->type))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "constant type is not i32 or i64");
            if (instruction->result > SKR_AARCH64_MAX_SSA_VALUES)
                return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                                 index, opcode,
                                 "AArch64 SSA register budget is exhausted");
            emitted = constant_word_count(instruction->immediate,
                                          instruction->type.bits);
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_UMULH:
        case USIR_OP_SMULH:
        case USIR_OP_UDIV:
        case USIR_OP_SDIV:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND:
            if (!scalar_width(instruction->type) ||
                ((opcode == USIR_OP_ZERO_EXTEND || opcode == USIR_OP_SIGN_EXTEND) &&
                 !scalar_width(value_type(program, instruction->inputs[0]))))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "integer operation type is not i32 or i64");
            if (instruction->result > SKR_AARCH64_MAX_SSA_VALUES)
                return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                                 index, opcode,
                                 "AArch64 SSA register budget is exhausted");
            emitted = 1;
            break;
        case USIR_OP_RETURN: {
            if (instruction->input_count != 1)
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_FORM,
                                 index, opcode,
                                 "only a one-value RETURN is supported");
            UsirType returned =
                value_type(program, instruction->inputs[0]);
            if (!scalar_width(returned))
                return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE,
                                 index, opcode,
                                 "return type is not i32 or i64");
            emitted = 2;
            break;
        }
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, opcode, "unsupported USIR opcode");
        }
        if (!add_words(&words, emitted) || words > SIZE_MAX / 4)
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, index,
                             opcode, "generated code size overflows size_t");
    }

    result->code_size = words * 4;
    result->instruction_count = words;
    return SKR_AARCH64_EMIT_OK;
}

static void emit_word(uint8_t *output, size_t *offset, uint32_t word) {
    output[*offset + 0] = (uint8_t)word;
    output[*offset + 1] = (uint8_t)(word >> 8);
    output[*offset + 2] = (uint8_t)(word >> 16);
    output[*offset + 3] = (uint8_t)(word >> 24);
    *offset += 4;
}

static void emit_constant(uint8_t *output, size_t *offset,
                          const UsirInstruction *instruction) {
    uint32_t words[4];
    const size_t count = constant_code(instruction->immediate, instruction->type.bits,
                                       (unsigned)instruction->result, words);
    for (size_t i = 0; i < count; ++i) emit_word(output, offset, words[i]);
}

static uint32_t binary_base(UsirOpcode opcode, unsigned bits) {
    switch (opcode) {
    case USIR_OP_IADD:
        return bits == 64 ? UINT32_C(0x8b000000)
                          : UINT32_C(0x0b000000);
    case USIR_OP_ISUB:
        return bits == 64 ? UINT32_C(0xcb000000)
                          : UINT32_C(0x4b000000);
    case USIR_OP_IMUL:
        return bits == 64 ? UINT32_C(0x9b007c00)
                          : UINT32_C(0x1b007c00);
    case USIR_OP_UMULH: return bits == 64 ? UINT32_C(0x9bc07c00) : 0;
    case USIR_OP_SMULH: return bits == 64 ? UINT32_C(0x9b407c00) : 0;
    case USIR_OP_UDIV: return bits == 64 ? UINT32_C(0x9ac00800) : 0;
    case USIR_OP_SDIV: return bits == 64 ? UINT32_C(0x9ac00c00) : 0;
    case USIR_OP_IAND:
        return bits == 64 ? UINT32_C(0x8a000000)
                          : UINT32_C(0x0a000000);
    case USIR_OP_IOR:
        return bits == 64 ? UINT32_C(0xaa000000)
                          : UINT32_C(0x2a000000);
    case USIR_OP_IXOR:
        return bits == 64 ? UINT32_C(0xca000000)
                          : UINT32_C(0x4a000000);
    default:
        return 0;
    }
}

static void emit_binary(uint8_t *output, size_t *offset,
                        const UsirInstruction *instruction) {
    uint32_t word = binary_base((UsirOpcode)instruction->opcode,
                                instruction->type.bits);
    word |= (uint32_t)instruction->inputs[1] << 16;
    word |= (uint32_t)instruction->inputs[0] << 5;
    word |= (uint32_t)instruction->result;
    emit_word(output, offset, word);
}

static void emit_return(uint8_t *output, size_t *offset,
                        const UsirProgram *program,
                        const UsirInstruction *instruction) {
    UsirValue value = instruction->inputs[0];
    unsigned bits = value_type(program, value).bits;
    uint32_t move = bits == 64 ? UINT32_C(0xaa000000)
                               : UINT32_C(0x2a000000);
    move |= (uint32_t)value << 16;
    move |= 31u << 5;
    emit_word(output, offset, move);
    emit_word(output, offset, UINT32_C(0xd65f03c0));
}

enum {
    AARCH64_STACK_ADJUST_CHUNK = 4080,
    AARCH64_MAX_BRANCH_WORDS = 0x01ffffff
};

#ifdef SKR_AARCH64_GROUP_ACCESS
#define AARCH64_GROUP_ACCESS 1
#else
#define AARCH64_GROUP_ACCESS 0
#endif

/* Guest loads, or guest stores, at constant distances from one another, with no
 * other memory access between the first and the last.  The first checks the
 * whole range once; each then only adds the addend it left.  When the check
 * fails, every member falls back to the check it would have made alone, so what
 * the block does is the same either way. */
enum {
    AARCH64_GROUP_LIMIT = 48,
    AARCH64_GROUP_SPAN = 256, /* keeps every immediate in range */
};

typedef struct AccessGroup {
    uint32_t first, last; /* instruction indexes */
    uint32_t below;       /* bytes from the lowest address up to the first one */
    uint32_t span;        /* bytes from the lowest address to the highest end */
} AccessGroup;

typedef struct MachinePlan {
    size_t frame_size;
    size_t adjust_words;
    size_t total_words;
    size_t undefined_error_offset;
    size_t memory_fault_offset;
    int has_undefined_exit;
    int has_memory_fault_exit;
    size_t cold_words; /* side paths of guest accesses, placed after the block */
    unsigned group_count;
    AccessGroup groups[AARCH64_GROUP_LIMIT];
    /* While emitting: the flags not yet written, for the exits to write. */
    const struct PendingFlags *waiting;
    const UsirProgram *program;
    /* 1: flag flushes store the operands; -1: the block reads or partly writes
     * the flags and has them made current on entry; 0: neither. */
    int lazy;
    /* A value read only by one unconditional SET_FLAG is computed inside the
     * flag flush, without a trip through its stack slot. Per value: index of
     * the defining instruction + 1 (0: not deferred) and its size there. */
    uint32_t late_def[SKR_AARCH64_MACHINE_MAX_SSA_VALUES + 1];
    uint8_t late_words[SKR_AARCH64_MACHINE_MAX_SSA_VALUES + 1];
    /* Index of each value's defining instruction + 1. */
    uint32_t defined_at[SKR_AARCH64_MACHINE_MAX_SSA_VALUES + 1];
} MachinePlan;

_Static_assert(offsetof(UsirMachine, load_table) == AARCH64_MACHINE_LOAD_TABLE_OFFSET,
               "UsirMachine.load_table offset");
_Static_assert(offsetof(UsirMachine, side_exit_retired) == AARCH64_MACHINE_SIDE_EXIT_OFFSET,
               "UsirMachine.side_exit_retired offset");

_Static_assert(offsetof(UsirMachine, store_table) == AARCH64_MACHINE_STORE_TABLE_OFFSET,
               "UsirMachine.store_table offset");
_Static_assert(offsetof(UsirMachine, miss_context) == AARCH64_MACHINE_MISS_CONTEXT_OFFSET,
               "UsirMachine.miss_context offset");
_Static_assert(offsetof(UsirMachine, miss_handler) == AARCH64_MACHINE_MISS_HANDLER_OFFSET,
               "UsirMachine.miss_handler offset");
_Static_assert(offsetof(UsirMachine, segment_base) == AARCH64_MACHINE_SEGMENT_BASE_OFFSET,
               "UsirMachine.segment_base offset");
_Static_assert(offsetof(UsirMachine, chain_left) == AARCH64_MACHINE_CHAIN_LEFT_OFFSET &&
                   offsetof(UsirMachine, chain_table) == AARCH64_MACHINE_CHAIN_TABLE_OFFSET,
               "UsirMachine chain offsets");
_Static_assert(USIR_CHAIN_ENTRIES == 4096u && USIR_CHAIN_MARGIN == 64,
               "chain lookup encodings");
#if defined(SKR_X64_DIRECT_LINKS) && defined(SKR_X64_CHAIN_LINKS) && AARCH64_STATIC_REGS
#define AARCH64_DIRECT_LINKS 1
/* A fixed-target exit: ldr, sub, str, cmp, b.lt, the branch, then what names it. */
enum { AARCH64_STATIC_LINK_WORDS = 10, AARCH64_STATIC_ELIDED_WORDS = 8 };
#else
#define AARCH64_DIRECT_LINKS 0
#endif
/* Calls between blocks use bl and a matching return uses ret, so that the
 * processor predicts it. x30 is then not the trampoline's at an exit. */
#if defined(SKR_X64_RETURN_CACHE) && AARCH64_DIRECT_LINKS
#define AARCH64_RETURN_CACHE 1
#else
#define AARCH64_RETURN_CACHE 0
#endif
enum { AARCH64_RET_EXTRA = AARCH64_RETURN_CACHE };
_Static_assert(offsetof(UsirMachine, xmm) == AARCH64_MACHINE_XMM_OFFSET,
               "UsirMachine.xmm offset");
_Static_assert(offsetof(UsirMachine, mxcsr) == AARCH64_MACHINE_MXCSR_OFFSET,
               "UsirMachine.mxcsr offset");
_Static_assert(offsetof(UsirMachine, xmm_scratch) == AARCH64_MACHINE_SCRATCH_OFFSET,
               "AArch64 emitter XMM scratch offset");

#if AARCH64_STATIC_REGS
/* Guest RAX..R15 live in these host registers from the trampoline's entry to its
 * return (skr_aarch64_static_enter, native_code.c): x19-x29 survive C calls, the
 * others are saved around the miss handler. x3-x6 and x15 hold block values. */
static const uint8_t guest_home[16] = {19, 20, 21, 22, 23, 24, 25, 26,
                                       27, 28, 29, 18, 1,  2,  7,  8};
_Static_assert(offsetof(UsirMachine, registers) == 0, "trampoline register offsets");

/* mov xD,xM, or the W form. */
static uint32_t move_word(unsigned destination, unsigned source, int wide) {
    return (wide ? UINT32_C(0xaa0003e0) : UINT32_C(0x2a0003e0)) |
           (uint32_t)source << 16 | destination;
}
#endif

static int machine_i1(UsirType type) {
    return usir_type_equal(type, usir_type_integer(1));
}

static int machine_scalar(UsirType type) {
    return machine_i1(type) || scalar_width(type);
}

static unsigned machine_memory_bytes(UsirType type) {
    if (type.kind != USIR_TYPE_INTEGER || type.lanes != 1)
        return 0;
    return type.bits == 8 || type.bits == 16 || type.bits == 32 || type.bits == 64
               ? type.bits / 8
               : 0;
}

static uint64_t machine_value_mask(UsirType type) {
    return type.bits == 64 ? UINT64_MAX
                           : (UINT64_C(1) << type.bits) - 1;
}

static unsigned machine_register_width(UsirType type) {
    return type.bits == 64 ? 64 : 32;
}

static size_t stack_adjust_word_count(size_t frame_size) {
    return (frame_size + AARCH64_STACK_ADJUST_CHUNK - 1) /
           AARCH64_STACK_ADJUST_CHUNK;
}

static SkrAarch64EmitStatus unsupported_machine_type(
    SkrAarch64EmitResult *result, size_t index, UsirOpcode opcode,
    const char *message) {
    return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_TYPE, index,
                     opcode, message);
}

static size_t guest_exit_words(const UsirInstruction *instruction, const MachinePlan *plan) {
    return constant_word_count(instruction->immediate, 64) + 5 + plan->adjust_words + 2 +
           AARCH64_RET_EXTRA +
           AARCH64_CHAIN_COUNT_WORDS;
}

#if defined(SKR_X64_STRING_EXITS) && AARCH64_STATIC_REGS && AARCH64_DIRECT_LINKS
#define AARCH64_STRING_EXITS 1
/* REP STOS or MOVS: the four registers it uses go out to the machine, the miss
 * handler does the work, they come back, and either the block goes on or it
 * leaves in front of the instruction. */
enum { AARCH64_STRING_CALL_WORDS = 11 };
static UsirInstruction string_side_exit(const UsirInstruction *instruction) {
    UsirInstruction side = *instruction;
    const uint32_t before = (instruction->auxiliary & 0xfffu) - 1u;
    side.auxiliary = before ? before : SKR_X64_FIRST_SITE;
    return side;
}
#else
#define AARCH64_STRING_EXITS 0
#endif

#if defined(SKR_X64_FLAG_ELIDE) && defined(SKR_X64_CHAIN_LINKS)
#define AARCH64_FLAG_ELIDE 1
#else
#define AARCH64_FLAG_ELIDE 0
#endif

/* The exit to a block that overwrites every arithmetic flag before anything can
 * read one, ahead of the exit that writes the waiting flags. */
static size_t elided_exit_words(size_t pc_words, const MachinePlan *plan) {
    return AARCH64_FLAG_ELIDE ? pc_words + plan->adjust_words + 15 : 0;
}

#if AARCH64_DIRECT_LINKS
/* The instruction before `use` that makes `value`, if it is a constant. */
static const UsirInstruction *constant_definition(const UsirProgram *program, size_t use,
                                                  UsirValue value) {
    while (use--) {
        const UsirInstruction *definition = &program->instructions[use];
        if (definition->result == value)
            return definition->opcode == USIR_OP_CONSTANT ? definition : NULL;
    }
    return NULL;
}

static uint64_t constant_value(const UsirInstruction *constant) {
    return constant->type.bits == 32 ? constant->immediate & UINT32_MAX : constant->immediate;
}
/* Words of a fixed-target exit, to its ret. */
static size_t static_exit_words(uint64_t pc, int side) {
    return AARCH64_STATIC_LINK_WORDS + constant_word_count(pc, 64) + 1 + (side ? 2 : 0) + 2 + 2 +
           AARCH64_RET_EXTRA;
}
#endif
#if AARCH64_RETURN_CACHE
enum { AARCH64_RETURN_WORDS = 14, AARCH64_BUDGET_WORDS = 5 };
/* Words of emit_machine_push, and of a call to a fixed address. */
static size_t push_words(uint64_t back) { return 6 + constant_word_count(back, 64); }
static size_t static_call_words(uint64_t target, uint64_t back) {
    return 5 + push_words(back) + 2 + 4 + constant_word_count(target, 64) + 5 +
           AARCH64_RET_EXTRA + static_exit_words(back, 0) - AARCH64_BUDGET_WORDS;
}
#endif

/* Unconditional flag writes wait until something can see the flags, so that one
 * ldp/stp of flags and defined_flags carries all of them. Only the operations
 * listed here neither read the flags nor leave the block. */
typedef struct PendingFlags {
    unsigned mask;
    UsirValue value[USIR_FLAG_COUNT];
} PendingFlags;

static int keeps_flags_pending(unsigned opcode) {
    switch ((UsirOpcode)opcode) {
    case USIR_OP_CONSTANT: case USIR_OP_GET_REGISTER: case USIR_OP_SET_REGISTER:
    case USIR_OP_GET_REGISTER_SLICE: case USIR_OP_SET_REGISTER_SLICE:
    case USIR_OP_ZERO_EXTEND: case USIR_OP_SIGN_EXTEND:
    case USIR_OP_IADD: case USIR_OP_ISUB: case USIR_OP_IMUL:
    case USIR_OP_UMULH: case USIR_OP_SMULH: case USIR_OP_UDIV: case USIR_OP_SDIV:
    case USIR_OP_IAND: case USIR_OP_IOR: case USIR_OP_IXOR:
    case USIR_OP_ICMP_EQ: case USIR_OP_ICMP_ULT: case USIR_OP_CARRY_ADD:
    case USIR_OP_SELECT: case USIR_OP_OVERFLOW_ADD: case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY: case USIR_OP_PARITY8: case USIR_OP_EXTRACT_BIT:
    case USIR_OP_CTZ: case USIR_OP_CLZ:
    case USIR_OP_SEGMENT_BASE:
    case USIR_OP_XMM_OP:
    case USIR_OP_XMM_GET:
    case USIR_OP_XMM_SET:
        return 1;
    default:
        return 0;
    }
}

/* Undefining AF neither shows the flags nor needs the value waiting for it: a
 * logic operation does this straight after its other flags, while an earlier
 * ADD or SUB may still be waiting to write AF. Dropping that value keeps one
 * operation's flags pending, which the flush can record as operands. */
static int drops_pending_auxiliary(const UsirInstruction *instruction,
                                   PendingFlags *pending) {
    if (instruction->opcode != USIR_OP_UNDEFINE_FLAG ||
        instruction->auxiliary != USIR_FLAG_AUXILIARY)
        return 0;
    pending->mask &= ~(1u << USIR_FLAG_AUXILIARY);
    return 1;
}

/* Undefined flags clear their bits of defined_flags, and a run of them is one
 * update. Returns 0 unless the instruction ends such a run, else its mask. */
static unsigned undefine_run(const UsirProgram *program, size_t index) {
    if (index + 1 < program->instruction_count &&
        program->instructions[index + 1].opcode == USIR_OP_UNDEFINE_FLAG)
        return 0;
    unsigned mask = 0;
    do
        mask |= 1u << program->instructions[index].auxiliary;
    while (index && program->instructions[--index].opcode == USIR_OP_UNDEFINE_FLAG);
    return mask;
}

/* One flag is an and with an immediate; several are a movz and a bic. */
static size_t undefine_run_words(unsigned mask) {
    return !mask ? 0 : mask & (mask - 1u) ? 4 : AARCH64_MACHINE_UNDEFINE_FLAG_WORDS;
}

/* These leave the block only through emit_machine_guest_exit, which writes the
 * waiting flags there: the path that stays in the block need not. */
static int flags_wait_for_exit(unsigned opcode) {
    switch ((UsirOpcode)opcode) {
    case USIR_OP_GUEST_LOAD: case USIR_OP_GUEST_STORE:
    case USIR_OP_XMM_LOAD: case USIR_OP_XMM_STORE:
    case USIR_OP_XMM_FLOAT: case USIR_OP_XMM_FLOAT_VALUE:
    case USIR_OP_SIDE_EXIT_IF:
    case USIR_OP_DISPATCH: case USIR_OP_DISPATCH_IF:
        return 1;
    default:
        return 0;
    }
}

#if defined(SKR_X64_LAZY_FLAGS) && AARCH64_STATIC_REGS
#define AARCH64_LAZY_FLAGS 1
#else
#define AARCH64_LAZY_FLAGS 0
#endif

#if AARCH64_LAZY_FLAGS
/* The test on entry, and the call it takes out of line. */
enum { LAZY_ENTRY_WORDS = 2, LAZY_COLD_WORDS = 5 };

static const UsirInstruction *lazy_def(const MachinePlan *plan, UsirValue value) {
    const uint32_t at = plan->defined_at[value];
    return at ? &plan->program->instructions[at - 1u] : NULL;
}

static int lazy_zero(const MachinePlan *plan, UsirValue value) {
    const UsirInstruction *definition = lazy_def(plan, value);
    return definition && definition->opcode == USIR_OP_CONSTANT && !definition->immediate;
}

static int lazy_inputs(const UsirInstruction *definition, unsigned opcode,
                       UsirValue first, UsirValue second) {
    return definition && definition->opcode == opcode && definition->input_count >= 2 &&
           definition->inputs[0] == first && definition->inputs[1] == second;
}

/* The one operation whose flags the pending set is, or zero. a and b receive
 * its operands (a alone, the result, for a logic operation). */
static unsigned lazy_pattern(const MachinePlan *plan, const PendingFlags *pending,
                             UsirValue *a, UsirValue *b) {
    enum { LOGIC_MASK = 63 & ~(1 << USIR_FLAG_AUXILIARY) };
    if (pending->mask != 63 && pending->mask != LOGIC_MASK) return 0;
    const UsirInstruction *pf = lazy_def(plan, pending->value[USIR_FLAG_PARITY]);
    if (!pf || pf->opcode != USIR_OP_PARITY8) return 0;
    const UsirValue value = pf->inputs[0];
    const UsirInstruction *result = lazy_def(plan, value);
    const UsirInstruction *zf = lazy_def(plan, pending->value[USIR_FLAG_ZERO]);
    const UsirInstruction *sf = lazy_def(plan, pending->value[USIR_FLAG_SIGN]);
    if (!result || !zf || zf->opcode != USIR_OP_ICMP_EQ || zf->inputs[0] != value ||
        !lazy_zero(plan, zf->inputs[1]) || !sf || sf->opcode != USIR_OP_EXTRACT_BIT ||
        sf->inputs[0] != value)
        return 0;
    const unsigned width = result->type.bits;
    if ((width != 8 && width != 16 && width != 32 && width != 64) ||
        sf->immediate != width - 1)
        return 0;
    if (pending->mask == LOGIC_MASK) {
        if (!lazy_zero(plan, pending->value[USIR_FLAG_CARRY]) ||
            !lazy_zero(plan, pending->value[USIR_FLAG_OVERFLOW]))
            return 0;
        *a = *b = value;
        return USIR_LAZY_LOGIC << 8 | width;
    }
    const UsirInstruction *cf = lazy_def(plan, pending->value[USIR_FLAG_CARRY]);
    const UsirInstruction *of = lazy_def(plan, pending->value[USIR_FLAG_OVERFLOW]);
    const UsirInstruction *af = lazy_def(plan, pending->value[USIR_FLAG_AUXILIARY]);
    if (!cf || !of || !af || af->opcode != USIR_OP_AUX_CARRY || of->input_count != 3)
        return 0;
    const UsirValue left = of->inputs[0], right = of->inputs[1];
    if (of->inputs[2] != value || !lazy_inputs(af, USIR_OP_AUX_CARRY, left, right) ||
        af->inputs[2] != value)
        return 0;
    *a = left;
    *b = right;
    if (of->opcode == USIR_OP_OVERFLOW_ADD)
        return lazy_inputs(result, USIR_OP_IADD, left, right) &&
                       lazy_inputs(cf, USIR_OP_CARRY_ADD, left, right) && cf->inputs[2] == value
                   ? USIR_LAZY_ADD << 8 | width : 0;
    if (of->opcode == USIR_OP_OVERFLOW_SUB)
        return lazy_inputs(result, USIR_OP_ISUB, left, right) &&
                       lazy_inputs(cf, USIR_OP_ICMP_ULT, left, right)
                   ? USIR_LAZY_SUB << 8 | width : 0;
    return 0;
}

/* Whether every place the block writes the flags can store operands instead.
 * Mirrors the points at which pending flags are flushed. */
static int flags_all_written(unsigned mask) {
    return ((mask | 1u << USIR_FLAG_AUXILIARY) & 0x3fu) == 0x3fu;
}

/* How a block treats a record left by an earlier one:
 *  0  it does not touch the flags;
 *  1  it only replaces them, with one operation, and records that instead;
 *  2  it writes all of them before it reads or partly writes any, so the flush
 *     that does so also drops the record;
 * -1  it needs the flags worked out on entry. */
static int lazy_block(const MachinePlan *plan) {
    const UsirProgram *program = plan->program;
    PendingFlags pending = {0, {0}};
    int touched = 0, whole = 1, cleared = 0, stale = 0;
    unsigned undefined = 0;
    UsirValue a, b;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const unsigned opcode = instruction->opcode;
        if (opcode == USIR_OP_SET_FLAG) {
            pending.mask |= 1u << instruction->auxiliary;
            pending.value[instruction->auxiliary] = instruction->inputs[0];
            touched = 1;
            continue;
        }
        const int waits = flags_wait_for_exit(opcode);
        if (!drops_pending_auxiliary(instruction, &pending) && pending.mask &&
            (waits || !keeps_flags_pending(opcode))) {
            if (whole && !lazy_pattern(plan, &pending, &a, &b)) whole = 0;
            const int all = flags_all_written(pending.mask | undefined);
            if (!cleared && !all) stale = 1;
            if (!waits) {
                cleared |= all;
                pending.mask = 0;
            }
        }
        if (opcode == USIR_OP_GET_FLAG || opcode == USIR_OP_SET_FLAG_IF ||
            opcode == USIR_OP_UNDEFINE_FLAG_IF) {
            touched = 1, whole = 0;
            if (!cleared) stale = 1;
        }
        /* A logic operation leaves AF undefined; materializing does not. */
        if (opcode == USIR_OP_UNDEFINE_FLAG) {
            touched = 1;
            if (instruction->auxiliary == USIR_FLAG_AUXILIARY) {
                undefined |= 1u << USIR_FLAG_AUXILIARY;
            } else {
                whole = 0;
                if (!cleared) stale = 1;
            }
        }
        if (opcode == USIR_OP_DISPATCH || opcode == USIR_OP_DISPATCH_IF) pending.mask = 0;
    }
    if (pending.mask) {
        if (whole && !lazy_pattern(plan, &pending, &a, &b)) whole = 0;
        if (!cleared && !flags_all_written(pending.mask | undefined)) stale = 1;
    }
    return !touched ? 0 : whole ? 1 : stale ? -1 : 2;
}
#endif

/* One orr per run of adjacent flags: any run is a valid logical immediate. */
static size_t flag_flush_words(const PendingFlags *pending, const MachinePlan *plan) {
    const unsigned mask = pending->mask;
    if (!mask) return 0;
#if AARCH64_LAZY_FLAGS
    if (plan->lazy == 1) {
        UsirValue a, b;
        return lazy_pattern(plan, pending, &a, &b) >> 8 == USIR_LAZY_LOGIC ? 4 : 6;
    }
#endif
    size_t words = 2;
#if AARCH64_LAZY_FLAGS
    if (plan->lazy == 2 && flags_all_written(mask)) ++words;
#endif
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag) {
        if (!(mask >> flag & 1u)) continue;
        const UsirValue value = pending->value[flag];
        words += (plan->late_def[value] ? plan->late_words[value] : 1u) + 1u +
                 (!flag || !(mask >> (flag - 1u) & 1u));
    }
    return words;
}

/* The scratch register each deferrable operation leaves its result in. */
static int flag_value_register(unsigned opcode) {
    switch ((UsirOpcode)opcode) {
    case USIR_OP_ICMP_EQ: case USIR_OP_ICMP_ULT: case USIR_OP_CARRY_ADD:
    case USIR_OP_OVERFLOW_ADD: case USIR_OP_OVERFLOW_SUB:
        return 11;
    case USIR_OP_AUX_CARRY: case USIR_OP_PARITY8: case USIR_OP_EXTRACT_BIT:
        return 9;
    default:
        return -1;
    }
}

static void plan_late_flag_values(const UsirProgram *program, MachinePlan *plan) {
    uint8_t uses[SKR_AARCH64_MACHINE_MAX_SSA_VALUES + 1];
    const size_t count = program->value_count + 1;
    memset(uses, 0, count);
    memset(plan->late_def, 0, count * sizeof plan->late_def[0]);
    memset(plan->defined_at, 0, count * sizeof plan->defined_at[0]);
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        for (unsigned input = 0; input < instruction->input_count; ++input) {
            const UsirValue value = instruction->inputs[input];
            uses[value] = instruction->opcode == USIR_OP_SET_FLAG && !uses[value] ? 1 : 2;
        }
        if (instruction->result)
            plan->defined_at[instruction->result] = (uint32_t)index + 1u;
        if (flag_value_register(instruction->opcode) >= 0)
            plan->late_def[instruction->result] = (uint32_t)index + 1u;
    }
    for (size_t value = 0; value < count; ++value)
        if (uses[value] != 1) plan->late_def[value] = 0;
}

typedef struct FloatCode {
    uint32_t words[64];
    unsigned count;
    uint64_t exits;
} FloatCode;
static FloatCode float_code(const UsirInstruction *instruction);
static FloatCode xmm_code(const UsirInstruction *instruction, uint32_t *held);

/* The guest XMM registers that v16-v31 still hold after this instruction. Sizing
 * and emission both call it for every instruction, so they cannot disagree. */
static uint32_t xmm_held_step(uint32_t held, const UsirInstruction *instruction) {
    switch ((UsirOpcode)instruction->opcode) {
    case USIR_OP_XMM_OP:
        (void)xmm_code(instruction, &held);
        return held;
    case USIR_OP_XMM_SET: /* written through a general register */
        return held & ~(UINT32_C(1) << (instruction->auxiliary & 15u));
    case USIR_OP_XMM_LOAD: /* the new value is read after any refill call */
        return instruction->auxiliary & USIR_XMM_LOAD_SCRATCH
                   ? 0 : UINT32_C(1) << USIR_XMM_REGISTER(instruction->reserved);
    case USIR_OP_XMM_GET:
    case USIR_OP_CONSTANT: case USIR_OP_GET_REGISTER: case USIR_OP_SET_REGISTER:
    case USIR_OP_GET_REGISTER_SLICE: case USIR_OP_SET_REGISTER_SLICE:
    case USIR_OP_GET_FLAG: case USIR_OP_SET_FLAG: case USIR_OP_UNDEFINE_FLAG:
    case USIR_OP_IADD: case USIR_OP_ISUB: case USIR_OP_IAND: case USIR_OP_IOR:
    case USIR_OP_IXOR: case USIR_OP_SHL: case USIR_OP_LSHR: case USIR_OP_ASHR:
    case USIR_OP_ICMP_EQ: case USIR_OP_ICMP_ULT: case USIR_OP_SELECT:
    case USIR_OP_CARRY_ADD: case USIR_OP_OVERFLOW_ADD: case USIR_OP_OVERFLOW_SUB:
    case USIR_OP_AUX_CARRY: case USIR_OP_PARITY8: case USIR_OP_EXTRACT_BIT:
    case USIR_OP_ZERO_EXTEND: case USIR_OP_SIGN_EXTEND: case USIR_OP_SEGMENT_BASE:
    case USIR_OP_SIDE_EXIT_IF:
        return held;
    default: /* anything that may call out, or writes the file another way */
        return 0;
    }
}

#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
/* Whether `value`, defined before instruction `use`, is a constant below `bound`. */
static int constant_below(const UsirProgram *program, size_t use, UsirValue value,
                          uint64_t bound) {
    while (use--) {
        const UsirInstruction *definition = &program->instructions[use];
        if (definition->result == value)
            return definition->opcode == USIR_OP_CONSTANT && definition->immediate < bound;
    }
    return 0;
}
#endif

#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
/* Whether `value` as instruction `use` sees it is always below `bound`: a
 * constant, something masked by one, or a choice between two such. x86 masks a
 * count in CL, so the shifts it lifts to are all of these. */
static int value_below(const UsirProgram *program, size_t use, UsirValue value,
                       uint64_t bound, unsigned depth) {
    while (use--) {
        const UsirInstruction *definition = &program->instructions[use];
        if (definition->result != value) continue;
        if (definition->opcode == USIR_OP_CONSTANT) return definition->immediate < bound;
        if (definition->opcode == USIR_OP_IAND)
            return constant_below(program, use, definition->inputs[0], bound) ||
                   constant_below(program, use, definition->inputs[1], bound);
        if (definition->opcode == USIR_OP_SELECT && depth)
            return value_below(program, use, definition->inputs[1], bound, depth - 1u) &&
                   value_below(program, use, definition->inputs[2], bound, depth - 1u);
        return 0;
    }
    return 0;
}
#endif

/* Whether the shift at `index` needs no check of its count. */
static int shift_bounded(const UsirProgram *program, size_t index) {
#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
    const UsirInstruction *instruction = &program->instructions[index];
    return value_below(program, index, instruction->inputs[1], instruction->type.bits, 2);
#else
    (void)program;
    (void)index;
    return 0;
#endif
}

/* The count of a shift by a constant in range, or -1: it needs no check and
 * fits in the shift instruction itself. */
static int shift_immediate(const UsirProgram *program, size_t index) {
#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
    const UsirInstruction *instruction = &program->instructions[index];
    const UsirValue count = instruction->inputs[1];
    if (!constant_below(program, index, count, instruction->type.bits)) return -1;
    while (index--)
        if (program->instructions[index].result == count)
            return (int)program->instructions[index].immediate;
#else
    (void)program;
    (void)index;
#endif
    return -1;
}

/* Nothing is held in most code, and only two operations start to hold. */
static inline uint32_t xmm_held_after(uint32_t held, const UsirInstruction *instruction) {
    if (!AARCH64_STATIC_REGS ||
        (!held && instruction->opcode != USIR_OP_XMM_OP &&
         instruction->opcode != USIR_OP_XMM_LOAD))
        return 0;
    return xmm_held_step(held, instruction);
}

#if AARCH64_GROUP_ACCESS
/* A value as a root value plus a constant; a root of 0 marks a constant.  Eight
 * bytes, so that the pass over a block stays in the cache; an offset that does
 * not fit is not tracked. */
typedef struct Offset {
    uint32_t root;
    int32_t add;
} Offset;

static int offset_sum(Offset *out, uint32_t root, int64_t add) {
    if (add < INT32_MIN || add > INT32_MAX) return 0;
    *out = (Offset){root, (int32_t)add};
    return 1;
}

static void plan_access_groups(const UsirProgram *program, MachinePlan *plan) {
    /* Most blocks have little to group, and translation time counts: look first
     * for three accesses of one kind with no other between them (two is not worth
     * the pass), and for where the last access is. */
    size_t end = 0;
    int worth = 0;
    for (size_t index = 0, previous = 0, run = 0; index < program->instruction_count; ++index) {
        const unsigned op = program->instructions[index].opcode;
        if (op != USIR_OP_GUEST_LOAD && op != USIR_OP_GUEST_STORE) continue;
        run = op == previous ? run + 1 : 1;
        worth |= run >= 3;
        previous = op;
        end = index + 1;
    }
    if (!worth) return;
    Offset value[SKR_AARCH64_MACHINE_MAX_SSA_VALUES + 1];
    Offset held[32];
    uint32_t fresh = SKR_AARCH64_MACHINE_MAX_SSA_VALUES;
    for (unsigned r = 0; r < 32; ++r) held[r] = (Offset){++fresh, 0};

    /* The run being collected. */
    uint32_t first = 0, last = 0, members = 0, opcode = 0, root = 0;
    uint64_t guarded = 0;
    int64_t base = 0;
    int64_t low = 0, high = 0;
#define CLOSE()                                                                     \
    do {                                                                            \
        if (members > 1 && plan->group_count < AARCH64_GROUP_LIMIT)                 \
            plan->groups[plan->group_count++] = (AccessGroup){                      \
                first, last, (uint32_t)-low, (uint32_t)(high - low)};               \
        members = 0;                                                                \
    } while (0)
    for (size_t index = 0; index < end; ++index) {
        const UsirInstruction *i = &program->instructions[index];
        if (i->result) value[i->result] = (Offset){(uint32_t)i->result, 0};
        switch ((UsirOpcode)i->opcode) {
        case USIR_OP_CONSTANT:
            if ((int64_t)i->immediate >= INT32_MIN && (int64_t)i->immediate <= INT32_MAX)
                value[i->result] = (Offset){0, (int32_t)i->immediate};
            break;
        case USIR_OP_GET_REGISTER:
            if (i->type.bits == 64) value[i->result] = held[i->auxiliary & 31u];
            break;
        case USIR_OP_SET_REGISTER:
            held[i->auxiliary & 31u] = value_type(program, i->inputs[0]).bits == 64
                                           ? value[i->inputs[0]] : (Offset){++fresh, 0};
            break;
        case USIR_OP_SET_REGISTER_SLICE:
            held[i->auxiliary & 31u] = (Offset){++fresh, 0};
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB: {
            const Offset a = value[i->inputs[0]], b = value[i->inputs[1]];
            if (i->type.bits != 64) break;
            if (i->opcode == USIR_OP_IADD && !b.root)
                offset_sum(&value[i->result], a.root, (int64_t)a.add + b.add);
            else if (i->opcode == USIR_OP_IADD && !a.root)
                offset_sum(&value[i->result], b.root, (int64_t)a.add + b.add);
            else if (i->opcode == USIR_OP_ISUB && !b.root)
                offset_sum(&value[i->result], a.root, (int64_t)a.add - b.add);
            break;
        }
        case USIR_OP_GUEST_LOAD:
        case USIR_OP_GUEST_STORE: {
            const int store = i->opcode == USIR_OP_GUEST_STORE;
            if (!store && i->auxiliary & (USIR_GUEST_LOAD_WRITE | USIR_GUEST_LOAD_CANONICAL)) {
                CLOSE();
                break;
            }
            const unsigned bytes = machine_memory_bytes(
                store ? value_type(program, i->inputs[1]) : i->type);
            const Offset at = value[i->inputs[0]];
            const uint64_t guard = store ? guest_store_guarded(i) : 0;
            if (members && i->opcode == opcode && at.root == root && guard == guarded) {
                const int64_t d = (int64_t)at.add - base;
                const int64_t l = d < low ? d : low;
                const int64_t h = d + (int64_t)bytes > high ? d + (int64_t)bytes : high;
                if (d > -AARCH64_GROUP_SPAN && d < AARCH64_GROUP_SPAN &&
                    h - l <= AARCH64_GROUP_SPAN) {
                    low = l, high = h, last = (uint32_t)index, ++members;
                    break;
                }
            }
            CLOSE();
            first = last = (uint32_t)index, members = 1, opcode = i->opcode;
            root = at.root, base = at.add, guarded = guard, low = 0, high = bytes;
            break;
        }
        case USIR_OP_LOAD:
        case USIR_OP_STORE:
        case USIR_OP_ATOMIC_RMW:
        case USIR_OP_FENCE:
        case USIR_OP_XMM_LOAD:
        case USIR_OP_XMM_STORE:
            CLOSE();
            break;
        default: /* computes a value or a flag; registers change only above */
            break;
        }
    }
    CLOSE();
#undef CLOSE
}
#endif

/* The group the access at `index` belongs to, or NULL. */
static const AccessGroup *access_group(const MachinePlan *plan, const UsirProgram *program,
                                       size_t index) {
    for (unsigned g = 0; g < plan->group_count; ++g) {
        const AccessGroup *group = &plan->groups[g];
        if (index >= group->first && index <= group->last &&
            program->instructions[index].opcode == program->instructions[group->first].opcode)
            return group;
    }
    return NULL;
}

/* What emit_group_access writes: the words in the block, and in `side` those on
 * the side path ahead of the refill. */
static size_t group_words(const UsirProgram *program, const AccessGroup *group, size_t index,
                          unsigned bytes, size_t *side) {
    const UsirInstruction *instruction = &program->instructions[index];
    const int store = instruction->opcode == USIR_OP_GUEST_STORE;
    const int head = index == group->first;
    *side = (head ? 1u : 0u) +
            (store ? constant_word_count(guest_store_guarded(instruction), 64) + 3 : 0) + 1 +
            skr_aarch64_tlb_probe_words(bytes) + 1;
    if (!head) return 3;
    size_t words = 1 + 1 + skr_aarch64_tlb_probe_words(group->span) - 1 + 1 + 1;
    if (store)
        words += constant_word_count(guest_store_guarded(instruction) - (group->span - 1u), 64) + 3;
    return words;
}

static SkrAarch64EmitStatus preflight_machine(
    const UsirProgram *program, SkrAarch64EmitResult *result,
    MachinePlan *plan) {
    char validation_error[192];
    UsirStatus validation =
        usir_validate(program, validation_error, sizeof validation_error);
    if (validation != USIR_STATUS_OK) {
        return fail_emit_detail(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                                USIR_OP_INVALID, "invalid USIR: ", validation_error, 160);
    }
    if (program->value_count > SKR_AARCH64_MACHINE_MAX_SSA_VALUES)
        return fail_emit(result, SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,
                         SIZE_MAX, USIR_OP_INVALID,
                         "stateful SSA spill budget is exhausted");

    memset(plan, 0, offsetof(MachinePlan, late_def));
#if AARCH64_GROUP_ACCESS
    plan_access_groups(program, plan);
#endif
    plan_late_flag_values(program, plan);
    plan->program = program;
    /* With static registers the trampoline reserves the slots once. */
    plan->frame_size = AARCH64_STATIC_REGS ? 0 : (program->value_count * 8 + 15) & ~(size_t)15;
    plan->adjust_words = stack_adjust_word_count(plan->frame_size);
    size_t words = 3 + plan->adjust_words;
#if AARCH64_LAZY_FLAGS
    plan->lazy = lazy_block(plan);
    if (plan->lazy < 0) {
        words += LAZY_ENTRY_WORDS + LAZY_COLD_WORDS;
        plan->cold_words += LAZY_COLD_WORDS;
    }
#endif
    PendingFlags pending = {0, {0}}; /* mirrors the emission loop */
    uint32_t xmm_held = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        UsirOpcode opcode = (UsirOpcode)instruction->opcode;
        const uint32_t xmm_before = xmm_held;
        size_t emitted = 0;
        if (!skr_aarch64_machine_opcode_is_supported(opcode)) {
            return fail_emit_detail(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE, index,
                                    opcode, "unsupported stateful USIR opcode ", usir_opcode_name(opcode),
                                    SIZE_MAX);
        }
        xmm_held = xmm_held_after(xmm_held, instruction);

        if (!drops_pending_auxiliary(instruction, &pending) &&
            opcode != USIR_OP_SET_FLAG && !keeps_flags_pending(opcode) &&
            !flags_wait_for_exit(opcode)) {
            words += flag_flush_words(&pending, plan);
            pending.mask = 0;
        }
        const size_t exit_flush =
            flags_wait_for_exit(opcode) ? flag_flush_words(&pending, plan) : 0;
        /* A dispatch ends the block: it writes the flags on the paths that need them. */
        if (opcode == USIR_OP_DISPATCH || opcode == USIR_OP_DISPATCH_IF) pending.mask = 0;

        switch (opcode) {
        case USIR_OP_CONSTANT:
            if (!machine_scalar(instruction->type) &&
                !machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful constant type is not i1/i8/i16/i32/i64");
            emitted = constant_word_count(
                          instruction->immediate &
                              machine_value_mask(instruction->type),
                          machine_register_width(instruction->type)) +
                      1;
            break;
        case USIR_OP_GET_REGISTER:
            if (!scalar_width(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful register read type is not i32/i64");
            emitted = 2;
            break;
        case USIR_OP_SET_REGISTER:
            if (!scalar_width(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful register write type is not i32/i64");
            emitted = 2;
            break;
        case USIR_OP_SEGMENT_BASE:
            emitted = 2;
            break;
        case USIR_OP_GET_REGISTER_SLICE:
            emitted = AARCH64_STATIC_REGS ? 2 : 3;
            break;
        case USIR_OP_ZERO_EXTEND:
            emitted = 3;
            break;
        case USIR_OP_SIGN_EXTEND:
            emitted = instruction->type.bits == 16 ? 4 : 3;
            break;
        case USIR_OP_SET_REGISTER_SLICE:
            emitted = AARCH64_STATIC_REGS ? 2 : 4;
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            if (!machine_memory_bytes(instruction->type))
                return unsupported_machine_type(result, index, opcode,
                                                "stateful shift requires i8/i16/i32/i64");
        {
            const int checked = !shift_bounded(program, index);
            emitted = (shift_immediate(program, index) >= 0 ? 3 : checked ? 7 : 4) +
                      (instruction->type.bits < 32 ? 1 + (opcode == USIR_OP_ASHR) : 0);
            if (checked) plan->has_undefined_exit = 1;
            break;
        }
        case USIR_OP_GET_FLAG:
            if (!machine_i1(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful flag read type is not i1");
            emitted = 6;
            plan->has_undefined_exit = 1;
            break;
        case USIR_OP_SET_FLAG:
            pending.mask |= 1u << instruction->auxiliary;
            pending.value[instruction->auxiliary] = instruction->inputs[0];
            break;
        case USIR_OP_SET_FLAG_IF:
            emitted = AARCH64_MACHINE_SET_FLAG_WORDS;
            if (opcode == USIR_OP_SET_FLAG_IF)
                emitted += AARCH64_MACHINE_FLAG_GUARD_WORDS;
            break;
        case USIR_OP_UNDEFINE_FLAG:
            emitted = undefine_run_words(undefine_run(program, index));
            break;
        case USIR_OP_UNDEFINE_FLAG_IF:
            emitted = AARCH64_MACHINE_UNDEFINE_FLAG_WORDS + AARCH64_MACHINE_FLAG_GUARD_WORDS;
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
            if (!machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful arithmetic type is not i8/i16/i32/i64");
            emitted = 4 + (instruction->type.bits < 32);
            break;
        case USIR_OP_UMULH:
        case USIR_OP_SMULH:
        case USIR_OP_UDIV:
        case USIR_OP_SDIV:
            if (instruction->type.bits != 64)
                return unsupported_machine_type(result, index, opcode,
                                                "multiply-high and divide are i64 only");
            emitted = 4;
            break;
        case USIR_OP_IMUL:
            if (!scalar_width(instruction->type) && machine_memory_bytes(instruction->type) != 2)
                return unsupported_machine_type(result, index, opcode,
                                                "stateful multiply type is not i16/i32/i64");
            emitted = 4 + (instruction->type.bits == 16);
            break;
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            if (!machine_scalar(instruction->type) && !machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "unsupported stateful logical type");
            emitted = 4;
            break;
        case USIR_OP_ICMP_EQ:
        case USIR_OP_ICMP_ULT:
        case USIR_OP_CARRY_ADD: {
            const UsirType operand = value_type(program, instruction->inputs[0]);
            if (!machine_i1(instruction->type) || !machine_memory_bytes(operand))
                return unsupported_machine_type(
                    result, index, opcode,
                    "unsupported stateful comparison or carry type");
            emitted = 5;
            break;
        }
        case USIR_OP_SELECT:
            if (!machine_memory_bytes(instruction->type))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful select type is not i8/i16/i32/i64");
            emitted = 6;
            break;
        case USIR_OP_OVERFLOW_ADD:
        case USIR_OP_OVERFLOW_SUB: {
            const UsirType operand = value_type(program, instruction->inputs[0]);
            if (!machine_i1(instruction->type) || !machine_memory_bytes(operand))
                return unsupported_machine_type(
                    result, index, opcode,
                    "unsupported stateful overflow type");
            emitted = 8;
            break;
        }
        case USIR_OP_AUX_CARRY:
            if (!machine_i1(instruction->type) ||
                !machine_memory_bytes(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful auxiliary-carry operands are not i8/i16/i32/i64");
            emitted = 7;
            break;
        case USIR_OP_PARITY8:
            if (!machine_i1(instruction->type) ||
                !machine_memory_bytes(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful parity operand is not i8/i16/i32/i64");
            emitted = 8;
            break;
        case USIR_OP_CTZ:
        case USIR_OP_CLZ:
            if (instruction->type.bits != 64 ||
                value_type(program, instruction->inputs[0]).bits != 64)
                return unsupported_machine_type(result, index, opcode,
                                                "bit counts are i64 only");
            emitted = opcode == USIR_OP_CTZ ? 4 : 3;
            break;
        case USIR_OP_EXTRACT_BIT:
            if (!machine_i1(instruction->type) ||
                !machine_memory_bytes(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful bit extraction requires an i8/i16/i32/i64 operand");
            emitted = 3;
            break;
        case USIR_OP_LOAD: {
            unsigned bytes = machine_memory_bytes(instruction->type);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || !scalar_width(address))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful load requires i32/i64 address and i8/i16/i32/i64 value");
            emitted = 18 + 2 * bytes + (address.bits == 64 && bytes > 1 ? 3 : 0);
            plan->has_memory_fault_exit = 1;
            break;
        }
        case USIR_OP_GUEST_LOAD: {
            unsigned bytes = machine_memory_bytes(instruction->type);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || address.bits != 64 || !(instruction->auxiliary & 0xffffu))
                return unsupported_machine_type(
                    result, index, opcode,
                    "guest load requires i64 address and i8/i16/i32/i64 value");
            /* address, table, probe, load, result; out of line: refill and the
             * side exit (pc, store pc, count, store count, exited, store,
             * epilogue). */
            size_t cold = AARCH64_GUEST_REFILL_WORDS + guest_exit_words(instruction, plan) + exit_flush;
            const AccessGroup *group = access_group(plan, program, index);
            if (group) {
                size_t side = 0;
                emitted = 1 + group_words(program, group, index, bytes, &side) + 2 +
                          AARCH64_GUEST_ORDER_WORDS;
                cold += side;
                emitted += cold;
            } else {
                emitted = 2 + skr_aarch64_tlb_probe_words(bytes) + 2 + AARCH64_GUEST_ORDER_WORDS +
                          (instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL ? 3 : 0) + cold;
                if (instruction->auxiliary & USIR_GUEST_LOAD_WRITE)
                    emitted += constant_word_count(guest_store_guarded(instruction), 64) + 3;
            }
            plan->cold_words += cold;
            break;
        }
        case USIR_OP_GUEST_STORE: {
            UsirType stored = value_type(program, instruction->inputs[1]);
            unsigned bytes = machine_memory_bytes(stored);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || address.bits != 64 || !(instruction->auxiliary & 0xffffu))
                return unsupported_machine_type(
                    result, index, opcode,
                    "guest store requires i64 address and i8/i16/i32/i64 value");
            /* address, guard constant, sub, cmp, branch, table, probe, value,
             * store; out of line: refill and the side exit. */
            size_t cold = AARCH64_GUEST_REFILL_WORDS + guest_exit_words(instruction, plan) + exit_flush;
            const AccessGroup *group = access_group(plan, program, index);
            if (group) {
                size_t side = 0;
                emitted = 1 + group_words(program, group, index, bytes, &side) + 2 +
                          AARCH64_GUEST_ORDER_WORDS;
                cold += side;
                emitted += cold;
            } else {
                emitted = 1 + constant_word_count(guest_store_guarded(instruction), 64) + 3 +
                          1 + skr_aarch64_tlb_probe_words(bytes) + 2 + AARCH64_GUEST_ORDER_WORDS +
                          cold;
            }
            plan->cold_words += cold;
            break;
        }
        case USIR_OP_XMM_LOAD:
        case USIR_OP_XMM_STORE: {
            const int store = opcode == USIR_OP_XMM_STORE;
            const size_t cold = AARCH64_GUEST_REFILL_WORDS + guest_exit_words(instruction, plan) + exit_flush;
            const size_t align = instruction->reserved & USIR_XMM_ALIGNED ? 2 : 0;
            /* address, table, probe, [order], then pointer and two moves. */
            emitted = 1 + align + 1 + skr_aarch64_tlb_probe_words(16) + AARCH64_GUEST_ORDER_WORDS +
                      3 + cold;
            if (store)
                emitted += constant_word_count(xmm_store_guarded(instruction), 64) + 3;
            plan->cold_words += cold;
            break;
        }
        case USIR_OP_XMM_OP: {
            uint32_t held = xmm_before;
            emitted = xmm_code(instruction, AARCH64_STATIC_REGS ? &held : NULL).count;
            break;
        }
        case USIR_OP_XMM_FLOAT:
        case USIR_OP_XMM_FLOAT_VALUE: {
            const FloatCode code = float_code(instruction);
            const size_t cold = guest_exit_words(instruction, plan) + exit_flush;
            emitted = code.count + cold;
            plan->cold_words += cold;
            break;
        }
        case USIR_OP_XMM_GET: {
            const unsigned lane = instruction->auxiliary >> 8;
            emitted = !lane ? 3 : lane == 1 ? 10 : lane == 4 ? 8 : 7;
            if (lane && (xmm_before >> USIR_XMM_REGISTER(instruction->auxiliary) & 1u))
                --emitted; /* no load */
            break;
        }
        case USIR_OP_XMM_SET:
            emitted = value_type(program, instruction->inputs[0]).bits == 32 ? 4 : 3;
            break;
        case USIR_OP_STORE: {
            UsirType stored =
                value_type(program, instruction->inputs[1]);
            unsigned bytes = machine_memory_bytes(stored);
            UsirType address = value_type(program, instruction->inputs[0]);
            if (!bytes || !scalar_width(address))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful store requires i32/i64 address and i8/i16/i32/i64 value");
            emitted = 18 + 2 * bytes + (address.bits == 64 && bytes > 1 ? 3 : 0);
            plan->has_memory_fault_exit = 1;
            break;
        }
        case USIR_OP_SIDE_EXIT_IF:
            if (!machine_i1(value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(result, index, opcode,
                                                "side exit requires an i1 condition");
        {
            /* Condition and branch; the exit is a side path. */
            size_t exit_words =
                guest_exit_words(instruction, plan) + exit_flush +
                ((instruction->auxiliary & 0xffffu) == SKR_X64_FIRST_SITE
                     ? 0 : AARCH64_CHAIN_LINK_WORDS +
                           (exit_flush ? elided_exit_words(
                                constant_word_count(instruction->immediate, 64), plan) : 0));
#if AARCH64_DIRECT_LINKS
            if ((instruction->auxiliary & 0xffffu) != SKR_X64_FIRST_SITE)
                exit_words = static_exit_words(instruction->immediate, 1) +
                             (exit_flush ? exit_flush + AARCH64_STATIC_ELIDED_WORDS : 0);
#endif
            emitted = 2 + exit_words;
            plan->cold_words += exit_words;
            break;
        }
        case USIR_OP_DISPATCH:
            if (!scalar_width(
                    value_type(program, instruction->inputs[0])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful dispatch target type is not i32/i64");
            emitted = 6 + AARCH64_RET_EXTRA + plan->adjust_words + AARCH64_CHAIN_COUNT_WORDS +
                      AARCH64_CHAIN_LINK_WORDS +
                      (exit_flush ? exit_flush + elided_exit_words(1, plan) : 0);
#if AARCH64_DIRECT_LINKS
            {
                const UsirInstruction *fixed =
                    constant_definition(program, index, instruction->inputs[0]);
                if (fixed)
                    emitted = static_exit_words(constant_value(fixed), 0) +
                              (exit_flush ? exit_flush + AARCH64_STATIC_ELIDED_WORDS : 0);
#if AARCH64_RETURN_CACHE
                if (fixed && instruction->auxiliary & USIR_DISPATCH_CALL)
                    emitted = exit_flush + static_call_words(constant_value(fixed),
                                                             instruction->immediate);
                else if (!fixed && instruction->auxiliary & USIR_DISPATCH_CALL)
                    emitted = 6 + AARCH64_RET_EXTRA + plan->adjust_words +
                              AARCH64_CHAIN_COUNT_WORDS + AARCH64_CHAIN_LINK_WORDS + exit_flush +
                              push_words(instruction->immediate) + 1 +
                              static_exit_words(instruction->immediate, 0);
                else if (!fixed && instruction->auxiliary & USIR_DISPATCH_RETURN)
                    emitted += AARCH64_RETURN_WORDS -
                               (exit_flush ? elided_exit_words(1, plan) : 0);
#endif
            }
#endif
#ifdef SKR_X64_SYSCALL_EXIT
            if (instruction->auxiliary & USIR_DISPATCH_SYSCALL)
                emitted = exit_flush + 7 + AARCH64_RET_EXTRA + plan->adjust_words +
                          AARCH64_CHAIN_COUNT_WORDS;
#endif
            if (instruction->auxiliary & USIR_DISPATCH_STRING) {
#if AARCH64_STRING_EXITS
                const UsirInstruction *next =
                    constant_definition(program, index, instruction->inputs[0]);
                if (!next || !(instruction->auxiliary & 0xfffu))
                    return unsupported_machine_type(result, index, opcode,
                                                    "string dispatch needs a fixed target");
                const UsirInstruction side = string_side_exit(instruction);
                emitted = exit_flush + AARCH64_STRING_CALL_WORDS + guest_exit_words(&side, plan) +
                          static_exit_words(constant_value(next), 0);
#else
                return unsupported_machine_type(result, index, opcode,
                                                "string dispatch is not built in");
#endif
            }
            break;
        case USIR_OP_DISPATCH_IF:
            if (!machine_i1(
                    value_type(program, instruction->inputs[0])) ||
                !scalar_width(
                    value_type(program, instruction->inputs[1])))
                return unsupported_machine_type(
                    result, index, opcode,
                    "stateful conditional dispatch types are invalid");
            emitted = 10 + AARCH64_RET_EXTRA + plan->adjust_words + AARCH64_CHAIN_COUNT_WORDS +
                      AARCH64_CHAIN_LINK_WORDS +
                      (exit_flush ? exit_flush + elided_exit_words(5, plan) : 0);
#if AARCH64_DIRECT_LINKS
            {
                const UsirInstruction *taken =
                    constant_definition(program, index, instruction->inputs[1]);
                const UsirInstruction *other =
                    constant_definition(program, index, instruction->inputs[2]);
                if (taken && other)
                    emitted = 2 + static_exit_words(constant_value(taken), 0) +
                              static_exit_words(constant_value(other), 0) +
                              (exit_flush ? 2 + 2 * AARCH64_STATIC_ELIDED_WORDS + 1 + exit_flush
                                          : 0);
            }
#endif
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, opcode,
                             "unsupported stateful USIR opcode");
        }
        if (flag_value_register(opcode) >= 0 && plan->late_def[instruction->result]) {
            plan->late_words[instruction->result] = (uint8_t)(emitted - 1); /* no store */
            emitted = 0;
        }
        if (!add_words(&words, emitted) || words > SIZE_MAX / 4)
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, index,
                             opcode, "generated code size overflows size_t");
    }
    words += flag_flush_words(&pending, plan);
    /* words counts the cold side paths too; they are placed after the error
     * epilogues, so those begin where the hot part ends. */
    if (plan->has_undefined_exit) {
        plan->undefined_error_offset = (words - plan->cold_words) * 4;
        if (!add_words(&words, plan->adjust_words + 2 + AARCH64_RET_EXTRA))
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM,
                             SIZE_MAX, USIR_OP_INVALID,
                             "generated code size overflows size_t");
    }
    if (plan->has_memory_fault_exit) {
        plan->memory_fault_offset = (words - plan->cold_words) * 4;
        if (!add_words(&words, plan->adjust_words + 2 + AARCH64_RET_EXTRA))
            return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM,
                             SIZE_MAX, USIR_OP_INVALID,
                             "generated code size overflows size_t");
    }
    if (words > AARCH64_MAX_BRANCH_WORDS)
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                         USIR_OP_INVALID,
                         "generated code exceeds AArch64 branch range");
    plan->total_words = words;
    result->code_size = words * 4;
    result->instruction_count = words;
    return SKR_AARCH64_EMIT_OK;
}

static uint32_t memory_unsigned_word(uint32_t opcode, unsigned target,
                                     unsigned base_register,
                                     size_t byte_offset, unsigned scale) {
    return opcode | (uint32_t)(byte_offset >> scale) << 10 |
           (uint32_t)base_register << 5 | (uint32_t)target;
}

/* Back to the trampoline, from a machine block (x17 holds the machine). */
static void emit_machine_ret(uint8_t *output, size_t *offset) {
#if AARCH64_RETURN_CACHE
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 30, 17,
                                   (unsigned)offsetof(UsirMachine, host_return), 3));
#endif
    emit_word(output, offset, UINT32_C(0xd65f03c0)); /* ret */
}


static size_t spill_offset(UsirValue value) {
    return ((size_t)value - 1) * 8;
}

static void emit_spill_load(uint8_t *output, size_t *offset,
                            unsigned target, UsirValue value) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), target, 31,
                                   spill_offset(value), 3));
}

static void emit_spill_store(uint8_t *output, size_t *offset,
                             unsigned source, UsirValue value) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), source, 31,
                                   spill_offset(value), 3));
}

static void emit_stack_adjust(uint8_t *output, size_t *offset,
                              size_t frame_size, int subtract) {
    size_t remaining = frame_size;
    uint32_t base = subtract ? UINT32_C(0xd1000000)
                             : UINT32_C(0x91000000);
    while (remaining) {
        unsigned chunk = remaining > AARCH64_STACK_ADJUST_CHUNK
                             ? AARCH64_STACK_ADJUST_CHUNK
                             : (unsigned)remaining;
        emit_word(output, offset,
                  base | (uint32_t)chunk << 10 |
                      UINT32_C(31) << 5 | UINT32_C(31));
        remaining -= chunk;
    }
}

static uint32_t branch_word(size_t source_offset, size_t target_offset);
static void emit_machine_prologue(uint8_t *output, size_t *offset, size_t *cold,
                                  const MachinePlan *plan) {
    /* mov x17,x0 */
    emit_word(output, offset, UINT32_C(0xaa0003f1));
#if !AARCH64_LAZY_FLAGS
    (void)cold;
#else
    if (plan->lazy < 0) {
        /* ldr x9,[lazy_kind]; cbnz x9,<cold>, which calls the stub and returns. */
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                       (unsigned)offsetof(UsirMachine, lazy_kind), 3));
        const size_t back = *offset + 4;
        emit_word(output, offset,
                  UINT32_C(0xb5000009) | ((uint32_t)((*cold - *offset) / 4) & 0x7ffffu) << 5);
        emit_word(output, cold,
                  memory_unsigned_word(UINT32_C(0xf9000000), 30, 17,
                                       (unsigned)offsetof(UsirMachine, lazy_lr), 3));
        emit_word(output, cold,
                  memory_unsigned_word(UINT32_C(0xf9400000), 16, 17,
                                       (unsigned)offsetof(UsirMachine, flags_stub), 3));
        emit_word(output, cold, UINT32_C(0xd63f0200)); /* blr x16 */
        emit_word(output, cold,
                  memory_unsigned_word(UINT32_C(0xf9400000), 30, 17,
                                       (unsigned)offsetof(UsirMachine, lazy_lr), 3));
        emit_word(output, cold, branch_word(*cold, back));
    }
#endif
    /* Two stores although one str xzr would do: on the Cortex-A57 the shorter
     * block placed the loads and stores loops of memory benchmarks so that
     * they ran 20% slower. */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 31, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 31, 17,
                                   AARCH64_MACHINE_EXCEPTION_OFFSET, 2));
    emit_stack_adjust(output, offset, plan->frame_size, 1);
}

static void emit_machine_constant(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    UsirInstruction temporary = *instruction;
    temporary.result = 9;
    temporary.type =
        usir_type_integer(machine_register_width(instruction->type));
    temporary.immediate &= machine_value_mask(instruction->type);
    emit_constant(output, offset, &temporary);
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_get_register(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    size_t register_offset =
        (size_t)instruction->auxiliary * sizeof(uint64_t);
    unsigned wide = instruction->type.bits == 64;
#if AARCH64_STATIC_REGS
    (void)register_offset;
    emit_word(output, offset, move_word(9, guest_home[instruction->auxiliary & 15u], (int)wide));
#else
    emit_word(output, offset,
              memory_unsigned_word(wide ? UINT32_C(0xf9400000)
                                        : UINT32_C(0xb9400000),
                                   9, 17, register_offset, 2 + wide));
#endif
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_set_register(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    size_t register_offset =
        (size_t)instruction->auxiliary * sizeof(uint64_t);
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
#if AARCH64_STATIC_REGS
    (void)register_offset;
    emit_word(output, offset, move_word(guest_home[instruction->auxiliary & 15u], 9, 1));
#else
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   register_offset, 3));
#endif
}

static uint32_t ubfm_word(unsigned bits, unsigned destination,
                          unsigned source, unsigned immediate_rotate,
                          unsigned immediate_mask) {
    uint32_t base = bits == 64 ? UINT32_C(0xd3400000)
                               : UINT32_C(0x53000000);
    return base | (uint32_t)immediate_rotate << 16 |
           (uint32_t)immediate_mask << 10 |
           (uint32_t)source << 5 | (uint32_t)destination;
}

static void emit_integer_extension(uint8_t *output, size_t *offset,
                                    const UsirInstruction *instruction,
                                    unsigned destination, unsigned source, unsigned bits) {
    const unsigned result_bits = instruction->type.bits;
    if (instruction->opcode == USIR_OP_ZERO_EXTEND) {
        /* A W write also clears the upper half of its X register. */
        emit_word(output, offset, ubfm_word(32, destination, source, 0, bits - 1));
        return;
    }
    const unsigned width = result_bits == 64 ? 64 : 32;
    /* SBFM uses the same fields as UBFM with bit 30 clear. */
    emit_word(output, offset, ubfm_word(width, destination, source, 0, bits - 1) &
                              ~UINT32_C(0x40000000));
    if (result_bits == 16)
        emit_word(output, offset, ubfm_word(32, destination, destination, 0, 15));
}

static void emit_machine_get_register_slice(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    const size_t reg = (size_t)instruction->auxiliary * sizeof(uint64_t);
    const unsigned low = (unsigned)instruction->immediate;
#if AARCH64_STATIC_REGS
    (void)reg;
    emit_word(output, offset, ubfm_word(64, 9, guest_home[instruction->auxiliary & 15u], low,
                                        low + instruction->type.bits - 1));
#else
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 9, 17, reg, 3));
    emit_word(output, offset, ubfm_word(64, 9, 9, low, low + instruction->type.bits - 1));
#endif
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_set_register_slice(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction, unsigned bits) {
    const size_t reg = (size_t)instruction->auxiliary * sizeof(uint64_t);
    const unsigned rotate = (64u - (unsigned)instruction->immediate) & 63u;
#if AARCH64_STATIC_REGS
    (void)reg;
    emit_spill_load(output, offset, 10, instruction->inputs[0]);
    emit_word(output, offset, UINT32_C(0xb3400000) | rotate << 16 | (bits - 1) << 10 |
                                UINT32_C(10) << 5 | guest_home[instruction->auxiliary & 15u]);
#else
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 9, 17, reg, 3));
    emit_spill_load(output, offset, 10, instruction->inputs[0]);
    emit_word(output, offset, UINT32_C(0xb3400000) | rotate << 16 | (bits - 1) << 10 |
                                UINT32_C(10) << 5 | 9u); /* bfi x9,x10,#low,#bits */
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9000000), 9, 17, reg, 3));
#endif
}

static uint32_t branch_word(size_t source_offset, size_t target_offset) {
    int64_t displacement =
        ((int64_t)target_offset - (int64_t)source_offset) / 4;
    return UINT32_C(0x14000000) |
           ((uint32_t)displacement & UINT32_C(0x03ffffff));
}

static void emit_machine_get_flag(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan) {
    unsigned flag = instruction->auxiliary;
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
    /* tbnz x9,#flag,+8 skips the branch to the shared error epilogue. */
    emit_word(output, offset,
              UINT32_C(0x37000000) | (uint32_t)flag << 19 |
                  UINT32_C(2) << 5 | UINT32_C(9));
    emit_word(output, offset,
              branch_word(*offset, plan->undefined_error_offset));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_FLAGS_OFFSET, 3));
    emit_word(output, offset, ubfm_word(64, 9, 9, flag, flag));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_set_flag(
    uint8_t *output, size_t *offset, unsigned flag, UsirValue value) {
    emit_spill_load(output, offset, 9, value);
    /* flags and defined_flags are neighbours: ldp x10,x11,[x17,#flags] */
    emit_word(output, offset, UINT32_C(0xa9402e2a) |
                                  (uint32_t)(AARCH64_MACHINE_FLAGS_OFFSET / 8) << 15);
    /* bfi x10,x9,#flag,#1 */
    emit_word(output, offset,
              UINT32_C(0xb340012a) | ((64u - flag) & 63u) << 16);
    /* orr x11,x11,#(1 << flag) */
    emit_word(output, offset,
              UINT32_C(0xb240016b) | ((64u - flag) & 63u) << 16);
    /* stp x10,x11,[x17,#flags] */
    emit_word(output, offset, UINT32_C(0xa9002e2a) |
                                  (uint32_t)(AARCH64_MACHINE_FLAGS_OFFSET / 8) << 15);
}

static void emit_flag_value(uint8_t *output, size_t *offset, const UsirProgram *program,
                            const UsirInstruction *instruction);

/* x13/x14 hold flags/defined_flags: the deferred operations use x9-x11. */
static void emit_flag_flush(uint8_t *output, size_t *offset, PendingFlags *pending,
                            const UsirProgram *program, const MachinePlan *plan) {
    const unsigned mask = pending->mask;
    if (!mask) return;
#if AARCH64_LAZY_FLAGS
    if (plan->lazy == 1) {
        UsirValue a = 0, b = 0;
        const unsigned kind = lazy_pattern(plan, pending, &a, &b);
        emit_spill_load(output, offset, 9, a);
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                       (unsigned)offsetof(UsirMachine, lazy_a), 3));
        if (kind >> 8 != USIR_LAZY_LOGIC) {
            emit_spill_load(output, offset, 10, b);
            emit_word(output, offset,
                      memory_unsigned_word(UINT32_C(0xf9000000), 10, 17,
                                           (unsigned)offsetof(UsirMachine, lazy_b), 3));
        }
        emit_word(output, offset, UINT32_C(0x52800009) | kind << 5); /* movz w9,#kind */
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                       (unsigned)offsetof(UsirMachine, lazy_kind), 3));
        pending->mask = 0;
        return;
    }
#endif
    /* ldp x13,x14,[x17,#flags] */
    emit_word(output, offset, UINT32_C(0xa9403a2d) |
                                  (uint32_t)(AARCH64_MACHINE_FLAGS_OFFSET / 8) << 15);
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag) {
        if (!(mask >> flag & 1u)) continue;
        const UsirValue value = pending->value[flag];
        unsigned source = 9;
        if (plan->late_def[value]) {
            const UsirInstruction *instruction =
                &program->instructions[plan->late_def[value] - 1u];
            emit_flag_value(output, offset, program, instruction);
            *offset -= 4; /* drop the store to the stack slot */
            source = (unsigned)flag_value_register(instruction->opcode);
        } else {
            emit_spill_load(output, offset, 9, value);
        }
        /* bfi x13,x<source>,#flag,#1 */
        emit_word(output, offset,
                  UINT32_C(0xb340000d) | source << 5 | ((64u - flag) & 63u) << 16);
    }
    for (unsigned flag = 0; flag < USIR_FLAG_COUNT; ++flag) {
        if (!(mask >> flag & 1u) || (flag && (mask >> (flag - 1u) & 1u))) continue;
        unsigned length = 1;
        while (flag + length < USIR_FLAG_COUNT && (mask >> (flag + length) & 1u)) ++length;
        /* orr x14,x14,#run */
        emit_word(output, offset, UINT32_C(0xb24001ce) | ((64u - flag) & 63u) << 16 |
                                      (length - 1u) << 10);
    }
    /* stp x13,x14,[x17,#flags] */
    emit_word(output, offset, UINT32_C(0xa9003a2d) |
                                  (uint32_t)(AARCH64_MACHINE_FLAGS_OFFSET / 8) << 15);
#if AARCH64_LAZY_FLAGS
    if (plan->lazy == 2 && flags_all_written(mask)) /* str xzr,[lazy_kind] */
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9000000), 31, 17,
                                       (unsigned)offsetof(UsirMachine, lazy_kind), 3));
#endif
    pending->mask = 0;
}

static void emit_machine_flag_guard(uint8_t *output, size_t *offset,
                                    UsirValue condition, unsigned body_words) {
    emit_spill_load(output, offset, 9, condition);
    emit_word(output, offset, UINT32_C(0x34000009) | (body_words + 1u) << 5); /* cbz w9 */
}

static void emit_machine_undefine_flag(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    unsigned flag = instruction->auxiliary;
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
    /* and x9,x9,#~(1 << flag): 63 ones rotated so that the zero lands on the flag */
    emit_word(output, offset,
              UINT32_C(0x9240f929) | ((63u - flag) & 63u) << 16);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
}

static void emit_machine_undefine_flags(uint8_t *output, size_t *offset, unsigned mask) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280000a) | mask << 5); /* movz w10,#mask */
    emit_word(output, offset, UINT32_C(0x8a2a0129));             /* bic x9,x9,x10 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_DEFINED_FLAGS_OFFSET, 3));
}

/* k if the value is a constant -k an add or subtract immediate can hold. A
 * positive constant reaches the immediate through the forwarding pass. */
static uint32_t negated_addend(const UsirProgram *program, size_t index, UsirValue value) {
    while (index--) {
        const UsirInstruction *define = &program->instructions[index];
        if (define->result != value) continue;
        if (define->opcode != USIR_OP_CONSTANT || !define->type.bits || define->type.bits > 64)
            return 0;
        const uint64_t mask = define->type.bits == 64 ? UINT64_MAX
                                                      : (UINT64_C(1) << define->type.bits) - 1;
        const uint64_t k = (0 - define->immediate) & mask;
        return k && k < 4096u && define->immediate >> (define->type.bits - 1) & 1u ? (uint32_t)k : 0;
    }
    return 0;
}

static void emit_machine_binary(uint8_t *output, size_t *offset, const UsirProgram *program,
                                size_t index) {
    const UsirInstruction *instruction = &program->instructions[index];
    const UsirOpcode opcode = (UsirOpcode)instruction->opcode;
    const unsigned width = machine_register_width(instruction->type);
    const uint32_t k = opcode == USIR_OP_IADD || opcode == USIR_OP_ISUB
                           ? negated_addend(program, index, instruction->inputs[1])
                           : 0;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    if (k) { /* x + -k is x - k; the word count stays what preflight predicted */
        emit_word(output, offset, UINT32_C(0xd503201f));
        emit_word(output, offset,
                  (opcode == USIR_OP_IADD ? UINT32_C(0x51000000) : UINT32_C(0x11000000)) |
                      (width == 64 ? UINT32_C(0x80000000) : 0) | k << 10 | 9u << 5 | 11u);
    } else {
        emit_spill_load(output, offset, 10, instruction->inputs[1]);
        emit_word(output, offset,
                  binary_base(opcode, width) | UINT32_C(10) << 16 | UINT32_C(9) << 5 |
                      UINT32_C(11));
    }
    if ((opcode == USIR_OP_IADD || opcode == USIR_OP_ISUB || opcode == USIR_OP_IMUL) &&
        instruction->type.bits < 32)
        emit_word(output, offset, ubfm_word(32, 11, 11, 0, instruction->type.bits - 1));
    emit_spill_store(output, offset, 11, instruction->result);
}

static uint32_t cset_word(unsigned destination, unsigned condition) {
    unsigned inverted = condition ^ 1u;
    return UINT32_C(0x1a800400) | UINT32_C(31) << 16 |
           (uint32_t)inverted << 12 | UINT32_C(31) << 5 |
           (uint32_t)destination;
}

static void emit_machine_comparison_or_flag(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    unsigned bits) {
    UsirOpcode opcode = (UsirOpcode)instruction->opcode;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    if (opcode == USIR_OP_CARRY_ADD && bits < 32) {
        /* The narrow carry is the first bit above the operand width. */
        emit_word(output, offset, UINT32_C(0x0b0a012b)); /* add w11,w9,w10 */
        emit_word(output, offset, ubfm_word(32, 11, 11, bits, bits));
    } else {
        const int carry = opcode == USIR_OP_CARRY_ADD;
        uint32_t arithmetic = carry ? UINT32_C(0x2b000000) : UINT32_C(0x6b000000);
        unsigned condition = carry ? 2u : (opcode == USIR_OP_ICMP_EQ ? 0u : 3u);
        if (bits == 64) arithmetic |= UINT32_C(0x80000000);
        emit_word(output, offset,
                  arithmetic | UINT32_C(10) << 16 |
                      UINT32_C(9) << 5 | UINT32_C(31));
        emit_word(output, offset, cset_word(11, condition));
    }
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_select(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    emit_word(output, offset, UINT32_C(0x7100013f)); /* cmp w9,#0 */
    const uint32_t sf = instruction->type.bits == 64 ? UINT32_C(0x80000000) : 0;
    emit_word(output, offset, sf | UINT32_C(0x1a8b114b)); /* csel w/x11,w/x10,w/x11,ne */
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_overflow(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    unsigned bits) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    uint32_t sf = bits == 64 ? UINT32_C(0x80000000) : 0;
    int add = (UsirOpcode)instruction->opcode == USIR_OP_OVERFLOW_ADD;
    /* XOR operands and result, then AND for subtraction or BIC for addition. */
    emit_word(output, offset, sf | (add ? UINT32_C(0x4a0a012c)
                                       : UINT32_C(0x4a0a012a)));
    emit_word(output, offset, sf | UINT32_C(0x4a0b012b));
    emit_word(output, offset, sf | (add ? UINT32_C(0x0a2c016b)
                                       : UINT32_C(0x0a0a016b)));
    emit_word(output, offset, ubfm_word(bits, 11, 11, bits - 1, bits - 1));
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_aux_carry(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    emit_word(output, offset, UINT32_C(0x4a0a0129)); /* eor w9,w9,w10 */
    emit_word(output, offset, UINT32_C(0x4a0b0129)); /* eor w9,w9,w11 */
    emit_word(output, offset, ubfm_word(32, 9, 9, 4, 4));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_count_zeros(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    if (instruction->opcode == USIR_OP_CTZ)
        emit_word(output, offset, UINT32_C(0xdac00129)); /* rbit x9,x9 */
    emit_word(output, offset, UINT32_C(0xdac0112b));     /* clz x11,x9 */
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_parity(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    for (unsigned shift = 4; shift; shift >>= 1)
        emit_word(output, offset,
                  UINT32_C(0x4a400000) | UINT32_C(9) << 16 |
                      (uint32_t)shift << 10 | UINT32_C(9) << 5 |
                      UINT32_C(9));
    emit_word(output, offset, ubfm_word(32, 9, 9, 0, 0));
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset, UINT32_C(0x4a0a0129)); /* eor w9,w9,w10 */
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_extract_bit(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    unsigned bits) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    unsigned bit = (unsigned)instruction->immediate;
    emit_word(output, offset, ubfm_word(bits, 9, 9, bit, bit));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_valid_or_fault(uint8_t *output, size_t *offset,
                                unsigned valid_condition,
                                size_t fault_offset) {
    /* A true condition skips the following unconditional fault branch. */
    emit_word(output, offset,
              UINT32_C(0x54000000) | UINT32_C(2) << 5 |
                  (uint32_t)valid_condition);
    emit_word(output, offset, branch_word(*offset, fault_offset));
}

static void emit_flag_value(uint8_t *output, size_t *offset, const UsirProgram *program,
                            const UsirInstruction *instruction) {
    const unsigned bits = value_type(program, instruction->inputs[0]).bits;
    switch ((UsirOpcode)instruction->opcode) {
    case USIR_OP_ICMP_EQ: case USIR_OP_ICMP_ULT: case USIR_OP_CARRY_ADD:
        emit_machine_comparison_or_flag(output, offset, instruction, bits);
        break;
    case USIR_OP_OVERFLOW_ADD: case USIR_OP_OVERFLOW_SUB:
        emit_machine_overflow(output, offset, instruction, bits);
        break;
    case USIR_OP_AUX_CARRY:
        emit_machine_aux_carry(output, offset, instruction);
        break;
    case USIR_OP_PARITY8:
        emit_machine_parity(output, offset, instruction);
        break;
    default: /* USIR_OP_EXTRACT_BIT */
        emit_machine_extract_bit(output, offset, instruction, bits);
        break;
    }
}

static void emit_machine_shift(uint8_t *output, size_t *offset,
                               const UsirInstruction *instruction, const MachinePlan *plan,
                               int immediate, int checked) {
    const unsigned bits = instruction->type.bits;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    if (immediate < 0) {
        emit_spill_load(output, offset, 10, instruction->inputs[1]);
        if (checked) {
            emit_word(output, offset, UINT32_C(0xf100015f) | bits << 10); /* cmp x10,#bits */
            emit_valid_or_fault(output, offset, 3, plan->undefined_error_offset); /* b.lo */
        }
    }
    /* Narrow USIR spills are zero extended. ASRV needs the sign of the
     * narrow operand in bit 31. Keep the resulting spill canonical. */
    if (bits < 32 && instruction->opcode == USIR_OP_ASHR)
        emit_word(output, offset, ubfm_word(32, 9, 9, 0, bits - 1) & ~UINT32_C(0x40000000));
    const uint32_t base = bits == 64 ? UINT32_C(0x9ac02000) : UINT32_C(0x1ac02000);
    uint32_t operation = base;
    if (instruction->opcode == USIR_OP_LSHR) operation |= UINT32_C(0x400); /* LSRV */
    if (instruction->opcode == USIR_OP_ASHR) operation |= UINT32_C(0x800); /* ASRV */
    if (immediate < 0) {
        emit_word(output, offset, operation | UINT32_C(10) << 16 | UINT32_C(9) << 5 | 9u);
    } else {
        /* LSL, LSR and ASR by an immediate are UBFM/SBFM forms. */
        const unsigned size = bits == 64 ? 64 : 32, n = (unsigned)immediate;
        const int left = instruction->opcode == USIR_OP_SHL;
        uint32_t word = ubfm_word(size, 9, 9, left ? (size - n) % size : n,
                                  left ? size - 1 - n : size - 1);
        if (instruction->opcode == USIR_OP_ASHR) word &= ~UINT32_C(0x40000000);
        emit_word(output, offset, word);
    }
    if (bits < 32) emit_word(output, offset, ubfm_word(32, 9, 9, 0, bits - 1));
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_memory_address(
    uint8_t *output, size_t *offset, UsirValue address_value,
    unsigned address_bits, unsigned bytes, const MachinePlan *plan) {
    emit_spill_load(output, offset, 9, address_value);
    if (address_bits == 64 && bytes > 1) {
        /* adds xzr,x9,#(bytes-1); carry means the guest interval wraps. */
        emit_word(output, offset, UINT32_C(0xb1000000) |
                  (uint32_t)(bytes - 1) << 10 | UINT32_C(9) << 5 | UINT32_C(31));
        emit_valid_or_fault(output, offset, 3, plan->memory_fault_offset);
    }
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                   AARCH64_MACHINE_MEMORY_OFFSET, 3));
    /* cbnz x10,+8; b memory_fault */
    emit_word(output, offset,
              UINT32_C(0xb5000000) | UINT32_C(2) << 5 |
                  UINT32_C(10));
    emit_word(output, offset,
              branch_word(*offset, plan->memory_fault_offset));

    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                   AARCH64_MACHINE_MEMORY_BASE_OFFSET, 3));
    emit_word(output, offset,
              UINT32_C(0xeb000000) | UINT32_C(11) << 16 |
                  UINT32_C(9) << 5 | UINT32_C(31)); /* cmp x9,x11 */
    emit_valid_or_fault(output, offset, 2, plan->memory_fault_offset);
    emit_word(output, offset,
              UINT32_C(0xcb000000) | UINT32_C(11) << 16 |
                  UINT32_C(9) << 5 | UINT32_C(9)); /* sub x9,x9,x11 */

    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 12, 17,
                                   AARCH64_MACHINE_MEMORY_SIZE_OFFSET, 3));
    emit_word(output, offset,
              UINT32_C(0xeb000000) | UINT32_C(12) << 16 |
                  UINT32_C(9) << 5 | UINT32_C(31)); /* cmp x9,x12 */
    emit_valid_or_fault(output, offset, 9, plan->memory_fault_offset);
    emit_word(output, offset,
              UINT32_C(0xcb000000) | UINT32_C(9) << 16 |
                  UINT32_C(12) << 5 | UINT32_C(12)); /* sub x12,x12,x9 */
    emit_word(output, offset,
              UINT32_C(0xf1000000) | (uint32_t)bytes << 10 |
                  UINT32_C(12) << 5 | UINT32_C(31)); /* cmp x12,#bytes */
    emit_valid_or_fault(output, offset, 2, plan->memory_fault_offset);
    emit_word(output, offset,
              UINT32_C(0x8b000000) | UINT32_C(9) << 16 |
                  UINT32_C(10) << 5 | UINT32_C(10)); /* add x10,x10,x9 */
}

static void emit_machine_load(
    uint8_t *output, size_t *offset, const UsirProgram *program,
    const UsirInstruction *instruction, const MachinePlan *plan) {
    unsigned bytes = machine_memory_bytes(instruction->type);
    emit_machine_memory_address(output, offset, instruction->inputs[0],
                                value_type(program, instruction->inputs[0]).bits,
                                bytes, plan);
    emit_word(output, offset,
              UINT32_C(0x39400000) | UINT32_C(10) << 5 |
                  UINT32_C(11)); /* ldrb w11,[x10] */
    for (unsigned byte = 1; byte < bytes; ++byte) {
        emit_word(output, offset,
                  UINT32_C(0x39400000) | (uint32_t)byte << 10 |
                      UINT32_C(10) << 5 | UINT32_C(12));
        emit_word(output, offset,
                  (bytes == 8 ? UINT32_C(0xaa000000) : UINT32_C(0x2a000000)) |
                      UINT32_C(12) << 16 |
                      (uint32_t)(byte * 8) << 10 |
                      UINT32_C(11) << 5 | UINT32_C(11));
    }
    emit_spill_store(output, offset, 11, instruction->result);
}

static void emit_machine_store(
    uint8_t *output, size_t *offset, const UsirProgram *program,
    const UsirInstruction *instruction, const MachinePlan *plan) {
    UsirType stored = value_type(program, instruction->inputs[1]);
    unsigned bytes = machine_memory_bytes(stored);
    unsigned register_bits = machine_register_width(stored);
    emit_machine_memory_address(output, offset, instruction->inputs[0],
                                value_type(program, instruction->inputs[0]).bits,
                                bytes, plan);
    emit_spill_load(output, offset, 11, instruction->inputs[1]);
    for (unsigned byte = 0; byte < bytes; ++byte) {
        emit_word(output, offset,
                  UINT32_C(0x39000000) | (uint32_t)byte << 10 |
                      UINT32_C(10) << 5 | UINT32_C(11));
        if (byte + 1 < bytes)
            emit_word(output, offset,
                      ubfm_word(register_bits, 11, 11, 8, register_bits - 1));
    }
}


/* The successful end of a block: count what it retired and, for a next PC held
 * in x<pc> that a block is known to begin at, go on there. The frame is already
 * gone and x17 is the machine, which is all the block's entry after its first
 * instruction expects. Zero pc only counts. */
static void emit_machine_exit(uint8_t *output, size_t *offset, const MachinePlan *plan,
                              unsigned retired, unsigned pc) {
#ifdef SKR_X64_CHAIN_LINKS
    emit_stack_adjust(output, offset, plan->frame_size, 0);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xd100016b) | (retired & 0xfffu) << 10); /* sub x11,x11,#n */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    if (pc) {
        const size_t done = *offset / 4 + AARCH64_CHAIN_LINK_WORDS;
        emit_word(output, offset,
                  UINT32_C(0xf100017f) | USIR_CHAIN_MARGIN << 10); /* cmp x11,#margin */
        emit_word(output, offset, skr_tlb_probe_branch(11u, *offset / 4, done)); /* b.lt */
        /* eor x12,x<pc>,x<pc>,lsr #12; and x12,x12,#0xfff */
        emit_word(output, offset, UINT32_C(0xca40300c) | pc << 16 | pc << 5);
        emit_word(output, offset, UINT32_C(0x92402d8c));
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9400000), 13, 17,
                                       AARCH64_MACHINE_CHAIN_TABLE_OFFSET, 3));
        emit_word(output, offset, UINT32_C(0x8b0c11ad)); /* add x13,x13,x12,lsl #4 */
        emit_word(output, offset, UINT32_C(0xa94041ae)); /* ldp x14,x16,[x13] */
        emit_word(output, offset, UINT32_C(0xeb0001df) | pc << 16); /* cmp x14,x<pc> */
        emit_word(output, offset, skr_tlb_probe_branch(1u, *offset / 4, done)); /* b.ne */
        emit_word(output, offset, UINT32_C(0x927ffa10)); /* and x16,x16,#~1 */
        emit_word(output, offset, UINT32_C(0xd61f0200)); /* br x16 */
    }
    emit_word(output, offset, UINT32_C(0x52800000)); /* movz w0,#OK */
    emit_machine_ret(output, offset);
#else
    (void)retired;
    (void)pc;
    emit_stack_adjust(output, offset, plan->frame_size, 0);
    emit_word(output, offset, UINT32_C(0x52800000)); /* movz w0,#OK */
    emit_machine_ret(output, offset);
#endif
}

#if AARCH64_FLAG_ELIDE
/* With the next PC in x<pc>: go straight to its block if that one does not need
 * the flags and the span lasts; otherwise fall past, having changed nothing. */
static void emit_machine_elided_exit(uint8_t *output, size_t *offset, const MachinePlan *plan,
                                     unsigned retired, unsigned pc) {
    /* From the word after the pc to the end of this path. */
    const size_t done = *offset / 4 + 15 + plan->adjust_words;
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xd100016b) | (retired & 0xfffu) << 10);
    emit_word(output, offset, UINT32_C(0xf100017f) | USIR_CHAIN_MARGIN << 10);
    emit_word(output, offset, skr_tlb_probe_branch(11u, *offset / 4, done)); /* b.lt */
    emit_word(output, offset, UINT32_C(0xca40300c) | pc << 16 | pc << 5);
    emit_word(output, offset, UINT32_C(0x92402d8c));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 13, 17,
                                   AARCH64_MACHINE_CHAIN_TABLE_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x8b0c11ad)); /* add x13,x13,x12,lsl #4 */
    emit_word(output, offset, UINT32_C(0xa94041ae)); /* ldp x14,x16,[x13] */
    emit_word(output, offset, UINT32_C(0xeb0001df) | pc << 16);
    emit_word(output, offset, skr_tlb_probe_branch(1u, *offset / 4, done)); /* b.ne */
    emit_word(output, offset, UINT32_C(0x36000000) | /* tbz x16,#0 */
                                  (uint32_t)(done - *offset / 4) << 5 | 16u);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    emit_stack_adjust(output, offset, plan->frame_size, 0);
    emit_word(output, offset, UINT32_C(0x927ffa10)); /* and x16,x16,#~1 */
    emit_word(output, offset, UINT32_C(0xd61f0200)); /* br x16 */
}
#endif

#if AARCH64_DIRECT_LINKS
/* adr x16, the word at index `target` */
static uint32_t adr_x16(size_t at, size_t target) {
    const uint32_t offset = (uint32_t)((target - at) * 4) & 0x1fffffu;
    return UINT32_C(0x10000010) | (offset & 3u) << 29 | (offset >> 2) << 5;
}

/* The exit to a fixed guest address. Unlinked, its branch is the next word; the
 * dispatcher points it at the target block once there is one, and then nothing
 * past it runs. side: what a side exit records, or SIZE_MAX for none. */
#define NOTHING_TO_PAY (~0u)
static void emit_machine_static_exit(uint8_t *output, size_t *offset, unsigned retired,
                                     uint64_t pc, size_t side, size_t elided_site) {
    /* NOTHING_TO_PAY: a return came this way and has seen to the budget. */
    if (retired != NOTHING_TO_PAY) {
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                       AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
        emit_word(output, offset, UINT32_C(0xd100016b) | (retired & 0xfffu) << 10); /* sub x11 */
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9000000), 11, 17,
                                       AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
        emit_word(output, offset, UINT32_C(0xf100017f) | USIR_CHAIN_MARGIN << 10); /* cmp x11 */
        emit_word(output, offset, skr_tlb_probe_branch(11u, *offset / 4, *offset / 4 + 6));
    }
    const size_t site = *offset / 4;
    emit_word(output, offset, UINT32_C(0x14000001)); /* b .+4 */
    emit_word(output, offset, adr_x16(*offset / 4, site));
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 16, 17,
                                   (unsigned)offsetof(UsirMachine, link_site), 3));
    emit_word(output, offset,
              elided_site ? adr_x16(*offset / 4, elided_site)
                          : UINT32_C(0xd2800010)); /* movz x16,#0 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 16, 17,
                                   (unsigned)offsetof(UsirMachine, link_elided), 3));
    UsirInstruction constant = {0};
    constant.result = 9;
    constant.type = usir_type_integer(64);
    constant.immediate = pc;
    emit_constant(output, offset, &constant);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    if (side != SIZE_MAX) {
        emit_word(output, offset, UINT32_C(0x5280000a) | (uint32_t)(side & 0xffffu) << 5);
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9000000), 10, 17,
                                       AARCH64_MACHINE_SIDE_EXIT_OFFSET, 3));
    }
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_word(output, offset, UINT32_C(0x52800000)); /* movz w0,#OK */
    emit_machine_ret(output, offset);
}

/* Its form for a target that overwrites the flags, ahead of writing them:
 * unlinked, it changes nothing and falls through. Returns its branch. */
static size_t emit_machine_static_elided(uint8_t *output, size_t *offset, unsigned retired) {
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xd100016b) | (retired & 0xfffu) << 10);
    emit_word(output, offset, UINT32_C(0xf100017f) | USIR_CHAIN_MARGIN << 10);
    emit_word(output, offset, skr_tlb_probe_branch(11u, *offset / 4, *offset / 4 + 5)); /* b.lt */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    const size_t site = *offset / 4;
    emit_word(output, offset, UINT32_C(0x14000001));                              /* b .+4 */
    emit_word(output, offset, UINT32_C(0x9100016b) | (retired & 0xfffu) << 10); /* add x11 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 11, 17,
                                   AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3));
    return site;
}
#endif

#if AARCH64_RETURN_CACHE || defined(SKR_X64_SYSCALL_EXIT)
static void emit_machine_field(uint8_t *output, size_t *offset, int load, unsigned target,
                               size_t field) {
    emit_word(output, offset,
              memory_unsigned_word(load ? UINT32_C(0xf9400000) : UINT32_C(0xf9000000), target, 17,
                                   (unsigned)field, 3));
}
#endif

#if AARCH64_RETURN_CACHE
static uint32_t constant_to_word(uint8_t *output, size_t *offset, unsigned target,
                                 uint64_t value) {
    UsirInstruction constant = {0};
    constant.result = target;
    constant.type = usir_type_integer(64);
    constant.immediate = value;
    emit_constant(output, offset, &constant);
    return 0;
}

/* Remember a call: when a return reaches guest address `back` it goes to the
 * host word at index `landing`, the one after the bl that follows. */
static void emit_machine_push(uint8_t *output, size_t *offset, uint64_t back, size_t landing) {
    emit_machine_field(output, offset, 1, 11, offsetof(UsirMachine, ret_sp));
    constant_to_word(output, offset, 10, back);
    emit_word(output, offset, (adr_x16(*offset / 4, landing) & ~31u) | 13u);
    emit_word(output, offset, UINT32_C(0xa900356a)); /* stp x10,x13,[x11] */
    emit_word(output, offset, UINT32_C(0x9100416c)); /* add x12,x11,#16 */
    emit_word(output, offset, UINT32_C(0xb340258b)); /* bfxil x11,x12,#0,#10 */
    emit_machine_field(output, offset, 0, 11, offsetof(UsirMachine, ret_sp));
}

/* A call to a fixed address. Unlinked, the bl skips the landing word and the
 * dispatcher is told where it is. */
static void emit_machine_static_call(uint8_t *output, size_t *offset, unsigned retired,
                                     uint64_t target, uint64_t back) {
    emit_machine_field(output, offset, 1, 11, AARCH64_MACHINE_CHAIN_LEFT_OFFSET);
    emit_word(output, offset, UINT32_C(0xd100016b) | (retired & 0xfffu) << 10); /* sub x11 */
    emit_machine_field(output, offset, 0, 11, AARCH64_MACHINE_CHAIN_LEFT_OFFSET);
    emit_word(output, offset, UINT32_C(0xf100017f) | USIR_CHAIN_MARGIN << 10); /* cmp x11 */
    const size_t over = *offset;
    const size_t site = over / 4 + 1 + push_words(back);
    emit_word(output, offset, 0); /* b.lt, below */
    emit_machine_push(output, offset, back, site + 1);
    emit_word(output, offset, UINT32_C(0x94000002)); /* bl .+8 */
    emit_word(output, offset, UINT32_C(0x14000000) | /* b past this exit */
                                  (uint32_t)(4 + constant_word_count(target, 64) + 5 +
                                             AARCH64_RET_EXTRA + 1));
    emit_word(output, offset, adr_x16(*offset / 4, site));
    emit_machine_field(output, offset, 0, 16, offsetof(UsirMachine, link_site));
    emit_word(output, offset, UINT32_C(0xd2800010)); /* movz x16,#0 */
    emit_machine_field(output, offset, 0, 16, offsetof(UsirMachine, link_elided));
    size_t here = over;
    emit_word(output, &here, skr_tlb_probe_branch(11u, over / 4, *offset / 4));
    constant_to_word(output, offset, 9, target);
    emit_machine_field(output, offset, 0, 9, AARCH64_MACHINE_NEXT_PC_OFFSET);
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_word(output, offset, UINT32_C(0x52800000)); /* movz w0,#OK */
    emit_machine_ret(output, offset);
    emit_machine_static_exit(output, offset, NOTHING_TO_PAY, back, SIZE_MAX, 0);
}

/* x9 holds the return address. Go straight back to the matching call, or fall
 * through having at most popped its entry. */
static void emit_machine_return(uint8_t *output, size_t *offset, unsigned retired) {
    const size_t miss = *offset / 4 + AARCH64_RETURN_WORDS;
    emit_machine_field(output, offset, 1, 14, AARCH64_MACHINE_CHAIN_LEFT_OFFSET);
    emit_word(output, offset, UINT32_C(0xd10001ce) | (retired & 0xfffu) << 10); /* sub x14 */
    emit_word(output, offset, UINT32_C(0xf10001df) | USIR_CHAIN_MARGIN << 10); /* cmp x14 */
    emit_word(output, offset, skr_tlb_probe_branch(11u, *offset / 4, miss)); /* b.lt */
    emit_machine_field(output, offset, 1, 11, offsetof(UsirMachine, ret_sp));
    emit_word(output, offset, UINT32_C(0xd100416c)); /* sub x12,x11,#16 */
    emit_word(output, offset, UINT32_C(0xb340258b)); /* bfxil x11,x12,#0,#10 */
    emit_machine_field(output, offset, 0, 11, offsetof(UsirMachine, ret_sp));
    emit_word(output, offset, UINT32_C(0xa940356a)); /* ldp x10,x13,[x11] */
    emit_word(output, offset, UINT32_C(0xeb09015f)); /* cmp x10,x9 */
    emit_word(output, offset, skr_tlb_probe_branch(1u, *offset / 4, miss)); /* b.ne */
    emit_machine_field(output, offset, 0, 14, AARCH64_MACHINE_CHAIN_LEFT_OFFSET);
    emit_word(output, offset, UINT32_C(0xaa0d03fe)); /* mov x30,x13 */
    emit_word(output, offset, UINT32_C(0xd65f03c0)); /* ret */
}
#endif

/* Leave before the instruction at guest address `immediate`. */
static void emit_machine_guest_exit(uint8_t *output, size_t *offset,
                                    const UsirInstruction *instruction,
                                    const MachinePlan *plan, int linkable) {
#if AARCH64_DIRECT_LINKS
    if (linkable && (instruction->auxiliary & 0xffffu) != SKR_X64_FIRST_SITE) {
        const unsigned count = instruction->auxiliary & 0xfffu;
        size_t elided = 0;
        if (plan->waiting && plan->waiting->mask) {
            elided = emit_machine_static_elided(output, offset, count);
            PendingFlags written = *plan->waiting;
            emit_flag_flush(output, offset, &written, plan->program, plan);
        }
        emit_machine_static_exit(output, offset, count, instruction->immediate,
                                 instruction->auxiliary & 0xffffu, elided);
        return;
    }
#endif
#if AARCH64_FLAG_ELIDE
    if (linkable && plan->waiting && plan->waiting->mask &&
        (instruction->auxiliary & 0xffffu) != SKR_X64_FIRST_SITE) {
        UsirInstruction target = *instruction;
        target.result = 9;
        target.type = usir_type_integer(64);
        emit_constant(output, offset, &target);
        emit_machine_elided_exit(output, offset, plan, instruction->auxiliary & 0xfffu, 9u);
    }
#endif
    if (plan->waiting && plan->waiting->mask) {
        PendingFlags written = *plan->waiting;
        emit_flag_flush(output, offset, &written, plan->program, plan);
    }
    UsirInstruction pc = *instruction;
    pc.result = 9;
    pc.type = usir_type_integer(64);
    emit_constant(output, offset, &pc);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    emit_word(output, offset,
              UINT32_C(0x5280000a) |
                  (instruction->auxiliary & 0xffffu) << 5); /* movz w10,#n */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 10, 17,
                                   AARCH64_MACHINE_SIDE_EXIT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    const unsigned retired = instruction->auxiliary & 0xffffu;
    const int nothing = retired == SKR_X64_FIRST_SITE;
    /* Following an exit that retired nothing would never use up the span. */
    emit_machine_exit(output, offset, plan, nothing ? 0 : retired,
                      linkable && !nothing ? 9u : 0u);
}

/* With static registers x12 holds the page's addend at an access, not the host
 * address, and the access itself adds x9: one instruction and, for a load, one
 * link of the dependency chain less.  The probe's closing add becomes a NOP,
 * which keeps every size and goes when the block is optimised. */
static uint32_t probe_sum(uint32_t add) {
    return AARCH64_STATIC_REGS ? UINT32_C(0xd503201f) : add;
}

/* `ldr/str t,[x12]`, or `[x12,x9]`: the register-offset form with LSL #0. */
static uint32_t host_access(uint32_t word) {
    return AARCH64_STATIC_REGS
               ? (word & UINT32_C(0xfec00000)) | UINT32_C(0x00206800) | 9u << 16 |
                     (word & UINT32_C(0x3ff))
               : word;
}

/* A table miss: ask miss_handler for the host address of x9. On success x12
 * is what the access at byte offset `hit` wants, and execution resumes there
 * (with static registers x16 says so, x12 holding the addend); otherwise it
 * falls through to the side exit that follows. A block is a leaf that keeps its
 * values in stack slots, so only x17 and x30 are live across the call. */
static void emit_guest_refill(uint8_t *output, size_t *offset, unsigned info, size_t hit) {
#if AARCH64_STATIC_REGS
    /* The registers are saved out of line, in refill_stub (native_code.c). The
     * peephole pass knows this blr reads x9 to x11. */
    emit_word(output, offset, UINT32_C(0xaa1e03eb));                 /* mov x11,x30 */
    emit_word(output, offset, UINT32_C(0x5280000a) | info << 5);     /* movz w10,#info */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 16, 17,
                                   (unsigned)offsetof(UsirMachine, refill_stub), 3));
    emit_word(output, offset, UINT32_C(0xd63f0200));                 /* blr x16 */
    emit_word(output, offset, UINT32_C(0xaa0b03fe));                 /* mov x30,x11 */
#else
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 16, 17,
                                   AARCH64_MACHINE_MISS_HANDLER_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xb4000000) | 17u << 5 | 16u); /* cbz x16,exit */
    /* The values a block keeps in registers survive the call. */
    emit_word(output, offset, UINT32_C(0xa9bc13e3));                 /* stp x3,x4,[sp,#-64]! */
    emit_word(output, offset, UINT32_C(0xa9011be5));                 /* stp x5,x6,[sp,#16] */
    emit_word(output, offset, UINT32_C(0xa90223e7));                 /* stp x7,x8,[sp,#32] */
    emit_word(output, offset, UINT32_C(0xa9033fee));                 /* stp x14,x15,[sp,#48] */
    emit_word(output, offset, UINT32_C(0xa9bf7bf1));                 /* stp x17,x30,[sp,#-16]! */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 0, 17,
                                   AARCH64_MACHINE_MISS_CONTEXT_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0xaa0903e1));                 /* mov x1,x9 */
    emit_word(output, offset, UINT32_C(0x52800002) | info << 5);     /* movz w2,#info */
    emit_word(output, offset, UINT32_C(0xd63f0200));                 /* blr x16 */
    emit_word(output, offset, UINT32_C(0xa8c17bf1));                 /* ldp x17,x30,[sp],#16 */
    emit_word(output, offset, UINT32_C(0xa9411be5));                 /* ldp x5,x6,[sp,#16] */
    emit_word(output, offset, UINT32_C(0xa94223e7));                 /* ldp x7,x8,[sp,#32] */
    emit_word(output, offset, UINT32_C(0xa9433fee));                 /* ldp x14,x15,[sp,#48] */
    emit_word(output, offset, UINT32_C(0xa8c413e3));                 /* ldp x3,x4,[sp],#64 */
    emit_word(output, offset, UINT32_C(0xaa0003ec));                 /* mov x12,x0 */
#endif
    const int64_t back = ((int64_t)hit - (int64_t)*offset) / 4;
    emit_word(output, offset, UINT32_C(0xb5000000) | ((uint32_t)back & 0x7ffffu) << 5 |
                                  (AARCH64_STATIC_REGS ? 16u : 12u)); /* cbnz x16|x12,hit */
}

/* The address check of an access that belongs to a group, in place of its own:
 * x9 holds its address and x12 its host address on return.  What it would have
 * done alone goes to the side path, ending just before the refill, whose start
 * the caller's emit_guest_refill then writes.  Returns the hit offset. */
static size_t emit_group_access(uint8_t *output, size_t *offset, size_t *cold,
                                const UsirInstruction *instruction, const MachinePlan *plan,
                                const AccessGroup *group, unsigned bytes) {
    const int store = instruction->opcode == USIR_OP_GUEST_STORE;
    const int head = instruction == &plan->program->instructions[group->first];
    const unsigned table = store ? AARCH64_MACHINE_STORE_TABLE_OFFSET
                                 : AARCH64_MACHINE_LOAD_TABLE_OFFSET;
    const unsigned slot = (unsigned)offsetof(UsirMachine, group_addend);
    const size_t fail = *cold;                      /* head: forget the group */
    const size_t alone = *cold + (head ? 4u : 0u); /* this access by itself */
    uint32_t probe[SKR_AARCH64_TLB_PROBE_MAX_WORDS];
    UsirInstruction guarded = *instruction;
    guarded.result = 13;
    guarded.type = usir_type_integer(64);
    if (head) {
        emit_word(output, offset, UINT32_C(0xd100012d) | group->below << 10); /* sub x13,x9,# */
        if (store) {
            guarded.result = 11;
            guarded.immediate = guest_store_guarded(instruction) - (group->span - 1u);
            emit_constant(output, offset, &guarded);
            emit_word(output, offset, UINT32_C(0xcb0b01ab)); /* sub x11,x13,x11 */
            emit_word(output, offset, UINT32_C(0xf100001f) |
                      (USIR_GUEST_STORE_GUARD + group->span - 1u) << 10 |
                      UINT32_C(11) << 5); /* cmp x11,# */
            emit_word(output, offset, skr_tlb_probe_branch(3u, *offset / 4, fail / 4));
        }
        emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 10, 17, table, 3));
        /* Without its last word, the add, the probe leaves the addend in x12. */
        const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 13, 10, 12, 11, 16,
                                                       group->span, (fail - *offset) / 4);
        for (size_t i = 0; i + 1 < used; ++i) emit_word(output, offset, probe[i]);
        emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9000000), 12, 17, slot, 3));
    } else {
        emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 12, 17, slot, 3));
        /* cbz x12,alone */
        emit_word(output, offset, UINT32_C(0xb400000c) |
                  ((uint32_t)((alone - *offset) / 4) & 0x7ffffu) << 5);
    }
    emit_word(output, offset, probe_sum(UINT32_C(0x8b09018c))); /* add x12,x12,x9 */
    const size_t hit = *offset;

    if (head)
        emit_word(output, cold, memory_unsigned_word(UINT32_C(0xf9000000), 31, 17, slot, 3));
    const size_t exit_at = *cold +
        4u * ((store ? constant_word_count(guest_store_guarded(instruction), 64) + 3 : 0) + 1 +
              skr_aarch64_tlb_probe_words(bytes) + 1 + AARCH64_GUEST_REFILL_WORDS);
    if (store) {
        guarded.result = 13;
        guarded.immediate = guest_store_guarded(instruction);
        emit_constant(output, cold, &guarded);
        emit_word(output, cold, UINT32_C(0xcb0d012d)); /* sub x13,x9,x13 */
        emit_word(output, cold,
                  UINT32_C(0xf100001f) | USIR_GUEST_STORE_GUARD << 10 | UINT32_C(13) << 5);
        emit_word(output, cold, skr_tlb_probe_branch(3u, *cold / 4, exit_at / 4));
    }
    emit_word(output, cold, memory_unsigned_word(UINT32_C(0xf9400000), 10, 17, table, 3));
    const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 9, 10, 12, 11, 13, bytes,
                                                   skr_aarch64_tlb_probe_words(bytes) + 1);
    for (size_t i = 0; i < used; ++i)
        emit_word(output, cold, i + 1 < used ? probe[i] : probe_sum(probe[i]));
    emit_word(output, cold, branch_word(*cold, hit));
    return hit;
}

static void emit_machine_guest_store(
    uint8_t *output, size_t *offset, const UsirProgram *program,
    const UsirInstruction *instruction, const MachinePlan *plan, size_t *cold) {
    const unsigned bytes =
        machine_memory_bytes(value_type(program, instruction->inputs[1]));
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    const AccessGroup *group = access_group(plan, program,
                                            (size_t)(instruction - program->instructions));
    size_t hit;
    if (group)
        hit = emit_group_access(output, offset, cold, instruction, plan, group, bytes);
    else {
        UsirInstruction guarded = *instruction;
        guarded.result = 13;
        guarded.type = usir_type_integer(64);
        guarded.immediate = guest_store_guarded(instruction);
        emit_constant(output, offset, &guarded);
        emit_word(output, offset, UINT32_C(0xcb0d012d)); /* sub x13,x9,x13 */
        emit_word(output, offset,
                  UINT32_C(0xf100001f) | USIR_GUEST_STORE_GUARD << 10 |
                      UINT32_C(13) << 5); /* cmp x13,#guard */
        /* b.lo to the side exit, past the refill. */
        emit_word(output, offset,
                  skr_tlb_probe_branch(3u, *offset / 4, *cold / 4 + AARCH64_GUEST_REFILL_WORDS));
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                       AARCH64_MACHINE_STORE_TABLE_OFFSET, 3));
        uint32_t probe[SKR_AARCH64_TLB_PROBE_MAX_WORDS];
        const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 9, 10, 12, 11, 13,
                                                       bytes, (*cold - *offset) / 4);
        for (size_t i = 0; i < used; ++i)
            emit_word(output, offset, i + 1 < used ? probe[i] : probe_sum(probe[i]));
        hit = *offset;
    }
    emit_spill_load(output, offset, 11, instruction->inputs[1]);
    const uint32_t store = bytes == 8 ? UINT32_C(0xf9000000)
                         : bytes == 4 ? UINT32_C(0xb9000000)
                         : bytes == 2 ? UINT32_C(0x79000000) : UINT32_C(0x39000000);
    if (AARCH64_GUEST_ORDER_WORDS)
        emit_word(output, offset, UINT32_C(0xd5033abf)); /* dmb ishst */
    emit_word(output, offset, host_access(store | UINT32_C(12) << 5 | UINT32_C(11)));
    emit_guest_refill(output, cold, bytes | 256u, hit);
    emit_machine_guest_exit(output, cold, instruction, plan, 0);
}

static void emit_machine_guest_load(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan, size_t *cold) {
    const unsigned bytes = machine_memory_bytes(instruction->type);
    /* x9 address, x10 table, x12 host address; x11 and x13 are probe scratch. */
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    const int writing = (instruction->auxiliary & USIR_GUEST_LOAD_WRITE) != 0;
    const int canonical = (instruction->auxiliary & USIR_GUEST_LOAD_CANONICAL) != 0;
    const AccessGroup *group = access_group(
        plan, plan->program, (size_t)(instruction - plan->program->instructions));
    size_t hit;
    if (group)
        hit = emit_group_access(output, offset, cold, instruction, plan, group, bytes);
    else {
        if (writing) {
            /* The guard the following store applies; leaving here keeps that
             * store from leaving after flags have changed. */
            UsirInstruction guarded = *instruction;
            guarded.result = 13;
            guarded.type = usir_type_integer(64);
            guarded.immediate = guest_store_guarded(instruction);
            emit_constant(output, offset, &guarded);
            emit_word(output, offset, UINT32_C(0xcb0d012d)); /* sub x13,x9,x13 */
            emit_word(output, offset,
                      UINT32_C(0xf100001f) | USIR_GUEST_STORE_GUARD << 10 |
                          UINT32_C(13) << 5); /* cmp x13,#guard */
            emit_word(output, offset,
                      skr_tlb_probe_branch(3u, *offset / 4,
                                           *cold / 4 + AARCH64_GUEST_REFILL_WORDS));
        }
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                       writing ? AARCH64_MACHINE_STORE_TABLE_OFFSET
                                               : AARCH64_MACHINE_LOAD_TABLE_OFFSET, 3));
        /* A miss goes to the refill out of line. */
        const size_t miss = (*cold - *offset) / 4;
        uint32_t probe[SKR_AARCH64_TLB_PROBE_MAX_WORDS];
        const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 9, 10, 12, 11, 13,
                                                       bytes, miss);
        for (size_t i = 0; i < used; ++i)
            emit_word(output, offset, i + 1 < used ? probe[i] : probe_sum(probe[i]));
        hit = *offset;
    }
    const uint32_t load = bytes == 8 ? UINT32_C(0xf9400000)
                        : bytes == 4 ? UINT32_C(0xb9400000)
                        : bytes == 2 ? UINT32_C(0x79400000) : UINT32_C(0x39400000);
    emit_word(output, offset, host_access(load | UINT32_C(12) << 5 | UINT32_C(11)));
    if (AARCH64_GUEST_ORDER_WORDS)
        emit_word(output, offset, UINT32_C(0xd50339bf)); /* dmb ishld */
    if (canonical) {
        /* sbfx x13,x11,#0,#48 ; cmp x13,x11 ; b.ne stub (spill store, branch) */
        emit_word(output, offset, UINT32_C(0x9340bc00) | UINT32_C(11) << 5 | UINT32_C(13));
        emit_word(output, offset,
                  UINT32_C(0xeb00001f) | UINT32_C(11) << 16 | UINT32_C(13) << 5);
        /* A non-canonical value leaves; it is not a table miss. */
        emit_word(output, offset,
                  skr_tlb_probe_branch(1u, *offset / 4,
                                       *cold / 4 + AARCH64_GUEST_REFILL_WORDS));
    }
    emit_spill_store(output, offset, 11, instruction->result);
    emit_guest_refill(output, cold, bytes | (writing ? 256u : 0u), hit);
    emit_machine_guest_exit(output, cold, instruction, plan, 0);
}

/* XMM registers are not values of the block: each operation goes to the guest's
 * register file, through x10, with v0 and v1 as scratch. */
static void emit_xmm_base(uint8_t *output, size_t *offset) {
    emit_word(output, offset, memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                                   AARCH64_MACHINE_XMM_OFFSET, 3));
}

/* x10 holds the XMM array: gather the sign bit of each lane into w9. */
static void emit_machine_xmm_mask(uint8_t *output, size_t *offset,
                                  const UsirInstruction *instruction, uint32_t held) {
    const unsigned lane = instruction->auxiliary >> 8;
    const unsigned reg = USIR_XMM_REGISTER(instruction->auxiliary);
    /* The first shift reads the held register, or v0 after the load. */
    unsigned from = 0;
    if (held >> reg & 1u)
        from = (16 + reg) << 5;
    else
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0x3dc00000), 0, 10, reg * 16, 4)); /* ldr q0 */
    if (lane == 1) {
        emit_word(output, offset, UINT32_C(0x6f090400) | from); /* ushr v0.16b,#7 */
        emit_word(output, offset, UINT32_C(0x6f191400)); /* usra v0.8h,#7 */
        emit_word(output, offset, UINT32_C(0x6f321400)); /* usra v0.4s,#14 */
        emit_word(output, offset, UINT32_C(0x6f641400)); /* usra v0.2d,#28 */
    } else if (lane == 4) {
        emit_word(output, offset, UINT32_C(0x6f210400) | from); /* ushr v0.4s,#31 */
        emit_word(output, offset, UINT32_C(0x6f611400)); /* usra v0.2d,#31 */
    } else {
        emit_word(output, offset, UINT32_C(0x6f410400) | from); /* ushr v0.2d,#63 */
    }
    emit_word(output, offset, UINT32_C(0x0e013c09)); /* umov w9,v0.b[0] */
    emit_word(output, offset, UINT32_C(0x0e113c0a)); /* umov w10,v0.b[8] */
    /* orr w9,w9,w10,lsl #(lanes in the low half) */
    emit_word(output, offset, UINT32_C(0x2a0a0129) | (8u / lane) << 10);
    emit_spill_store(output, offset, 9, instruction->result);
}

static void emit_machine_xmm_access(uint8_t *output, size_t *offset,
                                    const UsirInstruction *instruction,
                                    const MachinePlan *plan, size_t *cold) {
    const int store = instruction->opcode == USIR_OP_XMM_STORE;
    const unsigned bytes = USIR_XMM_BYTES(instruction->reserved);
    const unsigned reg = USIR_XMM_REGISTER(instruction->reserved);
    const unsigned high = instruction->reserved & USIR_XMM_HIGH ? 8 : 0;
    const size_t exit_word = *cold / 4 + AARCH64_GUEST_REFILL_WORDS;
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    if (instruction->reserved & USIR_XMM_ALIGNED) {
        emit_word(output, offset, UINT32_C(0xf2400d3f)); /* tst x9,#15 */
        emit_word(output, offset, skr_tlb_probe_branch(1u, *offset / 4, exit_word));
    }
    if (store) {
        UsirInstruction guarded = *instruction;
        guarded.result = 13;
        guarded.type = usir_type_integer(64);
        guarded.immediate = xmm_store_guarded(instruction);
        emit_constant(output, offset, &guarded);
        emit_word(output, offset, UINT32_C(0xcb0d012d)); /* sub x13,x9,x13 */
        emit_word(output, offset,
                  UINT32_C(0xf100001f) | (USIR_GUEST_STORE_GUARD + 8) << 10 |
                      UINT32_C(13) << 5); /* cmp x13,#guard+8 */
        emit_word(output, offset, skr_tlb_probe_branch(3u, *offset / 4, exit_word));
    }
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                   store ? AARCH64_MACHINE_STORE_TABLE_OFFSET
                                         : AARCH64_MACHINE_LOAD_TABLE_OFFSET, 3));
    uint32_t probe[SKR_AARCH64_TLB_PROBE_MAX_WORDS];
    const size_t used = skr_aarch64_emit_tlb_probe(probe, 0, 9, 10, 12, 11, 13,
                                                   bytes, (*cold - *offset) / 4);
    for (size_t i = 0; i < used; ++i)
        emit_word(output, offset, i + 1 < used ? probe[i] : probe_sum(probe[i]));
    const size_t hit = *offset;
    /* ldr/str s, d or q: opcode and the log2 of the access size. */
    const unsigned scale = bytes == 16 ? 4 : bytes == 8 ? 3 : 2;
    const uint32_t load = bytes == 16 ? UINT32_C(0x3dc00000)
                        : bytes == 8 ? UINT32_C(0xfd400000) : UINT32_C(0xbd400000);
    const uint32_t save = bytes == 16 ? UINT32_C(0x3d800000)
                        : bytes == 8 ? UINT32_C(0xfd000000) : UINT32_C(0xbd000000);
    if (store) {
        emit_xmm_base(output, offset);
        emit_word(output, offset, memory_unsigned_word(load, 0, 10, reg * 16 + high, scale));
        if (AARCH64_GUEST_ORDER_WORDS)
            emit_word(output, offset, UINT32_C(0xd5033abf)); /* dmb ishst */
        emit_word(output, offset, host_access(memory_unsigned_word(save, 0, 12, 0, scale)));
    } else {
        const unsigned into =
            AARCH64_STATIC_REGS && !(instruction->auxiliary & USIR_XMM_LOAD_SCRATCH) ? 16 + reg : 0;
        emit_word(output, offset, host_access(memory_unsigned_word(load, into, 12, 0, scale)));
        if (AARCH64_GUEST_ORDER_WORDS)
            emit_word(output, offset, UINT32_C(0xd50339bf)); /* dmb ishld */
        /* The shorter loads cleared the rest of q0. */
        if (instruction->auxiliary & USIR_XMM_LOAD_SCRATCH) {
            emit_word(output, offset, memory_unsigned_word(UINT32_C(0x3d800000), 0, 17,
                                                           AARCH64_MACHINE_SCRATCH_OFFSET, 4));
            emit_word(output, offset, UINT32_C(0xd503201f)); /* nop: the sized length */
        } else {
            emit_xmm_base(output, offset);
            emit_word(output, offset,
                      memory_unsigned_word(UINT32_C(0x3d800000), into, 10, reg * 16, 4));
        }
    }
    emit_guest_refill(output, cold, bytes | (store ? 256u : 0u), hit);
    emit_machine_guest_exit(output, cold, instruction, plan, 0);
}

static void float_word(FloatCode *c, uint32_t word) { c->words[c->count++] = word; }

/* v1 = the source register, or the memory operand. x10 is the register file. */
static void xmm_source(FloatCode *c, unsigned from) {
    float_word(c, from == USIR_XMM_SCRATCH
                      ? memory_unsigned_word(UINT32_C(0x3dc00000), 1, 17,
                                             AARCH64_MACHINE_SCRATCH_OFFSET, 4)
                      : memory_unsigned_word(UINT32_C(0x3dc00000), 1, 10, from * 16, 4));
}

/* mov v(to).T[i], v(from).T[j] for 2-, 4- and 8-byte lanes. */
static void xmm_lane(FloatCode *c, unsigned bytes, unsigned to, unsigned i,
                     unsigned from, unsigned j) {
    const unsigned log = bytes == 8 ? 3 : bytes == 4 ? 2 : 1;
    const unsigned imm5 = i << (log + 1) | 1u << log, imm4 = j << log;
    float_word(c, UINT32_C(0x6e000400) | imm5 << 16 | imm4 << 11 | from << 5 | to);
}

/* The one-instruction integer operations, encoded for v0 = v0 op v1. */
static uint32_t xmm_integer_word(unsigned op) {
    switch (op) {
    case 0xfc: return UINT32_C(0x4e218400); case 0xfd: return UINT32_C(0x4e618400);
    case 0xfe: return UINT32_C(0x4ea18400); case 0xd4: return UINT32_C(0x4ee18400);
    case 0xf8: return UINT32_C(0x6e218400); case 0xf9: return UINT32_C(0x6e618400);
    case 0xfa: return UINT32_C(0x6ea18400); case 0xfb: return UINT32_C(0x6ee18400);
    case 0xdb: return UINT32_C(0x4e211c00); case 0xdf: return UINT32_C(0x4e601c20);
    case 0xeb: return UINT32_C(0x4ea11c00); case 0xef: return UINT32_C(0x6e211c00);
    case 0x74: return UINT32_C(0x6e218c00); case 0x75: return UINT32_C(0x6e618c00);
    case 0x76: return UINT32_C(0x6ea18c00); case 0x64: return UINT32_C(0x4e213400);
    case 0x65: return UINT32_C(0x4e613400); case 0x66: return UINT32_C(0x4ea13400);
    case 0xda: return UINT32_C(0x6e216c00); case 0xde: return UINT32_C(0x6e216400);
    case 0xea: return UINT32_C(0x4e616c00); case 0xee: return UINT32_C(0x4e616400);
    case 0xe0: return UINT32_C(0x6e211400); case 0xe3: return UINT32_C(0x6e611400);
    case 0xd5: return UINT32_C(0x4e619c00);
    case 0xec: return UINT32_C(0x4e210c00); case 0xed: return UINT32_C(0x4e610c00);
    case 0xdc: return UINT32_C(0x6e210c00); case 0xdd: return UINT32_C(0x6e610c00);
    case 0xe8: return UINT32_C(0x4e212c00); case 0xe9: return UINT32_C(0x4e612c00);
    case 0xd8: return UINT32_C(0x6e212c00); case 0xd9: return UINT32_C(0x6e612c00);
    case 0x60: return UINT32_C(0x4e013800); case 0x61: return UINT32_C(0x4e413800);
    case 0x62: return UINT32_C(0x4e813800); case 0x6c: return UINT32_C(0x4ec13800);
    case 0x68: return UINT32_C(0x4e017800); case 0x69: return UINT32_C(0x4e417800);
    case 0x6a: return UINT32_C(0x4e817800); case 0x6d: return UINT32_C(0x4ec17800);
    default: return 0;
    }
}

/* Guest XMM registers already read stay in v16-v31 for the XMM operations that
 * follow in the same block. Every write goes to the register file at once, so
 * nothing outside the straight line sees a difference; only the reload, and the
 * wait for the store it reloads from, is saved. A guest access may call the
 * refill handler on its way, which keeps none of v16-v31. */
static void xmm_hold(FloatCode *c, uint32_t *held, unsigned index) {
    if (!(*held >> index & 1u))
        float_word(c, memory_unsigned_word(UINT32_C(0x3dc00000), 16 + index, 10, index * 16, 4));
    *held |= UINT32_C(1) << index;
}

/* The operation on the held registers, or zero to have the general form. */
static int xmm_held_code(FloatCode *c, const UsirInstruction *instruction, uint32_t *held) {
    const unsigned to = instruction->auxiliary & 0xffu;
    const unsigned source = (instruction->auxiliary >> 8) & 0xffu;
    const unsigned kind = (instruction->auxiliary >> 16) & 0xffu;
    const unsigned immediate = instruction->auxiliary >> 24;
    const unsigned d = 16 + to;
    const int from_held = source < 16 && (*held >> source & 1u);
    uint32_t word = 0;
    switch (kind) {
    case USIR_XMM_XOR: word = xmm_integer_word(0xef); break;
    case USIR_XMM_OR: word = xmm_integer_word(0xeb); break;
    case USIR_XMM_AND: word = xmm_integer_word(0xdb); break;
    case USIR_XMM_INTEGER:
        if (immediate == 0xe4 || immediate == 0xe5 || immediate == 0xf4 || immediate == 0xf5 ||
            immediate == 0x63 || immediate == 0x67 || immediate == 0x6b)
            return 0;
        word = xmm_integer_word(immediate);
        break;
    case USIR_XMM_MOVE:
    case USIR_XMM_MOVQ: {
        const int low = kind == USIR_XMM_MOVQ; /* a D register clears the upper half */
        if (from_held)
            float_word(c, low ? UINT32_C(0x1e604000) | (16 + source) << 5 | d
                              : UINT32_C(0x4ea01c00) | (16 + source) << 16 |
                                    (16 + source) << 5 | d);
        else if (source == USIR_XMM_SCRATCH)
            float_word(c, memory_unsigned_word(low ? UINT32_C(0xfd400000) : UINT32_C(0x3dc00000),
                                               d, 17, AARCH64_MACHINE_SCRATCH_OFFSET,
                                               low ? 3 : 4));
        else
            float_word(c, memory_unsigned_word(low ? UINT32_C(0xfd400000) : UINT32_C(0x3dc00000),
                                               d, 10, source * 16, low ? 3 : 4));
        goto store;
    }
    case USIR_XMM_SHIFT: {
        if (immediate <= 1u) return 0; /* whole-register byte shifts */
        const unsigned lane = (immediate & 3u) == 1 ? 16 : (immediate & 3u) == 2 ? 32 : 64;
        const int left = immediate >= 0xf0, arithmetic = immediate >= 0xe0 && immediate < 0xf0;
        unsigned amount = source;
        if (!amount || (amount >= lane && !arithmetic)) return 0;
        if (amount >= lane) amount = lane - 1;
        const uint32_t base = left ? UINT32_C(0x4f005400)
                            : arithmetic ? UINT32_C(0x4f000400) : UINT32_C(0x6f000400);
        xmm_hold(c, held, to);
        float_word(c, base | (left ? lane + amount : 2 * lane - amount) << 16 | d << 5 | d);
        goto store;
    }
    default:
        return 0;
    }
    if (!word) return 0;
    const unsigned rn = word >> 5 & 31u, rm = word >> 16 & 31u;
    unsigned m = 1; /* a memory operand is read into v1 */
    if (source == USIR_XMM_SCRATCH) xmm_source(c, source);
    else {
        xmm_hold(c, held, source);
        m = 16 + source;
    }
    if (kind == USIR_XMM_XOR && source == to)
        word = UINT32_C(0x4f00e400) | d; /* movi: zero, without waiting for the old value */
    else {
        xmm_hold(c, held, to);
        word = (word & ~(31u << 16 | 31u << 5 | 31u)) | (rn ? m : d) << 5 | (rm ? m : d) << 16 | d;
    }
    float_word(c, word);
store:
    float_word(c, memory_unsigned_word(UINT32_C(0x3d800000), d, 10, to * 16, 4));
    *held |= UINT32_C(1) << to;
    return 1;
}

static FloatCode xmm_code(const UsirInstruction *instruction, uint32_t *held) {
    FloatCode code = {.count = 0, .exits = 0};
    FloatCode *const c = &code;
    const unsigned to = (instruction->auxiliary & 0xffu) * 16;
    const unsigned source = (instruction->auxiliary >> 8) & 0xffu;
    const unsigned kind = (instruction->auxiliary >> 16) & 0xffu;
    const unsigned immediate = instruction->auxiliary >> 24;
    const unsigned from = source * 16;
    unsigned result = 0; /* the vector stored to the destination */
    const uint32_t load_to = memory_unsigned_word(UINT32_C(0x3dc00000), 0, 10, to, 4);
    float_word(c, memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                       AARCH64_MACHINE_XMM_OFFSET, 3));
    if (held) {
        if (xmm_held_code(c, instruction, held)) return code;
        *held &= ~(UINT32_C(1) << (instruction->auxiliary & 0xffu));
    }
    switch (kind) {
    case USIR_XMM_MOVE_LOW32:
    case USIR_XMM_MOVE_LOW64:
    case USIR_XMM_UNPACK_LOW64:
    case USIR_XMM_HIGH_TO_LOW: {
        const unsigned low32 = kind == USIR_XMM_MOVE_LOW32;
        const uint32_t load = low32 ? UINT32_C(0xb9400000) : UINT32_C(0xf9400000);
        const uint32_t save = low32 ? UINT32_C(0xb9000000) : UINT32_C(0xf9000000);
        const unsigned scale = low32 ? 2 : 3;
        const unsigned high = kind == USIR_XMM_HIGH_TO_LOW ? 8 : 0;
        float_word(c, source == USIR_XMM_SCRATCH
                          ? memory_unsigned_word(load, 11, 17,
                                                 AARCH64_MACHINE_SCRATCH_OFFSET + high, scale)
                          : memory_unsigned_word(load, 11, 10, from + high, scale));
        float_word(c, memory_unsigned_word(save, 11, 10,
                                           to + (kind == USIR_XMM_UNPACK_LOW64 ? 8 : 0), scale));
        return code;
    }
    case USIR_XMM_MOVE:
        xmm_source(c, source);
        result = 1;
        break;
    case USIR_XMM_MOVQ: /* ldr d clears the upper half */
        float_word(c, memory_unsigned_word(UINT32_C(0xfd400000), 0, 10, from, 3));
        break;
    case USIR_XMM_XOR:
    case USIR_XMM_OR:
    case USIR_XMM_AND:
        float_word(c, load_to);
        xmm_source(c, source);
        float_word(c, xmm_integer_word(kind == USIR_XMM_XOR ? 0xef
                                       : kind == USIR_XMM_OR ? 0xeb : 0xdb));
        break;
    case USIR_XMM_INTEGER:
        float_word(c, load_to);
        xmm_source(c, source);
        switch (immediate) {
        case 0xe4: case 0xe5: { /* high halves of the 16-bit products */
            const uint32_t u = immediate == 0xe4 ? UINT32_C(0x20000000) : 0;
            float_word(c, UINT32_C(0x0e61c002) | u); /* [su]mull v2.4s */
            float_word(c, UINT32_C(0x4e61c003) | u); /* [su]mull2 v3.4s */
            float_word(c, UINT32_C(0x0f108440));     /* shrn v0.4h,v2.4s,#16 */
            float_word(c, UINT32_C(0x4f108460));     /* shrn2 v0.8h,v3.4s,#16 */
            break;
        }
        case 0xf4: /* PMULUDQ: the even 32-bit lanes */
            float_word(c, UINT32_C(0x0ea12800)); /* xtn v0.2s,v0.2d */
            float_word(c, UINT32_C(0x0ea12821)); /* xtn v1.2s,v1.2d */
            float_word(c, UINT32_C(0x2ea1c000)); /* umull v0.2d,v0.2s,v1.2s */
            break;
        case 0xf5: /* PMADDWD */
            float_word(c, UINT32_C(0x0e61c002));
            float_word(c, UINT32_C(0x4e61c003));
            float_word(c, UINT32_C(0x4ea3bc40)); /* addp v0.4s,v2.4s,v3.4s */
            break;
        case 0x63: case 0x67: case 0x6b: { /* packs */
            const uint32_t narrow = immediate == 0x63 ? UINT32_C(0x0e214802)
                                  : immediate == 0x67 ? UINT32_C(0x2e212802)
                                                      : UINT32_C(0x0e614802);
            float_word(c, narrow);
            float_word(c, narrow | UINT32_C(0x40000000) | 1u << 5); /* ...2 from v1 */
            result = 2;
            break;
        }
        default:
            float_word(c, xmm_integer_word(immediate));
            break;
        }
        break;
    case USIR_XMM_SHIFT: {
        const unsigned count = source;
        if (immediate <= 1u) { /* bytes */
            float_word(c, load_to);
            if (!count) break;
            float_word(c, UINT32_C(0x4f00e402)); /* movi v2.16b,#0 */
            if (count >= 16) { result = 2; break; }
            float_word(c, immediate == 0
                              ? UINT32_C(0x6e020000) | count << 11          /* ext v0,v0,v2 */
                              : UINT32_C(0x6e000040) | (16 - count) << 11); /* ext v0,v2,v0 */
            break;
        }
        const unsigned lane = (immediate & 3u) == 1 ? 16 : (immediate & 3u) == 2 ? 32 : 64;
        const int left = immediate >= 0xf0, arithmetic = immediate >= 0xe0 && immediate < 0xf0;
        unsigned amount = count;
        float_word(c, load_to);
        if (!amount) break;
        if (amount >= lane) {
            if (arithmetic) amount = lane - 1;
            else { float_word(c, UINT32_C(0x4f00e400)); break; } /* movi v0.16b,#0 */
        }
        const uint32_t base = left ? UINT32_C(0x4f005400)
                            : arithmetic ? UINT32_C(0x4f000400) : UINT32_C(0x6f000400);
        float_word(c, base | (left ? lane + amount : 2 * lane - amount) << 16);
        break;
    }
    case USIR_XMM_SHUFFLE32:
        xmm_source(c, source);
        for (unsigned i = 0; i < 4; ++i) xmm_lane(c, 4, 2, i, 1, immediate >> (2 * i) & 3u);
        result = 2;
        break;
    case USIR_XMM_SHUFPS:
        float_word(c, load_to);
        xmm_source(c, source);
        for (unsigned i = 0; i < 4; ++i)
            xmm_lane(c, 4, 2, i, i < 2 ? 0 : 1, immediate >> (2 * i) & 3u);
        result = 2;
        break;
    case USIR_XMM_SHUFPD:
        float_word(c, load_to);
        xmm_source(c, source);
        xmm_lane(c, 8, 2, 0, 0, immediate & 1u);
        xmm_lane(c, 8, 2, 1, 1, immediate >> 1 & 1u);
        result = 2;
        break;
    case USIR_XMM_SHUFFLE_LOW16:
    case USIR_XMM_SHUFFLE_HIGH16: {
        const unsigned start = kind == USIR_XMM_SHUFFLE_HIGH16 ? 4 : 0;
        xmm_source(c, source);
        float_word(c, UINT32_C(0x4ea11c22)); /* mov v2.16b,v1.16b */
        for (unsigned i = 0; i < 4; ++i)
            xmm_lane(c, 2, 2, start + i, 1, start + (immediate >> (2 * i) & 3u));
        result = 2;
        break;
    }
    default:
        break;
    }
    float_word(c, memory_unsigned_word(UINT32_C(0x3d800000), result, 10, to, 4));
    return code;
}

static void emit_machine_xmm_op(uint8_t *output, size_t *offset,
                                const UsirInstruction *instruction, uint32_t held) {
    const FloatCode code = xmm_code(instruction, AARCH64_STATIC_REGS ? &held : NULL);
    for (unsigned i = 0; i < code.count; ++i) emit_word(output, offset, code.words[i]);
}

/* SSE arithmetic on the guest's register file with the host's FPU: v0 and v1
 * are the operands, v2 the result, v3-v7 and x9-x11 scratch. The words are
 * built apart from their place so that sizing and emission cannot disagree;
 * `exits` marks the branches to the side exit, emitted with offset zero. */



/* cbz, cbnz or b.cond to the side exit. */
static void float_exit(FloatCode *c, uint32_t branch) {
    c->exits |= UINT64_C(1) << c->count;
    float_word(c, branch);
}

/* Leave if the low lane of v0 or v1 (from = 0 or 1) is denormal; x86 reports
 * that with its own exception flag, the host does not. */
static void float_denormal_exit(FloatCode *c, unsigned from, int wide) {
    float_word(c, (wide ? UINT32_C(0x9e660009) : UINT32_C(0x1e260009)) | from << 5); /* fmov */
    if (wide) {
        float_word(c, UINT32_C(0xd37ff929)); /* lsl x9,x9,#1 */
        float_word(c, UINT32_C(0xd1000529)); /* sub x9,x9,#1 */
        float_word(c, UINT32_C(0xd375fd29)); /* lsr x9,x9,#53 */
        float_exit(c, UINT32_C(0xb4000009)); /* cbz x9 */
    } else {
        float_word(c, UINT32_C(0x531f7929)); /* lsl w9,w9,#1 */
        float_word(c, UINT32_C(0x51000529)); /* sub w9,w9,#1 */
        float_word(c, UINT32_C(0x53187d29)); /* lsr w9,w9,#24 */
        float_exit(c, UINT32_C(0x34000009)); /* cbz w9 */
    }
}

/* Leave for a result at or below the smallest normal, apart from exact zeros.
 * x86 finds a product or quotient tiny after rounding, the host before it, and
 * under FTZ x86 also flushes the exact denormal sum or difference. A zero from
 * add or subtract is exact; one from multiply, divide or narrowing is exact only
 * for a zero operand. */
static void float_tiny_exit(FloatCode *c, int wide, unsigned kind) {
    float_word(c, wide ? UINT32_C(0x9e660049) : UINT32_C(0x1e260049)); /* fmov ,d2 */
    float_word(c, wide ? UINT32_C(0xd37ff929) : UINT32_C(0x531f7929)); /* lsl #1 */
    float_word(c, wide ? UINT32_C(0xd100052b) : UINT32_C(0x5100052b)); /* sub 11,9,#1 */
    float_word(c, wide ? UINT32_C(0xd375fd6b) : UINT32_C(0x53187d6b)); /* lsr 11 */
    float_exit(c, wide ? UINT32_C(0xb400000b) : UINT32_C(0x3400000b)); /* cbz 11 */
    if (kind == USIR_FLOAT_ADD || kind == USIR_FLOAT_SUB) return;
    const uint32_t lsl = wide ? UINT32_C(0xd37ff929) : UINT32_C(0x531f7929);
    const uint32_t nonzero = wide ? UINT32_C(0xb5000009) : UINT32_C(0x35000009);
    const uint32_t first = wide ? UINT32_C(0x9e660009) : UINT32_C(0x1e260009); /* fmov ,d0 */
    if (kind == USIR_FLOAT_MUL) {
        float_word(c, nonzero | 7u << 5); /* done */
        float_word(c, first);
        float_word(c, lsl);
        float_word(c, (wide ? UINT32_C(0xb4000009) : UINT32_C(0x34000009)) | 4u << 5); /* done */
        float_word(c, first | 1u << 5);
        float_word(c, lsl);
        float_exit(c, nonzero);
    } else { /* a zero dividend, or narrowing a zero */
        float_word(c, nonzero | 4u << 5); /* done */
        if (kind == USIR_FLOAT_NARROW) {
            float_word(c, UINT32_C(0x9e660029)); /* fmov x9,d1 */
            float_word(c, UINT32_C(0xd37ff929)); /* lsl x9,x9,#1 */
            float_exit(c, UINT32_C(0xb5000009)); /* cbnz x9 */
        } else {
            float_word(c, first);
            float_word(c, lsl);
            float_exit(c, nonzero);
        }
    }
}

/* Scalar and packed add, subtract, multiply, divide, minimum, maximum and square
 * root; comparisons; conversions. */
static FloatCode float_code(const UsirInstruction *instruction) {
    FloatCode code = {{0}, 0, 0};
    FloatCode *const c = &code;
    const unsigned kind = instruction->auxiliary >> 24;
    const unsigned flags = instruction->reserved;
    const unsigned to = ((instruction->auxiliary >> 16) & 15u) * 16;
    const unsigned from = ((instruction->auxiliary >> 20) & 15u) * 16;
    const int wide = (flags & USIR_FLOAT_DOUBLE) != 0; /* floating operand width */
    const int wide_int = (flags & USIR_FLOAT_WIDE) != 0;
    const unsigned scale = wide ? 3 : 2;
    const uint32_t load = wide ? UINT32_C(0xfd400000) : UINT32_C(0xbd400000);
    const uint32_t save = wide ? UINT32_C(0xfd000000) : UINT32_C(0xbd000000);
    if (flags & USIR_FLOAT_CHECK_MXCSR) {
        float_word(c, memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                                           AARCH64_MACHINE_MXCSR_OFFSET, 3));
        float_word(c, UINT32_C(0xb9400129)); /* ldr w9,[x9] */
        /* FTZ and DAZ are left out: every denormal in or out leaves the block. */
        float_word(c, UINT32_C(0x12191d29)); /* and w9,w9,#0x7f80 */
        float_word(c, UINT32_C(0x52191529)); /* eor w9,w9,#0x1f80 */
        float_exit(c, UINT32_C(0x35000009)); /* cbnz w9 */
    }
    float_word(c, memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                       AARCH64_MACHINE_XMM_OFFSET, 3));
    if (flags & USIR_FLOAT_PACKED) {
        const uint32_t q = wide ? UINT32_C(0x00400000) : 0; /* .2d over .4s */
        const uint32_t exponent = wide ? UINT32_C(0x6f4b0400) : UINT32_C(0x6f280400);
        const int unary = kind == USIR_FLOAT_SQRT;
        if (!unary) float_word(c, memory_unsigned_word(UINT32_C(0x3dc00000), 0, 10, to, 4));
        if (flags & USIR_FLOAT_SCRATCH) xmm_source(c, USIR_XMM_SCRATCH);
        else xmm_source(c, from / 16);
        /* Denormal lanes: a zero exponent and a nonzero magnitude, in v4. */
        for (unsigned operand = unary; operand < 2; ++operand) {
            const unsigned t = operand ? 6 : 3, m = operand ? 7 : 4;
            float_word(c, (wide ? UINT32_C(0x4f415400) : UINT32_C(0x4f215400)) |
                              operand << 5 | t);                  /* shl t,v,#1 */
            float_word(c, exponent | t << 5 | m);                 /* ushr m,t,#exp */
            float_word(c, UINT32_C(0x4ea09800) | q | m << 5 | m); /* cmeq m,m,#0 */
            float_word(c, UINT32_C(0x4ea08c00) | q | t << 16 | t << 5 | (operand ? 6 : 5));
            float_word(c, UINT32_C(0x4e201c00) | (operand ? 6u : 5u) << 16 | m << 5 | m);
        }
        if (!unary) float_word(c, UINT32_C(0x4ea71c84)); /* orr v4,v4,v7 */
        else float_word(c, UINT32_C(0x4ea71ce4));        /* mov v4,v7 */
        float_word(c, UINT32_C(0x6e30a884));             /* umaxv b4,v4 */
        float_word(c, UINT32_C(0x1e260089));             /* fmov w9,s4 */
        float_exit(c, UINT32_C(0x35000009));
        if (kind == USIR_FLOAT_MIN || kind == USIR_FLOAT_MAX) {
            /* NaN operands decide which operand x86 returns: leave. */
            float_word(c, UINT32_C(0x4e20e403) | q); /* fcmeq v3,v0,v0 */
            float_word(c, UINT32_C(0x4e21e424) | q); /* fcmeq v4,v1,v1 */
            float_word(c, UINT32_C(0x4e241c63));     /* and v3,v3,v4 */
            float_word(c, UINT32_C(0x6e31a863));     /* uminv b3,v3 */
            float_word(c, UINT32_C(0x1e260069));     /* fmov w9,s3 */
            float_exit(c, UINT32_C(0x34000009));
            float_word(c, (kind == USIR_FLOAT_MIN ? UINT32_C(0x6ea0e424)
                                                  : UINT32_C(0x6ea1e404)) | q); /* fcmgt v4 */
            float_word(c, UINT32_C(0x6e611c04));     /* bsl v4,v0,v1 */
            float_word(c, UINT32_C(0x4ea41c82));     /* mov v2,v4 */
        } else {
            static const uint32_t operation[] = {0x4e21d402u, 0x4ea1d402u, 0x6e21dc02u,
                                                 0x6e21fc02u, 0x6ea1f822u};
            float_word(c, operation[kind] | q);
            float_word(c, UINT32_C(0x4e22e443) | q); /* fcmeq v3,v2,v2 */
            float_word(c, UINT32_C(0x6e31a863));
            float_word(c, UINT32_C(0x1e260069));
            float_exit(c, UINT32_C(0x34000009));
        }
        if (kind == USIR_FLOAT_ADD || kind == USIR_FLOAT_SUB) {
            /* Denormal result lanes, which FTZ would flush. */
            float_word(c, (wide ? UINT32_C(0x4f415446) : UINT32_C(0x4f215446))); /* shl v6,v2 */
            float_word(c, exponent | 6u << 5 | 7u);                 /* ushr v7,v6 */
            float_word(c, UINT32_C(0x4ea09800) | q | 7u << 5 | 7u); /* cmeq v7,v7,#0 */
            float_word(c, UINT32_C(0x4ea08c00) | q | 6u << 16 | 6u << 5 | 6u);
            float_word(c, UINT32_C(0x4e261ce7));                    /* and v7,v7,v6 */
            float_word(c, UINT32_C(0x6e30a8e4));                    /* umaxv b4,v7 */
            float_word(c, UINT32_C(0x1e260089));
            float_exit(c, UINT32_C(0x35000009));
        }
        if (kind == USIR_FLOAT_MUL || kind == USIR_FLOAT_DIV) {
            float_word(c, (wide ? UINT32_C(0x4f415443) : UINT32_C(0x4f215443))); /* shl v3,v2 */
            if (wide) {
                float_word(c, UINT32_C(0xd2e00409)); /* mov x9,#1<<53 */
                float_word(c, UINT32_C(0x4e080d26)); /* dup v6.2d,x9 */
            } else {
                float_word(c, UINT32_C(0x52a02009)); /* mov w9,#1<<24 */
                float_word(c, UINT32_C(0x4e040d26)); /* dup v6.4s,w9 */
            }
            float_word(c, UINT32_C(0x6ea33cc4) | q); /* cmhs v4,v6,v3: tiny */
            float_word(c, UINT32_C(0x4ea0d805) | q); /* fcmeq v5,v0,#0 */
            if (kind == USIR_FLOAT_MUL) {
                float_word(c, UINT32_C(0x4ea0d827) | q); /* fcmeq v7,v1,#0 */
                float_word(c, UINT32_C(0x4ea71ca5));     /* orr v5,v5,v7 */
            }
            float_word(c, UINT32_C(0x4e651c84)); /* bic v4,v4,v5 */
            float_word(c, UINT32_C(0x6e30a884));
            float_word(c, UINT32_C(0x1e260089));
            float_exit(c, UINT32_C(0x35000009));
        }
        float_word(c, memory_unsigned_word(UINT32_C(0x3d800000), 2, 10, to, 4));
        return code;
    }
    if (kind == USIR_FLOAT_FROM_INT) {
        float_word(c, memory_unsigned_word(UINT32_C(0xf9400000), 9, 31,
                                           spill_offset(instruction->inputs[0]), 3));
        float_word(c, UINT32_C(0x1e220122) | (wide_int ? UINT32_C(0x80000000) : 0) |
                          (wide ? UINT32_C(0x00400000) : 0)); /* scvtf v2,9 */
        float_word(c, memory_unsigned_word(save, 2, 10, to, scale));
        return code;
    }
    const int binary = kind != USIR_FLOAT_SQRT && kind != USIR_FLOAT_TO_INT &&
                       kind != USIR_FLOAT_TRUNCATE && kind != USIR_FLOAT_WIDEN &&
                       kind != USIR_FLOAT_NARROW;
    if (binary) float_word(c, memory_unsigned_word(load, 0, 10, to, scale));
    if (flags & USIR_FLOAT_VALUE) {
        float_word(c, memory_unsigned_word(UINT32_C(0xf9400000), 9, 31,
                                           spill_offset(instruction->inputs[0]), 3));
        float_word(c, wide ? UINT32_C(0x9e670121) : UINT32_C(0x1e270121)); /* fmov v1,9 */
    } else
        float_word(c, memory_unsigned_word(load, 1, 10, from, scale));
    if (kind == USIR_FLOAT_TO_INT || kind == USIR_FLOAT_TRUNCATE) {
        float_denormal_exit(c, 1, wide); /* exact zero under DAZ, inexact without */
        float_word(c, wide ? UINT32_C(0x1e612020) : UINT32_C(0x1e212020)); /* fcmp v1,v1 */
        float_exit(c, UINT32_C(0x54000006));                              /* b.vs */
        float_word(c, (kind == USIR_FLOAT_TRUNCATE ? UINT32_C(0x1e380029) : UINT32_C(0x1e200029)) |
                          (wide_int ? UINT32_C(0x80000000) : 0) |
                          (wide ? UINT32_C(0x00400000) : 0)); /* fcvtzs or fcvtns 9,v1 */
        /* The host saturates where x86 gives the indefinite integer: leave on
         * either end of the range, the two exact values included. */
        if (wide_int) {
            float_word(c, UINT32_C(0xca89fd2b)); /* eor x11,x9,x9,asr #63 */
            float_word(c, UINT32_C(0x9100056b)); /* add x11,x11,#1 */
            float_word(c, UINT32_C(0xd37ffd6b)); /* lsr x11,x11,#63 */
        } else {
            float_word(c, UINT32_C(0x4a897d2b));
            float_word(c, UINT32_C(0x1100056b));
            float_word(c, UINT32_C(0x531f7d6b));
        }
        float_exit(c, UINT32_C(0x3500000b)); /* cbnz w11 */
        float_word(c, memory_unsigned_word(UINT32_C(0xf9000000), 9, 31,
                                           spill_offset(instruction->result), 3));
        return code;
    }
    if (binary) float_denormal_exit(c, 0, wide);
    float_denormal_exit(c, 1, wide);
    if (kind == USIR_FLOAT_COMPARE) {
        float_word(c, wide ? UINT32_C(0x1e612000) : UINT32_C(0x1e212000)); /* fcmp v0,v1 */
        float_exit(c, UINT32_C(0x54000006));
        float_word(c, UINT32_C(0x1a9f57e9)); /* cset w9,mi */
        float_word(c, UINT32_C(0x1a9f17eb)); /* cset w11,eq */
        float_word(c, UINT32_C(0x2a0b1929)); /* orr w9,w9,w11,lsl #6 */
        float_word(c, memory_unsigned_word(UINT32_C(0xf9000000), 9, 31,
                                           spill_offset(instruction->result), 3));
        return code;
    }
    const uint32_t d = wide ? UINT32_C(0x00400000) : 0;
    switch (kind) {
    case USIR_FLOAT_MIN:
    case USIR_FLOAT_MAX:
        float_word(c, UINT32_C(0x1e212000) | d); /* fcmp v0,v1 */
        float_exit(c, UINT32_C(0x54000006));
        float_word(c, (kind == USIR_FLOAT_MIN ? UINT32_C(0x1e214c02) : UINT32_C(0x1e21cc02)) | d);
        break;
    case USIR_FLOAT_WIDEN:
        float_word(c, UINT32_C(0x1e22c022)); /* fcvt d2,s1 */
        break;
    case USIR_FLOAT_NARROW:
        float_word(c, UINT32_C(0x1e624022)); /* fcvt s2,d1 */
        break;
    case USIR_FLOAT_SQRT:
        float_word(c, UINT32_C(0x1e21c022) | d);
        break;
    default: {
        static const uint32_t operation[] = {0x1e212802u, 0x1e213802u, 0x1e210802u, 0x1e211802u};
        float_word(c, operation[kind] | d);
        break;
    }
    }
    const int out_wide = kind == USIR_FLOAT_WIDEN || (wide && kind != USIR_FLOAT_NARROW);
    if (kind != USIR_FLOAT_MIN && kind != USIR_FLOAT_MAX) {
        float_word(c, out_wide ? UINT32_C(0x1e622040) : UINT32_C(0x1e222040)); /* fcmp v2,v2 */
        float_exit(c, UINT32_C(0x54000006));
    }
    if (kind == USIR_FLOAT_ADD || kind == USIR_FLOAT_SUB || kind == USIR_FLOAT_MUL ||
        kind == USIR_FLOAT_DIV || kind == USIR_FLOAT_NARROW)
        float_tiny_exit(c, out_wide, kind);
    float_word(c, memory_unsigned_word(out_wide ? UINT32_C(0xfd000000) : UINT32_C(0xbd000000), 2,
                                       10, to, out_wide ? 3 : 2));
    return code;
}

static void emit_machine_xmm_float(uint8_t *output, size_t *offset,
                                   const UsirInstruction *instruction, const MachinePlan *plan,
                                   size_t *cold) {
    const FloatCode code = float_code(instruction);
    for (unsigned i = 0; i < code.count; ++i) {
        uint32_t word = code.words[i];
        if (code.exits >> i & 1u)
            word |= (uint32_t)(((*cold - *offset) / 4) & 0x7ffffu) << 5;
        emit_word(output, offset, word);
    }
    emit_machine_guest_exit(output, cold, instruction, plan, 0);
}


#if AARCH64_STRING_EXITS
static void emit_machine_string(uint8_t *output, size_t *offset,
                                const UsirInstruction *instruction, const MachinePlan *plan) {
    /* Written out before the call: it clobbers where the operands wait. */
    MachinePlan paid = *plan;
    paid.waiting = NULL;
    if (plan->waiting && plan->waiting->mask) {
        PendingFlags written = *plan->waiting;
        emit_flag_flush(output, offset, &written, plan->program, plan);
    }
    const UsirInstruction *next = constant_definition(
        plan->program, (size_t)(instruction - plan->program->instructions),
        instruction->inputs[0]);
    emit_word(output, offset, UINT32_C(0xa9005233)); /* stp x19,x20,[x17] */
    emit_word(output, offset, UINT32_C(0xa9036a39)); /* stp x25,x26,[x17,#48] */
    emit_word(output, offset, UINT32_C(0xaa1103e9)); /* mov x9,x17 */
    const unsigned info = USIR_MISS_STRING |
                          (instruction->auxiliary >> USIR_DISPATCH_STRING_SHIFT & 0x1fu);
    /* The call of emit_guest_refill, but the homes are reloaded either way
     * before the answer is looked at. */
    emit_word(output, offset, UINT32_C(0xaa1e03eb));             /* mov x11,x30 */
    emit_word(output, offset, UINT32_C(0x5280000a) | info << 5); /* movz w10,#info */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9400000), 16, 17,
                                   (unsigned)offsetof(UsirMachine, refill_stub), 3));
    emit_word(output, offset, UINT32_C(0xd63f0200));             /* blr x16 */
    emit_word(output, offset, UINT32_C(0xaa0b03fe));             /* mov x30,x11 */
    emit_word(output, offset, UINT32_C(0xa9405233)); /* ldp x19,x20,[x17] */
    emit_word(output, offset, UINT32_C(0xa9436a39)); /* ldp x25,x26,[x17,#48] */
    size_t branch = *offset;
    emit_word(output, offset, 0); /* cbnz x16,done: filled in below */
    const UsirInstruction side = string_side_exit(instruction);
    emit_machine_guest_exit(output, offset, &side, &paid, 0);
    const uint32_t done = UINT32_C(0xb5000010) |
                          ((uint32_t)((*offset - branch) / 4) & 0x7ffffu) << 5;
    emit_word(output, &branch, done);
    emit_machine_static_exit(output, offset, instruction->auxiliary & 0xfffu,
                             constant_value(next), SIZE_MAX, 0);
}
#endif

static void emit_machine_dispatch(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan) {
#if AARCH64_STRING_EXITS
    if (instruction->auxiliary & USIR_DISPATCH_STRING) {
        emit_machine_string(output, offset, instruction, plan);
        return;
    }
#endif
#ifdef SKR_X64_SYSCALL_EXIT
    if (instruction->auxiliary & USIR_DISPATCH_SYSCALL) {
        if (plan->waiting && plan->waiting->mask) {
            PendingFlags written = *plan->waiting;
            emit_flag_flush(output, offset, &written, plan->program, plan);
        }
        emit_spill_load(output, offset, 9, instruction->inputs[0]);
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                       AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
        emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
        emit_word(output, offset,
                  memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                       AARCH64_MACHINE_EXITED_OFFSET, 2));
        emit_machine_field(output, offset, 0, 10, offsetof(UsirMachine, system_exit));
        emit_machine_exit(output, offset, plan, instruction->auxiliary & 0xfffu, 0u);
        return;
    }
#endif
#if AARCH64_DIRECT_LINKS
    const UsirInstruction *fixed = constant_definition(
        plan->program, (size_t)(instruction - plan->program->instructions),
        instruction->inputs[0]);
    if (fixed) {
        const unsigned count = instruction->auxiliary & 0xfffu;
        size_t elided = 0;
#if AARCH64_RETURN_CACHE
        if (instruction->auxiliary & USIR_DISPATCH_CALL) {
            if (plan->waiting && plan->waiting->mask) {
                PendingFlags written = *plan->waiting;
                emit_flag_flush(output, offset, &written, plan->program, plan);
            }
            emit_machine_static_call(output, offset, count, constant_value(fixed),
                                     instruction->immediate);
            return;
        }
#endif
        if (plan->waiting && plan->waiting->mask) {
            elided = emit_machine_static_elided(output, offset, count);
            PendingFlags written = *plan->waiting;
            emit_flag_flush(output, offset, &written, plan->program, plan);
        }
        emit_machine_static_exit(output, offset, count, constant_value(fixed), SIZE_MAX, elided);
        return;
    }
#endif
#if AARCH64_RETURN_CACHE
    const int call = (instruction->auxiliary & USIR_DISPATCH_CALL) != 0;
    const int back = (instruction->auxiliary & USIR_DISPATCH_RETURN) != 0;
#else
    enum { call = 0, back = 0 };
#endif
    if (plan->waiting && plan->waiting->mask) {
#if AARCH64_FLAG_ELIDE
        if (!call && !back) {
        emit_spill_load(output, offset, 9, instruction->inputs[0]);
        emit_machine_elided_exit(output, offset, plan, instruction->auxiliary & 0xfffu, 9u);
        }
#endif
        PendingFlags written = *plan->waiting;
        emit_flag_flush(output, offset, &written, plan->program, plan);
    }
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
#if AARCH64_RETURN_CACHE
    if (back) emit_machine_return(output, offset, instruction->auxiliary & 0xfffu);
#endif
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 9, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280002a)); /* movz w10,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 10, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
#if AARCH64_RETURN_CACHE
    if (call) {
        /* The table lookup of emit_machine_exit, with blr for br. */
        const unsigned retired = instruction->auxiliary & 0xfffu;
        const uint64_t after = instruction->immediate;
        emit_stack_adjust(output, offset, plan->frame_size, 0);
        emit_machine_field(output, offset, 1, 11, AARCH64_MACHINE_CHAIN_LEFT_OFFSET);
        emit_word(output, offset, UINT32_C(0xd100016b) | (retired & 0xfffu) << 10);
        emit_machine_field(output, offset, 0, 11, AARCH64_MACHINE_CHAIN_LEFT_OFFSET);
        const size_t done = *offset / 4 + AARCH64_CHAIN_LINK_WORDS + push_words(after) + 1;
        emit_word(output, offset, UINT32_C(0xf100017f) | USIR_CHAIN_MARGIN << 10);
        emit_word(output, offset, skr_tlb_probe_branch(11u, *offset / 4, done)); /* b.lt */
        emit_word(output, offset, UINT32_C(0xca49312c)); /* eor x12,x9,x9,lsr #12 */
        emit_word(output, offset, UINT32_C(0x92402d8c));
        emit_machine_field(output, offset, 1, 13, AARCH64_MACHINE_CHAIN_TABLE_OFFSET);
        emit_word(output, offset, UINT32_C(0x8b0c11ad)); /* add x13,x13,x12,lsl #4 */
        emit_word(output, offset, UINT32_C(0xa94041ae)); /* ldp x14,x16,[x13] */
        emit_word(output, offset, UINT32_C(0xeb0901df)); /* cmp x14,x9 */
        emit_word(output, offset, skr_tlb_probe_branch(1u, *offset / 4, done)); /* b.ne */
        emit_word(output, offset, UINT32_C(0x927ffa0e)); /* and x14,x16,#~1 */
        emit_machine_push(output, offset, after, *offset / 4 + push_words(after) + 1);
        emit_word(output, offset, UINT32_C(0xd63f01c0)); /* blr x14: a guest call */
        emit_word(output, offset, UINT32_C(0x14000000) | (3u + AARCH64_RET_EXTRA)); /* b past */
        emit_word(output, offset, UINT32_C(0x52800000)); /* movz w0,#OK */
        emit_machine_ret(output, offset);
        emit_machine_static_exit(output, offset, 0, after, SIZE_MAX, 0);
        return;
    }
#endif
    emit_machine_exit(output, offset, plan, instruction->auxiliary & 0xfffu, 9u);
}

/* w10 = the taken or the fall-through address. */
static void emit_dispatch_target(uint8_t *output, size_t *offset,
                                 const UsirInstruction *instruction, unsigned bits) {
    emit_spill_load(output, offset, 9, instruction->inputs[0]);
    emit_spill_load(output, offset, 10, instruction->inputs[1]);
    emit_spill_load(output, offset, 11, instruction->inputs[2]);
    emit_word(output, offset,
              UINT32_C(0x71000000) | UINT32_C(9) << 5 |
                  UINT32_C(31)); /* cmp w9,#0 */
    emit_word(output, offset,
              (bits == 64 ? UINT32_C(0x9a800000) : UINT32_C(0x1a800000)) |
                  UINT32_C(11) << 16 |
                  UINT32_C(1) << 12 | UINT32_C(10) << 5 |
                  UINT32_C(10)); /* csel w10,w10,w11,ne */
}

static void emit_machine_dispatch_if(
    uint8_t *output, size_t *offset, const UsirInstruction *instruction,
    const MachinePlan *plan, unsigned bits) {
#if AARCH64_DIRECT_LINKS
    const size_t use = (size_t)(instruction - plan->program->instructions);
    const UsirInstruction *taken = constant_definition(plan->program, use, instruction->inputs[1]);
    const UsirInstruction *other = constant_definition(plan->program, use, instruction->inputs[2]);
    if (taken && other) {
        const unsigned count = instruction->auxiliary & 0xfffu;
        size_t elided[2] = {0, 0};
        if (plan->waiting && plan->waiting->mask) {
            emit_spill_load(output, offset, 9, instruction->inputs[0]);
            /* cbz w9, the other way's elided exit */
            emit_word(output, offset,
                      UINT32_C(0x34000000) | (AARCH64_STATIC_ELIDED_WORDS + 2) << 5 | 9u);
            elided[0] = emit_machine_static_elided(output, offset, count);
            emit_word(output, offset, /* b past the other one */
                      UINT32_C(0x14000000) | (AARCH64_STATIC_ELIDED_WORDS + 1));
            elided[1] = emit_machine_static_elided(output, offset, count);
            PendingFlags written = *plan->waiting;
            emit_flag_flush(output, offset, &written, plan->program, plan);
        }
        emit_spill_load(output, offset, 9, instruction->inputs[0]);
        emit_word(output, offset,
                  UINT32_C(0x34000000) |
                      (uint32_t)(static_exit_words(constant_value(taken), 0) + 1) << 5 | 9u);
        emit_machine_static_exit(output, offset, count, constant_value(taken), SIZE_MAX, elided[0]);
        emit_machine_static_exit(output, offset, count, constant_value(other), SIZE_MAX, elided[1]);
        return;
    }
#endif
    if (plan->waiting && plan->waiting->mask) {
#if AARCH64_FLAG_ELIDE
        emit_dispatch_target(output, offset, instruction, bits);
        emit_machine_elided_exit(output, offset, plan, instruction->auxiliary & 0xfffu, 10u);
#endif
        PendingFlags written = *plan->waiting;
        emit_flag_flush(output, offset, &written, plan->program, plan);
    }
    emit_dispatch_target(output, offset, instruction, bits);
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xf9000000), 10, 17,
                                   AARCH64_MACHINE_NEXT_PC_OFFSET, 3));
    emit_word(output, offset, UINT32_C(0x5280002b)); /* movz w11,#1 */
    emit_word(output, offset,
              memory_unsigned_word(UINT32_C(0xb9000000), 11, 17,
                                   AARCH64_MACHINE_EXITED_OFFSET, 2));
    emit_machine_exit(output, offset, plan, instruction->auxiliary & 0xfffu, 10u);
}

static void emit_machine_status_epilogue(
    uint8_t *output, size_t *offset, const MachinePlan *plan,
    UsirStatus status) {
    emit_stack_adjust(output, offset, plan->frame_size, 0);
    emit_word(output, offset,
              UINT32_C(0x52800000) |
                  (uint32_t)status << 5);
    emit_machine_ret(output, offset);
}

SkrAarch64EmitStatus skr_aarch64_emit(const UsirProgram *program,
                                      uint8_t *output,
                                      size_t output_capacity,
                                      SkrAarch64EmitResult *result) {
    SkrAarch64EmitResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!program || (!output && output_capacity)) {
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_ARGUMENT, SIZE_MAX,
                         USIR_OP_INVALID, "invalid AArch64 emit argument");
    }

    SkrAarch64EmitStatus status = preflight(program, result);
    if (status != SKR_AARCH64_EMIT_OK) return status;
    if (!output) return SKR_AARCH64_EMIT_OK;
    if (output_capacity < result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,
                         USIR_OP_INVALID, "AArch64 output buffer is too small");

    size_t offset = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_CONSTANT:
            emit_constant(output, &offset, instruction);
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_UMULH:
        case USIR_OP_SMULH:
        case USIR_OP_UDIV:
        case USIR_OP_SDIV:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            emit_binary(output, &offset, instruction);
            break;
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND:
            emit_integer_extension(output, &offset, instruction,
                instruction->result, instruction->inputs[0],
                value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_RETURN:
            emit_return(output, &offset, program, instruction);
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, (UsirOpcode)instruction->opcode,
                             "unsupported USIR opcode");
        }
    }
    result->status = SKR_AARCH64_EMIT_OK;
    result->error[0] = '\0';
    return result->status;
}

/* A flag read fails only on an undefined flag. When every such read is of a
 * flag the block has not undefined itself, its definedness is decided at entry. */

/* Whether the block overwrites every arithmetic flag before it reads one that it
 * has not, and before any way out other than back to the same instructions. */
static int overwrites_flags(const UsirProgram *program) {
    uint32_t written = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const uint32_t bit = UINT32_C(1) << (instruction->auxiliary & 31u);
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_SET_FLAG:
        case USIR_OP_UNDEFINE_FLAG:
            written |= bit;
            if ((written & 0x3fu) == 0x3fu) return 1;
            break;
        case USIR_OP_GET_FLAG:
            if (!(written & bit)) return 0;
            break;
        case USIR_OP_SIDE_EXIT_IF:
            /* A guard goes on with the same instructions; a branch does not. */
            if (instruction->auxiliary & USIR_SIDE_EXIT_REPEATS) break;
            return 0;
        case USIR_OP_DISPATCH:
        case USIR_OP_DISPATCH_IF:
            return 0;
        default:
            break;
        }
    }
    return 0;
}

static void classify_failure(const UsirProgram *program, const MachinePlan *plan,
                             SkrAarch64EmitResult *result) {
    uint32_t needs = 0, defined = 0, undefined = 0;
    result->cannot_fail = 0;
    result->needs_defined = 0;
    if (plan->has_memory_fault_exit) return;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const uint32_t bit = UINT32_C(1) << (instruction->auxiliary & 31u);
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_GET_FLAG:
            if (undefined & bit) return;
            if (!(defined & bit)) needs |= bit;
            break;
        case USIR_OP_SET_FLAG:
            defined |= bit;
            undefined &= ~bit;
            break;
        case USIR_OP_UNDEFINE_FLAG:
        case USIR_OP_UNDEFINE_FLAG_IF:
            undefined |= bit;
            defined &= ~bit;
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
#if defined(SKR_X64_CHAIN_BLOCKS) && SKR_X64_CHAIN_BLOCKS > 1
            /* A count that cannot be out of range never takes the error path. */
            if (shift_bounded(program, index)) break;
#endif
            return; /* An out-of-range count is an error path. */
        default:
            break;
        }
    }
    result->cannot_fail = 1;
    result->needs_defined = needs;
}
/* Keep values in registers. Spill slots are reached only by the 64-bit
 * `str/ldr x,[sp,#slot]` words of emit_spill_store/load, a value is stored once
 * before its first use, and the only backward branch (a refill returning to its
 * access) defines nothing, so a slot's textual span is its live range. Each
 * access to a slot that gets a register becomes a move in place; the rest stay
 * in the frame. Nothing else in a block uses x3-x8 or x15.
 * The words from `hot` on are side paths, reached only by branches from the
 * code before. A slot read there is live up to the branch, not to the side
 * path's place in the text; side paths follow the order of their branches. */
static void keep_in_registers(uint8_t *code, size_t hot, size_t size) {
#ifndef SKR_AARCH64_NO_REGALLOC
#if AARCH64_STATIC_REGS
    static const uint8_t pool[] = {0, 3, 4, 5, 6, 15};
#else
    static const uint8_t pool[] = {3, 4, 5, 6, 7, 8, 15};
#endif
    enum { SLOTS = 512, POOL = sizeof pool };
    uint16_t last[SLOTS];
    uint8_t home[SLOTS];
    unsigned held[POOL];
    const size_t words = size / 4;
    const size_t body = hot / 4;
    enum { COLD = 8192 };
    uint16_t from_word[COLD]; /* side path word: the branch that leads to it */
    if (words > UINT16_MAX || words - body > COLD) return;
    memset(from_word, 0, (words - body) * sizeof from_word[0]);
    for (size_t at = 0; at < body; ++at) {
        uint32_t word;
        memcpy(&word, code + at * 4, 4);
        int64_t offset;
        if ((word & UINT32_C(0x7e000000)) == UINT32_C(0x34000000) || /* cbz, cbnz */
            (word & UINT32_C(0xff000010)) == UINT32_C(0x54000000))   /* b.cond */
            offset = (int32_t)(word << 8) >> 13;
        else if ((word & UINT32_C(0x7e000000)) == UINT32_C(0x36000000)) /* tbz, tbnz */
            offset = (int32_t)(word << 13) >> 18;
        else if ((word & UINT32_C(0xfc000000)) == UINT32_C(0x14000000)) /* b */
            offset = (int32_t)(word << 6) >> 6;
        else continue;
        const size_t target = at + (size_t)offset;
        if (target >= body && target < words && from_word[target - body] < at)
            from_word[target - body] = (uint16_t)at;
    }
    /* A side path also falls through into its later parts. */
    for (size_t side = 1; side < words - body; ++side)
        if (from_word[side] < from_word[side - 1]) from_word[side] = from_word[side - 1];
    memset(last, 0, sizeof last);
    memset(home, 0, sizeof home);
    for (unsigned i = 0; i < POOL; ++i) held[i] = SLOTS;
    for (size_t at = 0; at < words; ++at) {
        uint32_t word;
        memcpy(&word, code + at * 4, 4);
        if ((word & UINT32_C(0xff8003e0)) == UINT32_C(0xf90003e0) &&
            ((word >> 10) & 0xfffu) < SLOTS) {
            uint16_t *use = &last[(word >> 10) & 0xfffu];
            uint16_t here = (uint16_t)at;
            if (at >= body && from_word[at - body]) here = from_word[at - body];
            if (here > *use) *use = here;
        }
    }
    for (size_t at = 0; at < words; ++at) {
        uint32_t word;
        memcpy(&word, code + at * 4, 4);
        if ((word & UINT32_C(0xff8003e0)) != UINT32_C(0xf90003e0)) continue;
        const unsigned slot = (word >> 10) & 0xfffu, reg = word & 31u;
        const int load = (word >> 22) & 1u;
        if (slot >= SLOTS) continue;
        /* The first store of a slot claims a register no live value holds. */
        if (!home[slot] && !load) {
            for (unsigned i = 0; i < POOL; ++i) {
                if (held[i] == SLOTS || last[held[i]] < at) {
                    held[i] = slot;
                    home[slot] = pool[i];
                    break;
                }
            }
            if (!home[slot]) home[slot] = 0xff; /* stays in the frame */
        }
        if (!home[slot] || home[slot] == 0xff) continue;
        const unsigned from = load ? home[slot] : reg;
        const unsigned to = load ? reg : home[slot];
        word = UINT32_C(0xaa0003e0) | (uint32_t)from << 16 | to; /* mov to,from */
        memcpy(code + at * 4, &word, 4);
    }
#else
    (void)code;
    (void)hot;
    (void)size;
#endif
}

/* keep_in_registers leaves every value passing through x9-x11 on its way to or
 * from its own register. Let readers and writers name that register directly
 * and drop the moves that become dead. */
enum { PEEP_MAX = 8192 };
#define PEEP_NOP UINT32_C(0xd503201f)
enum { PEEP_RN = 1, PEEP_RM = 2, PEEP_RT = 4, PEEP_RA = 8 };

typedef struct PeepInsn {
    uint32_t reads, writes; /* x0..x30 */
    uint8_t rename;         /* source fields that may name another register */
    uint8_t retarget;       /* bits 0..4 are a pure destination */
    uint8_t falls;          /* control may reach the next word */
    uint8_t pinned;         /* PC-relative in a way compaction does not rewrite */
    int8_t branch;          /* 0, or the width of the branch offset: 26, 19, 14 */
} PeepInsn;

/* PeepInsn.branch of adr: a byte offset in split fields; control stays. */
enum { PEEP_ADR = 21 };

static uint32_t peep_bit(unsigned reg) { return reg == 31 ? 0 : UINT32_C(1) << reg; }

static PeepInsn peep_decode(uint32_t w) {
    const unsigned rd = w & 31u, rn = w >> 5 & 31u, ra = w >> 10 & 31u, rm = w >> 16 & 31u;
    PeepInsn i = {0, 0, 0, 0, 1, 0, 0};
#define PEEP_READ(field, flag) (i.reads |= peep_bit(field), i.rename |= (field) == 31 ? 0 : (flag))
#define PEEP_DEFINE() (i.writes |= peep_bit(rd), i.retarget = rd != 31)
    if ((w & 0x9f000000u) == 0x10000000u) { /* adr: relocated like a branch */
        i.branch = PEEP_ADR;
        PEEP_DEFINE();
        i.retarget = 0;
    } else if ((w & 0x1f000000u) == 0x10000000u) { /* adrp */
        i.reads = UINT32_MAX;
        i.pinned = 1;
    } else if ((w & 0x1f800000u) == 0x11000000u || (w & 0x1f800000u) == 0x12000000u) {
        PEEP_READ(rn, PEEP_RN);
        PEEP_DEFINE();
    } else if ((w & 0x1f800000u) == 0x12800000u) { /* movn, movz, movk */
        if ((w >> 29 & 3u) == 3u) {
            i.reads |= peep_bit(rd);
            i.writes |= peep_bit(rd);
        } else
            PEEP_DEFINE();
    } else if ((w & 0x1f800000u) == 0x13000000u) { /* bitfield */
        PEEP_READ(rn, PEEP_RN);
        if ((w >> 29 & 3u) == 1u) { /* bfm keeps part of rd */
            i.reads |= peep_bit(rd);
            i.writes |= peep_bit(rd);
        } else
            PEEP_DEFINE();
    } else if ((w & 0x1f800000u) == 0x13800000u || (w & 0x1f000000u) == 0x0a000000u ||
               (w & 0x1f000000u) == 0x0b000000u || (w & 0x1fe00000u) == 0x1a800000u ||
               ((w & 0x1fe00000u) == 0x1ac00000u && !(w & 0x40000000u))) {
        PEEP_READ(rn, PEEP_RN);
        PEEP_READ(rm, PEEP_RM);
        PEEP_DEFINE();
    } else if ((w & 0x1fe00000u) == 0x1ac00000u) { /* one source */
        PEEP_READ(rn, PEEP_RN);
        PEEP_DEFINE();
    } else if ((w & 0x1f000000u) == 0x1b000000u) { /* three sources */
        PEEP_READ(rn, PEEP_RN);
        PEEP_READ(rm, PEEP_RM);
        PEEP_READ(ra, PEEP_RA);
        PEEP_DEFINE();
    } else if ((w & 0x3a000000u) == 0x28000000u) { /* register pair */
        const int writeback = w >> 23 & 1u;
        PEEP_READ(rn, writeback ? 0 : PEEP_RN);
        if (writeback) i.writes |= peep_bit(rn);
        if (!(w & 0x04000000u)) {
            if (w >> 22 & 1u)
                i.writes |= peep_bit(rd) | peep_bit(ra);
            else {
                PEEP_READ(rd, PEEP_RT);
                PEEP_READ(ra, PEEP_RA);
            }
        }
    } else if ((w & 0x3a000000u) == 0x38000000u) { /* load or store register */
        const int unsigned_offset = w >> 24 & 1u;
        const int indexed = !unsigned_offset && (w & 0x00200c00u) == 0x00200800u;
        const int writeback = !unsigned_offset && !(w & 0x00200000u) && (w >> 10 & 1u);
        if (!unsigned_offset && (w & 0x00200000u) && !indexed) {
            i.reads = UINT32_MAX;
            return i;
        }
        PEEP_READ(rn, writeback ? 0 : PEEP_RN);
        if (writeback) i.writes |= peep_bit(rn);
        if (indexed) PEEP_READ(rm, PEEP_RM);
        if (!(w & 0x04000000u)) {
            if (!(w >> 22 & 3u))
                PEEP_READ(rd, PEEP_RT);
            else if (!((w >> 30) == 3u && (w >> 22 & 3u) == 2u)) { /* not prfm */
                i.writes |= peep_bit(rd);
                i.retarget = rd != 31 && !writeback;
            }
        }
    } else if ((w & 0x3fa00000u) == 0x08800000u) { /* ldar, stlr */
        PEEP_READ(rn, PEEP_RN);
        if (w >> 22 & 1u)
            PEEP_DEFINE();
        else
            PEEP_READ(rd, PEEP_RT);
    } else if ((w & 0x3b000000u) == 0x18000000u) { /* load literal */
        i.reads = UINT32_MAX;
        i.pinned = 1;
    } else if ((w & 0x9e000000u) == 0x0e000000u) { /* Advanced SIMD vectors */
        /* Only DUP and INS from a general register and SMOV and UMOV to one
         * touch those. Their fields are not renamed: a 64-bit element must not
         * come from a register of which only the low word is a copy. */
        if ((w & 0xbfe08400u) == 0x0e000400u) {
            const unsigned op = w >> 11 & 15u;
            if (op == 1u || op == 3u) i.reads |= peep_bit(rn);
            if (op == 5u || op == 7u) i.writes |= peep_bit(rd);
            i.retarget = 0;
        }
    } else if ((w & 0xfc000000u) == 0x14000000u) { /* b */
        i.branch = 26;
        i.falls = 0;
    } else if ((w & 0xfc000000u) == 0x94000000u) { /* bl */
#if AARCH64_RETURN_CACHE
        /* A call to a block, or unlinked a branch; the guest registers are
         * added to what it reads by peep_set. */
        i.branch = 26;
        i.reads = peep_bit(0) | peep_bit(17);
        i.writes = UINT32_C(0x7fffffff);
#else
        i.reads = UINT32_MAX;
        i.pinned = 1;
#endif
    } else if ((w & 0xff000010u) == 0x54000000u) { /* b.cond */
        i.branch = 19;
    } else if ((w & 0x7e000000u) == 0x34000000u) { /* cbz, cbnz */
        PEEP_READ(rd, PEEP_RT);
        i.branch = 19;
    } else if ((w & 0x7e000000u) == 0x36000000u) { /* tbz, tbnz */
        PEEP_READ(rd, PEEP_RT);
        i.branch = 14;
    } else if ((w & 0xfffffc1fu) == 0xd65f0000u) { /* ret: the status */
        i.reads = peep_bit(0) | peep_bit(rn);
        i.falls = 0;
    } else if ((w & 0xfffffc1fu) == 0xd61f0000u) { /* br: the next block */
        i.reads = peep_bit(0) | peep_bit(17) | peep_bit(rn);
        i.falls = 0;
    } else if ((w & 0xfffffc1fu) == 0xd63f0000u) { /* blr: a C call */
        i.reads = UINT32_C(0x1ff) | peep_bit(16) | peep_bit(17) | peep_bit(rn);
        i.writes = UINT32_C(0x4007ffff);
#if AARCH64_STATIC_REGS
        i.reads |= UINT32_C(0xe00); /* x9-x11 are refill_stub's arguments */
#endif
    } else if (w == PEEP_NOP || (w & 0xfffff01fu) == 0xd503301fu) {
        /* nop, dmb and friends */
    } else {
        i.reads = UINT32_MAX; /* anything else may use any register */
    }
#undef PEEP_READ
#undef PEEP_DEFINE
    return i;
}

#if AARCH64_STATIC_REGS
/* Whether control may go to the target; adr only names it. */
static int peep_flows(int branch) { return branch && branch != 21; }
#endif

static size_t peep_target(uint32_t w, int width, size_t at) {
    if (width == 21) {
        const uint32_t bytes = (w >> 5 & 0x7ffffu) << 2 | (w >> 29 & 3u);
        const int32_t offset = (int32_t)(bytes << 11) >> 11;
        return offset & 3 ? SIZE_MAX : at + (size_t)(ptrdiff_t)(offset / 4);
    }
    const unsigned shift = width == 26 ? 0 : 5;
    const uint32_t field = w >> shift & ((UINT32_C(1) << width) - 1);
    const int32_t offset = (int32_t)(field << (32 - width)) >> (32 - width);
    return at + (size_t)(ptrdiff_t)offset;
}

/* What the pass needs about one word, decoded once: translation time counts.
 * Only x9-x11 need liveness, kept as three bits. */
#if !AARCH64_STATIC_REGS
typedef struct PeepWord {
    uint32_t writes;
    uint16_t target; /* of a branch, in words */
    uint8_t use, rename, retarget, falls, branch, stop;
} PeepWord;

static uint8_t peep_scratch(uint32_t mask) { return mask >> 9 & 7u; }

static int peep_move(uint32_t w, unsigned *to, unsigned *from) {
    if ((w & 0xffe0ffe0u) != 0xaa0003e0u) return 0;
    *to = w & 31u;
    *from = w >> 16 & 31u;
    return *to != 31 && *from != 31;
}

static void peep_record(PeepWord *word, uint32_t w) {
    const PeepInsn i = peep_decode(w);
    word->writes = i.writes;
    word->use = peep_scratch(i.reads);
    word->rename = i.rename;
    word->retarget = i.retarget;
    word->falls = i.falls;
    word->branch = (uint8_t)i.branch;
    word->stop = i.reads == UINT32_MAX; /* may also write anything */
}

#endif

#if AARCH64_STATIC_REGS
/* The clean-up for code with static guest registers. The same facts as the pass
 * above, over all registers: moves between a value and its guest home are
 * propagated or folded into the instruction that made the value, constants go
 * into the immediate field and a flag test that only feeds a branch becomes the
 * branch. Nothing is reordered; a word that goes becomes a NOP. */
enum { PEEP_BACK = 2 };
typedef struct Peep {
    uint32_t words;
    unsigned facts; /* registers and spill slots the forwarding pass tracks */
    int vectors;    /* the block has XMM operations */
    uint32_t w[PEEP_MAX];
    PeepInsn i[PEEP_MAX];
    uint16_t target[PEEP_MAX];
    uint8_t label[PEEP_MAX + 1];
    uint32_t live[PEEP_MAX + 1];
} Peep;

/* The bits of guest_home. */
static const uint32_t guest_home_mask = UINT32_C(0x3ffc0186);
static uint32_t home_mask(void) { return guest_home_mask; }

static void peep_set(Peep *p, size_t at, uint32_t w) {
    p->w[at] = w;
    p->i[at] = peep_decode(w);
    /* The guest's registers are read by whatever the block leaves for. */
    if ((w & 0xfffffc1fu) == 0xd65f0000u || (w & 0xfffffc1fu) == 0xd61f0000u)
        p->i[at].reads |= home_mask();
#if AARCH64_STRING_EXITS
    /* A string instruction's call is on the only way on, and returns every home
     * as it was: x18 among them, which a C call would otherwise end. */
    if (w == UINT32_C(0xd63f0200)) p->i[at].reads |= home_mask();
#endif
#if AARCH64_RETURN_CACHE
    if ((w & 0xfc000000u) == 0x94000000u || w == UINT32_C(0xd63f01c0)) { /* bl, blr x14 */
        p->i[at].reads |= home_mask() | peep_bit(17) | peep_bit(14);
        p->i[at].writes = UINT32_C(0x7fffffff);
    }
#endif
}

static void peep_drop(Peep *p, size_t at) { peep_set(p, at, PEEP_NOP); }

static void peep_liveness(Peep *p) {
    memset(p->live, 0, (p->words + 1) * sizeof p->live[0]);
    for (int changed = 1; changed;) {
        changed = 0;
        for (size_t at = p->words; at--;) {
            const PeepInsn *i = &p->i[at];
            uint32_t out = i->falls ? p->live[at + 1] : 0;
            if (peep_flows(i->branch)) out |= p->live[p->target[at]];
            const uint32_t in = i->reads | (out & ~(i->reads == UINT32_MAX ? 0 : i->writes));
            /* Another pass is needed only for what a branch back reads. */
            changed |= in != p->live[at] && p->label[at] & PEEP_BACK;
            p->live[at] = in;
        }
    }
}

/* What is live after the word, on either way out of it. */
static uint32_t peep_after(const Peep *p, size_t at) {
    uint32_t out = p->i[at].falls ? p->live[at + 1] : 0;
    if (peep_flows(p->i[at].branch)) out |= p->live[p->target[at]];
    return out;
}

/* The word before `at` in the same straight line, or words. */
static size_t peep_before(const Peep *p, size_t at) {
    while (at && !p->label[at]) {
        if (p->w[--at] != PEEP_NOP) return at;
    }
    return p->words;
}

static size_t peep_next(const Peep *p, size_t at) {
    while (++at < p->words && !p->label[at]) {
        if (p->w[at] != PEEP_NOP) return at;
    }
    return p->words;
}

/* mov xD,xS or wD,wS. */
static int peep_any_move(uint32_t w, unsigned *to, unsigned *from, int *wide) {
    if ((w & 0x7fe0ffe0u) != 0x2a0003e0u) return 0;
    *to = w & 31u;
    *from = w >> 16 & 31u;
    *wide = (int)(w >> 31);
    return *to != 31 && *from != 31;
}

/* movz xD,#imm or the W form, without a shift. */
static int peep_small_constant(uint32_t w, unsigned *to, uint32_t *value) {
    if ((w & 0x7fe00000u) != 0x52800000u) return 0;
    *to = w & 31u;
    *value = w >> 5 & 0xffffu;
    return *to != 31;
}

/* Data processing on registers or immediates, not the 64-bit forms. */
static int peep_word_operation(uint32_t w) {
    return !(w >> 31) && ((w & 0x0e000000u) == 0x0a000000u || (w & 0x1c000000u) == 0x10000000u);
}

/* What is known at a point: that a register, or one of the first spill slots,
 * holds a copy of another register (W: of its low half, zero extended) or a
 * small constant. A forward data-flow over the block's paths, then every read
 * is rewritten to the oldest name, a constant into the immediate field. */
/* A block's facts are its 31 registers and the spill slots it uses, Peep.facts
 * of them. Behind them: the registers some copy may name, so that a write to
 * any other one need not look for copies of it. */
enum { PEEP_SLOTS = 128, PEEP_STATE = ((31 + PEEP_SLOTS + 7) & ~7) + 1 };
#define FACT_COPY 0x100000u /* above any constant's bits */
#define FACT_WCOPY 0x200000u
#define FACT_CONSTANT 0x10000u

static int peep_slot(uint32_t w, unsigned *slot, int *load) {
    if ((w & 0xffc003e0u) != 0xf90003e0u && (w & 0xffc003e0u) != 0xf94003e0u) return 0;
    *slot = w >> 10 & 0xfffu;
    *load = (int)(w >> 22 & 1u);
    return *slot < PEEP_SLOTS;
}

/* Fact loops run for nearly every word of every pass; GCC keeps the obvious
 * spellings scalar and branchy, so they are written four facts at a time. */
typedef uint32_t PeepFour __attribute__((vector_size(16)));
static inline PeepFour peep_four(const uint32_t *from) {
    PeepFour v;
    __builtin_memcpy(&v, from, sizeof v);
    return v;
}

static void peep_transfer(const Peep *p, size_t at, uint32_t *fact) {
    const uint32_t w = p->w[at];
    const PeepInsn *i = &p->i[at];
    unsigned slot = 0, to = 31, from;
    int load = 0, wide;
    uint32_t value, made = 0;
    /* Word 0 is mov x17,x0, which a chained entry skips: x17 is no copy. */
    if (!at || i->reads == UINT32_MAX) {
        memset(fact, 0, (p->facts + 1u) * sizeof fact[0]);
        return;
    }
    const int spill = peep_slot(w, &slot, &load);
    if (spill && !load) {
        const unsigned rt = w & 31u;
        fact[31 + slot] = rt == 31 ? FACT_CONSTANT : fact[rt] ? fact[rt] : FACT_COPY | rt;
        if (rt != 31 && !fact[rt]) fact[p->facts] |= UINT32_C(1) << rt;
        return;
    }
    if (spill) {
        to = w & 31u;
        made = fact[31 + slot];
    } else if (peep_any_move(w, &to, &from, &wide)) {
        made = fact[from] ? fact[from] : FACT_COPY | from;
        if (!wide && made & FACT_COPY) made = FACT_WCOPY | (made & 31u);
    } else if (peep_small_constant(w, &to, &value)) {
        made = FACT_CONSTANT | value;
    } else
        to = 31;
    for (uint32_t written = i->writes; written; written &= written - 1) {
        const unsigned r = (unsigned)__builtin_ctz(written);
        if (r >= 31) break;
        fact[r] = 0;
        if (!(fact[p->facts] >> r & 1u)) continue;
        fact[p->facts] &= ~(UINT32_C(1) << r);
        const uint32_t copy = FACT_COPY | r, word_copy = FACT_WCOPY | r;
        for (unsigned k = 0; k < p->facts; k += 4) {
            PeepFour v = peep_four(fact + k);
            v &= (PeepFour)((v != copy) & (v != word_copy));
            __builtin_memcpy(fact + k, &v, sizeof v);
        }
    }
    if (to < 31 && made && !(made & (FACT_COPY | FACT_WCOPY) && (made & 31u) == to)) {
        fact[to] = made;
        if (made & (FACT_COPY | FACT_WCOPY)) fact[p->facts] |= UINT32_C(1) << (made & 31u);
    }
    /* A guest home outlives the scratch register it was written from: name the
     * value by the home from here on. */
    if (!spill && to < 31 && made & FACT_COPY && guest_home_mask >> to & 1u &&
        !(guest_home_mask >> (made & 31u) & 1u)) {
        const uint32_t scratch = made;
        for (unsigned k = 0; k < p->facts; k += 4) {
            PeepFour v = peep_four(fact + k);
            v ^= (PeepFour)(v == scratch) & (scratch ^ (FACT_COPY | to));
            __builtin_memcpy(fact + k, &v, sizeof v);
        }
        fact[scratch & 31u] = FACT_COPY | to;
        fact[to] = 0;
        fact[p->facts] |= UINT32_C(1) << to;
    }
}

static uint32_t peep_rewrite(const Peep *p, size_t at, const uint32_t *fact) {
    uint32_t w = p->w[at];
    const PeepInsn *i = &p->i[at];
    unsigned slot, d, f;
    int load, wide;
    if (i->reads == UINT32_MAX) return w;
    if (peep_slot(w, &slot, &load) && load) {
        const uint32_t have = fact[31 + slot];
        d = w & 31u;
        if (have & FACT_CONSTANT) return 0x52800000u | (have & 0xffffu) << 5 | d;
        if (have & FACT_COPY) return 0xaa0003e0u | (have & 31u) << 16 | d;
        if (have & FACT_WCOPY) return 0x2a0003e0u | (have & 31u) << 16 | d;
        return w;
    }
    if (peep_any_move(w, &d, &f, &wide)) {
        const uint32_t have = fact[f];
        if (have & FACT_CONSTANT) return 0x52800000u | (have & 0xffffu) << 5 | d;
        if (have & FACT_COPY) return (w & ~(31u << 16)) | (have & 31u) << 16;
        if (have & FACT_WCOPY) return 0x2a0003e0u | (have & 31u) << 16 | d;
        return w;
    }
    const uint8_t rename = i->rename;
    static const struct { uint8_t flag, shift; } field[] = {
        {PEEP_RN, 5}, {PEEP_RM, 16}, {PEEP_RA, 10}, {PEEP_RT, 0}};
    for (unsigned k = 0; k < 4; ++k) {
        const unsigned r = w >> field[k].shift & 31u;
        if (!(rename & field[k].flag) || r == 31) continue;
        const uint32_t have = fact[r];
        const int word_store = field[k].flag == PEEP_RT &&
                               ((w & 0x3b000000u) == 0x39000000u ||
                                (w & 0x3b200c00u) == 0x38200800u) &&
                               (w >> 30) != 3u && !(w >> 22 & 3u);
        if (have & FACT_COPY || (have & FACT_WCOPY && (peep_word_operation(w) || word_store)))
            w = (w & ~(31u << field[k].shift)) | (have & 31u) << field[k].shift;
    }
    /* Constants in the second source of an unshifted register form. */
    const unsigned rd = w & 31u, rn = w >> 5 & 31u, rm = w >> 16 & 31u;
    if (rm != 31 && fact[rm] & FACT_CONSTANT) {
        const uint32_t value = fact[rm] & 0xffffu;
        if ((w & 0x1f20fc00u) == 0x0b000000u && value < 4096u && rn != 31u &&
            (rd != 31u || (w >> 29 & 1u))) /* add, sub, adds, subs */
            w = (w & 0xe0000000u) | 0x11000000u | value << 10 | rn << 5 | rd;
        else if ((w & 0x1f20fc00u) == 0x0a000000u && value &&
                 !(((value | (value - 1u)) + 1u) & value) && rn != 31u &&
                 (rd != 31u || (w >> 29 & 3u) == 3u)) { /* and, orr, eor, ands */
            const unsigned size = w >> 31 ? 64u : 32u;
            const unsigned low = (unsigned)__builtin_ctz(value);
            w = (w & 0xe0000000u) | 0x12000000u | (w >> 31) << 22 |
                ((size - low) & (size - 1u)) << 16 |
                ((unsigned)__builtin_popcount(value) - 1u) << 10 | rn << 5 | rd;
        }
    }
    return w;
}

/* Meet of the facts arriving at a join; returns whether it changed. */
static int peep_meet(uint32_t *join, uint8_t *reached, const uint32_t *fact, unsigned facts) {
    if (!*reached) {
        *reached = 1;
        memcpy(join, fact, (facts + 1u) * sizeof fact[0]);
        return 1;
    }
    PeepFour changed = {0, 0, 0, 0};
    for (unsigned f = 0; f < facts; f += 4) {
        const PeepFour before = peep_four(join + f);
        const PeepFour kept = before & (PeepFour)(before == peep_four(fact + f));
        changed |= before ^ kept;
        __builtin_memcpy(join + f, &kept, sizeof kept);
    }
    return (changed[0] | changed[1] | changed[2] | changed[3]) != 0;
}

static void peep_propagate(Peep *p) {
    /* Facts are kept only where paths join; a block with more joins than this
     * is left as it is. */
    enum { PEEP_JOINS = 96 };
    uint32_t join[PEEP_JOINS][PEEP_STATE], fact[PEEP_STATE];
    uint8_t number[PEEP_MAX + 1], reached[PEEP_JOINS];
    const size_t words = p->words;
    unsigned joins = 0;
    for (size_t at = 0; at < words; ++at)
        if (p->label[at]) {
            if (joins == PEEP_JOINS) return;
            number[at] = (uint8_t)joins++;
        }
    memset(reached, 0, sizeof reached);
    unsigned used = 0;
    for (size_t at = 0; at < words; ++at) {
        unsigned slot;
        int load;
        if (peep_slot(p->w[at], &slot, &load) && slot >= used) used = slot + 1u;
    }
    p->facts = (31u + used + 7u) & ~7u; /* whole vectors in the loops below */
    int back = 0;
    for (size_t at = 0; at < words; ++at) back |= p->label[at] & PEEP_BACK;
    /* The rewrite is worked out alongside the analysis and applied by the first
     * pass whose joins no branch back changes. With a branch back the first pass
     * practically never is that one, so it only analyses. */
    uint32_t next[PEEP_MAX];
    for (int rewrite = !back, done = 0; !done; rewrite = 1) {
        int changed = 0, running = 1;
        memset(fact, 0, (p->facts + 1u) * sizeof fact[0]);
        for (size_t at = 0; at < words; ++at) {
            if (p->label[at]) {
                uint32_t *const in = join[number[at]];
                if (running) peep_meet(in, &reached[number[at]], fact, p->facts);
                running = reached[number[at]];
                if (running) memcpy(fact, in, (p->facts + 1u) * sizeof fact[0]);
            }
            next[at] = p->w[at];
            if (!running) continue;
            if (rewrite && at) next[at] = peep_rewrite(p, at, fact);
            peep_transfer(p, at, fact);
            if (peep_flows(p->i[at].branch) && p->target[at] < words) {
                const unsigned to = number[p->target[at]];
                /* Only a branch back undoes what this pass already assumed. */
                if (peep_meet(join[to], &reached[to], fact, p->facts) && p->target[at] <= at)
                    changed = 1;
            }
            if (!p->i[at].falls) running = 0;
        }
        done = rewrite && !changed;
    }
    for (size_t at = 1; at < words; ++at)
        if (next[at] != p->w[at]) peep_set(p, at, next[at]);
    /* A slot nobody loads any more need not be stored. */
    uint64_t loaded[(PEEP_SLOTS + 63) / 64] = {0};
    for (size_t at = 1; at < words; ++at) {
        unsigned slot;
        int load;
        if (peep_slot(p->w[at], &slot, &load) && load) loaded[slot / 64] |= UINT64_C(1) << slot % 64;
    }
    for (size_t at = 1; at < words; ++at) {
        unsigned slot;
        int load;
        if (peep_slot(p->w[at], &slot, &load) && !load && !(loaded[slot / 64] >> slot % 64 & 1u))
            peep_drop(p, at);
    }
}

/* op X,...; mov D,X  ->  op D,...; (mov X,D while X is still wanted) */
static void peep_retarget(Peep *p) {
    const uint32_t homes = home_mask();
    peep_liveness(p);
    for (size_t at = 1; at < p->words; ++at) {
        unsigned to, from;
        int wide;
        if (!peep_any_move(p->w[at], &to, &from, &wide) || to == from) continue;
        const size_t made = peep_before(p, at);
        if (made >= p->words || !p->i[made].retarget ||
            p->i[made].writes != UINT32_C(1) << from || (p->w[made] & 31u) != from)
            continue;
        if (!wide && p->w[made] >> 31) continue; /* the copy also cleared bits 32..63 */
        const int wanted = (peep_after(p, at) >> from & 1u) != 0;
        if (wanted && (homes >> from & 1u || !wide)) continue;
        /* No word lies between the two, so liveness elsewhere stays right or
         * errs towards keeping a value. */
        peep_set(p, made, (p->w[made] & ~31u) | to);
        if (wanted)
            peep_set(p, at, 0xaa0003e0u | to << 16 | from);
        else
            peep_drop(p, at);
    }
}

/* Moves, constants and flag-free arithmetic whose result nobody reads. */
static void peep_dead(Peep *p) {
    peep_liveness(p);
    /* Backwards, so that what fed a dropped word is seen to be dead too. */
    for (size_t at = p->words; at-- > 1;) {
        const uint32_t w = p->w[at];
        if (w == PEEP_NOP) {
            p->live[at] = p->live[at + 1];
            continue;
        }
        unsigned to, from;
        uint32_t value;
        int wide;
        const unsigned rd = w & 31u;
        const int pure =
            peep_small_constant(w, &to, &value) || peep_any_move(w, &to, &from, &wide) ||
            ((w & 0x1f800000u) == 0x12800000u) ||                 /* movn, movz, movk */
            ((w & 0x1f800000u) == 0x12000000u && (w >> 29 & 3u) != 3u) || /* and, orr, eor imm */
            ((w & 0x3f000000u) == 0x11000000u) ||                 /* add, sub imm */
            ((w & 0x3f200000u) == 0x0b000000u) ||                 /* add, sub reg */
            ((w & 0x1f000000u) == 0x0a000000u && (w >> 29 & 3u) != 3u) || /* and, orr, eor */
            ((w & 0x7fe00c00u) == 0x1a800000u) || ((w & 0x7fe00c00u) == 0x1a800400u) ||
            ((w & 0x7f800000u) == 0x53000000u) ||                 /* ubfm */
            ((w & 0x7f800000u) == 0x13000000u);                   /* sbfm */
        const uint32_t out = peep_after(p, at);
        if (pure && rd != 31u && !(out >> rd & 1u)) {
            peep_drop(p, at);
            p->live[at] = out;
        } else {
            const PeepInsn *i = &p->i[at];
            p->live[at] = i->reads | (out & ~(i->reads == UINT32_MAX ? 0 : i->writes));
        }
    }
}

/* Loads, stores, moves and arithmetic that leaves NZCV alone. */
static int peep_keeps_flags(uint32_t w) {
    return (w & 0x0a000000u) == 0x08000000u ||                             /* loads, stores */
           ((w & 0x1f000000u) == 0x0b000000u && !(w >> 29 & 1u)) ||        /* add, sub */
           ((w & 0x1f800000u) == 0x11000000u && !(w >> 29 & 1u)) ||
           (((w & 0x1f000000u) == 0x0a000000u || (w & 0x1f800000u) == 0x12000000u) &&
            (w >> 29 & 3u) != 3u) ||                                       /* and, orr, eor */
           (w & 0x1f800000u) == 0x12800000u || (w & 0x1f800000u) == 0x13000000u ||
           (w & 0x1fe00000u) == 0x1a800000u;                               /* movz, ubfm, csel */
}

/* The next word that reads or writes register t while the flags are still
 * those at `at`; p->words if a label, a branch or a flag setter comes first. */
static size_t peep_next_use(const Peep *p, size_t at, unsigned t) {
    for (size_t next = peep_next(p, at); next < p->words; next = peep_next(p, next)) {
        const PeepInsn *i = &p->i[next];
        if (i->reads != UINT32_MAX && (i->reads | i->writes) >> t & 1u) return next;
        if (i->reads == UINT32_MAX || i->branch || !peep_keeps_flags(p->w[next])) break;
    }
    return p->words;
}

/* cmp K; cset wA,eq; cmp K; cset wB,lo|lt; orr wU,wA,wB -> cset wU,ls|le. */
static void peep_either_condition(Peep *p, size_t at) {
    const uint32_t w = p->w[at];
    if ((w & 0xffe0fc00u) != 0x2a000000u) return;
    const size_t second = peep_before(p, at);
    if (second >= p->words) return;
    const size_t compare = peep_before(p, second);
    if (compare >= p->words) return;
    const size_t first = peep_before(p, compare);
    if (first >= p->words) return;
    const size_t earlier = peep_before(p, first);
    if (earlier >= p->words) return;
    const uint32_t a = p->w[first], b = p->w[second], k = p->w[compare];
    if (p->w[earlier] != k || (a & 0xffff0fe0u) != 0x1a9f07e0u ||
        (b & 0xffff0fe0u) != 0x1a9f07e0u)
        return;
    const int immediate = (k & 0x7f80001fu) == 0x7100001fu;
    if (!immediate && (k & 0x7f20001fu) != 0x6b00001fu) return; /* cmp */
    const unsigned da = a & 31u, db = b & 31u, rn = w >> 5 & 31u, rm = w >> 16 & 31u;
    if (da == (k >> 5 & 31u) || (!immediate && da == (k >> 16 & 31u)) || da == db ||
        !((rn == da && rm == db) || (rn == db && rm == da)))
        return;
    const unsigned ca = (a >> 12 & 15u) ^ 1u, cb = (b >> 12 & 15u) ^ 1u;
    const unsigned other = ca == 0u ? cb : cb == 0u ? ca : 15u; /* one of them is eq */
    const unsigned both = other == 3u ? 9u : other == 11u ? 13u : 15u;
    if (both == 15u) return;
    peep_set(p, at, 0x1a9f07e0u | (both ^ 1u) << 12 | (w & 31u));
}

/* cset wT,c; eor wU,wT,#1 -> cset wU,!c, and a cset read only by a later
 * branch becomes b.cond. sub X,A,B; cmp X,#0 before eq or ne is one subs. */
static void peep_conditions(Peep *p) {
    peep_liveness(p);
    for (size_t at = 1; at < p->words; ++at) {
        peep_either_condition(p, at);
        const uint32_t w = p->w[at];
        if ((w & 0xffff0fe0u) == 0x1a9f07e0u) { /* cset wT,cond (inverted in 12..15) */
            const unsigned t = w & 31u;
            const size_t next = peep_next_use(p, at, t);
            if (next >= p->words) continue;
            const uint32_t n = p->w[next];
            if ((n & 0xfffffc00u) == 0x52000000u && (n >> 5 & 31u) == t &&
                (n & 31u) != 31u) {
                peep_set(p, next, ((w ^ 0x1000u) & ~31u) | (n & 31u));
                /* The eor was a reader of wT: what counts is who reads it next. */
                if ((n & 31u) == t || !(peep_after(p, next) >> t & 1u)) peep_drop(p, at);
            } else if ((n & 0x7e00001fu) == (0x34000000u | t) && !(peep_after(p, next) >> t & 1u)) {
                const unsigned condition = (w >> 12 & 15u) ^ 1u;
                const unsigned branch_if = n >> 24 & 1u ? condition : condition ^ 1u; /* cbnz : cbz */
                peep_set(p, next, 0x54000000u | (n & 0x00ffffe0u) | branch_if);
                peep_drop(p, at);
            }
        }
    }
    for (size_t at = 1; at < p->words; ++at) {
        const uint32_t w = p->w[at];
        if ((w & 0x7fc0001fu) != 0x7100001fu || (w >> 10 & 0xfffu)) continue; /* cmp X,#0 */
        const unsigned x = w >> 5 & 31u;
        const size_t made = peep_before(p, at), next = peep_next(p, at);
        if (made >= p->words || next >= p->words) continue;
        const uint32_t m = p->w[made], n = p->w[next];
        const unsigned condition =
            (n & 0xff000010u) == 0x54000000u ? n & 15u
            : (n & 0xffff0fe0u) == 0x1a9f07e0u ? (n >> 12 & 15u) ^ 1u : 15u;
        if (condition > 1u) continue; /* only eq and ne: Z agrees, C and V need not */
        /* sub or subs, register or immediate, same width, writing X */
        if (x == 31u || (m & 31u) != x || (m >> 31) != (w >> 31) ||
            !((m & 0x5f20fc00u) == 0x4b000000u || (m & 0x5fc00000u) == 0x51000000u))
            continue;
        if ((m & 0x5f000000u) == 0x51000000u && (m >> 5 & 31u) == 31u) continue;
        const int wanted = (peep_after(p, at) >> x & 1u) != 0;
        peep_set(p, made, m | 0x20000000u);
        peep_drop(p, at);
        if (!wanted) peep_set(p, made, p->w[made] | 31u);
    }
}

/* XMM operations each load the register array's address into x10 and then
 * their operands: within a block x10 keeps the address, and v0 keeps the
 * register it was just stored to or loaded from, so those reloads are dropped. */
static void peep_vectors(Peep *p) {
    const uint32_t base = memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                               AARCH64_MACHINE_XMM_OFFSET, 3);
    int based = 0;
    uint32_t held = UINT32_MAX; /* the offset field of the register v0 holds */
    for (size_t at = 1; at < p->words; ++at) {
        const uint32_t w = p->w[at];
        if (p->label[at]) based = 0, held = UINT32_MAX;
        if (w == PEEP_NOP) continue;
        if (w == base) {
            if (based) peep_drop(p, at);
            else based = 1, held = UINT32_MAX;
            continue;
        }
        if (based && (w & 0xffc003ffu) == 0x3dc00140u) { /* ldr q0,[x10,#n] */
            if ((w >> 10 & 0xfffu) == held) peep_drop(p, at);
            held = w >> 10 & 0xfffu;
            continue;
        }
        if (based && (w & 0xffc003ffu) == 0x3d800140u) { /* str q0,[x10,#n] */
            held = w >> 10 & 0xfffu;
            continue;
        }
        if (based && (w & 0xffc003ffu) == 0x3dc00141u) continue; /* ldr q1,[x10,#n] */
        const PeepInsn *i = &p->i[at];
        if ((w & 0x0e000000u) == 0x0e000000u) { /* vector arithmetic, moves out */
            held = UINT32_MAX;
            if ((w & 31u) == 10u) based = 0;
        } else if (i->reads == UINT32_MAX || i->writes >> 10 & 1u) {
            based = 0;
            held = UINT32_MAX;
        } else if ((w & 0x0a000000u) == 0x08000000u) {
            /* Only an integer load, or a spill, is known to leave both alone. */
            const int integer_load = ((w & 0x3f000000u) == 0x39000000u ||
                                      (w & 0x3f200c00u) == 0x38200800u) && (w >> 22 & 3u);
            const int spill = (w & 0x3f0003e0u) == 0x390003e0u;
            if (!integer_load && !spill) held = UINT32_MAX;
        }
    }
}

static int peep_load(Peep *p, const uint8_t *code, size_t words) {
    const uint32_t xmm_base = memory_unsigned_word(UINT32_C(0xf9400000), 10, 17,
                                                   AARCH64_MACHINE_XMM_OFFSET, 3);
    p->words = (uint32_t)words;
    p->vectors = 0;
    memset(p->label, 0, words + 1);
    for (size_t at = 0; at < words; ++at) {
        uint32_t w;
        memcpy(&w, code + at * 4, 4);
        p->vectors |= w == xmm_base;
        peep_set(p, at, w);
        if (p->i[at].pinned) return 0;
        if (p->i[at].branch) {
            const size_t target = peep_target(w, p->i[at].branch, at);
            if (target > words) return 0;
            p->target[at] = (uint16_t)target;
            if (peep_flows(p->i[at].branch))
                p->label[target] |= target <= at ? PEEP_BACK | 1 : 1;
        }
    }
    return 1;
}

/* Where each word goes once the NOPs are out; moved[at] of a dropped word is
 * that of the next one kept. With `align`, a static exit that is branched to
 * and not fallen into starts a 16-byte quadword, as Cortex-A57 fetches it: this
 * is the back edge of a chained guest loop, and the filler is never executed.
 * Aligning every such target instead grows the code enough to lose on
 * instruction cache refills. An unlinked `b .+4` must stay next to its target,
 * so no filler goes between a branch and the word it names. */
static size_t peep_place(const Peep *p, const uint8_t *code, uint16_t *moved, int align) {
    const size_t words = p->words;
    size_t kept = 0, dropped = 0, last = SIZE_MAX;
    int label = 0;
    for (size_t at = 0; at < words; ++at) {
        label |= p->label[at];
        if (p->w[at] == PEEP_NOP) {
            ++dropped;
            continue;
        }
        if (align && label && last != SIZE_MAX && !p->i[last].falls &&
            p->w[at] == memory_unsigned_word(UINT32_C(0xf9400000), 11, 17,
                                             AARCH64_MACHINE_CHAIN_LEFT_OFFSET, 3) &&
            !(p->i[last].branch && p->target[last] > last && p->target[last] <= at))
            while (((uintptr_t)code / 4 + kept) % 4u) ++kept;
        for (size_t back = 0; back <= dropped; ++back) moved[at - back] = (uint16_t)kept;
        ++kept;
        dropped = 0;
        label = 0;
        last = at;
    }
    for (size_t back = 0; back <= dropped; ++back) moved[words - back] = (uint16_t)kept;
    return kept;
}

size_t skr_aarch64_drop_moves(uint8_t *code, size_t size) {
    const size_t words = size / 4;
    if (!words || words > PEEP_MAX) return size;
    Peep peep; /* about 200 KiB of stack */
    Peep *const p = &peep;
    if (!peep_load(p, code, words)) return size;
    peep_propagate(p);
    peep_dead(p);
    /* A second round would take as long again for a thousandth less code. */
    peep_retarget(p);
    peep_propagate(p);
    peep_dead(p);
    peep_conditions(p);
    peep_dead(p);
    if (p->vectors) peep_vectors(p);
    uint16_t moved[PEEP_MAX + 1];
#if defined(SKR_AARCH64_ALIGN_TARGETS)
    size_t kept = peep_place(p, code, moved, 1);
    if (kept > words) kept = peep_place(p, code, moved, 0); /* the code only shrinks */
    for (size_t at = 0; at < kept; ++at) {
        const uint32_t nop = PEEP_NOP;
        memcpy(code + at * 4, &nop, 4);
    }
#else
    const size_t kept = peep_place(p, code, moved, 0);
#endif
    for (size_t at = 0; at < words; ++at) {
        uint32_t w = p->w[at];
        if (w == PEEP_NOP) continue;
        if (p->i[at].branch == PEEP_ADR) {
            const uint32_t offset =
                (uint32_t)((moved[p->target[at]] - moved[at]) * 4) & 0x1fffffu;
            w = (w & 0x9f00001fu) | (offset & 3u) << 29 | (offset >> 2) << 5;
        } else if (p->i[at].branch) {
            const unsigned shift = p->i[at].branch == 26 ? 0 : 5;
            const uint32_t mask = (UINT32_C(1) << p->i[at].branch) - 1;
            const uint32_t offset = (uint32_t)(moved[p->target[at]] - moved[at]) & mask;
            w = (w & ~(mask << shift)) | offset << shift;
        }
        memcpy(code + (size_t)moved[at] * 4, &w, 4);
    }
    return kept * 4;
}
#else
size_t skr_aarch64_drop_moves(uint8_t *code, size_t size) {
    const size_t words = size / 4;
    if (!words || words > PEEP_MAX) return size;
    PeepWord info[PEEP_MAX];
    uint8_t label[PEEP_MAX + 1], live[PEEP_MAX + 1];
    uint16_t moved[PEEP_MAX + 1];
    memset(label, 0, words + 1);
    for (size_t at = 0; at < words; ++at) {
        uint32_t w;
        memcpy(&w, code + at * 4, 4);
        const PeepInsn i = peep_decode(w);
        if (i.pinned) return size;
        peep_record(&info[at], w);
        if (i.branch) {
            const size_t target = peep_target(w, i.branch, at);
            if (target > words) return size;
            info[at].target = (uint16_t)target;
            label[target] = 1;
        }
    }
    /* mov scratch,home: later readers in the straight line name home. */
    for (size_t at = 1; at < words; ++at) {
        uint32_t w;
        unsigned to, from;
        memcpy(&w, code + at * 4, 4);
        if (!peep_move(w, &to, &from) || to - 9 > 2) continue;
        for (size_t use = at + 1; use < words && !label[use] && !info[use].stop; ++use) {
            if (info[use].use & 1u << (to - 9)) {
                const uint8_t rename = info[use].rename;
                memcpy(&w, code + use * 4, 4);
                if ((rename & PEEP_RN) && (w >> 5 & 31u) == to)
                    w = (w & ~(31u << 5)) | from << 5;
                if ((rename & PEEP_RM) && (w >> 16 & 31u) == to)
                    w = (w & ~(31u << 16)) | from << 16;
                if ((rename & PEEP_RA) && (w >> 10 & 31u) == to)
                    w = (w & ~(31u << 10)) | from << 10;
                if ((rename & PEEP_RT) && (w & 31u) == to) w = (w & ~31u) | from;
                memcpy(code + use * 4, &w, 4);
                const PeepInsn i = peep_decode(w);
                info[use].use = peep_scratch(i.reads);
            }
            if (!info[use].falls || (info[use].writes & (UINT32_C(1) << to | UINT32_C(1) << from)))
                break;
        }
    }
    /* live[at]: scratch registers read on some path from word at. */
    memset(live, 0, words + 1);
    for (int changed = 1; changed;) {
        changed = 0;
        for (size_t at = words; at--;) {
            const PeepWord *i = &info[at];
            uint8_t out = i->falls ? live[at + 1] : 0;
            if (i->branch) out |= live[i->target];
            const uint8_t in = i->use | (out & ~peep_scratch(i->writes));
            changed |= in != live[at];
            live[at] = in;
        }
    }
    const uint32_t nop = PEEP_NOP;
    for (size_t at = 1; at < words; ++at) {
        uint32_t w, previous;
        unsigned to, from;
        memcpy(&w, code + at * 4, 4);
        if (!peep_move(w, &to, &from)) continue;
        if (to == from || (to - 9 <= 2 && !(live[at + 1] & 1u << (to - 9)))) {
            memcpy(code + at * 4, &nop, 4);
            continue;
        }
        /* op scratch,...; mov home,scratch  ->  op home,... */
        if (from - 9 > 2 || label[at] || at < 2 || (live[at + 1] & 1u << (from - 9)) ||
            !info[at - 1].retarget || info[at - 1].writes != UINT32_C(1) << from)
            continue;
        memcpy(&previous, code + at * 4 - 4, 4);
        if ((previous & 31u) != from) continue;
        previous = (previous & ~31u) | to;
        memcpy(code + at * 4 - 4, &previous, 4);
        memcpy(code + at * 4, &nop, 4);
    }
    size_t kept = 0;
    for (size_t at = 0; at < words; ++at) {
        uint32_t w;
        memcpy(&w, code + at * 4, 4);
        moved[at] = (uint16_t)kept;
        kept += w != PEEP_NOP;
    }
    moved[words] = (uint16_t)kept;
    for (size_t at = 0; at < words; ++at) {
        uint32_t w;
        memcpy(&w, code + at * 4, 4);
        if (w == PEEP_NOP) continue;
        if (info[at].branch) {
            const unsigned shift = info[at].branch == 26 ? 0 : 5;
            const uint32_t mask = (UINT32_C(1) << info[at].branch) - 1;
            const uint32_t offset = (uint32_t)(moved[info[at].target] - moved[at]) & mask;
            w = (w & ~(mask << shift)) | offset << shift;
        }
        memcpy(code + (size_t)moved[at] * 4, &w, 4);
    }
    return kept * 4;
}
#endif

SkrAarch64EmitStatus skr_aarch64_emit_machine(
    const UsirProgram *program, uint8_t *output, size_t output_capacity,
    SkrAarch64EmitResult *result) {
    SkrAarch64EmitResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!program || (!output && output_capacity)) {
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_ARGUMENT, SIZE_MAX,
                         USIR_OP_INVALID,
                         "invalid stateful AArch64 emit argument");
    }

    MachinePlan plan;
    SkrAarch64EmitStatus status =
        preflight_machine(program, result, &plan);
    if (status != SKR_AARCH64_EMIT_OK) return status;
    classify_failure(program, &plan, result);
    result->overwrites_flags = overwrites_flags(program);
    if (!output) return SKR_AARCH64_EMIT_OK;
    if (output_capacity < result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,
                         USIR_OP_INVALID,
                         "stateful AArch64 output buffer is too small");

    size_t offset = 0;
    /* The hot path stays contiguous; the guest access side paths follow it. */
    const size_t cold_start = result->code_size - plan.cold_words * 4;
    size_t cold = cold_start;
    emit_machine_prologue(output, &offset, &cold, &plan);
    PendingFlags pending = {0, {0}};
    plan.waiting = &pending;
    plan.program = program;
    uint32_t xmm_held = 0;
    for (size_t index = 0; index < program->instruction_count; ++index) {
        const UsirInstruction *instruction = &program->instructions[index];
        const uint32_t xmm_before = xmm_held;
        xmm_held = xmm_held_after(xmm_held, instruction);
        if (!drops_pending_auxiliary(instruction, &pending) &&
            instruction->opcode != USIR_OP_SET_FLAG &&
            !keeps_flags_pending(instruction->opcode) &&
            !flags_wait_for_exit(instruction->opcode))
            emit_flag_flush(output, &offset, &pending, program, &plan);
        if (flag_value_register(instruction->opcode) >= 0 &&
            plan.late_def[instruction->result])
            continue;
        switch ((UsirOpcode)instruction->opcode) {
        case USIR_OP_CONSTANT:
            emit_machine_constant(output, &offset, instruction);
            break;
        case USIR_OP_GET_REGISTER:
            emit_machine_get_register(output, &offset, instruction);
            break;
        case USIR_OP_SET_REGISTER:
            emit_machine_set_register(output, &offset, instruction);
            break;
        case USIR_OP_SEGMENT_BASE:
            emit_word(output, &offset,
                      memory_unsigned_word(UINT32_C(0xf9400000), 9, 17,
                          AARCH64_MACHINE_SEGMENT_BASE_OFFSET + 8u * instruction->auxiliary, 3));
            emit_spill_store(output, &offset, 9, instruction->result);
            break;
        case USIR_OP_GET_REGISTER_SLICE:
            emit_machine_get_register_slice(output, &offset, instruction);
            break;
        case USIR_OP_ZERO_EXTEND:
        case USIR_OP_SIGN_EXTEND:
            emit_spill_load(output, &offset, 9, instruction->inputs[0]);
            emit_integer_extension(output, &offset, instruction, 9, 9,
                value_type(program, instruction->inputs[0]).bits);
            emit_spill_store(output, &offset, 9, instruction->result);
            break;
        case USIR_OP_SET_REGISTER_SLICE:
            emit_machine_set_register_slice(output, &offset, instruction,
                value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_GET_FLAG:
            emit_machine_get_flag(output, &offset, instruction, &plan);
            break;
        case USIR_OP_SET_FLAG:
            pending.mask |= 1u << instruction->auxiliary;
            pending.value[instruction->auxiliary] = instruction->inputs[0];
            break;
        case USIR_OP_SET_FLAG_IF:
            emit_machine_flag_guard(output, &offset, instruction->inputs[0],
                                    AARCH64_MACHINE_SET_FLAG_WORDS);
            emit_machine_set_flag(output, &offset, instruction->auxiliary,
                                  instruction->inputs[1]);
            break;
        case USIR_OP_UNDEFINE_FLAG: {
            const unsigned mask = undefine_run(program, index);
            if (mask & (mask - 1u))
                emit_machine_undefine_flags(output, &offset, mask);
            else if (mask)
                emit_machine_undefine_flag(output, &offset, instruction);
            break;
        }
        case USIR_OP_UNDEFINE_FLAG_IF:
            emit_machine_flag_guard(output, &offset, instruction->inputs[0],
                                    AARCH64_MACHINE_UNDEFINE_FLAG_WORDS);
            emit_machine_undefine_flag(output, &offset, instruction);
            break;
        case USIR_OP_IADD:
        case USIR_OP_ISUB:
        case USIR_OP_IMUL:
        case USIR_OP_UMULH:
        case USIR_OP_SMULH:
        case USIR_OP_UDIV:
        case USIR_OP_SDIV:
        case USIR_OP_IAND:
        case USIR_OP_IOR:
        case USIR_OP_IXOR:
            emit_machine_binary(output, &offset, program, index);
            break;
        case USIR_OP_SHL:
        case USIR_OP_LSHR:
        case USIR_OP_ASHR:
            emit_machine_shift(output, &offset, instruction, &plan,
                               shift_immediate(program, index),
                               !shift_bounded(program, index));
            break;
        case USIR_OP_ICMP_EQ:
        case USIR_OP_ICMP_ULT:
        case USIR_OP_CARRY_ADD:
            emit_machine_comparison_or_flag(
                output, &offset, instruction,
                value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_SELECT:
            emit_machine_select(output, &offset, instruction);
            break;
        case USIR_OP_OVERFLOW_ADD:
        case USIR_OP_OVERFLOW_SUB:
            emit_machine_overflow(output, &offset, instruction,
                                  value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_AUX_CARRY:
            emit_machine_aux_carry(output, &offset, instruction);
            break;
        case USIR_OP_PARITY8:
            emit_machine_parity(output, &offset, instruction);
            break;
        case USIR_OP_CTZ:
        case USIR_OP_CLZ:
            emit_machine_count_zeros(output, &offset, instruction);
            break;
        case USIR_OP_EXTRACT_BIT:
            emit_machine_extract_bit(output, &offset, instruction,
                                     value_type(program, instruction->inputs[0]).bits);
            break;
        case USIR_OP_LOAD:
            emit_machine_load(output, &offset, program, instruction, &plan);
            break;
        case USIR_OP_GUEST_LOAD:
            emit_machine_guest_load(output, &offset, instruction, &plan, &cold);
            break;
        case USIR_OP_GUEST_STORE:
            emit_machine_guest_store(output, &offset, program, instruction, &plan, &cold);
            break;
        case USIR_OP_STORE:
            emit_machine_store(output, &offset, program, instruction, &plan);
            break;
        case USIR_OP_XMM_LOAD:
        case USIR_OP_XMM_STORE:
            emit_machine_xmm_access(output, &offset, instruction, &plan, &cold);
            break;
        case USIR_OP_XMM_OP:
            emit_machine_xmm_op(output, &offset, instruction, xmm_before);
            break;
        case USIR_OP_XMM_FLOAT:
        case USIR_OP_XMM_FLOAT_VALUE:
            emit_machine_xmm_float(output, &offset, instruction, &plan, &cold);
            break;
        case USIR_OP_XMM_GET: {
            const unsigned bytes = machine_memory_bytes(instruction->type);
            emit_xmm_base(output, &offset);
            if (instruction->auxiliary >> 8) {
                emit_machine_xmm_mask(output, &offset, instruction, xmm_before);
                break;
            }
            if (xmm_before >> instruction->auxiliary & 1u)
                emit_word(output, &offset, /* fmov x9,d or w9,s */
                          (bytes == 8 ? UINT32_C(0x9e660009) : UINT32_C(0x1e260009)) |
                              (16 + instruction->auxiliary) << 5);
            else
                emit_word(output, &offset,
                          memory_unsigned_word(bytes == 8 ? UINT32_C(0xf9400000)
                                                          : UINT32_C(0xb9400000),
                                               9, 10, instruction->auxiliary * 16,
                                               bytes == 8 ? 3 : 2));
            emit_spill_store(output, &offset, 9, instruction->result);
            break;
        }
        case USIR_OP_XMM_SET:
            emit_spill_load(output, &offset, 9, instruction->inputs[0]);
            if (value_type(program, instruction->inputs[0]).bits == 32)
                emit_word(output, &offset, UINT32_C(0x2a0903e9)); /* mov w9,w9 */
            emit_xmm_base(output, &offset);
            /* stp x9,xzr,[x10,#reg*16] */
            emit_word(output, &offset, UINT32_C(0xa9007d49) | (instruction->auxiliary * 2) << 15);
            break;
        case USIR_OP_SIDE_EXIT_IF:
            emit_spill_load(output, &offset, 9, instruction->inputs[0]);
            emit_word(output, &offset,
                      UINT32_C(0x35000000) | /* cbnz w9, the exit */
                          ((uint32_t)((cold - offset) / 4) & 0x7ffffu) << 5 | 9u);
            emit_machine_guest_exit(output, &cold, instruction, &plan, 1);
            break;
        case USIR_OP_DISPATCH:
            emit_machine_dispatch(output, &offset, instruction, &plan);
            pending.mask = 0;
            break;
        case USIR_OP_DISPATCH_IF:
            emit_machine_dispatch_if(output, &offset, instruction, &plan,
                                     value_type(program, instruction->inputs[1]).bits);
            pending.mask = 0;
            break;
        default:
            return fail_emit(result, SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,
                             index, (UsirOpcode)instruction->opcode,
                             "unsupported stateful USIR opcode");
        }
    }
    emit_flag_flush(output, &offset, &pending, program, &plan);
    if (plan.has_undefined_exit)
        emit_machine_status_epilogue(
            output, &offset, &plan, USIR_STATUS_UNDEFINED_VALUE);
    if (plan.has_memory_fault_exit)
        emit_machine_status_epilogue(
            output, &offset, &plan, USIR_STATUS_MEMORY_FAULT);
    if (offset != cold_start || cold != result->code_size)
        return fail_emit(result, SKR_AARCH64_EMIT_INVALID_PROGRAM, SIZE_MAX,
                         USIR_OP_INVALID,
                         "internal stateful code size mismatch");
    keep_in_registers(output, offset, result->code_size);
    result->status = SKR_AARCH64_EMIT_OK;
    result->error[0] = '\0';
    return result->status;
}

const char *skr_aarch64_emit_status_name(SkrAarch64EmitStatus status) {
    static const char *const names[] = {
        "ok",          "invalid_argument",  "invalid_program",
        "unsupported_opcode", "unsupported_type", "unsupported_form",
        "register_exhausted", "output_too_small"};
    return status >= SKR_AARCH64_EMIT_OK &&
                   status <= SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL
               ? names[status]
               : "unknown_status";
}
