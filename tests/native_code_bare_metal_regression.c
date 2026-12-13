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

static void assert_owned_result(const SkrNativeCodeResult *result, SkrNativeCodeStatus expected) {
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

    /* Exhaustively check the bounded arena, including non-aligned spans.
       This is the internal span predicate; public instruction-size checks
       are covered separately. No bytes are read or executed. */
    for (size_t offset = 0; offset <= sizeof arena; ++offset) {
        for (size_t length = 0; length <= sizeof arena + 1; ++length) {
            const int expected = offset % 4 == 0 && length != 0 &&
                                 offset + length <= sizeof arena;
            assert(!!bare_metal_span_valid(arena + offset, length) == expected);
        }
        assert(!bare_metal_span_valid(arena + offset, SIZE_MAX));
    }
    assert(!bare_metal_span_valid(NULL, 4));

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

    /* No owning mapping exists on bare metal, even for valid arena bytes. */
    SkrNativeCode sentinel = {.executable = arena, .allocation_size = 4};
    unsigned char owned_snapshot[sizeof sentinel];
    memcpy(owned_snapshot, &sentinel, sizeof owned_snapshot);
    const struct {
        const uint8_t *code;
        size_t size;
        int slot_kind; /* 0: empty, 1: occupied, 2: no slot */
        SkrNativeCodeStatus expected;
    } owned_refusals[] = {
        {arena, 4, 0, SKR_NATIVE_CODE_UNAVAILABLE},
        {arena + 60, 4, 0, SKR_NATIVE_CODE_UNAVAILABLE},
        {NULL, 4, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 0, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 6, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, SKR_NATIVE_CODE_MAX_SIZE + 4u, 0, SKR_NATIVE_CODE_SIZE_LIMIT},
        {arena, 4, 1, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {NULL, 4, 1, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {arena, 4, 2, SKR_NATIVE_CODE_INVALID_ARGUMENT},
    };
    for (size_t i = 0; i < sizeof owned_refusals / sizeof owned_refusals[0]; ++i) {
        SkrNativeCode *owned = owned_refusals[i].slot_kind == 1 ? &sentinel : NULL;
        SkrNativeCode *before = owned;
        memset(&result, 0xff, sizeof result);
        assert(skr_native_code_prepare_machine(
                   owned_refusals[i].code, owned_refusals[i].size,
                   owned_refusals[i].slot_kind == 2 ? NULL : &owned, &result) ==
               owned_refusals[i].expected);
        assert_owned_result(&result, owned_refusals[i].expected);
        assert(owned == before);
        assert(!memcmp(owned_snapshot, &sentinel, sizeof sentinel));
    }
    SkrNativeCode *owned = NULL;
    assert(skr_native_code_prepare_machine(arena, 4, &owned, NULL) ==
           SKR_NATIVE_CODE_UNAVAILABLE);
    assert(!owned && !synced_code && !synced_size);
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_release(NULL, &result) == SKR_NATIVE_CODE_OK);
    assert_owned_result(&result, SKR_NATIVE_CODE_OK);
    memset(&result, 0xff, sizeof result);
    assert(skr_native_code_release(&sentinel, &result) == SKR_NATIVE_CODE_UNAVAILABLE);
    assert_owned_result(&result, SKR_NATIVE_CODE_UNAVAILABLE);
    assert(skr_native_code_release(&sentinel, NULL) == SKR_NATIVE_CODE_UNAVAILABLE);
    assert(skr_native_code_release(NULL, NULL) == SKR_NATIVE_CODE_OK);
    assert(!memcmp(owned_snapshot, &sentinel, sizeof sentinel));
    assert(!synced_code && !synced_size);
    /* Invalid prepared execution must not invoke code or alter either object. */
    for (unsigned mask = 0; mask < 3; ++mask) {
        const SkrNativeCode *handle = mask & 1u ? &sentinel : NULL;
        UsirMachine *target = mask & 2u ? &machine : NULL;
        memset(&result, 0xff, sizeof result);
        assert(skr_native_code_execute_prepared_machine(handle, target, &result) ==
               SKR_NATIVE_CODE_INVALID_ARGUMENT);
        assert_owned_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT);
        assert(skr_native_code_execute_prepared_machine(handle, target, NULL) ==
               SKR_NATIVE_CODE_INVALID_ARGUMENT);
        assert(!memcmp(snapshot, &machine, sizeof snapshot));
        assert(!memcmp(owned_snapshot, &sentinel, sizeof sentinel));
        assert(!synced_code && !synced_size);
    }
    return 0;
}
