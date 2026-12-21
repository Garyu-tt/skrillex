/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
int main(void) {
    const uint8_t code[] = {0x0f,0x16,0xc2};
    Fixture f; init(&f);
    SkrX64SystemState s=initial(), before=s;
    SkrX64RunResult r;
    int status=run(&f,&s,code,sizeof code,0,SKR_X64_RUN_REFERENCE,&r);
    printf("status=%d retired=%zu delta=%llu low_preserved=%d high_from_src_low=%d no_mmio=%d\n",
           status,(size_t)r.instructions,(unsigned long long)(s.rip-WITNESS_PC),
           !memcmp(s.fx.xmm[0],before.fx.xmm[0],8),
           !memcmp(s.fx.xmm[0]+8,before.fx.xmm[2],8),!f.mmio_calls);
    return 0;
}
