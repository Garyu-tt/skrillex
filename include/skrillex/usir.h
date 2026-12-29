/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_USIR_H
#define SKRILLEX_USIR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Universal Semantic IR (USIR)
 *
 * Values are in SSA form. Value zero is reserved as "no value" and every
 * result-producing instruction receives a monotonically increasing id.
 * Stateful architectural effects (registers, flags, memory and dispatch)
 * are explicit instructions rather than hidden interpreter side effects.
 */

typedef uint32_t UsirValue;

typedef enum UsirStatus {
    USIR_STATUS_OK = 0,
    USIR_STATUS_OUT_OF_MEMORY,
    USIR_STATUS_INVALID_PROGRAM,
    USIR_STATUS_UNSUPPORTED,
    USIR_STATUS_MEMORY_FAULT,
    USIR_STATUS_UNDEFINED_VALUE,
    USIR_STATUS_NO_TERMINATOR
} UsirStatus;

typedef enum UsirTypeKind {
    USIR_TYPE_VOID = 0,
    USIR_TYPE_INTEGER,
    USIR_TYPE_FLOAT,
    USIR_TYPE_VECTOR,
    USIR_TYPE_ADDRESS,
    USIR_TYPE_TOKEN
} UsirTypeKind;

typedef struct UsirType {
    uint16_t bits;
    uint16_t lanes;
    uint8_t kind;
    uint8_t address_space;
} UsirType;

typedef enum UsirFlag {
    USIR_FLAG_CARRY = 0,
    USIR_FLAG_PARITY,
    USIR_FLAG_AUXILIARY,
    USIR_FLAG_ZERO,
    USIR_FLAG_SIGN,
    USIR_FLAG_OVERFLOW,
    USIR_FLAG_DIRECTION,
    USIR_FLAG_COUNT
} UsirFlag;

typedef enum UsirOpcode {
    USIR_OP_INVALID = 0,
    USIR_OP_CONSTANT,
    USIR_OP_GET_REGISTER,
    USIR_OP_SET_REGISTER,
    USIR_OP_GET_FLAG,
    USIR_OP_SET_FLAG,
    USIR_OP_UNDEFINE_FLAG,

    USIR_OP_IADD,
    USIR_OP_ISUB,
    USIR_OP_IMUL,
    USIR_OP_IAND,
    USIR_OP_IOR,
    USIR_OP_IXOR,
    USIR_OP_SHL,
    USIR_OP_LSHR,
    USIR_OP_ASHR,
    USIR_OP_ICMP_EQ,
    USIR_OP_ICMP_ULT,
    USIR_OP_ICMP_SLT,
    USIR_OP_SELECT,

    /* Architecture-neutral flag primitives. */
    USIR_OP_CARRY_ADD,
    USIR_OP_OVERFLOW_ADD,
    USIR_OP_OVERFLOW_SUB,
    USIR_OP_AUX_CARRY,
    USIR_OP_PARITY8,
    USIR_OP_EXTRACT_BIT,

    USIR_OP_LOAD,
    USIR_OP_STORE,
    USIR_OP_ATOMIC_RMW,
    USIR_OP_FENCE,

    /* Stable vocabulary for families that are schema-only for now. */
    USIR_OP_FADD,
    USIR_OP_FSUB,
    USIR_OP_FMUL,
    USIR_OP_FDIV,
    USIR_OP_VECTOR_SPLAT,
    USIR_OP_VECTOR_EXTRACT,
    USIR_OP_VECTOR_INSERT,
    USIR_OP_VECTOR_SHUFFLE,

    USIR_OP_DISPATCH,
    USIR_OP_DISPATCH_IF,
    USIR_OP_RETURN,
    USIR_OP_RAISE,

    USIR_OP_GPU_THREAD_ID,
    USIR_OP_GPU_BARRIER,
    USIR_OP_GPU_RESOURCE_LOAD,
    USIR_OP_GPU_RESOURCE_STORE,
    USIR_OP_GPU_TEXTURE_SAMPLE,

    /* Read or replace an i8/i16 bit range. immediate is its low bit. */
    USIR_OP_GET_REGISTER_SLICE,
    USIR_OP_SET_REGISTER_SLICE,

    /* Update a flag only when the first i1 operand is true. */
    USIR_OP_SET_FLAG_IF,
    USIR_OP_UNDEFINE_FLAG_IF,

    /* Widen one i8/i16/i32 value to a larger i16/i32/i64 integer. */
    USIR_OP_ZERO_EXTEND,
    USIR_OP_SIGN_EXTEND,

    /* Load through UsirMachine.load_table from a guest linear address. On a miss
     * the program ends before the instruction at guest address `immediate`,
     * reporting `auxiliary` retired instructions in side_exit_retired. */
    USIR_OP_GUEST_LOAD,
    /* Store through UsirMachine.store_table, leaving like GUEST_LOAD on a miss or
     * when the target is near the block's own code. auxiliary also holds, from
     * bit 16, the byte offset of the instruction from the start of the block. */
    USIR_OP_GUEST_STORE,
    /* When the i1 input is true, the program ends with next_pc = `immediate`,
     * reporting `auxiliary` retired instructions in side_exit_retired: the taken
     * side of a conditional branch that a block continues past. */
    USIR_OP_SIDE_EXIT_IF,
    /* The FS (auxiliary 0) or GS (1) base from UsirMachine.segment_base. */
    USIR_OP_SEGMENT_BASE,
    /* XMM state (UsirMachine.xmm), used only by the native runtime's blocks.
     * For the guest forms, reserved is USIR_XMM(register, bytes) with the
     * alignment and high-half bits, and immediate and auxiliary are those of
     * USIR_OP_GUEST_LOAD/STORE. A load zero-extends to 128 bits. */
    USIR_OP_XMM_LOAD,
    USIR_OP_XMM_STORE,
    /* auxiliary: destination | source << 8 | UsirXmmKind << 16 | imm8 << 24.
     * Source USIR_XMM_SCRATCH names the memory operand a GUEST-form XMM_LOAD
     * with USIR_XMM_LOAD_SCRATCH left in UsirMachine.xmm_scratch. */
    USIR_OP_XMM_OP,
    /* The low i32 or i64 of XMM register `auxiliary`. */
    USIR_OP_XMM_GET,
    /* XMM register `auxiliary` becomes the zero-extended i32 or i64 input. */
    USIR_OP_XMM_SET,
    /* SSE arithmetic, comparison and conversion on UsirMachine.xmm with the
     * host's FPU. The block leaves before the instruction (immediate = its
     * address, low 16 bits of auxiliary as for GUEST_LOAD) unless the MXCSR at
     * UsirMachine.mxcsr rounds to nearest with every exception masked (FTZ and
     * DAZ may be set), and whenever x86 and the host differ: a NaN, a denormal
     * operand or result, a result that may underflow, an out-of-range integer.
     * auxiliary also holds USIR_FLOAT(destination, source, kind); reserved the
     * USIR_FLOAT_* bits. Host exception flags collect in FPSR. */
    USIR_OP_XMM_FLOAT,
    /* The same for the kinds that give an integer: COMPARE, TO_INT, TRUNCATE. */
    USIR_OP_XMM_FLOAT_VALUE,
    /* The high i64 of the unsigned or signed 128-bit product of two i64. */
    USIR_OP_UMULH,
    USIR_OP_SMULH,
    /* i64 quotient, truncated towards zero. As on AArch64, a zero divisor gives
     * zero and INT64_MIN / -1 gives INT64_MIN: a program that must trap on
     * these has to leave before the division. */
    USIR_OP_UDIV,
    USIR_OP_SDIV,
    /* The number of trailing or leading zero bits of an i64; 64 for zero. */
    USIR_OP_CTZ,
    USIR_OP_CLZ,
    USIR_OP_COUNT
} UsirOpcode;

#define USIR_MAX_INPUTS 4u

/* Entries of UsirMachine.chain_table: {uint64_t pc; uint64_t entry}, indexed by
 * (pc ^ pc >> 12) & (size - 1). */
/* SIDE_EXIT_IF auxiliary: the low half counts retired instructions. This bit marks
 * a guard, which leaves to the instruction it guards rather than to a branch target. */
#define USIR_SIDE_EXIT_REPEATS 0x10000u
#define USIR_CHAIN_ENTRIES 4096u
#define USIR_CHAIN_MARGIN 64 /* never less than a block retires */

/* reserved of USIR_OP_XMM_LOAD/STORE. */
#define USIR_XMM(reg, bytes) ((uint8_t)((reg) | ((bytes) == 16 ? 2u : (bytes) == 8 ? 1u : 0u) << 4))
#define USIR_XMM_REGISTER(x) ((x) & 15u)
/* XMM_GET auxiliary: the register, or for an i32 result the sign bits of its
 * lanes of `width` (1, 4 or 8) bytes. */
#define USIR_XMM_GET_MASK(width) ((uint32_t)(width) << 8)
#define USIR_XMM_BYTES(x) (4u << (((x) >> 4) & 3u))
#define USIR_XMM_ALIGNED 0x40u  /* leave unless the address is 16-byte aligned */
#define USIR_XMM_HIGH 0x80u     /* store the upper eight bytes */
/* auxiliary of USIR_OP_XMM_LOAD, above the site: the value is a memory operand
 * for the next operation, not a register write. */
#define USIR_XMM_LOAD_SCRATCH UINT32_C(0x10000)
#define USIR_XMM_SCRATCH 16u

typedef enum UsirXmmKind {
    USIR_XMM_MOVE = 0, /* all 128 bits */
    USIR_XMM_MOVE_LOW32,
    USIR_XMM_MOVE_LOW64,
    USIR_XMM_MOVQ, /* low 64 bits, upper cleared */
    USIR_XMM_XOR,
    USIR_XMM_OR,
    USIR_XMM_AND,
    USIR_XMM_UNPACK_LOW64,
    USIR_XMM_HIGH_TO_LOW, /* low half of the destination = high half of the source */
    /* imm8 is the second opcode byte of the legacy 66 0F instruction. */
    USIR_XMM_INTEGER,
    /* A shift by a constant: the source field holds the count, imm8 the opcode
     * byte, with 0 for PSRLDQ and 1 for PSLLDQ. */
    USIR_XMM_SHIFT,
    /* imm8 selects the lanes. */
    USIR_XMM_SHUFFLE32,
    USIR_XMM_SHUFPS,
    USIR_XMM_SHUFPD,
    USIR_XMM_SHUFFLE_LOW16,
    USIR_XMM_SHUFFLE_HIGH16,
    USIR_XMM_KINDS
} UsirXmmKind;

/* The integer operations a block can hold: 66 0F opcode bytes. */
static inline int usir_xmm_integer_supported(unsigned op) {
    switch (op) {
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66:
    case 0x67: case 0x68: case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d:
    case 0x74: case 0x75: case 0x76: case 0xd4: case 0xd5: case 0xd8: case 0xd9:
    case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf: case 0xe0:
    case 0xe3: case 0xe4: case 0xe5: case 0xe8: case 0xe9: case 0xea: case 0xeb:
    case 0xec: case 0xed: case 0xee: case 0xef: case 0xf4: case 0xf5: case 0xf8:
    case 0xf9: case 0xfa: case 0xfb: case 0xfc: case 0xfd: case 0xfe:
        return 1;
    default:
        return 0;
    }
}

static inline int usir_xmm_shift_supported(unsigned op) {
    return op <= 1u || (op >= 0xd1 && op <= 0xd3) || op == 0xe1 || op == 0xe2 ||
           (op >= 0xf1 && op <= 0xf3);
}

/* auxiliary of USIR_OP_XMM_FLOAT above the site: registers and UsirFloatKind. */
#define USIR_FLOAT(destination, source, kind) \
    ((uint32_t)(destination) << 16 | (uint32_t)(source) << 20 | (uint32_t)(kind) << 24)
#define USIR_FLOAT_DOUBLE 1u      /* 64-bit lanes */
#define USIR_FLOAT_PACKED 2u      /* every lane, not only the low one */
#define USIR_FLOAT_CHECK_MXCSR 4u /* set on the first such operation of a block */
#define USIR_FLOAT_VALUE 8u       /* the source is inputs[0], not a register */
#define USIR_FLOAT_SCRATCH 32u /* packed source is the memory operand */
#define USIR_FLOAT_WIDE 16u       /* the integer of a conversion has 64 bits */

typedef enum UsirFloatKind {
    USIR_FLOAT_ADD = 0,
    USIR_FLOAT_SUB,
    USIR_FLOAT_MUL,
    USIR_FLOAT_DIV,
    USIR_FLOAT_SQRT,
    USIR_FLOAT_MIN,
    USIR_FLOAT_MAX,
    USIR_FLOAT_COMPARE,  /* result: CF in bit 0 and ZF in bit 6 */
    USIR_FLOAT_FROM_INT, /* integer input, floating destination */
    USIR_FLOAT_TO_INT,   /* result: rounded to nearest */
    USIR_FLOAT_TRUNCATE, /* result: rounded toward zero */
    USIR_FLOAT_WIDEN,    /* single source, double destination */
    USIR_FLOAT_NARROW,   /* double source, single destination */
    USIR_FLOAT_KINDS
} UsirFloatKind;

typedef struct UsirInstruction {
    uint16_t opcode;
    uint8_t input_count;
    uint8_t reserved;
    UsirType type;
    UsirValue result;
    UsirValue inputs[USIR_MAX_INPUTS];
    uint64_t immediate;
    uint32_t auxiliary;
} UsirInstruction;

typedef struct UsirProgram {
    UsirInstruction *instructions;
    size_t instruction_count;
    size_t instruction_capacity;
    UsirType *value_types;
    size_t value_count;
    size_t value_capacity;
    UsirStatus status;
    char error[192];
    int caller_storage;
} UsirProgram;

typedef struct UsirMachine {
    uint64_t registers[32];
    uint64_t flags;
    uint64_t defined_flags;
    uint8_t *memory;
    size_t memory_size;
    uint64_t next_pc;
    uint32_t exception;
    unsigned exited;
    /* Guest address corresponding to memory[0]. A zero base is the default. */
    uint64_t memory_base;
    /* Used by USIR_OP_GUEST_LOAD only: 256 { tag, addend } pairs as described in
     * source/aarch64_tlb_probe.h, and the count left by a side exit (else zero). */
    const void *load_table;
    uint64_t side_exit_retired;
    /* As load_table, for USIR_OP_GUEST_STORE. */
    const void *store_table;
    /* Optional, tried on a table miss before leaving the block. info is the width in
     * bytes, plus 256 for a write. Returns the host address of the guest access, or
     * zero to leave. It must not change guest registers, flags or control flow. */
    void *miss_context;
    uint64_t (*miss_handler)(void *context, uint64_t address, unsigned info);
    /* FS and GS bases, read by USIR_OP_SEGMENT_BASE. */
    uint64_t segment_base[2];
    /* The sixteen XMM registers, 16 bytes each, read by USIR_OP_XMM_*. */
    uint8_t *xmm;
    /* SKR_X64_CHAIN_LINKS: every exit subtracts what it retired from
     * chain_left. While at least a block's worth remains, an exit with a known
     * next PC looks it up in chain_table and enters that block directly. */
    int64_t chain_left;
    const void *chain_table;
    /* The guest's MXCSR, read by USIR_OP_XMM_FLOAT. */
    const uint32_t *mxcsr;
    /* A 128-bit memory operand between XMM_LOAD and the operation using it. */
    uint64_t xmm_scratch[2];
    /* SKR_X64_DIRECT_LINKS: an exit with a fixed next PC that has not been
     * linked yet names its own branch here, and that of the same exit's path
     * for a target that needs no flags, or zero. */
    uint64_t link_site, link_elided;
    /* SKR_X64_LAZY_FLAGS: the flags of an ADD, SUB or logic operation that
     * have not been worked out yet. lazy_kind is (USIR_LAZY_* << 8 | width),
     * or zero when flags and defined_flags are current. Emptied before control
     * returns from translated code. lazy_lr and flags_stub serve a block that
     * needs the flags current on entry. */
    uint64_t lazy_kind, lazy_a, lazy_b, lazy_lr;
    void (*flags_stub)(void);
    /* Return cache: the next free slot of a 1 KiB ring of { guest return
     * address, host address }, 1 KiB aligned; and the trampoline's
     * return address, which exits reload because calls between blocks use x30. */
    uint64_t ret_sp;
    uint64_t host_return;
    uint64_t system_exit; /* 1 after an exit in front of a SYSCALL */
    /* Static guest registers: what a block calls when its memory access misses
     * the table. It keeps the registers live around the call to miss_handler. */
    void (*refill_stub)(void);
    /* SKR_AARCH64_GROUP_ACCESS: host minus guest address for the accesses one
     * check covered, or zero to check each of them on its own. */
    uint64_t group_addend;
} UsirMachine;

/* The tag of a load_table or store_table entry for the page of a linear address:
 * the page with every offset bit set. An empty entry is zero, which no address
 * gives, so there is no separate valid bit to test. */
#define USIR_TLB_TAG(linear) ((uint64_t)(linear) | UINT64_C(0xfff))

/* auxiliary of USIR_OP_DISPATCH, above the retired count. A call carries the
 * guest return address in immediate. */
#define USIR_DISPATCH_CALL (UINT32_C(1) << 16)
#define USIR_DISPATCH_RETURN (UINT32_C(1) << 17)
/* The block ends in front of a SYSCALL: leave with system_exit set. */
#define USIR_DISPATCH_SYSCALL (UINT32_C(1) << 18)
/* The block ends with a REP STOS or REP MOVS that its own code carries out
 * before going on. immediate is the address of that instruction: where the block
 * leaves to, without retiring it, when it cannot be finished there. Bits 20-23
 * are the element width and bit 24 tells a copy from a fill. */
#define USIR_DISPATCH_STRING (UINT32_C(1) << 19)
#define USIR_DISPATCH_STRING_SHIFT 20
#define USIR_DISPATCH_STRING_COPY 16u
/* What miss_handler's info says to ask for that instead of a page. */
#define USIR_MISS_STRING 0x8000u

enum { USIR_LAZY_ADD = 1, USIR_LAZY_SUB, USIR_LAZY_LOGIC };

/* USIR_OP_GUEST_LOAD auxiliary: low 16 bits are the retired count; this bit also
 * leaves the block unless the loaded 64-bit value is a canonical address. */
#define USIR_GUEST_LOAD_CANONICAL UINT32_C(0x80000000)
/* GUEST_LOAD of a read-modify-write operand: it asks for write access and
 * leaves exactly when the following GUEST_STORE to the same address would, so
 * that store cannot leave after flags have changed. auxiliary also holds the
 * instruction's byte offset from bit 16, as for GUEST_STORE. */
#define USIR_GUEST_LOAD_WRITE UINT32_C(0x40000000)
/* GUEST_STORE leaves if address - (block start - 7) is below this: 64
 * instructions of 15 bytes plus the widest store. */
#define USIR_GUEST_STORE_GUARD 967u

typedef struct UsirPreparedProgram UsirPreparedProgram;

UsirType usir_type_void(void);
UsirType usir_type_integer(unsigned bits);
UsirType usir_type_float(unsigned bits);
UsirType usir_type_vector(UsirType element, unsigned lanes);
UsirType usir_type_address(unsigned bits, unsigned address_space);
int usir_type_equal(UsirType left, UsirType right);

/*
 * If the library is compiled with SKR_USIR_NO_HEAP, use borrowed program
 * buffers and usir_execute_with_scratch. Owning operations that require an
 * allocation report OUT_OF_MEMORY and do not consume inputs. Do not share
 * owning/prepared objects between no-heap and ordinary builds.
 */
void usir_program_init(UsirProgram *program);
/*
 * Initialize with empty, non-overlapping, caller-owned arrays. The arrays
 * must outlive the program and may not be shared with another live program.
 * Reset retains them; free only resets the program. Emission past either
 * capacity fails without allocating, and ownership-transfer preparation is
 * not available for borrowed buffers. Initialize a new or freed program
 * only; a failed initialization leaves the program unchanged.
 */
UsirStatus usir_program_init_borrowed(UsirProgram *program,
                                    UsirInstruction *instructions,
                                    size_t instruction_capacity,
                                    UsirType *value_types,
                                    size_t value_capacity);
void usir_program_reset(UsirProgram *program);
void usir_program_free(UsirProgram *program);

UsirValue usir_emit_value(UsirProgram *program,
                          UsirOpcode opcode,
                          UsirType type,
                          const UsirValue *inputs,
                          unsigned input_count,
                          uint64_t immediate,
                          uint32_t auxiliary);
UsirStatus usir_emit_effect(UsirProgram *program,
                            UsirOpcode opcode,
                            const UsirValue *inputs,
                            unsigned input_count,
                            uint64_t immediate,
                            uint32_t auxiliary);

/* Drops, in place and without allocating, flag writes overwritten before anything
 * observes them and the values nothing then uses. Every flag stays observable at
 * the end and at any operation that could leave the program. */
void usir_program_prune(UsirProgram *program);
UsirStatus usir_validate(const UsirProgram *program,
                         char *error,
                         size_t error_capacity);
UsirStatus usir_execute(const UsirProgram *program,
                        UsirMachine *machine,
                        uint64_t *return_value);

/*
 * Validate and run with caller-provided SSA scratch; this path does not
 * allocate. scratch_count counts uint64_t entries, at least value_count + 1.
 * The aligned array must not overlap program buffers, machine/guest memory
 * or return_value, and must not be shared by simultaneous executions.
 * Invalid input or short scratch is rejected before execution; once
 * execution begins, results and partial effects follow usir_execute.
 */
UsirStatus usir_execute_with_scratch(const UsirProgram *program,
                                     UsirMachine *machine,
                                     uint64_t *return_value,
                                     uint64_t *scratch,
                                     size_t scratch_count);

/*
 * Validate a scalar program, take ownership of its buffers, and allocate
 * reusable SSA storage. The output slot must be initialized to NULL. On
 * success program is reinitialized and owned_bytes, if supplied, receives the
 * retained allocation sizes. On failure these outputs and program are
 * unchanged.
 */
UsirStatus usir_prepare_execution(UsirProgram *program,
                                  UsirPreparedProgram **prepared,
                                  size_t *owned_bytes);

/*
 * Execute without allocating or validating again. Machine effects and the
 * return value follow usir_execute, including effects before a runtime
 * error. Calls using the same prepared object must not overlap.
 */
UsirStatus usir_execute_prepared(UsirPreparedProgram *prepared,
                                 UsirMachine *machine,
                                 uint64_t *return_value);

/* Free the prepared program and its SSA storage. NULL is accepted. */
void usir_free_prepared(UsirPreparedProgram *prepared);

int usir_opcode_is_executable(UsirOpcode opcode);
const char *usir_opcode_name(UsirOpcode opcode);
const char *usir_status_name(UsirStatus status);

#ifdef __cplusplus
}
#endif

#endif
