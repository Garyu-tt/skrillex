// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(__aarch64__) && defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "skrillex/native_code.h"

#include <errno.h>
#include <string.h>

#if defined(__SWITCH__)
#include <switch/kernel/jit.h>
#include <switch/result.h>
#elif defined(__aarch64__) && defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

typedef UsirStatus (*SkrNativeMachineFunction)(UsirMachine *machine);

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

#if defined(__SWITCH__) || (defined(__aarch64__) && defined(__linux__))
static int valid_machine_status(UsirStatus status) {
    return (unsigned)status <= (unsigned)USIR_STATUS_NO_TERMINATOR;
}
#endif

#if defined(__aarch64__) && defined(__linux__) && !defined(__SWITCH__)
static SkrNativeCodeStatus execute_linux(const uint8_t *code,
                                         size_t code_size,
                                         UsirMachine *machine,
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

    SkrNativeMachineFunction function;
    _Static_assert(sizeof function == sizeof mapping,
                   "function and object pointers must have equal size");
    memcpy(&function, &mapping, sizeof function);
    UsirMachine candidate = *machine;
    UsirStatus returned = function(&candidate);
    result->executed = 1;
    result->machine_status = returned;
    SkrNativeCodeStatus status = SKR_NATIVE_CODE_OK;
    if (!valid_machine_status(returned)) {
        status = SKR_NATIVE_CODE_INVALID_RETURN;
    } else {
        *machine = candidate;
    }

    if (munmap(mapping, allocation_size) != 0) {
        result->status = SKR_NATIVE_CODE_CLEANUP_FAILED;
        result->platform_error = (uint64_t)errno;
        return result->status;
    }
    result->status = status;
    return status;
}
#endif

#if defined(__SWITCH__)
static SkrNativeCodeStatus switch_create_status(Result rc) {
    if (rc == MAKERESULT(Module_Libnx, LibnxError_JitUnavailable))
        return SKR_NATIVE_CODE_UNAVAILABLE;
    if (rc == MAKERESULT(Module_Libnx, LibnxError_OutOfMemory))
        return SKR_NATIVE_CODE_ALLOCATION_FAILED;
    return SKR_NATIVE_CODE_PLATFORM_ERROR;
}

static SkrNativeCodeStatus execute_switch(const uint8_t *code,
                                          size_t code_size,
                                          UsirMachine *machine,
                                          SkrNativeCodeResult *result) {
    const size_t page_size = 0x1000;
    if (code_size > SIZE_MAX - (page_size - 1))
        return fail_result(result, SKR_NATIVE_CODE_SIZE_LIMIT, 0);
    size_t allocation_size = (code_size + page_size - 1) &
                             ~(page_size - 1);
    result->allocation_size = allocation_size;

    Jit jit;
    Result rc = jitCreate(&jit, allocation_size);
    if (R_FAILED(rc))
        return fail_result(result, switch_create_status(rc), (uint64_t)rc);
    rc = jitTransitionToWritable(&jit);
    if (R_FAILED(rc)) {
        Result close_rc = jitClose(&jit);
        (void)close_rc;
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED,
                           (uint64_t)rc);
    }
    memcpy(jitGetRwAddr(&jit), code, code_size);
    rc = jitTransitionToExecutable(&jit);
    if (R_FAILED(rc)) {
        Result close_rc = jitClose(&jit);
        (void)close_rc;
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED,
                           (uint64_t)rc);
    }

    void *executable = jitGetRxAddr(&jit);
    SkrNativeMachineFunction function;
    _Static_assert(sizeof function == sizeof executable,
                   "function and object pointers must have equal size");
    memcpy(&function, &executable, sizeof function);
    UsirMachine candidate = *machine;
    UsirStatus returned = function(&candidate);
    result->executed = 1;
    result->machine_status = returned;
    SkrNativeCodeStatus status = SKR_NATIVE_CODE_OK;
    if (!valid_machine_status(returned)) {
        status = SKR_NATIVE_CODE_INVALID_RETURN;
    } else {
        *machine = candidate;
    }

    rc = jitClose(&jit);
    if (R_FAILED(rc)) {
        result->status = SKR_NATIVE_CODE_CLEANUP_FAILED;
        result->platform_error = (uint64_t)rc;
        return result->status;
    }
    result->status = status;
    return status;
}
#endif

SkrNativeCodeStatus skr_native_code_execute_machine(
    const uint8_t *code, size_t code_size, UsirMachine *machine,
    SkrNativeCodeResult *result) {
    SkrNativeCodeResult local_result;
    if (!result) result = &local_result;
    reset_result(result);
    if (!code || !code_size || code_size % 4 || !machine)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_ARGUMENT, 0);
    if (code_size > SKR_NATIVE_CODE_MAX_SIZE)
        return fail_result(result, SKR_NATIVE_CODE_SIZE_LIMIT, 0);

#if defined(__SWITCH__)
    return execute_switch(code, code_size, machine, result);
#elif defined(__aarch64__) && defined(__linux__)
    return execute_linux(code, code_size, machine, result);
#else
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
