/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "source_layout.h"
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    unsigned cases=0;
#define CHECK(want,expr) do { if (!!(expr)!=(want)) { \
    fprintf(stderr,"line %d case %u failed\n",__LINE__,cases); return EXIT_FAILURE; } cases++; } while(0)
    const uint64_t gs[]={4096,16384,65536};
    for(size_t i=0;i<sizeof gs/sizeof gs[0];i++) {
        uint64_t g=gs[i], b=4*g;
        struct skr_lab_span a={b,4*g}, rd={g,8*g}, src={2*g,g};
        struct skr_lab_file_segment s[]={{{{b+4,4},SKR_LAB_R|SKR_LAB_X},0,4},
                                         {{{b+2*g+4,4},SKR_LAB_R|SKR_LAB_W},0,0}};
#define VALID() skr_lab_validate_source_layout(a,rd,src,s,2,NULL,0,b+4,g)
        CHECK(1,VALID());
        src.start=b-g; CHECK(1,VALID()); /* adjacent before destination */
        src.start++; CHECK(0,VALID()); /* overlaps padding only */
        src.start=b+g; CHECK(1,VALID()); /* hole between pages */
        src.start++; CHECK(0,VALID()); /* overlaps BSS footprint */
        src.start=b+3*g; CHECK(1,VALID()); /* adjacent after BSS */
        src.start=b+3*g-1; CHECK(0,VALID());
        src=(struct skr_lab_span){2*g,3}; CHECK(0,VALID()); /* image too small */
        src.size=4; CHECK(1,VALID());
        src.start=g-1; CHECK(0,VALID());
        src.start=UINT64_MAX-1; CHECK(0,VALID());
        src.start=2*g; src.size=0; CHECK(0,VALID());
        src.size=g;
        rd.size=UINT64_MAX; CHECK(0,VALID());
        rd.size=8*g;
        struct skr_lab_span staging={b+g,g}; src=staging;
        CHECK(1,skr_lab_validate_source_layout(a,rd,src,s,2,&staging,1,b+4,g));
        for(uint64_t off=0;off<g;off++) {
            src=(struct skr_lab_span){b+off,4}; CHECK(0,VALID());
            src.start=b+g+off; CHECK(off<=g-4,VALID());
            src.start=b+2*g+off; CHECK(0,VALID());
        }
#undef VALID
    }
    printf("resident source layout: %u checks PASS\n",cases);
    return 0;
}
