/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Single-vCPU fixture. Prepared CPL0 selectors, disjoint code/table/data pages. */
#include "paged_step.h"
#include "xm_step.h"
#include "../mce/bank_step.h"

typedef struct { int fx_rdi, divss_zero, bank0; } Capabilities;
typedef struct {
    FxCpu core;
    Bank bank;
    Capabilities caps;
} Guest;

enum Transition { STOPPED, RETIRED, XM_ENTRY, MC_ENTRY, SHUTDOWN };
static enum Transition advance(Guest *g,const SkrMachine *m,const SkrX64MmuConfig *mmu,
                               const SkrX64InterruptConfig *idt,int machine_check) {
    SkrX64InterruptResult detail;
    if (machine_check) {
        if (!g->caps.bank0) return STOPPED;
        enum McOutcome out=internal_mc(&g->bank,1,m,mmu,idt,&g->core.regs,&detail);
        if (out==SHUTDOWN_REQUIRED) return SHUTDOWN;
        return out==FRAME_READY ? MC_ENTRY : STOPPED;
    }
    if (g->caps.fx_rdi) {
        enum Result out=fx_step(m,mmu,&g->core);
        if (out==DONE) return RETIRED;
        if (out!=FORM) return STOPPED;
    }
    if (g->caps.divss_zero && divss(m,mmu,idt,1,&g->core.regs,&g->core.fx,&detail)==ENTERED)
        return XM_ENTRY;
    return STOPPED;
}
static void put(uint8_t *p,uint64_t v) {
    fx_put(p,4,(uint32_t)v);
    fx_put(p+4,4,v>>32);
}
static void frame(const uint8_t *p,uint64_t rip,uint64_t flags,uint64_t rsp) {
    uint8_t expected[40];
    uint64_t words[]={rip,24,flags,rsp,16};
    for(unsigned i=0;i<5;i++) put(expected+8*i,words[i]);
    assert(!memcmp(expected,p,40));
}
int main(void) {
    uint8_t tables[4*PAGE]={0},data[PAGE]={0},stack[PAGE]={0};
    uint8_t code[PAGE]={0x48,15,0xae,7,0x48,15,0xae,15,0xf3,15,0x5e,0xc1};
    SkrMachine m={0};
    unsigned rw=SKR_MACHINE_READ|SKR_MACHINE_WRITE;
    assert(!skr_machine_map_ram(&m,0x1000,tables,sizeof tables,rw));
    assert(!skr_machine_map_ram(&m,0x5000,code,PAGE,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE));
    assert(!skr_machine_map_ram(&m,0x6000,data,PAGE,rw));
    assert(!skr_machine_map_ram(&m,0x7000,stack,PAGE,rw));
    for(unsigned i=0;i<3;i++) put(tables+i*PAGE,(i+2)*PAGE+3);
    uint8_t *pt=tables+3*PAGE;
    put(pt+5*8,0x5001);
    put(pt+6*8,(UINT64_C(1)<<63)|0x6003);
    put(pt+7*8,(UINT64_C(1)<<63)|0x7003);
    for(unsigned vector=18;vector<=19;vector++) {
        uint8_t *gate=code+0x100+16*vector;
        fx_put(gate,2,vector==19 ? 0x5080 : 0x5090);
        gate[2]=24; gate[5]=0x8e;
    }
    SkrX64MmuConfig mmu={.cr3=0x1000,.physical_address_bits=36,.nx_enabled=1,.write_protect=1};
    SkrX64InterruptConfig idt={.cs=24,.ss=16,.idtr_base=0x5100,.limit=20*16-1};
    Guest g={.core={.regs={.rip=0x5000,.rsp=0x8000,.cs=24,.ss=16,.rflags=0x202},
                    .rdi=0x6000},.caps={1,1,1}};
    g.core.fx.mxcsr=0x1d80;
    g.core.fx.control=0x37f;
    for(unsigned i=0;i<256;i++) ((uint8_t*)g.core.fx.xmm)[i]=(uint8_t)i;
    fx_put(g.core.fx.xmm[0],4,0x40800000);
    fx_put(g.core.fx.xmm[1],4,0);
    uint8_t lanes[16][16];
    memcpy(lanes,g.core.fx.xmm,sizeof lanes);
    assert(advance(&g,&m,&mmu,&idt,0)==RETIRED && g.core.regs.rip==0x5004);
    memset(&g.core.fx,0,sizeof g.core.fx); /* Poison only the live FX state for restore. */
    assert(advance(&g,&m,&mmu,&idt,0)==RETIRED && g.core.regs.rip==0x5008);
    assert(!memcmp(lanes,g.core.fx.xmm,sizeof lanes) && g.core.fx.mxcsr==0x1d80);
    assert(advance(&g,&m,&mmu,&idt,0)==XM_ENTRY && g.core.regs.rip==0x5080);
    assert(g.core.fx.mxcsr==0x1d84 && !memcmp(lanes,g.core.fx.xmm,sizeof lanes));
    frame(stack+0xfd8,0x5008,0x10202,0x8000);
    assert(advance(&g,&m,&mmu,&idt,1)==MC_ENTRY && g.core.regs.rip==0x5090);
    assert(g.core.regs.rsp==0x7fa8 && g.bank.mcg_status==5 && g.bank.mc0_status==BANK_EVENT);
    frame(stack+0xfa8,0x5080,2,0x7fd8);
    frame(stack+0xfd8,0x5008,0x10202,0x8000);
    assert(advance(&g,&m,&mmu,&idt,1)==SHUTDOWN);
    puts("PASS: FX save/restore -> DIVSS #XM -> bank-0 #MC -> nested shutdown");
}
