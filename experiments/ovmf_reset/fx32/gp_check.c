/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gp32.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc,char **argv) {
    assert(argc==6);
    uint8_t rom[65536], stack[32], output[512]={0}, snapshot[32];
    FILE *file=fopen(argv[1],"rb");
    assert(file && fread(rom,1,sizeof rom,file)==sizeof rom && fgetc(file)==EOF);
    fclose(file);
    uint32_t addr[4];
    for (int i=0;i<4;i++) addr[i]=0xf0000+(uint32_t)strtoul(argv[i+2],NULL,16);
    SkrMachine bus={0};
    assert(!skr_machine_map_ram(&bus,0xf0000,rom,sizeof rom,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE));
    assert(!skr_machine_map_ram(&bus,0x7fe0,stack,sizeof stack,SKR_MACHINE_WRITE));
    assert(!skr_machine_map_ram(&bus,0x5000,output,sizeof output,SKR_MACHINE_WRITE));
    Gp32Cpu s={.cpu={.eip=addr[0],.cr0=0x60000011,.cr4=0x200,.leaf1_edx=3u<<24,
                     .mxcsr_mask=0xffff,.fx={.lanes={.mxcsr=0x3f80}}},
               .esp=0x8000,.flags=0x46,.cs=8,.idt=addr[2],.idt_limit=111,.gdt=addr[3],.gdt_limit=23};
    memset(stack,0xa5,sizeof stack);
    memcpy(snapshot,stack,sizeof stack);
    for (unsigned i=0;i<2;i++) {
        Gp32Cpu test=s;
        if (i==0) test.esp=0x7fe8; /* Only half the proposed frame is mapped. */
        else test.idt++; /* Gate bytes at this base are invalid. */
        Gp32Cpu before=test;
        assert(gp32_step(&test,&bus)==GP32_STOPPED);
        assert(!memcmp(&before,&test,sizeof test) && !memcmp(snapshot,stack,sizeof stack));
    }
    assert(gp32_step(&s,&bus)==GP32_ENTERED && s.cpu.eip==addr[1] && s.esp==0x7ff0);
    assert(!memcmp(stack,snapshot,16) && fx_field(stack+16,4)==0 &&
           fx_field(stack+20,4)==addr[0] && fx_field(stack+24,4)==8 &&
           fx_field(stack+28,4)==0x10046 && s.flags==0x46);
    assert(gp32_step(&s,&bus)==GP32_RETIRED && s.cpu.eip==addr[1]+7);
    assert(fx_field(output+24,4)==0x3f80);
}
