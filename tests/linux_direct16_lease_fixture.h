/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_LEASE_FIXTURE_H
#define SKR_LD16_LEASE_FIXTURE_H
#include "../tools/exoboot/linux_direct16_receiver.h"

/* Independent synthetic test vector for both sides of the transaction.
 * Does not implement the platform owner or describe allocated memory. */
static const Ld16BoardLease ld16_test_lease = {
    .generation = UINT64_C(0x100000011),
    .digest = {0x04030201,0x08070605,0x0c0b0a09,0x100f0e0d,
               0x14131211,0x18171615,0x1c1b1a19,0x201f1e1d},
    .kernel_size = 15128968, .initramfs_size = 209,
    .manifest = {.kernel = {1}, .initramfs = {2}},
    .span_count = 5,
    .spans = {{UINT64_C(0xb0200000),0x200000,1}, {0xb0400000,0x800000,1},
              {0xb4000000,0x2000000,0}, {0xb6000000,0x200000,0},
              {UINT64_C(0x100000000),UINT64_C(0x60000000),0}}
};
#endif
