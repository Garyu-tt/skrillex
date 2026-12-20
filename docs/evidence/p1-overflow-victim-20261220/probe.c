/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Controlled collisions in the real borrowed arena and paged executor. */
#define SKR_X64_PREFIX_FIXTURE_ONLY 1
#include "x64_native_fixed_cache_prefix.c"
#include "x64_native_fixed_cache_dense.h"
#include "skrillex/native_code.h"

#ifdef SKR_X64_FIXED_CACHE_KEEP_OVERFLOW_VICTIM
#define KEEP 1
#define TAG "keep-"
#else
#define KEEP 0
#define TAG "stock-"
#endif
#if !defined(__aarch64__) || defined(NDEBUG) || !defined(SKR_DIAGNOSTIC_FIXED_CACHE)
#error AArch64, diagnostics and assertions required
#endif
enum { SLOT=SKR_X64_FIXED_CACHE_SLOT_BYTES, RESERVE=SKR_X64_DENSE_OVERFLOW_OFFSET,
       CAP=SKR_X64_DENSE_OVERFLOW_BYTES, ADDS=12, REPS=32 };
enum block { A, B, BIG, D, E };
static const size_t offsets[]={0,1560,3120,4680,6240};
static uint8_t *base;
static size_t index0;
static uint64_t emissions,executions,too_small,victim_bytes,reserve_bytes,synced;
enum fault { NONE, PARTIAL_SLOT, TOO_LARGE, PARTIAL_RESERVE, CALL_FAILURE, IR_FAILURE };
static enum fault fault;
_Static_assert(SLOT==4096 && CAP==65536 && SKR_X64_FIXED_CACHE_WAYS==2,"profile");

static SkrX64FixedCacheEntry *victim(void) { return skr_x64_dense_entries(base)+index0; }
static uint8_t *slot(void) { return base+index0*SLOT; }

void __real_skr_x64_native_borrowed_test_sync(const uint8_t *,size_t);
void __wrap_skr_x64_native_borrowed_test_sync(const uint8_t *p,size_t n)
{
    ++synced;
    __real_skr_x64_native_borrowed_test_sync(p,n);
}
typedef SkrAarch64EmitResult Result;
typedef SkrAarch64EmitStatus Status;
Status __real_skr_aarch64_emit_machine(const UsirProgram *,uint8_t *,size_t,Result *);
Status __wrap_skr_aarch64_emit_machine(const UsirProgram *p,uint8_t *out,size_t cap,Result *r)
{
    static uint8_t before[CAP],oracle[CAP];
    assert(cap==SLOT || cap==CAP);
    if(cap==SLOT) {
        assert(out==slot() || out==slot()+SLOT);
        assert(!skr_x64_dense_entries(base)[(size_t)(out-base)/SLOT].code_size);
    } else assert(out==base+RESERVE);
    ++emissions;
    memcpy(before,out,cap);
    if(fault==TOO_LARGE) {
        assert(cap==SLOT);
        *r=(Result){.status=SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL,.code_size=CAP+4};
        return r->status;
    }
    if(fault==PARTIAL_SLOT || (fault==PARTIAL_RESERVE && cap==CAP)) {
        out[0]^=0xff;
        *r=(Result){.status=SKR_AARCH64_EMIT_INVALID_PROGRAM};
        return r->status;
    }
    /* Independent full-capacity bytes from the same unmodified emitter.
     * Calls through __real are outside the counts for the tested runner. */
    Result truth;
    assert(__real_skr_aarch64_emit_machine(p,oracle,CAP,&truth)==SKR_AARCH64_EMIT_OK);
    Status s=__real_skr_aarch64_emit_machine(p,out,cap,r);
    assert(r->code_size==truth.code_size);
    if(truth.code_size>cap) {
        assert(s==SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL && cap==SLOT);
        assert(!memcmp(before,out,cap));
        ++too_small;
    } else {
        assert(s==SKR_AARCH64_EMIT_OK && !memcmp(oracle,out,truth.code_size));
        assert(!memcmp(before+truth.code_size,out+truth.code_size,cap-truth.code_size));
        if(cap==CAP) {
            assert(truth.code_size>SLOT);
            if(!reserve_bytes) reserve_bytes=truth.code_size;
            assert(reserve_bytes==truth.code_size);
        }
    }
    return s;
}

SkrNativeCodeStatus __real_skr_native_code_execute_machine(const uint8_t *,size_t,UsirMachine *,SkrNativeCodeResult *);
SkrNativeCodeStatus __wrap_skr_native_code_execute_machine(const uint8_t *p,size_t n,UsirMachine *u,SkrNativeCodeResult *r)
{
    ++executions;
    if(fault==CALL_FAILURE) {
        *r=(SkrNativeCodeResult){.status=SKR_NATIVE_CODE_PROTECTION_FAILED,.machine_status=USIR_STATUS_INVALID_PROGRAM};
        return r->status;
    }
    SkrNativeCodeStatus rc=__real_skr_native_code_execute_machine(p,n,u,r);
    if(fault==IR_FAILURE) {
        assert(p==base+RESERVE && rc==SKR_NATIVE_CODE_OK && r->executed);
        r->machine_status=USIR_STATUS_INVALID_PROGRAM;
    }
    return rc;
}

static void save(const char *name,const uint8_t *bytes,size_t size)
{
    FILE *f=fopen(name,"wb");
    assert(f && size && fwrite(bytes,1,size,f)==size && !fclose(f));
}

static void start(Pair *p)
{
    init_pair(p);
    base=skr_x64_native_borrowed_test_arena();
    const size_t set=skr_x64_fixed_cache_index(CODE_VA)%SKR_X64_FIXED_CACHE_SETS;
    index0=2*set;
    assert(!victim()[0].code_size && !victim()[1].code_size);
    uint8_t regs[]={0,1,0,2,7};
    for(size_t i=0;i<5;++i) {
        size_t off=offsets[i];
        assert(skr_x64_fixed_cache_index(CODE_VA+off)%SKR_X64_FIXED_CACHE_SETS==set);
        if(i==BIG) {
            for(unsigned j=0;j<ADDS;++j)
                put_code(p,0,off+4*j,(uint8_t[]){0x48,0x83,0xc0,1},4);
        } else {
            put_code(p,(unsigned)(off/PAGE),off%PAGE,(uint8_t[]){0x8b,(uint8_t)(3+8*regs[i])},2);
        }
    }
}

static void finish(Pair *p)
{
    assert(skr_x64_fixed_session_end(&p->session));
    assert(!victim()[0].code_size && !victim()[1].code_size);
}

static void step(Pair *p,enum block x)
{
    const size_t count=x==BIG ? ADDS : 1;
    const uint64_t calls=emissions, sync=synced;
    SkrX64SystemState s=initial_state(CODE_VA+offsets[x]);
    assert(run_pair(p,s,count,2*PAGE)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    const SkrX64FixedCacheStats *f=&p->result.fixed_cache;
    assert(!f->overflow && f->lookups==1 && f->misses==f->emit_success);
    assert(f->hit_prefix+f->hit_full==p->result.cache_hits && p->result.cache_hits+f->misses==1);
    assert(f->emitter_calls==emissions-calls && f->emit_success==synced-sync);
    assert(f->overflow_retries==(x==BIG) && f->overflow_executions==(x==BIG));
    assert(p->result.instructions==count && p->result.native_blocks==1);
    if(x==BIG) assert(p->state.registers[0]==17+ADDS);
}

static void filled(Pair *p)
{
    start(p);
    step(p,A); step(p,B);
    assert(victim()[0].pc==CODE_VA && victim()[0].code_size &&
           victim()[1].pc==CODE_VA+offsets[B] && victim()[1].code_size);
    assert(!skr_x64_dense_victims(base)[index0/2]);
}

static void snapshots(void)
{
    Pair p;
    filled(&p);
    uint8_t old[2*SLOT];
    SkrX64FixedCacheEntry meta[2];
    memcpy(old,slot(),sizeof old);
    memcpy(meta,victim(),sizeof meta);
    victim_bytes=meta[0].code_size;
    save(TAG "old",slot(),victim_bytes);
    step(&p,BIG);
    assert(!memcmp(old,slot(),sizeof old));
    if(!KEEP) meta[0].code_size=0;
    assert(!memcmp(meta,victim(),sizeof meta));
    assert(!skr_x64_dense_victims(base)[index0/2]);
    save(TAG "overflow",base+RESERVE,reserve_bytes);
    step(&p,D);
    assert(!p.result.cache_hits && victim()[0].pc==CODE_VA+offsets[D]);
    assert(victim()[0].code_size && memcmp(old,slot(),victim_bytes));
    assert(!memcmp(old+SLOT,slot()+SLOT,SLOT));
    save(TAG "new",slot(),victim()[0].code_size);
    step(&p,D);
    assert(p.result.cache_hits==1);
    finish(&p);
}

static void invalidation(void)
{
    for(int test=0;test<5;++test) {
        Pair p;
        filled(&p);
        if(test==4) victim()->published_pe=1;
        step(&p,BIG);
        assert(!!victim()->code_size==(KEEP && test!=4));
        if(test==0) {
            /* Changing the exact instruction must defeat a preserved hit. */
            put_code(&p,0,0,(uint8_t[]){0x8b,0x13},2);
            step(&p,A);
            assert(!p.result.cache_hits && p.state.registers[2]==UINT64_C(0x5a5a5a5a));
        } else if(test==1) {
            put_leaf(&p,CODE_VA,CODE_PA0|PTE_PRESENT|PTE_USER);
            put_leaf(&p,DATA_VA,DATA_PA0|PTE_PRESENT|PTE_USER|PTE_WRITE|PTE_NX);
            step(&p,A);
            assert(p.result.cache_hits==KEEP && leaf_ad(&p.native,CODE_VA)==PTE_ACCESSED);
            assert(leaf_ad(&p.native,DATA_VA)==PTE_ACCESSED);
        } else if(test==2) {
            put_leaf(&p,CODE_VA,CODE_PA0|PTE_PRESENT|PTE_USER|PTE_NX);
            assert(run_pair(&p,initial_state(CODE_VA),1,2*PAGE)!=SKR_X64_RUN_BUDGET_EXHAUSTED);
            assert(!p.result.instructions && !p.result.cache_hits);
        } else if(test==3) {
            put_code(&p,1,0,(uint8_t[]){0xb8,77,0,0,0},5);
            put_leaf(&p,CODE_VA,CODE_PA1|PTE_PRESENT|PTE_USER);
            step(&p,A);
            assert(!p.result.cache_hits && p.state.registers[0]==77);
        } else {
            step(&p,A);
            assert(!p.result.cache_hits);
        }
        finish(&p);
    }
}

static void refusals(void)
{
    for(enum fault f=PARTIAL_SLOT;f<=IR_FAILURE;++f) {
        Pair p;
        filled(&p);
        uint8_t old[2*SLOT];
        memcpy(old,slot(),sizeof old);
        fault=f;
        const int small=f==PARTIAL_SLOT;
        /* The failing host call has no reference execution. Make the
         * second code page already accessed on both sides before D. */
        if(small) put_leaf(&p,CODE_VA+PAGE,CODE_PA1|PTE_PRESENT|PTE_USER|PTE_ACCESSED);
        SkrX64SystemState st=initial_state(CODE_VA+offsets[small?D:BIG]);
        SkrX64SystemState initial=st;
        SkrX64RunResult r;
        const uint64_t prev=executions;
        assert(skr_x64_fixed_session_run(&p.session,&p.native.machine,&p.native.config,&p.native_system,
               CODE_VA,2*PAGE,&st,small?1:ADDS,&r)==(f>=CALL_FAILURE ?
               SKR_X64_RUN_EXECUTION_FAILED : SKR_X64_RUN_TRANSLATION_FAILED));
        fault=NONE;
        assert(!memcmp(p.native.tables,p.reference.tables,sizeof p.native.tables));
        assert(!r.instructions && !r.cache_hits && !victim()->code_size);
        assert(!memcmp(initial.registers,st.registers,sizeof st.registers) && initial.rip==st.rip);
        assert((executions-prev)==(f>=CALL_FAILURE));
        assert(r.fixed_cache.emit_failures==(f<CALL_FAILURE));
        assert(r.fixed_cache.overflow_retries==(f>=PARTIAL_RESERVE));
        assert(r.fixed_cache.overflow_executions==(f==IR_FAILURE));
        assert((memcmp(old,slot(),sizeof old)!=0)==small);
        uint8_t *poisoned=slot();
        if(small) assert(poisoned[0]!=old[0] && !memcmp(old+1,poisoned+1,sizeof old-1));
        step(&p,A);
        assert(!p.result.cache_hits && !memcmp(old,slot(),sizeof old));
        finish(&p);
    }
}

static void trace(int cold)
{
    Pair p;
    start(&p);
    uint64_t hits=0,misses=0,empty=0,retired=0,retries=0;
    const uint64_t sync=synced,emit=emissions;
    for(unsigned i=0;i<2+3*REPS;++i) {
        enum block x;
        if(i<2) x=i==0?A:B;
        else {
            const unsigned pos=(i-2)%3, cycle=(i-2)/3;
            const int different=cold && !(cycle%2);
            x=!pos ? BIG : pos==1 ? (different?D:A) : (different?E:B);
        }
        step(&p,x);
        hits+=p.result.cache_hits;
        retired+=p.result.instructions;
        misses+=p.result.fixed_cache.misses;
        empty+=p.result.fixed_cache.miss_empty;
        retries+=p.result.fixed_cache.overflow_retries;
    }
    finish(&p);
    assert(retired==2+REPS*(ADDS+2) && hits==(cold?0:(1+KEEP)*REPS));
    assert(misses==synced-sync && emit+misses+retries==emissions && retries==REPS);
    assert(empty==(KEEP?2:2+REPS));
    printf("\"%s\":{\"retired\":%lu,\"hits\":%lu,\"misses\":%lu,\"empty\":%lu,"
           "\"overflow_retries\":%lu,\"emits\":%lu,\"emitter_calls\":%lu,\"syncs\":%lu},",
           cold?"cold":"reused",retired,hits,misses,empty,retries,misses,emissions-emit,synced-sync);
}

int main(void)
{
    snapshots();
    invalidation();
    refusals();
    printf("{");
    trace(0);
    trace(1);
    printf("\"victim_bytes\":%lu,\"reserve_bytes\":%lu,\"refusals\":5,\"semantics_controls\":5,"
           "\"slot_untouched_on_too_small\":%lu,\"sync_total\":%lu}\n",victim_bytes,reserve_bytes,too_small,synced);
    return 0;
}
