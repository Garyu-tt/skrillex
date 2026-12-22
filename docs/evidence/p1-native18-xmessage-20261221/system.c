/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Offline compatibility check for QEMU AMD64 user-mode translation blocks. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "x64_lift_internal.h"
int main(void) {
    unsigned char code[4096];
    uint64_t pc;
    size_t n, count=0;
    for (;;) {
        int c=fgetc(stdin);
        if(c==EOF) break;
        if(ungetc(c,stdin)==EOF || fread(&pc,sizeof(pc),1,stdin)!=1 ||
           fread(&n,sizeof(n),1,stdin)!=1 || n==0 || n>sizeof(code) ||
           fread(code,1,n,stdin)!=n) return 2;
        size_t used=0, instructions=0;
        unsigned fail=0;
        while(used<n) {
            const SkrX64SystemInstruction sys=skr_x64_decode_system(code+used,n-used,pc+used);
            if(sys.opcode!=SKR_X64_SYSTEM_NONE) {
                if(sys.incomplete || sys.length==0 || sys.length>15 || sys.length>n-used) return 5;
                used+=sys.length;
                ++instructions;
                continue;
            }
            UsirProgram p;
            SkrX64LiftResult r={0};
            usir_program_init(&p);
            UsirStatus status=skr_x64_lift_system_block(code+used,n-used,pc+used,1,&p,&r);
            usir_program_free(&p);
            if(status!=USIR_STATUS_OK) {
                fail=(unsigned)status;
                break;
            }
            if(r.instruction_count!=1 || !r.bytes_consumed ||
               r.bytes_consumed>15 || r.bytes_consumed>n-used) return 3;
            used+=r.bytes_consumed;
            ++instructions;
        }
        if(printf("%zu %zu %u\n",used,instructions,fail)<0) return 4;
        ++count;
    }
    return ferror(stdin)||fflush(stdout)||!count;
}
