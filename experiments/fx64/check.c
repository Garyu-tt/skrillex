/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "image.h"
#include <assert.h>
#include <stdio.h>

extern void roundtrip(const void *, void *, void *);
int main(int argc, char **argv) {
    _Alignas(16) uint8_t input[512]={0}, actual[512], caller[512], before[512];
    Fx64State src={.control=0x37f,.status=6<<11,.occupied=0xc0,
        .ip=UINT64_C(0x123456789abc),.dp=UINT64_C(0x23456789abcd),.mxcsr=0x3f80};
    /* ST(0) = +1, ST(1) = -2, stored in physical R6 and R7. */
    src.physical[6][7]=src.physical[7][7]=0x80;
    src.physical[6][8]=0xff; src.physical[6][9]=0x3f;
    src.physical[7][9]=0xc0;
    for (unsigned i=0;i<sizeof src.xmm;i++) ((uint8_t *)src.xmm)[i]=(uint8_t)i;
    assert(fx64_transfer(&src,0xffbf,input,sizeof input,0,0));
    assert(argc==2);
    const int tcg = !strcmp(argv[1],"tcg10");
    assert(tcg || !strcmp(argv[1],"native-zero"));
    for (unsigned pass=0;pass<2;++pass) {
        const unsigned char fill=pass ? 0x5a : 0xa5;
        memset(actual,fill,sizeof actual);
        roundtrip(input,actual,caller);
        Fx64State got={0};
        assert(fx64_transfer(&got,0xffbf,actual,sizeof actual,0,1));
        printf("FIP=%016llx FDP=%016llx\n",(unsigned long long)got.ip,(unsigned long long)got.dp);
        fflush(stdout);
        assert(!got.ip && !got.dp);
        assert(got.control==src.control && got.status==src.status && got.occupied==src.occupied);
        fprintf(stderr,"raw FOP=%02x%02x MXCSR=%08x\n",actual[7],actual[6],got.mxcsr);
        if (tcg) assert(actual[6]==fill && actual[7]==fill);
        else assert(got.opcode==src.opcode);
        assert(got.mxcsr==src.mxcsr);
        assert(!memcmp(got.xmm,src.xmm,sizeof src.xmm));
        assert(!memcmp(actual+32,src.physical[6],10) && !memcmp(actual+48,src.physical[7],10));
        assert(!memcmp(got.physical,src.physical,sizeof src.physical));
        for (unsigned i=464;i<512;i++) assert(actual[i]==fill);
    }
    Fx64State got={0};
    assert(fx64_transfer(&got,0xffbf,input,512,0,1));
    assert(got.ip==src.ip && got.dp==src.dp);
    memcpy(before,input,512);
    uint8_t state_before[sizeof got];
    memcpy(state_before,&got,sizeof got);
    for (int restore=0;restore<2;restore++) {
        assert(!fx64_transfer(&got,0xffbf,input,512,1,restore));
        assert(!fx64_transfer(&got,0xffbf,input,511,0,restore));
    }
    assert(!memcmp(state_before,&got,sizeof got) && !memcmp(before,input,512));
    puts("PASS: measured FX64 pointer policy, x87, MXCSR, XMM0-15, software tail; model range guards");
}
