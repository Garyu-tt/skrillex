#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>
#if !defined(__x86_64__)
#error Native oracle requires x86-64
#endif
static uint32_t get(const uint8_t *p,unsigned n) {
    uint32_t x=0;for(unsigned i=0;i<n;++i)x|=(uint32_t)p[i]<<(8*i);return x;
}
static void put(uint8_t *p,uint32_t x,unsigned n) {
    for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(x>>(8*i));
}
static void image(uint8_t p[512]) {
    memset(p,0xa5,512);put(p,0x037f,2);put(p+2,0x2800,2);p[4]=0xa5;
    put(p+6,0xe321,2);put(p+8,0xdeadbeef,4);put(p+12,0x1234,2);
    put(p+16,0xabcd1234,4);put(p+20,0x5678,2);put(p+24,0x5f80,4);
    const uint8_t raw[8][10]={{0,0,0,0,0,0,0,0x80,0xff,0x3f},{0},
        {0,0,0,0,0,0,0,0,0,0x80},{1},{1,0,0,0,0,0,0,0,0xff,0x3f},
        {0,0,0,0,0,0,0,0x80,0xff,0x7f},{1,0,0,0,0,0,0,0xc0,0xff,0x7f},
        {0,0,0,0,0,0,0,0x80,0,0}};
    for(unsigned i=0;i<8;++i)memcpy(p+32+16*i,raw[i],10);
    for(unsigned i=0;i<256;++i)p[160+i]=(uint8_t)(i*13u+5u);
}
static unsigned restore_cases,legacy_pointer_cases;
static void observe_restore(const uint8_t in[512],int wide) {
    _Alignas(16) uint8_t saved[512]={0},out[512]={0},legacy[112]={0};
    if(wide) {
        __asm__ volatile("fxsave64 (%0); fxrstor64 (%1); fxsave64 (%2); fnsave (%3); fxrstor64 (%0)"
            : : "r"(saved),"r"(in),"r"(out),"r"(legacy) : "memory");
    } else {
        __asm__ volatile("fxsave64 (%0); fxrstor (%1); fxsave (%2); fnsave (%3); fxrstor64 (%0)"
            : : "r"(saved),"r"(in),"r"(out),"r"(legacy) : "memory");
    }
    const unsigned cw=(get(in,2)&0x1f3f)|0x40;
    unsigned sw=get(in+2,2)&~0x8080u;if(sw&~cw&0x3f)sw|=0x8080;
    assert(get(out,2)==cw && get(out+2,2)==sw && out[4]==in[4]);
    assert(get(legacy,2)==cw && get(legacy+4,2)==sw);
    assert(get(out+24,4)==get(in+24,4));
    assert(!memcmp(out+160,in+160,256));
    unsigned tags=0,top=(sw>>11)&7u;const unsigned logical_tags[]={0,1,1,2,2,2,2,2};
    for(unsigned i=0;i<8;++i) {
        assert(!memcmp(out+32+16*i,in+32+16*i,10));
        assert(!memcmp(legacy+28+10*i,in+32+16*i,10));
        unsigned slot=(top+i)&7u;tags|=((in[4]&(1u<<slot))?logical_tags[i]:3u)<<(slot*2u);
    }
    assert(get(legacy+8,2)==tags);
    /* AMD suppresses error-pointer restoration when the reconstructed ES=0.
     * Compare common Intel/AMD pointer behavior only when ES=1. */
    if(sw&0x80) {
        assert(get(out+6,2)==(get(in+6,2)&0x7ff));
        assert(get(out+8,4)==get(in+8,4) && get(out+16,4)==get(in+16,4));
        if(wide)assert(get(out+12,4)==get(in+12,4) && get(out+20,4)==get(in+20,4));
        else {if(get(out+12,2)!=get(in+12,2)||get(out+20,2)!=get(in+20,2))fprintf(stderr,"selector difference cw=%04x sw=%04x fcs=%04x/%04x fds=%04x/%04x input12full=%08x input20full=%08x\n",get(in,2),get(in+2,2),get(out+12,2),get(in+12,2),get(out+20,2),get(in+20,2),get(in+12,4),get(in+20,4));assert(get(out+12,2)==get(in+12,2) && get(out+20,2)==get(in+20,2));++legacy_pointer_cases;}
    }
    ++restore_cases;
}
static void observe_mxcsr(uint32_t input,unsigned offset) {
    uint8_t area[24];memset(area,0xa5,sizeof area);put(area+offset,input,4);
    uint32_t saved=0,output=0;unsigned long before,after;
    __asm__ volatile("stmxcsr %[saved]; pushfq; popq %[before]; ldmxcsr (%[input]); stmxcsr %[output]; pushfq; popq %[after]; ldmxcsr %[saved]"
        : [saved]"=m"(saved),[output]"=m"(output),[before]"=&r"(before),[after]"=&r"(after)
        : [input]"r"(area+offset) : "memory");
    assert(output==input && before==after && get(area+offset,4)==input);
    for(unsigned i=0;i<24;++i)if(i<offset||i>=offset+4)assert(area[i]==0xa5);
}
static _Alignas(16) uint8_t expected[512];
static void signal_fault(int signal,siginfo_t *info,void *context) {
    ucontext_t *u=context;const struct _libc_fpstate *fp=u->uc_mcontext.fpregs;
    if(!fp || fp->mxcsr!=get(expected+24,4) || fp->cwd!=get(expected,2) || fp->swd!=get(expected+2,2))_exit(46);
    _exit(signal==SIGSEGV?(info->si_code==SEGV_ACCERR?42:info->si_code==SI_KERNEL?43:44):45);
}
static void trigger(const uint8_t *p,unsigned instruction) {
    if(instruction==0)__asm__ volatile("fxsave64 (%0); fxrstor (%1); fxrstor64 (%0)" : : "r"(expected),"r"(p) : "memory");
    else if(instruction==1)__asm__ volatile("fxsave64 (%0); ldmxcsr (%1); fxrstor64 (%0)" : : "r"(expected),"r"(p) : "memory");
    else __asm__ volatile("fxsave64 (%0); stmxcsr (%1)" : : "r"(expected),"r"(p) : "memory");
}
int main(void) {
    _Alignas(16) uint8_t in[512];image(in);
    for(unsigned cw=0;cw<65536;++cw){put(in,cw,2);put(in+2,0x2841,2);observe_restore(in,0);}
    put(in,0x037a,2);
    for(unsigned sw=0;sw<65536;++sw){put(in+2,sw,2);observe_restore(in,0);}
    put(in,0x037f,2);
    for(unsigned top=0;top<8;++top)for(unsigned ftw=0;ftw<256;++ftw) {
        put(in+2,top<<11,2);in[4]=(uint8_t)ftw;observe_restore(in,0);
    }
    image(in);put(in,0,2);put(in+2,0x2881,2);put(in+8,0x34567890,4);put(in+12,0x12,4);
    put(in+16,0x78912340,4);put(in+20,0x56,4);observe_restore(in,1);
    unsigned mx_cases=0;
    for(unsigned value=0;value<=0xffff;++value)if(!(value&~0xffbfu)){observe_mxcsr(value,value&15u);++mx_cases;}
    long page=sysconf(_SC_PAGESIZE);assert(page==4096);
    uint8_t *area=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);assert(area!=MAP_FAILED);
    memset(area,0xa5,(size_t)page);image(area+32);image(area+page-512);
    assert(!mprotect(area+page,(size_t)page,PROT_NONE));
    struct sigaction action={0};action.sa_sigaction=signal_fault;action.sa_flags=SA_SIGINFO;assert(!sigaction(SIGSEGV,&action,NULL));
    const struct rlimit core={0,0};assert(!setrlimit(RLIMIT_CORE,&core));
    unsigned aligned=0,gp=0,pf=0;
    for(unsigned i=0;i<22;++i) {
        unsigned instruction=i>=18?(i==21?2:1):0;size_t at;
        if(i<16)at=32+i;else if(i==16)at=(size_t)page-512;else if(i==17)at=(size_t)page-256;
        else if(i==18)at=33;else if(i==19)at=64;else at=(size_t)page-2;
        if(i==18)put(area+at,0x5f80,4);
        if(i==19)put(area+at,0x80000000u,4);
        uint8_t old[2];memcpy(old,area+page-2,2);
        pid_t child=fork();assert(child>=0);
        if(!child){trigger(area+at,instruction);_exit(0);}
        int status;assert(waitpid(child,&status,0)==child && WIFEXITED(status));unsigned code=WEXITSTATUS(status);
        if(i==0||i==16||i==18){assert(code==0);++aligned;}
        else if(i==17||i>=20){assert(code==42);++pf;}
        else {assert(code==43);++gp;}
        if(i==21)assert(!memcmp(old,area+page-2,2));
    }
    printf("Native AMD64 FX: %u raw legacy/wide restores, all65536 FCW/all65536 FSW, allFTW/TOP, %u qualified pointer cases; %u MXCSR values/unaligned/flags; %u successes,%u #GP,%u #PF with saved control/MXCSR unchanged PASS\n",restore_cases,legacy_pointer_cases,mx_cases,aligned,gp,pf);
    assert(!munmap(area,(size_t)page*2));return 0;
}
