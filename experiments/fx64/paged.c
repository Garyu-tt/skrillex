/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "paged_step.h"

static void entry(uint8_t *p, uint64_t value) {
    fx_put(p,4,(uint32_t)value);
    fx_put(p+4,4,(uint32_t)(value>>32));
}
int main(void) {
    uint8_t tables[4*PAGE]={0}, code[PAGE]={0x48,0x0f,0xae,7,0x48,0x0f,0xae,15};
    uint8_t pages[2][PAGE], expected[2][PAGE], original_tables[sizeof tables];
    memset(pages,0xa5,sizeof pages);
    memcpy(expected,pages,sizeof pages);
    SkrMachine m={0};
    const unsigned rw=SKR_MACHINE_READ|SKR_MACHINE_WRITE;
    assert(!skr_machine_map_ram(&m,0x1000,tables,sizeof tables,rw));
    assert(!skr_machine_map_ram(&m,0xa000,code,PAGE,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE));
    assert(!skr_machine_map_ram(&m,0xc000,pages[0],PAGE,rw));
    assert(!skr_machine_map_ram(&m,0xe000,pages[1],PAGE,rw));
    for (unsigned i=0;i<3;i++) entry(tables+PAGE*i,(i+2)*PAGE+3);
    uint8_t *pt=tables+3*PAGE;
    uint64_t nx=UINT64_C(1)<<63;
    entry(pt+5*8,0xa001);
    entry(pt+6*8,nx|0xc003);
    entry(pt+7*8,nx|0xe001);
    SkrX64MmuConfig mmu={.cr3=0x1000,.physical_address_bits=36,.write_protect=1,.nx_enabled=1};
    FxCpu cpu={.regs={.rip=0x5000},.rdi=0x6f00,.fx={.control=0x37f,.status=6<<11,
        .occupied=0xc0,.mxcsr=0x3f80,.ip=0x123456789abc,.dp=0x23456789abcd}};
    cpu.fx.physical[6][7]=cpu.fx.physical[7][7]=0x80;
    cpu.fx.physical[6][8]=0xff; cpu.fx.physical[6][9]=0x3f; cpu.fx.physical[7][9]=0xc0;
    for (unsigned i=0;i<256;i++) ((uint8_t*)cpu.fx.xmm)[i]=(uint8_t)i;
    uint8_t original_cpu[sizeof cpu];
    memcpy(original_cpu,&cpu,sizeof cpu);
    memcpy(original_tables,tables,sizeof tables);
    code[0]=0x40;
    assert(fx_step(&m,&mmu,&cpu)==FORM);
    code[0]=0x48;
    assert(fx_step(&m,&mmu,&cpu)==PAGE_DENIED);
    assert(!memcmp(original_cpu,&cpu,sizeof cpu) && !memcmp(pages,expected,sizeof pages));
    assert(!memcmp(tables,original_tables,sizeof tables));

    entry(pt+7*8,nx|0xe003);
    assert(fx64_transfer(&cpu.fx,0xffbf,(uint8_t*)&expected,sizeof expected,0xf00,0));
    assert(fx_step(&m,&mmu,&cpu)==DONE && cpu.regs.rip==0x5004);
    assert(!memcmp(pages,expected,sizeof pages));
    assert((pt[5*8]&0x60)==0x20 && (pt[6*8]&0x60)==0x60 && (pt[7*8]&0x60)==0x60);
    memset(&cpu.fx,0,sizeof cpu.fx);
    uint8_t restore_cpu[sizeof cpu];
    memcpy(restore_cpu,&cpu,sizeof cpu);
    entry(pt+7*8,0);
    memcpy(original_tables,tables,sizeof tables);
    assert(fx_step(&m,&mmu,&cpu)==PAGE_DENIED);
    assert(!memcmp(restore_cpu,&cpu,sizeof cpu) && !memcmp(pages,expected,sizeof pages));
    assert(!memcmp(tables,original_tables,sizeof tables));
    entry(pt+7*8,nx|0xe001); /* Restoration only needs read permission. */
    assert(fx_step(&m,&mmu,&cpu)==DONE && cpu.regs.rip==0x5008);
    assert(!memcmp(pages,expected,sizeof pages) && (pt[7*8]&0x63)==0x21);
    FxCpu first;
    memcpy(&first,original_cpu,sizeof first);
    assert(!memcmp(cpu.fx.xmm,first.fx.xmm,sizeof first.fx.xmm));
    assert(!memcmp(cpu.fx.physical,first.fx.physical,sizeof first.fx.physical));
    assert(cpu.fx.control==first.fx.control && cpu.fx.status==first.fx.status &&
           cpu.fx.occupied==first.fx.occupied && cpu.fx.mxcsr==first.fx.mxcsr &&
           cpu.fx.ip==first.fx.ip && cpu.fx.dp==first.fx.dp);
    puts("PASS: REX.W [RDI], split FX64 save/restore, second-page write rejection");
}
