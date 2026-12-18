/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_X87_SOFTFLOAT_H
#define SKR_X87_SOFTFLOAT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* A value, not a packed memory image. The integer bit is explicit. */
typedef struct {
    uint64_t significand;
    uint16_t sign_exponent;
} SkrX87Ext80;

/* Fixed-width ABI types deliberately accept every uint32_t bit pattern.
 * An unfixed enum is not suitable for validating untrusted input across
 * C/C++ translation units (in particular with -fshort-enums). */
typedef uint32_t SkrX87Operation;
enum {
    SKR_X87_ADD,
    SKR_X87_SUBTRACT,
    SKR_X87_MULTIPLY,
    SKR_X87_DIVIDE,
    SKR_X87_SQRT,
    SKR_X87_ROUND_TO_INT
};

typedef uint32_t SkrX87Format;
enum {
    SKR_X87_BINARY32,
    SKR_X87_BINARY64,
    SKR_X87_SIGNED16,
    SKR_X87_SIGNED32,
    SKR_X87_SIGNED64
};

typedef uint32_t SkrX87FloatStatus;
enum {
    SKR_X87_OK,
    SKR_X87_INVALID_ARGUMENT,
    SKR_X87_RESERVED_PRECISION
};

typedef struct {
    SkrX87Ext80 value;
    uint8_t exceptions;
    uint8_t rounded_up;
} SkrX87Ext80Result;

typedef struct {
    uint64_t bits;
    uint8_t exceptions;
    uint8_t rounded_up;
} SkrX87BitsResult;

typedef struct {
    int8_t relation; /* -1 less, 0 equal, +1 greater, +2 unordered. */
    uint8_t exceptions;
} SkrX87CompareResult;

/* Per-call numerical evaluation only: no CPU state, host floating point,
 * allocation, globals or TLS. CW[5:0] are the actual exception masks;
 * CW[9:8] select 24/53/64 significand bits and CW[11:10] select rounding.
 * Other CW bits are ignored. Reserved PC=01 is refused, preserving *result.
 * Invalid operation/format/quiet/null arguments also preserve the output.
 *
 * Results contain newly raised IE/DE/ZE/OE/UE/PE bits and the numerical
 * round-up indication for C1, before architectural exception prioritization.
 * OK means evaluation completed, not that an instruction may commit it.
 * The caller resolves stack faults first, suppresses lower priority flags
 * after an unmasked operand exception, merges sticky flags, and controls
 * register writes, memory stores, TOP/tags, metadata and deferred #MF.
 * In particular, unmasked OE/UE use the actual masks to compute a scaled
 * ext80 register result. Unmasked PE still produces a rounded result.
 * Unmasked IE/DE/ZE prohibit arithmetic register writes; unmasked OE/UE
 * prohibit memory stores. Values from prohibited operations are not
 * architectural results. Load/compare/store instruction rules differ.
 *
 * Binary operations evaluate a OP b. SQRT and ROUND_TO_INT read only a.
 * ROUND_TO_INT and conversions ignore precision control except its reserved
 * encoding. Conversions use the low format-width bits, zero-extend returned
 * narrow bit patterns, and always report inexact rounding. Use RC=11 for
 * truncating integer conversion. Binary loads widen exactly; their sNaNs
 * are quieted and reported. Raw m80 loads/stores need no numerical API.
 * This interface does not decode instructions or change CPUID features.
 */
SkrX87FloatStatus skr_x87_ext80_calculate(SkrX87Operation operation,
    SkrX87Ext80 a, SkrX87Ext80 b, uint16_t control_word,
    SkrX87Ext80Result *result);

/* quiet=0 models FCOM, quiet=1 models FUCOM; unsupported encodings and sNaNs
 * raise IE in either mode, while qNaNs raise IE only for quiet=0. */
SkrX87FloatStatus skr_x87_ext80_compare(SkrX87Ext80 a, SkrX87Ext80 b,
    uint16_t control_word, unsigned quiet, SkrX87CompareResult *result);

SkrX87FloatStatus skr_x87_ext80_from_bits(SkrX87Format format, uint64_t bits,
    uint16_t control_word, SkrX87Ext80Result *result);
SkrX87FloatStatus skr_x87_ext80_to_bits(SkrX87Format format, SkrX87Ext80 value,
    uint16_t control_word, SkrX87BitsResult *result);

#ifdef __cplusplus
}
#endif
#endif
