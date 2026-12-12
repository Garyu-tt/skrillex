/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/usir.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int allocator_forbidden;
extern void *__real_malloc(size_t size);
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

void *__wrap_realloc(void *pointer, size_t size) {
    trip_allocator_guard();
    return __real_realloc(pointer, size);
}

void __wrap_free(void *pointer) {
    trip_allocator_guard();
    __real_free(pointer);
}

int main(int argc, char **argv) {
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
    allocator_forbidden = 0;
    puts("USIR borrowed lifecycle: no allocator calls");
    return 0;
}
