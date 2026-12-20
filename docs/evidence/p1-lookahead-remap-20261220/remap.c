/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Warm a memory boundary, then replace the following executable leaf. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#undef SKR_X64_PREFIX_FIXTURE_ONLY
#include "replay_installed1280.h"

#if !defined(SKR_DIAGNOSTIC_TRACK_OS_XMM) || !defined(SKR_DIAGNOSTIC_X87_SOFTFLOAT) || \
    !defined(SKR_DIAGNOSTIC_SSE_SOFTFLOAT) || !defined(SKR_DIAGNOSTIC_SSE_UNMASKED) || \
    !defined(SKR_DIAGNOSTIC_PROBE_AMD64_V1) || !defined(SKR_X64_SYSTEM_CANONICAL_PAIR) || \
    !defined(SKR_DIAGNOSTIC_FIXED_CACHE) || !defined(SKR_X64_FIXED_CACHE_DENSE)
#error requires the Native14 hosted CPU and cache configuration
#endif
_Static_assert(SKR_X64_FIXED_CACHE_WAYS == 2 && SKR_X64_FIXED_CACHE_SLOTS == 1536 &&
               SKR_X64_FIXED_CACHE_WINDOW == 960, "dense two-way geometry");

#ifdef SKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD
enum { ahead = 1 };
#else
enum { ahead = 0 };
#endif

#define HI UINT64_C(0xffff800000000000)
#define MAP (PTE_PRESENT | PTE_USER)
#define SPAN (UINT64_C(1) << 47)
enum Mode { INSIDE, OUTSIDE, REPLACE_DURING_POLL, NX_DURING_POLL, ONE };
static const char *names[] = {"last-probe-byte", "first-tail-byte", "late-modrm", "late-nx", "tight"};

typedef struct Route {
    Fixture *fixture;
    uint64_t page;
    unsigned polls;
    enum Mode mode;
} Route;

static void observe(void *context, SkrX64Lapic *lapic)
{
    Route *r = context;
    assert(lapic);
    if (++r->polls != 2) return;
    /* INC retired. The speculative decode must not have marked the following
     * page accessed, even though its first fifteen bytes may have been read. */
    assert(leaf_ad(r->fixture, r->page - PAGE) == PTE_ACCESSED);
    assert(!leaf_ad(r->fixture, r->page));
    if (r->mode == REPLACE_DURING_POLL || r->mode == NX_DURING_POLL) {
        uint64_t extra = r->mode == NX_DURING_POLL ? PTE_NX : 0;
        put_entry(r->fixture, 3, r->page, REPLACEMENT_PA | MAP | extra);
    }
}

static SkrX64RunStatus execute(Pair *p, SkrX64SystemState start, size_t budget)
{
    SkrX64SystemState ref = start;
    SkrX64RunResult other;
    p->state = start;
    executable_bytes = executable_spans = 0;
    SkrX64RunStatus status = skr_x64_fixed_session_run(&p->session, &p->native.machine,
        &p->native.config, &p->native_system, 0, SPAN, &p->state, budget, &p->result);
    p->fetched = executable_bytes;
    assert(skr_x64_run_system(&p->reference.machine, &p->reference.config, &p->reference_system,
        0, SPAN, &ref, budget, SKR_X64_RUN_REFERENCE, &other) == status);
    assert(p->result.instructions == other.instructions && p->result.guest_pc == other.guest_pc);
    assert(p->result.mmu_status == other.mmu_status && p->result.memory_address == other.memory_address);
    assert(p->result.mmu.linear_address == other.mmu.linear_address &&
           p->result.mmu.page_fault_error == other.mmu.page_fault_error);
    assert(p->state.rip == ref.rip && p->state.tsc == ref.tsc &&
           p->state.rflags == ref.rflags && p->state.defined_flags == ref.defined_flags &&
           p->state.interrupt_shadow == ref.interrupt_shadow && p->state.cr2 == ref.cr2);
    assert(!memcmp(p->state.registers, ref.registers, sizeof ref.registers));
    assert(!memcmp(&p->state.fx, &ref.fx, sizeof ref.fx));
    assert(!memcmp(&p->state.x87, &ref.x87, sizeof ref.x87));
    assert(!memcmp(p->native.tables, p->reference.tables, sizeof p->native.tables));
    assert(!memcmp(p->native.data, p->reference.data, sizeof p->native.data));
    assert(!memcmp(p->native.code, p->reference.code, sizeof p->native.code));
    assert(!p->result.fixed_cache.overflow && !p->result.fixed_cache.emit_failures);
    return status;
}

static void setup(Pair *p)
{
    init_pair(p);
    p->native_system.canonical_pair = p->reference_system.canonical_pair = 1;
    p->native.config.cr4 = p->reference.config.cr4 =
        skr_x64_mmu_read_cr4(&p->native.config) | SKR_X64_CR4_OSFXSR;
}

static void numeric(void)
{
    Pair p;
    setup(&p);
    /* ADDSS xmm0,xmm1; FLD1; FADD st(0),st(0). */
    const uint8_t bytes[] = {0xf3,0x0f,0x58,0xc1, 0xd9,0xe8, 0xd8,0xc0};
    put_code(&p, 0, 0, bytes, sizeof bytes);
    SkrX64SystemState start = initial_state(CODE_VA);
    start.fx.initialized = 1;
    start.fx.mxcsr = 0x1f80;
    const uint32_t f1 = 0x3f800000, f2 = 0x40000000;
    memcpy(start.fx.xmm[0], &f1, 4);
    memcpy(start.fx.xmm[1], &f2, 4);
    assert(execute(&p, start, 3) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    uint32_t sum;
    memcpy(&sum, p.state.fx.xmm[0], 4);
    const uint8_t two[] = {0,0,0,0,0,0,0,0x80,0,0x40};
    assert(sum == 0x40400000 && p.state.fx.mxcsr == 0x1f80);
    assert(((p.state.x87.status >> 11) & 7) == 7 &&
           !memcmp(p.state.x87.physical_registers[7], two, sizeof two));
    assert(p.result.instructions == 3 && p.state.rip == CODE_VA + sizeof bytes);
    assert(skr_x64_fixed_session_end(&p.session));
    puts("SoftFloat ADDSS=3 FLD1+FADD=2 PASS");
}

static void test(unsigned high, unsigned clear_a, enum Mode mode)
{
    Pair p;
    setup(&p);
    const uint64_t base = high ? HI | CODE_VA : CODE_VA;
    const uint64_t page = base + PAGE;
    const uint8_t inc[] = {0xff, 0xc0}, mov[] = {0x8b, 0x0b};
    put_code(&p, 0, PAGE - sizeof inc, inc, sizeof inc);
    put_code(&p, 1, 0, mov, sizeof mov);
    uint8_t alternate[2][PAGE];
    Fixture *both[] = {&p.native, &p.reference};
    for (unsigned j = 0; j < 2; ++j) {
        if (high)
            put_entry(both[j], 0, base, (TABLE_PA + PAGE) | MAP | PTE_WRITE);
        memcpy(alternate[j], both[j]->code[1], PAGE);
        if (mode == INSIDE) alternate[j][14] ^= 1;
        if (mode == OUTSIDE || mode == ONE) alternate[j][15] ^= 1;
        if (mode == REPLACE_DURING_POLL) alternate[j][1] = 0xc8; /* MOV ECX,EAX */
        assert(skr_machine_map_ram(&both[j]->machine, REPLACEMENT_PA, alternate[j], PAGE,
            SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    }
    SkrX64SystemState initial = initial_state(page - 2);
    assert(execute(&p, initial, 2) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(p.result.native_blocks == 2 && !p.result.cache_hits);
    assert(execute(&p, initial, 2) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(p.result.cache_hits == 2 && p.fetched == (ahead ? 19 : 962));

    /* Replace the second physical frame before the hit or between the
     * first and second instructions. Never reuse the previous frame's A bit. */
    if (clear_a) put_leaf(&p, base, CODE_PA0 | MAP);
    uint64_t frame = mode == REPLACE_DURING_POLL || mode == NX_DURING_POLL ?
        CODE_PA1 : REPLACEMENT_PA;
    put_leaf(&p, page, frame | MAP);
    Route routes[] = {{both[0],page,0,mode}, {both[1],page,0,mode}};
    p.native_system.route_interrupts = p.reference_system.route_interrupts = observe;
    p.native_system.route_context = &routes[0];
    p.reference_system.route_context = &routes[1];
    SkrX64RunStatus rc = execute(&p, initial, mode == ONE ? 1 : 2);
    const SkrX64FixedCacheStats *s = &p.result.fixed_cache;
    assert(routes[0].polls == routes[1].polls && routes[0].polls == (mode == ONE ? 1u : 2u));
    assert(!memcmp(alternate[0], alternate[1], PAGE));
    assert(leaf_ad(&p.native, base) == PTE_ACCESSED);
    assert(p.state.registers[0] == 18 && p.state.tsc == p.result.instructions);
    if (mode == ONE || mode == NX_DURING_POLL) {
        assert(p.result.instructions == 1 && p.state.rip == page && p.state.registers[1] == 23);
        assert(!leaf_ad(&p.native, page));
        if (mode == ONE) {
            assert(rc == SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(!p.result.cache_hits && !s->prefix_matches);
        } else {
            assert(rc == SKR_X64_RUN_INTERRUPT_FAULT && p.result.mmu_status == SKR_X64_MMU_PAGE_FAULT);
            assert(p.result.mmu.linear_address == page);
            assert(p.result.mmu.page_fault_error == (SKR_X64_MMU_PF_PRESENT | SKR_X64_MMU_PF_INSTRUCTION));
        }
    } else {
        assert(rc == SKR_X64_RUN_BUDGET_EXHAUSTED && p.result.instructions == 2 && p.state.rip == page + 2);
        assert(leaf_ad(&p.native, page) == PTE_ACCESSED);
        assert(p.state.registers[1] == (mode == REPLACE_DURING_POLL ? 18u : 0x5a5a5a5au));
        if (mode == OUTSIDE) {
            assert(p.result.cache_hits == 1u + ahead);
            assert(p.fetched == (ahead ? (clear_a ? 1941u : 21u) : (clear_a ? 1924u : 964u)));
        } else {
            assert(p.result.cache_hits == 1 && s->prefix_changed == (mode == INSIDE ? ahead : 1));
            if (mode == INSIDE) assert(p.fetched == 964u + 17u*ahead + 960u*clear_a);
        }
    }
    if (!high)
        printf("case=%s clear_A=%u retired=%zu hits=%zu requested=%" PRIu64 " changed=%" PRIu64 "\n",
               names[mode], clear_a, p.result.instructions, p.result.cache_hits, p.fetched, s->prefix_changed);
    assert(skr_x64_fixed_session_end(&p.session));
}

int main(void)
{
    setbuf(stdout, NULL);
    /* Keep a conventional bounded-window control alongside the canonical pair. */
    Pair p;
    init_pair(&p);
    const uint8_t nop = 0x90;
    put_code(&p, 0, 0, &nop, 1);
    assert(run_pair(&p, initial_state(CODE_VA), 1, PAGE) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(skr_x64_fixed_session_end(&p.session));
    numeric();
    for (unsigned high = 0; high < 2; ++high)
        for (unsigned clear = 0; clear < 2; ++clear)
            for (enum Mode mode = INSIDE; mode <= ONE; ++mode) test(high, clear, mode);
    puts("Canonical low/high remaps, poll changes, NX and one-instruction budget: 20 PASS");
    return 0;
}
