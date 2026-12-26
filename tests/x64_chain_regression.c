// SPDX-License-Identifier: GPL-3.0-or-later
/* Block chaining: translated blocks follow one another inside a guest page
 * without returning to the runner. A random page of small branching blocks,
 * some of which rewrite bytes of others, must leave the same machine under the
 * chaining native runner as under the reference one, at every budget. */
#include "skrillex/usir.h"
#define usir_program_init(program) \
    assert(usir_program_init_borrowed((program), (UsirInstruction[1024]){0}, \
           1024, (UsirType[4097]){0}, 4096) == USIR_STATUS_OK)
#define main owning_paged_regression_main
#include "x64_paged_regression.c"
#undef main
#undef usir_program_init
#include "x64_native_fixed_cache.h"

extern uint64_t skr_x64_chain_hops;

enum { BLOCKS = 90, STRIDE = 44, ROUNDS = 24, SEEDS = 40 };

static uint32_t random_state;
static unsigned draw(unsigned bound)
{
    random_state = random_state * 1664525u + 1013904223u;
    return (random_state >> 8) % bound;
}

static void put32(uint8_t *at, uint32_t value)
{
    for (unsigned byte = 0; byte < 4; ++byte) at[byte] = (uint8_t)(value >> (8 * byte));
}

static const uint8_t registers[] = {0, 1, 2, 3, 5, 6, 7};
static unsigned any_register(void) { return registers[draw(sizeof registers)]; }

/* init_fixture() maps the code frames read-only; here the first is writable. */
static void init_writable_code(Fixture *fixture)
{
    memset(fixture, 0, sizeof *fixture);
    fixture->config = (SkrX64MmuConfig){.cr3 = TABLE_PA, .physical_address_bits = 48,
                                        .write_protect = 1, .nx_enabled = 1};
    for (unsigned level = 0; level < 3; ++level)
        put_entry(fixture, level, CODE_VA,
                  (TABLE_PA + (level + 1) * PAGE) | PTE_PRESENT | PTE_WRITE | PTE_USER);
    put_entry(fixture, 3, CODE_VA, CODE_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER);
    put_entry(fixture, 3, DATA_VA, DATA_PA0 | PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_NX);
    assert(skr_machine_map_ram(&fixture->machine, TABLE_PA, fixture->tables,
                               sizeof fixture->tables,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, CODE_PA0, fixture->code[0], PAGE,
               SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&fixture->machine, DATA_PA0, fixture->data[0], PAGE,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
}

static void build(Fixture *fixture)
{
    init_writable_code(fixture);
    uint8_t *page = fixture->code[0];
    size_t patchable[BLOCKS];
    unsigned patches = 0;
    for (unsigned b = 0; b < BLOCKS; ++b) { /* every block: add r, imm8 first or later */
        patchable[b] = b * STRIDE + 3;
        ++patches;
    }
    for (unsigned b = 0; b < BLOCKS; ++b) {
        size_t at = b * STRIDE;
        page[at++] = 0x48; page[at++] = 0x83; page[at++] = (uint8_t)(0xc0 | any_register());
        page[at++] = (uint8_t)(1 + draw(100));
        const unsigned extra = draw(4);
        for (unsigned i = 0; i < extra && at < b * STRIDE + 20; ++i) {
            const unsigned r = any_register(), s = any_register();
            const unsigned kind = draw(12);
            if (kind < 5) { /* add, sub, xor, cmp, test r, s */
                static const uint8_t opcode[] = {0x01, 0x29, 0x31, 0x39, 0x85};
                page[at++] = 0x48; page[at++] = opcode[kind];
                page[at++] = (uint8_t)(0xc0 | s << 3 | r);
            } else if (kind < 7) { /* inc or dec r */
                page[at++] = 0x48; page[at++] = 0xff;
                page[at++] = (uint8_t)((kind == 5 ? 0xc0 : 0xc8) | r);
            } else if (kind < 9) { /* mov r, [rip+data] or mov [rip+data], r */
                page[at++] = 0x48; page[at++] = kind == 7 ? 0x8b : 0x89;
                page[at++] = (uint8_t)(0x05 | r << 3);
                put32(page + at, (uint32_t)(2 * PAGE + 8 * draw(64) - (at + 4)));
                at += 4;
            } else if (kind == 9 && draw(3) == 0 && patches) {
                /* mov [rip+imm of another block], bl: self-modifying code */
                page[at++] = 0x88; page[at++] = 0x1d;
                put32(page + at, (uint32_t)(patchable[draw(BLOCKS)] - (at + 4)));
                at += 4;
            }
        }
        const unsigned end = draw(5);
        const size_t target = draw(BLOCKS) * STRIDE;
        const size_t next = (b + 1) % BLOCKS * STRIDE;
        if (end < 4) { /* jcc target; jmp next */
            static const uint8_t condition[] = {0x82, 0x83, 0x84, 0x85, 0x88, 0x89};
            page[at++] = 0x0f; page[at++] = condition[draw(6)];
            put32(page + at, (uint32_t)(target - (at + 4))); at += 4;
        }
        page[at++] = 0xe9;
        put32(page + at, (uint32_t)(next - (at + 4))); at += 4;
        assert(at <= (b + 1) * STRIDE);
    }
}

typedef struct Sample {
    uint64_t registers[16], rip, rflags, instructions;
    uint8_t code[PAGE], data[512];
} Sample;

static void run_schedule(SkrX64FixedCacheSession *session, unsigned seed, Sample samples[ROUNDS])
{
    static Fixture fixture;
    random_state = seed * 2654435761u + 1;
    build(&fixture);
    SkrX64Lapic lapic = {0};
    assert(skr_x64_lapic_map(&lapic, &fixture.machine, SKR_X64_LAPIC_BASE) == SKR_MACHINE_OK);
    const SkrX64SystemConfig system = {.idt = {.cs = 8, .ss = 16}, .lapic = &lapic};
    SkrX64SystemState state = {.rip = CODE_VA,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED,
        .defined_flags = SKR_X64_SYSTEM_DEFINED_FLAGS};
    state.registers[4] = DATA_VA + PAGE;
    for (unsigned round = 0; round < ROUNDS; ++round) {
        /* Long rounds chain; short ones stop inside what would be a chain. */
        const size_t budget = round % 3 == 2 ? 1 + draw(300) : 4200 + draw(20000);
        SkrX64RunResult result;
        const SkrX64RunStatus status = session
            ? skr_x64_fixed_session_run(session, &fixture.machine, &fixture.config,
                  &system, CODE_VA, 2 * PAGE, &state, budget, &result)
            : skr_x64_run_system(&fixture.machine, &fixture.config, &system,
                  CODE_VA, 2 * PAGE, &state, budget, SKR_X64_RUN_REFERENCE, &result);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED || result.instructions != budget) {
            fprintf(stderr, "%s seed %u round %u: status %d, %llu of %zu\n", session ? "native" : "reference", seed, round,
                    (int)status, (unsigned long long)result.instructions, budget);
            assert(0);
        }
        Sample *sample = &samples[round];
        memcpy(sample->registers, state.registers, sizeof sample->registers);
        sample->rip = state.rip;
        sample->rflags = state.rflags;
        sample->instructions = result.instructions;
        memcpy(sample->code, fixture.code[0], PAGE);
        memcpy(sample->data, fixture.data[0], sizeof sample->data);
    }
}

int main(void)
{
    static Sample reference[ROUNDS], native[ROUNDS];
    SkrX64FixedCacheSession session = {0};
    assert(skr_x64_fixed_session_begin(&session));
    for (unsigned seed = 0; seed < SEEDS; ++seed) {
        memset(reference, 0, sizeof reference);
        memset(native, 0, sizeof native);
        run_schedule(NULL, seed, reference);
        run_schedule(&session, seed, native);
        for (unsigned round = 0; round < ROUNDS; ++round)
            if (memcmp(&native[round], &reference[round], sizeof native[round])) {
                fprintf(stderr, "seed %u round %u differs: rip %llx / %llx\n", seed, round,
                        (unsigned long long)native[round].rip,
                        (unsigned long long)reference[round].rip);
                return 1;
            }
    }
    assert(skr_x64_fixed_session_end(&session));
    assert(skr_x64_chain_hops > 10000);
    printf("Block chaining: %d programs, %llu blocks entered from a block PASS\n",
           (int)SEEDS, (unsigned long long)skr_x64_chain_hops);
    return 0;
}
