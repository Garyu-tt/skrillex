/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stack_layout.h"
#include <assert.h>
#include <stdio.h>
static unsigned cases;
static void reject(uint64_t base,uint64_t end,uint64_t n,uint64_t usable,
                   uint64_t guards,uint64_t g,uint64_t phys,uint64_t index)
{
    struct skr_lab_stack_span out={11,22,33};
    assert(!skr_lab_stack_at(base,end,n,usable,guards,g,phys,index,&out));
    assert(out.guard_begin==11 && out.stack_begin==22 && out.stack_end==33);
    ++cases;
}
int main(void)
{
    const uint64_t granules[]={4096,16384,65536};
    for (unsigned i=0;i<3;++i) {
        uint64_t g=granules[i];
        const uint64_t sizes[]={1,g-1,g,g+1,2*g,2*g+1};
        for (uint64_t n=1;n<=32;++n) for (uint64_t guard=1;guard<=4;++guard)
            for (unsigned j=0;j<6;++j) {
                uint64_t per=j<3?g:j<5?2*g:3*g;
                uint64_t stride=per+guard*g, total=n*stride, phys=n*per;
                const uint64_t bases[]={0,7*g,(UINT64_MAX/g)*g-total};
                for (unsigned k=0;k<3;++k) {
                    uint64_t base=bases[k],end=base+total,previous=base;
                    for (uint64_t idx=0;idx<n;++idx) {
                        struct skr_lab_stack_span out={0,0,0};
                        assert(skr_lab_stack_at(base,end,n,sizes[j],guard,g,phys,idx,&out));
                        assert(out.guard_begin==previous);
                        assert(out.stack_begin==previous+guard*g);
                        assert(out.stack_end==out.stack_begin+per);
                        previous=out.stack_end; ++cases;
                    }
                    assert(previous==end);
                    reject(base,end,n,sizes[j],guard,g,phys,n);
                    reject(base,end,n,sizes[j],guard,g,phys-1,0);
                    reject(base,end-g,n,sizes[j],guard,g,phys,0);
                    reject(base+1,end,n,sizes[j],guard,g,phys,0);
                    reject(base,end-1,n,sizes[j],guard,g,phys,0);
                }
            }
        reject(2*g,g,1,g,1,g,UINT64_MAX,0);
        reject(g,g,1,g,1,g,UINT64_MAX,0);
        reject(0,8*g,0,g,1,g,UINT64_MAX,0);
        reject(0,8*g,1,UINT64_MAX,1,g,UINT64_MAX,0);
        reject(0,8*g,1,g,UINT64_MAX,g,UINT64_MAX,0);
        reject(0,8*g,UINT64_MAX,g,1,g,UINT64_MAX,0);
        reject(0,8*g,1,g,0,g,UINT64_MAX,0);
        reject(0,8*g,1,0,1,g,UINT64_MAX,0);
    }
    reject(0,65536,1,4096,1,0,UINT64_MAX,0);
    reject(0,65536,1,4096,1,8192,UINT64_MAX,0);
    assert(!skr_lab_stack_at(0,8192,1,4096,1,4096,4096,0,0)); ++cases;
    printf("%u stack layout cases passed\n",cases);
    return 0;
}
