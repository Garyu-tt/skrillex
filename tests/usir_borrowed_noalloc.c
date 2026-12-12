/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x86_lift.h"
#include "skrillex/aarch64_emit.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int allocator_forbidden;
extern void *__real_malloc(size_t size);
extern void *__real_calloc(size_t count, size_t size);
extern void *__real_realloc(void *pointer, size_t size);
extern void __real_free(void *pointer);

static void trip_allocator_guard(void) {
    if (allocator_forbidden) {
        fputs("USIR allocator guard tripped\n", stderr);
        exit(86);
    }
}

void *__wrap_malloc(size_t size) {
    trip_allocator_guard();
    return __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size) {
    trip_allocator_guard();
    return __real_calloc(count, size);
}

void *__wrap_realloc(void *pointer, size_t size) {
    trip_allocator_guard();
    return __real_realloc(pointer, size);
}

void __wrap_free(void *pointer) {
    trip_allocator_guard();
    __real_free(pointer);
}

static void check_lift_and_dispatch(void) {
    static const uint8_t guest[] = {
        0xb8, 37, 0, 0, 0, /* mov eax,37 */
        0x05, 5, 0, 0, 0,  /* add eax,5 */
        0x89, 0xc1         /* mov ecx,eax */
    };
    const uint32_t pc = UINT32_C(0x00400000);
    UsirProgram program;
    SkrX86LiftResult lift;
    UsirInstruction code[48];
    UsirType types[48];
    uint64_t scratch[49];

    /* First refuse a buffer that cannot hold even MOV. The same storage
     * is then reused at full capacity, with the allocator still trapped. */
    assert(usir_program_init_borrowed(&program, code, 1, types, 48) == USIR_STATUS_OK);
    assert(skr_x86_lift_block(guest, sizeof guest, pc, &program, &lift) ==
           USIR_STATUS_OUT_OF_MEMORY);
    assert(lift.status == USIR_STATUS_OUT_OF_MEMORY && lift.bytes_consumed == 0);
    usir_program_free(&program);
    assert(usir_program_init_borrowed(&program, code, 48, types, 48) == USIR_STATUS_OK);
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t start = pc + 16u * i;
        UsirMachine mach = {0};
        mach.registers[2] = 99;
        assert(skr_x86_lift_block(guest, sizeof guest, start, &program, &lift) ==
               USIR_STATUS_OK);
        assert(lift.end == SKR_X86_LIFT_INPUT_END && lift.instruction_count == 3 &&
               lift.bytes_consumed == sizeof guest && lift.fallthrough_pc == start + sizeof guest);
        assert(usir_execute_with_scratch(&program, &mach, NULL, scratch, 49) ==
               USIR_STATUS_OK);
        assert(mach.registers[0] == 42 && mach.registers[1] == 42 && mach.registers[2] == 99);
        assert(mach.next_pc == start + sizeof guest && mach.exited && !mach.exception);
        SkrAarch64EmitResult emission;
        uint8_t output[1024], repeat[1024];
        memset(output, 0xa5, sizeof output);
        assert(skr_aarch64_emit_machine(&program, NULL, 0, &emission) == SKR_AARCH64_EMIT_OK);
        const size_t required = emission.code_size;
        assert(required > 16 && required < sizeof output && required % 4 == 0);
        assert(skr_aarch64_emit_machine(&program, output, required - 1, &emission) ==
               SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
        assert(emission.code_size == required);
        for (size_t j = 0; j < sizeof output; ++j) assert(output[j] == 0xa5);
        assert(skr_aarch64_emit_machine(&program, output, required, &emission) == SKR_AARCH64_EMIT_OK);
        assert(emission.code_size == required && output[required] == 0xa5);
        assert(skr_aarch64_emit_machine(&program, repeat, sizeof repeat, &emission) == SKR_AARCH64_EMIT_OK);
        assert(emission.code_size == required && !memcmp(output, repeat, required));
        /* Check every insufficient capacity, then exact and oversized
         * output windows at each byte alignment. The allocator stays trapped. */
        for (size_t offset = 0; offset < 8; ++offset) {
            assert(required + offset + 1 < sizeof output);
            for (size_t capacity = 0; capacity < required; ++capacity) {
                memset(output, 0xa5, sizeof output);
                assert(skr_aarch64_emit_machine(&program, output + offset, capacity, &emission) ==
                       SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
                assert(emission.code_size == required);
                for (size_t j = 0; j < sizeof output; ++j) assert(output[j] == 0xa5);
            }
            for (size_t capacity = required; capacity <= required + 1; ++capacity) {
                memset(output, 0xa5, sizeof output);
                assert(skr_aarch64_emit_machine(&program, output + offset, capacity, &emission) ==
                       SKR_AARCH64_EMIT_OK);
                assert(emission.code_size == required);
                assert(!memcmp(output + offset, repeat, required));
                for (size_t j = 0; j < offset; ++j) assert(output[j] == 0xa5);
                for (size_t j = offset + required; j < sizeof output; ++j) assert(output[j] == 0xa5);
            }
        }
    }
    usir_program_free(&program);
}

static int calloc_negative_control(void) {
    /* Volatile indirect call prevents optimization from eliminating calloc. */
    void *(*volatile allocate)(size_t, size_t) = calloc;
    allocator_forbidden = 1;
    void *pointer = allocate(1, 1);
    allocator_forbidden = 0;
    free(pointer);
    return 1;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--calloc-negative-control"))
        return calloc_negative_control();
    const int negative = argc == 2 && !strcmp(argv[1], "--negative-control");
    if (argc != 1 && !negative)
        return 2;
    UsirProgram program;
    UsirInstruction code[2];
    UsirType types[1];
    UsirMachine machine = {0};
    uint64_t values[2], result = 0;
    allocator_forbidden = 1;
    assert(usir_program_init_borrowed(&program, code, 2, types, 1) == USIR_STATUS_OK);
    for (unsigned iteration = 0; iteration < 3; ++iteration) {
        UsirType i64 = usir_type_integer(64);
        UsirValue value = usir_emit_value(&program, USIR_OP_CONSTANT, i64,
                                         NULL, 0, 42u + iteration, 0);
        assert(value && !usir_emit_value(&program, USIR_OP_CONSTANT, i64, NULL, 0, 99, 0));
        assert(program.status == USIR_STATUS_OUT_OF_MEMORY && program.value_count == 1);
        assert(usir_emit_effect(&program, USIR_OP_RETURN, &value, 1, 0, 0) == USIR_STATUS_OK);
        if (negative) {
            /* The original execution path allocates for this valid program. */
            (void)usir_execute(&program, &machine, &result);
            return 1;
        }
        assert(usir_execute_with_scratch(&program, &machine, &result, values, 1) ==
               USIR_STATUS_OUT_OF_MEMORY);
        assert(usir_execute_with_scratch(&program, &machine, &result, values, 2) ==
               USIR_STATUS_OK);
        assert(result == 42u + iteration);
        usir_program_reset(&program);
    }
    usir_program_free(&program);
    check_lift_and_dispatch();
    allocator_forbidden = 0;
    puts("IA-32 lift, USIR dispatch and AArch64 emission: no allocator calls");
    puts("USIR borrowed lifecycle: no allocator calls");
    return 0;
}
