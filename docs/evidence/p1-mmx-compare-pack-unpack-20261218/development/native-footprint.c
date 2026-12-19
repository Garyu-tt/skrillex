#define _GNU_SOURCE
#include <assert.h>
#include <inttypes.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
static sigjmp_buf jump;
static volatile sig_atomic_t trap;
static void fault(int signal,siginfo_t *info,void *context) {
    (void)signal;(void)info;
    trap=(sig_atomic_t)((ucontext_t *)context)->uc_mcontext.gregs[REG_TRAPNO];
    siglongjmp(jump,1);
}
#define CASE(OP,INSN) case OP: __asm__ volatile("movq %[left],%%mm0; " INSN " (%[right]),%%mm0; movq %%mm0,%[out]" \
    :[out]"=m"(out):[left]"m"(left),[right]"r"(right):"mm0","memory"); break
static uint64_t execute(unsigned op,const uint8_t *right) {
    const uint64_t left=UINT64_C(0x8877665544332211);uint64_t out;
    switch(op) {
    CASE(0x60,"punpcklbw"); CASE(0x61,"punpcklwd"); CASE(0x62,"punpckldq");
    CASE(0x63,"packsswb"); CASE(0x64,"pcmpgtb"); CASE(0x65,"pcmpgtw"); CASE(0x66,"pcmpgtd");
    CASE(0x67,"packuswb"); CASE(0x68,"punpckhbw"); CASE(0x69,"punpckhwd"); CASE(0x6a,"punpckhdq");
    CASE(0x6b,"packssdw"); CASE(0x74,"pcmpeqb"); CASE(0x75,"pcmpeqw"); CASE(0x76,"pcmpeqd");
    default:assert(0);return 0;
    }
    return out;
}
int main(void) {
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *p=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(p!=MAP_FAILED);memset(p,0x55,page);assert(!mprotect(p+page,page,PROT_NONE));
    struct sigaction action={0},old;action.sa_sigaction=fault;action.sa_flags=SA_SIGINFO;
    sigemptyset(&action.sa_mask);assert(!sigaction(SIGSEGV,&action,&old));
    _Alignas(16) uint8_t saved[512];__asm__ volatile("fxsave64 %0":"=m"(saved));
    for(volatile unsigned i=0;i<15;++i) {
        const unsigned op=i<12?0x60+i:0x74+i-12;
        for(volatile unsigned available=0;available<=8;++available) {
            trap=0;volatile uint64_t out=0;
            if(!sigsetjmp(jump,1))out=execute(op,p+page-available);
            __asm__ volatile("fxrstor64 %0"::"m"(saved):"memory");
            printf("opcode=%02x available=%u trap=%d value=%016"PRIx64"\n",op,available,trap,out);
        }
    }
    assert(!sigaction(SIGSEGV,&old,NULL));assert(!munmap(p,2*page));
    return 0;
}
