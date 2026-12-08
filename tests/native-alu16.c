/* Optional native x86-64 oracle for the interpreter's word ALU helper.
 * Host only: gcc -std=c11 -O2 -mno-red-zone tests/native-alu16.c -lm -o /tmp/native-alu16
 * No guest/game data; not a test of decode, ARM lowering or physical Switch. */
#if !defined(__x86_64__) || !defined(__GNUC__) || defined(__SWITCH__)
#error Native oracle requires an x86-64 GNU-compatible host compiler
#endif
#define main skrillex_runtime_main
#include "../source/main.c"
#undef main
#include <assert.h>

/* -mno-red-zone is required because pushfq writes below RSP. The stack
 * pointer is restored in the same asm block; no call occurs in the block. */
#define ORACLE(op) __asm__ volatile("bt $0,%[carry]\n\t" op " %w[src],%w[dst]\n\tpushfq\n\tpopq %[flags]" : [dst] "+r"(dst), [flags] "=r"(flags) : [src] "r"(src), [carry] "r"(carry) : "cc", "memory")
static uint64_t native_word(unsigned group,uint32_t a,uint32_t b,unsigned carry,uint32_t *out){
 uint32_t dst=a,src=b;uint64_t flags;
 switch(group){
 case 0:ORACLE("addw");break;case 1:ORACLE("orw");break;
 case 2:ORACLE("adcw");break;case 3:ORACLE("sbbw");break;
 case 4:ORACLE("andw");break;case 5:ORACLE("subw");break;
 case 6:ORACLE("xorw");break;case 7:ORACLE("cmpw");break;
 default:abort();
 }
 *out=dst&65535u;return flags;
}
#undef ORACLE
static void compare_word(unsigned group,uint32_t a,uint32_t b,unsigned carry){
 uint32_t expected;uint64_t native=native_word(group,a,b,carry,&expected);
 cflag=carry;zflag=sflag=oflag=pflag=aflag=1;dflag=carry;
 uint32_t actual=alu16(group,a,b);
 if(group!=7)assert(actual==expected);
 unsigned modeled=cflag|(pflag<<2)|(aflag<<4)|(zflag<<6)|(sflag<<7)|(oflag<<11);
 /* Logical instructions leave AF undefined on native x86. */
 unsigned mask=(group==1||group==4||group==6)?0x8c5u:0x8d5u;
 assert((modeled&mask)==(native&mask));assert(dflag==carry);
}
int main(void){
 const uint32_t boundaries[]={0,1,0x7f,0x80,0xff,0x100,0x7fff,0x8000,0xfffe,0xffff};
 unsigned count=0;
 for(unsigned g=0;g<8;g++)for(unsigned carry=0;carry<2;carry++)
 for(unsigned i=0;i<sizeof boundaries/sizeof *boundaries;i++)for(unsigned a=0;a<65536;a++){
  compare_word(g,a,boundaries[i],carry);count++;
 }
 printf("Native word ALU oracle: %u cases PASS\n",count);return 0;
}
