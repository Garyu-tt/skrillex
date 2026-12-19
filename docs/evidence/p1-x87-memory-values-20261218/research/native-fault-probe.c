#define _GNU_SOURCE
#include <assert.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
typedef struct { uint8_t b[10]; } Raw;
typedef struct { _Alignas(16) uint8_t b[512]; } Fx;
static sigjmp_buf jump;
static volatile sig_atomic_t caught;
static Fx interrupted;
static unsigned long error;
static void handler(int signal,siginfo_t *info,void *context) {
    (void)info;ucontext_t *u=context;caught=signal;
    memcpy(interrupted.b,u->uc_mcontext.fpregs,512);
    error=(unsigned long)u->uc_mcontext.gregs[REG_ERR];
    siglongjmp(jump,1);
}
static void put(uint8_t *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(v>>(i*8));}
static unsigned u16(const uint8_t *p){return p[0]|(unsigned)p[1]<<8;}
static void one(uint8_t *memory,unsigned full,unsigned unmask,unsigned store) {
    Fx saved,initial={0},result={0};
    put(initial.b,0x37f^unmask,2);put(initial.b+2,0x4700,2);initial.b[4]=full?255:0;put(initial.b+24,0x1f80,4);
    for(unsigned i=0;i<8;++i){put(initial.b+32+16*i,UINT64_C(0x8000000000000000),8);put(initial.b+40+16*i,0x3fff,2);}
    __asm__ volatile("fxsave64 %0":"=m"(saved)::"memory");
    caught=0;error=0;
    if(!sigsetjmp(jump,1)) {
        if(store)__asm__ volatile("fxrstor64 %[initial]; fstpt %[memory]; fxsave64 %[result]; fxrstor64 %[saved]"
            :[memory]"+m"(*(Raw *)memory),[result]"=m"(result)
            :[initial]"m"(initial),[saved]"m"(saved):"memory");
        else __asm__ volatile("fxrstor64 %[initial]; fldt %[memory]; fxsave64 %[result]; fxrstor64 %[saved]"
            :[result]"=m"(result)
            :[initial]"m"(initial),[saved]"m"(saved),[memory]"m"(*(Raw *)memory):"memory");
    } else { __asm__ volatile("fxrstor64 %0"::"m"(saved):"memory");result=interrupted; }
    printf("%s full=%u unmask=%u signal=%d error=%lu sw=%04x first5=",store?"fst80":"fld80",full,unmask,caught,error,u16(result.b+2));
    for(unsigned i=0;i<5;++i)printf("%02x",memory[i]);puts("");
}
int main(void) {
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);assert(page>=4096);
    uint8_t *memory=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(memory!=MAP_FAILED);
    memset(memory,0xa5,page);assert(!mprotect(memory+page,page,PROT_NONE));
    struct sigaction action={0};action.sa_sigaction=handler;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGSEGV,&action,NULL));assert(!sigaction(SIGFPE,&action,NULL));
    for(unsigned full=0;full<2;++full)for(unsigned unmask=0;unmask<2;++unmask)for(unsigned store=0;store<2;++store)
        one(memory+page-5,full,unmask,store);
    assert(!munmap(memory,2*page));return 0;
}
