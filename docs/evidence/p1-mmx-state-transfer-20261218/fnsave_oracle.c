#include <stdint.h>
#include <stdio.h>
#include <string.h>
int main(void) {
_Alignas(16) uint8_t old[512], in[512], out[108];
__asm__ volatile("fxsave64 %0" : "=m"(old));memset(in,0,512);in[0]=0x7f;in[1]=3;in[3]=0x28;in[4]=0xff;in[24]=0x80;in[25]=0x1f;for(int i=0;i<8;i++){in[32+16*i+7]=0x80;in[32+16*i+8]=0xff;in[32+16*i+9]=0x3f;}
uint64_t x=0x1234;
__asm__ volatile("fxrstor64 %1; movq %%rax, %%mm0; fnsave %0; fxrstor64 %2" : "=m"(out) : "m"(in),"m"(old),"a"(x) : "memory");
printf("MMX then FNSAVE FSW=%02x%02x full-tag=%02x%02x written-exponent=%02x%02x\n",out[5],out[4],out[9],out[8],out[37],out[36]);return 0;}
