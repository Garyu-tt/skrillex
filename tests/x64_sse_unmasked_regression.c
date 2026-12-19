/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "skrillex/x86_softfloat.h"
#include "../source/linux_direct_sha256.h"
#include <stdlib.h>
#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <ucontext.h>
#endif

typedef struct { uint8_t bytes[16]; uint32_t mxcsr; unsigned trapped; uint64_t flags, gpr; } Expected;
static unsigned cases;
static uint64_t word(const uint8_t *p, unsigned n) {
    uint64_t v=0; for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(8u*i); return v;
}
static void put(uint8_t *p, uint64_t v, unsigned n) {
    for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(v>>(8u*i));
}
static const uint8_t prefixes[4]={0,0x66,0xf3,0xf2};
static const uint8_t opcodes[5]={0x58,0x5c,0x59,0x5e,0x51};
static unsigned width(unsigned format) { return format&1u ? 8u : 4u; }
static unsigned span(unsigned format) { return format<2 ? 16u : width(format); }
static size_t encoding(uint8_t *code,unsigned format,unsigned operation,unsigned memory) {
    size_t n=0;if(prefixes[format])code[n++]=prefixes[format];
    code[n++]=0x0f;code[n++]=opcodes[operation];code[n++]=(uint8_t)(memory?0x02:0xc1);return n;
}
static Expected calculate(unsigned format,unsigned op,const uint8_t *a,const uint8_t *b,uint32_t control) {
    Expected e={.mxcsr=control};memcpy(e.bytes,a,16);uint32_t raised=0;
    for(unsigned at=0;at<span(format);at+=width(format)) {
        uint64_t left=word(op==4?b+at:a+at,width(format)),right=word(b+at,width(format));
        SkrX86FloatResult r;
        assert((width(format)==4?skr_x86_float32_mxcsr((SkrX86FloatOperation)op,(uint32_t)left,(uint32_t)right,control,&r):
            skr_x86_float64_mxcsr((SkrX86FloatOperation)op,left,right,control,&r))==SKR_X86_FLOAT_OK);
        raised|=r.exceptions;put(e.bytes+at,r.bits,width(format));
    }
    const unsigned unmasked=raised&~(control>>7)&0x3fu;
    if(unmasked&7u)raised&=7u;
    e.mxcsr|=raised;e.trapped=unmasked!=0;
    if(e.trapped)memcpy(e.bytes,a,16);
    return e;
}

#if defined(__x86_64__)
static sigjmp_buf jump;
static Expected observed;
static volatile sig_atomic_t caught;
static void trap(int signal,siginfo_t *info,void *context) {
    (void)info;ucontext_t *u=context;
    if(signal!=SIGFPE||u->uc_mcontext.gregs[REG_TRAPNO]!=19)_Exit(3);
    observed.mxcsr=u->uc_mcontext.fpregs->mxcsr;
    observed.flags=(uint64_t)u->uc_mcontext.gregs[REG_EFL]&0x8d5u;
    observed.gpr=(uint64_t)u->uc_mcontext.gregs[REG_RAX];
    const uint8_t *p=(const uint8_t *)&u->uc_mcontext.fpregs->_xmm[0];
    for(unsigned i=0;i<16;++i)observed.bytes[i]=p[i];
    observed.trapped=1;caught=1;siglongjmp(jump,1);
}
#define HARDWARE(insn) do { \
    if(memory) { \
        __asm__ volatile("ldmxcsr %[control]\n\tmovdqu %[left], %%xmm0\n\t" insn " %[right], %%xmm0\n\t" \
            "movdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [out] "=m"(observed.bytes),[after] "=m"(observed.mxcsr) \
            : [control] "m"(control),[left] "m"(*(const uint8_t (*)[16])left), \
              [right] "m"(*(const uint8_t (*)[16])right),[saved] "m"(saved) : "xmm0","memory"); \
    } else { \
        __asm__ volatile("ldmxcsr %[control]\n\tmovdqu %[left], %%xmm0\n\tmovdqu %[right], %%xmm1\n\t" \
            insn " %%xmm1, %%xmm0\n\tmovdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [out] "=m"(observed.bytes),[after] "=m"(observed.mxcsr) \
            : [control] "m"(control),[left] "m"(*(const uint8_t (*)[16])left), \
              [right] "m"(*(const uint8_t (*)[16])right),[saved] "m"(saved) : "xmm0","xmm1","memory"); \
    } \
} while(0)
static Expected native(unsigned format,unsigned op,const uint8_t *left,const uint8_t *right,uint32_t control,unsigned memory) {
    uint32_t saved;__asm__ volatile("stmxcsr %0":"=m"(saved));
    memset(&observed,0,sizeof observed);caught=0;
    if(!sigsetjmp(jump,1))switch(format*5u+op) {
    case 0:HARDWARE("addps");break;case 1:HARDWARE("subps");break;
    case 2:HARDWARE("mulps");break;case 3:HARDWARE("divps");break;case 4:HARDWARE("sqrtps");break;
    case 5:HARDWARE("addpd");break;case 6:HARDWARE("subpd");break;
    case 7:HARDWARE("mulpd");break;case 8:HARDWARE("divpd");break;case 9:HARDWARE("sqrtpd");break;
    case 10:HARDWARE("addss");break;case 11:HARDWARE("subss");break;
    case 12:HARDWARE("mulss");break;case 13:HARDWARE("divss");break;case 14:HARDWARE("sqrtss");break;
    case 15:HARDWARE("addsd");break;case 16:HARDWARE("subsd");break;
    case 17:HARDWARE("mulsd");break;case 18:HARDWARE("divsd");break;case 19:HARDWARE("sqrtsd");break;
    default:abort();
    }
    __asm__ volatile("ldmxcsr %0"::"m"(saved));
    assert(observed.trapped==(unsigned)caught);return observed;
}
#endif

static SkrX64RunStatus execute(Fixture *f,SkrX64SystemState *s,const uint8_t *code,size_t n,SkrX64RunMode mode,SkrX64RunResult *r) {
    memcpy(f->code+(size_t)(s->rip-CODE_VA),code,n);
    SkrX64SystemConfig c=config(f,1);c.idt.limit=20*16-1;
    return skr_x64_run_system(&f->machine,&f->paging,&c,CODE_VA,sizeof f->code,s,1,mode,r);
}
static void gates(Fixture *f) {
    install_fault_gates(f);
    memcpy(f->meta+IDT_OFFSET+19*16,f->meta+IDT_OFFSET+7*16,16);
}
static void one(SkrX64RunMode mode,unsigned format,unsigned op,const uint8_t *left,const uint8_t *right,
                uint32_t control,unsigned memory,unsigned osxmm,Sha256 *hash) {
    const Expected calculated=calculate(format,op,left,right,control);
    Expected expected=calculated;
#if defined(__x86_64__)
    expected=native(format,op,left,right,control,memory);
    if(memcmp(expected.bytes,calculated.bytes,16)||expected.mxcsr!=calculated.mxcsr||expected.trapped!=calculated.trapped) {
        fprintf(stderr,"native mismatch format=%u op=%u control=%04x memory=%u flags=%04x/%04x trap=%u/%u a=%016"PRIx64" b=%016"PRIx64"\n",
            format,op,control,memory,calculated.mxcsr,expected.mxcsr,calculated.trapped,expected.trapped,word(left,width(format)),word(right,width(format)));abort();
    }
#endif
    Fixture f;init(&f);gates(&f);if(osxmm)f.paging.cr4|=SKR_X64_CR4_OSXMMEXCPT;
    SkrX64SystemState s=initial();s.fx.mxcsr=control;s.registers[2]=DATA_VA;
    memcpy(s.fx.xmm[0],left,16);memcpy(s.fx.xmm[1],right,16);memcpy(f.data,right,16);
    const SkrX64SystemState before=s;uint8_t code[15];size_t n=encoding(code,format,op,memory);SkrX64RunResult r;
    const SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
    if(expected.trapped) {
        assert(status==SKR_X64_RUN_HALTED&&r.exception_entries==1&&r.instructions==1);
        assert(r.interrupt_vector==(osxmm?19u:6u));
        const size_t at=PAGE-16-5*8;
        assert(get64(f.stack+at)==before.rip&&get64(f.stack+at+8)==USER_CS);
        assert(get64(f.stack+at+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(get64(f.stack+at+24)==before.registers[4]&&get64(f.stack+at+32)==USER_SS);
        assert(f.stack[at-1]==0x5a&&f.stack[at+40]==0x5a);
        for(unsigned i=0;i<16;++i)if(i!=4)assert(s.registers[i]==before.registers[i]);
    } else {
        assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&!r.exception_entries);
        assert(s.rip==before.rip+n&&s.rflags==before.rflags);
        assert(!memcmp(s.registers,before.registers,sizeof s.registers));
    }
    assert(s.fx.mxcsr==expected.mxcsr&&!memcmp(s.fx.xmm[0],expected.bytes,16));
    assert(!memcmp(s.fx.xmm+1,before.fx.xmm+1,sizeof s.fx.xmm-16));
    assert(!memcmp(&s.x87,&before.x87,sizeof s.x87));
    assert(!f.mmio_calls&&!(leaf(&f,DATA_VA)&PTE_D));
    assert((leaf(&f,DATA_VA)&PTE_A)==(memory?PTE_A:0));
    assert(!memcmp(f.data,right,16));
    if(hash) {uint8_t meta[12];put(meta,control,4);put(meta+4,expected.mxcsr,4);put(meta+8,expected.trapped,4);
        sha256_update(hash,meta,sizeof meta);sha256_update(hash,expected.bytes,16);}
    ++cases;
}

static const uint64_t edges[2][12]={
    {0,0x3f800000,0x40000000,0x40400000,0xbf800000,0x7f800000,0x7f7fffff,1,0x00800000,0x3f800001,0x7fc12345,0x7f812345},
    {0,UINT64_C(0x3ff0000000000000),UINT64_C(0x4000000000000000),UINT64_C(0x4008000000000000),UINT64_C(0xbff0000000000000),UINT64_C(0x7ff0000000000000),UINT64_C(0x7fefffffffffffff),1,UINT64_C(0x0010000000000000),UINT64_C(0x3ff0000000000001),UINT64_C(0x7ff8123456789abc),UINT64_C(0x7ff0123456789abc)}};
static void operands(unsigned format,unsigned sample,uint8_t *a,uint8_t *b) {
    static const unsigned pair[12][2]={{1,2},{0,0},{1,0},{6,2},{8,3},{8,2},{1,3},{7,1},{11,7},{10,7},{5,5},{4,4}};
    for(unsigned at=0;at<16;at+=width(format)) {
        const unsigned p=(sample+(at/width(format))*(sample>11?3u:0u))%12;
        put(a+at,edges[format&1u][pair[p][0]],width(format));
        put(b+at,edges[format&1u][pair[p][1]],width(format));
    }
}
static void matrix(SkrX64RunMode mode,const char *digest) {
    Sha256 hash;sha256_init(&hash);unsigned before=cases;
    const unsigned masks[]={0,1,2,4,8,16,32,63};
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op)
    for(unsigned sample=0;sample<16;++sample)for(unsigned m=0;m<8;++m) {
        _Alignas(16) uint8_t a[16],b[16];operands(format,sample,a,b);
        /* Covers all RC/DAZ/FTZ values and pre-existing sticky bits. */
        uint32_t control=(masks[m]<<7)|((sample&3u)<<13)|(sample&4u?0x40u:0)|(sample&8u?0x8000u:0)|(sample==15?0x3fu:0);
        one(mode,format,op,a,b,control,sample&1u,m&1u,&hash);
    }
    /* All 64 mask patterns with mixed packed lanes and repeated sticky flags. */
    for(unsigned format=0;format<4;++format)for(unsigned m=0;m<64;++m)for(unsigned mix=0;mix<4;++mix) {
        _Alignas(16) uint8_t a[16],b[16];
        const unsigned pairs[4][2]={{0,0},{6,8},{7,1},{1,3}};
        for(unsigned at=0;at<16;at+=width(format)) {
            unsigned p=(mix+at/width(format))%4;
            put(a+at,edges[format&1u][pairs[p][0]],width(format));
            put(b+at,edges[format&1u][pairs[p][1]],width(format));
        }
        one(mode,format,3,a,b,(m<<7)|(mix&1u?0x3fu:0),m&1u,(m>>1)&1u,&hash);
    }
    uint32_t words[8];sha256_finish(&hash,words);char actual[65];
    for(unsigned i=0;i<8;++i)snprintf(actual+i*8,9,"%08"PRIx32,words[i]);
    if(digest&&strcmp(digest,actual)){fprintf(stderr,"corpus expected=%s actual=%s\n",digest,actual);abort();}
    printf("SSE unmasked %s: %u hardware/guest controls PASS corpus=%s\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases-before,actual);
}

static void priorities(SkrX64RunMode mode) {
    /* Existing sticky flags alone cannot raise a fresh #XM. */
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op) {
        _Alignas(16) uint8_t exact[16];
        for(unsigned at=0;at<16;at+=width(format))
            put(exact+at,width(format)==4?UINT64_C(0x40800000):UINT64_C(0x4010000000000000),width(format));
        one(mode,format,op,exact,exact,0x3fu,op&1u,1,NULL);
    }
    for(unsigned problem=0;problem<7;++problem) {
        Fixture f;init(&f);gates(&f);f.paging.cr4|=SKR_X64_CR4_OSXMMEXCPT;
        SkrX64SystemState s=initial();s.fx.mxcsr=0;put(s.fx.xmm[0],0x3f800000,4);s.registers[2]=DATA_VA;
        memset(f.data,0,16);uint8_t code[15];size_t n=encoding(code,2,3,1);
        if(problem==0)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(problem==1)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(problem==2)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        if(problem==3) {memmove(code+1,code,n++);code[0]=0xf0;f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;}
        if(problem==4)pte(&f,DATA_VA,0);
        if(problem==5)pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_U|PTE_NX);
        if(problem==6){n=encoding(code,0,3,1);s.registers[2]=DATA_VA+1;pte(&f,DATA_VA,0);}
        SkrX64SystemState before=s;SkrX64RunResult r;SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
        if(problem<4||problem==6)assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==(problem==1?7u:problem==6?13u:6u));
        else {assert(status!=SKR_X64_RUN_BUDGET_EXHAUSTED&&!r.instructions);if(problem==4)assert(r.interrupt_vector==14&&s.cr2==DATA_VA);}
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++cases;
    }
    puts("SSE unmasked control, LOCK, alignment, memory and MMIO priority PASS");
}
static void retry(SkrX64RunMode mode) {
    Fixture f;init(&f);gates(&f);f.paging.cr4|=SKR_X64_CR4_OSXMMEXCPT;
    SkrX64SystemState s=initial();s.fx.mxcsr=0;memset(s.fx.xmm[0],0,16);memset(s.fx.xmm[1],0,16);
    put(s.fx.xmm[0],0x3f800000,4);const uint64_t original=s.rip;
    uint8_t instruction[15];size_t n=encoding(instruction,2,3,0);
    memcpy(f.code+(size_t)(s.rip-CODE_VA),instruction,n);
    /* A real handler masks all exceptions and returns to the saved fault RIP.
     * The retried DIVSS then retires normally and produces +infinity. */
    uint8_t *handler=f.code+HANDLER_OFFSET;
    handler[0]=0x0f;handler[1]=0xae;handler[2]=0x15;
    const uint64_t control_address=META_VA+0xc00;
    put(handler+3,(uint32_t)(control_address-(CODE_VA+HANDLER_OFFSET+7)),4);
    handler[7]=0x48;handler[8]=0xcf;put(f.meta+0xc00,0x1f80,4);
    SkrX64SystemConfig c=config(&f,1);c.idt.limit=20*16-1;SkrX64RunResult r;
    assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,3,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.exception_entries==1&&r.interrupt_returns==1&&r.instructions==3);
    assert(s.rip==original+n&&s.cs==USER_CS&&s.ss==USER_SS);
    assert(word(s.fx.xmm[0],4)==0x7f800000u&&s.fx.mxcsr==0x1f84u);
    puts("SSE #XM handler mask/IRETQ/retry PASS");
}
#ifndef SSE_UNMASKED_MAIN
#define SSE_UNMASKED_MAIN main
#endif
int SSE_UNMASKED_MAIN(int argc,char **argv) {
    uint32_t empty[8];sha256((const uint8_t *)"",0,empty);assert(empty[0]==0xe3b0c442u&&empty[7]==0x7852b855u);
    const char *digest=argc==2&&strlen(argv[1])==64?argv[1]:NULL;
#if defined(__x86_64__)
    if(!digest&&(argc!=2||strcmp(argv[1],"--record-native")))return 2;
    struct sigaction action={.sa_sigaction=trap,.sa_flags=SA_SIGINFO};
    sigemptyset(&action.sa_mask);assert(!sigaction(SIGFPE,&action,NULL));
    uint32_t saved,after;__asm__ volatile("stmxcsr %0":"=m"(saved));
#else
    if(!digest)return 2;
#endif
    matrix(SKR_X64_RUN_REFERENCE,digest);priorities(SKR_X64_RUN_REFERENCE);retry(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE){matrix(SKR_X64_RUN_NATIVE,digest);priorities(SKR_X64_RUN_NATIVE);retry(SKR_X64_RUN_NATIVE);}
#if defined(__x86_64__)
    __asm__ volatile("stmxcsr %0":"=m"(after));assert(after==saved);
#endif
    return 0;
}
