#!/usr/bin/env python3
# Independent native instruction oracle; generated source is byte-for-byte the
# reviewed source pinned by review.json. Emit to stdout, then compile on x86_64.
import sys

HEADER = r'''#include <assert.h>
#include <immintrin.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
typedef void (*oracle_fn)(const void *, const void *, void *, unsigned);
'''

TEMPLATE = r'''static void oracle_@INDEX@(const void *a,const void *b,void *out,unsigned form) { switch(form) {
case 0: __asm__ volatile("movdqu (%%rdi),%%xmm0\n\t movdqu (%%rsi),%%xmm1\n\t .byte 0x66,0xf,0xc6,0xc1,@IMM@\n\t movdqu %%xmm0,(%%rdx)" : : "D"(a), "S"(b), "d"(out) : "xmm0", "xmm1", "memory"); return;
case 1: __asm__ volatile("movdqu (%%rdi),%%xmm0\n\t movdqu (%%rsi),%%xmm1\n\t .byte 0x66,0x48,0xf,0xc6,0xc1,@IMM@\n\t movdqu %%xmm0,(%%rdx)" : : "D"(a), "S"(b), "d"(out) : "xmm0", "xmm1", "memory"); return;
case 2: __asm__ volatile("movdqu (%%rdi),%%xmm0\n\t movdqu (%%rsi),%%xmm1\n\t .byte 0x66,0xf,0xc6,0xc0,@IMM@\n\t movdqu %%xmm0,(%%rdx)" : : "D"(a), "S"(b), "d"(out) : "xmm0", "xmm1", "memory"); return;
case 3: __asm__ volatile("movdqu (%%rdi),%%xmm0\n\t movdqu (%%rsi),%%xmm1\n\t .byte 0x66,0x48,0xf,0xc6,0xc0,@IMM@\n\t movdqu %%xmm0,(%%rdx)" : : "D"(a), "S"(b), "d"(out) : "xmm0", "xmm1", "memory"); return;
case 4: __asm__ volatile("movdqu (%%rdi),%%xmm0\n\t movdqu (%%rsi),%%xmm1\n\t .byte 0x66,0xf,0xc6,0x6,@IMM@\n\t movdqu %%xmm0,(%%rdx)" : : "D"(a), "S"(b), "d"(out) : "xmm0", "xmm1", "memory"); return;
case 5: __asm__ volatile("movdqu (%%rdi),%%xmm0\n\t movdqu (%%rsi),%%xmm1\n\t .byte 0x66,0x48,0xf,0xc6,0x6,@IMM@\n\t movdqu %%xmm0,(%%rdx)" : : "D"(a), "S"(b), "d"(out) : "xmm0", "xmm1", "memory"); return;default: abort();}}
'''

TAIL = r'''
int main(void) {
 struct rlimit core = {0,0}; assert(setrlimit(RLIMIT_CORE,&core)==0);
 _Alignas(16) uint64_t a[2]={UINT64_C(0x8000000000000000),UINT64_C(0x7ff0000000000023)};
 _Alignas(16) uint64_t b[4]={UINT64_C(0x123456789abcdef0),UINT64_C(0xfff0000000000045),UINT64_C(0x7ff8000000001234),0};
 _Alignas(16) uint64_t out[2];
 unsigned mxcsr = _mm_getcsr();
 for(unsigned imm=0;imm<256;++imm) for(unsigned form=0;form<6;++form) {
  funcs[imm](a,b,out,form);
  assert(out[0]==a[imm&1]);
  assert(out[1]==((form==2||form==3)?a:b)[(imm>>1)&1]);
  assert(_mm_getcsr()==mxcsr);
 }
 unsigned aligned=0, faults=0;
 for(unsigned form=4;form<6;++form) for(unsigned imm=0;imm<4;imm+=3) for(unsigned offset=0;offset<16;++offset) {
  pid_t child=fork(); assert(child>=0);
  if(child==0) {funcs[imm](a,(const unsigned char *)b+offset,out,form); _exit(0);}
  int status=0; assert(waitpid(child,&status,0)==child);
  if(offset==0) {assert(WIFEXITED(status)&&WEXITSTATUS(status)==0);++aligned;}
  else {assert(WIFSIGNALED(status)&&WTERMSIG(status)==SIGSEGV);++faults;}
 }
 printf("{\"cpu_arch\":\"x86_64\",\"immediates\":256,\"lane_alias_rex_memory_cases\":1536,\"mxcsr_unchanged\":true,\"aligned_memory_controls\":%u,\"unaligned_memory_sigsegv\":%u,\"result\":\"PASS\"}\n",aligned,faults);
 return 0;
}
'''

sys.stdout.write(HEADER)
for i in range(256):
    sys.stdout.write(TEMPLATE.replace('@INDEX@', str(i)).replace('@IMM@', hex(i)))
sys.stdout.write('static oracle_fn funcs[256]={' + ','.join('oracle_' + str(i) for i in range(256)) + '};\n')
sys.stdout.write(TAIL)
