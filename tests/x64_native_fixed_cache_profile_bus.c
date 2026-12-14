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

static void verify_transactional_encoding(void)
{
    SkrNativeProfileTotals p={.calls=UINT64_MAX,.retired=1,.flags=SKR_PROFILE_SATURATED};
    uint8_t storage[SKR_PROFILE_WIRE_BYTES+2], before[sizeof storage];
    memset(storage,0x5a,sizeof storage);
    memcpy(before,storage,sizeof storage);
    for(size_t cap=0;cap<SKR_PROFILE_WIRE_BYTES;++cap){
        assert(!skr_profile_encode(&p,storage+1,cap));
        assert(!memcmp(storage,before,sizeof storage));
    }
    assert(!skr_profile_encode(NULL,storage+1,SKR_PROFILE_WIRE_BYTES));
    assert(!memcmp(storage,before,sizeof storage));
    assert(!skr_profile_encode(&p,NULL,SKR_PROFILE_WIRE_BYTES));
    for(unsigned bit=1;bit<sizeof(unsigned)*8u;++bit){
        p.flags=SKR_PROFILE_SATURATED|(1u<<bit);
        assert(!skr_profile_encode(&p,storage+1,SKR_PROFILE_WIRE_BYTES));
        assert(!memcmp(storage,before,sizeof storage));
    }
    p.flags=SKR_PROFILE_SATURATED;
    skr_profile_add(&p.calls,0,&p.flags);
    skr_profile_add(&p.retired,1,&p.flags);
    assert(p.calls==UINT64_MAX && p.retired==2 && p.flags==SKR_PROFILE_SATURATED);
    assert(skr_profile_encode(&p,storage+1,SKR_PROFILE_WIRE_BYTES)==SKR_PROFILE_WIRE_BYTES);
    assert(storage[0]==0x5a && storage[sizeof storage-1]==0x5a);
    const uint8_t prefix[]={0x53,0x46,0x50,0x31,1,0,0,0,136,0,0,0,1,0,0,0,
        255,255,255,255,255,255,255,255,2,0,0,0,0,0,0,0};
    assert(!memcmp(storage+1,prefix,sizeof prefix));
    for(size_t i=sizeof prefix;i<SKR_PROFILE_WIRE_BYTES;++i)assert(storage[1+i]==0);
    puts("PASS: transactional wire boundaries and sticky saturation");
}

int main(void)
{
    verify_transactional_encoding();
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
