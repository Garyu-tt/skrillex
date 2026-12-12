/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/exoboot_reservation_binding.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>

int main(void)
{
    const SkrExobootReservationBinding verified = {11, 21, UINT64_MAX};
    const uint64_t launches[] = {11, 12, 0};
    const uint64_t reservations[] = {21, 22, 0};
    const uint64_t generations[] = {UINT64_MAX, UINT64_MAX - 1, 0};
    const SkrExobootOwnerState ownership[] = {
        SKR_EXOBOOT_OWNER_PRESENT, SKR_EXOBOOT_OWNER_REVOKED,
        SKR_EXOBOOT_OWNER_UNREADABLE, (SkrExobootOwnerState)99
    };
    unsigned count = 0;
    for (size_t l = 0; l < 3; ++l)
        for (size_t r = 0; r < 3; ++r)
            for (size_t g = 0; g < 3; ++g)
                for (size_t o = 0; o < 4; ++o) {
                    SkrExobootReservationBinding current = {launches[l], reservations[r], generations[g]};
                    assert(skr_exoboot_reservation_binding_matches(&verified, &current, ownership[o]) ==
                           (l == 0 && r == 0 && g == 0 && o == 0));
                    ++count;
                }
    const SkrExobootReservationBinding uninitialized[] = {
        {0, 21, 2}, {11, 0, 2}, {11, 21, 0}, {0, 0, 0}
    };
    for (size_t i = 0; i < sizeof uninitialized / sizeof uninitialized[0]; ++i) {
        assert(!skr_exoboot_reservation_binding_matches(&uninitialized[i], &uninitialized[i],
                                                       SKR_EXOBOOT_OWNER_PRESENT));
        ++count;
    }
    assert(!skr_exoboot_reservation_binding_matches(NULL, &verified, SKR_EXOBOOT_OWNER_PRESENT));
    assert(!skr_exoboot_reservation_binding_matches(&verified, NULL, SKR_EXOBOOT_OWNER_PRESENT));
    count += 2;
    printf("Exoboot reservation binding model: %u cases passed\n", count);
    return 0;
}
