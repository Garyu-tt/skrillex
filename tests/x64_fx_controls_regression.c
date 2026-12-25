/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the production-paged user/kernel fixture and exception gates. */
#define main related_sse_fixture_main
#include "x64_now_supported.h"
#include "x64_system_sse_move_regression.c"
#undef main

static const uint8_t fx_legacy[] = {0x0f,0xae,0x0a};
static const uint8_t mx_load[] = {0x0f,0xae,0x12};
static const uint8_t mx_store[] = {0x0f,0xae,0x1a};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static uint32_t fx_get(const uint8_t *p, unsigned n) {
    uint32_t value=0; for(unsigned i=0;i<n;++i)value|=(uint32_t)p[i]<<(8u*i); return value;
}
static void fx_put(uint8_t *p, uint32_t value, unsigned n) {
    for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(value>>(8u*i));
}
static void fx_image(uint8_t p[512], unsigned variant) {
    for(unsigned i=0;i<512;++i)p[i]=(uint8_t)(i*13u+variant);
    fx_put(p,0x037f,2);fx_put(p+2,(variant&7u)<<11,2);p[4]=(uint8_t)variant;
    fx_put(p+6,0xe321,2);fx_put(p+8,0xdeadbeef,4);fx_put(p+12,0x1234,2);
    fx_put(p+16,0xabcd1234,4);fx_put(p+20,0x5678,2);
    fx_put(p+24,0x5f80,4);fx_put(p+28,UINT32_MAX,4); /* Untrusted image mask is ignored. */
    const uint8_t raw[8][10]={
        {0,0,0,0,0,0,0,0x80,0xff,0x3f}, /* normal */
        {0}, {0,0,0,0,0,0,0,0,0,0x80}, /* signed zeros */
        {1}, /* subnormal */
        {1,0,0,0,0,0,0,0,0xff,0x3f}, /* unnormal */
        {0,0,0,0,0,0,0,0x80,0xff,0x7f}, /* infinity */
        {1,0,0,0,0,0,0,0xc0,0xff,0x7f}, /* NaN */
        {0,0,0,0,0,0,0,0x80,0,0} /* pseudo-denormal */
    };
    for(unsigned i=0;i<8;++i)memcpy(p+32+16*i,raw[i],10);
}
static void fx_unchanged(const SkrX64SystemState *s,const SkrX64SystemState *before) {
    unchanged(s,before);assert(!memcmp(&s->fx,&before->fx,sizeof s->fx));
}
static void fx_check_restore(const SkrX64SystemState *s,const SkrX64SystemState *before,
                             const uint8_t image[512],int wide) {
    assert(!memcmp(s->registers,before->registers,sizeof s->registers));
    assert(s->rflags==before->rflags && s->defined_flags==before->defined_flags);
    const uint16_t cw=(uint16_t)((fx_get(image,2)&0x1f3f)|0x40);
    uint16_t sw=(uint16_t)(fx_get(image+2,2)&~0x8080u);
    if(sw&~cw&0x3f)sw|=0x8080;
    assert(s->x87.control==cw && s->x87.status==sw);
    assert(s->x87.ip_offset==fx_get(image+8,4) && s->x87.operand_offset==fx_get(image+16,4));
    assert(s->x87.ip_selector_opcode==((fx_get(image+6,2)&0x7ff)<<16 | (wide?0:fx_get(image+12,2))));
    assert(s->x87.operand_selector==(wide?0:fx_get(image+20,2)));
    assert(s->fx.ip_high==(wide?fx_get(image+12,4):0));
    assert(s->fx.operand_high==(wide?fx_get(image+20,4):0));
    assert(s->fx.mxcsr==fx_get(image+24,4) && !memcmp(s->fx.xmm,image+160,256));
    uint16_t tag=0;const unsigned top=(sw>>11)&7u;
    const unsigned logical_tags[]={0,1,1,2,2,2,2,2};
    for(unsigned i=0;i<8;++i) {
        unsigned slot=(top+i)&7u;
        assert(!memcmp(s->x87.physical_registers[slot],image+32+16*i,10));
        tag|=(uint16_t)(((image[4]&(1u<<slot))?logical_tags[i]:3u)<<(slot*2u));
    }
    assert(s->x87.tag==tag && s->x87.initialized && s->fx.initialized);
}
static void verify_fx_restores(SkrX64RunMode mode) {
    const uint16_t controls[]={0,0xffff,0x037f,0x1234,0x1f3f};
    const uint16_t status[]={0,0x8080,0x2881,0x2801,0x007f,0xffff,0x0020,0x3840};
    for(unsigned prefix=0;prefix<=16;++prefix)
    for(unsigned cw=0;cw<sizeof controls/sizeof controls[0];++cw)
    for(unsigned sw=0;sw<sizeof status/sizeof status[0];++sw) {
        Fixture f;init(&f);SkrX64SystemState s=initial();
        uint8_t code[4]={0},image[512];size_t n=0;
        const unsigned rex=prefix?0x3f+prefix:0;
        if(rex)code[n++]=(uint8_t)rex;
        code[n++]=0x0f;code[n++]=0xae;code[n++]=0x0a;
        s.registers[(rex&1u)?10:2]=DATA_VA+0x100;
        fx_image(image,sw*31u+cw);fx_put(image,controls[cw],2);fx_put(image+2,status[sw],2);
        memcpy(f.data+0x100,image,512);const SkrX64SystemState before=s;
        uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && s.rip==before.rip+n && r.memory_address==DATA_VA+0x100);
        fx_check_restore(&s,&before,image,(rex&8u)!=0);
        assert(!memcmp(old,f.data,sizeof old) && (leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);
        assert(!f.mmio_calls && !r.mmio_accesses);
    }
    /* All abridged FTW masks and TOP positions, including opaque 80-bit payloads. */
    for(unsigned top=0;top<8;++top)for(unsigned ftw=0;ftw<256;++ftw) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+0x100;
        uint8_t image[512];fx_image(image,ftw);fx_put(image+2,top<<11,2);
        memcpy(f.data+0x100,image,512);const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,fx_legacy,sizeof fx_legacy,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        fx_check_restore(&s,&before,image,0);
    }
}
static void verify_mxcsr_values(SkrX64RunMode mode) {
    /* Every supported individual bit, all rounding modes, flags+unmasked exceptions,
     * and high reserved bits. The image's MXCSR_MASK never expands this CPU mask. */
    uint32_t values[42]={0,0x1f80,0xffbf,0x3f,0x5f80,0x7f80,0x1f01,0x20000,0xffff,0x9fc0};
    for(unsigned b=0;b<32;++b)values[10+b]=UINT32_C(1)<<b;
    for(unsigned prefix=0;prefix<=16;++prefix)for(unsigned vi=0;vi<42;++vi) {
        Fixture f;init(&f);SkrX64SystemState s=initial();const unsigned rex=prefix?0x3f+prefix:0;
        uint8_t code[4];size_t n=0;if(rex)code[n++]=(uint8_t)rex;
        code[n++]=0x0f;code[n++]=0xae;code[n++]=0x12;
        const size_t at=0x101+(vi&3u);s.registers[(rex&1u)?10:2]=DATA_VA+at;
        fx_put(f.data+at,values[vi],4);const SkrX64SystemState before=s;
        uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);SkrX64RunResult r;
        const SkrX64RunStatus result=run(&f,&s,code,n,0,mode,&r);
        if(values[vi]&~UINT32_C(0xffff)) {
            assert(result==SKR_X64_RUN_INTERRUPT_FAULT && !r.instructions && r.interrupt_vector==13);
            assert(s.rip==before.rip && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));fx_unchanged(&s,&before);
        } else {
            assert(result==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==1 && s.rip==before.rip+n);
            assert(s.fx.mxcsr==values[vi]);SkrX64SystemState expected=before;expected.fx.mxcsr=values[vi];
            fx_unchanged(&s,&expected);assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);
        }
        assert(!memcmp(old,f.data,sizeof old) && !f.mmio_calls);
        /* Store has the same m32 width under every REX.W/R/X/B prefix. */
        init(&f);s=before;s.fx.mxcsr=values[vi];const SkrX64SystemState store_before=s;
        code[n-1]=0x1a;memcpy(old,f.data,sizeof old);fx_put(old+at,values[vi]&0xffff,4);
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && r.memory_width==4 && s.rip==before.rip+n);
        fx_unchanged(&s,&store_before);assert(!memcmp(old,f.data,sizeof old));
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(PTE_A|PTE_D) && !f.mmio_calls);
    }
}
static void verify_fx_addresses(SkrX64RunMode mode) {
    const uint8_t forms[][9]={
        {0x0f,0xae,0x0d,0,0,0,0}, /* legacy RIP relative */
        {0x47,0x0f,0xae,0x4c,0xa5,0x20}, /* [r13+r12*4+32], REX.R ignored */
        {0x4f,0x0f,0xae,0x54,0xa5,0x20}, /* LDMXCSR, W ignored */
        {0x4f,0x0f,0xae,0x5c,0xa5,0x20}, /* STMXCSR */
        {0x0f,0xae,0x15,0,0,0,0}, {0x0f,0xae,0x1d,0,0,0,0}
    };
    const size_t sizes[]={7,6,6,6,7,7};
    for(unsigned i=0;i<6;++i) {
        Fixture f;init(&f);SkrX64SystemState s=initial();uint8_t code[9];memcpy(code,forms[i],9);
        uint64_t address=DATA_VA+0x100;
        if(i==1||i==2||i==3) {s.registers[12]=16;s.registers[13]=address-0x60;}
        else fx_put(code+3,(uint32_t)(address-WITNESS_PC-sizes[i]),4);
        uint8_t image[512];fx_image(image,0xe7);size_t at=(size_t)(address-DATA_VA);
        if(i<2)memcpy(f.data+at,image,512);else fx_put(f.data+at,0x5f80,4);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,sizes[i],0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && r.memory_address==address && s.rip==before.rip+sizes[i]);
        if(i<2)fx_check_restore(&s,&before,image,0);
        else if(i==2||i==4)assert(s.fx.mxcsr==0x5f80);
        else {assert(fx_get(f.data+at,4)==before.fx.mxcsr);fx_unchanged(&s,&before);}
    }
}
static void verify_fx_memory_faults(SkrX64RunMode mode) {
    const uint8_t *forms[]={fx_legacy,mx_load,mx_store};
    for(unsigned form=0;form<3;++form)for(unsigned fault=0;fault<5;++fault) {
        Fixture f;init(&f);SkrX64SystemState s=initial();
        const size_t at=form?PAGE-2:PAGE-432; s.registers[2]=DATA_VA+at;
        uint8_t image[512];fx_image(image,0xff);memcpy(f.data+at,image,form?4:512);
        if(form)fx_put(f.data+at,0x5f80,4);
        if(fault==0)pte(&f,DATA_VA+PAGE,0);
        if(fault==1)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==2)pte(&f,DATA_VA+PAGE,(DATA_PA+PAGE)|PTE_P|PTE_NX); /* supervisor */
        if(fault==3)pte(&f,DATA_VA+PAGE,(DATA_PA+PAGE)|PTE_P|PTE_U|PTE_NX); /* RO */
        if(fault==4)s.registers[2]=UINT64_C(0x0000800000000000); /* fail-closed canonical boundary */
        const SkrX64SystemState before=s;uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);
        SkrX64RunResult r;SkrX64RunStatus result=run(&f,&s,forms[form],3,0,mode,&r);
        if(fault==3 && form!=2) {assert(result==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==1);}
        else {
            assert(result!=SKR_X64_RUN_BUDGET_EXHAUSTED && !r.instructions && s.rip==before.rip);
            fx_unchanged(&s,&before);assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
            assert(!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
        }
        assert(!memcmp(old,f.data,sizeof old) && !r.mmio_accesses && !f.mmio_calls);
    }
    /* Successful two-page store commits exactly four bytes after both probes. */
    Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+PAGE-2;
    uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);fx_put(old+PAGE-2,s.fx.mxcsr,4);
    const SkrX64SystemState before=s;SkrX64RunResult r;
    assert(run(&f,&s,mx_store,3,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(!memcmp(old,f.data,sizeof old));fx_unchanged(&s,&before);
    assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(PTE_A|PTE_D));
    assert((leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D))==(PTE_A|PTE_D));
}
static void verify_fx_fault_delivery(SkrX64RunMode mode) {
    const uint8_t *forms[]={fx_legacy,mx_load,mx_store};
    for(unsigned form=0;form<3;++form)for(unsigned bits=1;bits<8;++bits) {
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+1;
        if(bits&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(bits&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(bits&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        if(!form && bits==4) {
            /* Existing FX family explicitly refuses the unqualified OSFXSR=0 mode. */
            assert(run(&f,&s,forms[form],3,1,mode,&r)==SKR_X64_RUN_UNSUPPORTED_GUEST);
            assert(!r.instructions && s.rip==before.rip);fx_unchanged(&s,&before);
        } else {
            const unsigned vector=form?((bits&(1|4))?6:7):7;
            assert(run(&f,&s,forms[form],3,1,mode,&r)==SKR_X64_RUN_HALTED);
            assert(r.exception_entries==1 && r.instructions==1 && r.interrupt_vector==vector);
            assert(s.rip==CODE_VA+HANDLER_OFFSET+1 && s.cs==KERNEL_CS);
            const size_t at=PAGE-16-5*8;
            assert(get64(f.stack+at)==before.rip && get64(f.stack+at+8)==USER_CS);
            assert(get64(f.stack+at+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
            assert(get64(f.stack+at+24)==before.registers[4] && get64(f.stack+at+32)==USER_SS);
            assert(!memcmp(&s.x87,&before.x87,sizeof s.x87) && !memcmp(&s.fx,&before.fx,sizeof s.fx));
        }
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !f.mmio_calls);
    }
    for(unsigned fault=0;fault<4;++fault) {
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+0x100;
        uint8_t image[512];fx_image(image,0xff);memcpy(f.data+0x100,image,512);
        const uint8_t *code=fx_legacy;
        if(fault==0) {++s.registers[2];pte(&f,DATA_VA,0);} /* alignment before operand PF */
        if(fault==1)f.data[0x11b]|=0x80;
        if(fault>=2) {code=mx_load;fx_put(f.data+0x100,fault==2?UINT32_C(0x10000):UINT32_C(0x80000000),4);}
        const SkrX64SystemState before=s;uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);
        SkrX64RunResult r;assert(run(&f,&s,code,3,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.instructions==1 && r.exception_entries==1 && r.interrupt_vector==13);
        const size_t at=PAGE-16-6*8;
        assert(get64(f.stack+at)==0 && get64(f.stack+at+8)==before.rip);
        assert(get64(f.stack+at+16)==USER_CS && get64(f.stack+at+24)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(get64(f.stack+at+32)==before.registers[4] && get64(f.stack+at+40)==USER_SS);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87) && !memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!memcmp(old,f.data,sizeof old) && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !f.mmio_calls);
    }
}
static void verify_fx_decode_boundaries(SkrX64RunMode mode) {
    const uint8_t forms[][9]={{0x0f,0xae,0x0a},{0x0f,0xae,0x12},{0x0f,0xae,0x1a},
        {0x47,0x0f,0xae,0x4c,0xa5,0x20},{0x0f,0xae,0x0d,1,2,3,4}};
    const size_t sizes[]={3,3,3,6,7};
    for(unsigned form=0;form<5;++form)for(size_t n=1;n<sizes[form];++n) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-n;
        const SkrX64SystemState before=s;pte(&f,CODE_VA+PAGE,0);SkrX64RunResult r;
        assert(skr_x64_decode_system(forms[form],n,s.rip).incomplete);
        assert(run(&f,&s,forms[form],n,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!r.instructions && s.rip==before.rip);fx_unchanged(&s,&before);
    }
    const uint8_t unsupported[][4]={{0xf0,0x0f,0xae,0x0a},{0xf3,0x0f,0xae,0x12},
        {0x66,0x0f,0xae,0x0a},{0x64,0x0f,0xae,0x0a},{0x67,0x0f,0xae,0x12},
        {0x0f,0xae,0xc8,0},{0x0f,0xae,0xd0,0},{0x0f,0xae,0xd8,0}};
    for(unsigned i=0;i<8;++i)if(!now_supported(unsupported[i],i<5?4:3))assert(skr_x64_decode_system(unsupported[i],i<5?4:3,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    /* RFLAGS.AC cannot enter this prepared API; do not claim architectural #AC delivery. */
    Fixture f;init(&f);SkrX64SystemState s=initial();s.rflags|=UINT64_C(1)<<18;
    const SkrX64SystemState before=s;SkrX64RunResult r;
    assert(run(&f,&s,mx_load,3,0,mode,&r)==SKR_X64_RUN_INVALID_ARGUMENT);
    assert(!memcmp(&s,&before,sizeof s));
    const SkrX64CpuidResult cpuid=skr_x64_cpuid(&f.paging,1,0);
    assert(!(cpuid.edx&((1u<<24)|(1u<<25)|(1u<<26))));
}
static void verify_fx_all(SkrX64RunMode mode) {
    verify_fx_restores(mode);verify_mxcsr_values(mode);verify_fx_addresses(mode);
    verify_fx_memory_faults(mode);verify_fx_fault_delivery(mode);verify_fx_decode_boundaries(mode);
}
#endif
int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    verify_fx_all(SKR_X64_RUN_REFERENCE);
    puts("FX controls: legacy/wide restore, opaque x87/FTW/TOP, FCW/FSW, all REX, MXCSR, transactions and faults PASS (USIR)");
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_fx_all(SKR_X64_RUN_NATIVE);
        puts("FX controls: identical state/control/transaction fixtures PASS (native AArch64)");
    }
#else
    const uint8_t *forms[]={fx_legacy,mx_load,mx_store};
    for(unsigned i=0;i<3;++i) {
        assert(skr_x64_decode_system(forms[i],3,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
        SkrX64RunResult r;assert(skr_x64_run_code(forms[i],3,WITNESS_PC,WITNESS_PC,1,
            SKR_X64_RUN_REFERENCE,&r)==SKR_X64_RUN_UNSUPPORTED_GUEST);
        assert(!r.instructions);
    }
    puts("Default profile: diagnostic FX controls remain unavailable PASS");
#endif
    return 0;
}
