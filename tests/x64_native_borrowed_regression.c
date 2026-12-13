// SPDX-License-Identifier: GPL-3.0-or-later
#include "skrillex/x64_run.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

#if defined(__aarch64__) && defined(__linux__)
#include <sys/mman.h>
#endif

enum { TEST_ARENA_BYTES = 64 * 1024 };

#define GUEST_PC UINT64_C(0x00100000)
#define EXPECTED_RAX UINT64_C(0x8877665544332211)

static const uint8_t guest_code[] = {
    0x48, 0xb8, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0xc3
};

static size_t sync_calls;
static size_t arena_offset;

#if defined(__aarch64__) && defined(__linux__)
static uint8_t *test_arena;

uint8_t *skr_x64_native_borrowed_test_arena(void) {
    if (!test_arena) {
        void *mapping = mmap(NULL, TEST_ARENA_BYTES,
                             PROT_READ | PROT_WRITE | PROT_EXEC,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(mapping != MAP_FAILED);
        assert(((uintptr_t)mapping &
                (SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT - 1u)) == 0);
        test_arena = mapping;
    }
    return test_arena + arena_offset;
}

void skr_x64_native_borrowed_test_sync(const uint8_t *code,
                                       size_t code_size) {
    uint8_t *arena = skr_x64_native_borrowed_test_arena();
    assert(code == arena);
    assert(code_size && !(code_size & 3u));
    assert(code_size <= TEST_ARENA_BYTES);
    ++sync_calls;
    __builtin___clear_cache((char *)(uintptr_t)code,
                            (char *)(uintptr_t)(code + code_size));
}
#else
static _Alignas(SKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT)
    uint8_t test_arena[TEST_ARENA_BYTES];
static size_t execute_calls;

uint8_t *skr_x64_native_borrowed_test_arena(void) {
    return test_arena + arena_offset;
}

void skr_x64_native_borrowed_test_sync(const uint8_t *code,
                                       size_t code_size) {
    (void)code;
    (void)code_size;
    ++sync_calls;
}

SkrNativeCodeCapability skr_native_code_capability(void) {
    return SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE;
}

SkrNativeCodeStatus skr_native_code_execute_machine(
    const uint8_t *code, size_t code_size, UsirMachine *machine,
    SkrNativeCodeResult *result) {
    assert(code == test_arena);
    assert(code_size && !(code_size & 3u));
    assert(code_size <= sizeof test_arena);
    assert(machine);
    assert(result);
    ++execute_calls;
    *result = (SkrNativeCodeResult){
        .status = SKR_NATIVE_CODE_OK,
        .capability = SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE,
        .machine_status = USIR_STATUS_OK,
        .allocation_size = code_size,
        .executed = 1
    };
    machine->registers[0] = EXPECTED_RAX;
    machine->next_pc = GUEST_PC + sizeof guest_code;
    machine->exited = 1;
    machine->exception = 0;
    return SKR_NATIVE_CODE_OK;
}
#endif

static void verify_result(const SkrX64RunResult *result) {
    assert(result->machine.registers[0] == EXPECTED_RAX);
    assert(result->guest_pc == GUEST_PC + sizeof guest_code);
    assert(result->instructions == 2);
    assert(result->native_blocks == 1);
    assert(result->cache_hits == 0);
    assert(result->invalidated_blocks == 0);
    assert(result->native_status == SKR_NATIVE_CODE_OK);
    assert(result->ir_status == USIR_STATUS_OK);
}

int main(void) {
    assert(SKR_NATIVE_CODE_BARE_METAL_BYTES == TEST_ARENA_BYTES);
    assert(skr_native_code_capability() ==
           SKR_NATIVE_CODE_CAPABILITY_BARE_METAL_AARCH64_IN_PLACE);

    SkrX64RunResult reference;
    assert(skr_x64_run_code(guest_code, sizeof guest_code, GUEST_PC,
                            GUEST_PC, 8, SKR_X64_RUN_REFERENCE,
                            &reference) == SKR_X64_RUN_OK);
    assert(reference.machine.registers[0] == EXPECTED_RAX);
    assert(reference.instructions == 2);
    assert(reference.native_blocks == 0);
    assert(reference.cache_hits == 0);

    arena_offset = 1;
    SkrX64RunResult misaligned;
    assert(skr_x64_run_code(guest_code, sizeof guest_code, GUEST_PC,
                            GUEST_PC, 8, SKR_X64_RUN_NATIVE,
                            &misaligned) == SKR_X64_RUN_EXECUTION_FAILED);
    assert(misaligned.native_status == SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(misaligned.native_blocks == 0);
    assert(misaligned.cache_hits == 0);
    assert(sync_calls == 0);
    arena_offset = 0;

    for (unsigned iteration = 0; iteration < 2; ++iteration) {
        memset(skr_x64_native_borrowed_test_arena(), 0, TEST_ARENA_BYTES);
        SkrX64RunResult native;
        assert(skr_x64_run_code(guest_code, sizeof guest_code, GUEST_PC,
                                GUEST_PC, 8, SKR_X64_RUN_NATIVE,
                                &native) == SKR_X64_RUN_OK);
        verify_result(&native);
        assert(skr_x64_native_borrowed_test_arena()[0] != 0);
    }

#if defined(__aarch64__) && defined(__linux__)
    assert(sync_calls == 2);
    assert(munmap(test_arena, TEST_ARENA_BYTES) == 0);
#else
    assert(execute_calls == 2);
    assert(sync_calls == 0);
#endif
    return 0;
}
