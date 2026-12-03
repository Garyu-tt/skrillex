/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_DIVSS_OPERANDS_H
#define SKR_DIVSS_OPERANDS_H
#include <stdint.h>
/* Normal dividend, signed zero or normal signed power-of-two divisor. */
static inline int divss_profile_operands(uint32_t a, uint32_t b) {
    unsigned ea=(a>>23)&255, eb=(b>>23)&255;
    return ea!=0 && ea!=255 && eb!=255 && !(b&0x7fffff);
}
#endif
