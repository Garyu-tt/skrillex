/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stack_entry.h"
#include <assert.h>
#include <stdio.h>
static unsigned cases;
static void reject(uint64_t base,uint64_t end,uint64_t n,uint64_t usable,
                   uint64_t guards,uint64_t g,uint64_t phys,uint64_t index,uint64_t frame)
{
    struct skr_lab_stack_entry out={11,22,33};
    assert(!skr_lab_plan_stack_entry(base,end,n,usable,guards,g,phys,index,frame,&out));
    assert(out.stack_begin==11 && out.sp==22 && out.stack_end==33);
    ++cases;
}
int main(void)
{
    const uint64_t gs[]={4096,16384,65536};
    for (unsigned a=0;a<3;++a) {
        uint64_t g=gs[a];
        for (uint64_t n=1;n<=8;++n) for (uint64_t guard=1;guard<=3;++guard)
        for (uint64_t pages=1;pages<=4;++pages) {
            uint64_t cap=pages*g, stride=cap+guard*g,total=n*stride,phys=n*cap;
            const uint64_t bases[]={0,7*g,(UINT64_MAX/g)*g-total};
            const uint64_t frames[]={0,1,15,16,17,cap-17,cap-16,cap-1,cap};
            for (unsigned b=0;b<3;++b) {
                uint64_t base=bases[b],end=base+total;
                for (uint64_t i=0;i<n;++i) {
                    for (unsigned j=0;j<9;++j) {
                        uint64_t f=frames[j],top=base+(i+1)*stride;
                        struct skr_lab_stack_entry out={0,0,0};
                        assert(skr_lab_plan_stack_entry(base,end,n,cap-1,guard,g,phys,i,f,&out));
                        assert(out.stack_begin==top-cap && out.stack_end==top);
                        assert(out.sp==(top-f)/16*16 && out.sp>=out.stack_begin && out.sp%16==0);
                        assert(top-out.sp>=f && top-out.sp-f<16);
                        ++cases;
                    }
                    reject(base,end,n,cap-1,guard,g,phys,i,cap+1);
                    reject(base,end,n,cap-1,guard,g,phys,i,UINT64_MAX);
                }
                reject(base,end,n,cap-1,guard,g,phys,n,0);
                reject(base,end,n,cap-1,guard,g,phys-1,0,0);
                reject(base,end-g,n,cap-1,guard,g,phys,0,0);
                reject(base+1,end,n,cap-1,guard,g,phys,0,0);
            }
        }
        reject(0,8*g,0,g,1,g,UINT64_MAX,0,0);
        reject(0,8*g,1,g,0,g,UINT64_MAX,0,0);
    }
    reject(0,65536,1,4096,1,8192,UINT64_MAX,0,0);
    assert(!skr_lab_plan_stack_entry(0,8192,1,4096,1,4096,4096,0,0,0)); ++cases;
    printf("%u stack entry cases passed\n",cases);
    return 0;
}
