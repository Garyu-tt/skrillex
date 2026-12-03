/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pure register IR inspection. No guest MMU, control registers or guest memory. */
#include "skrillex/x64_lift.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    assert(argc == 19);
    uint8_t code[2];
    assert(fread(code,1,2,stdin)==2 && getchar()==EOF);
    assert(code[0]==0x85 && code[1]==0xdb);
    uint64_t rip=strtoull(argv[1],NULL,16), flags=strtoull(argv[2],NULL,16);
    UsirMachine copy={0};
    for(unsigned i=0;i<16;i++) copy.registers[i]=strtoull(argv[3+i],NULL,16);
    uint64_t original[16];
    memcpy(original,copy.registers,sizeof original);
    const unsigned positions[]={0,2,4,6,7,11,10};
    for(unsigned i=0;i<USIR_FLAG_COUNT;i++)
        copy.flags |= ((flags>>positions[i])&1u)<<i;
    copy.defined_flags=(1u<<USIR_FLAG_COUNT)-1;
    UsirProgram ir;
    usir_program_init(&ir);
    SkrX64LiftResult lift;
    assert(skr_x64_lift_block_limit(code,2,rip,1,&ir,&lift)==USIR_STATUS_OK);
    assert(lift.bytes_consumed==2 && lift.instruction_count==1 && !lift.memory_access.width);
    uint64_t value;
    assert(usir_execute(&ir,&copy,&value)==USIR_STATUS_OK);
    assert(!memcmp(original,copy.registers,sizeof original));
    for(unsigned i=0;i<USIR_FLAG_COUNT;i++) {
        if(i==USIR_FLAG_AUXILIARY) continue; /* TEST leaves AF undefined. */
        assert(copy.defined_flags & (1u<<i));
        uint64_t bit=UINT64_C(1)<<positions[i];
        flags=(flags & ~bit) | (((copy.flags>>i)&1u)<<positions[i]);
    }
    printf("%llx %llx\n",(unsigned long long)copy.next_pc,(unsigned long long)(flags&~UINT64_C(16)));
    usir_program_free(&ir);
}
