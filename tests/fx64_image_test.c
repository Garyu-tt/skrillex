#include <assert.h>
#include <stdio.h>
#include "skrillex/x87_fx64_image.h"
int main(void) {
    unsigned accepted=0;
    for(unsigned top=0;top<8;++top)
    for(unsigned tagmask=0;tagmask<256;++tagmask) {
        _Alignas(16) uint8_t blob[512]={0}, output[512]={0};
        skr_x87_legacy_write_le(blob,0x037fu,2);
        skr_x87_legacy_write_le(blob+2,top<<11,2);
        blob[4]=(uint8_t)tagmask;
        skr_fx64_write_pointer(blob+8,UINT64_C(0x12345678abc));
        skr_fx64_write_pointer(blob+16,UINT64_C(0x23456789abc));
        skr_x87_legacy_write_le(blob+24,0x5f80u,4);
        for(unsigned i=0;i<8;++i) {
            uint8_t *v=blob+32+16*i;
            switch(i%4) {
                case 0: v[7]=0x80;v[8]=0xff;v[9]=0x3f;break;
                case 1: v[9]=0x80;break;
                case 2: v[0]=1;break;
                case 3: v[7]=0x80;v[8]=0xff;v[9]=0x7f;break;
            }
        }
        for(unsigned i=0;i<256;++i) blob[160+i]=(uint8_t)(i+tagmask+top);
        SkrX87Fx64Image state={0};
        assert(skr_fx64_decode(&state,blob,sizeof blob,0xffbfu));
        for(unsigned i=0;i<8;++i) {
            unsigned slot=(top+i)&7u;
            unsigned expected=tagmask&(1u<<slot)?(i%4<2?i%4:2u):3u;
            assert(((state.tag>>(2u*slot))&3u)==expected);
        }
        skr_fx64_encode(output,&state,0);
        assert(!memcmp(output,blob,SKR_X87_FX64_DEFINED));
        const SkrX87Fx64Image before=state;
        blob[27]=0x80;
        assert(!skr_fx64_decode(&state,blob,sizeof blob,0xffbfu));
        assert(!memcmp(&state,&before,sizeof state));
        assert(!skr_fx64_decode(&state,blob,sizeof blob-1,0xffbfu));
        ++accepted;
    }
    printf("FX64 image: %u tag/TOP combinations and rejected malformed images PASS\n",accepted);
}
