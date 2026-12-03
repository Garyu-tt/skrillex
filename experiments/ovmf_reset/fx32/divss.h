/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESET_DIVSS_H
#define SKR_RESET_DIVSS_H
#include "gp32.h"
#include "divss_operands.h"

/* Flat protected32 register form. Exact normal / signed power-of-two with
 * normal result, or normal / signed zero. Other arithmetic stops. */
static inline enum Gp32Result divss_step(Gp32Cpu *s,const SkrMachine *bus) {
    Fx32Cpu *cpu=&s->cpu;
    const uint8_t *op;
    if (!(cpu->cr0&1) || (cpu->cr0&0x8000000cu) || !(cpu->cr4&0x200) ||
        !(cpu->leaf1_edx&(1u<<25)) || (s->flags&(1u<<17)) || (s->cs&3) ||
        cpu->eip>UINT32_MAX-3 || skr_machine_ram_span(bus,cpu->eip,4,SKR_MACHINE_EXECUTE,&op))
        return GP32_STOPPED;
    if (memcmp(op,"\xf3\x0f\x5e",3) || (op[3]&0xc0)!=0xc0) return GP32_STOPPED;
    Fx32Lanes *lanes=&cpu->fx.lanes;
    uint8_t *dst=lanes->xmm[(op[3]>>3)&7];
    uint32_t a=fx_field(dst,4), b=fx_field(lanes->xmm[op[3]&7],4);
    int ea=(a>>23)&255, eb=(b>>23)&255;
    if (!divss_profile_operands(a,b)) return GP32_STOPPED;
    uint32_t result=(a^b)&0x80000000u;
    if (eb==0) {
        if ((lanes->mxcsr&(1u<<9)) || !(cpu->cr4&0x400)) return GP32_STOPPED;
        enum Gp32Result entry=gp32_enter(s,bus,19);
        if (entry==GP32_ENTERED) lanes->mxcsr|=4;
        return entry;
    } else {
        int exponent=ea-eb+127;
        if (exponent<1 || exponent>254) return GP32_STOPPED;
        result|=((uint32_t)exponent<<23)|(a&0x7fffff);
    }
    fx_put(dst,4,result);
    cpu->eip+=4;
    return GP32_RETIRED;
}
#endif
