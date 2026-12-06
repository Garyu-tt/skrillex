/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "overhead_budget.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned checks=0;
    const uint64_t granules[]={4096,16384,65536};
    for (size_t i=0;i<3;i++) {
        uint64_t g=granules[i];
        struct skr_lab_span a={g,8*g}, source={6*g,g};
        struct skr_lab_file_segment s={{{2*g,8},SKR_LAB_R|SKR_LAB_X},0,8};
        struct skr_lab_total_budget out, before;
        memset(&before,0xa5,sizeof before);
        for (uint64_t t=0;t<8;t++) for (uint64_t k=0;k<8;k++)
        for (uint64_t r=0;r<8;r++) {
            struct skr_lab_overhead o={t*g,k*g,r*g};
            uint64_t exact=(2+t+k+r)*g;
            assert(skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g,g,exact,o,&out));
            assert(out.total_bytes==exact && out.load.simultaneous_bytes==2*g &&
                out.load.copy_bytes==8 && out.overhead.tables==o.tables &&
                out.overhead.stacks==o.stacks && out.overhead.resident==o.resident);
            checks++;
            memcpy(&out,&before,sizeof out);
            assert(!skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g,g,exact-1,o,&out));
            assert(!memcmp(&out,&before,sizeof out)); checks++;
        }
        const struct skr_lab_overhead bad[]={{UINT64_MAX,1,0},{1,UINT64_MAX,0},
            {1,1,UINT64_MAX},{UINT64_MAX,0,0}};
        for (size_t j=0;j<sizeof bad/sizeof bad[0];j++) {
            memcpy(&out,&before,sizeof out);
            assert(!skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g,g,UINT64_MAX,bad[j],&out));
            assert(!memcmp(&out,&before,sizeof out)); checks++;
        }
        struct skr_lab_overhead near={UINT64_MAX-2*g,0,0};
        assert(skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g,g,UINT64_MAX,near,&out));
        assert(out.total_bytes==UINT64_MAX); checks++;
        memcpy(&out,&before,sizeof out);
        assert(!skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g,g,UINT64_MAX-1,near,&out));
        assert(!memcmp(&out,&before,sizeof out)); checks++;
        assert(!skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g+4,g,UINT64_MAX,near,NULL)); checks++;
        assert(!skr_lab_measure_total(a,a,source,&s,1,NULL,0,2*g+8,g,UINT64_MAX,near,&out));
        assert(!memcmp(&out,&before,sizeof out)); checks++;
    }
    printf("%u checks passed\n",checks);
    return 0;
}
