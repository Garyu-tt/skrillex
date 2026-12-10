/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/aarch64_emit.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    const UsirOpcode ops[] = {USIR_OP_IADD, USIR_OP_ISUB, USIR_OP_IAND,
                              USIR_OP_IOR, USIR_OP_IXOR};
    for (unsigned bits = 32; bits <= 64; bits *= 2) {
        for (unsigned i = 0; i < sizeof ops / sizeof ops[0]; ++i) {
            UsirProgram program;
            usir_program_init(&program);
            UsirType type = usir_type_integer(bits);
            UsirValue inputs[2];
            for (unsigned j = 0; j < 2; ++j)
                inputs[j] = usir_emit_value(&program, USIR_OP_CONSTANT, type,
                                            NULL, 0, j + 1, 0);
            UsirValue result = usir_emit_value(&program, ops[i], type, inputs, 2, 0, 0);
            assert(usir_emit_effect(&program, USIR_OP_RETURN, &result, 1, 0, 0) == USIR_STATUS_OK);
            uint8_t code[20];
            SkrAarch64EmitResult emission;
            assert(skr_aarch64_emit(&program, code, sizeof code, &emission) == SKR_AARCH64_EMIT_OK);
            assert(emission.code_size == sizeof code);
            /* Two MOVZs, binary instruction, return move and RET. */
            assert(fwrite(code + 8, 1, 4, stdout) == 4);
            usir_program_free(&program);
        }
    }
    const uint64_t values[] = {UINT64_C(0x11234), ~UINT64_C(0x12340000)};
    for (unsigned bits = 32; bits <= 64; bits *= 2) {
        for (unsigned i = 0; i < 2; ++i) {
            UsirProgram program;
            usir_program_init(&program);
            UsirValue value = usir_emit_value(&program, USIR_OP_CONSTANT,
                usir_type_integer(bits), NULL, 0, values[i], 0);
            assert(usir_emit_effect(&program, USIR_OP_RETURN, &value, 1, 0, 0) == USIR_STATUS_OK);
            uint8_t code[16];
            SkrAarch64EmitResult result;
            assert(skr_aarch64_emit(&program, code, sizeof code, &result) == SKR_AARCH64_EMIT_OK);
            size_t moves = result.code_size - 8; /* Exclude return move and RET. */
            assert(moves == (i ? 4u : 8u));
            assert(fwrite(code, 1, moves, stdout) == moves);
            usir_program_free(&program);
        }
    }
    return fflush(stdout) != 0;
}
