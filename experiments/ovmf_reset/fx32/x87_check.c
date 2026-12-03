/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "x87.h"
#include <assert.h>
#include <stdio.h>
int main(int argc,char **argv) {
    uint8_t ram[512], copy[512];
    Fx32State a={.control=0x37f,.status=5u<<11,.occupied=0xa9,.opcode=0x527,
                 .ip=0x12345678,.dp=0x87654321,.cs=8,.ds=16,.lanes={.mxcsr=0x1f80}}, b={0};
    memset(ram,0xa5,sizeof ram);
    for (unsigned r=0;r<8;r++)
        for (unsigned j=0;j<10;j++) a.physical[r][j]=(uint8_t)(16*r+j);
    assert(fx32_transfer(&a,0xffbf,ram,512,0,0));
    for (unsigned i=0;i<8;i++) {
        assert(!memcmp(ram+32+16*i,a.physical[(5+i)&7],10));
        for (unsigned j=10;j<16;j++) assert(ram[32+16*i+j]==0xa5);
    }
    assert(ram[4]==0xa9 && ram[5]==0xa5 && ram[14]==0xa5 && ram[22]==0xa5);
    assert(fx32_transfer(&b,0xffbf,ram,512,0,1));
    assert(b.opcode==a.opcode && b.cs==8 && b.ds==16 && b.ip==a.ip && b.dp==a.dp);
    assert(b.control==a.control && b.status==a.status && b.occupied==a.occupied);
    assert(!memcmp(a.physical,b.physical,sizeof a.physical));
    ram[27]=0xff;
    ram[4]=0;
    memcpy(copy,ram,512);
    Fx32State before=b;
    assert(!fx32_transfer(&b,0xffbf,ram,512,0,1));
    assert(!fx32_transfer(&b,0xffbf,ram,511,0,0));
    assert(!fx32_transfer(&b,0xffbf,ram,512,1,1));
    assert(!memcmp(&before,&b,sizeof b) && !memcmp(copy,ram,512));
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb");
    assert(f && fgetc(f)=='P' && fread(ram,1,512,f)==512 && fgetc(f)==EOF);
    fclose(f);
    assert(fx32_transfer(&b,0xffff,ram,512,0,1));
    assert(b.control==0x37f && (b.status>>11&7)==6 && b.occupied==0xc0);
    const uint8_t minus_three[10]={0,0,0,0,0,0,0,0xc0,0,0xc0};
    const uint8_t one[10]={0,0,0,0,0,0,0,0x80,0xff,0x3f};
    assert(!memcmp(b.physical[6],minus_three,10) && !memcmp(b.physical[7],one,10));
    assert(b.lanes.mxcsr==0x3f80);
    for (unsigned i=0;i<128;i++) assert(b.lanes.xmm[i/16][i%16]==i);
    for (unsigned i=464;i<512;i++) assert(ram[i]==0xa5);
    memcpy(copy,ram,512);
    assert(fx32_transfer(&b,fx_field(ram+28,4),copy,512,0,0));
    assert(!memcmp(copy,ram,512));
    return 0;
}
