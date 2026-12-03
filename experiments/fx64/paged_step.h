#ifndef SKR_EXPERIMENT_PAGED_STEP_H
#define SKR_EXPERIMENT_PAGED_STEP_H
/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serialized profile: distinct code, table and operand backing, CPL0, [RDI]. */
#include "image.h"
#include "x64_mmu_internal.h"
#include <assert.h>
#include <stdio.h>

#include "skrillex/x64_interrupt.h"
typedef struct { SkrX64InterruptState regs; uint64_t rdi; Fx64State fx; } FxCpu;
enum Result { DONE, FORM, RANGE, PAGE_DENIED, BACKING, BAD_IMAGE };
enum { PAGE=4096, IMAGE=512 };

static enum Result fx_step(const SkrMachine *m, const SkrX64MmuConfig *mmu, FxCpu *cpu) {
    SkrX64MmuAdUpdates fetch={0}, data={0};
    SkrX64MmuResult walk;
    const uint8_t *insn;
    /* This profile supports a four-byte instruction within one code page. */
    if ((cpu->regs.rip & 4095)>4092 || cpu->regs.rip>UINT64_MAX-4) return RANGE;
    if (skr_x64_mmu_stage_ad(m,mmu,cpu->regs.rip,SKR_X64_MMU_EXECUTE,0,&walk,&fetch))
        return PAGE_DENIED;
    if (skr_machine_ram_span(m,walk.physical_address,4,SKR_MACHINE_EXECUTE,&insn))
        return BACKING;
    if (insn[0]!=0x48 || insn[1]!=0x0f || insn[2]!=0xae ||
        (insn[3]!=0x07 && insn[3]!=0x0f)) return FORM;
    int restore=insn[3]==0x0f;
    if ((cpu->rdi & 15) || cpu->rdi>UINT64_MAX-(IMAGE-1)) return RANGE;

    uint8_t image[IMAGE], *dest[2]={0};
    size_t sizes[2]={0}, count=0;
    for (size_t offset=0;offset<IMAGE;) {
        uint64_t address=cpu->rdi+offset;
        size_t n=PAGE-(address & (PAGE-1));
        if (n>IMAGE-offset) n=IMAGE-offset;
        if (skr_x64_mmu_stage_ad(m,mmu,address,restore ? SKR_X64_MMU_READ :
                                 SKR_X64_MMU_WRITE,0,&walk,&data)) return PAGE_DENIED;
        const uint8_t *source;
        if (restore) {
            if (skr_machine_ram_span(m,walk.physical_address,n,SKR_MACHINE_READ,&source))
                return BACKING;
        } else {
            if (skr_machine_ram_write_span(m,walk.physical_address,n,&dest[count]))
                return BACKING;
            source=dest[count];
        }
        memcpy(image+offset,source,n);
        sizes[count++]=n;
        offset+=n;
    }
    Fx64State next=cpu->fx;
    if (!fx64_transfer(&next,0xffbf,image,IMAGE,0,restore)) return BAD_IMAGE;
    skr_x64_mmu_apply_ad(&fetch);
    skr_x64_mmu_apply_ad(&data);
    if (restore) cpu->fx=next;
    else {
        size_t offset=0;
        for (size_t i=0;i<count;i++) {
            memcpy(dest[i],image+offset,sizes[i]);
            offset+=sizes[i];
        }
    }
    cpu->regs.rip+=4;
    return DONE;
}

#endif
