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
    puts("PASS: 4000 stage samples, merge, backwards time and saturation");
}
