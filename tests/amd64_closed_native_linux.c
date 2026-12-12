/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Linux-only smoke: invoke bytes produced from a fixed AMD64 register and RAM
 * fixtures. No guest file, board boot path, or firmware entry is involved. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "skrillex/aarch64_emit.h"
#include "skrillex/native_code.h"
#include "skrillex/usir.h"
#include "skrillex/x64_lift.h"

enum WitnessKind { WITNESS_ARITHMETIC, WITNESS_LOAD, WITNESS_STORE };
static void check_witness(enum WitnessKind kind)
{
    static const uint8_t arithmetic_guest[] = {
        0x48, 0xb8, 42, 0, 0, 0, 1, 0, 0, 0, /* movabs rax, 0x10000002a */
        0x48, 0x89, 0xc1,                     /* mov rcx, rax */
        0x48, 0x01, 0xc8,                     /* add rax, rcx */
        0xc3                                  /* lift's result marker */
    };
    /* The AMD64 lifter exposes one memory instruction per dispatch. */
    static const uint8_t load_guest[] = {0x48, 0x8b, 0x03};       /* mov rax, [rbx] */
    static const uint8_t store_guest[] = {0x48, 0x89, 0x43, 0x08}; /* mov [rbx+8], rax */
    const uint8_t *guest = kind == WITNESS_LOAD ? load_guest :
                           kind == WITNESS_STORE ? store_guest : arithmetic_guest;
    const size_t guest_size = kind == WITNESS_LOAD ? sizeof load_guest :
                              kind == WITNESS_STORE ? sizeof store_guest : sizeof arithmetic_guest;
    const uint64_t memory_word = UINT64_C(0x7766554433221100);
    const uint64_t start = UINT64_C(0x10000400000);
    const uint64_t untouched_stack = UINT64_C(0x102030405060708);
    UsirInstruction instructions[48];
    UsirType types[48];
    uint64_t scratch[49];
    uint8_t code[1024];
    UsirProgram program;
    SkrX64LiftResult lift;
    SkrAarch64EmitResult emission;

    assert(usir_program_init_borrowed(&program, instructions, 48, types, 48) == USIR_STATUS_OK);
    assert(skr_x64_lift_block(guest, guest_size, start, &program, &lift) == USIR_STATUS_OK);
    if (kind == WITNESS_ARITHMETIC) {
        assert(lift.end == SKR_X64_LIFT_RETURN && lift.instruction_count == 4);
    } else {
        assert(lift.end == SKR_X64_LIFT_MEMORY_INSTRUCTION && lift.instruction_count == 1);
    }
    assert(lift.bytes_consumed == guest_size && lift.fallthrough_pc == start + guest_size);
    assert(skr_aarch64_emit_machine(&program, code, sizeof code, &emission) == SKR_AARCH64_EMIT_OK);
    assert(emission.code_size && emission.code_size <= sizeof code);

    const uint8_t initial_ram[] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x13, 0x57, 0x9b, 0xdf, 0xa5, 0x3b, 0x19, 0xc6,
        0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6, 0x7a, 0x8b
    };
    uint8_t host_ram[sizeof initial_ram], reference_ram[sizeof initial_ram];
    for (size_t i = 0; i < sizeof initial_ram; ++i)
        host_ram[i] = reference_ram[i] = initial_ram[i];
    UsirMachine initial = {0};
    for (unsigned i = 0; i < 32; ++i)
        initial.registers[i] = UINT64_C(0x1234567800000000) + i;
    initial.registers[4] = untouched_stack;
    initial.flags = (UINT64_C(1) << USIR_FLAG_DIRECTION) |
                    (UINT64_C(1) << USIR_FLAG_CARRY);
    initial.defined_flags = initial.flags;
    initial.next_pc = UINT64_C(0xfeedface);
    initial.memory = host_ram;
    initial.memory_size = sizeof host_ram;
    initial.memory_base = UINT64_C(0x100000000);
    if (kind != WITNESS_ARITHMETIC) initial.registers[3] = initial.memory_base;
    if (kind == WITNESS_STORE) initial.registers[0] = memory_word;
    UsirMachine host = initial, interpreted = initial;
    interpreted.memory = reference_ram;
    assert(usir_execute_with_scratch(&program, &interpreted, NULL, scratch, 49) == USIR_STATUS_OK);
    assert(interpreted.registers[0] == (kind == WITNESS_ARITHMETIC ?
           UINT64_C(0x200000054) : memory_word));
    assert(interpreted.registers[1] == (kind == WITNESS_ARITHMETIC ?
           UINT64_C(0x10000002a) : initial.registers[1]));
    for (unsigned i = 2; i < 32; ++i)
        assert(interpreted.registers[i] == initial.registers[i]);
    assert(interpreted.flags & (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(interpreted.defined_flags & (UINT64_C(1) << USIR_FLAG_DIRECTION));
    assert(interpreted.memory == reference_ram);
    assert(interpreted.memory_size == sizeof reference_ram);
    assert(interpreted.memory_base == initial.memory_base);
    assert(interpreted.exited && !interpreted.exception && interpreted.next_pc == start + guest_size);

    SkrNativeCodeResult verdict;
    SkrNativeCodeStatus status = skr_native_code_execute_machine(code, emission.code_size,
                                                               &host, &verdict);
#if defined(__aarch64__) && defined(__linux__)
    assert(skr_native_code_capability() == SKR_NATIVE_CODE_CAPABILITY_LINUX_AARCH64_MPROTECT);
    assert(status == SKR_NATIVE_CODE_OK && verdict.executed && verdict.machine_status == USIR_STATUS_OK);
    for (unsigned i = 0; i < 32; ++i)
        assert(host.registers[i] == interpreted.registers[i]);
    assert(host.flags == interpreted.flags);
    assert(host.defined_flags == interpreted.defined_flags);
    assert(host.exited == interpreted.exited && host.exception == interpreted.exception);
    assert(host.next_pc == interpreted.next_pc);
    puts("Closed AMD64 core: emitted ARM64 executed on Linux host; no board claim");
#else
    assert(status == SKR_NATIVE_CODE_UNAVAILABLE && !verdict.executed);
    for (unsigned i = 0; i < 32; ++i)
        assert(host.registers[i] == initial.registers[i]);
    assert(host.flags == initial.flags && host.defined_flags == initial.defined_flags);
    assert(host.next_pc == initial.next_pc);
    assert(host.exited == initial.exited && host.exception == initial.exception);
    puts("Closed AMD64 core: host is not native ARM64; generated code not invoked");
#endif
    assert(host.memory == host_ram);
    assert(host.memory_size == sizeof host_ram);
    assert(host.memory_base == initial.memory_base);
    for (size_t i = 0; i < sizeof initial_ram; ++i) {
        const uint8_t expected = initial_ram[kind == WITNESS_STORE && i >= 8 && i < 16 ? i - 8 : i];
        assert(reference_ram[i] == expected);
#if defined(__aarch64__) && defined(__linux__)
        assert(host_ram[i] == expected);
#else
        assert(host_ram[i] == initial_ram[i]);
#endif
    }
    usir_program_free(&program);
}

int main(void)
{
    check_witness(WITNESS_ARITHMETIC);
    check_witness(WITNESS_LOAD);
    check_witness(WITNESS_STORE);
    puts("Closed AMD64 core: bounded guest RAM witness passed");
    return 0;
}
