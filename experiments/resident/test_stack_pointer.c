/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stack_pointer.h"
#include <assert.h>
#include <stdio.h>
static unsigned cases;
#define CHECK(x) do { assert(x); ++cases; } while (0)
int main(void)
{
    const uint64_t gs[]={4096,16384,65536};
    for (unsigned a=0;a<3;++a) {
        uint64_t g=gs[a];
        for (uint64_t n=1;n<=4;++n) for (uint64_t pages=1;pages<=3;++pages) {
            uint64_t cap=pages*g,stride=cap+g,total=n*stride,phys=n*cap;
            const uint64_t bases[]={0,5*g,(UINT64_MAX/g)*g-total};
            for (unsigned b=0;b<3;++b) {
                uint64_t base=bases[b],end=base+total;
                for (uint64_t i=0;i<n;++i) {
                    uint64_t top=base+(i+1)*stride,low=top-cap;
                    for (uint64_t off=0;off<=cap;off+=16) {
                        uint64_t sp=low+off,remaining=top-sp;
                        CHECK(skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,sp,remaining));
                        CHECK(skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,sp,0));
                        CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,sp,remaining+1));
                    }
                    CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,low-16,0));
                    CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,low+1,0));
                    CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,top+16,0));
                    CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i,low,UINT64_MAX));
                    CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys-1,i,low,0));
                    CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,n,low,0));
                    if (i+1<n) CHECK(!skr_lab_validate_stack_pointer(base,end,n,cap-1,1,g,phys,i+1,top,0));
                }
            }
        }
    }
    CHECK(!skr_lab_validate_stack_pointer(1,8192,1,4096,1,4096,4096,0,4096,0));
    CHECK(!skr_lab_validate_stack_pointer(0,8192,1,4096,1,0,4096,0,4096,0));
    printf("%u stack pointer cases passed\n",cases);
    return 0;
}
