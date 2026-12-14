#include "skrillex/native_stage_clock.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    SkrStageClock total={0};
    for(unsigned i=0;i<1000;i++){
        SkrStageClock p={0};
        for(unsigned j=0;j<SKR_STAGE_COUNT;j++)skr_stage_record(&p,j,i,i+j+1);
        skr_stage_merge(&total,&p);
    }
    for(unsigned j=0;j<SKR_STAGE_COUNT;j++){
        assert(total.ticks[j]==1000u*(j+1));
        assert(total.samples[j]==1000);
    }
    assert(!total.invalid);
    skr_stage_record(&total,SKR_STAGE_SYNC,10,9);assert(total.invalid);
    SkrStageClock overflow={0};
    overflow.ticks[0]=UINT64_MAX;
    skr_stage_record(&overflow,0,1,2);
    assert(overflow.invalid&&overflow.ticks[0]==UINT64_MAX);
    /* Rejected observations must not alter any measured stage. A zero-duration
     * observation is still a sample, even at the highest timestamp. */
    for(unsigned stage=0;stage<SKR_STAGE_COUNT;stage++){
        SkrStageClock p={0};
        for(unsigned j=0;j<SKR_STAGE_COUNT;j++)skr_stage_record(&p,j,0,j+1);
        const SkrStageClock before=p;
        skr_stage_record(&p,stage,UINT64_MAX,UINT64_MAX-1);
        skr_stage_record(&p,SKR_STAGE_COUNT,0,1);
        skr_stage_record(&p,(unsigned)-1,0,0);
        assert(p.invalid);
        for(unsigned j=0;j<SKR_STAGE_COUNT;j++){
            assert(p.ticks[j]==before.ticks[j]);
            assert(p.samples[j]==before.samples[j]);
        }
        skr_stage_record(&p,stage,UINT64_MAX,UINT64_MAX);
        assert(p.invalid);
        for(unsigned j=0;j<SKR_STAGE_COUNT;j++){
            assert(p.ticks[j]==before.ticks[j]);
            assert(p.samples[j]==before.samples[j]+(j==stage));
        }
    }
    puts("PASS: 4000 stage samples, merge, backwards time and saturation");
}
