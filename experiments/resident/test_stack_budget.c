/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stack_budget.h"
#include <assert.h>
#include <stdio.h>

static unsigned cases;
static void reject(uint64_t count, uint64_t usable, uint64_t guard,
    uint64_t page, uint64_t physical, uint64_t virtual_limit)
{
    struct skr_lab_stack_budget out = {11,22,33};
    assert(!skr_lab_measure_stacks(count,usable,guard,page,physical,virtual_limit,&out));
    assert(out.per_stack == 11 && out.physical == 22 && out.virtual_bytes == 33);
    ++cases;
}
int main(void)
{
    const uint64_t granules[] = {4096,16384,65536};
    for (unsigned i=0;i<3;++i) {
        uint64_t g=granules[i];
        const uint64_t sizes[] = {1,g-1,g,g+1,2*g,2*g+1};
        for (uint64_t n=1;n<=64;++n) for (uint64_t guard=1;guard<=4;++guard)
            for (unsigned j=0;j<6;++j) {
                uint64_t per = j<3 ? g : j<5 ? 2*g : 3*g;
                uint64_t physical=n*per, virtual_bytes=n*(per+guard*g);
                struct skr_lab_stack_budget out={0,0,0};
                assert(skr_lab_measure_stacks(n,sizes[j],guard,g,physical,virtual_bytes,&out));
                assert(out.per_stack==per && out.physical==physical && out.virtual_bytes==virtual_bytes);
                ++cases;
                reject(n,sizes[j],guard,g,physical-1,virtual_bytes);
                reject(n,sizes[j],guard,g,physical,virtual_bytes-1);
            }
        reject(0,g,1,g,UINT64_MAX,UINT64_MAX);
        reject(1,0,1,g,UINT64_MAX,UINT64_MAX);
        reject(1,g,0,g,UINT64_MAX,UINT64_MAX);
        reject(1,UINT64_MAX,1,g,UINT64_MAX,UINT64_MAX);
        reject(1,g,UINT64_MAX,g,UINT64_MAX,UINT64_MAX);
        reject(1,UINT64_MAX-g+1,1,g,UINT64_MAX,UINT64_MAX);
        reject(UINT64_MAX,g,1,g,UINT64_MAX,UINT64_MAX);
    }
    reject(1,1,1,8192,UINT64_MAX,UINT64_MAX);
    assert(!skr_lab_measure_stacks(1,1,1,4096,UINT64_MAX,UINT64_MAX,0));
    ++cases;
    printf("%u stack budget cases passed\n",cases);
    return 0;
}
