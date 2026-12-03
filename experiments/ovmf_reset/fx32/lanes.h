/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_RESET_FX32_LANES_H
#define SKR_RESET_FX32_LANES_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Legacy 512-byte image, SIMD fields only; x87 bytes remain caller-owned.
 * ram represents a private writable guest mapping starting at guest zero. */
typedef struct { uint32_t mxcsr; uint8_t xmm[8][16]; } Fx32Lanes;
enum { FX32_BYTES=512, FX32_MXCSR=24, FX32_MASK=28, FX32_XMM=160 };
static inline int fx32_lanes_transfer(Fx32Lanes *state, uint32_t allowed,
                                      uint8_t *ram, size_t size, uint32_t address,
                                      int restore) {
    if ((address & 15) || address>size || size-address<FX32_BYTES) return 0;
    uint8_t *image=ram+address;
    if (restore) {
        uint32_t control=0;
        for (unsigned i=0;i<4;i++) control|=(uint32_t)image[FX32_MXCSR+i]<<(8*i);
        if (control & ~allowed) return 0;
        state->mxcsr=control;
        memcpy(state->xmm,image+FX32_XMM,sizeof state->xmm);
    } else {
        if (state->mxcsr & ~allowed) return 0;
        for (unsigned i=0;i<4;i++) {
            image[FX32_MXCSR+i]=(uint8_t)(state->mxcsr>>(8*i));
            image[FX32_MASK+i]=(uint8_t)(allowed>>(8*i));
        }
        memcpy(image+FX32_XMM,state->xmm,sizeof state->xmm);
    }
    return 1;
}
#endif
