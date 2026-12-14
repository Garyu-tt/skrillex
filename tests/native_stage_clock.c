#include "skrillex/native_stage_clock.h"
#include <assert.h>
#include <stdio.h>
static void check_boundaries(void)
{
    for(unsigned stage=0;stage<SKR_STAGE_COUNT;stage++){
        SkrStageClock p={0}, q={0};
        /* Exactly representable maximum is valid; the next increment saturates. */
        p.ticks[stage]=UINT64_MAX-1;
        p.samples[stage]=UINT64_MAX-1;
        skr_stage_record(&p,stage,0,1);
        assert(!p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        skr_stage_record(&p,stage,5,5);
        assert(p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        p=(SkrStageClock){0};
        p.ticks[stage]=UINT64_MAX-1;
        q.ticks[stage]=1;
        q.samples[stage]=UINT64_MAX;
        skr_stage_merge(&p,&q);
        assert(!p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        q.ticks[stage]=1;
        q.samples[stage]=1;
        skr_stage_merge(&p,&q);
        assert(p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        for(unsigned j=0;j<SKR_STAGE_COUNT;j++)if(j!=stage)
            assert(!p.ticks[j]&&!p.samples[j]);
        /* Invalid records must not mutate any stage, including the valid stage. */
        p=(SkrStageClock){0};
        skr_stage_record(&p,stage,2,1);
        skr_stage_record(&p,SKR_STAGE_COUNT,0,1);
        assert(p.invalid);
        for(unsigned j=0;j<SKR_STAGE_COUNT;j++)assert(!p.ticks[j]&&!p.samples[j]);
        q=(SkrStageClock){0};
        q.invalid=1;
        q.ticks[stage]=3;
        q.samples[stage]=1;
        p=(SkrStageClock){0};
        skr_stage_merge(&p,&q);
        assert(p.invalid&&p.ticks[stage]==3&&p.samples[stage]==1);
    }
}
int main(void)
{
    check_boundaries();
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
