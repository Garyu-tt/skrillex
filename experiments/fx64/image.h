/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_EXPERIMENT_FX64_IMAGE_H
#define SKR_EXPERIMENT_FX64_IMAGE_H
#include "../ovmf_reset/fx32/x87.h"

typedef struct {
    uint16_t control, status, opcode;
    uint8_t occupied, physical[8][10];
    uint64_t ip, dp;
    uint32_t mxcsr;
    uint8_t xmm[16][16];
} Fx64State;

/* Single private guest RAM region based at zero. Only defined fields are written. */
static inline int fx64_transfer(Fx64State *s, uint32_t mask, uint8_t *ram,
                                size_t size, uint64_t addr, int restore) {
    if ((addr & 15) || addr > size || size - addr < 512) return 0;
    uint8_t *p = ram + addr;
    uint32_t mxcsr = restore ? fx_field(p+24,4) : s->mxcsr;
    if ((mxcsr & ~mask) || (!restore && s->opcode > 0x7ff)) return 0;
    if (restore) {
        s->control = fx_field(p,2);
        s->status = fx_field(p+2,2);
        s->occupied = p[4];
        s->opcode = fx_field(p+6,2) & 0x7ff;
        s->ip = fx_field(p+8,4) | ((uint64_t)fx_field(p+12,4)<<32);
        s->dp = fx_field(p+16,4) | ((uint64_t)fx_field(p+20,4)<<32);
        s->mxcsr = mxcsr;
        memcpy(s->xmm,p+160,sizeof s->xmm);
    } else {
        fx_put(p,2,s->control);
        fx_put(p+2,2,s->status);
        p[4] = s->occupied;
        fx_put(p+6,2,s->opcode);
        fx_put(p+8,4,(uint32_t)s->ip);
        fx_put(p+12,4,s->ip>>32);
        fx_put(p+16,4,(uint32_t)s->dp);
        fx_put(p+20,4,s->dp>>32);
        fx_put(p+24,4,mxcsr);
        fx_put(p+28,4,mask);
        memcpy(p+160,s->xmm,sizeof s->xmm);
    }
    unsigned top = (s->status >> 11) & 7;
    for (unsigned i=0; i<8; ++i) {
        uint8_t *reg = s->physical[(top+i)&7], *slot = p+32+16*i;
        if (restore) memcpy(reg,slot,10);
        else memcpy(slot,reg,10);
    }
    return 1;
}
#endif
