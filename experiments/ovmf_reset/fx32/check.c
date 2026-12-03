/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lanes.h"
#include <assert.h>
int main(void) {
    uint8_t ram[544], expected[544];
    Fx32Lanes src={.mxcsr=0x3f80}, dst={0};
    for (unsigned i=0;i<8;i++)
        for (unsigned j=0;j<16;j++) src.xmm[i][j]=(uint8_t)(16*i+j);
    memset(ram,0xa5,sizeof ram);
    memcpy(expected,ram,sizeof ram);
    memcpy(expected+40,"\x80\x3f\0\0\xbf\xff\0\0",8);
    memcpy(expected+176,src.xmm,128);
    assert(fx32_lanes_transfer(&src,0xffbf,ram,sizeof ram,16,0));
    assert(!memcmp(ram,expected,sizeof ram));
    assert(fx32_lanes_transfer(&dst,0xffbf,ram,sizeof ram,16,1));
    assert(!memcmp(&src,&dst,sizeof dst));
    for (int restore=0;restore<=1;restore++) {
        assert(!fx32_lanes_transfer(&dst,0xffbf,ram,sizeof ram,17,restore));
        assert(!fx32_lanes_transfer(&dst,0xffbf,ram,527,16,restore));
        assert(!memcmp(ram,expected,sizeof ram) && !memcmp(&src,&dst,sizeof dst));
    }
    ram[43]=0x80;
    ram[176]^=1;
    assert(!fx32_lanes_transfer(&dst,0xffbf,ram,sizeof ram,16,1));
    assert(!memcmp(&src,&dst,sizeof dst));
    return 0;
}
