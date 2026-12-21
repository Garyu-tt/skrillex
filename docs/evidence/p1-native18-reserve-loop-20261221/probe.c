/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real paired paging, generated AArch64 and USIR. Synthetic x86 inputs. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#include "x64_native_fixed_cache_dense.h"
#include "native_code_fixed_internal.h"
#if !defined(__aarch64__) || defined(NDEBUG) || defined(SKR_DIAGNOSTIC_FIXED_CACHE)
#error Hosted AArch64, external counters, assertions required
#endif
#ifdef SKR_X64_FIXED_CACHE_OVERFLOW_LOOP
#define ENABLED 1
#else
#define ENABLED 0
#endif
enum { SLOT=SKR_X64_FIXED_CACHE_SLOT_BYTES, CAP=SKR_X64_DENSE_OVERFLOW_BYTES,
       RESERVE=SKR_X64_DENSE_OVERFLOW_OFFSET, ADDS=12, ITER=32 };
enum Scenario { SELF, EXACT, CONDITION, ALTERNATE, SMALL, LFENCE, MFENCE, CHANGE,
                TAIL, CLEAR_A, REMAP, NX, UNMAP, CROSS, MIGRATE, REENTER, PARTIAL };
static const char *names[]={"self","exact","condition","alternate","small","lfence","mfence",
                            "change","tail","clear_a","remap","nx","unmap","cross","migrate",
                            "reenter","partial"};
typedef struct Counts {
    size_t lifts, emits, full, large, entered, hits, large_hits, syncs, bytes;
} Counts;
typedef struct Hook { Fixture *f; int native; enum Scenario op; size_t polls; } Hook;
static Counts c;
static int native_now, inject;
static enum Scenario op;
static uint8_t *base, saved[CAP];
static size_t saved_n,total_syncs;

UsirStatus __real_skr_x64_lift_system_block(const uint8_t *,size_t,uint64_t,size_t,UsirProgram *,SkrX64LiftResult *);
UsirStatus __wrap_skr_x64_lift_system_block(const uint8_t *p,size_t n,uint64_t pc,size_t lim,
                                           UsirProgram *u,SkrX64LiftResult *r) {
    if (native_now) ++c.lifts;
    return __real_skr_x64_lift_system_block(p,n,pc,lim,u,r);
}

void __real_skr_x64_native_borrowed_test_sync(const uint8_t *,size_t);
void __wrap_skr_x64_native_borrowed_test_sync(const uint8_t *p,size_t n) {
    ++c.syncs; ++total_syncs; c.bytes+=n;
    __real_skr_x64_native_borrowed_test_sync(p,n);
}
typedef SkrAarch64EmitResult Result;
typedef SkrAarch64EmitStatus Status;
Status __real_skr_aarch64_emit_machine(const UsirProgram *,uint8_t *,size_t,Result *);
Status __wrap_skr_aarch64_emit_machine(const UsirProgram *program,uint8_t *dst,size_t cap,Result *r) {
    static uint8_t before[CAP],oracle[CAP];
    assert(native_now && (cap==CAP || cap==SLOT));
    assert((dst==base+RESERVE)==(cap==CAP));
    assert(dst>=base && dst+cap<=base+RESERVE+CAP);
    ++c.emits;
    if (cap==CAP && inject && c.large==1) {
        dst[0]^=0xff;
        *r=(Result){.status=SKR_AARCH64_EMIT_INVALID_PROGRAM};
        return r->status;
    }
    memcpy(before,dst,cap);
    Result ref;
    assert(__real_skr_aarch64_emit_machine(program,oracle,CAP,&ref)==SKR_AARCH64_EMIT_OK);
    Status s=__real_skr_aarch64_emit_machine(program,dst,cap,r);
    assert(r->code_size==ref.code_size);
    if (r->code_size>cap) {
        assert(cap==SLOT && s==SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL && !memcmp(dst,before,cap));
    } else {
        assert(s==SKR_AARCH64_EMIT_OK && !memcmp(dst,oracle,r->code_size));
        assert(!memcmp(before+r->code_size,dst+r->code_size,cap-r->code_size));
        ++c.full;
        if (cap==CAP) {
            assert(r->code_size>SLOT);
            ++c.large; saved_n=r->code_size;
            memcpy(saved,dst,saved_n);
        }
    }
    return s;
}
typedef SkrNativeCodeStatus Native;
typedef SkrNativeCodeResult Invoked;
Native __real_skr_native_code_execute_machine(const uint8_t *,size_t,UsirMachine *,Invoked *);
Native __wrap_skr_native_code_execute_machine(const uint8_t *p,size_t n,UsirMachine *u,Invoked *r) {
    assert(native_now);
    ++c.entered;
    return __real_skr_native_code_execute_machine(p,n,u,r);
}
Native __real_skr_native_code_execute_fixed_hit(const uint8_t *,size_t,uint64_t,UsirMachine *,Invoked *);
Native __wrap_skr_native_code_execute_fixed_hit(const uint8_t *p,size_t n,uint64_t pe,UsirMachine *u,Invoked *r) {
    assert(native_now);
    if (p==base+RESERVE) {
        assert(ENABLED && n==saved_n && !memcmp(p,saved,n));
        ++c.large_hits;
        if (op==MIGRATE) pe^=1; /* Force the ordinary full-sync fallback. */
    }
    ++c.hits;
    return __real_skr_native_code_execute_fixed_hit(p,n,pe,u,r);
}

/* Both CPU engines get independent changes at the second serialized poll. */
static void event(void *context,SkrX64Lapic *lapic) {
    Hook *h=context; Fixture *f=h->f;
    native_now=h->native;
    assert(lapic && h->op==op);
    if (++h->polls!=2) return;
    uint64_t perm=PTE_PRESENT|PTE_USER;
    switch (op) {
    case CHANGE: case PARTIAL: f->code[0][3]=2; break;
    case TAIL: f->code[0][120]^=1; break;
    case CLEAR_A: put_entry(f,3,CODE_VA,CODE_PA0|perm); break;
    case REMAP: put_entry(f,3,CODE_VA,CODE_PA1|perm); break;
    case NX: put_entry(f,3,CODE_VA,CODE_PA0|perm|PTE_NX); break;
    case UNMAP: put_entry(f,3,CODE_VA,0); break;
    case CROSS: put_entry(f,3,CODE_VA+PAGE,CODE_PA1|perm|PTE_NX); break;
    default: break;
    }
}
static void install(Pair *p,size_t start,size_t target) {
    uint8_t bytes[64];
    size_t i=0;
    for (unsigned j=0;j<(op==SMALL?1:ADDS);j++) {
        memcpy(bytes+i,(uint8_t[]){0x48,0x83,0xc0,1},4); i+=4;
    }
    if (op==CONDITION) { bytes[i++]=0xff; bytes[i++]=0xc9; } /* dec ecx */
    if (op==LFENCE || op==MFENCE) {
        bytes[i++]=0x0f; bytes[i++]=0xae; bytes[i++]=op==LFENCE?0xe8:0xf0;
    }
    if (op==ALTERNATE) {
        bytes[i++]=0xe9;
        uint32_t delta=(uint32_t)(target-start-i-4);
        for (unsigned j=0;j<4;j++) bytes[i++]=(uint8_t)(delta>>(8*j));
    } else {
        bytes[i++]=op==CONDITION ? 0x75 : 0xeb;
        bytes[i]=(uint8_t)(-(int)(i+1)); ++i;
        if (op==CONDITION) bytes[i++]=0xf4;
    }
    for (size_t j=0;j<i;j++) put_code(p,(start+j)/PAGE,(start+j)%PAGE,bytes+j,1);
}

static void trial(enum Scenario scenario) {
    op=scenario; c=(Counts){0}; saved_n=0;
    Pair p;
    init_pair(&p);
    base=skr_x64_native_borrowed_test_arena();
    size_t start=op==CROSS ? PAGE-49 : 0;
    install(&p,start,256);
    if (op==CLEAR_A) put_leaf(&p,CODE_VA,CODE_PA0|PTE_PRESENT|PTE_USER|PTE_ACCESSED);
    if (op==ALTERNATE) install(&p,256,0);
    if (op==REMAP) {
        install(&p,PAGE,PAGE);
        put_code(&p,1,3,(uint8_t[]){2},1);
    }
    Hook a={&p.native,1,op,0},b={&p.reference,0,op,0};
    p.native_system.route_interrupts=event;
    p.reference_system.route_interrupts=event;
    p.native_system.route_context=&a;
    p.reference_system.route_context=&b;
    SkrX64SystemState initial=initial_state(CODE_VA+start);
    initial.registers[1]=ITER;
    unsigned count=op==SMALL?2:(op==CONDITION || op==LFENCE || op==MFENCE)?14:13;
    unsigned budget=ITER*count+(op!=EXACT);
    size_t repetitions=op==REENTER?2:1,fetch=0,retired=0;
    if (op==PARTIAL) {
        inject=1;
        executable_bytes=0;
        SkrX64SystemState s=initial;
        SkrX64RunResult r;
        assert(skr_x64_fixed_session_run(&p.session,&p.native.machine,&p.native.config,
            &p.native_system,CODE_VA,2*PAGE,&s,budget,&r)==SKR_X64_RUN_TRANSLATION_FAILED);
        assert(r.instructions==13 && s.registers[0]==29 && s.rip==initial.rip);
        assert(c.large==1 && c.entered==1 && c.syncs==1 && !c.hits && base[RESERVE]!=saved[0]);
        inject=0;
        fetch=executable_bytes;
        retired=r.instructions;
        /* Verify exactly the committed prefix, including paging effects. */
        SkrX64SystemState ref=initial;
        SkrX64RunResult rr;
        assert(skr_x64_run_system(&p.reference.machine,&p.reference.config,&p.reference_system,
            CODE_VA,2*PAGE,&ref,retired,SKR_X64_RUN_REFERENCE,&rr)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(rr.instructions==retired && s.rip==ref.rip && s.rflags==ref.rflags);
        assert(s.tsc==ref.tsc && s.defined_flags==ref.defined_flags);
        assert(!memcmp(s.registers,ref.registers,sizeof s.registers));
        assert(!memcmp(p.reference.tables,p.native.tables,sizeof p.native.tables));
        assert(!memcmp(p.reference.data,p.native.data,sizeof p.native.data));
        assert(a.polls==2 && b.polls==1);
        event(&b,&p.reference_lapic);
        assert(!memcmp(p.reference.code,p.native.code,sizeof p.native.code));
        put_code(&p,0,3,(uint8_t[]){1},1);
    }
    for (size_t call=0;call<repetitions;call++) {
        size_t fresh=c.large;
        SkrX64RunStatus status=run_pair(&p,initial,budget,2*PAGE);
        assert(a.polls==b.polls);
        fetch+=p.fetched;
        retired+=p.result.instructions;
        if (op==NX || op==UNMAP || op==CROSS) {
            assert(status!=SKR_X64_RUN_BUDGET_EXHAUSTED && !p.result.cache_hits && !c.large_hits);
            assert(p.result.instructions==(op==CROSS?25:13));
            assert(p.result.mmu.linear_address==CODE_VA+(op==CROSS?PAGE:0));
        } else {
            assert(status==(op==CONDITION?SKR_X64_RUN_HALTED:SKR_X64_RUN_BUDGET_EXHAUSTED));
            assert(p.result.instructions==budget);
            uint64_t expect=17+ITER*(op==SMALL?1:ADDS)+(op!=EXACT && op!=CONDITION);
            if (op==CHANGE || op==REMAP) expect+=ITER;
            assert(p.state.registers[0]==expect);
            if (op==REENTER || op==PARTIAL) assert(c.large>fresh);
        }
    }
    if (op==CLEAR_A) assert(leaf_ad(&p.native,CODE_VA)==PTE_ACCESSED);
    if (op==SELF) assert(c.large_hits==(ENABLED?ITER-1:0));
    if (op==EXACT) assert(c.large_hits==(ENABLED?ITER-2:0));
    if (op==CONDITION) assert(c.large_hits==(ENABLED?ITER-1:0));
    if (op==CHANGE || op==REMAP || op==TAIL) assert(c.large_hits==(ENABLED?ITER-2:0));
    if (op==SMALL || op==ALTERNATE || op==LFENCE || op==MFENCE) assert(!c.large_hits);
    assert(c.entered==c.full && c.syncs==c.full+(op==MIGRATE?c.large_hits:0));
    assert(c.emits==c.full+c.large+2*(op==PARTIAL));
    assert(skr_x64_fixed_session_end(&p.session));
    printf("\"%s\":{\"retired\":%zu,\"polls\":%zu,\"fetch\":%zu,\"lifts\":%zu,"
           "\"emitter_calls\":%zu,\"emits\":%zu,\"oversized\":%zu,\"hits\":%zu,"
           "\"overflow_hits\":%zu,\"syncs\":%zu,\"sync_bytes\":%zu},\n",
           names[op],retired,a.polls,fetch,c.lifts,c.emits,c.full,c.large,c.hits,c.large_hits,c.syncs,c.bytes);
}

int main(void) {
    puts("{");
    for (enum Scenario i=SELF;i<=PARTIAL;i++) trial(i);
    printf("\"metadata_bytes\":%zu,\"total_syncs\":%zu}\n",sizeof(SkrX64FixedCacheEntry),total_syncs);
    return 0;
}
