// SPDX-License-Identifier: GPL-2.0-or-later
#if defined(__aarch64__) && defined(__linux__) && \
    !defined(SKR_NATIVE_CODE_BARE_METAL) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "skrillex/native_code.h"
#include "skrillex/aarch64_emit.h"

#include <stddef.h>
#include <string.h>

#if defined(SKR_NATIVE_CODE_BARE_METAL)
#define SKR_NATIVE_CODE_HOSTED 0
#elif defined(__SWITCH__) || (defined(__aarch64__) && defined(__linux__))
#define SKR_NATIVE_CODE_HOSTED 1
#include <errno.h>
#include <stdlib.h>
#else
#define SKR_NATIVE_CODE_HOSTED 0
#endif

#if defined(SKR_NATIVE_CODE_BARE_METAL)
#if !defined(__aarch64__) && !defined(SKR_NATIVE_CODE_BARE_METAL_TEST)
#error SKR_NATIVE_CODE_BARE_METAL requires an AArch64 target
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL_BASE
#error SKR_NATIVE_CODE_BARE_METAL_BASE is required
#endif
#ifndef SKR_NATIVE_CODE_BARE_METAL_BYTES
#error SKR_NATIVE_CODE_BARE_METAL_BYTES is required
#endif
#elif defined(__SWITCH__)
#include <switch/kernel/jit.h>
#include <switch/result.h>
#elif defined(__aarch64__) && defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

typedef UsirStatus (*SkrNativeMachineFunction)(UsirMachine *machine);

#if defined(SKR_AARCH64_STATIC_REGS) && defined(__aarch64__)
/* Code emitted with static guest registers is entered only here: the guest's
 * sixteen registers are loaded from the machine into their homes (guest_home in
 * aarch64_emit.c), stay there across chained blocks and are written back when
 * the last one returns. The spill slots of every block are reserved once:
 * SKR_AARCH64_MACHINE_MAX_SSA_VALUES words. d8-d15 are not used by blocks. */
_Static_assert(SKR_AARCH64_MACHINE_MAX_SSA_VALUES * 8u <= 0x8000u, "static frame size");
#define SKR_STRING2(x) #x
#define SKR_STRING(x) SKR_STRING2(x)
#define SKR_HOST_RETURN_OFFSET 480
_Static_assert(offsetof(UsirMachine, host_return) == SKR_HOST_RETURN_OFFSET,
               "UsirMachine.host_return offset");
#define SKR_MISS_CONTEXT_OFFSET 336
#define SKR_MISS_HANDLER_OFFSET 344
_Static_assert(offsetof(UsirMachine, miss_context) == SKR_MISS_CONTEXT_OFFSET &&
                   offsetof(UsirMachine, miss_handler) == SKR_MISS_HANDLER_OFFSET,
               "UsirMachine miss handler offsets");
#define SKR_GUEST_HOMES(op) \
    " " op " x19,x20,[x17]\n"       " " op " x21,x22,[x17,#16]\n" \
    " " op " x23,x24,[x17,#32]\n"   " " op " x25,x26,[x17,#48]\n" \
    " " op " x27,x28,[x17,#64]\n"   " " op " x29,x18,[x17,#80]\n" \
    " " op " x1,x2,[x17,#96]\n"     " " op " x7,x8,[x17,#112]\n"
/* Works out the flags translated code left as operands (usir.h, lazy_kind). */
__attribute__((used, visibility("hidden"), target("general-regs-only")))
void skr_aarch64_materialize_flags(UsirMachine *machine) {
    const unsigned operation = (unsigned)(machine->lazy_kind >> 8);
    const unsigned width = (unsigned)(machine->lazy_kind & 255u);
    const uint64_t mask = width == 64 ? UINT64_MAX : (UINT64_C(1) << width) - 1u;
    const uint64_t a = machine->lazy_a & mask, b = machine->lazy_b & mask;
    const uint64_t result = (operation == USIR_LAZY_ADD ? a + b
                             : operation == USIR_LAZY_SUB ? a - b : a) & mask;
    const uint64_t sign = width - 1u;
    /* Worked out here: __builtin_parity is a call into libgcc, and the call is
     * what made this save ten registers. */
    const unsigned nibbles = (unsigned)((result ^ result >> 4) & 15u);
    uint64_t flags = (uint64_t)(~0x6996u >> nibbles & 1u) << USIR_FLAG_PARITY |
                     (uint64_t)!result << USIR_FLAG_ZERO |
                     (result >> sign & 1u) << USIR_FLAG_SIGN;
    uint64_t written = UINT64_C(1) << USIR_FLAG_CARRY | UINT64_C(1) << USIR_FLAG_PARITY |
                       UINT64_C(1) << USIR_FLAG_ZERO | UINT64_C(1) << USIR_FLAG_SIGN |
                       UINT64_C(1) << USIR_FLAG_OVERFLOW;
    if (operation != USIR_LAZY_LOGIC) {
        const uint64_t carry = operation == USIR_LAZY_ADD ? result < a : a < b;
        const uint64_t overflow = operation == USIR_LAZY_ADD ? ~(a ^ b) & (a ^ result)
                                                            : (a ^ b) & (a ^ result);
        flags |= carry << USIR_FLAG_CARRY | (overflow >> sign & 1u) << USIR_FLAG_OVERFLOW |
                 ((a ^ b ^ result) >> 4 & 1u) << USIR_FLAG_AUXILIARY;
        written |= UINT64_C(1) << USIR_FLAG_AUXILIARY;
    }
    machine->flags = (machine->flags & ~written) | flags;
    machine->defined_flags |= written;
    machine->lazy_kind = 0;
}

/* What a block calls on entry when it reads the flags: x17 is the machine, and
 * every register a guest register may live in survives. */
__attribute__((visibility("hidden"))) void skr_aarch64_flags_stub(void);
__asm__(
    ".pushsection .text.skr_aarch64_flags_stub,\"ax\",%progbits\n"
    ".balign 16\n"
    ".global skr_aarch64_flags_stub\n"
    ".hidden skr_aarch64_flags_stub\n"
    ".type skr_aarch64_flags_stub,%function\n"
    "skr_aarch64_flags_stub:\n"
    " stp x29,x30,[sp,#-64]!\n"
    " stp x1,x2,[sp,#16]\n"
    " stp x7,x8,[sp,#32]\n"
    " stp x17,x18,[sp,#48]\n"
    " mov x0,x17\n"
    " bl skr_aarch64_materialize_flags\n"
    " ldp x1,x2,[sp,#16]\n"
    " ldp x7,x8,[sp,#32]\n"
    " ldp x17,x18,[sp,#48]\n"
    " ldp x29,x30,[sp],#64\n"
    " ret\n"
    ".size skr_aarch64_flags_stub,.-skr_aarch64_flags_stub\n"
    ".popsection\n");

/* A block's table miss. In: x17 the machine, x9 the guest linear address, w10
 * what miss_handler calls info, x11 the block's x30. Out: x16 what miss_handler
 * returned, zero when the block has to leave, and x12 that less x9: the page's
 * addend. Every register that holds something the
 * block still needs survives, so each access costs it six words and not the
 * whole save and restore. */
__attribute__((visibility("hidden"))) void skr_aarch64_refill_stub(void);
__asm__(
    ".pushsection .text.skr_aarch64_refill_stub,\"ax\",%progbits\n"
    ".balign 16\n"
    ".global skr_aarch64_refill_stub\n"
    ".hidden skr_aarch64_refill_stub\n"
    ".type skr_aarch64_refill_stub,%function\n"
    "skr_aarch64_refill_stub:\n"
    " sub sp,sp,#144\n"
    " str x9,[sp,#128]\n"
    " stp x3,x4,[sp]\n"
    " stp x5,x6,[sp,#16]\n"
    " stp x7,x8,[sp,#32]\n"
    " stp x14,x15,[sp,#48]\n"
    " stp x17,x11,[sp,#64]\n"
    " stp x1,x2,[sp,#80]\n"
    " stp x18,x0,[sp,#96]\n"
    " stp x29,x30,[sp,#112]\n"
    " mov x12,xzr\n"
    " ldr x16,[x17,#" SKR_STRING(SKR_MISS_HANDLER_OFFSET) "]\n"
    " cbz x16,1f\n"
    " ldr x0,[x17,#" SKR_STRING(SKR_MISS_CONTEXT_OFFSET) "]\n"
    " mov x1,x9\n"
    " mov w2,w10\n"
    " blr x16\n"
    " mov x12,x0\n"
    "1:\n"
    " ldp x3,x4,[sp]\n"
    " ldp x5,x6,[sp,#16]\n"
    " ldp x7,x8,[sp,#32]\n"
    " ldp x14,x15,[sp,#48]\n"
    " ldp x17,x11,[sp,#64]\n"
    " ldp x1,x2,[sp,#80]\n"
    " ldp x18,x0,[sp,#96]\n"
    " ldp x29,x30,[sp,#112]\n"
    /* The block gets the page's addend, which the access adds to x9 itself,
     * and in x16 whether there is one: an addend may well be zero. */
    " ldr x9,[sp,#128]\n"
    " mov x16,x12\n"
    " sub x12,x12,x9\n"
    " add sp,sp,#144\n"
    " ret\n"
    ".size skr_aarch64_refill_stub,.-skr_aarch64_refill_stub\n"
    ".popsection\n");

__attribute__((visibility("hidden")))
UsirStatus skr_aarch64_static_enter_raw(UsirMachine *machine, const void *code);
__asm__(
    ".pushsection .text.skr_aarch64_static_enter,\"ax\",%progbits\n"
    ".balign 16\n"
    ".global skr_aarch64_static_enter_raw\n"
    ".hidden skr_aarch64_static_enter_raw\n"
    ".type skr_aarch64_static_enter_raw,%function\n"
    "skr_aarch64_static_enter_raw:\n"
    " stp x29,x30,[sp,#-112]!\n"
    " stp x19,x20,[sp,#16]\n"
    " stp x21,x22,[sp,#32]\n"
    " stp x23,x24,[sp,#48]\n"
    " stp x25,x26,[sp,#64]\n"
    " stp x27,x28,[sp,#80]\n"
    " str x0,[sp,#96]\n"
    " sub sp,sp,#8,lsl #12\n"
    " mov x16,x1\n"
    " mov x17,x0\n"
    /* Where exits return to: calls between blocks leave x30 elsewhere. */
    " adr x9,0f\n"
    " str x9,[x17,#" SKR_STRING(SKR_HOST_RETURN_OFFSET) "]\n"
    SKR_GUEST_HOMES("ldp")
    " blr x16\n"
    "0:\n"
    " add sp,sp,#8,lsl #12\n"
    " ldr x17,[sp,#96]\n"
    SKR_GUEST_HOMES("stp")
    " ldp x19,x20,[sp,#16]\n"
    " ldp x21,x22,[sp,#32]\n"
    " ldp x23,x24,[sp,#48]\n"
    " ldp x25,x26,[sp,#64]\n"
    " ldp x27,x28,[sp,#80]\n"
    " ldp x29,x30,[sp],#112\n"
    " ret\n"
    ".size skr_aarch64_static_enter_raw,.-skr_aarch64_static_enter_raw\n"
    ".popsection\n");

UsirStatus skr_aarch64_static_enter(UsirMachine *machine, const void *code) {
    machine->flags_stub = skr_aarch64_flags_stub;
    machine->refill_stub = skr_aarch64_refill_stub;
    const UsirStatus status = skr_aarch64_static_enter_raw(machine, code);
    if (machine->lazy_kind) skr_aarch64_materialize_flags(machine);
    return status;
}
#endif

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
#if defined(SKR_NATIVE_CODE_BARE_METAL)
    return SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE;
#elif defined(__SWITCH__)
    return SKR_NATIVE_CODE_CAPABILITY_SWITCH_LIBNX_JIT;
#elif defined(__aarch64__) && defined(__linux__)
    return SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT;
#else
    return SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE;
#endif
}

#if defined(SKR_NATIVE_CODE_BARE_METAL)
static int bare_metal_span_valid(const uint8_t *code, size_t code_size) {
    const uintptr_t arena_start =
        (uintptr_t)(SKR_NATIVE_CODE_BARE_METAL_BASE);
    const size_t arena_size = (size_t)(SKR_NATIVE_CODE_BARE_METAL_BYTES);
    const uintptr_t address = (uintptr_t)code;
    return arena_size && code_size && arena_size <= UINTPTR_MAX &&
           arena_start <= UINTPTR_MAX - arena_size &&
           address >= arena_start && !(address & 3u) &&
           code_size <= arena_size &&
           address - arena_start <= arena_size - code_size;
}

#if defined(SKR_NATIVE_CODE_BARE_METAL_TEST)
#ifndef SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC
#error SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC is required by the test backend
#endif
#define SKR_NATIVE_CODE_BARE_METAL_SYNC(code, code_size) \
    SKR_NATIVE_CODE_BARE_METAL_TEST_SYNC((code), (code_size))
#else
static void bare_metal_sync_code(const uint8_t *code, size_t code_size) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t start = (uintptr_t)code;
    const uintptr_t end = start + code_size;
    const size_t dline = (size_t)4u << ((ctr >> 16) & 15u);
    const size_t iline = (size_t)4u << (ctr & 15u);
    uintptr_t cursor = start & ~(uintptr_t)(dline - 1u);
    for (;;) {
        __asm__ volatile("dc cvau, %0" : : "r"(cursor) : "memory");
        if (end - cursor <= dline) break;
        cursor += dline;
    }
    __asm__ volatile("dsb sy" : : : "memory");
    cursor = start & ~(uintptr_t)(iline - 1u);
    for (;;) {
        __asm__ volatile("ic ivau, %0" : : "r"(cursor) : "memory");
        if (end - cursor <= iline) break;
        cursor += iline;
    }
    __asm__ volatile("dsb sy\n\tisb" : : : "memory");
}
#define SKR_NATIVE_CODE_BARE_METAL_SYNC(code, code_size) \
    bare_metal_sync_code((code), (code_size))
#endif

static SkrNativeCodeStatus open_code(const uint8_t *code, size_t code_size,
                                     SkrNativeCode *prepared,
                                     SkrNativeCodeResult *result) {
    if (!bare_metal_span_valid(code, code_size))
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED, 0);
    SKR_NATIVE_CODE_BARE_METAL_SYNC(code, code_size);
    prepared->executable = (void *)(uintptr_t)code;
    prepared->allocation_size = code_size;
    result->allocation_size = code_size;
    return SKR_NATIVE_CODE_OK;
}
#elif defined(__aarch64__) && defined(__linux__) && !defined(__SWITCH__)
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

/* Runs the code on `machine` itself. On failure the state may be part-way
 * through the block, so only a caller that holds its own copy may use this. */
static SkrNativeCodeStatus invoke_in_place(const SkrNativeCode *prepared,
                                           UsirMachine *machine,
                                           SkrNativeCodeResult *result) {
#if defined(SKR_NATIVE_CODE_BARE_METAL) || defined(__SWITCH__) || \
    (defined(__aarch64__) && defined(__linux__))
    result->allocation_size = prepared->allocation_size;
#if defined(SKR_AARCH64_STATIC_REGS) && defined(__aarch64__)
    const UsirStatus returned = skr_aarch64_static_enter(machine, prepared->executable);
#else
    SkrNativeMachineFunction function;
    _Static_assert(sizeof function == sizeof prepared->executable,
                   "function and object pointers must have equal size");
    memcpy(&function, &prepared->executable, sizeof function);
    const UsirStatus returned = function(machine);
#endif
    result->executed = 1;
    result->machine_status = returned;
    if ((unsigned)returned > (unsigned)USIR_STATUS_NO_TERMINATOR)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_RETURN, 0);
    return SKR_NATIVE_CODE_OK;
#else
    (void)prepared;
    (void)machine;
    return fail_result(result, SKR_NATIVE_CODE_UNAVAILABLE, 0);
#endif
}

static SkrNativeCodeStatus invoke_code(const SkrNativeCode *prepared,
                                       UsirMachine *machine,
                                       SkrNativeCodeResult *result) {
    UsirMachine candidate = *machine;
    const SkrNativeCodeStatus status = invoke_in_place(prepared, &candidate, result);
    if (status == SKR_NATIVE_CODE_OK) *machine = candidate;
    return status;
}

static SkrNativeCodeStatus close_code(SkrNativeCode *prepared,
                                      SkrNativeCodeResult *result) {
    result->allocation_size = prepared->allocation_size;
#if defined(__SWITCH__)
    Result rc = jitClose(&prepared->jit);
    if (R_FAILED(rc))
        return fail_result(result, SKR_NATIVE_CODE_CLEANUP_FAILED, (uint64_t)rc);
#elif defined(__aarch64__) && defined(__linux__) && \
    !defined(SKR_NATIVE_CODE_BARE_METAL)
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

#if defined(SKR_X64_NATIVE_FIXED_CACHE) && defined(SKR_NATIVE_CODE_BARE_METAL)
/* Internal entry point: only for an unchanged, previously synchronized
 * slot under the exclusive fixed-cache lease. On a different PE the
 * caller must use the ordinary full synchronization path. */
#include "native_code_fixed_internal.h"

uint64_t skr_native_code_fixed_pe(void)
{
#ifdef SKR_NATIVE_CODE_BARE_METAL_TEST
    /* Hosted test backend models one coherent execution context. */
    return 0;
#else
    uint64_t mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    return mpidr & UINT64_C(0xff00ffffff);
#endif
}

static SkrNativeCodeStatus execute_fixed(
    const uint8_t *code, size_t size, uint64_t published_pe,
    UsirMachine *machine, SkrNativeCodeResult *result, int in_place)
{
    SkrNativeCodeResult local;
    if (!result) result = &local;
    reset_result(result);
    if (!machine)
        return fail_result(result, SKR_NATIVE_CODE_INVALID_ARGUMENT, 0);
    SkrNativeCodeStatus status = validate_code(code, size, result);
    if (status != SKR_NATIVE_CODE_OK) return status;
    if (!bare_metal_span_valid(code, size))
        return fail_result(result, SKR_NATIVE_CODE_PROTECTION_FAILED, 0);
    if (published_pe != skr_native_code_fixed_pe())
        return skr_native_code_execute_machine(code, size, machine, result);
#if defined(__aarch64__)
    /* This PE published the block itself and synchronized then. */
#endif
    SkrNativeCode prepared = {
        .executable = (void *)(uintptr_t)code, .allocation_size = size
    };
    result->allocation_size = size;
    return in_place ? invoke_in_place(&prepared, machine, result)
                    : invoke_code(&prepared, machine, result);
}

SkrNativeCodeStatus skr_native_code_execute_fixed_hit(
    const uint8_t *code, size_t size, uint64_t published_pe,
    UsirMachine *machine, SkrNativeCodeResult *result)
{
    return execute_fixed(code, size, published_pe, machine, result, 0);
}

SkrNativeCodeStatus skr_native_code_execute_fixed_hit_in_place(
    const uint8_t *code, size_t size, uint64_t published_pe,
    UsirMachine *machine, SkrNativeCodeResult *result)
{
    return execute_fixed(code, size, published_pe, machine, result, 1);
}
#endif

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
    case SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE:
        return "bare_metal_aarch64_in_place";
    default: return "unknown";
    }
}
