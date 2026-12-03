/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "step.h"
#include <assert.h>
#include <stdio.h>

static void stopped(Fx32Cpu cpu, const SkrMachine *bus, enum FxStop want,
                    const uint8_t *input, const uint8_t *output) {
    Fx32Cpu before=cpu;
    uint8_t a[512], b[512];
    memcpy(a,input,512);
    memcpy(b,output,512);
    assert(fx32_step(&cpu,bus)==want);
    assert(!memcmp(&before,&cpu,sizeof cpu) && !memcmp(a,input,512) && !memcmp(b,output,512));
}
int main(int argc,char **argv) {
    uint8_t code[]={0x0f,0xae,0x0d,0x00,0x38,0,0,0x0f,0xae,5,0,0x40,0,0};
    uint8_t input[512], output[512], expected[512];
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb");
    assert(f && fgetc(f)=='P' && fread(input,1,512,f)==512 && fgetc(f)==EOF);
    fclose(f);
    memset(output,0xa5,512);
    SkrMachine bus={0};
    assert(!skr_machine_map_ram(&bus,0x1000,code,sizeof code,SKR_MACHINE_EXECUTE));
    assert(!skr_machine_map_ram(&bus,0x3800,input,512,SKR_MACHINE_READ));
    assert(!skr_machine_map_ram(&bus,0x4000,output,512,SKR_MACHINE_WRITE));
    Fx32Cpu cpu={.eip=0x1000,.cr0=1,.cr4=0x200,.leaf1_edx=3u<<24,.mxcsr_mask=fx_field(input+28,4)};
    Fx32Cpu test=cpu;
    test.leaf1_edx=0;
    stopped(test,&bus,FX_UD,input,output);
    test=cpu; test.cr0|=4;
    stopped(test,&bus,FX_NM,input,output);
    test=cpu; test.cr0|=8;
    stopped(test,&bus,FX_NM,input,output);
    test=cpu; test.cr4=0;
    stopped(test,&bus,FX_PROFILE,input,output);
    code[3]=1;
    stopped(cpu,&bus,FX_GP,input,output);
    code[3]=16;
    stopped(cpu,&bus,FX_MEMORY,input,output);
    code[3]=0; code[4]=0x40;
    stopped(cpu,&bus,FX_MEMORY,input,output);
    code[4]=0x38; input[27]^=0x80;
    stopped(cpu,&bus,FX_GP,input,output);
    input[27]^=0x80;
    assert(fx32_step(&cpu,&bus)==FX_DONE && cpu.eip==0x1007);
    assert(cpu.fx.occupied==0xc0 && (cpu.fx.status>>11&7)==6 && cpu.fx.lanes.mxcsr==0x3f80);
    code[11]=0x38;
    stopped(cpu,&bus,FX_MEMORY,input,output);
    code[11]=0x40;
    assert(fx32_step(&cpu,&bus)==FX_DONE && cpu.eip==0x100e);
    memcpy(expected,input,512);
    /* QEMU and the format model may choose different reserved bytes. */
    expected[5]=0xa5;
    memset(expected+14,0xa5,2);
    memset(expected+22,0xa5,2);
    for (unsigned i=0;i<8;i++) memset(expected+42+16*i,0xa5,6);
    memset(expected+288,0xa5,224);
    assert(!memcmp(expected,output,512));
}
