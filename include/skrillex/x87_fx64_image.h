/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_X87_FX64_IMAGE_H
#define SKRILLEX_X87_FX64_IMAGE_H
#include <stdint.h>
#include <string.h>
#include "skrillex/x87_legacy_state.h"

enum { SKR_X87_FX64_AREA = 512, SKR_X87_FX64_DEFINED = 416 };
typedef struct SkrX87Fx64Image {
    uint16_t control, status, tag, opcode;
    uint64_t ip, operand;
    uint32_t mxcsr;
    uint8_t st[8][10]; /* Physical register order. */
    uint8_t xmm[16][16];
} SkrX87Fx64Image;

/* MXCSR bits the modeled CPU accepts and reports as MXCSR_MASK. Bit 6 is DAZ:
 * every SSE2-era x86-64 CPU has it, and crtfastmath.o (-ffast-math) sets it
 * at program start without probing, so refusing it kills stock binaries. */
#define SKR_X64_MXCSR_MASK UINT32_C(0xffff)

static inline uint64_t skr_fx64_read_pointer(const uint8_t *p) {
    return skr_x87_legacy_read_le(p,4) | (uint64_t)skr_x87_legacy_read_le(p+4,4)<<32;
}

static inline void skr_fx64_write_pointer(uint8_t *p,uint64_t v) {
    skr_x87_legacy_write_le(p,(uint32_t)v,4);
    skr_x87_legacy_write_le(p+4,(uint32_t)(v>>32),4);
}

/* Convert the abridged physical tag bit to the full x87 tag, using the
   raw 80-bit encoding. An empty slot remains empty regardless of payload. */
static inline unsigned skr_fx64_tag(const uint8_t *v) {
    const unsigned exp = (v[8] | (v[9]<<8)) & 0x7fffu;
    if (exp == 0) {
        unsigned nonzero = 0;
        for (unsigned i=0;i<8;++i) nonzero|=v[i];
        return nonzero ? 2u : 1u;
    }
    return exp != 0x7fffu && (v[7]&0x80u) ? 0u : 2u;
}

/* Decode state, not an instruction: no host floating-point operations.
   The modeled CPU selects supported MXCSR bits, never the image's mask. */
static inline int skr_fx64_decode(SkrX87Fx64Image *out,const uint8_t *src,
                                  size_t bytes,uint32_t mxcsr_mask) {
    if (!out || !src || bytes!=SKR_X87_FX64_AREA) return 0;
    const uint32_t mxcsr = skr_x87_legacy_read_le(src+24,4);
    if (mxcsr & ~mxcsr_mask) return 0;
    SkrX87Fx64Image result = {0};
    result.control=(uint16_t)skr_x87_legacy_read_le(src,2);
    result.status=(uint16_t)skr_x87_legacy_read_le(src+2,2);
    result.opcode=(uint16_t)(skr_x87_legacy_read_le(src+6,2)&0x7ffu);
    result.ip=skr_fx64_read_pointer(src+8);
    result.operand=skr_fx64_read_pointer(src+16);
    result.mxcsr=mxcsr;
    const unsigned top=(result.status>>11)&7u;
    for (unsigned i=0;i<8;++i) {
        const unsigned slot=(top+i)&7u;
        memcpy(result.st[slot],src+32+16u*i,10u);
        const unsigned tag = src[4]&(1u<<slot) ? skr_fx64_tag(result.st[slot]) : 3u;
        result.tag |= (uint16_t)(tag<<(2u*slot));
    }
    memcpy(result.xmm,src+160,sizeof result.xmm);
    *out=result;
    return 1;
}

static inline void skr_fx64_encode(uint8_t out[SKR_X87_FX64_DEFINED],
                                   const SkrX87Fx64Image *state,uint32_t mxcsr_mask) {
    memset(out,0,SKR_X87_FX64_DEFINED);
    skr_x87_legacy_write_le(out,state->control,2);
    skr_x87_legacy_write_le(out+2,state->status,2);
    skr_x87_legacy_write_le(out+6,state->opcode&0x7ffu,2);
    skr_fx64_write_pointer(out+8,state->ip);
    skr_fx64_write_pointer(out+16,state->operand);
    skr_x87_legacy_write_le(out+24,state->mxcsr,4);
    skr_x87_legacy_write_le(out+28,mxcsr_mask,4);
    const unsigned top=(state->status>>11)&7u;
    for (unsigned i=0;i<8;++i) {
        if (((state->tag>>(2u*i))&3u)!=3u) out[4]|=(uint8_t)(1u<<i);
        memcpy(out+32+16u*i,state->st[(top+i)&7u],10u);
    }
    memcpy(out+160,state->xmm,sizeof state->xmm);
}
#endif
