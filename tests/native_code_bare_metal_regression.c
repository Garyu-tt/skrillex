// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static _Alignas(4) uint8_t arena[64];
static const uint8_t *synced_code;
static size_t synced_size;

static void record_sync(const uint8_t *code, size_t code_size) {
    synced_code = code;
    synced_size = code_size;
}

#define SKR_NATIVE_CODE_BARE_METAL 1
#define SKR_NATIVE_CODE_BARE_METAL_TEST 1
#define SKR_NATIVE_CODE_BARE_METAL_BASE ((uintptr_t)arena)
#define SKR_NATIVE_CODE_BARE_METAL_BYTES (sizeof arena)
#define SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC(code, code_size) \
    record_sync((code), (code_size))
#include "../source/native_code.c"

static void assert_clean_result(const SkrNativeCodeResult *result,
                                SkrNativeCodeStatus expected) {
    assert(result->status == expected);
    assert(result->capability == SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE);
    assert(result->machine_status == USIR_STATUS_INVALID_PROGRAM);
    assert(!result->executed && !result->allocation_size && !result->platform_error);
    assert(!synced_code && !synced_size);
}

int main(void) {
    assert(skr_native_code_capability() ==
           SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE);
    assert(!strcmp(skr_native_code_capability_name(
                       SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE),
                   "bare_metal_aarch64_in_place"));

    assert(!bare_metal_span_valid(arena, 0));
    assert(bare_metal_span_valid(arena, sizeof arena));
    assert(bare_metal_span_valid(arena + 60, 4));
    assert(!bare_metal_span_valid(arena + 1, 4));
    assert(!bare_metal_span_valid(arena + 64, 4));
    assert(!bare_metal_span_valid(arena + 60, 8));

    SkrNativeCodeResult result;
    reset_result(&result);
    SkrNativeCode prepared = {0};
    assert(open_code(arena + 4, 8, &prepared, &result) ==
           SKR_NATIVE_CODE_OK);
    assert(prepared.executable == arena + 4);
    assert(prepared.allocation_size == 8);
    assert(result.allocation_size == 8);
    assert(synced_code == arena + 4);
    assert(synced_size == 8);
    assert(close_code(&prepared, &result) == SKR_NATIVE_CODE_OK);

    uint8_t outside[4] = {0};
    UsirMachine machine = {0};
    assert(skr_native_code_execute_machine(
               outside, sizeof outside, &machine, &result) ==
           SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(!result.executed);

    /* Public refusals must precede cache sync and preserve the machine. */
    const struct {
        const uint8_t *code;
        size_t size;
        int null_machine;
        SkrNativeCodeStatus expected;
    } refusals[] = {
        {NULL, 4, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 0, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 1, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 6, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 4, 1, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, SKR_NATIVE_CODE_MAX_SIZE + 4u, 0, SKR_NATIVE_CODE_SIZE_LIMIT},
        {arena + 1, 4, 0, SKR_NATIVE_CODE_PROTECTION_FAILED},
        {arena + 64, 4, 0, SKR_NATIVE_CODE_PROTECTION_FAILED},
        {arena + 60, 8, 0, SKR_NATIVE_CODE_PROTECTION_FAILED},
        {arena, sizeof arena + 4, 0, SKR_NATIVE_CODE_PROTECTION_FAILED},
    };
    machine.registers[0] = 0x1234;
    machine.next_pc = 0x5678;
    unsigned char snapshot[sizeof machine];
    memcpy(snapshot, &machine, sizeof snapshot);
    for (size_t i = 0; i < sizeof refusals / sizeof refusals[0]; ++i) {
        synced_code = NULL;
        synced_size = 0;
        memset(&result, 0xff, sizeof result);
        assert(skr_native_code_execute_machine(
                   refusals[i].code, refusals[i].size,
                   refusals[i].null_machine ? NULL : &machine, &result) ==
               refusals[i].expected);
        assert(result.status == refusals[i].expected);
        assert(result.capability == SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE);
        assert(result.machine_status == USIR_STATUS_INVALID_PROGRAM);
        assert(!result.executed && !result.allocation_size && !result.platform_error);
        assert(!synced_code && !synced_size);
        assert(!memcmp(snapshot, &machine, sizeof snapshot));
    }
    assert(skr_native_code_execute_machine(arena + 60, 8, &machine, NULL) ==
           SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(!synced_code && !synced_size);
    assert(!memcmp(snapshot, &machine, sizeof snapshot));

    /* Ownership is unavailable on bare metal; no API may consume the slot
       or synchronize/execute bytes while refusing an owned operation. */
    const struct {
        const uint8_t *code;
        size_t size;
        SkrNativeCodeStatus expected;
    } prepare_cases[] = {
        {NULL, 4, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 6, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, SKR_NATIVE_CODE_MAX_SIZE + 4u, SKR_NATIVE_CODE_SIZE_LIMIT},
        {arena, 4, SKR_NATIVE_CODE_UNAVAILABLE},
    };
    SkrNativeCode *owned = NULL;
    for (size_t i = 0; i < sizeof prepare_cases / sizeof prepare_cases[0]; ++i) {
        memset(&result, 0xff, sizeof result);
        assert(skr_native_code_prepare_machine(prepare_cases[i].code,
                   prepare_cases[i].size, &owned, &result) == prepare_cases[i].expected);
        assert(!owned);
        assert_clean_result(&result, prepare_cases[i].expected);
    }
    owned = &prepared;
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_prepare_machine(arena, 4, &owned, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(owned == &prepared);
    assert_clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT);
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_prepare_machine(arena, 4, NULL, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert_clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT);
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_execute_prepared_machine(NULL, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert_clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(!memcmp(snapshot, &machine, sizeof snapshot));
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_execute_prepared_machine(&prepared, NULL, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert_clean_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT);
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_release(NULL, &result) == SKR_NATIVE_CODE_OK);
    assert_clean_result(&result, SKR_NATIVE_CODE_OK);
    unsigned char prepared_snapshot[sizeof prepared];
    memcpy(prepared_snapshot, &prepared, sizeof prepared_snapshot);
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_release(&prepared, &result) == SKR_NATIVE_CODE_UNAVAILABLE);
    assert_clean_result(&result, SKR_NATIVE_CODE_UNAVAILABLE);
    assert(!memcmp(prepared_snapshot, &prepared, sizeof prepared_snapshot));
    return 0;
}
