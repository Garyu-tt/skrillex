/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
int main(void) {
    const uint8_t code[] = {0x66,0x41,0x0f,0xaf,0x14,0x04};
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    s.registers[0]=4;
    s.registers[12]=DATA_VA;
    s.registers[2]=UINT64_C(0x0123456789ab8000);
    f.data[4]=f.data[5]=0xff;
    SkrX64RunResult r;
    int status=run(&f,&s,code,sizeof code,0,SKR_X64_RUN_REFERENCE,&r);
    printf("status=%d retired=%zu delta=%llu rdx=%016llx CF=%u OF=%u mmio=%u\n",
           status,(size_t)r.instructions,(unsigned long long)(s.rip-WITNESS_PC),
           (unsigned long long)s.registers[2],(unsigned)(s.rflags&1),
           (unsigned)(s.rflags>>11)&1,(unsigned)f.mmio_calls);
    return 0;
}
