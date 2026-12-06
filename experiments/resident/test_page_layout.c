/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "load_layout.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    unsigned cases=0;
#define CHECK(expected, expr) do { assert((!!(expr))==(expected)); cases++; } while(0)
    const uint64_t granules[]={4096,16384,65536};
    for(size_t i=0;i<sizeof granules/sizeof granules[0];i++) {
        const uint64_t g=granules[i], base=4*g;
        const struct skr_lab_span a={base,4*g};
        struct skr_lab_segment s[]={{{base+4,g-4},SKR_LAB_R|SKR_LAB_X},
                                    {{base+g+7,g-7},SKR_LAB_R|SKR_LAB_W}};
        struct skr_lab_span r={base+2*g,1};
#define VALID() skr_lab_validate_page_layout(a,s,2,&r,1,base+4,g)
        CHECK(1,VALID());
        s[0].span.size=g-5;
        s[1].span=(struct skr_lab_span){base+g-1,1};
        CHECK(1,skr_lab_validate_layout(a,s,2,&r,1,base+4));
        CHECK(0,VALID()); /* byte-disjoint RX and RW sharing one page */
        s[1].flags=SKR_LAB_R|SKR_LAB_X;
        CHECK(0,VALID()); /* even equal rights cannot share ownership */
        s[1].flags=SKR_LAB_R|SKR_LAB_W;
        s[1].span=(struct skr_lab_span){base+g+7,g-7};
        r=(struct skr_lab_span){base,4};
        CHECK(1,skr_lab_validate_layout(a,s,2,&r,1,base+4));
        CHECK(0,VALID()); /* reserved bytes in rounded prefix */
        r=(struct skr_lab_span){base+g-1,1};
        CHECK(0,VALID()); /* reserved byte in rounded suffix */
        r=(struct skr_lab_span){base+2*g,1};
        CHECK(0,skr_lab_validate_page_layout((struct skr_lab_span){base+4,4*g-4},s,2,&r,1,base+4,g));
        CHECK(0,skr_lab_validate_page_layout((struct skr_lab_span){base,g-1},s,1,NULL,0,base+4,g));
#undef VALID
        struct skr_lab_span result={99,77};
        CHECK(1,skr_lab_page_footprint((struct skr_lab_span){base+g-1,2},g,&result));
        CHECK(1,result.start==base && result.size==2*g);
        result=(struct skr_lab_span){99,77};
        CHECK(0,skr_lab_page_footprint((struct skr_lab_span){UINT64_MAX-7,4},g,&result));
        CHECK(1,result.start==99 && result.size==77);
        CHECK(0,skr_lab_page_footprint((struct skr_lab_span){base,0},g,&result));
        CHECK(0,skr_lab_page_footprint((struct skr_lab_span){base,1},g,NULL));
        for(uint64_t off=0;off<g;off++) {
            CHECK(1,skr_lab_page_footprint((struct skr_lab_span){base+off,1},g,&result));
            CHECK(1,result.start==base && result.size==g);
        }
    }
    struct skr_lab_span result={9,8};
    const uint64_t bad[]={0,1,4095,8192,UINT64_MAX};
    for(size_t i=0;i<sizeof bad/sizeof bad[0];i++) {
        CHECK(0,skr_lab_page_footprint((struct skr_lab_span){0,1},bad[i],&result));
        CHECK(1,result.start==9 && result.size==8);
    }
    printf("resident page layout: %u checks PASS\n",cases);
    return 0;
}
