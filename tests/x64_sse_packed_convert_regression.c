/* SPDX-License-Identifier: GPL-3.0-or-later */
#define SSE_UNMASKED_MAIN related_unmasked_main
#include "x64_sse_unmasked_regression.c"

typedef struct { uint8_t prefix, opcode, source_width, destination_width, lanes; SkrX86FloatConversion scalar; } PackedConversion;
static const PackedConversion packed_conversions[]={
    {0,0x5b,4,4,4,SKR_X86_CONVERT_I32_F32},
    {0x66,0x5b,4,4,4,SKR_X86_CONVERT_F32_I32},
    {0xf3,0x5b,4,4,4,SKR_X86_CONVERT_TRUNC_F32_I32},
    {0xf3,0xe6,4,8,2,SKR_X86_CONVERT_I32_F64},
    {0xf2,0xe6,8,4,2,SKR_X86_CONVERT_F64_I32},
    {0x66,0xe6,8,4,2,SKR_X86_CONVERT_TRUNC_F64_I32},
    {0,0x5a,4,8,2,SKR_X86_CONVERT_F32_F64},
    {0x66,0x5a,8,4,2,SKR_X86_CONVERT_F64_F32}
};
static size_t pc_encoding(uint8_t *code,unsigned cv,unsigned memory,unsigned dst,unsigned src,unsigned rex_w) {
    const PackedConversion *p=&packed_conversions[cv];size_t n=0;
    if(p->prefix)code[n++]=p->prefix;
    unsigned rex=0x40u|((dst>>3)<<2)|(src>>3)|(rex_w?8u:0u);
    if(rex!=0x40)code[n++]=(uint8_t)rex;
    code[n++]=0x0f;code[n++]=p->opcode;code[n++]=(uint8_t)((memory?0:0xc0)|((dst&7u)<<3)|(src&7u));
    return n;
}
static Expected pc_calculate(unsigned cv,const uint8_t *left,const uint8_t *right,uint32_t control) {
    const PackedConversion *p=&packed_conversions[cv];Expected e={.mxcsr=control};uint32_t raised=0;
    for(unsigned lane=0;lane<p->lanes;++lane) {
        SkrX86FloatResult r;assert(skr_x86_float_convert(p->scalar,word(right+lane*p->source_width,p->source_width),control,&r)==SKR_X86_FLOAT_OK);
        raised|=r.exceptions;put(e.bytes+lane*p->destination_width,r.bits,p->destination_width);
    }
    const uint32_t unmasked=raised&~(control>>7)&0x3fu;
    e.trapped=unmasked!=0;e.mxcsr|=unmasked&7u?raised&7u:raised;
    if(e.trapped)memcpy(e.bytes,left,16);
    return e;
}
#if defined(__x86_64__)
static Expected pc_native(unsigned cv,const uint8_t *left,const uint8_t *right,uint32_t control,unsigned memory) {
    uint32_t saved;__asm__ volatile("stmxcsr %0":"=m"(saved));memset(&observed,0,sizeof observed);caught=0;
    if(!sigsetjmp(jump,1))switch(cv) {
    case 0:HARDWARE("cvtdq2ps");break;case 1:HARDWARE("cvtps2dq");break;
    case 2:HARDWARE("cvttps2dq");break;case 3:HARDWARE("cvtdq2pd");break;
    case 4:HARDWARE("cvtpd2dq");break;case 5:HARDWARE("cvttpd2dq");break;
    case 6:HARDWARE("cvtps2pd");break;case 7:HARDWARE("cvtpd2ps");break;
    default:abort();
    }
    __asm__ volatile("ldmxcsr %0"::"m"(saved));return observed;
}
#endif
static const uint32_t pc_integers[16]={0,1,UINT32_MAX,INT32_MAX,0x80000000u,16777217,0xfeffffff,
    16777215,16777216,16777218,0x12345678,0x87654321,0x80000001,0x7ffffffe,0xffff8000,32767};
static const uint64_t pc_floats[2][16]={
    {0,0x80000000,0x3fc00000,0xbfc00000,0x7fc12345,0x7f812345,0x7f800000,0xff800000,
     1,0x00800000,0x4effffff,0x4f000000,0xcf000000,0xcf000001,0x7f7fffff,0x40490fdb},
    {0,UINT64_C(0x8000000000000000),UINT64_C(0x3ff8000000000000),UINT64_C(0xbff8000000000000),
     UINT64_C(0x7ff8123456789abc),UINT64_C(0x7ff0123456789abc),UINT64_C(0x7ff0000000000000),UINT64_C(0xfff0000000000000),
     1,UINT64_C(0x36a0000000000000),UINT64_C(0x41dfffffffc00000),UINT64_C(0x41e0000000000000),
     UINT64_C(0xc1e0000000000000),UINT64_C(0xc1e0000000200000),UINT64_C(0x7fefffffffffffff),UINT64_C(0x3690000000000000)}};
static void pc_input(unsigned cv,unsigned sample,uint8_t right[16]) {
    const PackedConversion *p=&packed_conversions[cv];memset(right,0xff,16);
    for(unsigned lane=0;lane<p->lanes;++lane) {
        /* Rotate exceptional and normal values across lanes, with both directions
         * of invalid/precision mixtures. Widening ignores the poisoned high half. */
        const unsigned at=(sample+lane*5u)&15u;
        const uint64_t v=cv==0||cv==3?pc_integers[at]:pc_floats[p->source_width==8][at];
        put(right+lane*p->source_width,v,p->source_width);
    }
}
static void pc_one(SkrX64RunMode mode,unsigned cv,unsigned sample,uint32_t control,unsigned memory,Sha256 *hash) {
    const PackedConversion *p=&packed_conversions[cv];_Alignas(16) uint8_t left[16],right[16];
    for(unsigned i=0;i<16;++i)left[i]=(uint8_t)(i*11+3);
    pc_input(cv,sample,right);
    Expected e=pc_calculate(cv,left,right,control);
#if defined(__x86_64__)
    Expected hw=pc_native(cv,left,right,control,memory);
    if(memcmp(e.bytes,hw.bytes,16)||e.mxcsr!=hw.mxcsr||e.trapped!=hw.trapped) {
        fprintf(stderr,"packed conversion mismatch cv=%u sample=%u control=%04x m=%u mxcsr=%04x/%04x trap=%u/%u\n",
            cv,sample,control,memory,e.mxcsr,hw.mxcsr,e.trapped,hw.trapped);abort();
    }
    e=hw;
#endif
    Fixture f;init(&f);gates(&f);if(memory)f.paging.cr4|=SKR_X64_CR4_OSXMMEXCPT;
    SkrX64SystemState s=initial();s.fx.mxcsr=control;memcpy(s.fx.xmm[0],left,16);memcpy(s.fx.xmm[1],right,16);
    const unsigned source_bytes=p->source_width*p->lanes;const uint64_t address=DATA_VA+PAGE-source_bytes;
    memcpy(f.data+PAGE-source_bytes,right,source_bytes);pte(&f,DATA_VA+PAGE,0);s.registers[2]=address;
    const SkrX64SystemState before=s;uint8_t code[15];size_t n=pc_encoding(code,cv,memory,0,memory?2:1,1);SkrX64RunResult r;
    SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
    if(e.trapped) {
        assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==(memory?19u:6u)&&r.exception_entries==1);
        const size_t at=PAGE-16-5*8;assert(get64(f.stack+at)==before.rip&&get64(f.stack+at+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
    } else assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&s.rip==before.rip+n&&!r.exception_entries&&s.rflags==before.rflags);
    assert(s.fx.mxcsr==e.mxcsr&&!memcmp(s.fx.xmm[0],e.bytes,16));
    for(unsigned reg=0;reg<16;++reg)if(reg!=4)assert(s.registers[reg]==before.registers[reg]);
    assert(!memcmp(s.fx.xmm+1,before.fx.xmm+1,sizeof s.fx.xmm-16)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
    assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0)&&!leaf(&f,DATA_VA+PAGE));
    if(memory)assert(r.memory_address==address&&r.memory_width==source_bytes);
    uint8_t fields[20];put(fields,cv,4);put(fields+4,sample,4);put(fields+8,control,4);put(fields+12,e.mxcsr,4);put(fields+16,e.trapped,4);
    sha256_update(hash,fields,sizeof fields);sha256_update(hash,e.bytes,16);++cases;
}
static void pc_all(SkrX64RunMode mode,const char *expected) {
    const uint32_t mixed_masks[]={0x1f00,0x0f80,0x1780,0x1b80,0x9f00,0x8f80,0x97c0,0x9bc0};
    Sha256 hash;sha256_init(&hash);unsigned before=cases;
    for(unsigned cv=0;cv<8;++cv)for(unsigned sample=0;sample<16;++sample)
    for(unsigned control=0;control<40;++control)for(unsigned memory=0;memory<2;++memory) {
        uint32_t mxcsr=control<32?((control&3u)<<13)|(control&4u?0:0x1f80u)|
            (control&8u?0x40u:0)|(control&16u?0x8000u:0):mixed_masks[control-32];
        if(sample&1u)mxcsr|=0x3fu;
        pc_one(mode,cv,sample,mxcsr,memory,&hash);
    }
    uint32_t words[8];sha256_finish(&hash,words);char actual[65];for(unsigned i=0;i<8;++i)snprintf(actual+i*8,9,"%08"PRIx32,words[i]);
    if(expected&&strcmp(expected,actual)){fprintf(stderr,"packed conversion corpus %s expected %s\n",actual,expected);abort();}
    printf("SSE packed conversions %s: %u native/guest cases PASS corpus=%s\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases-before,actual);
}
static void pc_controls(SkrX64RunMode mode) {
    const unsigned registers[]={0,4,8,15};unsigned count=0;
    for(unsigned cv=0;cv<8;++cv)for(unsigned d=0;d<4;++d)for(unsigned alias=0;alias<2;++alias) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x1f80;s.x87.status|=0x8081u;
        const unsigned dst=registers[d],src=alias?dst:registers[(d+1)%4];pc_input(cv,2,s.fx.xmm[src]);
        SkrX64SystemState before=s;Expected e=pc_calculate(cv,s.fx.xmm[dst],s.fx.xmm[src],s.fx.mxcsr);
        assert(!e.trapped);uint8_t code[15];size_t n=pc_encoding(code,cv,0,dst,src,alias);SkrX64RunResult r;
        assert(execute(&f,&s,code,n,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        memcpy(before.fx.xmm[dst],e.bytes,16);before.fx.mxcsr=e.mxcsr;
        assert(!memcmp(s.registers,before.registers,sizeof s.registers)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(s.rflags==before.rflags&&!memcmp(&s.x87,&before.x87,sizeof s.x87));++count;
    }
    for(unsigned cv=0;cv<8;++cv)for(unsigned failure=0;failure<5;++failure) {
        const unsigned source_bytes=packed_conversions[cv].source_width*packed_conversions[cv].lanes;
        Fixture f;init(&f);gates(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0;
        s.registers[2]=failure?DATA_VA+1:DATA_VA+PAGE;pte(&f,DATA_VA+PAGE,0);SkrX64SystemState before=s;
        uint8_t code[15];size_t n=pc_encoding(code,cv,1,0,2,1);
        if(failure==2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(failure==3)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM|SKR_X64_CR0_TS;
        if(failure==4){memmove(code+1,code,n++);code[0]=0xf0;f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;}
        if(failure==1&&source_bytes==8)continue; /* m64 is allowed unaligned, exercised below. */
        SkrX64RunResult r;SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
        if(!failure)assert(status==SKR_X64_RUN_INTERRUPT_FAULT&&r.interrupt_vector==14&&s.cr2==DATA_VA+PAGE&&!r.instructions);
        else assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==(failure==1?13u:failure==2?7u:6u)&&r.exception_entries==1);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
        for(unsigned reg=0;reg<16;++reg)if(reg!=4)assert(s.registers[reg]==before.registers[reg]);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!f.mmio_calls);++count;
    }
    for(unsigned cv=3;cv<=6;cv+=3) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x1f80;uint8_t raw[16];pc_input(cv,2,raw);
        memcpy(f.data+1,raw,8);s.registers[2]=DATA_VA+1;Expected e=pc_calculate(cv,s.fx.xmm[0],raw,s.fx.mxcsr);
        uint8_t code[15];size_t n=pc_encoding(code,cv,1,0,2,0);SkrX64RunResult r;
        assert(execute(&f,&s,code,n,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&!memcmp(s.fx.xmm[0],e.bytes,16));
        assert(s.fx.mxcsr==e.mxcsr&&r.memory_width==8);++count;
    }
    printf("SSE packed conversions high-register/alias/span/alignment/fault controls: %u PASS\n",count);
}
int main(int argc,char **argv) {
    const char *digest=argc==2&&strlen(argv[1])==64?argv[1]:NULL;
#if defined(__x86_64__)
    if(!digest&&(argc!=2||strcmp(argv[1],"--record-native")))return 2;
    struct sigaction action={.sa_sigaction=trap,.sa_flags=SA_SIGINFO};sigemptyset(&action.sa_mask);assert(!sigaction(SIGFPE,&action,NULL));
#else
    if(!digest)return 2;
#endif
    pc_all(SKR_X64_RUN_REFERENCE,digest);pc_controls(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE){pc_all(SKR_X64_RUN_NATIVE,digest);pc_controls(SKR_X64_RUN_NATIVE);}
    return 0;
}
