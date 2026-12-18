#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static void word(uint8_t*p,unsigned x){p[0]=(uint8_t)x;p[1]=(uint8_t)(x>>8);}
int main(void){
 _Alignas(16) uint8_t old[512];uint8_t input[108]={0},output[108]={0},physical[8][10]={{0}};
 for(unsigned r=0;r<8;++r){physical[r][7]=0x80;physical[r][8]=0xff;physical[r][9]=0x3f;}
 memset(physical[4],0,10);physical[6][8]=0xff;physical[6][9]=0x7f;physical[7][7]=0;
 word(input,0x37f);word(input+4,0x3000);word(input+8,0x55ff);
 for(unsigned i=0;i<8;++i)memcpy(input+28+10*i,physical[(6+i)&7],10);
 __asm__ volatile("fxsave64 %0; frstor %2; fnsave %1; fxrstor64 %0" : "=m"(old),"=m"(output) : "m"(input) : "memory");
 unsigned tag=output[8]|((unsigned)output[9]<<8);assert(tag==0xa1ff);
 assert(output[4]==0&&output[5]==0x30);
 for(unsigned i=0;i<8;++i)assert(!memcmp(output+28+10*i,physical[(6+i)&7],10));
 printf("Native FRSTOR inconsistent full tags 55ff then FNSAVE: a1ff PASS (empty, zero, normal, special; TOP6 retained)\n");return 0;}
