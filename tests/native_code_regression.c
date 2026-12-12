// SPDX-License-Identifier: GPL-3.0-or-later
#include "skrillex/aarch64_emit.h"
#include "skrillex/native_code.h"
#include "skrillex/x86_lift.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The fixture must evaluate checks even when the build defines NDEBUG. */
#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
        abort(); \
    } \
} while (0)

static void invalid_argument_fixture(void) {
    static const uint8_t ret[] = {0xc0, 0x03, 0x5f, 0xd6};
    UsirMachine machine;
    memset(&machine, 0x5a, sizeof machine);
    UsirMachine original = machine;
    SkrNativeCodeResult result;
    CHECK(skr_native_code_execute_machine(NULL, sizeof ret, &machine,
                                            &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(!result.executed && memcmp(&machine, &original, sizeof machine) == 0);
    CHECK(skr_native_code_execute_machine(ret, 0, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_execute_machine(ret, 3, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_execute_machine(ret, sizeof ret, NULL, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_execute_machine(
               ret, (size_t)SKR_NATIVE_CODE_MAX_SIZE + 4, &machine,
               &result) == SKR_NATIVE_CODE_SIZE_LIMIT);
    CHECK(!result.executed && memcmp(&machine, &original, sizeof machine) == 0);

    SkrNativeCode *prepared = NULL;
    CHECK(skr_native_code_prepare_machine(ret, sizeof ret, NULL, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_prepare_machine(NULL, sizeof ret, &prepared, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_prepare_machine(ret, 0, &prepared, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_prepare_machine(ret, 3, &prepared, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(skr_native_code_prepare_machine(
               ret, (size_t)SKR_NATIVE_CODE_MAX_SIZE + 4, &prepared, &result) ==
           SKR_NATIVE_CODE_SIZE_LIMIT);
    CHECK(!prepared && !result.executed && !result.allocation_size);
    CHECK(skr_native_code_execute_prepared_machine(NULL, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_ARGUMENT);
    CHECK(!result.executed && memcmp(&machine, &original, sizeof machine) == 0);
    CHECK(skr_native_code_release(NULL, NULL) == SKR_NATIVE_CODE_OK);

    CHECK(strcmp(skr_native_code_status_name(SKR_NATIVE_CODE_OK), "ok") == 0);
    CHECK(strcmp(skr_native_code_capability_name(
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
    CHECK(skr_x86_lift_block(x86, sizeof x86, UINT32_C(0x00400000),
                              &program, &lift) == USIR_STATUS_OK);
    SkrAarch64EmitResult emit;
    CHECK(skr_aarch64_emit_machine(&program, NULL, 0, &emit) ==
           SKR_AARCH64_EMIT_OK);
    CHECK(emit.code_size > 0 && emit.code_size <= SKR_NATIVE_CODE_MAX_SIZE);
    uint8_t *code = malloc(emit.code_size);
    CHECK(code);
    CHECK(skr_aarch64_emit_machine(&program, code, emit.code_size, &emit) ==
           SKR_AARCH64_EMIT_OK);

    UsirMachine initial;
    memset(&initial, 0, sizeof initial);
    initial.registers[0] = UINT64_C(0xaaaaaaaa);
    initial.registers[1] = UINT64_C(0xbbbbbbbb);
    initial.next_pc = UINT64_C(0xdeadbeef);
    initial.exception = 99;
    initial.exited = 1;
    UsirMachine reference = initial;
    CHECK(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
    UsirMachine native = initial;
    SkrNativeCodeResult result;
    SkrNativeCodeCapability capability = skr_native_code_capability();
    SkrNativeCodeStatus status = skr_native_code_execute_machine(
        code, emit.code_size, &native, &result);
    if (capability == SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        CHECK(status == SKR_NATIVE_CODE_UNAVAILABLE);
        CHECK(!result.executed);
        CHECK(memcmp(&native, &initial, sizeof native) == 0);
    } else if (status == SKR_NATIVE_CODE_UNAVAILABLE) {
        /* A Switch loader may not grant JIT syscalls/code memory. */
        CHECK(capability == SKR_NATIVE_CODE_CAPABILITY_SWITCH_LIBNX_JIT);
        CHECK(!result.executed && result.platform_error != 0);
        CHECK(memcmp(&native, &initial, sizeof native) == 0);
    } else {
        CHECK(status == SKR_NATIVE_CODE_OK);
        CHECK(result.executed && result.machine_status == USIR_STATUS_OK);
        CHECK(memcmp(&native, &reference, sizeof native) == 0);
    }

    SkrNativeCode *prepared = NULL;
    CHECK(skr_native_code_prepare_machine(code, emit.code_size, &prepared, &result) == status);
    CHECK(!result.executed);
    if (status == SKR_NATIVE_CODE_OK) {
        CHECK(prepared && result.allocation_size >= emit.code_size);
        const size_t allocation_size = result.allocation_size;
        const SkrNativeCode *const owner = prepared;
        CHECK(skr_native_code_prepare_machine(code, emit.code_size, &prepared, &result) ==
               SKR_NATIVE_CODE_INVALID_ARGUMENT);
        CHECK(prepared == owner && !result.executed);
        CHECK(skr_native_code_execute_prepared_machine(prepared, NULL, &result) ==
               SKR_NATIVE_CODE_INVALID_ARGUMENT);
        CHECK(!result.executed);

        memset(code, 0, emit.code_size);
        free(code);
        code = NULL;
        for (unsigned i = 0; i < 2; ++i) {
            native = initial;
            native.registers[2] = i + 1;
            reference = native;
            CHECK(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
            CHECK(skr_native_code_execute_prepared_machine(prepared, &native, &result) ==
                   SKR_NATIVE_CODE_OK);
            CHECK(result.executed && result.machine_status == USIR_STATUS_OK);
            CHECK(result.allocation_size == allocation_size);
            CHECK(memcmp(&native, &reference, sizeof native) == 0);
        }
        CHECK(skr_native_code_release(prepared, &result) == SKR_NATIVE_CODE_OK);
        CHECK(!result.executed && result.allocation_size == allocation_size);
    } else {
        CHECK(!prepared);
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
        CHECK(!result.executed);
        CHECK(memcmp(&machine, &original, sizeof machine) == 0);
        return;
    }
    CHECK(status == SKR_NATIVE_CODE_INVALID_RETURN);
    CHECK(result.executed);
    CHECK(memcmp(&machine, &original, sizeof machine) == 0);

    SkrNativeCode *prepared = NULL;
    CHECK(skr_native_code_prepare_machine(invalid_return, sizeof invalid_return,
                                           &prepared, NULL) == SKR_NATIVE_CODE_OK);
    CHECK(skr_native_code_execute_prepared_machine(prepared, &machine, &result) ==
           SKR_NATIVE_CODE_INVALID_RETURN);
    CHECK(result.executed && memcmp(&machine, &original, sizeof machine) == 0);
    CHECK(skr_native_code_release(prepared, NULL) == SKR_NATIVE_CODE_OK);
}

int main(void) {
    invalid_argument_fixture();
    lifted_machine_fixture();
    invalid_return_fixture();
    puts("native AArch64 execution boundary fixtures: PASS");
    puts("AArch64 prepared native code reuse and ownership: PASS");
    return 0;
}
