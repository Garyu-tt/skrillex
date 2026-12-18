#define _GNU_SOURCE
#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t get(const uint8_t *p, unsigned n) {
    uint64_t x=0; for(unsigned i=0;i<n;++i)x|=(uint64_t)p[i]<<(8*i); return x;
}
static void put(uint8_t *p,uint64_t x,unsigned n) {
    for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(x>>(8*i));
}
int main(void) {
    _Alignas(16) uint8_t saved[512], input[512], output[512], wide[512];
    const uint16_t cw[]={0,0xffff,0x037f,0x1234,0x1f3f};
    for(unsigned k=0;k<sizeof cw/sizeof cw[0];++k) {
        memset(input,0,sizeof input);memset(output,0xa5,sizeof output);memset(wide,0xa5,sizeof wide);
        put(input,cw[k],2);put(input+2,0x2800,2);input[4]=0xff;put(input+6,0x4321,2);
        put(input+8,0xdeadbeef,4);put(input+12,0x1234,2);put(input+16,0xabcd1234,4);put(input+20,0x5678,2);
        put(input+24,0x5f80,4);
        for(unsigned i=0;i<8;++i){input[32+16*i+7]=0x80;input[32+16*i+8]=0xff;input[32+16*i+9]=0x3f;}
        for(unsigned i=0;i<256;++i)input[160+i]=(uint8_t)(i^k);
        __asm__ volatile("fxsave64 (%0)\n\tfxrstor (%1)\n\tfxsave (%2)\n\tfxsave64 (%3)\n\tfxrstor64 (%0)"
                         : : "r"(saved),"r"(input),"r"(output),"r"(wide) : "memory");
        printf("cw=%04x->%04" PRIx64 " sw=%04" PRIx64 " tag=%02x fop=%04" PRIx64
               " ip=%08" PRIx64 " cs=%04" PRIx64 " dp=%08" PRIx64 " ds=%04" PRIx64
               " wideip=%016" PRIx64 " widedp=%016" PRIx64 " mxcsr=%08" PRIx64 " mask=%08" PRIx64 "\n",
               cw[k],get(output,2),get(output+2,2),output[4],get(output+6,2),get(output+8,4),get(output+12,2),
               get(output+16,4),get(output+20,2),get(wide+8,8),get(wide+16,8),get(output+24,4),get(output+28,4));
        assert(!memcmp(input+160,output+160,256));
    }
    return 0;
}
