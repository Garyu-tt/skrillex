// SPDX-License-Identifier: GPL-2.0-or-later
#if defined(__aarch64__) && defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "skrillex/native_code.h"

#include <string.h>

#if defined(__SWITCH__) || (defined(__aarch64__) && defined(__linux__))
#define SKR_NATIVE_CODE_HOSTED 1
#include <errno.h>
#include <stdlib.h>
#else
#define SKR_NATIVE_CODE_HOSTED 0
#endif

#if defined(__SWITCH__)
#include <switch/kernel/jit.h>
#include <switch/result.h>
#elif defined(__aarch64__) && defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

typedef UsirStatus (*SkrNativeMachineFunction)(UsirMachine *machine);

struct SkrNativeCode {
    void *executable;
    size_t allocation_size;
#if defined(__SWITCH__)
    Jit jit;
#endif
};

static void reset_result(SkrNativeCodeResult *result) {
    memset(result, 0, sizeof *result);
    result->status = SKR_NATIVE_CODE_OK;
    result->capability = skr_native_code_capability();
    result->machine_status = USIR_STATUS_INVALID_PROGRAM;
}

static SkrNativeCodeStatus fail_result(SkrNativeCodeResult *result,
                                       SkrNativeCodeStatus status,
                                       uint64_t platform_error) {
    result->status = status;
    result->platform_error = platform_error;
    return status;
}

SkrNativeCodeCapability skr_native_code_capability(void) {
#if defined(__SWITCH__)
    return SKR_NATIVE_CODE_CAPABILITY_SWITCH_LIBNX_JIT;
#elif defined(__aarch64__) && defined(__linux__)
    return SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT;
#else
    return SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE;
#endif
}

#if defined(__aarch64__) && defined(__linux__) && !defined(__SWITCH__)
static SkrNativeCodeStatus open_code(const uint8_t *code, size_t code_size,
                                     SkrNativeCode *prepared,
                                     SkrNativeCodeResult *result) {
    long page_query = sysconf(_SC_PAGESIZE);
    if (page_query <= 0)
        return fail_result(result, SKR_NATIVE_CODE_PLATFORM_ERROR,
                           (uint64_t)errno);
    size_t page_size = (size_t)page_query;
    if (code_size > SIZE_MAX - (page_size - 1))
        return fail_result(result, SKR_NATIVE_CODE_SIZE_LIMIT, 0);
    size_t allocation_size = (code_size + page_size - 1) / page_size *
                             page_size;
    result->allocation_size = allocation_size;

    void *mapping = mmap(NULL, allocation_size, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED)
        return fail_result(result, SKR_NATIVE_CODE_ALLOCATION_FAILED,
                           (uint64_t)errno);
    memcpy(mapping, code, code_size);
    if (mprotect(mapping, allocation_size, PROT_READ | PROT_EXEC) != 0) {
        int saved_error = errno;
        (void)munmap(mapping, allocation_size);
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED,
                           (uint64_t)saved_error);
    }
    __builtin___clear_cache((char *)mapping, (char *)mapping + code_size);

    prepared->executable = mapping;
    prepared->allocation_size = allocation_size;
    return SKR_NATIVE_CODE_OK;
}
#elif defined(__SWITCH__)
static SkrNativeCodeStatus switch_create_status(Result rc) {
    if (rc == MAKERESULT(Module_Libnx, LibnxError_JitUnavailable))
        return SKR_NATIVE_CODE_UNAVAILABLE;
    if (rc == MAKERESULT(Module_Libnx, LibnxError_OutOfMemory))
        return SKR_NATIVE_CODE_ALLOCATION_FAILED;
    return SKR_NATIVE_CODE_PLATFORM_ERROR;
}

static SkrNativeCodeStatus open_code(const uint8_t *code, size_t code_size,
                                     SkrNativeCode *prepared,
                                     SkrNativeCodeResult *result) {
    const size_t page_size = 0x1000;
    if (code_size > SIZE_MAX - (page_size - 1))
        return fail_result(result, SKR_NATIVE_CODE_SIZE_LIMIT, 0);
    size_t allocation_size = (code_size + page_size - 1) &
                             ~(page_size - 1);
    result->allocation_size = allocation_size;

    Jit *jit = &prepared->jit;
    Result rc = jitCreate(jit, allocation_size);
    if (R_FAILED(rc))
        return fail_result(result, switch_create_status(rc), (uint64_t)rc);
    rc = jitTransitionToWritable(jit);
    if (R_FAILED(rc)) {
        (void)jitClose(jit);
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED,
                           (uint64_t)rc);
    }
    memcpy(jitGetRwAddr(jit), code, code_size);
    rc = jitTransitionToExecutable(jit);
    if (R_FAILED(rc)) {
        (void)jitClose(jit);
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED,
                           (uint64_t)rc);
    }

    prepared->executable = jitGetRxAddr(jit);
    prepared->allocation_size = allocation_size;
    return SKR_NATIVE_CODE_OK;
}
#else
static SkrNativeCodeStatus open_code(const uint8_t *code, size_t code_size,
                                     SkrNativeCode *prepared,
                                     SkrNativeCodeResult *result) {
    (void)code;
    (void)code_size;
    (void)prepared;
    return fail_result(result, SKR_NATIVE_CODE_UNAVAILABLE, 0);
}
#endif

static SkrNativeCodeStatus invoke_code(const SkrNativeCode *prepared,
                                       UsirMachine *machine,
                                       SkrNativeCodeResult *result) {
#if defined(__SWITCH__) || (defined(__aarch64__) && defined(__linux__))
    SkrNativeMachineFunction function;
    _Static_assert(sizeof function == sizeof prepared->executable,
                   "function and object pointers must have equal size");
    memcpy(&function, &prepared->executable, sizeof function);
    result->allocation_size = prepared->allocation_size;
    UsirMachine candidate = *machine;
    const UsirStatus returned = function(&candidate);
    result->executed = 1;
    result->machine_status = returned;
    if ((unsigned)returned > (unsigned)USIR_STATUS_NO_TERMINATOR)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_RETURN, 0);
    *machine = candidate;
    return SKR_NATIVE_CODE_OK;
#else
    (void)prepared;
    (void)machine;
    return fail_result(result, SKR_NATIVE_CODE_UNAVAILABLE, 0);
#endif
}

static SkrNativeCodeStatus close_code(SkrNativeCode *prepared,
                                      SkrNativeCodeResult *result) {
    result->allocation_size = prepared->allocation_size;
#if defined(__SWITCH__)
    Result rc = jitClose(&prepared->jit);
    if (R_FAILED(rc))
        return fail_result(result, SKR_NATIVE_CODE_CLEANUP_FAILED, (uint64_t)rc);
#elif defined(__aarch64__) && defined(__linux__)
    if (munmap(prepared->executable, prepared->allocation_size) != 0)
        return fail_result(result, SKR_NATIVE_CODE_CLEANUP_FAILED, (uint64_t)errno);
#endif
    return SKR_NATIVE_CODE_OK;
}

static SkrNativeCodeStatus validate_code(const uint8_t *code, size_t code_size,
                                         SkrNativeCodeResult *result) {
    if (!code || !code_size || code_size % 4)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_ARGUMENT, 0);
    if (code_size > SKR_NATIVE_CODE_MAX_SIZE)
        return fail_result(result, SKR_NATIVE_CODE_SIZE_LIMIT, 0);
    return SKR_NATIVE_CODE_OK;
}

SkrNativeCodeStatus skr_native_code_execute_machine(
    const uint8_t *code, size_t code_size, UsirMachine *machine,
    SkrNativeCodeResult *result) {
    SkrNativeCodeResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!machine)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_ARGUMENT, 0);
    SkrNativeCodeStatus status = validate_code(code, code_size, result);
    if (status != SKR_NATIVE_CODE_OK) return status;

    SkrNativeCode prepared = {0};
    status = open_code(code, code_size, &prepared, result);
    if (status != SKR_NATIVE_CODE_OK) return status;
    status = invoke_code(&prepared, machine, result);
    SkrNativeCodeStatus cleanup = close_code(&prepared, result);
    return cleanup == SKR_NATIVE_CODE_OK ? status : cleanup;
}

SkrNativeCodeStatus skr_native_code_prepare_machine(
    const uint8_t *code, size_t code_size, SkrNativeCode **prepared,
    SkrNativeCodeResult *result) {
    SkrNativeCodeResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!prepared || *prepared)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_ARGUMENT, 0);
    SkrNativeCodeStatus status = validate_code(code, code_size, result);
    if (status != SKR_NATIVE_CODE_OK) return status;
#if SKR_NATIVE_CODE_HOSTED
    SkrNativeCode *owned = malloc(sizeof *owned);
    if (!owned) return fail_result(result, SKR_NATIVE_CODE_ALLOCATION_FAILED, 0);
    status = open_code(code, code_size, owned, result);
    if (status != SKR_NATIVE_CODE_OK) {
        free(owned);
        return status;
    }
    *prepared = owned;
    return SKR_NATIVE_CODE_OK;
#else
    return fail_result(result, SKR_NATIVE_CODE_UNAVAILABLE, 0);
#endif
}

SkrNativeCodeStatus skr_native_code_execute_prepared_machine(
    const SkrNativeCode *prepared, UsirMachine *machine,
    SkrNativeCodeResult *result) {
    SkrNativeCodeResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!prepared || !machine)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_ARGUMENT, 0);
    return invoke_code(prepared, machine, result);
}

SkrNativeCodeStatus skr_native_code_release(SkrNativeCode *prepared,
                                           SkrNativeCodeResult *result) {
    SkrNativeCodeResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!prepared) return SKR_NATIVE_CODE_OK;

#if SKR_NATIVE_CODE_HOSTED
    const SkrNativeCodeStatus status = close_code(prepared, result);
    free(prepared);
    return status;
#else
    /* No owned prepared object can be created on this target. */
    return fail_result(result, SKR_NATIVE_CODE_UNAVAILABLE, 0);
#endif
}

const char *skr_native_code_status_name(SkrNativeCodeStatus status) {
    switch (status) {
    case SKR_NATIVE_CODE_OK: return "ok";
    case SKR_NATIVE_CODE_INVALID_ARGUMENT: return "invalid_argument";
    case SKR_NATIVE_CODE_UNAVAILABLE: return "unavailable";
    case SKR_NATIVE_CODE_SIZE_LIMIT: return "size_limit";
    case SKR_NATIVE_CODE_ALLOCATION_FAILED: return "allocation_failed";
    case SKR_NATIVE_CODE_PROTECTION_FAILED: return "protection_failed";
    case SKR_NATIVE_CODE_PLATFORM_ERROR: return "platform_error";
    case SKR_NATIVE_CODE_INVALID_RETURN: return "invalid_return";
    case SKR_NATIVE_CODE_CLEANUP_FAILED: return "cleanup_failed";
    default: return "unknown";
    }
}

const char *skr_native_code_capability_name(
    SkrNativeCodeCapability capability) {
    switch (capability) {
    case SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE: return "unavailable";
    case SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT:
        return "linux_aarch64_mprotect";
    case SKR_NATIVE_CODE_CAPABILITY_SWITCH_LIBNX_JIT:
        return "switch_libnx_jit";
    default: return "unknown";
    }
}
