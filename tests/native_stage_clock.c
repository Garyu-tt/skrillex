#include "skrillex/native_stage_clock.h"
#include <assert.h>
#include <stdio.h>
static void verify_boundaries(void)
{
    for(unsigned stage=0;stage<SKR_STAGE_COUNT;stage++){
        SkrStageClock p={0}, q={0};
        p.ticks[stage]=UINT64_MAX-1;
        p.samples[stage]=UINT64_MAX-1;
        skr_stage_record(&p,stage,0,1);
        assert(!p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        skr_stage_record(&p,stage,UINT64_MAX,UINT64_MAX);
        assert(p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        p=(SkrStageClock){0};
        p.ticks[stage]=UINT64_MAX-1;
        p.samples[stage]=4;
        q.ticks[stage]=1;
        q.samples[stage]=UINT64_MAX-4;
        skr_stage_merge(&p,&q);
        assert(!p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        q.samples[stage]=0;
        skr_stage_merge(&p,&q);
        assert(p.invalid&&p.ticks[stage]==UINT64_MAX&&p.samples[stage]==UINT64_MAX);
        p=(SkrStageClock){0}; q=(SkrStageClock){0};
        p.samples[stage]=UINT64_MAX;
        q.samples[stage]=1;
        q.ticks[stage]=7;
        skr_stage_merge(&p,&q);
        assert(p.invalid&&p.ticks[stage]==7&&p.samples[stage]==UINT64_MAX);
        for(unsigned other=0;other<SKR_STAGE_COUNT;other++)if(other!=stage){
            assert(p.ticks[other]==0&&p.samples[other]==0);
        }
        assert(!q.invalid&&q.ticks[stage]==7&&q.samples[stage]==1);
    }
    SkrStageClock p={0}, q={0};
    skr_stage_record(&p,SKR_STAGE_LIFT,3,8);
    skr_stage_record(&p,SKR_STAGE_COUNT,0,1);
    skr_stage_record(&p,SKR_STAGE_LIFT,9,8);
    assert(p.invalid&&p.ticks[SKR_STAGE_LIFT]==5&&p.samples[SKR_STAGE_LIFT]==1);
    for(unsigned other=1;other<SKR_STAGE_COUNT;other++){
        assert(p.ticks[other]==0&&p.samples[other]==0);
    }
    skr_stage_merge(&q,&p);
    assert(q.invalid&&q.ticks[SKR_STAGE_LIFT]==5&&q.samples[SKR_STAGE_LIFT]==1);
    skr_stage_record(&q,SKR_STAGE_EXECUTE,UINT64_MAX,UINT64_MAX);
    assert(q.invalid&&q.ticks[SKR_STAGE_EXECUTE]==0&&q.samples[SKR_STAGE_EXECUTE]==1);
}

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
    verify_boundaries();
    puts("PASS: 4000 stage samples, merge, backwards time and saturation");
}
