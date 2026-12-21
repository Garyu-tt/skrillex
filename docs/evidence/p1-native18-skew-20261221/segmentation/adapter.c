/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded decoder adapter. No guest code or generated code is run. */
#include "x64_lift_internal.h"
_Static_assert(SKR_X64_MAX_BLOCK_INSTRUCTIONS==64,"check decode window");

const char *candidate(const uint8_t *code,size_t n,uint64_t pc,size_t limit,uint64_t out[5]) {
    if (!n || n>64*15 || !limit || limit>64 || pc>UINT64_MAX-n) return "invalid";
    const SkrX64SystemInstruction sys=skr_x64_decode_system(code,n,pc);
    if (sys.opcode!=SKR_X64_SYSTEM_NONE) {
        if (sys.incomplete || !sys.length || sys.length>15 || sys.length>n) return "partial";
        out[0]=sys.length; out[1]=1; out[2]=pc+sys.length;
        out[3]=0; out[4]=0;
        switch (sys.opcode) {
        case SKR_X64_SYSTEM_LFENCE: return "sys-lfence";
        case SKR_X64_SYSTEM_RETURN_NEAR: return "sys-ret";
        case SKR_X64_SYSTEM_MOVE_STRING: return sys.repeat?"sys-rep":"system";
        default: return "system";
        }
    }
    UsirProgram p;
    SkrX64LiftResult r={0};
    usir_program_init(&p);
    UsirStatus status=skr_x64_lift_system_block(code,n,pc,limit,&p,&r);
    usir_program_free(&p);
    if (status!=USIR_STATUS_OK) return r.needs_more?"partial":"unsupported";
    if (!r.instruction_count || r.instruction_count>limit || !r.bytes_consumed ||
        r.bytes_consumed>n || r.fallthrough_pc!=pc+r.bytes_consumed) return "invalid";
    out[0]=r.bytes_consumed; out[1]=r.instruction_count; out[2]=r.branch_pc;
    out[3]=r.memory_access.width; out[4]=r.needs_more;
    switch (r.end) {
    case SKR_X64_LIFT_INPUT_END: return "open";
    case SKR_X64_LIFT_INSTRUCTION_LIMIT: return "limit";
    case SKR_X64_LIFT_CONDITIONAL_BRANCH: return "jcc";
    case SKR_X64_LIFT_DIRECT_BRANCH: return "jmp";
    case SKR_X64_LIFT_MEMORY_BOUNDARY: return "before-memory";
    case SKR_X64_LIFT_MEMORY_INSTRUCTION: return "memory";
    case SKR_X64_LIFT_UNSUPPORTED: return "prefix";
    default: return "invalid";
    }
}
