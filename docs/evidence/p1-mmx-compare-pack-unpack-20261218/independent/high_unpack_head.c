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
int main(void) {
    const struct rlimit no_core = {0,0}; assert(!setrlimit(RLIMIT_CORE,&no_core));
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *memory=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(memory!=MAP_FAILED); memset(memory,0x55,2*page);
    assert(!mprotect(memory,page,PROT_NONE));
    for(unsigned op=0;op<3;++op) {
        const pid_t child=fork(); assert(child>=0);
        if(!child) {
            const uint8_t *source=memory+page-4;
            const uint64_t left=UINT64_C(0x8877665544332211);
#define LOAD(instruction) __asm__ volatile("movq %[left],%%mm5; " instruction " (%[source]),%%mm5; emms" \
                : :[left]"m"(left),[source]"r"(source):"mm5","memory")
            if(op==0) { LOAD("punpckhbw"); }
            else if(op==1) { LOAD("punpckhwd"); }
            else { LOAD("punpckhdq"); }
#undef LOAD
            _exit(0);
        }
        int status=0; assert(waitpid(child,&status,0)==child);
        assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGSEGV);
    }
    assert(!munmap(memory,2*page));
    puts("Independent PUNPCKH head guard PASS: all 3 fault with unreadable low32 and readable high32");
    return 0;
}
