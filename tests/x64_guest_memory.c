/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Memory accesses kept inside a block (docs/perf/MEMORY-IN-BLOCKS.md): a block
 * that leaves before instruction k must hold exactly the state and memory of the
 * first k instructions, and on AArch64 the emitted code must agree with
 * usir_execute(). */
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
/* The block's own code lies inside the last data page, so stores can reach it. */
#define PC (GUEST + 3 * 4096 + 0x200)

static const uint8_t reads[] = {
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

static const uint8_t writes[] = {
    0x48, 0x01, 0xd8,                         /* add rax, rbx */
    0x48, 0x89, 0x06,                         /* mov [rsi], rax */
    0x89, 0x56, 0x08,                         /* mov [rsi+8], edx */
    0x66, 0x44, 0x89, 0x46, 0x0c,             /* mov [rsi+12], r8w */
    0x44, 0x88, 0x4e, 0x0f,                   /* mov [rsi+15], r9b */
    0x48, 0xc7, 0x07, 0x78, 0x56, 0x34, 0x92, /* mov qword [rdi], -0x6dcba988 */
    0x0f, 0x94, 0x47, 0x09,                   /* sete [rdi+9] */
    0x48, 0x8b, 0x0e,                         /* mov rcx, [rsi] */
    0x55,                                     /* push rbp */
    0x41, 0x54,                               /* push r12 */
    0x5a,                                     /* pop rdx */
    0x54,                                     /* push rsp */
    0xe8, 0x00, 0x01, 0x00, 0x00,             /* call +0x100 */
};

static uint8_t memory[PAGES * 4096], before[PAGES * 4096], after[PAGES * 4096];
static uint64_t load_table[2 * 256], store_table[2 * 256];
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

static void fill_table(uint64_t *table) {
    memset(table, 0, sizeof load_table);
    for (unsigned page = 0; page < PAGES + 1; ++page) {
        if (random64() % 8 == 0) continue; /* unmapped */
        const uint64_t guest = GUEST + (uint64_t)(page % PAGES) * 4096;
        const size_t slot = (size_t)(guest >> 12) & 255;
        table[2 * slot] = USIR_TLB_TAG(guest);
        table[2 * slot + 1] = (uint64_t)(uintptr_t)(memory + (page % PAGES) * 4096) - guest;
    }
}

static unsigned long refills;
/* Serves every other page, declines the rest, and leaves junk in every register
 * a call may clobber so a block that relied on one is caught. */
static uint64_t test_miss(void *context, uint64_t address, unsigned info) {
    const unsigned bytes = info & 0xffu;
    uint64_t host = 0;
    if (context == memory && address - GUEST < PAGES * 4096u && (address & 0xfff) + bytes <= 4096u &&
        !((address >> 12) & 1)) {
        host = (uint64_t)(uintptr_t)memory + (address - GUEST);
        ++refills;
    }
#if defined(__aarch64__)
    __asm__ volatile("mov x1,#-1\n mov x2,#-1\n mov x3,#-1\n mov x8,#-1\n mov x9,#-1\n"
                     "mov x10,#-1\n mov x11,#-1\n mov x12,#-1\n mov x13,#-1\n mov x14,#-1\n"
                     "mov x15,#-1\n mov x16,#-1\n mov x17,#-1\n cmp x1,#0\n"
                     ::: "x1", "x2", "x3", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
                     "x16", "x17", "cc");
#endif
    return host;
}

static void randomize(UsirMachine *machine) {
    memset(machine, 0, sizeof *machine);
    for (unsigned i = 0; i < 32; ++i) machine->registers[i] = random64();
    machine->registers[4] = random_pointer(); /* rsp */
    machine->registers[5] = random_pointer(); /* rbp */
    machine->registers[6] = random_pointer(); /* rsi */
    machine->registers[7] = random_pointer(); /* rdi */
    machine->registers[12] = random64() % 8;
    machine->flags = random64() & 0x8d5;
    machine->defined_flags = 0x8d5;
    fill_table(load_table);
    fill_table(store_table);
    machine->load_table = load_table;
    machine->store_table = store_table;
    if (random64() & 1) {
        machine->miss_context = memory;
        machine->miss_handler = test_miss;
    }
}

static int same_state(const UsirMachine *a, const UsirMachine *b) {
    return !memcmp(a->registers, b->registers, sizeof a->registers) && a->flags == b->flags &&
           a->defined_flags == b->defined_flags && a->next_pc == b->next_pc &&
           a->exited == b->exited && a->side_exit_retired == b->side_exit_retired;
}

typedef UsirStatus (*Native)(UsirMachine *);

static Native emit(const UsirProgram *program) {
#if defined(__aarch64__)
    SkrAarch64EmitResult emission;
    uint8_t *native = mmap(NULL, 16384, PROT_READ | PROT_WRITE | PROT_EXEC,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(native != MAP_FAILED);
    assert(skr_aarch64_emit_machine(program, native, 16384, &emission) == SKR_AARCH64_EMIT_OK);
    __builtin___clear_cache((char *)native, (char *)native + emission.code_size);
    return (Native)(uintptr_t)native;
#else
    (void)program;
    return NULL;
#endif
}

/* exits: bit k set if some run must leave after k instructions, clear if none may. */
static void check(const uint8_t *code, size_t size, size_t total, uint64_t exits) {
    UsirProgram program = {0}, prefix = {0};
    SkrX64LiftResult lift, part;
    assert(skr_x64_lift_system_block_guest_memory(code, size, PC, 64, &program, &lift) ==
           USIR_STATUS_OK);
    assert(lift.bytes_consumed == size && lift.memory_access.width == 0);
    assert(lift.instruction_count == total);
    const Native run = emit(&program);
    unsigned long seen[65] = {0};
    for (unsigned round = 0; round < 100000; ++round) {
        for (size_t i = 0; i < sizeof memory; i += 8) {
            if (round % 64 && i % 512) continue;
            uint64_t word = random64();
            /* Mostly canonical qwords, so RET both returns and leaves early. */
            if (random64() % 4) word = (uint64_t)((int64_t)(word << 17) >> 17);
            memcpy(memory + i, &word, sizeof word);
        }
        UsirMachine initial, whole;
        randomize(&initial);
        memcpy(before, memory, sizeof memory);
        whole = initial;
        assert(usir_execute(&program, &whole, NULL) == USIR_STATUS_OK);
        memcpy(after, memory, sizeof memory);
        const size_t retired = whole.side_exit_retired ? (size_t)whole.side_exit_retired : total;
        assert(retired >= 1 && retired <= total);
        ++seen[retired];
        if (run) {
            memcpy(memory, before, sizeof memory);
            UsirMachine emitted = initial;
            assert(run(&emitted) == USIR_STATUS_OK);
            assert(same_state(&emitted, &whole));
            assert(!memcmp(memory, after, sizeof memory));
        }
        /* The first `retired` instructions alone, with the same tables, never
         * exit early and end in the same state and memory. */
        memcpy(memory, before, sizeof memory);
        assert(skr_x64_lift_system_block_guest_memory(code, size, PC, retired, &prefix, &part) ==
               USIR_STATUS_OK);
        assert(part.instruction_count == retired);
        UsirMachine expected = initial;
        assert(usir_execute(&prefix, &expected, NULL) == USIR_STATUS_OK);
        assert(!expected.side_exit_retired);
        if (retired < total) expected.side_exit_retired = retired;
        assert(same_state(&expected, &whole));
        assert(!memcmp(memory, after, sizeof memory));
    }
    for (size_t k = 1; k < total; ++k) assert(!seen[k] == !((exits >> k) & 1));
    assert(seen[total]);
    usir_program_free(&program);
    usir_program_free(&prefix);
}

/* A store that would touch the block's own bytes leaves before itself. */
static void check_code_guard(void) {
    static const uint8_t code[] = {0x48, 0x01, 0xd8, 0x48, 0x89, 0x06}; /* add; mov [rsi],rax */
    static const struct { int64_t from_start; int leaves; } cases[] = {
        {-8, 0}, {-7, 1}, {-1, 1}, {0, 1}, {3, 1}, {959, 1}, {960, 0}, {-0x100, 0},
    };
    UsirProgram program = {0};
    SkrX64LiftResult lift;
    assert(skr_x64_lift_system_block_guest_memory(code, sizeof code, PC, 64, &program, &lift) ==
           USIR_STATUS_OK);
    assert(lift.instruction_count == 2);
    const Native run = emit(&program);
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        for (int native = 0; native < (run ? 2 : 1); ++native) {
            UsirMachine machine = {0};
            const uint64_t page = PC & ~UINT64_C(0xfff);
            memset(store_table, 0, sizeof store_table);
            store_table[2 * ((page >> 12) & 255)] = USIR_TLB_TAG(page);
            store_table[2 * ((page >> 12) & 255) + 1] =
                (uint64_t)(uintptr_t)(memory + 3 * 4096) - page;
            machine.store_table = store_table;
            machine.registers[6] = PC + (uint64_t)cases[i].from_start;
            assert((native ? run(&machine) : usir_execute(&program, &machine, NULL)) ==
                   USIR_STATUS_OK);
            assert(machine.side_exit_retired == (cases[i].leaves ? 1u : 0u));
            assert(machine.next_pc == PC + (cases[i].leaves ? 3 : 6));
        }
    }
    usir_program_free(&program);
}

static uint64_t bits(const unsigned *list, size_t count) {
    uint64_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= UINT64_C(1) << list[i];
    return value;
}

int main(void) {
    UsirProgram program = {0};
    SkrX64LiftResult part;
    /* A memory instruction that starts a block stays on the ordinary path. */
    assert(skr_x64_lift_system_block_guest_memory(reads + 3, sizeof reads - 3, PC, 64, &program,
                                                  &part) == USIR_STATUS_OK);
    assert(part.instruction_count == 1 && part.end == SKR_X64_LIFT_MEMORY_INSTRUCTION);
    /* Without the option the block ends before the first load. */
    assert(skr_x64_lift_system_block(reads, sizeof reads, PC, 64, &program, &part) ==
           USIR_STATUS_OK);
    assert(part.instruction_count == 1);
    usir_program_free(&program);

    static const unsigned read_exits[] = {1, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14};
    check(reads, sizeof reads, 15, bits(read_exits, sizeof read_exits / sizeof *read_exits));
    static const unsigned write_exits[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12};
    check(writes, sizeof writes, 13, bits(write_exits, sizeof write_exits / sizeof *write_exits));
    check_code_guard();
    assert(refills);
    printf("x64 guest memory: passed (%lu refills)\n", refills);
    return 0;
}
