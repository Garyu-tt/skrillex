#ifndef SKR_EXPERIMENT_XM_STEP_H
#define SKR_EXPERIMENT_XM_STEP_H
/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Dedicated CPL0, no-IST, same-ring experiment with disjoint backing. */
#include "image.h"
#include "../ovmf_reset/fx32/divss_operands.h"
#include "x64_mmu_internal.h"
#include "skrillex/x64_interrupt.h"
#include <assert.h>
#include <stdio.h>

enum XmOutcome { UNSUPPORTED, INVALID_FRAME, ENTERED };
static enum XmOutcome divss(const SkrMachine *m,const SkrX64MmuConfig *paging,
    const SkrX64InterruptConfig *gate, int osxmmexcpt, SkrX64InterruptState *cpu,
    Fx64State *fx, SkrX64InterruptResult *detail) {
    SkrX64MmuAdUpdates fetch={0};
    SkrX64MmuResult walk;
    const uint8_t *op;
    if (!osxmmexcpt || (cpu->rip&4095)>4092 ||
        skr_x64_mmu_stage_ad(m,paging,cpu->rip,SKR_X64_MMU_EXECUTE,0,&walk,&fetch) ||
        skr_machine_ram_span(m,walk.physical_address,4,SKR_MACHINE_EXECUTE,&op) ||
        memcmp(op,"\xf3\x0f\x5e\xc1",4)) return UNSUPPORTED;
    uint32_t a=fx_field(fx->xmm[0],4), b=fx_field(fx->xmm[1],4);
    if (!divss_profile_operands(a,b) || (b&0x7fffffff) || (fx->mxcsr&(1u<<9)))
        return UNSUPPORTED;
    SkrX64InterruptState fault=*cpu;
    fault.rflags |= SKR_X64_INTERRUPT_RFLAGS_RF;
    if (skr_x64_interrupt_enter(m,paging,gate,19,&fault,detail)!=SKR_X64_INTERRUPT_OK)
        return INVALID_FRAME;
    skr_x64_mmu_apply_ad(&fetch);
    *cpu=fault;
    fx->mxcsr |= 4;
    return ENTERED;
}

#endif
