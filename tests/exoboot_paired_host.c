/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux host only. No board entry, memory reservation, or firmware writes. */
#include <stdio.h>
#include "skrillex_route.h"

int exoboot_wire_suite(void);
int skrillex_closed_guest_suite(void);

int main(void)
{
    const struct skr_entry default_entry = {0};
    struct skr_entry disabled_entry = {0};
    skr_entry_add(&disabled_entry, "skrillex", "0");
    if (skr_entry_route(&default_entry) != SKR_NATIVE ||
        skr_entry_route(&disabled_entry) != SKR_NATIVE) {
        fputs("Exoboot native route control failed\n", stderr);
        return 1;
    }
    puts("Exoboot default and explicit opt-out route: PASS (host model)");
    if (exoboot_wire_suite() || skrillex_closed_guest_suite()) return 1;
    puts("Paired wire + fixed AMD64 guest, same Linux executable: PASS");
    return 0;
}
