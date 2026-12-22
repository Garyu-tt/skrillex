/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_now_supported.h"
#include "x64_system_sse_move_regression.c"
#undef main
#include "fixtures/p1_ubuntu_pminub.h"
static const uint8_t stock_pminub[]={0x66,0x0f,0xda,0x40,0x50};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#ifndef SKR_PMINUB_BEFORE
static void min_unchanged(const SkrX64SystemState *s,const SkrX64SystemState *before,unsigned dest) {
    unchanged(s,before);
    for(unsigned r=0;r<16;++r)if(r!=dest)assert(!memcmp(s->fx.xmm[r],before->fx.xmm[r],16));
}
#endif
static void verify_stock_block(SkrX64RunMode mode) {
    assert(!memcmp(stock_pminub,stock_pminub_block+5,sizeof stock_pminub));
    for(unsigned zero=0;zero<=64;++zero) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA-0x40;
        memset(s.fx.xmm[3],0,16);memset(f.data,0xf1,64);if(zero<64)f.data[zero]=0;
        const SkrX64SystemState before=s;SkrX64RunResult r;SkrX64SystemConfig c=config(&f,0);
        memcpy(f.code+WITNESS_PC-CODE_VA,stock_pminub_block,sizeof stock_pminub_block);
        const SkrX64RunStatus status=skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,6,mode,&r);
#ifdef SKR_PMINUB_BEFORE
        assert(status==SKR_X64_RUN_UNSUPPORTED_GUEST && r.instructions==1 && s.rip==before.rip+5);
        /* The unsupported decoder did not calculate its operand. memory_address
         * still names the immediately preceding successful MOVDQA, not PMINUB. */
        assert(r.memory_address==DATA_VA && r.memory_width==16);
        assert(s.registers[2]==before.registers[2]);
#else
        assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==6);
        assert(s.rip==before.rip+sizeof stock_pminub_block);
        assert(s.registers[2]==(zero<64?(UINT64_C(1)<<(zero%16)):0));
        assert(s.rflags==before.rflags && s.defined_flags==before.defined_flags);
        for(unsigned i=0;i<16;++i)assert(s.fx.xmm[0][i]==(zero<64&&i==zero%16?0xff:0));
        for(unsigned i=0;i<16;++i)if(i!=2)assert(s.registers[i]==before.registers[i]);
#endif
        for(unsigned i=0;i<64;++i)assert(f.data[i]==(i==zero?0:0xf1));
        assert(!f.mmio_calls && !r.mmio_accesses);
    }
}
#ifndef SKR_PMINUB_BEFORE
static void verify_pminub_registers(SkrX64RunMode mode) {
    for(unsigned dst=0;dst<16;++dst)for(unsigned src=0;src<16;++src)for(unsigned w=0;w<2;++w) {
        Fixture f;init(&f);SkrX64SystemState s=initial();
        for(unsigned i=0;i<16;++i) {s.fx.xmm[dst][i]=(uint8_t)(i*17u+129u);s.fx.xmm[src][i]=(uint8_t)(255u-i*19u);}
        const SkrX64SystemState before=s;uint8_t code[]={0x66,(uint8_t)(0x40|(w<<3)|((dst>>3)<<2)|(src>>3)),0x0f,0xda,(uint8_t)(0xc0|((dst&7)<<3)|(src&7))};
        SkrX64RunResult r;assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && s.rip==before.rip+sizeof code);
        min_unchanged(&s,&before,dst);
        for(unsigned i=0;i<16;++i)assert(s.fx.xmm[dst][i]==(before.fx.xmm[dst][i]<before.fx.xmm[src][i]?before.fx.xmm[dst][i]:before.fx.xmm[src][i]));
    }
}
static void verify_pminub_memory(SkrX64RunMode mode) {
    /* Every unsigned byte-pair appears, packed into 4096 vectors. */
    for(unsigned a=0;a<256;++a)for(unsigned chunk=0;chunk<16;++chunk) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA-0x50;
        memset(s.fx.xmm[0],(int)a,16);for(unsigned i=0;i<16;++i)f.data[i]=(uint8_t)(chunk*16+i);
        const SkrX64SystemState before=s;uint8_t old[16];memcpy(old,f.data,16);SkrX64RunResult r;
        assert(run(&f,&s,stock_pminub,sizeof stock_pminub,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && r.memory_address==DATA_VA && r.memory_width==16);
        min_unchanged(&s,&before,0);for(unsigned i=0;i<16;++i)assert(s.fx.xmm[0][i]==(a<old[i]?a:old[i]));
        assert(!memcmp(old,f.data,16) && (leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);
    }
    for(unsigned w=0;w<2;++w)for(unsigned rip=0;rip<2;++rip) {
        Fixture f;init(&f);SkrX64SystemState s=initial();
        uint8_t sib[]={0x66,(uint8_t)(0x47|(w<<3)),0x0f,0xda,0x4c,0xa5,0x20}; /* xmm9,[r13+r12*4+32] */
        uint8_t relative[]={0x66,(uint8_t)(0x44|(w<<3)),0x0f,0xda,0x0d,0,0,0,0};
        const uint64_t address=DATA_VA+PAGE-16;s.registers[12]=16;s.registers[13]=address-0x60;
        const uint32_t disp=(uint32_t)(address-WITNESS_PC-sizeof relative);
        for(unsigned i=0;i<4;++i)relative[5+i]=(uint8_t)(disp>>(8u*i));
        for(unsigned i=0;i<16;++i)f.data[PAGE-16+i]=(uint8_t)(255-i);
        const SkrX64SystemState before=s;SkrX64RunResult r;const uint8_t *code=rip?relative:sib;size_t n=rip?sizeof relative:sizeof sib;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.memory_address==address && r.memory_width==16 && r.instructions==1);min_unchanged(&s,&before,9);
        for(unsigned i=0;i<16;++i)assert(s.fx.xmm[9][i]==(before.fx.xmm[9][i]<f.data[PAGE-16+i]?before.fx.xmm[9][i]:f.data[PAGE-16+i]));
    }
}
static void verify_pminub_faults(SkrX64RunMode mode) {
    for(unsigned bits=1;bits<8;++bits)for(unsigned memory=0;memory<2;++memory) {
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA-0x50+1;
        if(bits&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(bits&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(bits&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        const SkrX64SystemState before=s;SkrX64RunResult r;const uint8_t reg[]={0x66,0x0f,0xda,0xc1};
        assert(run(&f,&s,memory?stock_pminub:reg,memory?sizeof stock_pminub:sizeof reg,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1 && r.instructions==1 && r.interrupt_vector==((bits&(1|4))?6u:7u));
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx) && !memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(!f.mmio_calls && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        const size_t at=PAGE-16-5*8;assert(get64(f.stack+at)==before.rip);
        assert(get64(f.stack+at+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
    }
    for(unsigned offset=1;offset<16;++offset)for(unsigned missing=0;missing<2;++missing) {
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();
        s.registers[0]=DATA_VA+PAGE-offset-0x50;if(missing)pte(&f,DATA_VA+PAGE,0);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,stock_pminub,sizeof stock_pminub,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1 && r.instructions==1 && r.interrupt_vector==13);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx) && !memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
        const size_t at=PAGE-16-6*8;assert(!get64(f.stack+at) && get64(f.stack+at+8)==before.rip);
    }
    for(unsigned fault=0;fault<4;++fault) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA+PAGE-0x50;
        if(fault==0)pte(&f,DATA_VA+PAGE,0);
        if(fault==1)pte(&f,DATA_VA+PAGE,(DATA_PA+PAGE)|PTE_P|PTE_NX);
        if(fault==2)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_U|PTE_NX);
        if(fault==3)s.registers[0]=UINT64_C(0x0000800000000000)-0x50;
        const SkrX64SystemState before=s;uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);SkrX64RunResult r;
        const SkrX64RunStatus status=run(&f,&s,stock_pminub,sizeof stock_pminub,0,mode,&r);
        assert(status!=SKR_X64_RUN_BUDGET_EXHAUSTED && !r.instructions && s.rip==before.rip);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx) && !memcmp(old,f.data,sizeof old));
        assert(!f.mmio_calls && !r.mmio_accesses && !(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
        if(fault<2)assert(r.interrupt_vector==14 && s.cr2==DATA_VA+PAGE);
    }
    /* An aligned m128 ends on the page boundary: absence of the next page is irrelevant. */
    Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=DATA_VA+PAGE-16-0x50;
    pte(&f,DATA_VA+PAGE,0);SkrX64RunResult r;
    assert(run(&f,&s,stock_pminub,sizeof stock_pminub,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==1);
}
static void verify_pminub_boundaries(SkrX64RunMode mode) {
    for(size_t n=1;n<sizeof stock_pminub;++n) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-n;
        const SkrX64SystemState before=s;pte(&f,CODE_VA+PAGE,0);SkrX64RunResult r;
        assert(skr_x64_decode_system(stock_pminub,n,s.rip).incomplete);
        assert(run(&f,&s,stock_pminub,n,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!r.instructions && s.rip==before.rip);unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));
    }
    /* The shared SSE2 path now implements FS addressing and precise LOCK #UD. */
    for(unsigned controls=0;controls<8;++controls){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.x87.status=0x8081;
        if(controls&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(controls&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(controls&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        const uint8_t locked[]={0xf0,0x66,0x0f,0xda,0xc1};const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,locked,sizeof locked,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector==6&&!r.exception_entries&&!r.instructions&&s.rip==before.rip&&s.cr2==before.cr2);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!f.mmio_calls);
    }
    {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[0]=0;s.segment_bases.fs=DATA_VA;
        const uint8_t segmented[]={0x66,0x64,0x0f,0xda,0x00};const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,segmented,sizeof segmented,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1&&s.rip==before.rip+sizeof segmented&&r.memory_address==DATA_VA&&r.memory_width==16);
        for(unsigned i=0;i<16;++i)assert(s.fx.xmm[0][i]==(before.fx.xmm[0][i]<f.data[i]?before.fx.xmm[0][i]:f.data[i]));
        min_unchanged(&s,&before,0);assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);
    }
    const uint8_t unsupported[][6]={{0x0f,0xda,0xc1},{0xf3,0x0f,0xda,0xc1},
        {0xc5,0xf9,0xda,0xc1},{0x62,0xf1,0x7d,0x08,0xda,0xc1}};
    const size_t n[]={3,4,4,6};
    for(unsigned i=0;i<sizeof n/sizeof n[0];++i)if(!now_supported(unsupported[i],n[i]))assert(skr_x64_decode_system(unsupported[i],n[i],WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    Fixture f;init(&f);assert(!(skr_x64_cpuid(&f.paging,1,0).edx&((1u<<25)|(1u<<26))));
}
#endif
static void verify_pminub_all(SkrX64RunMode mode) {
    verify_stock_block(mode);
#ifndef SKR_PMINUB_BEFORE
    verify_pminub_registers(mode);verify_pminub_memory(mode);verify_pminub_faults(mode);verify_pminub_boundaries(mode);
#endif
}
#endif
int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    verify_pminub_all(SKR_X64_RUN_REFERENCE);
#ifdef SKR_PMINUB_BEFORE
    puts("Before PMINUB: original28-byte ld.so block stops after MOVDQA; stale memory field reproduced (65 inputs) PASS");
#else
    puts("PMINUB: original loader block65 inputs,65536 unsigned lane pairs,512 register/REX aliases, memory/fault boundaries PASS (USIR)");
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_pminub_all(SKR_X64_RUN_NATIVE);
        puts("PMINUB: identical stock block and instruction fixtures PASS (native AArch64)");
    }
#endif
#else
    assert(skr_x64_decode_system(stock_pminub,sizeof stock_pminub,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    SkrX64RunResult r;assert(skr_x64_run_code(stock_pminub,sizeof stock_pminub,WITNESS_PC,WITNESS_PC,1,
        SKR_X64_RUN_REFERENCE,&r)==SKR_X64_RUN_UNSUPPORTED_GUEST && !r.instructions);
    puts("Default profile: diagnostic PMINUB remains unavailable PASS");
#endif
    return 0;
}
