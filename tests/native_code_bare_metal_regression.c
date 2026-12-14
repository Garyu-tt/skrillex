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

/* Only a compiled C callback is called; no generated arena bytes execute. */
static UsirStatus callback_status;
static UsirMachine *callback_original;
static unsigned callback_calls;
static UsirStatus mutate_candidate(UsirMachine *candidate) {
    assert(candidate != callback_original);
    ++callback_calls;
    candidate->registers[0] = 0xabcdef;
    candidate->next_pc = 0x123456;
    candidate->flags = 0x55;
    candidate->defined_flags = 0x77;
    candidate->exception = 3;
    candidate->exited = 1;
    candidate->memory[0] = 0x42;
    return callback_status;
}

static void test_invocation_status_commit(void) {
    SkrNativeMachineFunction callback = mutate_candidate;
    SkrNativeCode handle = {.allocation_size = 4};
    _Static_assert(sizeof callback == sizeof handle.executable,
                   "function and object pointers must have equal size");
    memcpy(&handle.executable, &callback, sizeof callback);
    unsigned char handle_before[sizeof handle];
    memcpy(handle_before, &handle, sizeof handle);
    const UsirStatus statuses[] = {
        USIR_STATUS_OK, USIR_STATUS_OUT_OF_MEMORY, USIR_STATUS_INVALID_PROGRAM,
        USIR_STATUS_UNSUPPORTED, USIR_STATUS_MEMORY_FAULT,
        USIR_STATUS_UNDEFINED_VALUE, USIR_STATUS_NO_TERMINATOR,
        (UsirStatus)(USIR_STATUS_NO_TERMINATOR + 1), (UsirStatus)-1
    };
    /* Internal helper, public wrapper with stale diagnostics, and NULL result. */
    for (unsigned mode = 0; mode < 3; ++mode) {
        for (size_t i = 0; i < sizeof statuses / sizeof statuses[0]; ++i) {
            uint8_t memory[] = {0x11, 0x22};
            UsirMachine machine = {.memory = memory, .memory_size = sizeof memory,
                                   .memory_base = 0x1000, .next_pc = 0x8000};
            machine.registers[1] = 0x9876;
            unsigned char before[sizeof machine];
            memcpy(before, &machine, sizeof machine);
            callback_status = statuses[i];
            callback_original = &machine;
            callback_calls = 0;
            SkrNativeCodeResult result;
            memset(&result, 0xff, sizeof result);
            if (!mode) reset_result(&result);
            const int valid = i < 7;
            const SkrNativeCodeStatus expected = valid ? SKR_NATIVE_CODE_OK : SKR_NATIVE_CODE_INVALID_RETURN;
            synced_code = NULL;
            synced_size = 0;
            const SkrNativeCodeStatus actual = !mode ? invoke_code(&handle, &machine, &result) :
                skr_native_code_execute_prepared_machine(&handle, &machine, mode == 1 ? &result : NULL);
            assert(actual == expected);
            assert(callback_calls == 1);
            if (mode != 2) {
                assert(result.status == expected && result.executed == 1);
                assert(result.machine_status == statuses[i] && result.allocation_size == 4);
                assert(result.capability == SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE);
                assert(!result.platform_error);
            }
            assert(!memcmp(handle_before, &handle, sizeof handle));
            assert(!synced_code && !synced_size);
            if (valid) {
                assert(machine.registers[0] == 0xabcdef && machine.next_pc == 0x123456);
                assert(machine.flags == 0x55 && machine.defined_flags == 0x77);
                assert(machine.exception == 3 && machine.exited == 1);
                assert(machine.registers[1] == 0x9876 && machine.memory == memory);
                assert(machine.memory_size == sizeof memory && machine.memory_base == 0x1000);
            } else {
                assert(!memcmp(before, &machine, sizeof machine));
            }
            /* Referenced guest memory is explicitly shared, even on invalid return. */
            assert(memory[0] == 0x42 && memory[1] == 0x22);
        }
    }
    callback_original = NULL;
}

/* Reuse the same prepared handle and machine across a pair of calls. */
static UsirStatus advance_candidate(UsirMachine *candidate) {
    assert(candidate != callback_original);
    ++callback_calls;
    ++candidate->registers[0];
    candidate->next_pc += 4;
    ++candidate->memory[0];
    return callback_status;
}

static void test_repeated_prepared_invocation(void) {
    SkrNativeMachineFunction callback = advance_candidate;
    SkrNativeCode handle = {.allocation_size = 4};
    _Static_assert(sizeof callback == sizeof handle.executable,
                   "function and object pointers must have equal size");
    memcpy(&handle.executable, &callback, sizeof callback);
    unsigned char handle_before[sizeof handle];
    memcpy(handle_before, &handle, sizeof handle);
    const UsirStatus statuses[] = {
        USIR_STATUS_OK, USIR_STATUS_OUT_OF_MEMORY, USIR_STATUS_INVALID_PROGRAM,
        USIR_STATUS_UNSUPPORTED, USIR_STATUS_MEMORY_FAULT,
        USIR_STATUS_UNDEFINED_VALUE, USIR_STATUS_NO_TERMINATOR,
        (UsirStatus)(USIR_STATUS_NO_TERMINATOR + 1), (UsirStatus)-1
    };
    const size_t count = sizeof statuses / sizeof statuses[0];
    for (size_t first = 0; first < count; ++first) {
        for (size_t second = 0; second < count; ++second) {
            for (unsigned mode = 0; mode < 4; ++mode) {
                uint8_t memory[] = {0x11, 0x22};
                UsirMachine machine = {.memory = memory, .memory_size = sizeof memory,
                                       .next_pc = 0x8000, .memory_base = 0x1000};
                machine.registers[0] = 10;
                machine.registers[1] = 0x9876;
                callback_original = &machine;
                callback_calls = 0;
                synced_code = NULL;
                synced_size = 0;
                SkrNativeCodeResult result;
                memset(&result, 0xff, sizeof result);
                unsigned committed = 0;
                const size_t sequence[] = {first, second};
                for (unsigned step = 0; step < 2; ++step) {
                    const size_t index = sequence[step];
                    const int valid = index < 7;
                    const SkrNativeCodeStatus expected = valid ? SKR_NATIVE_CODE_OK : SKR_NATIVE_CODE_INVALID_RETURN;
                    unsigned char before[sizeof machine];
                    memcpy(before, &machine, sizeof machine);
                    callback_status = statuses[index];
                    SkrNativeCodeResult *diagnostics = mode & (1u << step) ? NULL : &result;
                    assert(skr_native_code_execute_prepared_machine(&handle, &machine, diagnostics) == expected);
                    if (valid) ++committed;
                    else assert(!memcmp(before, &machine, sizeof machine));
                    assert(callback_calls == step + 1);
                    assert(machine.registers[0] == 10u + committed);
                    assert(machine.next_pc == 0x8000u + 4u * committed);
                    assert(machine.registers[1] == 0x9876 && machine.memory == memory);
                    assert(machine.memory_size == sizeof memory && machine.memory_base == 0x1000);
                    assert(memory[0] == 0x12u + step && memory[1] == 0x22);
                    assert(!memcmp(handle_before, &handle, sizeof handle));
                    assert(!synced_code && !synced_size);
                    if (diagnostics) {
                        assert(result.status == expected && result.executed == 1);
                        assert(result.machine_status == statuses[index] && result.allocation_size == 4);
                        assert(result.capability == SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE);
                        assert(!result.platform_error);
                    }
                }
            }
        }
    }
    callback_original = NULL;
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
    test_invocation_status_commit();
    test_repeated_prepared_invocation();
    return 0;
}
