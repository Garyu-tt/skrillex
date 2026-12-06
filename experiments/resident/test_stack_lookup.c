/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stack_lookup.h"
#include <assert.h>
#include <stdio.h>
static unsigned cases;
static void check(uint64_t b,uint64_t e,uint64_t n,uint64_t u,uint64_t guards,
                  uint64_t g,uint64_t limit,uint64_t address,int ok,
                  uint64_t index,uint64_t offset,int guard)
{
    struct skr_lab_stack_location out={99,88,7};
    assert(skr_lab_locate_stack(b,e,n,u,guards,g,limit,address,&out)==ok);
    assert(out.index==(ok?index:99));
    assert(out.offset==(ok?offset:88));
    assert(out.guard==(ok?guard:7));
    ++cases;
}
int main(void)
{
    const uint64_t granules[]={4096,16384,65536};
    for(unsigned j=0;j<3;j++) {
        uint64_t g=granules[j];
        for(uint64_t n=1;n<=16;n++) for(uint64_t guards=1;guards<=4;guards++)
            for(uint64_t pages=1;pages<=4;pages++) {
                uint64_t stride=(pages+guards)*g,total=n*stride,limit=n*pages*g;
                uint64_t bases[]={g,(UINT64_MAX/g)*g-total-g};
                for(unsigned k=0;k<2;k++) {
                    uint64_t b=bases[k],e=b+total+g;
                    for(uint64_t i=0;i<n;i++) {
                        uint64_t start=b+i*stride,gb=guards*g;
                        check(b,e,n,pages*g-1,guards,g,limit,start,1,i,0,1);
                        check(b,e,n,pages*g-1,guards,g,limit,start+gb-1,1,i,gb-1,1);
                        check(b,e,n,pages*g-1,guards,g,limit,start+gb,1,i,0,0);
                        check(b,e,n,pages*g-1,guards,g,limit,start+stride-1,1,i,pages*g-1,0);
                    }
                    check(b,e,n,pages*g-1,guards,g,limit,b-1,0,0,0,0);
                    check(b,e,n,pages*g-1,guards,g,limit,b+total,0,0,0,0);
                    check(b,e,n,pages*g-1,guards,g,limit,e,0,0,0,0);
                    check(b,e,n,pages*g-1,guards,g,limit-1,b,0,0,0,0);
                    check(b,e-1,n,pages*g-1,guards,g,limit,b,0,0,0,0);
                }
            }
        check(0,8*g,0,g,1,g,UINT64_MAX,0,0,0,0,0);
        check(0,8*g,1,UINT64_MAX,1,g,UINT64_MAX,0,0,0,0,0);
        check(0,8*g,1,g,0,g,UINT64_MAX,0,0,0,0,0);
        check(0,8*g,1,g,1,0,UINT64_MAX,0,0,0,0,0);
    }
    assert(!skr_lab_locate_stack(0,8192,1,4096,1,4096,4096,0,0)); ++cases;
    printf("%u stack lookup cases passed\n",cases);
    return 0;
}
