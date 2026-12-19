#define _GNU_SOURCE
#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#if !defined(__x86_64__)
#error Native oracle requires an x86-64 CPU
#endif
static void observed(const uint8_t a[16],const uint8_t b[16],uint8_t out[16],unsigned form) {
    unsigned long before,after;uint32_t mx0,mx1;
    if(form==0) {
        __asm__ volatile("movdqu (%[a]),%%xmm0; movdqu (%[b]),%%xmm1; stmxcsr %[mx0]; pushfq; popq %[before]; pminub %%xmm1,%%xmm0; pushfq; popq %[after]; stmxcsr %[mx1]; movdqu %%xmm0,(%[out])"
            : [before]"=&r"(before),[after]"=&r"(after),[mx0]"=m"(mx0),[mx1]"=m"(mx1) : [a]"r"(a),[b]"r"(b),[out]"r"(out) : "xmm0","xmm1","memory");
    } else if(form==1) {
        __asm__ volatile("movdqu (%[a]),%%xmm0; stmxcsr %[mx0]; pushfq; popq %[before]; pminub (%[b]),%%xmm0; pushfq; popq %[after]; stmxcsr %[mx1]; movdqu %%xmm0,(%[out])"
            : [before]"=&r"(before),[after]"=&r"(after),[mx0]"=m"(mx0),[mx1]"=m"(mx1) : [a]"r"(a),[b]"r"(b),[out]"r"(out) : "xmm0","memory");
    } else if(form==2) {
        __asm__ volatile("movdqu (%[a]),%%xmm0; movdqu (%[b]),%%xmm1; stmxcsr %[mx0]; pushfq; popq %[before]; .byte 0x66,0x48,0x0f,0xda,0xc1; pushfq; popq %[after]; stmxcsr %[mx1]; movdqu %%xmm0,(%[out])"
            : [before]"=&r"(before),[after]"=&r"(after),[mx0]"=m"(mx0),[mx1]"=m"(mx1) : [a]"r"(a),[b]"r"(b),[out]"r"(out) : "xmm0","xmm1","memory");
    } else {
        __asm__ volatile("movdqu (%[a]),%%xmm0; stmxcsr %[mx0]; pushfq; popq %[before]; pminub %%xmm0,%%xmm0; pushfq; popq %[after]; stmxcsr %[mx1]; movdqu %%xmm0,(%[out])"
            : [before]"=&r"(before),[after]"=&r"(after),[mx0]"=m"(mx0),[mx1]"=m"(mx1) : [a]"r"(a),[out]"r"(out) : "xmm0","memory");
    }
    assert(before==after && mx0==mx1);
}
static void fault_handler(int signal,siginfo_t *info,void *context) {
    (void)context;_exit(signal==SIGSEGV?(info->si_code==SEGV_ACCERR?42:info->si_code==SI_KERNEL?43:44):45);
}
int main(void) {
    _Alignas(16) uint8_t a[16],b[16],out[16];unsigned cases=0;
    for(unsigned x=0;x<256;++x)for(unsigned chunk=0;chunk<16;++chunk) {
        for(unsigned i=0;i<16;++i){a[i]=(uint8_t)x;b[i]=(uint8_t)(chunk*16+i);}
        for(unsigned form=0;form<4;++form) {
            observed(a,b,out,form);for(unsigned i=0;i<16;++i)assert(out[i]==(form==3?a[i]:(a[i]<b[i]?a[i]:b[i])));++cases;
        }
    }
    long page=sysconf(_SC_PAGESIZE);assert(page==4096);
    uint8_t *area=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(area!=MAP_FAILED);
    memset(area,1,(size_t)page);assert(!mprotect(area+page,(size_t)page,PROT_NONE));
    const struct rlimit core={0,0};assert(!setrlimit(RLIMIT_CORE,&core));
    struct sigaction action={0};action.sa_sigaction=fault_handler;action.sa_flags=SA_SIGINFO;assert(!sigaction(SIGSEGV,&action,NULL));
    unsigned aligned=0,gp=0,pf=0;
    for(unsigned i=0;i<18;++i) {
        size_t at=i<16?32+i:i==16?(size_t)page-16:(size_t)page;
        pid_t child=fork();assert(child>=0);
        if(!child){observed(a,area+at,out,1);_exit(0);}
        int status;assert(waitpid(child,&status,0)==child && WIFEXITED(status));unsigned code=WEXITSTATUS(status);
        if(i==0||i==16){assert(code==0);++aligned;}
        else if(i==17){assert(code==42);++pf;}
        else {assert(code==43);++gp;}
    }
    printf("Native AMD64 PMINUB: %u vector cases (register,memory,REX.W,self-alias), flags/MXCSR unchanged; %u aligned, %u alignment #GP, %u PROT_NONE #PF PASS\n",cases,aligned,gp,pf);
    assert(!munmap(area,(size_t)page*2));return 0;
}
