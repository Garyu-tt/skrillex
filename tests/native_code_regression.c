// SPDX-License-Identifier: GPL-3.0-or-later
#include "skrillex/aarch64_emit.h"
#include "skrillex/native_code.h"
#include "skrillex/x86_lift.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void invalid_argument_fixture(void) {
    static const uint8_t ret[] = {0xc0, 0x03, 0x5f, 0xd6};
    UsirMachine machine;
    memset(&machine, 0x5a, sizeof machine);
    UsirMachine original = machine;
    SkrNativeCodeResult result;
    assert(skr_native_code_execute_machine(NULL, sizeof ret, &machine,
                                            &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(!result.executed && memcmp(&machine, &original, sizeof machine) == 0);
    assert(skr_native_code_execute_machine(ret, 0, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_execute_machine(ret, 3, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_execute_machine(ret, sizeof ret, NULL, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_execute_machine(
               ret, (size_t)SKR_NATIVE_CODE_MAX_SIZE + 4, &machine,
               &result) == SKR_NATIVE_CODE_SIZE_LIMIT);
    assert(!result.executed && memcmp(&machine, &original, sizeof machine) == 0);

    SkrNativeCode *prepared = NULL;
    assert(skr_native_code_prepare_machine(ret, sizeof ret, NULL, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_prepare_machine(NULL, sizeof ret, &prepared, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_prepare_machine(ret, 0, &prepared, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_prepare_machine(ret, 3, &prepared, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_prepare_machine(
               ret, (size_t)SKR_NATIVE_CODE_MAX_SIZE + 4, &prepared, &result) ==
           SKR_NATIVE_CODE_SIZE_LIMIT);
    assert(!prepared && !result.executed && !result.allocation_size);
    assert(skr_native_code_execute_prepared_machine(NULL, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(!result.executed && memcmp(&machine, &original, sizeof machine) == 0);
    assert(skr_native_code_release(NULL, NULL) == SKR_NATIVE_CODE_OK);

    assert(strcmp(skr_native_code_status_name(SKR_NATIVE_CODE_OK), "ok") == 0);
    assert(strcmp(skr_native_code_capability_name(
                      SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE),
                  "unavailable") == 0);
}

static void lifted_machine_fixture(void) {
    static const uint8_t x86[] = {
        0xb8, 0x78, 0x56, 0x34, 0x12, /* mov eax,12345678h */
        0x89, 0xc1                    /* mov ecx,eax */
    };
    UsirProgram program;
    SkrX86LiftResult lift;
    usir_program_init(&program);
    assert(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00400000),
                              &program, &lift) == USIR_STATUS_OK);
    SkrAarch64EmitResult emit;
    assert(skr_aarch64_emit_machine(&program, NULL, 0, &emit) ==
           SKR_AARCH64_EMIT_OK);
    assert(emit.code_size > 0 && emit.code_size <= SKR_NATIVE_CODE_MAX_SIZE);
    uint8_t *code = malloc(emit.code_size);
    assert(code);
    assert(skr_aarch64_emit_machine(&program, code, emit.code_size, &emit) ==
           SKR_AARCH64_EMIT_OK);

    UsirMachine initial;
    memset(&initial, 0, sizeof initial);
    initial.registers[0] = UINT64_C(0xaaaaaaaa);
    initial.registers[1] = UINT64_C(0xbbbbbbbb);
    initial.next_pc = UINT64_C(0xdeadbeef);
    initial.exception = 99;
    initial.exited = 1;
    UsirMachine reference = initial;
    assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
    UsirMachine native = initial;
    SkrNativeCodeResult result;
    SkrNativeCodeCapability capability = skr_native_code_capability();
    SkrNativeCodeStatus status = skr_native_code_execute_machine(
        code, emit.code_size, &native, &result);
    if (capability == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        assert(status == SKR_NATIVE_CODE_UNAVAILABLE);
        assert(!result.executed);
        assert(memcmp(&native, &initial, sizeof native) == 0);
    } else if (status == SKR_NATIVE_CODE_UNAVAILABLE) {
        /* A Switch loader may not grant JIT syscalls/code memory. */
        assert(capability == SKR_NATIVE_CODE_CAPABILITY_SWITCH_LIBNX_JIT);
        assert(!result.executed && result.platform_error != 0);
        assert(memcmp(&native, &initial, sizeof native) == 0);
    } else {
        assert(status == SKR_NATIVE_CODE_OK);
        assert(result.executed && result.machine_status == USIR_STATUS_OK);
        assert(memcmp(&native, &reference, sizeof native) == 0);
    }

    SkrNativeCode *prepared = NULL;
    assert(skr_native_code_prepare_machine(code, emit.code_size, &prepared, &result) == status);
    assert(!result.executed);
    if (status == SKR_NATIVE_CODE_OK) {
        assert(prepared && result.allocation_size >= emit.code_size);
        const size_t allocation_size = result.allocation_size;
        const SkrNativeCode *const owner = prepared;
        assert(skr_native_code_prepare_machine(code, emit.code_size, &prepared, &result) ==
               SKR_NATIVE_CODE_INVALID_ARGUMENT);
        assert(prepared == owner && !result.executed);
        assert(skr_native_code_execute_prepared_machine(prepared, NULL, &result) ==
               SKR_NATIVE_CODE_INVALID_ARGUMENT);
        assert(!result.executed);

        memset(code, 0, emit.code_size);
        free(code);
        code = NULL;
        for (unsigned i = 0; i < 2; ++i) {
            native = initial;
            native.registers[2] = i + 1;
            reference = native;
            assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            assert(skr_native_code_execute_prepared_machine(prepared, &native, &result) ==
                   SKR_NATIVE_CODE_OK);
            assert(result.executed && result.machine_status == USIR_STATUS_OK);
            assert(result.allocation_size == allocation_size);
            assert(memcmp(&native, &reference, sizeof native) == 0);
        }
        assert(skr_native_code_release(prepared, &result) == SKR_NATIVE_CODE_OK);
        assert(!result.executed && result.allocation_size == allocation_size);
    } else {
        assert(!prepared);
    }

    free(code);
    usir_program_free(&program);
}

static void invalid_return_fixture(void) {
    /* AArch64: mutate candidate register 0, return invalid status, ret. */
    static const uint8_t invalid_return[] = {
        0x41, 0x05, 0x80, 0x52, /* mov w1,#42 */
        0x01, 0x00, 0x00, 0xf9, /* str x1,[x0] */
        0xe0, 0xff, 0x9f, 0x52, /* mov w0,#0xffff */
        0xc0, 0x03, 0x5f, 0xd6  /* ret */
    };
    if (skr_native_code_capability() ==
        SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        return;
    UsirMachine machine;
    memset(&machine, 0x3c, sizeof machine);
    UsirMachine original = machine;
    SkrNativeCodeResult result;
    SkrNativeCodeStatus status = skr_native_code_execute_machine(
        invalid_return, sizeof invalid_return, &machine, &result);
    if (status == SKR_NATIVE_CODE_UNAVAILABLE) {
        assert(!result.executed);
        assert(memcmp(&machine, &original, sizeof machine) == 0);
        return;
    }
    assert(status == SKR_NATIVE_CODE_INVALID_RETURN);
    assert(result.executed);
    assert(memcmp(&machine, &original, sizeof machine) == 0);

    SkrNativeCode *prepared = NULL;
    assert(skr_native_code_prepare_machine(invalid_return, sizeof invalid_return,
                                           &prepared, NULL) == SKR_NATIVE_CODE_OK);
    assert(skr_native_code_execute_prepared_machine(prepared, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_RETURN);
    assert(result.executed && memcmp(&machine, &original, sizeof machine) == 0);
    assert(skr_native_code_release(prepared, NULL) == SKR_NATIVE_CODE_OK);
}

static void assert_fresh_native_result(const SkrNativeCodeResult *result,
                                       SkrNativeCodeStatus expected) {
    assert(result->status == expected);
    assert(result->capability == skr_native_code_capability());
    assert(result->machine_status == USIR_STATUS_INVALID_PROGRAM);
    assert(result->platform_error == 0);
    assert(result->allocation_size == 0);
    assert(result->executed == 0);
}

static void result_reset_fixture(void) {
    static const uint8_t ret[] = {0xc0, 0x03, 0x5f, 0xd6};
    UsirMachine machine;
    memset(&machine, 0x5a, sizeof machine);
    const UsirMachine original = machine;
    SkrNativeCodeResult result;
    SkrNativeCode *prepared = NULL;
    const struct {
        const uint8_t *code;
        size_t size;
        SkrNativeCodeStatus expected;
    } cases[] = {
        {NULL, sizeof ret, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {ret, 0, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {ret, 3, SKR_NATIVE_CODE_INVALID_ARGUMENT},
        {ret, (size_t)SKR_NATIVE_CODE_MAX_SIZE + 4, SKR_NATIVE_CODE_SIZE_LIMIT}
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        memset(&result, 0xa5, sizeof result);
        assert(skr_native_code_execute_machine(cases[i].code, cases[i].size,
                    &machine, &result) == cases[i].expected);
        assert_fresh_native_result(&result, cases[i].expected);
        assert(skr_native_code_execute_machine(cases[i].code, cases[i].size,
                    &machine, NULL) == cases[i].expected);
        memset(&result, 0xa5, sizeof result);
        assert(skr_native_code_prepare_machine(cases[i].code, cases[i].size,
                    &prepared, &result) == cases[i].expected);
        assert_fresh_native_result(&result, cases[i].expected);
        assert(!prepared);
        assert(skr_native_code_prepare_machine(cases[i].code, cases[i].size,
                    &prepared, NULL) == cases[i].expected);
        assert(!prepared && memcmp(&machine, &original, sizeof machine) == 0);
    }
    memset(&result, 0xa5, sizeof result);
    assert(skr_native_code_execute_prepared_machine(NULL, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert_fresh_native_result(&result, SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(skr_native_code_execute_prepared_machine(NULL, &machine, NULL) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    memset(&result, 0xa5, sizeof result);
    assert(skr_native_code_release(NULL, &result) == SKR_NATIVE_CODE_OK);
    assert_fresh_native_result(&result, SKR_NATIVE_CODE_OK);
    assert(memcmp(&machine, &original, sizeof machine) == 0);
    if (skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        memset(&result, 0xa5, sizeof result);
        assert(skr_native_code_execute_machine(ret, sizeof ret, &machine, &result) ==
               SKR_NATIVE_CODE_UNAVAILABLE);
        assert_fresh_native_result(&result, SKR_NATIVE_CODE_UNAVAILABLE);
        memset(&result, 0xa5, sizeof result);
        assert(skr_native_code_prepare_machine(ret, sizeof ret, &prepared, &result) ==
               SKR_NATIVE_CODE_UNAVAILABLE);
        assert_fresh_native_result(&result, SKR_NATIVE_CODE_UNAVAILABLE);
        assert(!prepared && memcmp(&machine, &original, sizeof machine) == 0);
    }
}

int main(void) {
    result_reset_fixture();
    invalid_argument_fixture();
    lifted_machine_fixture();
    invalid_return_fixture();
    puts("native AArch64 execution boundary fixtures: PASS");
    puts("AArch64 prepared native code reuse and ownership: PASS");
    return 0;
}
