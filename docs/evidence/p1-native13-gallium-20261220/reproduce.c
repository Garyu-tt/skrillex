/* SPDX-License-Identifier: GPL-3.0-or-later */
/* G04 Ubuntu libgallium +0xc1a990. Only PC and code are the actual guest's.
 * Register contents, paging and the unaligned destination are synthetic. */
#define main original_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

static void witness(SkrX64RunMode mode, int original) {
    Fixture f; init(&f);
    SkrX64SystemState s = initial();
    const uint64_t pc = UINT64_C(0x7a22bce1a990), base = pc & ~(uint64_t)(PAGE-1);
    const uint8_t bytes[] = {0x0f,0x13,0x83,0x3c,0x02,0,0,0x48,0x8b,0x05,0x4a,0xe5,0xe7,0,0xf3};
    for (unsigned level=0; level<3; ++level)
        put64(f.tables + table_offset(level,base),
              (TABLE_PA + (level+1)*PAGE) | PTE_P | PTE_U | PTE_W);
    pte(&f,base,CODE_PA | PTE_P | PTE_U);
    pte(&f,base+PAGE,(CODE_PA+PAGE) | PTE_P | PTE_U);
    memcpy(f.code+(pc-base),bytes,sizeof bytes);
    s.rip=pc;
    s.registers[3]=DATA_VA+3;
    const SkrX64SystemState before=s;
    uint8_t expected[sizeof f.data];
    memcpy(expected,f.data,sizeof expected);
    if (!original) memcpy(expected+0x23f,s.fx.xmm[0],8);
    SkrX64SystemConfig c=config(&f,0);
    SkrX64RunResult r={0};
    SkrX64RunStatus status=skr_x64_run_system(&f.machine,&f.paging,&c,base,sizeof f.code,&s,1,mode,&r);
    printf("G04 MOVLPS %s status=%s retired=%zu rip=%016" PRIx64 " width=%u\n",
           mode==SKR_X64_RUN_NATIVE ? "AArch64":"USIR",skr_x64_run_status_name(status),
           r.instructions,s.rip,(unsigned)r.memory_width);
    fflush(stdout);
    assert(status==(original ? SKR_X64_RUN_UNSUPPORTED_GUEST : SKR_X64_RUN_BUDGET_EXHAUSTED));
    assert(s.rip==pc+(original ? 0u:7u) && r.instructions==(original ? 0u:1u));
    assert(!r.mmio_accesses && !memcmp(expected,f.data,sizeof expected));
    if (!original) assert(r.memory_address==DATA_VA+0x23f && r.memory_width==8);
    unchanged(&s,&before);
    assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));
}
int main(int argc,char **argv) {
    int before=argc==2 && !strcmp(argv[1],"--before");
    if (!before && argc!=1) return 2;
    witness(SKR_X64_RUN_REFERENCE,before);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        witness(SKR_X64_RUN_NATIVE,before);
    return 0;
}
