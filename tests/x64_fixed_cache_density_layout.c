/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real AArch64 emission and cache metadata, with no generated-code execution.
 * The controlled PC sequence is not a captured Linux boot trace. */
#include "x64_native_fixed_cache.h"
#include "skrillex/aarch64_emit.h"
#ifdef SKR_X64_FIXED_CACHE_DENSE
#include "x64_native_fixed_cache_dense.h"
#endif
#include <assert.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#ifdef NDEBUG
#error assertions are required for the density gate
#endif

enum { ARENA_BYTES = 8 * 1024 * 1024, OLD_CAPACITY = 64 * 1024 };
#ifdef SKR_X64_FIXED_CACHE_DENSE
#define SLOT_BYTES SKR_X64_FIXED_CACHE_SLOT_BYTES
#define GEOMETRY "dense"
#else
#define SLOT_BYTES OLD_CAPACITY
#define GEOMETRY "wide"
_Static_assert(SKR_X64_FIXED_CACHE_SLOTS == 128, "default geometry invariant");
#endif
typedef struct Lifted {
    UsirProgram program;
    UsirInstruction instructions[1024];
    UsirType types[4096];
    SkrX64LiftResult lift;
    uint8_t bytes[258];
    size_t size;
} Lifted;
static size_t emission_calls;
SkrAarch64EmitStatus __real_skr_aarch64_emit_machine(const UsirProgram *,
    uint8_t *, size_t, SkrAarch64EmitResult *);
SkrAarch64EmitStatus __wrap_skr_aarch64_emit_machine(const UsirProgram *p,
    uint8_t *code, size_t capacity, SkrAarch64EmitResult *e)
{
    ++emission_calls;
    return __real_skr_aarch64_emit_machine(p, code, capacity, e);
}
static void init_program(Lifted *p)
{
    assert(usir_program_init_borrowed(&p->program, p->instructions, 1024,
                                     p->types, 4096) == USIR_STATUS_OK);
}
static void prepare(Lifted *p, unsigned adds, uint64_t pc)
{
    init_program(p);
    assert(adds <= 60);
    for (unsigned i = 0; i < adds; ++i)
        memcpy(p->bytes + 4 * i, (uint8_t[]){0x48,0x83,0xc0,1}, 4);
    p->bytes[4 * adds] = 0xeb; p->bytes[4 * adds + 1] = 0;
    p->size = 4 * adds + 2;
    assert(skr_x64_lift_block_limit(p->bytes, p->size, pc, 64,
                                   &p->program, &p->lift) == USIR_STATUS_OK);
}
static void bytes_equal(const uint8_t *p, size_t count, uint8_t value)
{
    for (size_t i = 0; i < count; ++i) assert(p[i] == value);
}
static uint64_t ns(void)
{
    struct timespec t; assert(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}
static void emission_bounds(uint8_t *arena)
{
    Lifted p;
    uint8_t expected[OLD_CAPACITY];
    const unsigned counts[] = {0,1,9,10,12,30};
    for (size_t n = 0; n < sizeof counts / sizeof *counts; ++n) {
        prepare(&p, counts[n], 0x1000);
        SkrAarch64EmitResult e, wide;
        assert(skr_aarch64_emit_machine(&p.program, expected, sizeof expected,
                                        &wide) == SKR_AARCH64_EMIT_OK);
        const size_t indices[] = {0, SKR_X64_FIXED_CACHE_SLOTS - 1};
        for (size_t j = 0; j < 2; ++j) {
            memset(arena, 0xa5, ARENA_BYTES);
            uint8_t *code = arena + indices[j] * SLOT_BYTES;
#ifdef SKR_X64_FIXED_CACHE_DENSE
            assert(skr_x64_dense_emit(&p.program, arena, indices[j], &code,
                                      &e) == SKR_AARCH64_EMIT_OK);
            assert(code == arena + (wide.code_size > SLOT_BYTES ?
                   SKR_X64_DENSE_OVERFLOW_OFFSET : indices[j] * SLOT_BYTES));
#else
            assert(skr_aarch64_emit_machine(&p.program, code, SLOT_BYTES,
                                            &e) == SKR_AARCH64_EMIT_OK);
#endif
            assert(e.code_size == wide.code_size &&
                   !memcmp(code, expected, e.code_size));
            size_t begin = (size_t)(code - arena), end = begin + e.code_size;
            assert(end <= ARENA_BYTES);
            bytes_equal(arena, begin, 0xa5);
            bytes_equal(arena + end, ARENA_BYTES - end, 0xa5);
        }
    }
#ifdef SKR_X64_FIXED_CACHE_DENSE
    /* A valid USIR program above the old 64 KiB ceiling: both paths refuse
     * before writing. It is not claimed to be one liftable x86 block. */
    init_program(&p);
    UsirValue address = usir_emit_value(&p.program, USIR_OP_CONSTANT,
        usir_type_integer(64), NULL, 0, 0, 0);
    UsirValue value = usir_emit_value(&p.program, USIR_OP_CONSTANT,
        usir_type_integer(64), NULL, 0, 1, 0);
    assert(address && value);
    const UsirValue inputs[] = {address, value};
    for (unsigned i = 0; i < 500; ++i)
        assert(usir_emit_effect(&p.program, USIR_OP_STORE, inputs, 2, 0, 0) == USIR_STATUS_OK);
    assert(usir_emit_effect(&p.program, USIR_OP_DISPATCH, &address, 1, 0, 0) == USIR_STATUS_OK);
    memset(arena, 0xa5, ARENA_BYTES); memset(expected, 0x5a, sizeof expected);
    SkrAarch64EmitResult e, wide;
    uint8_t *code = NULL;
    assert(skr_aarch64_emit_machine(&p.program, expected, sizeof expected, &wide) ==
           SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL);
    assert(wide.code_size > OLD_CAPACITY);
    assert(skr_x64_dense_emit(&p.program, arena, 0, &code, &e) ==
           SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL && e.code_size == wide.code_size);
    bytes_equal(arena, ARENA_BYTES, 0xa5); bytes_equal(expected, sizeof expected, 0x5a);
    assert(skr_x64_dense_emit(&p.program, arena, SIZE_MAX, &code, &e) == SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    assert(skr_x64_dense_emit(&p.program, NULL, 0, &code, &e) == SKR_AARCH64_EMIT_INVALID_ARGUMENT);
    bytes_equal(arena, ARENA_BYTES, 0xa5);
    skr_x64_dense_reset(arena);
    bytes_equal(arena, SKR_X64_DENSE_METADATA_OFFSET, 0xa5);
    bytes_equal(arena + SKR_X64_DENSE_METADATA_OFFSET,
        SKR_X64_DENSE_METADATA_BYTES + SKR_X64_FIXED_CACHE_SETS, 0);
    bytes_equal(arena + SKR_X64_DENSE_TOTAL_BYTES,
        ARENA_BYTES - SKR_X64_DENSE_TOTAL_BYTES, 0xa5);
    SkrX64FixedCacheEntry *entries = skr_x64_dense_entries(arena);
    assert((uintptr_t)entries % _Alignof(SkrX64FixedCacheEntry) == 0);
    prepare(&p, 12, 0x1000);
    skr_x64_fixed_cache_publish(entries, 0x1000, p.bytes, p.size, 64, 1,
                               &p.lift, SLOT_BYTES + 4);
    assert(!entries[0].code_size);
    bytes_equal((uint8_t *)(entries + 1),
        (SKR_X64_FIXED_CACHE_SLOTS - 1) * sizeof *entries, 0);
    printf("Fixed cache dense layout: %u bytes total, %u x %u, %u overflow, disjoint bounds: PASS\n",
        SKR_X64_DENSE_TOTAL_BYTES, SKR_X64_FIXED_CACHE_SLOTS, SLOT_BYTES,
        SKR_X64_DENSE_OVERFLOW_BYTES);
#else
    puts("Fixed cache wide layout: 128 x 65536, unchanged 8 MiB: PASS");
#endif
}
static void capacity_model(uint8_t *arena)
{
    enum { PCS = 384, ROUNDS = 16 };
    memset(arena, 0xa5, ARENA_BYTES);
#ifdef SKR_X64_FIXED_CACHE_DENSE
    skr_x64_dense_reset(arena);
    SkrX64FixedCacheEntry *entries = skr_x64_dense_entries(arena);
    uint8_t *victims = skr_x64_dense_victims(arena);
#else
    static SkrX64FixedCacheEntry entries[SKR_X64_FIXED_CACHE_SLOTS];
    static uint8_t victims[SKR_X64_FIXED_CACHE_SETS];
#endif
    size_t hits = 0; emission_calls = 0;
    Lifted p;
    const uint8_t bytes[] = {0x48,0x83,0xc0,1,0xeb,0};
    uint64_t started = ns();
    for (unsigned round = 0; round < ROUNDS; ++round) {
        for (unsigned i = 0; i < PCS; ++i) {
            uint64_t pc = UINT64_C(0x50000000) + 16 * i;
            int hit;
            SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(entries,
                victims, pc, bytes, sizeof bytes, 64, 1, &hit);
            if (hit) ++hits;
            else {
                entry->code_size = 0;
                prepare(&p, 1, pc);
                size_t index = (size_t)(entry - entries);
                uint8_t *code = arena + index * SLOT_BYTES;
                SkrAarch64EmitResult e;
#ifdef SKR_X64_FIXED_CACHE_DENSE
                assert(skr_x64_dense_emit(&p.program, arena, index, &code, &e) == SKR_AARCH64_EMIT_OK);
#else
                assert(skr_aarch64_emit_machine(&p.program, code, SLOT_BYTES, &e) == SKR_AARCH64_EMIT_OK);
#endif
                assert(e.code_size <= SLOT_BYTES);
                skr_x64_fixed_cache_publish(entry, pc, bytes, sizeof bytes, 64, 1, &p.lift, e.code_size);
            }
            skr_x64_fixed_cache_touch(entries, victims, entry);
        }
    }
    uint64_t elapsed = ns() - started;
    size_t measured_emissions = emission_calls;
#ifdef SKR_X64_FIXED_CACHE_DENSE
    assert(hits == PCS * (ROUNDS - 1) && measured_emissions == PCS);
#else
    assert(hits == 0 && measured_emissions == PCS * ROUNDS);
#endif
    size_t resident = 0; uint8_t expected[OLD_CAPACITY];
    for (size_t i = 0; i < SKR_X64_FIXED_CACHE_SLOTS; ++i) {
        if (!entries[i].code_size) continue;
        ++resident; prepare(&p, 1, entries[i].pc);
        SkrAarch64EmitResult e;
        assert(skr_aarch64_emit_machine(&p.program, expected, sizeof expected, &e) == SKR_AARCH64_EMIT_OK);
        assert(e.code_size == entries[i].code_size);
        assert(!memcmp(arena + i * SLOT_BYTES, expected, e.code_size));
        bytes_equal(arena + i * SLOT_BYTES + e.code_size, SLOT_BYTES - e.code_size, 0xa5);
    }
    printf("{\"host_model\":\"%s\",\"blocks\":%u,\"hits\":%zu,\"emitter_calls\":%zu,\"resident\":%zu,\"elapsed_ns\":%llu}\n",
           GEOMETRY, PCS * ROUNDS, hits, measured_emissions, resident, (unsigned long long)elapsed);
    printf("Fixed cache density host model %s: emitted-byte identity and capacity: PASS\n", GEOMETRY);
}
int main(void)
{
    long page = sysconf(_SC_PAGESIZE);
    assert(page > 0 && ARENA_BYTES % (size_t)page == 0);
    size_t bytes = ARENA_BYTES + 2 * (size_t)page;
    uint8_t *mapping = mmap(NULL, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(mapping != MAP_FAILED);
    uint8_t *arena = mapping + page;
    assert((uintptr_t)arena % 4096 == 0);
    assert(mprotect(arena, ARENA_BYTES, PROT_READ | PROT_WRITE) == 0);
    emission_bounds(arena); capacity_model(arena);
    assert(munmap(mapping, bytes) == 0);
    return 0;
}
