/* A block that continues past conditional branches: translated code against the
 * USIR reference, for both directions of every branch. */
#define _GNU_SOURCE
#include "skrillex/aarch64_emit.h"
#include "skrillex/usir.h"
#include "skrillex/x64_lift.h"
#include "x64_lift_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

int main(void) {
    static const uint8_t code[] = {
        0x48, 0x39, 0xd8,             /* cmp rax,rbx */
        0x74, 0x20,                   /* je +0x20 */
        0x48, 0x83, 0xc1, 0x01,       /* add rcx,1 */
        0x48, 0x85, 0xc9,             /* test rcx,rcx */
        0x74, 0x30,                   /* je +0x30 */
        0x48, 0x83, 0xea, 0x07,       /* sub rdx,7 */
        0x72, 0x40,                   /* jb +0x40 */
        0x48, 0x31, 0xf6,             /* xor rsi,rsi */
        0x75, 0x10,                   /* jne +0x10 */
    };
    UsirProgram program;
    SkrX64LiftResult lifted;
    usir_program_init(&program);
    assert(skr_x64_lift_system_block_stack_first(code, sizeof code, 0x1000, 64, &program,
                                                 &lifted) == USIR_STATUS_OK);
    usir_program_prune(&program);
    unsigned exits = 0;
    for (size_t i = 0; i < program.instruction_count; ++i)
        exits += program.instructions[i].opcode == USIR_OP_SIDE_EXIT_IF;
    assert(exits == 3 && lifted.instruction_count == 9);

    void *memory = mmap(NULL, 1 << 16, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(memory != MAP_FAILED);
    SkrAarch64EmitResult emitted;
    if (skr_aarch64_emit_machine(&program, memory, 1 << 16, &emitted) != SKR_AARCH64_EMIT_OK) {
        printf("emit %d at %zu: %s\n", (int)emitted.status, emitted.failing_instruction, emitted.error);
        return 1;
    }
    assert(!mprotect(memory, 1 << 16, PROT_READ | PROT_EXEC));
    __builtin___clear_cache(memory, (char *)memory + emitted.code_size);
    int (*run)(UsirMachine *);
    memcpy(&run, &memory, sizeof run);

    static const uint64_t cases[][4] = {
        /* rax, rbx, rcx, rdx: first je taken; second; jb taken; none. */
        {5, 5, 1, 100}, {1, 2, UINT64_MAX, 100}, {1, 2, 1, 3}, {1, 2, 1, 100},
    };
    static const size_t retired[] = {2, 5, 7, 0};
    for (unsigned n = 0; n < 4; ++n) {
        UsirMachine reference, native;
        memset(&reference, 0, sizeof reference);
        reference.registers[0] = cases[n][0];
        reference.registers[3] = cases[n][1];
        reference.registers[1] = cases[n][2];
        reference.registers[2] = cases[n][3];
        reference.registers[6] = 9;
        reference.defined_flags = (1u << USIR_FLAG_COUNT) - 1u;
        native = reference;
        assert(usir_execute(&program, &reference, NULL) == USIR_STATUS_OK);
        assert(run(&native) == USIR_STATUS_OK);
        assert(!memcmp(native.registers, reference.registers, sizeof native.registers));
        assert(native.flags == reference.flags && native.defined_flags == reference.defined_flags);
        assert(native.next_pc == reference.next_pc && native.exited && reference.exited);
        assert(native.side_exit_retired == retired[n] && reference.side_exit_retired == retired[n]);
    }
    usir_program_free(&program);

    /* A short forward jump is followed; a backward one and a far one end the block. */
    static const uint8_t jumps[] = {
        0x48, 0x83, 0xc1, 0x01,       /* add rcx,1 */
        0xeb, 0x02,                   /* jmp +2 */
        0x0f, 0x0b,                   /* skipped */
        0x48, 0x83, 0xc1, 0x02,       /* add rcx,2 */
        0xeb, 0xf2,                   /* jmp back to the start */
    };
    usir_program_init(&program);
    assert(skr_x64_lift_system_block_stack_first(jumps, sizeof jumps, 0x1000, 64, &program,
                                                 &lifted) == USIR_STATUS_OK);
    assert(lifted.instruction_count == 4 && lifted.bytes_consumed == sizeof jumps);
    assert(lifted.end == SKR_X64_LIFT_DIRECT_BRANCH && lifted.branch_pc == 0x1000);
    UsirMachine machine;
    memset(&machine, 0, sizeof machine);
    assert(usir_execute(&program, &machine, NULL) == USIR_STATUS_OK);
    assert(machine.registers[1] == 3 && machine.next_pc == 0x1000);
    usir_program_free(&program);
    puts("x64 superblock side exits: PASS");
    return 0;
}
