/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../source/x64_lift_internal.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static SkrX64SystemInstruction decode(const uint8_t *bytes, size_t size) {
    return skr_x64_decode_system(bytes, size, UINT64_C(0x400000));
}

int main(void) {
    static const uint8_t verw_rip[] = {0x0f, 0x00, 0x2d, 0x34, 0x12, 0x00, 0x00};
    SkrX64SystemInstruction instruction = decode(verw_rip, sizeof verw_rip);
    assert(instruction.opcode == SKR_X64_SYSTEM_VERW_MEMORY);
    assert(instruction.length == sizeof verw_rip && !instruction.incomplete);
    assert(instruction.address.displacement == UINT64_C(0x40123b));

    static const uint8_t ltr_ax[] = {0x0f, 0x00, 0xd8};
    instruction = decode(ltr_ax, sizeof ltr_ax);
    assert(instruction.opcode == SKR_X64_SYSTEM_LOAD_TR);
    assert(instruction.length == sizeof ltr_ax && instruction.register_index == 0);

    static const uint8_t ltr_r8w[] = {0x41, 0x0f, 0x00, 0xd8};
    instruction = decode(ltr_r8w, sizeof ltr_r8w);
    assert(instruction.opcode == SKR_X64_SYSTEM_LOAD_TR);
    assert(instruction.length == sizeof ltr_r8w && instruction.register_index == 8);

    static const uint8_t str_cx[] = {0x66, 0x0f, 0x00, 0xc9};
    instruction = decode(str_cx, sizeof str_cx);
    assert(instruction.opcode == SKR_X64_SYSTEM_READ_TR && instruction.operand16);
    assert(instruction.length == sizeof str_cx && instruction.register_index == 1);

    static const uint8_t truncated[] = {0x0f, 0x00};
    instruction = decode(truncated, sizeof truncated);
    assert(instruction.opcode == SKR_X64_SYSTEM_NONE && instruction.incomplete);

    puts("Witness VERW and LTR decoder separation: PASS");
    return 0;
}
