/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linux process exit is only a CI witness; this is not a firmware entry. */
#include "skrillex/aarch64_emit.h"
#ifdef SKR_FREESTANDING_EXOBOOT_FIXTURE
#include "skrillex/exoboot_handoff.h"
#endif
#if defined(SKR_FREESTANDING_AMD64_ONLY) && \
    (!defined(SKR_USIR_NO_HEAP) || !defined(SKR_FREESTANDING_EXOBOOT_FIXTURE) || \
     defined(SKR_FREESTANDING_NEGATIVE))
#error "The AMD64-only linked-object witness requires the positive heapless V1 fixture"
#endif
#ifndef SKR_FREESTANDING_AMD64_ONLY
#include "skrillex/x86_lift.h"
#endif
#include "skrillex/x64_lift.h"
#include <asm/unistd.h>
#include <stdlib.h>
#include <string.h>

#define STR_IMPL(x) #x
#define STR(x) STR_IMPL(x)
#if !defined(__linux__)
#error "This standalone test requires Linux process startup"
#elif defined(__x86_64__)
__asm__(".text\n"
        ".global _start\n_start:\n"
        "and $-16, %rsp\ncall skr_test_freestanding_core\nmov %eax, %edi\n"
        ".global skr_test_exit\nskr_test_exit:\n"
        "mov $" STR(__NR_exit) ", %eax\nsyscall\nud2\n");
#elif defined(__aarch64__)
__asm__(".text\n"
        ".global _start\n_start:\nbl skr_test_freestanding_core\n"
        ".global skr_test_exit\nskr_test_exit:\n"
        "mov x8, #" STR(__NR_exit) "\nsvc #0\nbrk #0\n");
#else
#error "Add a test process entry for this host"
#endif

extern _Noreturn void skr_test_exit(int status);

/* The prototype must not reach the owning USIR API. The test-only symbols
 * make that a hard error, not an allocator available to production code. */
#ifndef SKR_USIR_NO_HEAP
void *malloc(size_t bytes) { (void)bytes; skr_test_exit(86); }
void *realloc(void *ptr, size_t bytes) {
    (void)ptr; (void)bytes; skr_test_exit(86);
}
void free(void *ptr) { (void)ptr; skr_test_exit(86); }
#endif

#if defined(SKR_FREESTANDING_OBJECT_MEMORY) && !defined(SKR_FREESTANDING_AMD64_ONLY)
#error "Object memory test requires the AMD64-only witness"
#endif
#ifndef SKR_FREESTANDING_OBJECT_MEMORY
void *memset(void *out, int byte, size_t bytes) {
    unsigned char *p = out;
    for (size_t i = 0; i < bytes; ++i) p[i] = (unsigned char)byte;
    return out;
}
void *memcpy(void *restrict out, const void *restrict in, size_t bytes) {
    unsigned char *p = out;
    const unsigned char *q = in;
    for (size_t i = 0; i < bytes; ++i) p[i] = q[i];
    return out;
}

int memcmp(const void *left, const void *right, size_t size) {
    const unsigned char *a = left, *b = right;
    for (size_t i = 0; i < size; ++i)
        if (a[i] != b[i]) return (int)a[i] - (int)b[i];
    return 0;
}

#else
static int check_object_memory(void) {
    const unsigned char source[] = {0, 0xfe, 0x7f, 0x80};
    unsigned char destination[6];
    const unsigned char smaller = 0x7f;
    if (memset(destination, 0x1a5, sizeof destination) != destination ||
        memcpy(destination + 1, source, sizeof source) != destination + 1 ||
        memcmp(destination + 1, source, sizeof source) || destination[0] != 0xa5 ||
        destination[5] != 0xa5 || memcmp(destination + 4, &smaller, 1) <= 0 ||
        memcmp(&smaller, destination + 4, 1) >= 0)
        return 0;
    return memcpy(destination, source, 0) == destination &&
           memset(destination, 0, 0) == destination &&
           !memcmp(destination, source, 0) && destination[0] == 0xa5;
}
#endif

#ifdef SKR_FREESTANDING_EXOBOOT_FIXTURE
/* Admit only the synthetic machine in this host test. The V1 slot is not
 * authentication, a firmware policy decision, or a request to open a file. */
static int check_fixture_machine(void) {
    static const char selected[] = "skrillex/machines/core-smoke.ini";
    static const char other[] = "skrillex/machines/other.ini";
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE] = {
        0x53, 0x4b, 0x52, 0x48, 0x41, 0x4e, 0x44, 0x31, 1, 0, 0, 0
    };
    char path[SKR_EXOBOOT_PATH_CAP];
    memset(path, 0xa5, sizeof path);
    slot[12] = sizeof selected - 1u;
    memcpy(slot + 16, selected, sizeof selected);
    if (skr_exoboot_machine_path(slot, sizeof slot - 1, path)) return 0;
    for (size_t i = 0; i < sizeof path; ++i)
        if ((unsigned char)path[i] != 0xa5) return 0;
    if (!skr_exoboot_machine_path(slot, sizeof slot, path) ||
        memcmp(path, selected, sizeof selected)) return 0;
    memset(slot + 16, 0, SKR_EXOBOOT_PATH_CAP);
    slot[12] = sizeof other - 1u;
    memcpy(slot + 16, other, sizeof other);
    return skr_exoboot_machine_path(slot, sizeof slot, path) &&
           !memcmp(path, other, sizeof other) &&
           memcmp(path, selected, sizeof other);
}
#endif

int skr_test_freestanding_core(void) {
#ifdef SKR_FREESTANDING_OBJECT_MEMORY
    if (!check_object_memory()) return 23;
#endif
#ifdef SKR_FREESTANDING_EXOBOOT_FIXTURE
    if (!check_fixture_machine()) return 19;
#endif
    static UsirInstruction insn[48];
    static UsirType types[48];
    static uint64_t scratch[49];
    static uint8_t output[1024];
    UsirProgram program;
    SkrAarch64EmitResult emission;

    if (usir_program_init_borrowed(&program, insn, 48, types, 48) != USIR_STATUS_OK)
        return 11;
#ifndef SKR_FREESTANDING_AMD64_ONLY
    static const uint8_t guest[] = {
        0xb8, 37, 0, 0, 0, /* mov eax,37 */
        0x05, 5, 0, 0, 0   /* add eax,5 */
    };
    const uint32_t start = UINT32_C(0x400000);
    SkrX86LiftResult lift;
    UsirMachine machine = {0};

    if (skr_x86_lift_block(guest, sizeof guest, start, &program, &lift) != USIR_STATUS_OK ||
        lift.end != SKR_X86_LIFT_INPUT_END || lift.instruction_count != 2 ||
        lift.bytes_consumed != sizeof guest)
        return 12;
#ifdef SKR_FREESTANDING_NEGATIVE
#ifdef SKR_USIR_NO_HEAP
    /* No allocator substitutes exist in this binary. The owning APIs
     * must fail without executing or transferring caller state. */
    UsirProgram empty;
    usir_program_init(&empty);
    if (usir_emit_value(&empty, USIR_OP_CONSTANT, usir_type_integer(32),
                        NULL, 0, 42, 0) != 0 ||
        empty.status != USIR_STATUS_OUT_OF_MEMORY || empty.instruction_count)
        return 15;
    usir_program_free(&empty);
    machine.registers[0] = 99;
    if (usir_execute(&program, &machine, NULL) != USIR_STATUS_OUT_OF_MEMORY ||
        machine.registers[0] != 99 || machine.exited)
        return 16;
    usir_program_free(&program);
    return 86;
#else
    /* This valid IR must hit the test allocator in the old API. */
    (void)usir_execute(&program, &machine, NULL);
    return 17;
#endif
#endif
    if (usir_execute_with_scratch(&program, &machine, NULL, scratch, 49) != USIR_STATUS_OK ||
        machine.registers[0] != 42 || !machine.exited || machine.exception ||
        machine.next_pc != start + sizeof guest)
        return 13;
    if (skr_aarch64_emit_machine(&program, output, sizeof output, &emission) != SKR_AARCH64_EMIT_OK ||
        !emission.code_size || emission.code_size > sizeof output)
        return 14;
#endif
    /* Fixed register-only AMD64 input; RET here is a result marker, not
     * guest stack access. Preserve a high RIP, high halves and caller scratch. */
    static const uint8_t guest64[] = {
        0x48, 0xb8, 42, 0, 0, 0, 1, 0, 0, 0, /* movabs rax,0x10000002a */
        0x48, 0x89, 0xc1,                     /* mov rcx,rax */
        0x48, 0x01, 0xc8,                     /* add rax,rcx */
        0xc3                                  /* ret/result marker */
    };
    const uint64_t start64 = UINT64_C(0x10000400000);
    SkrX64LiftResult lift64;
    UsirMachine machine64 = {0};
    machine64.registers[4] = UINT64_C(0x102030405060708);
    if (skr_x64_lift_block(guest64, sizeof guest64, start64, &program, &lift64) != USIR_STATUS_OK ||
        lift64.end != SKR_X64_LIFT_RETURN || lift64.instruction_count != 4 ||
        lift64.bytes_consumed != sizeof guest64 || lift64.fallthrough_pc != start64 + sizeof guest64)
        return 20;
    if (usir_execute_with_scratch(&program, &machine64, NULL, scratch, 49) != USIR_STATUS_OK ||
        machine64.registers[0] != UINT64_C(0x200000054) ||
        machine64.registers[1] != UINT64_C(0x10000002a) ||
        machine64.registers[4] != UINT64_C(0x102030405060708) ||
        !machine64.exited || machine64.exception || machine64.next_pc != start64 + sizeof guest64)
        return 21;
    if (skr_aarch64_emit_machine(&program, output, sizeof output, &emission) != SKR_AARCH64_EMIT_OK ||
        !emission.code_size || emission.code_size > sizeof output)
        return 22;
    usir_program_free(&program);
    return 0;
}
