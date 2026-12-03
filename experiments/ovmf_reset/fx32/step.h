/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_EXPERIMENT_FX32_STEP_H
#define SKR_EXPERIMENT_FX32_STEP_H
#include "x87.h"
#include "skrillex/machine.h"

/* Fixed legacy 32-bit flat CS/DS, CPL0, paging off. These statuses describe
 * a stopped instruction; interrupt delivery is outside this experiment. */
enum FxStop { FX_DONE, FX_FORM, FX_PROFILE, FX_UD, FX_NM, FX_GP, FX_MEMORY };
typedef struct {
    uint32_t eip, cr0, cr4, leaf1_edx, mxcsr_mask;
    Fx32State fx;
} Fx32Cpu;

static inline enum FxStop fx32_step(Fx32Cpu *cpu, const SkrMachine *bus) {
    const uint8_t *code;
    if (!(cpu->cr0&1) || (cpu->cr0&(1u<<31))) return FX_PROFILE;
    if (cpu->eip>UINT32_MAX-6 ||
        skr_machine_ram_span(bus,cpu->eip,7,SKR_MACHINE_EXECUTE,&code)) return FX_MEMORY;
    /* 0F AE /0 or /1, Mod=00, r/m=101: DS:[disp32]. */
    if (code[0]!=0x0f || code[1]!=0xae || (code[2]!=5 && code[2]!=13)) return FX_FORM;
    if (!(cpu->leaf1_edx&(1u<<24))) return FX_UD;
    if (cpu->cr0&0xc) return FX_NM;
    if (!(cpu->cr4&(1u<<9)) || !(cpu->leaf1_edx&(1u<<25))) return FX_PROFILE;
    uint32_t addr=fx_field(code+3,4);
    if (addr&15) return FX_GP;
    if (addr>UINT32_MAX-(FX32_BYTES-1)) return FX_MEMORY;
    if (code[2]==13) {
        const uint8_t *input;
        uint8_t image[FX32_BYTES];
        if (skr_machine_ram_span(bus,addr,sizeof image,SKR_MACHINE_READ,&input)) return FX_MEMORY;
        memcpy(image,input,sizeof image);
        if (!fx32_transfer(&cpu->fx,cpu->mxcsr_mask,image,sizeof image,0,1)) return FX_GP;
    } else {
        uint8_t *output;
        if (skr_machine_ram_write_span(bus,addr,FX32_BYTES,&output)) return FX_MEMORY;
        if (!fx32_transfer(&cpu->fx,cpu->mxcsr_mask,output,FX32_BYTES,0,0)) return FX_PROFILE;
    }
    cpu->eip+=7;
    return FX_DONE;
}
#endif
