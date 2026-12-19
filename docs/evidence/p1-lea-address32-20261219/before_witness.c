/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../../../source/x64_lift_internal.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    static const struct {
        const char *name;
        uint8_t bytes[6];
        size_t length;
        UsirStatus expected;
    } cases[] = {
        {"S34-original-libc-67-8d-51-ff", {0x67,0x8d,0x51,0xff}, 4, USIR_STATUS_UNSUPPORTED},
        {"operand16-66-8d-51-ff", {0x66,0x8d,0x51,0xff}, 4, USIR_STATUS_UNSUPPORTED},
        {"plain32-control", {0x8d,0x51,0xff}, 3, USIR_STATUS_OK}
    };
    UsirProgram program;
    usir_program_init(&program);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        SkrX64LiftResult r;
        UsirStatus status = skr_x64_lift_system_block(cases[i].bytes, cases[i].length,
            UINT64_C(0x7fc0d60c7aaf), 1, &program, &r);
        printf("{\"case\":\"%s\",\"status\":%u,\"instructions\":%zu,\"bytes\":%zu,\"needs_more\":%u}\n",
            cases[i].name, status, r.instruction_count, r.bytes_consumed, r.needs_more);
        assert(status == cases[i].expected);
    }
    usir_program_free(&program);
    return 0;
}
