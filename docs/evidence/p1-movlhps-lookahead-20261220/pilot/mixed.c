/* SPDX-License-Identifier: GPL-3.0-or-later */
/* remap.inc is the pinned public remap fixture with only main renamed. */
#include "remap.inc"
#include <stdlib.h>
#include <time.h>

#ifdef NDEBUG
#error assertions required
#endif
/* INC EAX ends on the last byte of a page. MOV ECX,[RBX] starts on the
 * next one, then the exact G07 register form and the opposite direction. */
static const uint8_t sample[] = {0xff,0xc0,0x8b,0x0b,0x0f,0x16,0xc2,0x0f,0x12,0xc2};

static SkrX64SystemState prepare_mixed(Pair *p)
{
    setup(p);
    put_code(p, 0, PAGE - 2, sample, 2);
    put_code(p, 1, 0, sample + 2, sizeof sample - 2);
    SkrX64SystemState s = initial_state(CODE_VA + PAGE - 2);
    s.fx.initialized = 1;
    s.fx.mxcsr = 0x1f81;
    for (unsigned r = 0; r < 16; ++r)
        for (unsigned i = 0; i < 16; ++i) s.fx.xmm[r][i] = (uint8_t)(r*16+i);
    return s;
}

static void check_step(Pair *p, SkrX64SystemState initial, size_t budget)
{
    const size_t lengths[] = {0, 2, 4, 7, 10};
    assert(budget >= 1 && budget <= 4);
    assert(execute(p, initial, budget) == SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(p->result.instructions == budget && p->state.rip == initial.rip + lengths[budget]);
    assert(p->state.registers[0] == 18);
    assert(p->state.registers[1] == (budget == 1 ? 23u : 0x5a5a5a5au));
    if (budget >= 3) memcpy(initial.fx.xmm[0]+8, initial.fx.xmm[2], 8);
    if (budget >= 4) memcpy(initial.fx.xmm[0], initial.fx.xmm[2]+8, 8);
    assert(!memcmp(&initial.fx, &p->state.fx, sizeof initial.fx));
    assert(!p->result.mmio_accesses && !p->result.port_io_accesses);
    const SkrX64FixedCacheStats *f = &p->result.fixed_cache;
    assert(!f->overflow && !f->lift_failures && !f->emit_failures && !f->fetch_ad_retries);
    assert(f->lookups == f->misses + f->hit_prefix + f->hit_full);
    assert(f->misses == f->miss_empty + f->miss_pc + f->miss_bytes +
           f->miss_span + f->miss_system + f->miss_budget);
    assert(f->prefix_probes == f->prefix_matches + f->prefix_changed + f->prefix_short);
    assert(f->emitter_calls == f->emit_attempts + f->overflow_retries);
    assert(f->emit_attempts == f->emit_success + f->emit_failures);
}

static void checks(void)
{
    for (size_t budget=1; budget<=4; ++budget) {
        Pair p;
        SkrX64SystemState s = prepare_mixed(&p);
        check_step(&p,s,budget);
        check_step(&p,s,budget);
        assert(leaf_ad(&p.native, CODE_VA) == PTE_ACCESSED);
        assert(leaf_ad(&p.native, CODE_VA + PAGE) == (budget == 1 ? 0 : PTE_ACCESSED));
        assert(skr_x64_fixed_session_end(&p.session));
    }
    puts("Mixed four exact budgets PASS");
}

static uint64_t thread_ns(void)
{
    struct timespec t;
    assert(!clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t));
    return (uint64_t)t.tv_sec*UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

static void batch(unsigned clear, unsigned timed)
{
    Pair p;
    const unsigned n = timed ? 8192u : 128u;
    const SkrX64SystemState s = prepare_mixed(&p);
    check_step(&p,s,4);
    check_step(&p,s,4);
    if (clear) put_leaf(&p, CODE_VA, CODE_PA0 | MAP);
    check_step(&p,s,4);
    const SkrX64SystemState expected = p.state;
    const uint64_t one = p.fetched;
    assert(one == (clear ? (ahead ? 3859u : 3842u) : (ahead ? 1939u : 2882u)));
    SkrX64FixedCacheStats counts = {0};
    uint64_t retired = 0, hits = 0, blocks = 0;
    executable_bytes = executable_spans = 0;
    uint64_t clock0 = timed ? thread_ns() : 0;
    for (unsigned i = 0; i < n; ++i) {
        if (clear) put_entry(&p.native,3,CODE_VA,CODE_PA0 | MAP);
        p.state = s;
        const SkrX64RunStatus rc = skr_x64_fixed_session_run(&p.session, &p.native.machine,
            &p.native.config, &p.native_system, 0, SPAN, &p.state, 4, &p.result);
        assert(rc == SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(p.result.instructions == 4 && p.result.native_blocks == 2 && p.result.cache_hits == 2);
        assert(p.state.rip == expected.rip && p.state.tsc == expected.tsc &&
               p.state.rflags == expected.rflags && p.state.defined_flags == expected.defined_flags);
        assert(!memcmp(p.state.registers,expected.registers,sizeof expected.registers));
        assert(!memcmp(&p.state.fx,&expected.fx,sizeof expected.fx));
        retired += p.result.instructions;
        hits += p.result.cache_hits;
        blocks += p.result.native_blocks;
        skr_x64_fixed_stats_accumulate(&counts,&p.result.fixed_cache);
    }
    const uint64_t elapsed = timed ? thread_ns() - clock0 : 0;
    assert(!memcmp(p.native.tables,p.reference.tables,sizeof p.native.tables));
    assert(!memcmp(p.native.data,p.reference.data,sizeof p.native.data));
    assert(!memcmp(p.native.code,p.reference.code,sizeof p.native.code));
    assert(!counts.overflow && !counts.emit_attempts && !counts.emitter_calls);
    assert(counts.lookups == hits && hits == blocks && !counts.misses);
    assert(counts.hit_prefix == (1+ahead)*n && counts.hit_full == (1-ahead)*n);
    assert(counts.full_fetches == (3-ahead)*n && counts.fetch_ad_commits == n*clear);
    assert(!counts.fetch_ad_retries && !counts.full_fetch_short);
    assert(executable_bytes == one*n);
    assert(executable_spans == (5+2*clear*(1+ahead))*n);
    printf("mixed %d %u %u %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
           " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
           " %" PRIu64 " %" PRIu64 "\n",
           ahead,clear,n,retired,blocks,hits,counts.hit_prefix,counts.hit_full,counts.full_fetches,
           counts.fetch_ad_commits,counts.fetch_ad_retries,executable_bytes,executable_spans,elapsed);
    assert(skr_x64_fixed_session_end(&p.session));
}

int main(int argc, char **argv)
{
    const unsigned timed = argc == 2 && !strcmp(argv[1],"--timed");
    assert(argc == 1 || timed);
    if (!timed) {
        assert(remap_tests() == 0);
        checks();
    }
    batch(0,timed);
    batch(1,timed);
    return 0;
}
