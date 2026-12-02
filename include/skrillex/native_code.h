// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SKRILLEX_NATIVE_CODE_H
#define SKRILLEX_NATIVE_CODE_H

#include "skrillex/usir.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A defensive ceiling for a single trusted emitter result. */
#define SKR_NATIVE_CODE_MAX_SIZE (1024u * 1024u)

typedef enum SkrNativeCodeCapability {
    SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE = 0,
    SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT,
    SKR_NATIVE_CODE_CAPABILITY_SWITCH_LIBNX_JIT
} SkrNativeCodeCapability;

typedef enum SkrNativeCodeStatus {
    SKR_NATIVE_CODE_OK = 0,
    SKR_NATIVE_CODE_INVALID_ARGUMENT,
    SKR_NATIVE_CODE_UNAVAILABLE,
    SKR_NATIVE_CODE_SIZE_LIMIT,
    SKR_NATIVE_CODE_ALLOCATION_FAILED,
    SKR_NATIVE_CODE_PROTECTION_FAILED,
    SKR_NATIVE_CODE_PLATFORM_ERROR,
    SKR_NATIVE_CODE_INVALID_RETURN,
    SKR_NATIVE_CODE_CLEANUP_FAILED
} SkrNativeCodeStatus;

typedef struct SkrNativeCodeResult {
    SkrNativeCodeStatus status;
    SkrNativeCodeCapability capability;
    UsirStatus machine_status;
    uint64_t platform_error;
    size_t allocation_size;
    unsigned executed;
} SkrNativeCodeResult;

/*
 * Reports the execution mechanism compiled for this process.  A Switch build
 * may still receive SKR_NATIVE_CODE_UNAVAILABLE from execute when Horizon or
 * the loader does not grant the JIT facilities required by libnx.
 */
SkrNativeCodeCapability skr_native_code_capability(void);

/*
 * Execute trusted AArch64 bytes produced by Skrillex's verified emitter as:
 *
 *     UsirStatus generated(UsirMachine *machine)
 *
 * The input must be non-empty, instruction-aligned, and no larger than
 * SKR_NATIVE_CODE_MAX_SIZE.  This is not a sandbox for arbitrary native code.
 *
 * Linux uses an RW mapping followed by an RX mprotect transition; it never
 * requests RWX.  Switch uses libnx's documented Jit API and its distinct RW
 * and RX aliases.  Unsupported platforms return UNAVAILABLE without invoking
 * the bytes.  `executed` distinguishes pre-invocation failures from cleanup
 * failures after one invocation, so callers must never retry blindly.
 *
 * The UsirMachine structure is passed through a private copy and committed
 * only after a valid UsirStatus return.  Memory referenced by machine->memory
 * is intentionally shared and is not transactionally rolled back.
 */
SkrNativeCodeStatus skr_native_code_execute_machine(
    const uint8_t *code,
    size_t code_size,
    UsirMachine *machine,
    SkrNativeCodeResult *result);

const char *skr_native_code_status_name(SkrNativeCodeStatus status);
const char *skr_native_code_capability_name(SkrNativeCodeCapability capability);

#ifdef __cplusplus
}
#endif

#endif
