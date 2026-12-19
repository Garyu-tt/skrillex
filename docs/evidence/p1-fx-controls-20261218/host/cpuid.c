#include <stdio.h>
#include <cpuid.h>
int main(void){unsigned a,b,c,d;__cpuid_count(7,0,a,b,c,d);printf("leaf7 ebx=%08x FPU_CS_DS_deprecated=%u\n",b,(b>>13)&1);__cpuid_count(0x80000001,0,a,b,c,d);printf("leaf80000001 ebx=%08x ecx=%08x edx=%08x\n",b,c,d);return 0;}
