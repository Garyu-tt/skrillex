/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "copy_plan.h"
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    unsigned cases=0;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"line %d case %u failed\n",__LINE__,cases); return EXIT_FAILURE; } cases++; } while (0)
    const uint64_t gs[]={4096,16384,65536};
    for (size_t i=0;i<sizeof gs/sizeof gs[0];i++) {
        uint64_t g=gs[i], b=4*g;
        struct skr_lab_span a={b,4*g}, rd={g,8*g}, src={2*g,g};
        struct skr_lab_file_segment s[]={{{{b+4,8},SKR_LAB_R|SKR_LAB_X},8,4},
                                         {{{b+2*g+4,4},SKR_LAB_R|SKR_LAB_W},0,0}};
        struct skr_lab_copy_plan p;
#define PLAN(index) skr_lab_plan_copy(a,rd,src,s,2,NULL,0,b+4,g,index,&p)
        CHECK(PLAN(0));
        CHECK(p.clear.start==b && p.clear.size==g && p.source==src.start+8 &&
            p.destination==b+4 && p.bytes==4 && p.final_flags==(SKR_LAB_R|SKR_LAB_X));
        CHECK(PLAN(1));
        CHECK(p.clear.start==b+2*g && p.clear.size==g && p.bytes==0 &&
            p.destination==b+2*g+4 && p.final_flags==(SKR_LAB_R|SKR_LAB_W));
        struct skr_lab_copy_plan prior=p;
        CHECK(!PLAN(2));
        CHECK(!skr_lab_plan_copy(a,rd,src,s,2,NULL,0,b+4,g,0,NULL));
        src.start=b; CHECK(!PLAN(0)); src.start=2*g;
        s[1].memory.span.start=b+16; CHECK(!PLAN(0)); s[1].memory.span.start=b+2*g+4;
        CHECK(p.clear.start==prior.clear.start && p.clear.size==prior.clear.size &&
            p.source==prior.source && p.destination==prior.destination &&
            p.bytes==prior.bytes && p.final_flags==prior.final_flags);
        for (uint64_t off=0;off<=g-4;off++) {
            s[0].file_offset=off;
            CHECK(PLAN(0));
            CHECK(p.source==src.start+off && p.bytes==4 && p.clear.start==b && p.clear.size==g);
        }
        s[0].file_offset=g-3; CHECK(!PLAN(0));
#undef PLAN
    }
    printf("resident copy plan: %u checks PASS\n",cases);
    return 0;
}
