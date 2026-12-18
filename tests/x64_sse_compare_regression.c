/* SPDX-License-Identifier: GPL-3.0-or-later */
#define SSE_UNMASKED_MAIN related_unmasked_main
#include "x64_sse_unmasked_regression.c"

static size_t cmp_encoding(uint8_t *code,unsigned format,unsigned op,unsigned memory) {
    size_t n=0;unsigned prefix=prefixes[format];
    if(op>=SKR_X86_FLOAT_COMI)prefix=format&1u?0x66:0;
    if(prefix)code[n++]=(uint8_t)prefix;
    code[n++]=0x0f;code[n++]=(uint8_t)(op==5?0x5d:op==6?0x5f:op==15?0x2f:op==16?0x2e:0xc2);
    code[n++]=(uint8_t)(memory?0x02:0xc1);
    if(op>=7&&op<=14)code[n++]=(uint8_t)(0xf8u+op-7u);
    return n;
}
static Expected cmp_calculate(unsigned format,unsigned op,const uint8_t *a,const uint8_t *b,uint32_t control) {
    Expected e=calculate(format,op,a,b,control);e.flags=0x8d5;
    if(op>=SKR_X86_FLOAT_COMI) {
        if(!e.trapped)e.flags=word(e.bytes,width(format));
        memcpy(e.bytes,a,16);
    }
    return e;
}
#if defined(__x86_64__)
#define CM_HARDWARE(insn) do { \
    if(memory) { \
        __asm__ volatile("ldmxcsr %[control]\n\tmovdqu %[left], %%xmm0\n\tpushq $0x8d7\n\tpopfq\n\t" \
            insn " %[right], %%xmm0\n\tpushfq\n\tpopq %[flags]\n\tmovdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [out] "=m"(observed.bytes),[after] "=m"(observed.mxcsr),[flags] "=m"(observed.flags) \
            : [control] "m"(control),[left] "m"(*(const uint8_t (*)[16])left), \
              [right] "m"(*(const uint8_t (*)[16])right),[saved] "m"(saved) : "xmm0","memory","cc"); \
    } else { \
        __asm__ volatile("ldmxcsr %[control]\n\tmovdqu %[left], %%xmm0\n\tmovdqu %[right], %%xmm1\n\tpushq $0x8d7\n\tpopfq\n\t" \
            insn " %%xmm1, %%xmm0\n\tpushfq\n\tpopq %[flags]\n\tmovdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [out] "=m"(observed.bytes),[after] "=m"(observed.mxcsr),[flags] "=m"(observed.flags) \
            : [control] "m"(control),[left] "m"(*(const uint8_t (*)[16])left), \
              [right] "m"(*(const uint8_t (*)[16])right),[saved] "m"(saved) : "xmm0","xmm1","memory","cc"); \
    } \
} while(0)
#define PREDICATES(name) \
    case 7: CM_HARDWARE(name " $0,");break;case 8: CM_HARDWARE(name " $1,");break; \
    case 9: CM_HARDWARE(name " $2,");break;case 10: CM_HARDWARE(name " $3,");break; \
    case 11:CM_HARDWARE(name " $4,");break;case 12: CM_HARDWARE(name " $5,");break; \
    case 13:CM_HARDWARE(name " $6,");break;case 14: CM_HARDWARE(name " $7,");break
static Expected cmp_native(unsigned format,unsigned op,const uint8_t *left,const uint8_t *right,uint32_t control,unsigned memory) {
    uint32_t saved;__asm__ volatile("stmxcsr %0":"=m"(saved));memset(&observed,0,sizeof observed);caught=0;
    if(!sigsetjmp(jump,1))switch(format) {
    case 0:switch(op){case 5:CM_HARDWARE("minps");break;case 6:CM_HARDWARE("maxps");break;PREDICATES("cmpps");default:abort();}break;
    case 1:switch(op){case 5:CM_HARDWARE("minpd");break;case 6:CM_HARDWARE("maxpd");break;PREDICATES("cmppd");default:abort();}break;
    case 2:switch(op){case 5:CM_HARDWARE("minss");break;case 6:CM_HARDWARE("maxss");break;PREDICATES("cmpss");case 15:CM_HARDWARE("comiss");break;case 16:CM_HARDWARE("ucomiss");break;default:abort();}break;
    case 3:switch(op){case 5:CM_HARDWARE("minsd");break;case 6:CM_HARDWARE("maxsd");break;PREDICATES("cmpsd");case 15:CM_HARDWARE("comisd");break;case 16:CM_HARDWARE("ucomisd");break;default:abort();}break;
    default:abort();
    }
    __asm__ volatile("ldmxcsr %0"::"m"(saved));observed.flags&=0x8d5;
    return observed;
}
#endif
static void cmp_one(SkrX64RunMode mode,unsigned format,unsigned op,const uint8_t *a,const uint8_t *b,uint32_t control,unsigned memory,Sha256 *hash) {
    Expected e=cmp_calculate(format,op,a,b,control);
#if defined(__x86_64__)
    Expected hw=cmp_native(format,op,a,b,control,memory);
    if(memcmp(e.bytes,hw.bytes,16)||e.mxcsr!=hw.mxcsr||e.trapped!=hw.trapped||e.flags!=hw.flags) {
        fprintf(stderr,"comparison mismatch f=%u op=%u control=%04x m=%u a=%016"PRIx64" b=%016"PRIx64" mxcsr=%04x/%04x flags=%llx/%llx trap=%u/%u\n",
            format,op,control,memory,word(a,width(format)),word(b,width(format)),e.mxcsr,hw.mxcsr,(unsigned long long)e.flags,(unsigned long long)hw.flags,e.trapped,hw.trapped);abort();
    }
    e=hw;
#endif
    Fixture f;init(&f);gates(&f);f.paging.cr4|=SKR_X64_CR4_OSXMMEXCPT;
    SkrX64SystemState s=initial();s.fx.mxcsr=control;s.rflags|=0x8d5;s.registers[2]=DATA_VA;
    memcpy(s.fx.xmm[0],a,16);memcpy(s.fx.xmm[1],b,16);memcpy(f.data,b,16);SkrX64SystemState before=s;
    uint8_t code[15];size_t n=cmp_encoding(code,format,op,memory);SkrX64RunResult r;
    SkrX64RunStatus status=execute(&f,&s,code,n,mode,&r);
    if(e.trapped) {
        assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==19&&r.exception_entries==1);
        const size_t at=PAGE-16-5*8;assert(get64(f.stack+at)==before.rip);
        assert(get64(f.stack+at+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
    } else {
        assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&s.rip==before.rip+n&&!r.exception_entries);
        assert((s.rflags&0x8d5)==e.flags&&(s.rflags&~UINT64_C(0x8d5))==(before.rflags&~UINT64_C(0x8d5)));
        assert(!memcmp(s.registers,before.registers,sizeof s.registers));
    }
    assert(s.fx.mxcsr==e.mxcsr&&!memcmp(s.fx.xmm[0],e.bytes,16));
    assert(!memcmp(s.fx.xmm+1,before.fx.xmm+1,sizeof s.fx.xmm-16));
    assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!f.mmio_calls);
    assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0));
    uint8_t fields[20];put(fields,control,4);put(fields+4,e.mxcsr,4);put(fields+8,e.trapped,4);put(fields+12,e.flags,8);
    sha256_update(hash,fields,sizeof fields);sha256_update(hash,e.bytes,16);++cases;
}
static void cmp_all(SkrX64RunMode mode,const char *expected) {
    Sha256 hash;sha256_init(&hash);unsigned before=cases;
    const unsigned pairs[][2]={{0,12},{12,0},{10,1},{1,10},{11,7},{7,11},{7,10},{10,7},{7,0},{0,7},{7,12},{6,13},{14,5},{1,1},{4,1},{1,4}};
    for(unsigned format=0;format<4;++format)for(unsigned op=5;op<=(format<2?14u:16u);++op)
    for(unsigned sample=0;sample<16;++sample)for(unsigned controls=0;controls<4;++controls)for(unsigned memory=0;memory<2;++memory) {
        uint64_t values[15];memcpy(values,edges[format&1u],sizeof edges[0]);
        values[12]=width(format)==4?UINT64_C(0x80000000):UINT64_C(0x8000000000000000);
        values[13]=values[6]|values[12];values[14]=values[5]|values[12];
        _Alignas(16) uint8_t a[16],b[16];
        for(unsigned at=0;at<16;at+=width(format)) {
            const unsigned p=(sample+(at/width(format))*3)%16;
            put(a+at,values[pairs[p][0]],width(format));put(b+at,values[pairs[p][1]],width(format));
        }
        const uint32_t mxcsr=(controls&1u?0:0x1f80u)|(controls&2u?0x40u:0)|(sample&1u?0x3fu:0);
        cmp_one(mode,format,op,a,b,mxcsr,memory,&hash);
    }
    uint32_t words[8];sha256_finish(&hash,words);char actual[65];for(unsigned i=0;i<8;++i)snprintf(actual+i*8,9,"%08"PRIx32,words[i]);
    if(expected&&strcmp(expected,actual)){fprintf(stderr,"compare corpus %s expected %s\n",actual,expected);abort();}
    printf("SSE comparisons %s: %u native/guest cases PASS corpus=%s\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases-before,actual);
}
static void cmp_decoder_controls(SkrX64RunMode mode) {
    Fixture f;init(&f);gates(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x1f80;
    for(unsigned at=0;at<16;at+=4){put(s.fx.xmm[0]+at,0x3f800000,4);put(f.data+at,0x40000000,4);}
    uint8_t rip[]={0x0f,0xc2,0x05,0,0,0,0,0xff};
    put(rip+3,(uint32_t)(DATA_VA-(s.rip+sizeof rip)),4);SkrX64RunResult r;
    assert(execute(&f,&s,rip,sizeof rip,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.memory_address==DATA_VA);
    for(unsigned i=0;i<16;++i)assert(s.fx.xmm[0][i]==0xff);
    assert(skr_x64_decode_system(rip,sizeof rip-1,WITNESS_PC).incomplete);
    uint8_t longest[16];memset(longest,0x2e,8);memcpy(longest+7,rip,sizeof rip);
    assert(skr_x64_decode_system(longest,15,WITNESS_PC).length==15);
    memmove(longest+8,longest+7,8);longest[7]=0x2e;
    assert(skr_x64_decode_system(longest,16,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    init(&f);gates(&f);s=initial();s.fx.mxcsr=0;s.registers[2]=DATA_VA;
    f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;pte(&f,DATA_VA,0);SkrX64SystemState before=s;
    uint8_t locked[]={0xf0,0x0f,0xc2,0x02,0};
    assert(execute(&f,&s,locked,sizeof locked,mode,&r)==SKR_X64_RUN_HALTED&&r.interrupt_vector==6);
    assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
    puts("SSE compare RIP-relative immediate, length/fetch and LOCK priority PASS");
}
int main(int argc,char **argv) {
    const char *digest=argc==2&&strlen(argv[1])==64?argv[1]:NULL;
#if defined(__x86_64__)
    if(!digest&&(argc!=2||strcmp(argv[1],"--record-native")))return 2;
    struct sigaction action={.sa_sigaction=trap,.sa_flags=SA_SIGINFO};sigemptyset(&action.sa_mask);assert(!sigaction(SIGFPE,&action,NULL));
#else
    if(!digest)return 2;
#endif
    cmp_all(SKR_X64_RUN_REFERENCE,digest);cmp_decoder_controls(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE){cmp_all(SKR_X64_RUN_NATIVE,digest);cmp_decoder_controls(SKR_X64_RUN_NATIVE);}
    return 0;
}
