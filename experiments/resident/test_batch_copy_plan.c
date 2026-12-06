/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "batch_copy_plan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int same(struct skr_lab_copy_plan a, struct skr_lab_copy_plan b)
{
    return a.clear.start==b.clear.start && a.clear.size==b.clear.size &&
        a.source==b.source && a.destination==b.destination &&
        a.bytes==b.bytes && a.final_flags==b.final_flags;
}
int main(void)
{
    unsigned checks=0;
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d failed\n",__LINE__); return EXIT_FAILURE; } checks++; } while (0)
    const uint64_t gs[]={4096,16384,65536};
    for (size_t k=0;k<3;k++) {
        const uint64_t g=gs[k], b=4*g;
        struct skr_lab_span a={b,32*g}, rd={g,2*g}, src={g,g};
        struct skr_lab_file_segment s[SKR_LAB_MAX_SEGMENTS];
        struct skr_lab_copy_plan out[SKR_LAB_MAX_SEGMENTS+1], one;
        unsigned char prior[sizeof out];
        for (size_t i=0;i<SKR_LAB_MAX_SEGMENTS;i++) {
            s[i]=(struct skr_lab_file_segment){{{b+2*i*g+4,8},
                i?SKR_LAB_R|SKR_LAB_W:SKR_LAB_R|SKR_LAB_X},4*i,i%2?0:4};
        }
#define BATCH(n,cap) skr_lab_plan_all_copies(a,rd,src,s,n,NULL,0,b+4,g,out,cap)
        for (size_t n=1;n<=SKR_LAB_MAX_SEGMENTS;n++) {
            memset(out,0xa5,sizeof out); memcpy(prior,out,sizeof out);
            for (size_t cap=0;cap<n;cap++) {
                CHECK(!BATCH(n,cap)); CHECK(!memcmp(out,prior,sizeof out));
            }
            CHECK(BATCH(n,n));
            for (size_t i=0;i<n;i++) {
                CHECK(skr_lab_plan_copy(a,rd,src,s,n,NULL,0,b+4,g,i,&one));
                CHECK(same(out[i],one));
                CHECK(out[i].clear.start==b+2*i*g && out[i].clear.size==g);
                CHECK(out[i].destination==b+2*i*g+4 && out[i].bytes==(i%2?0:4));
            }
            CHECK(!memcmp(out+n,prior+n*sizeof *out,sizeof out-n*sizeof *out));
            memcpy(prior,out,sizeof out);
            const uint64_t save=s[n-1].file_offset;
            s[n-1].file_offset=g+1;
            CHECK(!BATCH(n,n)); CHECK(!memcmp(out,prior,sizeof out));
            s[n-1].file_offset=save;
            CHECK(BATCH(n,n+1));
            CHECK(!memcmp(out+n,prior+n*sizeof *out,sizeof out-n*sizeof *out));
        }
        memcpy(prior,out,sizeof out);
        CHECK(!BATCH(0,16)); CHECK(!BATCH(17,17));
        CHECK(!skr_lab_plan_all_copies(a,rd,src,s,1,NULL,0,b+4,g,NULL,1));
        CHECK(!skr_lab_plan_all_copies(a,rd,src,NULL,1,NULL,0,b+4,g,out,1));
        CHECK(!memcmp(out,prior,sizeof out));
        src.start=b; rd=a;
        CHECK(!BATCH(16,16)); CHECK(!memcmp(out,prior,sizeof out));
#undef BATCH
    }
    printf("resident batch copy plan: %u checks PASS\n",checks);
    return EXIT_SUCCESS;
}
