// SPDX-License-Identifier: GPL-2.0-or-later
#include "skrillex/native_code.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
    /* Aligned-size fixture, never executed. First reject a wrongly linked
     * hosted implementation before handing any bytes to the API. */
    const uint8_t fixture[4] = {0};
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        return 1;
    UsirMachine machine;
    memset(&machine, 0, sizeof machine);
    machine.next_pc = UINT64_C(0x1122334455667788);
    uint8_t before[sizeof machine];
    memcpy(before, &machine, sizeof machine);

    SkrNativeCodeResult result;
    SkrNativeCode *prepared = NULL;
    if (skr_native_code_prepare_machine(fixture, sizeof fixture, &prepared, &result) !=
            SKR_NATIVE_CODE_UNAVAILABLE || prepared || result.executed || result.allocation_size ||
        skr_native_code_execute_machine(fixture, sizeof fixture, &machine, &result) !=
            SKR_NATIVE_CODE_UNAVAILABLE || result.executed || result.allocation_size ||
        memcmp(&machine, before, sizeof machine) ||
        skr_native_code_release(NULL, &result) != SKR_NATIVE_CODE_OK)
        return 1;
    puts("Unhosted native adapter: no heap dependency and no execution");
    return 0;
}
