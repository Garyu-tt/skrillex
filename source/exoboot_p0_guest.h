/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKR_EXOBOOT_P0_GUEST_H
#define SKR_EXOBOOT_P0_GUEST_H
#include <stdint.h>

/* Shared with the Linux native witness: movabs, mov, add, return marker. */
static const uint8_t skr_exoboot_p0_arithmetic[] = {
    0x48, 0xb8, 42, 0, 0, 0, 1, 0, 0, 0,
    0x48, 0x89, 0xc1,
    0x48, 0x01, 0xc8,
    0xc3
};
#endif
