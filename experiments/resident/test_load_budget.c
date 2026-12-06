/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "load_budget.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void)
{
    unsigned checks=0;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d failed\n",__LINE__); return EXIT_FAILURE; } checks++; } while (0)
    const uint64_t gs[]={4096,16384,65536};
    for (size_t k=0;k<3;k++) {
        uint64_t g=gs[k], b=4*g;
        struct skr_lab_span a={b,32*g}, rd={g,2*g}, src={g,g};
        struct skr_lab_file_segment s[SKR_LAB_MAX_SEGMENTS];
        struct skr_lab_load_budget out, prior;
        for (size_t i=0;i<SKR_LAB_MAX_SEGMENTS;i++)
            s[i]=(struct skr_lab_file_segment){{{b+2*i*g+4,8},
                i?SKR_LAB_R|SKR_LAB_W:SKR_LAB_R|SKR_LAB_X},0,i%2?0:4};
#define MEASURE(n,budget) skr_lab_measure_load(a,rd,src,s,n,NULL,0,b+4,g,budget,&out)
        for (size_t n=1;n<=SKR_LAB_MAX_SEGMENTS;n++) {
            uint64_t need=(n+1)*g;
            memset(&out,0xa5,sizeof out); memcpy(&prior,&out,sizeof out);
            CHECK(!MEASURE(n,0)); CHECK(!memcmp(&out,&prior,sizeof out));
            CHECK(!MEASURE(n,g-1)); CHECK(!memcmp(&out,&prior,sizeof out));
            CHECK(!MEASURE(n,need-1)); CHECK(!memcmp(&out,&prior,sizeof out));
            CHECK(MEASURE(n,need));
            CHECK(out.staging_bytes==g && out.destination_bytes==n*g &&
                out.copy_bytes==4*((n+1)/2) && out.simultaneous_bytes==need);
            CHECK(MEASURE(n,UINT64_MAX));
            CHECK(out.simultaneous_bytes==need);
            memcpy(&prior,&out,sizeof out);
            s[n-1].file_offset=g+1;
            CHECK(!MEASURE(n,UINT64_MAX)); CHECK(!memcmp(&out,&prior,sizeof out));
            s[n-1].file_offset=0;
        }
        memcpy(&prior,&out,sizeof out);
        CHECK(!MEASURE(0,UINT64_MAX)); CHECK(!MEASURE(17,UINT64_MAX));
        CHECK(!memcmp(&out,&prior,sizeof out));
        struct skr_lab_span reserved={b+g-1,1};
        CHECK(!skr_lab_measure_load(a,rd,src,s,1,&reserved,1,b+4,g,UINT64_MAX,&out));
        CHECK(!memcmp(&out,&prior,sizeof out));
        CHECK(!skr_lab_measure_load(a,rd,src,s,1,NULL,0,b+4,g,UINT64_MAX,NULL));
        src.start=b;rd=a;
        CHECK(!MEASURE(1,UINT64_MAX)); CHECK(!memcmp(&out,&prior,sizeof out));
#undef MEASURE
    }
    /* Near the uint64_t limit, a valid exclusive page still counts exactly. */
    const uint64_t g=4096, top=UINT64_MAX & ~(g-1), b=top-g;
    struct skr_lab_span a={b,g}, rd={0,b}, src=rd;
    struct skr_lab_file_segment s={{{b,4},SKR_LAB_R|SKR_LAB_X},0,4};
    struct skr_lab_load_budget out;
    CHECK(skr_lab_measure_load(a,rd,src,&s,1,NULL,0,b,g,top,&out));
    CHECK(out.simultaneous_bytes==top && out.destination_bytes==g && out.copy_bytes==4);
    CHECK(!skr_lab_measure_load(a,rd,src,&s,1,NULL,0,b,g,top-1,&out));
    CHECK(out.simultaneous_bytes==top);
    printf("resident load budget: %u checks PASS\n",checks);
    return EXIT_SUCCESS;
}
