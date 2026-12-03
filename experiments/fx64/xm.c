/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Dedicated CPL0, no-IST, same-ring experiment with disjoint backing. */
#include "image.h"
#include "../ovmf_reset/fx32/divss_operands.h"
#include "x64_mmu_internal.h"
#include "skrillex/x64_interrupt.h"
#include <assert.h>
#include <stdio.h>

enum Outcome { UNSUPPORTED, INVALID_FRAME, ENTERED };
static enum Outcome divss(const SkrMachine *m,const SkrX64MmuConfig *paging,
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

static void put64(uint8_t *p,uint64_t v) {
    fx_put(p,4,(uint32_t)v);
    fx_put(p+4,4,v>>32);
}
static void check(int enabled,int deny) {
    enum { PAGE=4096 };
    uint8_t tables[4*PAGE]={0}, rom[PAGE]={0xf3,0x0f,0x5e,0xc1}, stack[2*PAGE];
    uint8_t before_tables[sizeof tables],expected[sizeof stack];
    memset(stack,0xa5,sizeof stack);
    memcpy(expected,stack,sizeof stack);
    const unsigned rw=SKR_MACHINE_READ|SKR_MACHINE_WRITE;
    SkrMachine m={0};
    assert(!skr_machine_map_ram(&m,0x1000,tables,sizeof tables,rw));
    assert(!skr_machine_map_ram(&m,0x7000,stack,sizeof stack,rw));
    assert(!skr_machine_map_ram(&m,0xf0000,rom,PAGE,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE));
    for(unsigned i=0;i<3;i++) put64(tables+i*PAGE,(i+2)*PAGE+3);
    uint8_t *pt=tables+3*PAGE;
    uint64_t nx=UINT64_C(1)<<63;
    put64(pt+7*8,nx|0x7003);
    put64(pt+8*8,nx|(deny?0x8001:0x8003));
    put64(pt+0xf0*8,0xf0001);
    uint8_t *descriptor=rom+0x100+19*16;
    fx_put(descriptor,2,0x80);
    descriptor[2]=24;
    descriptor[5]=0x8e;
    descriptor[6]=0xf;
    rom[0x80]=0xf4;
    const SkrX64MmuConfig paging={.cr3=0x1000,.physical_address_bits=36,
        .nx_enabled=1,.write_protect=1};
    const SkrX64InterruptConfig gate={.cs=24,.ss=16,.idtr_base=0xf0100,.limit=20*16-1};
    SkrX64InterruptState cpu={.rip=0xf0000,.rsp=0x8010,.rflags=0x202,.cs=24,.ss=16};
    uint8_t before_cpu[sizeof cpu];
    memcpy(before_cpu,&cpu,sizeof cpu);
    Fx64State fx={.mxcsr=0x1d80};
    memset(fx.xmm,0x77,sizeof fx.xmm);
    fx_put(fx.xmm[0],4,0x40800000);
    fx_put(fx.xmm[1],4,0);
    Fx64State wanted;
    memcpy(&wanted,&fx,sizeof fx);
    memcpy(before_tables,tables,sizeof tables);
    SkrX64InterruptResult detail;
    enum Outcome out=divss(&m,&paging,&gate,enabled,&cpu,&fx,&detail);
    if(enabled && !deny) {
        assert(out==ENTERED && cpu.rip==0xf0080 && cpu.rsp==0x7fe8);
        assert(cpu.rflags==2 && cpu.cs==24 && cpu.ss==16);
        const uint64_t words[]={0xf0000,24,0x10202,0x8010,16};
        for(unsigned i=0;i<5;i++) put64(expected+0xfe8+i*8,words[i]);
        wanted.mxcsr=0x1d84;
    } else {
        assert(out==(enabled?INVALID_FRAME:UNSUPPORTED));
        if(enabled) assert(detail.linear_address==0x8000 && detail.mmu_status==SKR_X64_MMU_PAGE_FAULT);
        assert(!memcmp(before_cpu,&cpu,sizeof cpu));
        assert(!memcmp(before_tables,tables,sizeof tables));
    }
    assert(!memcmp(&wanted,&fx,sizeof fx) && !memcmp(expected,stack,sizeof stack));
}
int main(void) {
    check(1,0); check(1,1); check(0,0);
    puts("PASS: DIVSS #XM frame, rejected second stack page, disabled profile");
}
