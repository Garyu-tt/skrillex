/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Read a pinned libEGL_mesa image as data. See README for the required hash. */
#include <stdlib.h>
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

static void verify_sequence(const uint8_t *code, SkrX64RunMode mode) {
    const unsigned lengths[]={4,4,5,8,8,4,5,9};
    const unsigned at=PAGE-7;
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    s.segment_bases.fs=DATA_VA+PAGE+0x100;
    s.registers[0]=0-UINT64_C(0x107);
    memset(f.data,0xbd,sizeof f.data);
    put64(f.data+PAGE+0x100,s.segment_bases.fs);
    uint8_t expected[sizeof f.data];
    memcpy(expected,f.data,sizeof expected);
    memset(expected+at,0,48);
    expected[at]=1;
    expected[at+5]=0x30;
    expected[at+16]=0xa0;
    expected[at+17]=0x30;
    unsigned offset=0;
    for (unsigned i=0; i<8; ++i) {
        SkrX64RunResult r;
        const int status=run(&f,&s,code+offset,lengths[i],0,mode,&r);
        if (status!=SKR_X64_RUN_BUDGET_EXHAUSTED || r.instructions!=1 ||
            s.rip!=WITNESS_PC+offset+lengths[i]) {
            fprintf(stderr,"offset=0x%x status=%d retired=%zu delta=%llu\n",
                    0x1e020+offset,status,(size_t)r.instructions,
                    (unsigned long long)(s.rip-WITNESS_PC));
            exit(1);
        }
        offset+=lengths[i];
        assert(!f.mmio_calls);
    }
    assert(offset==47 && !memcmp(f.data,expected,sizeof expected));
    assert(s.registers[0]==DATA_VA+at);
    for (unsigned i=0; i<16; ++i) assert(!s.fx.xmm[0][i]);
    printf("libEGL_mesa +0x1e020..+0x1e04e %s PASS instructions=8 bytes=47 record=48\n",
           mode==SKR_X64_RUN_NATIVE ? "AArch64" : "USIR");
}

int main(int argc, char **argv) {
    assert(argc==2);
    FILE *src=fopen(argv[1],"rb");
    uint8_t code[47];
    assert(src && !fseek(src,0x1e020,SEEK_SET));
    assert(fread(code,1,sizeof code,src)==sizeof code);
    assert(!fclose(src));
    verify_sequence(code,SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        verify_sequence(code,SKR_X64_RUN_NATIVE);
    return 0;
}
