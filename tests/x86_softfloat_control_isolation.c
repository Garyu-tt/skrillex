/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Follow-up: original sealed corpus unchanged. */
#include "skrillex/x86_softfloat.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
static SkrX86FloatResult eval(unsigned w,unsigned op,uint64_t a,uint64_t b,uint32_t c)
{
    SkrX86FloatResult r={0,0};
    SkrX86FloatStatus status=w==32
        ? skr_x86_float32_masked((SkrX86FloatOperation)op,(uint32_t)a,(uint32_t)b,c,&r)
        : skr_x86_float64_masked((SkrX86FloatOperation)op,a,b,c,&r);
    if(status!=SKR_X86_FLOAT_OK) abort();
    return r;
}
static void equal(SkrX86FloatResult a,SkrX86FloatResult b)
{
    if(a.bits!=b.bits||a.exceptions!=b.exceptions) abort();
}
int main(void)
{
    unsigned checks=0;
    for(unsigned w=32;w<=64;w+=32){
        uint64_t one=w==32?UINT64_C(0x3f800000):UINT64_C(0x3ff0000000000000);
        uint64_t tiny=w==32?UINT64_C(0x33800000):UINT64_C(0x3ca0000000000000);
        uint64_t snan=w==32?UINT64_C(0x7f800001):UINT64_C(0x7ff0000000000001);
        uint64_t neg=one|(UINT64_C(1)<<(w-1));
        uint64_t pairs[][2]={{one,tiny},{one,0},{neg,snan},{1,one}};
        for(unsigned c=0;c<16;++c){
            uint32_t control=0x1f80u|((c&3u)<<13)|(c&4u?0x40u:0)|(c&8u?0x8000u:0);
            for(unsigned op=0;op<=SKR_X86_FLOAT_SQRT;++op){
                for(unsigned i=0;i<4;++i){
                    uint64_t a=pairs[i][0],b=pairs[i][1];
                    SkrX86FloatResult base=eval(w,op,a,b,control);
                    for(unsigned sticky=0;sticky<64;++sticky){
                        equal(base,eval(w,op,a,b,control|sticky)); ++checks;
                        if(op==SKR_X86_FLOAT_SQRT){
                            equal(base,eval(w,op,a,snan,control|sticky)); ++checks;
                        }
                    }
                }
            }
        }
    }
    printf("%u sticky-flag and ignored-SQRT-operand checks PASS\n",checks);
    return 0;
}
