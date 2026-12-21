/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Replay two unmodified x86-64 Pixman functions in isolated paged fixtures. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#undef SKR_X64_PREFIX_FIXTURE_ONLY

enum { CASES = 192, POINT = 0x760, RECT = 0x430 };
#define END_PC (CODE_VA + 2 * PAGE)
typedef struct {
    uint32_t kind, answer;
    uint8_t output[16], data[PAGE];
} Input;
typedef struct {
    uint64_t slices, retired, blocks, hits, fetched;
    uint64_t push, pop, ret, vectors, nonsystem;
    SkrX64FixedCacheStats cache;
} Total;

/* Passive decoder observation only. The runner receives the original answer
 * after its full permission-checked fetch, never the shorter probe. */
static Total *observed;
SkrX64SystemInstruction __real_skr_x64_decode_system(const uint8_t *, size_t, uint64_t);
SkrX64SystemInstruction __wrap_skr_x64_decode_system(const uint8_t *code, size_t size, uint64_t pc)
{
    SkrX64SystemInstruction full = __real_skr_x64_decode_system(code, size, pc);
    if (!observed) return full;
    assert(size == SKR_X64_FIXED_CACHE_WINDOW && size == 960);
    assert((pc >= CODE_VA + POINT && pc < CODE_VA + POINT + 0x116) ||
           (pc >= CODE_VA + RECT && pc < CODE_VA + RECT + 0x1c6));
    SkrX64SystemInstruction small = __real_skr_x64_decode_system(code, 15, pc);
    assert(small.opcode == full.opcode && !small.incomplete && !full.incomplete);
    switch (full.opcode) {
    case SKR_X64_SYSTEM_NONE: ++observed->nonsystem; return full;
    case SKR_X64_SYSTEM_PUSH_REGISTER: ++observed->push; break;
    case SKR_X64_SYSTEM_POP_REGISTER: ++observed->pop; break;
    case SKR_X64_SYSTEM_RETURN_NEAR: ++observed->ret; break;
    case SKR_X64_SYSTEM_MOVUPS_XMM_STORE:
    case SKR_X64_SYSTEM_MOVDQU_XMM_MEMORY:
    case SKR_X64_SYSTEM_SSE_MOVE_LOAD:
    case SKR_X64_SYSTEM_SSE_MOVE_STORE: ++observed->vectors; break;
    default: assert(0);
    }
    assert(full.length && full.length <= 15);
#define CHECK(x) assert(small.x == full.x)
    CHECK(length); CHECK(immediate); CHECK(register_index); CHECK(debug_register);
    CHECK(segment_register); CHECK(source_segment); CHECK(width); CHECK(alignment);
    CHECK(signed_operand); CHECK(repeat); CHECK(port_from_dx); CHECK(operand16);
    CHECK(address32); CHECK(invalid_mmx_lock);
    CHECK(address.displacement); CHECK(address.base_register); CHECK(address.index_register);
    CHECK(address.scale_shift); CHECK(address.width); CHECK(address.is_store);
    CHECK(address.data_register); CHECK(address.segment); CHECK(address.is_read_modify_write);
    CHECK(address.register_shift); CHECK(address.is_immediate_store); CHECK(address.is_read_only_alu);
    CHECK(address.load_register_width); CHECK(address.load_sign_extend); CHECK(address.is_bit_string);
    CHECK(address.is_ram_only); CHECK(address.address32); CHECK(address.store_value);
#undef CHECK
    return full;
}

static uint8_t page[PAGE];
static Input items[CASES];
static size_t lengths[CASES];
static SkrX64SystemState finals[CASES];
static uint8_t stacks[CASES][PAGE];

static void begin(Pair *p)
{
    init_pair(p);
    put_code(p, 0, 0, page, PAGE);
    put_leaf(p, CODE_VA + PAGE, 0);
    p->native.config.cr4 = p->reference.config.cr4 =
        skr_x64_mmu_read_cr4(&p->native.config) | SKR_X64_CR4_OSFXSR;
}

static SkrX64SystemState prepare(Pair *p, const Input *in)
{
    uint64_t target = END_PC;
    Fixture *both[] = {&p->native, &p->reference};
    for (unsigned j = 0; j < 2; ++j) {
        memcpy(both[j]->data[0], in->data, PAGE);
        memset(both[j]->data[1], 0x5a, PAGE);
        memcpy(both[j]->data[1] + PAGE - 8, &target, sizeof target);
    }
    SkrX64SystemState s = initial_state(CODE_VA + (in->kind ? RECT : POINT));
    s.registers[4] = DATA_VA + 2 * PAGE - 8;
    s.registers[7] = DATA_VA;
    if (in->kind) s.registers[6] = DATA_VA + 64;
    else {
        uint32_t arg[2];
        memcpy(arg, in->data + 64, sizeof arg);
        s.registers[6] = arg[0];
        s.registers[2] = arg[1];
        s.registers[1] = DATA_VA + 128;
    }
    return s;
}

static void result(const Pair *p, const Input *in)
{
    assert(p->state.rip == END_PC && p->state.registers[4] == DATA_VA + 2 * PAGE);
    assert(p->state.registers[0] == in->answer);
    uint8_t expected[PAGE];
    memcpy(expected, in->data, PAGE);
    memcpy(expected + 128, in->output, 16);
    assert(!memcmp(expected, p->native.data[0], PAGE));
    assert(!memcmp(page, p->native.code[0], PAGE));
    assert(leaf_ad(&p->native, CODE_VA) == PTE_ACCESSED);
    assert(!leaf_ad(&p->native, CODE_VA + PAGE));
    assert(!p->result.mmio_accesses && !p->result.interrupt_entries &&
           !p->result.port_io_accesses && !p->result.exception_entries);
}

static void calibrate(void)
{
    Pair p;
    begin(&p);
    for (unsigned i = 0; i < CASES; ++i) {
        const Input *in = &items[i];
        SkrX64SystemState initial = prepare(&p, in);
        /* Return points just outside the executable range. Measure the exact
         * retirement count independently of the shorter replay budgets. */
        SkrX64RunStatus status = run_pair(&p, initial, 4096, 2 * PAGE);
        if (status != SKR_X64_RUN_INVALID_PC) {
            fprintf(stderr, "case=%u status=%d rip=%" PRIx64 " retired=%zu\n",
                i, status, p.state.rip, p.result.instructions);
            assert(0);
        }
        result(&p, in);
        lengths[i] = p.result.instructions;
        assert(lengths[i] > 1 && lengths[i] < 4096 && p.state.tsc == lengths[i]);
        finals[i] = p.state;
        memcpy(stacks[i], p.native.data[1], PAGE);
    }
    assert(skr_x64_fixed_session_end(&p.session));
}

static void same(const SkrX64SystemState *a, const SkrX64SystemState *b)
{
    assert(!memcmp(a->registers, b->registers, sizeof a->registers));
    assert(a->rflags == b->rflags && a->defined_flags == b->defined_flags);
    assert(a->rip == b->rip && a->tsc == b->tsc && a->interrupt_shadow == b->interrupt_shadow);
    assert(a->cr2 == b->cr2 && a->cr3 == b->cr3 && a->cr4 == b->cr4 && a->halted == b->halted);
    assert(!memcmp(&a->fx, &b->fx, sizeof a->fx));
}

static void slice(Pair *p, SkrX64SystemState *ref, size_t n, Total *t)
{
    SkrX64RunResult other;
    executable_bytes = executable_spans = 0;
    observed = t;
    SkrX64RunStatus status = skr_x64_fixed_session_run(&p->session, &p->native.machine,
        &p->native.config, &p->native_system, CODE_VA, 2 * PAGE, &p->state, n, &p->result);
    observed = NULL;
    assert(status == SKR_X64_RUN_BUDGET_EXHAUSTED);
    t->fetched += executable_bytes;
    assert(skr_x64_run_system(&p->reference.machine, &p->reference.config, &p->reference_system,
        CODE_VA, 2 * PAGE, ref, n, SKR_X64_RUN_REFERENCE, &other) == status);
    assert(other.instructions == n && p->result.instructions == n);
    assert(p->result.guest_pc == other.guest_pc && p->result.mmu_status == other.mmu_status);
    assert(p->result.memory_address == other.memory_address &&
           p->result.mmu.page_fault_error == other.mmu.page_fault_error);
    assert(!p->result.mmio_accesses && !p->result.interrupt_entries &&
           !p->result.port_io_accesses && !p->result.exception_entries);
    same(&p->state, ref);
    assert(!memcmp(p->native.tables, p->reference.tables, sizeof p->native.tables));
    assert(!memcmp(p->native.data, p->reference.data, sizeof p->native.data));
    assert(!memcmp(p->native.code, p->reference.code, sizeof p->native.code));
    t->slices++;
    t->retired += n;
    t->blocks += p->result.native_blocks;
    t->hits += p->result.cache_hits;
    skr_x64_fixed_stats_accumulate(&t->cache, &p->result.fixed_cache);
}

static void show(unsigned split, unsigned pass, Total *t)
{
    const SkrX64FixedCacheStats *c = &t->cache;
    assert(!c->overflow && !c->lift_failures && !c->emit_failures && !c->fetch_ad_retries);
    assert(c->lookups == c->hit_prefix + c->hit_full + c->misses);
    assert(c->misses == c->miss_empty + c->miss_pc + c->miss_span +
           c->miss_budget + c->miss_system + c->miss_bytes);
    assert(c->emitter_calls == c->emit_attempts + c->overflow_retries);
    assert(t->push == 384 && t->pop == 384 && t->ret == 192 && t->vectors == 80);
    assert(c->full_fetches == t->push + t->pop + t->ret + t->vectors + t->nonsystem);
    assert(t->nonsystem == c->hit_full + c->misses);
    printf("split=%u pass=%u slices=%" PRIu64 " retired=%" PRIu64 " blocks=%" PRIu64
           " reused=%" PRIu64 " executable_bytes=%" PRIu64, split, pass,
           t->slices, t->retired, t->blocks, t->hits, t->fetched);
    printf(" push=%" PRIu64 " pop=%" PRIu64 " ret=%" PRIu64 " vectors=%" PRIu64
           " nonsystem=%" PRIu64, t->push, t->pop, t->ret, t->vectors, t->nonsystem);
#define FIELD(name) printf(" " #name "=%" PRIu64, c->name);
    SKR_X64_FIXED_STATS_FIELDS(FIELD)
#undef FIELD
    puts("");
}

static void replay(unsigned split)
{
    Pair p;
    begin(&p);
    static const unsigned cuts[] = {1, 3, 7, 17, 31, 11, 2, 13};
    for (unsigned pass = 0; pass <= 1; ++pass) {
        Total t = {0};
        for (unsigned i = 0; i < CASES; ++i) {
            p.state = prepare(&p, &items[i]);
            SkrX64SystemState ref = p.state;
            size_t left = lengths[i], step = i;
            while (left) {
                size_t n = split ? cuts[step++ % (sizeof cuts / sizeof cuts[0])] : left;
                if (n > left) n = left;
                slice(&p, &ref, n, &t);
                left -= n;
            }
            result(&p, &items[i]);
            same(&p.state, &finals[i]);
            assert(!memcmp(p.native.data[1], stacks[i], PAGE));
        }
        show(split, pass, &t);
    }
    assert(skr_x64_fixed_session_end(&p.session));
}

int main(void)
{
    uint32_t n;
    _Static_assert(sizeof(Input) == 4120, "test wire format");
    assert(fread(&n, 4, 1, stdin) == 1 && n == CASES);
    assert(fread(page, PAGE, 1, stdin) == 1);
    assert(fread(items, sizeof items, 1, stdin) == 1 && fgetc(stdin) == EOF);
    calibrate();
    replay(0);
    replay(1);
    return 0;
}
