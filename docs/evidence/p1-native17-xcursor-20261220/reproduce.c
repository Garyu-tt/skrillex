/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
int main(void) {
    const uint8_t code[] = {0xd2,0xc0};
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    s.registers[0]=UINT64_C(0x0123456789abcd81);
    s.registers[1]=1;
    SkrX64RunResult r;
    int status=run(&f,&s,code,sizeof code,0,SKR_X64_RUN_REFERENCE,&r);
    printf("status=%d retired=%zu delta=%llu rax=%016llx CF=%u OF=%u mmio=%u\n",
           status,(size_t)r.instructions,(unsigned long long)(s.rip-WITNESS_PC),
           (unsigned long long)s.registers[0],(unsigned)(s.rflags&1),
           (unsigned)(s.rflags>>11)&1,(unsigned)f.mmio_calls);
    return 0;
}
