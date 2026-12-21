/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include <stdlib.h>

/* Original libgallium text. The stack, TLS and relocation data are synthetic. */
static void replay64(const uint8_t code[64], SkrX64RunMode mode) {
    const uint8_t lengths[]={4,1,3,3,6,3,5,3,4,9,4,7,4,4,4};
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    const uint64_t start=CODE_VA+0xba0;
    const uint64_t got=start+0x34+0x2586f5c;
    s.rip=start;
    s.registers[4]=DATA_VA+0x908;
    s.segment_bases.fs=DATA_VA+0x100;
    put64(f.tables+table_offset(2,got),(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U);
    pte(&f,got,(DATA_PA+PAGE)|PTE_P|PTE_U|PTE_NX);
    put64(f.data+PAGE+(got&(PAGE-1)),UINT64_C(0)-0x80);
    put64(f.data+0x80,UINT64_C(0x123456789abcdef0));
    put64(f.data+0x128,UINT64_C(0x556677881234abcd));
    uint8_t expected[16];
    for (unsigned i=0; i<4; ++i) memcpy(expected+4*i,s.fx.xmm[i],4);
    unsigned offset=0;
    for (size_t i=0; i<sizeof lengths; ++i) {
        SkrX64RunResult r;
        const int status=run(&f,&s,code+offset,lengths[i],0,mode,&r);
        if (status!=SKR_X64_RUN_BUDGET_EXHAUSTED || r.instructions!=1 ||
            s.rip!=start+offset+lengths[i]) {
            fprintf(stderr,"offset=0x%x status=%d retired=%zu delta=%llu\n",0x3dfba0+offset,
                    status,(size_t)r.instructions,(unsigned long long)(s.rip-start));
            exit(1);
        }
        offset+=lengths[i];
        assert(!f.mmio_calls);
        if (offset==20) assert(!memcmp(s.fx.xmm[0],expected,16));
    }
    assert(offset==64 && !memcmp(f.data+0x8e0,expected,16));
    assert(s.registers[9]==2 && s.registers[6]==1 && s.registers[5]==DATA_VA+0x900);
    assert(s.registers[4]==DATA_VA+0x8d8 && s.registers[2]==DATA_VA+0x8e0);
    assert(s.registers[1]==UINT64_C(0x123456789abcdef0));
    assert(get64(f.data+0x8f8)==UINT64_C(0x556677881234abcd));
    printf("libgallium +0x3dfba0..+0x3dfbdf %s PASS instructions=15 bytes=64 lanes=4\n",
           mode==SKR_X64_RUN_NATIVE ? "AArch64" : "USIR");
}

int main(int argc, char **argv) {
    assert(argc==2);
    FILE *src=fopen(argv[1],"rb");
    uint8_t code[64];
    assert(src && !fseek(src,0x3dfba0,SEEK_SET));
    assert(fread(code,1,sizeof code,src)==sizeof code);
    assert(!fclose(src));
    replay64(code,SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        replay64(code,SKR_X64_RUN_NATIVE);
    return 0;
}
