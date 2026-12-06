/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "file_layout.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    unsigned cases=0;
#define CHECK(expected, expr) do { assert((!!(expr))==(expected)); cases++; } while(0)
    const uint64_t gs[]={4096,16384,65536};
    for(size_t i=0;i<sizeof gs/sizeof gs[0];i++) {
        const uint64_t g=gs[i], base=4*g, image_size=2*g;
        const struct skr_lab_span a={base,4*g};
        struct skr_lab_file_segment s[]={{{{base,g},SKR_LAB_R|SKR_LAB_X},0,g/2},
                                         {{{base+g,g},SKR_LAB_R|SKR_LAB_W},g,g/2},
                                         {{{base+2*g,g},SKR_LAB_R|SKR_LAB_W},image_size,0}};
        struct skr_lab_span r={base+3*g,1};
#define VALID(e) skr_lab_validate_file_layout(a,s,3,&r,1,(e),g,image_size)
        CHECK(1,VALID(base));
        CHECK(1,VALID(base+g/2-4));
        CHECK(0,VALID(base+g/2)); /* zero-fill tail is not an entry */
        CHECK(0,VALID(base+g)); /* nonexecutable data */
        CHECK(0,VALID(base+1));
        CHECK(0,VALID(base+2*g));
        s[0].file_size=g/2-1;
        CHECK(0,VALID(base+g/2-4)); /* last instruction straddles file end */
        s[0].file_size=0;
        CHECK(0,VALID(base));
        s[0].file_size=3;
        CHECK(0,VALID(base));
        s[0].file_size=4;
        CHECK(1,VALID(base));
        s[0].file_size=g/2;
        s[1].file_offset=image_size;
        CHECK(0,VALID(base));
        s[1].file_offset=image_size-s[1].file_size;
        CHECK(1,VALID(base));
        s[1].file_offset++;
        CHECK(0,VALID(base));
        s[1].file_offset=UINT64_MAX;
        CHECK(0,VALID(base));
        s[1].file_offset=0;s[1].file_size=UINT64_MAX;
        CHECK(0,VALID(base));
        s[1].file_size=g+1;
        CHECK(0,VALID(base)); /* within source but beyond destination */
        s[1].file_size=g/2;
        CHECK(1,VALID(base)); /* read-only source reuse allowed */
        s[2].file_offset=image_size+1;
        CHECK(0,VALID(base));
        s[2].file_offset=image_size;
        s[2].memory.span.start=base+g;
        CHECK(0,VALID(base));
        s[2].memory.span.start=base+2*g;
        s[0].memory.flags|=SKR_LAB_W;
        CHECK(0,VALID(base));
        s[0].memory.flags=SKR_LAB_R|SKR_LAB_X;
        r.start=base+1;
        CHECK(0,VALID(base));
        r.start=base+3*g;
        CHECK(1,VALID(base));
        for(uint64_t n=0;n<=g;n++) {
            s[0].file_size=n;
            CHECK(n>=4,VALID(base));
            CHECK(n>=g/2+4,VALID(base+g/2));
        }
        CHECK(0,skr_lab_validate_file_layout(a,NULL,3,&r,1,base,g,image_size));
        CHECK(0,skr_lab_validate_file_layout(a,s,0,&r,1,base,g,image_size));
        CHECK(0,skr_lab_validate_file_layout(a,s,SKR_LAB_MAX_SEGMENTS+1,&r,1,base,g,image_size));
        CHECK(0,skr_lab_validate_file_layout(a,s,3,&r,1,base,g,0));
        CHECK(0,skr_lab_validate_file_layout(a,s,3,&r,1,base,8192,image_size));
        CHECK(0,skr_lab_validate_file_layout(a,s,3,NULL,1,base,g,image_size));
#undef VALID
    }
    printf("resident file layout: %u checks PASS\n",cases);
    return 0;
}
