#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <unistd.h>
#include <ucontext.h>
extern char div_fault[];
static void observe(int sig,siginfo_t *info,void *context) {
    ucontext_t *u=context;
    struct _libc_fpstate *fp=u->uc_mcontext.fpregs;
    if (!fp) _exit(2);
    uint64_t record[]={sig,info->si_code,(uintptr_t)info->si_addr,
        u->uc_mcontext.gregs[REG_RIP],(uintptr_t)div_fault,
        u->uc_mcontext.gregs[REG_TRAPNO],u->uc_mcontext.gregs[REG_ERR],
        fp->mxcsr,fp->_xmm[0].element[0],fp->_xmm[1].element[0]};
    _exit(write(1,record,sizeof record)==sizeof record ? 0 : 3);
}
int main(void) {
    struct sigaction action={.sa_sigaction=observe,.sa_flags=SA_SIGINFO};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGFPE,&action,0)) return 1;
    uint32_t control=0x1d80;
    __asm__ volatile("ldmxcsr %0\n mov $0x41000000,%%eax\n movd %%eax,%%xmm0\n mov $0x40000000,%%eax\n movd %%eax,%%xmm1\n divss %%xmm1,%%xmm0\n xorps %%xmm1,%%xmm1\n.globl div_fault\ndiv_fault: divss %%xmm1,%%xmm0"::"m"(control):"eax","xmm0","xmm1","memory");
    return 4;
}
