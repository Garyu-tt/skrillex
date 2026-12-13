/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    static const uint8_t loop[] = {0xb9,10,0,0,0,0x31,0xc0,
        0x83,0xc0,1,0xff,0xc9,0x75,0xf9,0xc3};
    SkrX64RunResult native, ref;
    assert(skr_x64_run_code(loop,sizeof loop,0x100000,0x100000,100,SKR_X64_RUN_REFERENCE,&ref)==SKR_X64_RUN_OK);
    assert(skr_x64_run_code(loop,sizeof loop,0x100000,0x100000,100,SKR_X64_RUN_NATIVE,&native)==SKR_X64_RUN_OK);
    assert(native.machine.registers[0]==10 && ref.machine.registers[0]==10);
    assert(native.instructions==ref.instructions && native.cache_hits>0);
    printf("loop PASS hits=%zu\n",native.cache_hits);
    static const uint8_t smc[]={0x31,0xc0,0xb9,4,0,0,0,0xbb,1,0,0,0,
        0x83,0xc0,1,0xff,0xc3,0x88,0x1d,0xf7,0xff,0xff,0xff,
        0xff,0xc9,0x75,0xf1,0xc3};
    uint8_t a[sizeof smc],b[sizeof smc];
    memcpy(a,smc,sizeof a);memcpy(b,smc,sizeof b);
    SkrMachine ma={0},mb={0};
    unsigned permissions=SKR_MACHINE_READ|SKR_MACHINE_WRITE|SKR_MACHINE_EXECUTE;
    assert(skr_machine_map_ram(&ma,0x100000,a,sizeof a,permissions)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&mb,0x100000,b,sizeof b,permissions)==SKR_MACHINE_OK);
    SkrX64RunStatus rs=skr_x64_run_machine(&ma,0x100000,sizeof a,0x100000,NULL,100,SKR_X64_RUN_REFERENCE,&ref);
    SkrX64RunStatus ns=skr_x64_run_machine(&mb,0x100000,sizeof b,0x100000,NULL,100,SKR_X64_RUN_NATIVE,&native);
    printf("SMC ref=%d native=%d rax=%llu/%llu hits=%zu\n",rs,ns,(unsigned long long)ref.machine.registers[0],(unsigned long long)native.machine.registers[0],native.cache_hits);
    assert(rs==SKR_X64_RUN_OK && ns==SKR_X64_RUN_OK);
    assert(native.machine.registers[0]==10 && ref.machine.registers[0]==10);
    assert(native.instructions==ref.instructions && !memcmp(a,b,sizeof a) && a[14]==5);
    puts("self-modifying immediate PASS");
}
