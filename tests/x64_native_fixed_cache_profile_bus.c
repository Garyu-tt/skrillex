/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/native_profile_bus.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t get(const uint8_t *p,unsigned n)
{
    uint64_t v=0;
    for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(8*i);
    return v;
}

static void check_add_boundaries(void)
{
    const uint64_t values[]={0,1,2,UINT64_C(0x7fffffffffffffff),
        UINT64_C(0x8000000000000000),UINT64_MAX-2,UINT64_MAX-1,UINT64_MAX};
    for(unsigned a=0;a<sizeof values/sizeof values[0];++a)
        for(unsigned b=0;b<sizeof values/sizeof values[0];++b)
            for(unsigned initial=0;initial<4;++initial){
                uint64_t dst=values[a];
                unsigned flags=initial;
                const uint64_t sum=values[a]+values[b];
                const int overflow=sum<values[a];
                skr_profile_add(&dst,values[b],&flags);
                assert(dst==(overflow?UINT64_MAX:sum));
                assert(flags==(initial|(overflow?SKR_PROFILE_SATURATED:0u)));
                skr_profile_add(&dst,0,&flags);
                assert(dst==(overflow?UINT64_MAX:sum));
                assert(flags==(initial|(overflow?SKR_PROFILE_SATURATED:0u)));
            }
}

int main(void)
{
    check_add_boundaries();
    unsigned count=0;
    for(unsigned i=0;i<1000;++i){
        SkrNativeProfileTotals p={.calls=i,.retired=UINT64_C(0x1122334455667788)+i,
            .native_blocks=3,.cache_hits=4,.hit_attempts=5,.miss_attempts=6,
            .emitted_blocks=7,.emitted_bytes=8,.replaced_slots=9,.full_syncs=10,
            .short_syncs=11,.occupied_slots=12,.resident_code_bytes=13,
            .peak_slots=14,.peak_code_bytes=15};
        uint8_t wire[SKR_PROFILE_WIRE_BYTES+1];
        memset(wire,0xa5,sizeof wire);
        for(unsigned cap=0;cap<SKR_PROFILE_WIRE_BYTES;++cap){
            assert(!skr_profile_encode(&p,wire,cap));
            assert(wire[0]==0xa5 && wire[sizeof wire-1]==0xa5);
            ++count;
        }
        assert(skr_profile_encode(&p,wire,sizeof wire)==SKR_PROFILE_WIRE_BYTES);
        assert(get(wire,4)==SKR_PROFILE_MAGIC && get(wire+4,4)==1);
        assert(get(wire+8,4)==SKR_PROFILE_WIRE_BYTES && !get(wire+12,4));
        assert(get(wire+16,8)==i);
        assert(get(wire+24,8)==UINT64_C(0x1122334455667788)+i);
        for(unsigned j=2;j<15;++j)assert(get(wire+16+j*8,8)==j+1);
        assert(wire[136]==0xa5);
        p.calls=UINT64_MAX-1;
        skr_profile_add(&p.calls,1,&p.flags);
        assert(p.calls==UINT64_MAX && !p.flags);
        skr_profile_add(&p.calls,1,&p.flags);
        assert(p.calls==UINT64_MAX && p.flags==SKR_PROFILE_SATURATED);
        assert(skr_profile_encode(&p,wire,sizeof wire)==SKR_PROFILE_WIRE_BYTES);
        assert(get(wire+12,4)==1 && get(wire+16,8)==UINT64_MAX);
        p.flags=2;
        assert(!skr_profile_encode(&p,wire,sizeof wire));
    }
    printf("PASS: 1000 wire records, %u undersized buffers, saturation and flag rejection\n",count);
    return 0;
}
