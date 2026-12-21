/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test-only dense emission and synchronization probes. No guest boot. */
#include "x64_native_fixed_cache_dense.h"
#include "native_code_fixed_internal.h"
#include "exact_guest.inc"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <time.h>

enum { SLOT = SKR_X64_FIXED_CACHE_SLOT_BYTES, LIMIT = SKR_X64_DENSE_OVERFLOW_BYTES,
       OVER = SKR_X64_DENSE_OVERFLOW_OFFSET, LAST = SKR_X64_FIXED_CACHE_SLOTS - 1 };
static size_t validations;
static uint8_t *arena;
static UsirProgram program;
static UsirInstruction ops[1024];
static UsirType types[4097];

UsirStatus __real_usir_validate(const UsirProgram *, char *, size_t);
UsirStatus __wrap_usir_validate(const UsirProgram *p, char *error, size_t cap) {
    ++validations;
    return __real_usir_validate(p, error, cap);
}
SkrAarch64EmitStatus probe_once(const UsirProgram *, uint8_t *, size_t,
                                SkrAarch64EmitResult *, uint8_t **, uint8_t *, size_t);
SkrNativeCodeStatus probe_checks(const uint8_t *, size_t);

static void reset_program(void) {
    assert(usir_program_init_borrowed(&program, ops, 1024, types, 4096) == USIR_STATUS_OK);
}

static void lift(unsigned kind) {
    uint8_t guest[960];
    size_t n = 0;
    if (kind == 0) {
        memcpy(guest, (uint8_t[]){0xb8,42,0,0,0,0xeb,0}, 7);
        n = 7;
    } else if (kind <= 2) {
        n = exact_guest(guest, kind - 1);
    } else {
        for (size_t j = 0; j < 24; ++j) {
            memcpy(guest + n, (uint8_t[]){0x48,0x83,0xc0,1}, 4);
            n += 4;
        }
        guest[n++] = 0xeb;
        guest[n++] = 0;
    }
    SkrX64LiftResult lift;
    reset_program();
    assert(skr_x64_lift_block_limit(guest, n, 0x100000, 64, &program, &lift) == USIR_STATUS_OK);
    assert(lift.bytes_consumed == n && lift.end == SKR_X64_LIFT_DIRECT_BRANCH);
}

static SkrAarch64EmitStatus emit(unsigned once, size_t slot, uint8_t **code, SkrAarch64EmitResult *result) {
    assert(slot <= LAST && arena && code && result);
    if (!once)
        return skr_x64_dense_emit(&program, arena, slot, code, result);
    *code = arena + slot * SLOT;
    return probe_once(&program, *code, SLOT, result, code, arena + OVER, LIMIT);
}

#ifdef __aarch64__
static size_t syncs;
void __real_skr_x64_native_borrowed_test_sync(const uint8_t *, size_t);
void __wrap_skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t size) {
    ++syncs;
    __real_skr_x64_native_borrowed_test_sync(code, size);
}
static void execute(uint8_t *code, size_t size) {
    UsirMachine expected = {0}, actual = {0};
    uint64_t scratch[4097], unused = 0;
    assert(usir_execute_with_scratch(&program, &expected, &unused, scratch, 4097) == USIR_STATUS_OK);
    SkrNativeCodeResult result;
    const size_t before = syncs;
    assert(skr_native_code_execute_machine(code, size, &actual, &result) == SKR_NATIVE_CODE_OK);
    assert(result.executed && result.machine_status == USIR_STATUS_OK && syncs == before + 1);
    assert(!memcmp(&actual, &expected, sizeof actual));
    if (size > SLOT) return; /* No cached entry is published for overflow. */
    const uint64_t pe = skr_native_code_fixed_pe();
    for (unsigned j = 0; j < 32; ++j) {
        actual = (UsirMachine){0};
        assert(skr_native_code_execute_fixed_hit(code, size, pe, &actual, &result) == SKR_NATIVE_CODE_OK);
        assert(result.executed && result.machine_status == USIR_STATUS_OK && syncs == before + 1);
        assert(!memcmp(&actual, &expected, sizeof actual));
    }
    actual = (UsirMachine){0};
    assert(skr_native_code_execute_fixed_hit(code, size, pe ^ 1, &actual, &result) == SKR_NATIVE_CODE_OK);
    assert(result.executed && syncs == before + 2 && !memcmp(&actual, &expected, sizeof actual));
    assert(skr_native_code_execute_fixed_hit(code + 1, size, pe, &actual, &result) == SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(!result.executed && syncs == before + 2);
}
#else
static _Alignas(4096) uint8_t storage[SKR_NATIVE_CODE_BARE_METAL_BYTES];
uint8_t *skr_x64_native_borrowed_test_arena(void) { return storage; }
void skr_x64_native_borrowed_test_sync(const uint8_t *code, size_t size) {
    (void)code; (void)size;
    assert(0 && "no generated AArch64 code may execute on the AMD64 host");
}
static uint64_t now(void) {
    struct timespec t;
    assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0);
    return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}
static double benchmark(unsigned mode, unsigned loops, uint8_t *target, size_t size) {
    SkrAarch64EmitResult result;
    uint8_t *code;
    const uint64_t start = now();
    for (unsigned i = 0; i < loops; ++i) {
        switch (mode) {
        case 0:
        case 1:
            assert(emit(mode, 0, &code, &result) == SKR_AARCH64_EMIT_OK);
            assert(code == target && result.code_size == size);
            break;
        case 2:
            assert(skr_aarch64_emit_machine(&program, NULL, 0, &result) == SKR_AARCH64_EMIT_OK);
            assert(result.code_size == size);
            break;
        case 3: {
            char msg[192];
            assert(usir_validate(&program, msg, sizeof msg) == USIR_STATUS_OK);
            break;
        }
        case 4:
            assert(probe_checks(target, size) == SKR_NATIVE_CODE_OK);
            break;
        }
    }
    return (double)(now() - start) / loops;
}
#endif

static void compare(SkrAarch64EmitStatus status, unsigned kind) {
    uint8_t saved[LIMIT];
    SkrAarch64EmitResult a, b;
    uint8_t *first, *second;
    const size_t slot = LAST;
    uint8_t *slice = arena + slot * SLOT;
    memset(slice - 16, 0xa5, SLOT + LIMIT + 32);
    validations = 0;
    assert(emit(0, slot, &first, &a) == status);
    const size_t n = a.code_size, size = status == SKR_AARCH64_EMIT_OK ? n : 0;
    const size_t base = size > SLOT ? SLOT : 0;
    const size_t count = validations;
    assert(count == 1 + (size_t)(size > SLOT));
    assert(size <= LIMIT && first == slice + base);
    memcpy(saved, first, size);
    for (size_t i = 1; i <= 16; ++i) assert(*(slice - i) == 0xa5);
    for (size_t i = 0; i < SLOT + LIMIT + 16; ++i)
        if (i < base || i >= base + size) assert(slice[i] == 0xa5);
#ifdef __aarch64__
    if (size) execute(first, size);
#endif
    memset(slice, 0xa5, SLOT + LIMIT + 16);
    validations = 0;
    assert(emit(1, slot, &second, &b) == status);
    assert(validations == 1 && first == second && !memcmp(&a, &b, sizeof a));
    assert(!memcmp(saved, second, size));
    for (size_t i = 1; i <= 16; ++i) assert(*(slice - i) == 0xa5);
    for (size_t i = 0; i < SLOT + LIMIT + 16; ++i)
        if (i < base || i >= base + size) assert(slice[i] == 0xa5);
    if (kind == 1 || kind == 2) assert(n == 4096 + (kind - 1) * 16);
    if (kind == 4) assert(n > LIMIT);
    printf("case %u %u %zu %zu %zu %zu\n", kind, (unsigned)status, n,
           program.instruction_count, count, validations);
#ifdef __aarch64__
    if (size) execute(second, size);
#else
    if (!size) return;
    uint8_t *target = size <= SLOT ? arena : arena + OVER;
    unsigned loops = size <= 512 ? 2000 : 60;
    for (unsigned round = 0; round < 10; ++round) {
        double times[5] = {0};
        for (unsigned batch = 0; batch < 24; ++batch) {
            for (unsigned i = 0; i < 5; ++i) {
                unsigned mode = (batch + round) % 2 ? 4 - i : i;
                times[mode] += benchmark(mode, mode == 4 ? 16000 : loops, target, size) / 24;
            }
        }
        if (round >= 2)
            printf("timing %u %.3f %.3f %.3f %.3f %.3f\n", kind, times[0], times[1],
                   times[2], times[3], times[4]);
    }
#endif
}

int main(void) {
    arena = skr_x64_native_borrowed_test_arena();
    assert(arena && SLOT == 4096 && LIMIT == 65536);
    assert(probe_checks(NULL, 4) == SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(probe_checks(arena + 1, 4) == SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(probe_checks(arena, 3) == SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(probe_checks(arena, SKR_NATIVE_CODE_MAX_SIZE + 4) == SKR_NATIVE_CODE_SIZE_LIMIT);
    assert(probe_checks(arena + SKR_NATIVE_CODE_BARE_METAL_BYTES - 4, 8) == SKR_NATIVE_CODE_PROTECTION_FAILED);
    for (unsigned kind = 0; kind < 4; ++kind) {
        lift(kind);
        compare(SKR_AARCH64_EMIT_OK, kind);
    }
    reset_program();
    const UsirValue address = usir_emit_value(&program, USIR_OP_CONSTANT, usir_type_integer(64), NULL, 0, 0, 0);
    const UsirValue value = usir_emit_value(&program, USIR_OP_CONSTANT, usir_type_integer(64), NULL, 0, 1, 0);
    assert(address && value);
    const UsirValue inputs[] = {address, value};
    for (unsigned i = 0; i < 500; ++i)
        assert(usir_emit_effect(&program, USIR_OP_STORE, inputs, 2, 0, 0) == USIR_STATUS_OK);
    assert(usir_emit_effect(&program, USIR_OP_DISPATCH, &address, 1, 0, 0) == USIR_STATUS_OK);
    compare(SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, 4);
    lift(2);
    program.instructions[0].opcode = USIR_OP_INVALID;
    compare(SKR_AARCH64_EMIT_INVALID_PROGRAM, 5);
#ifdef __aarch64__
    assert(syncs == 12);
    printf("qemu syncs=%zu fresh=8 same_pe_hits=128 mismatched_pe=4 invalid_hits=4\n", syncs);
#endif
    return 0;
}
