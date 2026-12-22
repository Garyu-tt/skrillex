/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Loads kept inside a block (docs/perf/MEMORY-IN-BLOCKS.md): a block that leaves
 * before instruction k must hold exactly the state of the first k instructions,
 * and on AArch64 the emitted code must agree with usir_execute(). */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#if defined(__aarch64__)
#include <sys/mman.h>
#include "skrillex/aarch64_emit.h"
#endif
#include "../source/x64_lift_internal.h"

#define PAGES 4u
#define GUEST UINT64_C(0x00007f0000010000)
#define PC UINT64_C(0xffffffff81000000)

static const uint8_t code[] = {
    0x48, 0x01, 0xd8,             /* add rax, rbx */
    0x48, 0x8b, 0x0e,             /* mov rcx, [rsi] */
    0x48, 0x01, 0xc8,             /* add rax, rcx */
    0x8b, 0x56, 0x08,             /* mov edx, [rsi+8] */
    0x66, 0x44, 0x8b, 0x46, 0x0c, /* mov r8w, [rsi+12] */
    0x44, 0x8a, 0x4e, 0x0f,       /* mov r9b, [rsi+15] */
    0x4c, 0x0f, 0xb6, 0x57, 0x01, /* movzx r10, byte [rdi+1] */
    0x48, 0x63, 0x5f, 0x04,       /* movsxd rbx, [rdi+4] */
    0x48, 0x03, 0x47, 0x10,       /* add rax, [rdi+16] */
    0x4e, 0x8b, 0x5c, 0xe7, 0x08, /* mov r11, [rdi+r12*8+8] */
    0x48, 0x39, 0xd8,             /* cmp rax, rbx */
    0x5a,                         /* pop rdx */
    0x41, 0x5d,                   /* pop r13 */
    0xc9,                         /* leave */
    0xc3,                         /* ret */
};

static uint8_t memory[PAGES * 4096];
static uint64_t table[2 * 256];
static uint64_t seed = UINT64_C(0x9e3779b97f4a7c15);

static uint64_t random64(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}

static uint64_t random_pointer(void) {
    /* Mostly inside the four pages, often near a boundary. */
    const uint64_t page = GUEST + (random64() % PAGES) * 4096;
    const uint64_t offset = random64() & 1 ? 4096 - random64() % 40 : random64() % 4000;
    return page + offset;
}

static void randomize(UsirMachine *machine) {
    memset(machine, 0, sizeof *machine);
    for (unsigned i = 0; i < 32; ++i) machine->registers[i] = random64();
    machine->registers[6] = random_pointer(); /* rsi */
    machine->registers[7] = random_pointer(); /* rdi */
    machine->registers[12] = random64() % 8;
    machine->registers[4] = random_pointer(); /* rsp */
    machine->registers[5] = random_pointer(); /* rbp */
    machine->flags = random64() & 0x8d5;
    machine->defined_flags = 0x8d5;
    memset(table, 0, sizeof table);
    for (unsigned page = 0; page < PAGES + 1; ++page) {
        if (random64() % 8 == 0) continue; /* unmapped */
        const uint64_t guest = GUEST + (uint64_t)(page % PAGES) * 4096;
        const size_t slot = (size_t)(guest >> 12) & 255;
        table[2 * slot] = guest | 1;
        table[2 * slot + 1] = (uint64_t)(uintptr_t)(memory + (page % PAGES) * 4096) - guest;
    }
    machine->load_table = table;
}

static int same_state(const UsirMachine *a, const UsirMachine *b) {
    return !memcmp(a->registers, b->registers, sizeof a->registers) && a->flags == b->flags &&
           a->defined_flags == b->defined_flags && a->next_pc == b->next_pc &&
           a->exited == b->exited && a->side_exit_retired == b->side_exit_retired;
}

int main(void) {
    UsirProgram program = {0}, prefix = {0};
    SkrX64LiftResult lift, part;
    assert(skr_x64_lift_system_block_guest_loads(code, sizeof code, PC, 64, &program, &lift) ==
           USIR_STATUS_OK);
    assert(lift.bytes_consumed == sizeof code && lift.memory_access.width == 0);
    const size_t total = lift.instruction_count;
    assert(total == 15);
    /* A memory instruction that starts a block stays on the ordinary path. */
    assert(skr_x64_lift_system_block_guest_loads(code + 3, sizeof code - 3, PC + 3, 64, &prefix,
                                                 &part) == USIR_STATUS_OK);
    assert(part.instruction_count == 1 && part.end == SKR_X64_LIFT_MEMORY_INSTRUCTION);
    /* Without the option the block ends before the first load. */
    assert(skr_x64_lift_system_block(code, sizeof code, PC, 64, &prefix, &part) ==
           USIR_STATUS_OK);
    assert(part.instruction_count == 1);

#if defined(__aarch64__)
    SkrAarch64EmitResult emission;
    uint8_t *native = mmap(NULL, 16384, PROT_READ | PROT_WRITE | PROT_EXEC,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(native != MAP_FAILED);
    assert(skr_aarch64_emit_machine(&program, native, 16384, &emission) == SKR_AARCH64_EMIT_OK);
    __builtin___clear_cache((char *)native, (char *)native + emission.code_size);
    UsirStatus (*run)(UsirMachine *) = (UsirStatus (*)(UsirMachine *))(uintptr_t)native;
#endif

    /* Mostly canonical qwords, so RET both returns and leaves early. */
    for (size_t i = 0; i < sizeof memory; i += 8) {
        uint64_t word = random64();
        if (random64() % 4) word = (uint64_t)((int64_t)(word << 17) >> 17);
        memcpy(memory + i, &word, sizeof word);
    }
    unsigned long exits[32] = {0}, returned = 0, refused = 0;
    for (unsigned round = 0; round < 200000; ++round) {
        UsirMachine initial, whole;
        randomize(&initial);
        whole = initial;
        assert(usir_execute(&program, &whole, NULL) == USIR_STATUS_OK);
        const size_t retired = whole.side_exit_retired ? (size_t)whole.side_exit_retired : total;
        assert(retired >= 1 && retired <= total);
        ++exits[retired];
        if (retired == total) ++returned;
        if (retired == total - 1) ++refused;
#if defined(__aarch64__)
        UsirMachine emitted = initial;
        assert(run(&emitted) == USIR_STATUS_OK);
        assert(same_state(&emitted, &whole));
#endif
        /* The first `retired` instructions alone, with the same table, never
         * exit early and end in the same state. */
        assert(skr_x64_lift_system_block_guest_loads(code, sizeof code, PC, retired, &prefix,
                                                     &part) == USIR_STATUS_OK);
        assert(part.instruction_count == retired);
        UsirMachine expected = initial;
        assert(usir_execute(&prefix, &expected, NULL) == USIR_STATUS_OK);
        assert(!expected.side_exit_retired);
        if (retired < total) expected.side_exit_retired = retired;
        assert(expected.next_pc == whole.next_pc);
        assert(same_state(&expected, &whole));
    }
    /* Every load must have been the exit point, and whole blocks must occur. */
    static const unsigned loads[] = {1, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14};
    for (unsigned i = 0; i < sizeof loads / sizeof *loads; ++i) assert(exits[loads[i]]);
    assert(exits[total]);
    assert(!exits[2] && !exits[10]);
    assert(returned && refused);
    usir_program_free(&program);
    usir_program_free(&prefix);
    printf("x64 guest loads: passed (%lu whole, %lu left early)\n", exits[total],
           200000 - exits[total]);
    return 0;
}
