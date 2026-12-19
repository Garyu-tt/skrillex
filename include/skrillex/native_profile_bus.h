/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_NATIVE_PROFILE_BUS_H
#define SKR_NATIVE_PROFILE_BUS_H
#include <stdint.h>
#include <stddef.h>

/* Independent diagnostic ABI, not the legacy ELF4 report. */
#define SKR_PROFILE_MAGIC UINT32_C(0x31504653)
#define SKR_PROFILE_WIRE_BYTES 136u
#define SKR_PROFILE_SATURATED 1u
typedef struct SkrNativeProfileTotals {
    uint64_t calls, retired, native_blocks, cache_hits;
    uint64_t hit_attempts, miss_attempts, emitted_blocks, emitted_bytes;
    uint64_t replaced_slots, full_syncs, short_syncs;
    uint64_t occupied_slots, resident_code_bytes, peak_slots, peak_code_bytes;
    unsigned flags;
} SkrNativeProfileTotals;

static inline void skr_profile_add(uint64_t *dst,uint64_t n,unsigned *flags)
{
    if (UINT64_MAX-*dst<n) {
        *dst=UINT64_MAX;
        *flags|=SKR_PROFILE_SATURATED;
    } else *dst+=n;
}

static inline void skr_profile_put(uint8_t *out,uint64_t v,unsigned bytes)
{
    for(unsigned i=0;i<bytes;++i)out[i]=(uint8_t)(v>>(8u*i));
}

static inline size_t skr_profile_encode(const SkrNativeProfileTotals *p,
                                        uint8_t *out,size_t cap)
{
    if(!p||!out||cap<SKR_PROFILE_WIRE_BYTES||
       (p->flags&~SKR_PROFILE_SATURATED))return 0;
    const uint64_t values[]={p->calls,p->retired,p->native_blocks,p->cache_hits,
        p->hit_attempts,p->miss_attempts,p->emitted_blocks,p->emitted_bytes,
        p->replaced_slots,p->full_syncs,p->short_syncs,p->occupied_slots,
        p->resident_code_bytes,p->peak_slots,p->peak_code_bytes};
    skr_profile_put(out,SKR_PROFILE_MAGIC,4);
    skr_profile_put(out+4,1,4);
    skr_profile_put(out+8,SKR_PROFILE_WIRE_BYTES,4);
    skr_profile_put(out+12,p->flags,4);
    for(unsigned i=0;i<15;++i)skr_profile_put(out+16+8*i,values[i],8);
    return SKR_PROFILE_WIRE_BYTES;
}
#endif
