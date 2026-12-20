/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Straight-line input from the read-only, independently checked Mesa .text.
 * Stop before the following CALL. The initial operands are synthetic. */
#define main original_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
static void verify_sequence(SkrX64RunMode mode,const uint8_t bytes[63]) {
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    const uint64_t pc=UINT64_C(0x7a22bce1a988), ref=UINT64_C(0x7a22bdc98ee8);
    const uint64_t base=pc & ~(uint64_t)(PAGE-1);
    const uint64_t maps[]={pc,ref};
    for (unsigned j=0; j<2; ++j)
        for (unsigned i=0; i<3; ++i)
            put64(f.tables+table_offset(i,maps[j]),(TABLE_PA+(i+1)*PAGE)|PTE_P|PTE_W|PTE_U);
    pte(&f,base,CODE_PA|PTE_P|PTE_U);
    pte(&f,base+PAGE,(CODE_PA+PAGE)|PTE_P|PTE_U);
    pte(&f,ref,(DATA_PA+PAGE)|PTE_P|PTE_U|PTE_NX);
    memcpy(f.code+(pc-base),bytes,63);
    s.rip=pc;
    s.registers[3]=DATA_VA;
    for (unsigned i=0; i<sizeof f.data; ++i) f.data[i]=(uint8_t)(i*19+5);
    put64(f.data+PAGE+0xee8,UINT64_C(0xc36154e280af0db7));
    uint8_t expected[sizeof f.data];
    memcpy(expected,f.data,sizeof expected);
    memcpy(expected+0x23c,s.fx.xmm[0],8);
    memcpy(expected+0x244,f.data+PAGE+0xee8,8);
    memcpy(expected+0x250,f.data+0x920,4);
    memcpy(expected+0x254,f.data+0x928,4);
    memcpy(expected+0x260,f.data+0x93c,4);
    SkrX64SystemConfig c=config(&f,0); SkrX64RunResult r={0};
    SkrX64RunStatus status=skr_x64_run_system(&f.machine,&f.paging,&c,base,sizeof f.code,&s,9,mode,&r);
    printf("Gallium %s stop=%s retired=%zu rip=%016" PRIx64 "\n",
           mode==SKR_X64_RUN_NATIVE ? "AArch64":"USIR",skr_x64_run_status_name(status),r.instructions,s.rip);
    fflush(stdout);
    assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED && r.instructions==9 && s.rip==pc+63);
    assert(!memcmp(expected,f.data,sizeof expected) && !f.mmio_calls);
    assert(s.registers[0]==get64(expected+0x244));
}
int main(int argc,char **argv) {
    if (argc!=2) return 2;
    uint8_t bytes[63]; FILE *in=fopen(argv[1],"rb");
    assert(in && fseek(in,0xc1a988,SEEK_SET)==0 && fread(bytes,1,sizeof bytes,in)==sizeof bytes);
    assert(fclose(in)==0);
    verify_sequence(SKR_X64_RUN_REFERENCE,bytes);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        verify_sequence(SKR_X64_RUN_NATIVE,bytes);
    return 0;
}
