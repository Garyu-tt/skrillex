// SPDX-License-Identifier: GPL-3.0-or-later
/* The packed fixed cache keeps each block's code and identifying guest bytes
 * in one ring. Run far more blocks than it holds, patch guest code between
 * calls, and require the native runner to agree with the reference one. */
#include "skrillex/usir.h"
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"

enum { BLOCKS = 300, ROUNDS = 40, CHUNK = 4000, BLOCK_AT = PAGE, HOT_AT = PAGE + 0xf00 };

static void put_rel32(uint8_t *at, size_t from_end, size_t target)
{
    const uint32_t value = (uint32_t)((int64_t)target - (int64_t)from_end);
    for (unsigned byte = 0; byte < 4; ++byte) at[byte] = (uint8_t)(value >> (8 * byte));
}

static void set_immediate(Fixture *fixture, unsigned block, uint32_t value)
{
    uint8_t *at = fixture->code[1] + 8 * block + 2;
    for (unsigned byte = 0; byte < 4; ++byte) at[byte] = (uint8_t)(value >> (8 * byte));
}

/* main: { call block[i]; call hot }...; jmp main
 * block[i]: add rax, imm32; ret        hot: add rbx, 1; ret */
static void build(Fixture *fixture)
{
    init_fixture(fixture);
    uint8_t *main_page = fixture->code[0];
    size_t at = 0;
    for (unsigned i = 0; i < BLOCKS; ++i) {
        main_page[at] = 0xe8;
        put_rel32(main_page + at + 1, at + 5, BLOCK_AT + 8 * i);
        at += 5;
        main_page[at] = 0xe8;
        put_rel32(main_page + at + 1, at + 5, HOT_AT);
        at += 5;
        uint8_t *block = fixture->code[1] + 8 * i;
        block[0] = 0x48; block[1] = 0x05; block[6] = 0xc3;
        set_immediate(fixture, i, i + 1);
    }
    main_page[at] = 0xe9;
    put_rel32(main_page + at + 1, at + 5, 0);
    const uint8_t hot[] = {0x48, 0x83, 0xc3, 0x01, 0xc3};
    memcpy(fixture->code[1] + (HOT_AT - BLOCK_AT), hot, sizeof hot);
}

typedef struct Sample {
    uint64_t rax, rbx, rsp, rip;
} Sample;

static uint64_t hits, misses;

static void run_schedule(SkrX64FixedCacheSession *session, Sample samples[ROUNDS])
{
    static Fixture fixture;
    build(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    SkrX64SystemState state = {.rip = CODE_VA,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
    state.registers[4] = DATA_VA + PAGE;
    for (unsigned round = 0; round < ROUNDS; ++round) {
        /* Same PCs, new bytes: some blocks are hot in the cache right now. */
        set_immediate(&fixture, (round * 37) % BLOCKS, 100000 + round);
        set_immediate(&fixture, round % 3, 200000 + round);
        /* The hot block is cached in every geometry: `add rbx, imm8`. */
        fixture.code[1][HOT_AT - BLOCK_AT + 3] = (uint8_t)(1 + round % 5);
        SkrX64RunResult result;
        const SkrX64RunStatus status = session
            ? skr_x64_fixed_session_run(session, &fixture.machine, &fixture.config,
                  &system, CODE_VA, 2 * PAGE, &state, CHUNK, &result)
            : skr_x64_run_system(&fixture.machine, &fixture.config, &system,
                  CODE_VA, 2 * PAGE, &state, CHUNK, SKR_X64_RUN_REFERENCE, &result);
        assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED && result.instructions == CHUNK);
        samples[round] = (Sample){state.registers[0], state.registers[3],
                                  state.registers[4], state.rip};
#ifdef SKR_DIAGNOSTIC_FIXED_CACHE
        if (session) {
            hits += result.fixed_cache.hit_prefix + result.fixed_cache.hit_full;
            misses += result.fixed_cache.misses;
        }
#endif
    }
}

int main(void)
{
    static Sample reference[ROUNDS], native[ROUNDS];
    run_schedule(NULL, reference);
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    run_schedule(&session, native);
    assert(skr_x64_fixed_session_end(&session));
    for (unsigned round = 0; round < ROUNDS; ++round)
        assert(!memcmp(&native[round], &reference[round], sizeof native[round]));
    printf("Packed fixed cache: %d slots, hits=%llu misses=%llu PASS\n",
           (int)SKR_X64_FIXED_CACHE_SLOTS, (unsigned long long)hits,
           (unsigned long long)misses);
    return 0;
}
