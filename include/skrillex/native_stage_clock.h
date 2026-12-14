/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_NATIVE_STAGE_CLOCK_H
#define SKR_NATIVE_STAGE_CLOCK_H
#include <stdint.h>
enum { SKR_STAGE_LIFT,SKR_STAGE_EMIT,SKR_STAGE_SYNC,SKR_STAGE_EXECUTE,SKR_STAGE_COUNT };
typedef struct SkrStageClock {
    uint64_t ticks[SKR_STAGE_COUNT], samples[SKR_STAGE_COUNT];
    unsigned invalid;
} SkrStageClock;
static inline void skr_stage_sum(uint64_t *v,uint64_t n,unsigned *invalid)
{
    if(UINT64_MAX-*v<n){*v=UINT64_MAX;*invalid=1;}
    else *v+=n;
}
static inline void skr_stage_record(SkrStageClock *p,unsigned stage,uint64_t begin,uint64_t end)
{
    if(stage>=SKR_STAGE_COUNT||end<begin){p->invalid=1;return;}
    skr_stage_sum(&p->ticks[stage],end-begin,&p->invalid);
    skr_stage_sum(&p->samples[stage],1,&p->invalid);
}
static inline void skr_stage_merge(SkrStageClock *p,const SkrStageClock *q)
{
    p->invalid|=q->invalid;
    for(unsigned i=0;i<SKR_STAGE_COUNT;i++){
        skr_stage_sum(&p->ticks[i],q->ticks[i],&p->invalid);
        skr_stage_sum(&p->samples[i],q->samples[i],&p->invalid);
    }
}
#ifdef SKR_X64_NATIVE_PROFILE_TIMED
#if !defined(__aarch64__) || !defined(SKR_NATIVE_CODE_BARE_METAL) || !defined(SKR_X64_NATIVE_PROFILE)
#error "Timed profiling requires the AArch64 bare-metal profile backend"
#endif
static inline uint64_t skr_stage_now(void)
{
    uint64_t ticks;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0\n\tisb":"=r"(ticks)::"memory");
    return ticks;
}
#endif
#endif
