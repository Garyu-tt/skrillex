// SPDX-License-Identifier: GPL-2.0-or-later
#include "skrillex/native_code.h"

#include <stdio.h>
#include <string.h>

static int clean_result(const SkrNativeCodeResult *result, SkrNativeCodeStatus expected)
{
    return result->status == expected &&
           result->capability == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE &&
           result->machine_status == USIR_STATUS_INVALID_PROGRAM &&
           !result->platform_error && !result->executed && !result->allocation_size;
}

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

    const struct {
        const uint8_t *code;
        size_t size;
        SkrNativeCodeStatus expected;
    } cases[] = {
        {fixture, sizeof fixture, SKR_NATIVE_CODE_UNAVAILABLE},
        {NULL, sizeof fixture, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {fixture, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {fixture, 3, SKR_NATIVE_CODE_INVALID_ARGUMENT},
    };
    SkrNativeCodeResult result;
    SkrNativeCode *prepared = NULL;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        memset(&result, 0xa5, sizeof result);
        if (skr_native_code_prepare_machine(cases[i].code, cases[i].size, &prepared, &result) !=
                cases[i].expected || prepared || !clean_result(&result, cases[i].expected))
            return 1;
        memset(&result, 0xa5, sizeof result);
        if (skr_native_code_execute_machine(cases[i].code, cases[i].size, &machine, &result) !=
                cases[i].expected || !clean_result(&result, cases[i].expected) ||
            memcmp(&machine, before, sizeof machine))
            return 1;
    }
    memset(&result, 0xa5, sizeof result);
    if (skr_native_code_prepare_machine(fixture, sizeof fixture, NULL, &result) !=
            SKR_NATIVE_CODE_INVALID_ARGUMENT || !clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT))
        return 1;
    memset(&result, 0xa5, sizeof result);
    if (skr_native_code_execute_machine(fixture, sizeof fixture, NULL, &result) !=
            SKR_NATIVE_CODE_INVALID_ARGUMENT || !clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT))
        return 1;
    memset(&result, 0xa5, sizeof result);
    if (skr_native_code_execute_prepared_machine(NULL, &machine, &result) !=
            SKR_NATIVE_CODE_INVALID_ARGUMENT || !clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT) ||
        memcmp(&machine, before, sizeof machine))
        return 1;
    /* On an unavailable backend a non-owned handle must not be freed or
     * dereferenced. The sentinel is aligned local storage, never a mapping. */
    max_align_t sentinel = {0};
    SkrNativeCode *nonowner = (SkrNativeCode *)(void *)&sentinel;
    prepared = nonowner;
    memset(&result, 0xa5, sizeof result);
    if (skr_native_code_prepare_machine(fixture, sizeof fixture, &prepared, &result) !=
            SKR_NATIVE_CODE_INVALID_ARGUMENT || prepared != nonowner ||
        !clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT))
        return 1;
    memset(&result, 0xa5, sizeof result);
    if (skr_native_code_release(nonowner, &result) != SKR_NATIVE_CODE_UNAVAILABLE ||
        !clean_result(&result, SKR_NATIVE_CODE_UNAVAILABLE))
        return 1;
    memset(&result, 0xa5, sizeof result);
    if (skr_native_code_release(NULL, &result) != SKR_NATIVE_CODE_OK ||
        !clean_result(&result, SKR_NATIVE_CODE_OK))
        return 1;
    prepared = NULL;
    if (skr_native_code_prepare_machine(fixture, sizeof fixture, &prepared, NULL) !=
            SKR_NATIVE_CODE_UNAVAILABLE || prepared ||
        skr_native_code_execute_machine(fixture, sizeof fixture, &machine, NULL) !=
            SKR_NATIVE_CODE_UNAVAILABLE || memcmp(&machine, before, sizeof machine) ||
        skr_native_code_release(NULL, NULL) != SKR_NATIVE_CODE_OK)
        return 1;
    puts("Unhosted native adapter: no heap dependency and no execution");
    return 0;
}
