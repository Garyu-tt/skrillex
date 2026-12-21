/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
int main(void) {
    const uint8_t insn[] = {0x64,0x0f,0x11,0x00};
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    s.segment_bases.fs=DATA_VA+0x200;
    s.registers[0]=0-UINT64_C(0x101);
    memset(f.data,0xb7,sizeof f.data);
    uint8_t copy[sizeof f.data];
    memcpy(copy,f.data,sizeof copy);
    SkrX64RunResult r;
    int status=run(&f,&s,insn,sizeof insn,0,SKR_X64_RUN_REFERENCE,&r);
    printf("status=%d retired=%zu delta=%llu changed=%d width=%u xmm_match=%d\n",
           status,(size_t)r.instructions,(unsigned long long)(s.rip-WITNESS_PC),
           !!memcmp(copy,f.data,sizeof copy),(unsigned)r.memory_width,
           !memcmp(f.data+0xff,s.fx.xmm[0],16));
    return 0;
}
