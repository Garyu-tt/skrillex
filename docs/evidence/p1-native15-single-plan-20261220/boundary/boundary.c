/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Differential emission only. No generated instructions are executed. */
#include "x64_native_fixed_cache_dense.h"
#include <assert.h>
#include <stdio.h>
#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
#endif
#include <string.h>

#if !defined(__x86_64__) || defined(NDEBUG)
#error Requires AMD64 with assertions
#endif

typedef SkrAarch64EmitStatus Status;
typedef SkrAarch64EmitResult Result;
typedef SkrX64FixedCacheStats Stats;
typedef Status Dense(const UsirProgram *, uint8_t *, size_t, uint8_t **, Result *, Stats *);
extern Dense stock_dense, single_dense;
extern unsigned long stock_plans, stock_ops, single_plans, single_ops;
enum { GUARD=4096, ARENA=SKR_NATIVE_CODE_BARE_METAL_BYTES, BYTES=ARENA+2*GUARD,
       SLOT=SKR_X64_FIXED_CACHE_SLOT_BYTES, SLOTS=SKR_X64_FIXED_CACHE_SLOTS,
       RESERVE=SKR_X64_DENSE_OVERFLOW_OFFSET, CAP=SKR_X64_DENSE_OVERFLOW_BYTES };
_Static_assert(SLOT==4096 && SLOTS==1536 && CAP==65536 && RESERVE==SLOT*SLOTS,
               "wrong cache geometry");
static _Alignas(4096) uint8_t actual[BYTES], expected[BYTES];
static UsirInstruction ops[4100];
static UsirType types[4096];
static UsirProgram p;
static unsigned cases, valid, failed, retried;
static unsigned long old_plans, new_plans, old_ops, new_ops;

static void reset(void)
{
    assert(usir_program_init_borrowed(&p,ops,4100,types,4096)==USIR_STATUS_OK);
}

static UsirValue constant(uint64_t value)
{
    UsirValue v=usir_emit_value(&p,USIR_OP_CONSTANT,usir_type_integer(64),NULL,0,value,0);
    assert(v);
    return v;
}

static void effect(UsirOpcode op, UsirValue *inputs, unsigned n)
{
    assert(usir_emit_effect(&p,op,inputs,n,0,0)==USIR_STATUS_OK);
}

static void sized(size_t size)
{
    /* Single value. Prologue 4 + constant/spill 2 or 3 + dispatch 7.
     * Each i64 store costs 37 words, with a shared 3-word fault exit. */
    reset();
    assert(size%4==0 && (size==52 || size/4>=16+37));
    size_t extra=size==52 ? 0 : size/4-16;
    size_t stores=extra/37, tail=extra%37;
    UsirValue v=constant((tail&1) ? 0x10001 : 1);
    UsirValue pair[]={v,v};
    for (size_t i=0;i<stores;++i) effect(USIR_OP_STORE,pair,2);
    for (size_t i=0;i<tail/2;++i) effect(USIR_OP_SET_REGISTER,&v,1);
    effect(USIR_OP_DISPATCH,&v,1);
    assert(usir_validate(&p,NULL,0)==USIR_STATUS_OK);
    Result sizing;
    assert(skr_aarch64_emit_machine(&p,NULL,0,&sizing)==SKR_AARCH64_EMIT_OK);
    assert(sizing.code_size==size && sizing.instruction_count==size/4);
}

enum Arg { NORMAL, NULL_PROGRAM, NULL_ARENA, NULL_CODE, NULL_RESULT, NULL_STATS };

static void check_case(const UsirProgram *program, size_t index, size_t size, Status wanted,
                       enum Arg arg, int fill)
{
    const int bad_call=arg==NULL_ARENA || arg==NULL_CODE || arg==NULL_RESULT || index>=SLOTS;
    const int planned=!bad_call && program!=NULL;
    const int success=wanted==SKR_AARCH64_EMIT_OK;
    const int reserve=success && size>SLOT;
    /* On failure dense leaves the caller's pointer alone for invalid arguments
     * rejected by its guard. Other failures leave it pointing at the slot. */
    size_t off=bad_call ? 0 : (reserve ? RESERVE : index*SLOT);
    uint8_t *arena=actual+GUARD;
    uint8_t *chosen=bad_call ? actual : arena+off;
    memset(expected,fill,sizeof expected);
    Result oracle;
    memset(&oracle,fill,sizeof oracle);
    Status oracle_status=skr_aarch64_emit_machine(bad_call ? NULL : program,
        bad_call ? NULL : expected+GUARD+off, bad_call ? 0 : (reserve ? CAP : SLOT),
        arg==NULL_RESULT ? NULL : &oracle);
    assert(oracle_status==wanted);
    if (arg!=NULL_RESULT) assert(oracle.status==wanted && oracle.code_size==size);
    const size_t start=success ? GUARD+off : 0, end=success ? start+size : 0;
    memset(actual,fill,sizeof actual);
    /* Check the unpatched oracle independently, including guard bytes. */
    assert(start<=end && end<BYTES);
    assert(memcmp(actual,expected,start)==0);
    assert(memcmp(actual+end,expected+end,BYTES-end)==0);
    for (int pass=0;pass<2;++pass) {
        Dense *emit=pass ? single_dense : stock_dense;
        unsigned long *plans=pass ? &single_plans : &stock_plans;
        unsigned long *count=pass ? &single_ops : &stock_ops;
        *plans=*count=0;
        memset(actual,fill,sizeof actual);
        Result result;
        memset(&result,fill,sizeof result);
        uint8_t *out=actual;
        Stats stats={0};
#if defined(__SANITIZE_ADDRESS__)
        /* A transient store outside the allowed result must fail as well. */
        __asan_poison_memory_region(actual,start);
        __asan_poison_memory_region(actual+end,BYTES-end);
        assert(__asan_address_is_poisoned(actual+end));
        if (success) {
            assert(__asan_address_is_poisoned(actual+start-1));
            assert(!__asan_address_is_poisoned(actual+start));
            assert(!__asan_address_is_poisoned(actual+end-1));
        }
#endif
        Status status=emit(program, arg==NULL_ARENA ? NULL : arena,index,
                           arg==NULL_CODE ? NULL : &out,arg==NULL_RESULT ? NULL : &result,
                           arg==NULL_STATS ? NULL : &stats);
#if defined(__SANITIZE_ADDRESS__)
        __asan_unpoison_memory_region(actual,BYTES);
#endif
        assert(status==wanted && out==chosen && memcmp(&result,&oracle,sizeof result)==0);
        assert(memcmp(actual,expected,sizeof actual)==0);
        unsigned retry=reserve && !pass;
        assert(*plans==(unsigned long)planned+retry);
        assert(*count==*plans*(program ? program->instruction_count : 0));
        if (arg!=NULL_STATS) {
            assert(stats.emitter_calls==1u+retry && stats.overflow_retries==retry);
            assert(!stats.overflow && !stats.overflow_executions);
        }
        if (pass) { new_plans+=*plans; new_ops+=*count; }
        else { old_plans+=*plans; old_ops+=*count; }
    }
    ++cases;
    if (success) ++valid;
    else ++failed;
    if (reserve) ++retried;
}

static void negative_tests(int fill)
{
    sized(4112);
    for (enum Arg a=NULL_PROGRAM;a<=NULL_RESULT;++a)
        check_case(a==NULL_PROGRAM ? NULL : &p,17,0,SKR_AARCH64_EMIT_INVALID_ARGUMENT,a,fill);
    check_case(&p,SLOTS,0,SKR_AARCH64_EMIT_INVALID_ARGUMENT,NORMAL,fill);
    check_case(&p,SIZE_MAX,0,SKR_AARCH64_EMIT_INVALID_ARGUMENT,NORMAL,fill);
    check_case(&p,17,4112,SKR_AARCH64_EMIT_OK,NULL_STATS,fill);
    /* Late invalid opcode and missing terminator, after a reserve-sized prefix. */
    sized(65536);
    p.instructions[p.instruction_count-1].opcode=USIR_OP_INVALID;
    check_case(&p,0,0,SKR_AARCH64_EMIT_INVALID_PROGRAM,NORMAL,fill);
    --p.instruction_count;
    check_case(&p,SLOTS-1,0,SKR_AARCH64_EMIT_INVALID_PROGRAM,NORMAL,fill);
    sized(4096);
    p.instructions[1].inputs[0]=0;
    check_case(&p,15,0,SKR_AARCH64_EMIT_INVALID_PROGRAM,NORMAL,fill);
    reset();
    check_case(&p,0,0,SKR_AARCH64_EMIT_INVALID_PROGRAM,NORMAL,fill);
    effect(USIR_OP_RETURN,NULL,0);
    assert(usir_validate(&p,NULL,0)==USIR_STATUS_OK);
    check_case(&p,0,0,SKR_AARCH64_EMIT_UNSUPPORTED_OPCODE,NORMAL,fill);
    reset();
    UsirValue last=0;
    for (unsigned i=0;i<4096;++i) last=constant(i);
    effect(USIR_OP_DISPATCH,&last,1);
    assert(usir_validate(&p,NULL,0)==USIR_STATUS_OK);
    check_case(&p,0,0,SKR_AARCH64_EMIT_REGISTER_EXHAUSTED,NORMAL,fill);
}

int main(void)
{
    const unsigned sizes[]={52,4092,4096,4100,4112,65532,65536,65540,65552,69632};
    printf("{\"rows\":[");
    for (size_t i=0;i<sizeof sizes/sizeof *sizes;++i) {
        size_t n=sizes[i];
        sized(n);
        Status status=n>CAP ? SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL : SKR_AARCH64_EMIT_OK;
        unsigned long a=old_plans,b=new_plans;
        for (int fill=0;fill<=0xff;fill+=0xff) {
            check_case(&p,0,n,status,NORMAL,fill);
            check_case(&p,SLOTS-1,n,status,NORMAL,fill);
        }
        printf("%s[%zu,%zu,\"%s\",%lu,%lu]",i ? "," : "",n,p.instruction_count,
               n>CAP ? "reject" : n>SLOT ? "reserve" : "slot",(old_plans-a)/4,(new_plans-b)/4);
    }
    negative_tests(0);
    negative_tests(0xff);
    assert(old_plans-new_plans==retried && cases==valid+failed);
    printf("],\"cases\":%u,\"succeeded\":%u,\"rejected\":%u,\"reserve\":%u,"
           "\"preflights\":[%lu,%lu],\"input_ops_at_preflight\":[%lu,%lu]}\n",
           cases,valid,failed,retried,old_plans,new_plans,old_ops,new_ops);
    return 0;
}
