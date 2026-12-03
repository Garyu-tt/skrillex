/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_FX32_X87_H
#define SKR_FX32_X87_H
#include "lanes.h"

typedef struct {
    uint16_t control, status, opcode, cs, ds;
    uint32_t ip, dp;
    uint8_t occupied, physical[8][10];
    Fx32Lanes lanes;
} Fx32State;

static inline uint32_t fx_field(const uint8_t *p, unsigned bytes) {
    uint32_t value=0;
    for (unsigned i=0;i<bytes;++i) value|=(uint32_t)p[i]<<(8*i);
    return value;
}
static inline void fx_put(uint8_t *p, unsigned bytes, uint32_t value) {
    for (unsigned i=0;i<bytes;++i) p[i]=(uint8_t)(value>>(8*i));
}

/* FSW owns TOP; FTW bit n describes physical Rn. Wire slots hold ST(i).
 * The legacy pointer format here includes FCS/FDS (no selector deprecation). */
static inline int fx32_transfer(Fx32State *state, uint32_t allowed,
                                uint8_t *ram, size_t size, uint32_t addr, int restore) {
    if (!restore && state->opcode>0x7ff) return 0;
    /* SIMD transfer validates the entire range and control before writing.
     * All x87 field transfers below are infallible. Reserved input bits are ignored. */
    if (!fx32_lanes_transfer(&state->lanes,allowed,ram,size,addr,restore)) return 0;
    uint8_t *p=ram+addr;
    if (restore) {
        state->control=(uint16_t)fx_field(p,2);
        state->status=(uint16_t)fx_field(p+2,2);
        state->occupied=p[4];
        state->opcode=(uint16_t)(fx_field(p+6,2)&0x7ff);
        state->ip=fx_field(p+8,4);
        state->cs=(uint16_t)fx_field(p+12,2);
        state->dp=fx_field(p+16,4);
        state->ds=(uint16_t)fx_field(p+20,2);
    } else {
        fx_put(p,2,state->control);
        fx_put(p+2,2,state->status);
        p[4]=state->occupied;
        fx_put(p+6,2,state->opcode);
        fx_put(p+8,4,state->ip);
        fx_put(p+12,2,state->cs);
        fx_put(p+16,4,state->dp);
        fx_put(p+20,2,state->ds);
    }
    unsigned top=(state->status>>11)&7;
    for (unsigned i=0;i<8;i++) {
        uint8_t *reg=state->physical[(top+i)&7], *slot=p+32+16*i;
        if (restore) memcpy(reg,slot,10);
        else memcpy(slot,reg,10);
    }
    return 1;
}
#endif
