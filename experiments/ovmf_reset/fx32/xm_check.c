/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "divss.h"
#include <assert.h>
int main(void) {
    uint8_t code[]={0xf3,0x0f,0x5e,0xc1,0xf3,0x0f,0x5e,0xc1};
    uint8_t table[160]={0}, stack[16], before_stack[16];
    uint8_t gdt[16]={0,0,0,0,0,0,0,0,255,255,0,0,0,0x9b,0xcf,0};
    uint8_t *gate=table+19*8;
    fx_put(gate,2,0x1000); gate[2]=8; gate[5]=0x8e;
    SkrMachine bus={0};
    assert(!skr_machine_map_ram(&bus,0x1000,code,sizeof code,SKR_MACHINE_EXECUTE));
    assert(!skr_machine_map_ram(&bus,0x2000,table,sizeof table,SKR_MACHINE_READ));
    assert(!skr_machine_map_ram(&bus,0x3000,gdt,sizeof gdt,SKR_MACHINE_READ));
    assert(!skr_machine_map_ram(&bus,0x7ff0,stack,sizeof stack,SKR_MACHINE_WRITE));
    Gp32Cpu s={.cpu={.eip=0x1000,.cr0=1,.cr4=0x200,.leaf1_edx=1u<<25},
               .esp=0x8000,.flags=0x46,.cs=8,.idt=0x2000,.idt_limit=159,.gdt=0x3000,.gdt_limit=15};
    Fx32Lanes *lanes=&s.cpu.fx.lanes;
    lanes->mxcsr=0x1d80;
    memset(lanes->xmm[0],0xa5,16);
    fx_put(lanes->xmm[0],4,0x41000000); fx_put(lanes->xmm[1],4,0x40000000);
    assert(divss_step(&s,&bus)==GP32_RETIRED && s.cpu.eip==0x1004);
    assert(fx_field(lanes->xmm[0],4)==0x40800000 && lanes->mxcsr==0x1d80);
    for (unsigned i=4;i<16;i++) assert(lanes->xmm[0][i]==0xa5);
    fx_put(lanes->xmm[1],4,0);
    memset(stack,0x5a,sizeof stack);
    memcpy(before_stack,stack,sizeof stack);
    Gp32Cpu before=s;
    assert(divss_step(&s,&bus)==GP32_STOPPED && !memcmp(&s,&before,sizeof s));
    assert(!memcmp(stack,before_stack,sizeof stack));
    s.cpu.cr4|=0x400;
    assert(divss_step(&s,&bus)==GP32_ENTERED && s.cpu.eip==0x1000 && s.esp==0x7ff4);
    assert(lanes->mxcsr==0x1d84 && !memcmp(lanes->xmm,before.cpu.fx.lanes.xmm,sizeof lanes->xmm));
    assert(fx_field(stack,4)==0x5a5a5a5a && fx_field(stack+4,4)==0x1004 &&
           fx_field(stack+8,4)==8 && fx_field(stack+12,4)==0x10046);
}
