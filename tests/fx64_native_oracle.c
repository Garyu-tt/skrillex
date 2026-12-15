#include <assert.h>
#include <stdio.h>
#include "skrillex/x87_fx64_image.h"

typedef struct { _Alignas(16) uint8_t b[512]; } Area;
int main(void) {
    unsigned compared = 0;
    for(unsigned top=0; top<8; ++top)
    for(unsigned variant=0; variant<8; ++variant) {
        Area input={0}, native={0}, prior={0};
        uint8_t expected[416]={0};
        skr_x87_legacy_write_le(input.b,0x037f,2);
        skr_x87_legacy_write_le(input.b+2,top<<11,2);
        input.b[4]=(uint8_t)(0xa9u ^ (variant<<2));
        skr_x87_legacy_write_le(input.b+6,0x321u,2);
        skr_fx64_write_pointer(input.b+8,UINT64_C(0x12345678000)+variant);
        skr_fx64_write_pointer(input.b+16,UINT64_C(0x23456789000)+top);
        skr_x87_legacy_write_le(input.b+24,0x1f80u+(variant&3u)*0x2000u,4);
        for(unsigned i=0;i<8;++i) {
            input.b[32+16*i+7]=i&1u ? 0x80u : 0;
            input.b[32+16*i+8]=i&1u ? 0xffu : 0;
            input.b[32+16*i+9]=i&1u ? 0x3fu : 0;
        }
        for(unsigned i=0;i<256;++i) input.b[160+i]=(uint8_t)(i+variant+top*17u);
        SkrX87Fx64Image state={0};
        assert(skr_fx64_decode(&state,input.b,512,0xffbfu));
        skr_fx64_encode(expected,&state,0xffbfu);
        __asm__ volatile("fxsave64 %0; fxrstor64 %2; fxsave64 %1; fxrstor64 %0"
                         :"=m"(prior),"=m"(native):"m"(input):"memory");
        /* This hosted CPU clears FOP/FIP/FDP for these no-exception images. */
        assert(!memcmp(native.b,expected,5) && !memcmp(native.b+24,expected+24,4));
        for(unsigned i=0;i<8;++i)
            assert(!memcmp(native.b+32+16*i,expected+32+16*i,10));
        assert(!memcmp(native.b+160,expected+160,256));
        ++compared;
    }
    printf("FXRSTOR64 / FXSAVE64 host oracle: %u register, tag and MXCSR comparisons PASS\n",compared);
}
