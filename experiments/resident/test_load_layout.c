/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "load_layout.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct skr_lab_span a={0x1000,0x1000};
    struct skr_lab_segment s[]={{{0x1000,0x100},SKR_LAB_R|SKR_LAB_X},
                                {{0x1100,0x100},SKR_LAB_R|SKR_LAB_W}};
    struct skr_lab_span r[]={{0x1200,0x100},{0x1300,0x100}};
    unsigned cases=0;
#define CHECK(expected, expr) do { assert(!!(expr)==(expected)); cases++; } while(0)
#define VALID(entry) skr_lab_validate_layout(a,s,2,r,2,(entry))
    CHECK(1,VALID(0x1000)); CHECK(1,VALID(0x10fc));
    CHECK(0,VALID(0x1001)); CHECK(0,VALID(0x1100)); CHECK(0,VALID(0x0ffc));
    CHECK(0,VALID(UINT64_MAX-3));
    for(unsigned f=0;f<16;f++) {
        s[0].flags=f;
        CHECK(f==(SKR_LAB_R|SKR_LAB_X),VALID(0x1000));
    }
    s[0].flags=SKR_LAB_R|SKR_LAB_X;
    struct skr_lab_span bad[]={{0x0fff,1},{0x1000,0},{0x1fff,2},
        {UINT64_MAX-3,4},{0x10ff,2},{0x1200,1},{0x1300,1}};
    for(size_t i=0;i<sizeof bad/sizeof bad[0];i++) {
        s[1].span=bad[i]; CHECK(0,VALID(0x1000));
    }
    s[1].span=(struct skr_lab_span){0x1100,0x100};
    r[1]=(struct skr_lab_span){0x12ff,2}; CHECK(0,VALID(0x1000));
    r[1]=(struct skr_lab_span){0x1fff,2}; CHECK(0,VALID(0x1000));
    r[1]=(struct skr_lab_span){0x1300,0x100};
    s[0].span.size=3; CHECK(0,VALID(0x1000));
    s[0].span.size=0x100;
    CHECK(0,skr_lab_validate_layout(a,NULL,2,r,2,0x1000));
    CHECK(0,skr_lab_validate_layout(a,s,0,r,2,0x1000));
    CHECK(0,skr_lab_validate_layout(a,s,17,r,2,0x1000));
    CHECK(0,skr_lab_validate_layout(a,s,2,NULL,2,0x1000));
    CHECK(0,skr_lab_validate_layout(a,s,2,r,33,0x1000));
    CHECK(1,skr_lab_validate_layout(a,s,2,NULL,0,0x1000));
    a=(struct skr_lab_span){UINT64_MAX-0xff,0xff};
    s[0].span=(struct skr_lab_span){UINT64_MAX-0xff,0xfc};
    CHECK(1,skr_lab_validate_layout(a,s,1,NULL,0,UINT64_MAX-7));
    CHECK(0,skr_lab_validate_layout(a,s,1,NULL,0,UINT64_MAX-3));
    a.size=0x100; CHECK(0,skr_lab_validate_layout(a,s,1,NULL,0,UINT64_MAX-7));
    printf("resident load layout: %u cases PASS\n",cases);
    return 0;
}
