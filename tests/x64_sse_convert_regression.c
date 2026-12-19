/* SPDX-License-Identifier: GPL-3.0-or-later */
#define SSE_UNMASKED_MAIN related_unmasked_main
#include "x64_sse_unmasked_regression.c"

static unsigned cv_source_width(unsigned cv) {return cv<4?(cv&1u?8:4):cv<12?(cv&2u?8:4):cv==12?4:8;}
static unsigned cv_dest_width(unsigned cv) {return cv<4?(cv&2u?8:4):cv<12?(cv&1u?8:4):cv==12?8:4;}
static int cv_integer_dest(unsigned cv) {return cv>=4&&cv<12;}
static uint64_t cv_initial_gpr(unsigned cv,uint64_t value) {return cv<4?value:UINT64_C(0x8877665544332211);}
static size_t cv_encoding(uint8_t *code,unsigned cv,unsigned memory,unsigned dest,unsigned src,unsigned extra_w) {
    size_t n=0;unsigned double_float=cv<12?(cv&2u)!=0:cv==13;
    code[n++]=(uint8_t)(double_float?0xf2:0xf3);
    unsigned rex=0x40u|((dest>>3)<<2)|(src>>3);
    if((cv<12&&(cv&1u))||(cv>=12&&extra_w))rex|=8;
    if(rex!=0x40)code[n++]=(uint8_t)rex;
    code[n++]=0x0f;code[n++]=(uint8_t)(cv<4?0x2a:cv<8?0x2d:cv<12?0x2c:0x5a);
    code[n++]=(uint8_t)((memory?0:0xc0)|((dest&7u)<<3)|(src&7u));return n;
}
static Expected cv_calculate(unsigned cv,uint64_t value,const uint8_t *left,uint32_t control) {
    Expected e={.mxcsr=control,.gpr=cv_initial_gpr(cv,value)};memcpy(e.bytes,left,16);
    SkrX86FloatResult r;assert(skr_x86_float_convert((SkrX86FloatConversion)cv,value,control,&r)==SKR_X86_FLOAT_OK);
    unsigned unmasked=r.exceptions&~(control>>7)&0x3f;
    e.trapped=unmasked!=0;e.mxcsr|=unmasked&7u?r.exceptions&7u:r.exceptions;
    if(!e.trapped) {
        if(cv_integer_dest(cv))e.gpr=cv_dest_width(cv)==4?(uint32_t)r.bits:r.bits;
        else put(e.bytes,r.bits,cv_dest_width(cv));
    }
    return e;
}
#if defined(__x86_64__)
#define CV_HARDWARE(insn,src,dst) do { \
    if(memory) { \
        __asm__ volatile("ldmxcsr %[control]\n\tmovdqu %[left], %%xmm0\n\tmovq %[initial], %%rax\n\t" \
            insn " %[raw], " dst "\n\tmovq %%rax, %[outgpr]\n\tmovdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [out] "=m"(observed.bytes),[after] "=m"(observed.mxcsr),[outgpr] "=m"(observed.gpr) \
            : [control] "m"(control),[left] "m"(*(const uint8_t (*)[16])left), \
              [raw] "m"(value),[initial] "m"(initial_gpr),[saved] "m"(saved) : "xmm0","rax","memory","cc"); \
    } else { \
        __asm__ volatile("ldmxcsr %[control]\n\tmovdqu %[left], %%xmm0\n\tmovq %[raw], %%xmm1\n\tmovq %[initial], %%rax\n\t" \
            insn " " src ", " dst "\n\tmovq %%rax, %[outgpr]\n\tmovdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [out] "=m"(observed.bytes),[after] "=m"(observed.mxcsr),[outgpr] "=m"(observed.gpr) \
            : [control] "m"(control),[left] "m"(*(const uint8_t (*)[16])left), \
              [raw] "m"(value),[initial] "m"(initial_gpr),[saved] "m"(saved) : "xmm0","xmm1","rax","memory","cc"); \
    } \
} while(0)
static Expected cv_native(unsigned cv,uint64_t value,const uint8_t *left,uint32_t control,unsigned memory) {
    const uint64_t initial_gpr=cv_initial_gpr(cv,value);uint32_t saved;
    __asm__ volatile("stmxcsr %0":"=m"(saved));memset(&observed,0,sizeof observed);caught=0;
    if(!sigsetjmp(jump,1))switch(cv) {
    case 0:CV_HARDWARE("cvtsi2ssl","%%eax","%%xmm0");break;
    case 1:CV_HARDWARE("cvtsi2ssq","%%rax","%%xmm0");break;
    case 2:CV_HARDWARE("cvtsi2sdl","%%eax","%%xmm0");break;
    case 3:CV_HARDWARE("cvtsi2sdq","%%rax","%%xmm0");break;
    case 4:CV_HARDWARE("cvtss2si","%%xmm1","%%eax");break;
    case 5:CV_HARDWARE("cvtss2si","%%xmm1","%%rax");break;
    case 6:CV_HARDWARE("cvtsd2si","%%xmm1","%%eax");break;
    case 7:CV_HARDWARE("cvtsd2si","%%xmm1","%%rax");break;
    case 8:CV_HARDWARE("cvttss2si","%%xmm1","%%eax");break;
    case 9:CV_HARDWARE("cvttss2si","%%xmm1","%%rax");break;
    case 10:CV_HARDWARE("cvttsd2si","%%xmm1","%%eax");break;
    case 11:CV_HARDWARE("cvttsd2si","%%xmm1","%%rax");break;
    case 12:CV_HARDWARE("cvtss2sd","%%xmm1","%%xmm0");break;
    case 13:CV_HARDWARE("cvtsd2ss","%%xmm1","%%xmm0");break;
    default:abort();
    }
    __asm__ volatile("ldmxcsr %0"::"m"(saved));return observed;
}
#endif
static void cv_one(SkrX64RunMode mode,unsigned cv,uint64_t value,uint32_t control,unsigned memory,Sha256 *hash) {
    _Alignas(16) uint8_t left[16];for(unsigned i=0;i<16;++i)left[i]=(uint8_t)(i*11+3);
    Expected e=cv_calculate(cv,value,left,control);
#if defined(__x86_64__)
    Expected hw=cv_native(cv,value,left,control,memory);
    if(memcmp(e.bytes,hw.bytes,16)||e.gpr!=hw.gpr||e.mxcsr!=hw.mxcsr||e.trapped!=hw.trapped) {
        fprintf(stderr,"convert mismatch cv=%u val=%016"PRIx64" control=%04x m=%u mxcsr=%04x/%04x out=%016"PRIx64"/%016"PRIx64" trap=%u/%u\n",
            cv,value,control,memory,e.mxcsr,hw.mxcsr,e.gpr,hw.gpr,e.trapped,hw.trapped);abort();
    }
    e=hw;
#endif
    Fixture f;init(&f);gates(&f);if(memory)f.paging.cr4|=SKR_X64_CR4_OSXMMEXCPT;
    SkrX64SystemState s=initial();s.fx.mxcsr=control;s.registers[0]=cv_initial_gpr(cv,value);
    memcpy(s.fx.xmm[0],left,16);memset(s.fx.xmm[1],0,16);put(s.fx.xmm[1],value,8);
    const unsigned source_bytes=cv_source_width(cv);const uint64_t address=DATA_VA+PAGE-source_bytes;
    put(f.data+PAGE-source_bytes,value,source_bytes);pte(&f,DATA_VA+PAGE,0);s.registers[2]=address;
    const SkrX64SystemState before=s;uint8_t code[15];size_t n=cv_encoding(code,cv,memory,0,memory?2:cv<4?0:1,1);SkrX64RunResult r;
    SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
    if(e.trapped) {
        assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==(memory?19u:6u)&&r.exception_entries==1);
        const size_t at=PAGE-16-5*8;assert(get64(f.stack+at)==before.rip&&get64(f.stack+at+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
    } else {
        if(status!=SKR_X64_RUN_BUDGET_EXHAUSTED)fprintf(stderr,"convert guest cv=%u status=%d\n",cv,status);
        assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&s.rip==before.rip+n&&!r.exception_entries&&s.rflags==before.rflags);
    }
    assert(s.registers[0]==e.gpr&&s.fx.mxcsr==e.mxcsr&&!memcmp(s.fx.xmm[0],e.bytes,16));
    for(unsigned reg=1;reg<16;++reg)if(reg!=4)assert(s.registers[reg]==before.registers[reg]);
    assert(!memcmp(s.fx.xmm+1,before.fx.xmm+1,sizeof s.fx.xmm-16)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
    assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0)&&!leaf(&f,DATA_VA+PAGE));
    if(memory)assert(r.memory_address==address&&r.memory_width==source_bytes);
    uint8_t fields[24];put(fields,control,4);put(fields+4,e.mxcsr,4);put(fields+8,e.trapped,4);put(fields+12,e.gpr,8);put(fields+20,cv,4);
    sha256_update(hash,fields,sizeof fields);sha256_update(hash,e.bytes,16);++cases;
}
static const uint64_t cv_integers[]={0,1,UINT64_MAX,INT32_MAX,UINT64_C(0xffffffff80000000),
    16777217,UINT64_C(0xffffffffff000001),UINT64_C(9007199254740993),UINT64_C(0xffdfffffffffffff),
    INT64_MAX,UINT64_C(0x8000000000000000),UINT64_C(0x1234567887654321),2147483648u,
    16777215,UINT64_C(0x8000000000000001),UINT64_C(0x7ffffffffffffe00),
    UINT64_C(0x7fffffff00000001),UINT64_C(0x80000000ffffffff),UINT64_C(0x00ffffffffffffff),UINT64_C(0xff00000000000001)};
static const uint64_t cv_floats[2][20]={
    {0,0x80000000,0x3f800000,0xbf800000,0x3fc00000,0xbfc00000,0x7fc12345,0x7f812345,
     0x7f800000,0xff800000,1,0x00800000,0x4f000000,0xcf000000,0x5f000000,0xdf000000,
     0x7f7fffff,0x007fffff,0x4effffff,0x5effffff},
    {0,UINT64_C(0x8000000000000000),UINT64_C(0x3ff0000000000000),UINT64_C(0xbff0000000000000),
     UINT64_C(0x3ff8000000000000),UINT64_C(0xbff8000000000000),UINT64_C(0x7ff8123456789abc),UINT64_C(0x7ff0123456789abc),
     UINT64_C(0x7ff0000000000000),UINT64_C(0xfff0000000000000),1,UINT64_C(0x36a0000000000000),
     UINT64_C(0x41e0000000000000),UINT64_C(0xc1e0000000000000),UINT64_C(0x43e0000000000000),UINT64_C(0xc3e0000000000000),
     UINT64_C(0x7fefffffffffffff),UINT64_C(0x0010000000000000),UINT64_C(0x41dfffffffe00000),UINT64_C(0x3690000000000000)}};
static void cv_all(SkrX64RunMode mode,const char *expected) {
    Sha256 hash;sha256_init(&hash);unsigned before=cases;
    for(unsigned cv=0;cv<14;++cv)for(unsigned sample=0;sample<20;++sample)
    for(unsigned control=0;control<32;++control)for(unsigned memory=0;memory<2;++memory) {
        const uint64_t value=cv<4?cv_integers[sample]:cv_floats[cv_source_width(cv)==8][sample];
        uint32_t mxcsr=((control&3u)<<13)|(control&4u?0:0x1f80u)|(control&8u?0x40u:0)|(control&16u?0x8000u:0)|(sample&1u?0x3fu:0);
        cv_one(mode,cv,value,mxcsr,memory,&hash);
    }
    uint32_t words[8];sha256_finish(&hash,words);char actual[65];for(unsigned i=0;i<8;++i)snprintf(actual+i*8,9,"%08"PRIx32,words[i]);
    if(expected&&strcmp(expected,actual)){fprintf(stderr,"conversion corpus %s expected %s\n",actual,expected);abort();}
    printf("SSE scalar conversions %s: %u native/guest cases PASS corpus=%s\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases-before,actual);
}
static void cv_controls(SkrX64RunMode mode) {
    const unsigned registers[]={0,4,8,15};unsigned count=0;
    for(unsigned cv=0;cv<14;++cv)for(unsigned d=0;d<4;++d)for(unsigned alias=0;alias<2;++alias) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x1f80;
        if(d==3)s.x87.status|=0x8081u; /* Pending x87 exceptions do not block SIMD. */
        const unsigned dst=registers[d],src=alias?dst:registers[(d+1)%4];
        const uint64_t value=cv<4?42:cv_source_width(cv)==4?UINT64_C(0x42280000):UINT64_C(0x4045000000000000);
        if(cv<4)s.registers[src]=value;else put(s.fx.xmm[src],value,cv_source_width(cv));
        SkrX64SystemState before=s;SkrX86FloatResult expected;
        assert(skr_x86_float_convert((SkrX86FloatConversion)cv,value,s.fx.mxcsr,&expected)==SKR_X86_FLOAT_OK&&!expected.exceptions);
        uint8_t code[15];size_t n=cv_encoding(code,cv,0,dst,src,alias);SkrX64RunResult r;
        assert(execute(&f,&s,code,n,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        if(cv_integer_dest(cv))before.registers[dst]=cv_dest_width(cv)==4?(uint32_t)expected.bits:expected.bits;
        else put(before.fx.xmm[dst],expected.bits,cv_dest_width(cv));
        assert(!memcmp(s.registers,before.registers,sizeof s.registers)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(s.rflags==before.rflags&&!memcmp(&s.x87,&before.x87,sizeof s.x87));++count;
    }
    for(unsigned cv=0;cv<14;++cv)for(unsigned failure=0;failure<4;++failure) {
        Fixture f;init(&f);gates(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0;
        s.registers[2]=DATA_VA+PAGE-2;pte(&f,DATA_VA+PAGE,0);SkrX64SystemState before=s;
        uint8_t code[15];size_t n=cv_encoding(code,cv,1,0,2,1);
        if(failure==1)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(failure==2){f.paging.cr0_extra_flags|=SKR_X64_CR0_EM|SKR_X64_CR0_TS;}
        if(failure==3){memmove(code+1,code,n++);code[0]=0xf0;f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;}
        SkrX64RunResult r;SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
        if(!failure)assert(status==SKR_X64_RUN_INTERRUPT_FAULT&&r.interrupt_vector==14&&s.cr2==DATA_VA+PAGE&&!r.instructions);
        else assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==(failure==1?7u:6u)&&r.exception_entries==1);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
        for(unsigned reg=0;reg<16;++reg)if(reg!=4)assert(s.registers[reg]==before.registers[reg]);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!f.mmio_calls);++count;
    }
    printf("SSE conversions extended-register/RSP/alias and precise-fault controls: %u PASS\n",count);
}
int main(int argc,char **argv) {
    const char *digest=argc==2&&strlen(argv[1])==64?argv[1]:NULL;
#if defined(__x86_64__)
    if(!digest&&(argc!=2||strcmp(argv[1],"--record-native")))return 2;
    struct sigaction action={.sa_sigaction=trap,.sa_flags=SA_SIGINFO};sigemptyset(&action.sa_mask);assert(!sigaction(SIGFPE,&action,NULL));
#else
    if(!digest)return 2;
#endif
    cv_all(SKR_X64_RUN_REFERENCE,digest);cv_controls(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE){cv_all(SKR_X64_RUN_NATIVE,digest);cv_controls(SKR_X64_RUN_NATIVE);}
    return 0;
}
