/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "skrillex/x86_softfloat.h"

static const uint8_t sf_opcode[5] = {0x58,0x5c,0x59,0x5e,0x51};
static const uint8_t sf_prefix[4] = {0,0x66,0xf3,0xf2};
static size_t sf_encoding(uint8_t *code, unsigned format, unsigned operation,
                          unsigned destination, unsigned source, unsigned memory, unsigned rex_w) {
    size_t n = 0;
    if (sf_prefix[format]) code[n++] = sf_prefix[format];
    code[n++] = (uint8_t)(0x40u | (rex_w << 3) | ((destination >> 3) << 2) | (source >> 3));
    code[n++] = 0x0f; code[n++] = sf_opcode[operation];
    code[n++] = (uint8_t)((memory ? 0 : 0xc0) | ((destination & 7u) << 3) | (source & 7u));
    return n;
}

#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
#include "../source/linux_direct_sha256.h"
#include <stdlib.h>
#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>
#endif

typedef struct SfVector { uint8_t bytes[16]; uint32_t mxcsr; } SfVector;
static uint64_t sf_calls;
static unsigned sf_width(unsigned format) { return format & 1u ? 8 : 4; }
static uint64_t sf_random(uint64_t *state) {
    *state ^= *state << 13; *state ^= *state >> 7; *state ^= *state << 17; return *state;
}
static uint64_t sf_word(const uint8_t *bytes, unsigned width) {
    uint64_t v=0; for(unsigned i=0;i<width;++i)v|=(uint64_t)bytes[i]<<(8u*i); return v;
}
static void sf_put(uint8_t *bytes, uint64_t value, unsigned width) {
    for(unsigned i=0;i<width;++i)bytes[i]=(uint8_t)(value>>(8u*i));
}
static const uint32_t sf_edges32[] = {0,0x80000000,0x3f800000,0xbf800000,0x7f800000,
    0xff800000,0x7f7fffff,1,0x007fffff,0x00800000,0x33800000,0x3f800001,0x7fc12345,0x7f812345,0xffc23456,0xff823456};
static const uint64_t sf_edges64[] = {0,UINT64_C(0x8000000000000000),UINT64_C(0x3ff0000000000000),
    UINT64_C(0xbff0000000000000),UINT64_C(0x7ff0000000000000),UINT64_C(0xfff0000000000000),
    UINT64_C(0x7fefffffffffffff),1,UINT64_C(0x000fffffffffffff),UINT64_C(0x0010000000000000),
    UINT64_C(0x3ca0000000000000),UINT64_C(0x3ff0000000000001),UINT64_C(0x7ff8123456789abc),
    UINT64_C(0x7ff0123456789abc),UINT64_C(0xfff823456789abcd),UINT64_C(0xfff023456789abcd)};
static void sf_values(uint8_t *bytes, unsigned width, unsigned sample, uint64_t *seed) {
    assert(width==4 || width==8);
    for(unsigned offset=0;offset<16;offset+=width) {
        const unsigned lane=offset/width;
        uint64_t word=sample<32 ? (width==4 ? sf_edges32[(sample+lane*5)%16] : sf_edges64[(sample+lane*5)%16]) : sf_random(seed);
        /* Spell out the fixed buffer boundary for optimized GCC builds. */
        for(unsigned byte=0;byte<width && offset+byte<16;++byte)
            bytes[offset+byte]=(uint8_t)(word>>(8u*byte));
    }
}

#if defined(__x86_64__)
#define SF_HARDWARE(insn) do { \
    SfVector out; uint32_t saved, after; \
    if (memory) { \
        __asm__ volatile("stmxcsr %[saved]\n\tldmxcsr %[control]\n\t" \
            "movdqu %[left], %%xmm0\n\t" insn " %[right], %%xmm0\n\t" \
            "movdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [saved] "=m"(saved), [after] "=m"(after), [out] "=m"(out.bytes) \
            : [control] "m"(control), [left] "m"(*(const uint8_t (*)[16])left), \
              [right] "m"(*(const uint8_t (*)[16])right) : "xmm0", "memory"); \
    } else { \
        __asm__ volatile("stmxcsr %[saved]\n\tldmxcsr %[control]\n\t" \
            "movdqu %[left], %%xmm0\n\tmovdqu %[right], %%xmm1\n\t" insn " %%xmm1, %%xmm0\n\t" \
            "movdqu %%xmm0, %[out]\n\tstmxcsr %[after]\n\tldmxcsr %[saved]" \
            : [saved] "=m"(saved), [after] "=m"(after), [out] "=m"(out.bytes) \
            : [control] "m"(control), [left] "m"(*(const uint8_t (*)[16])left), \
              [right] "m"(*(const uint8_t (*)[16])right) : "xmm0", "xmm1", "memory"); \
    } \
    out.mxcsr=after; return out; \
} while(0)
static SfVector sf_hardware(unsigned format,unsigned operation,const uint8_t *left,
                             const uint8_t *right,uint32_t control,unsigned memory) {
    switch(format*5+operation) {
    case 0: SF_HARDWARE("addps");
    case 1: SF_HARDWARE("subps");
    case 2: SF_HARDWARE("mulps");
    case 3: SF_HARDWARE("divps");
    case 4: SF_HARDWARE("sqrtps");
    case 5: SF_HARDWARE("addpd");
    case 6: SF_HARDWARE("subpd");
    case 7: SF_HARDWARE("mulpd");
    case 8: SF_HARDWARE("divpd");
    case 9: SF_HARDWARE("sqrtpd");
    case 10: SF_HARDWARE("addss");
    case 11: SF_HARDWARE("subss");
    case 12: SF_HARDWARE("mulss");
    case 13: SF_HARDWARE("divss");
    case 14: SF_HARDWARE("sqrtss");
    case 15: SF_HARDWARE("addsd");
    case 16: SF_HARDWARE("subsd");
    case 17: SF_HARDWARE("mulsd");
    case 18: SF_HARDWARE("divsd");
    case 19: SF_HARDWARE("sqrtsd");
    }
    abort();
}
static SfVector sf_expected(unsigned format,unsigned operation,const uint8_t *left,
                             const uint8_t *right,uint32_t control,unsigned memory) {
    /* Align only oracle scratch, independently of the guest's virtual address.
     * Hardware boundary controls below call sf_hardware directly. */
    _Alignas(16) uint8_t a[16],b[16];memcpy(a,left,16);memcpy(b,right,16);
    return sf_hardware(format,operation,a,b,control,memory);
}
static void sf_native_capability(void) {
    _Alignas(16) uint8_t image[512];
    __asm__ volatile("fxsave64 %0" : "=m"(image));
    uint32_t mask;memcpy(&mask,image+28,4);
    if(!(mask&0x40u)){fputs("AMD64 DAZ capability required\n",stderr);exit(77);}
}
#else
static SfVector sf_expected(unsigned format,unsigned operation,const uint8_t *left,
                             const uint8_t *right,uint32_t control,unsigned memory) {
    (void)memory; SfVector out;memcpy(out.bytes,left,16);out.mxcsr=control;
    const unsigned width=sf_width(format),total=format<2?16:width;
    for(unsigned i=0;i<total;i+=width){
        uint64_t a=sf_word(operation==SKR_X86_FLOAT_SQRT?right+i:left+i,width),b=sf_word(right+i,width);
        SkrX86FloatResult lane;
        assert((width==4?skr_x86_float32_masked((SkrX86FloatOperation)operation,(uint32_t)a,(uint32_t)b,control,&lane):
            skr_x86_float64_masked((SkrX86FloatOperation)operation,a,b,control,&lane))==SKR_X86_FLOAT_OK);
        sf_put(out.bytes+i,lane.bits,width);out.mxcsr|=lane.exceptions;
    }
    return out;
}
#endif
static void sf_unchanged(const SkrX64SystemState *state,const SkrX64SystemState *before,unsigned destination) {
    SkrX64SystemState expected=*before;expected.fx.mxcsr=state->fx.mxcsr;
    unchanged(state,&expected);
    for(unsigned i=0;i<16;++i)if(i!=destination)assert(!memcmp(state->fx.xmm[i],before->fx.xmm[i],16));
}
static void sf_hash_number(Sha256 *hash,uint64_t value,unsigned n) {
    uint8_t bytes[8];sf_put(bytes,value,n);sha256_update(hash,bytes,n);
}
static void sf_one(SkrX64RunMode mode,unsigned format,unsigned operation,unsigned control,
                   unsigned sample,unsigned dst,unsigned src,unsigned memory,unsigned w,Sha256 *hash) {
    Fixture f;init(&f);SkrX64SystemState s=initial();
    uint64_t seed=UINT64_C(0x9e3779b97f4a7c15)^((uint64_t)format<<48)^((uint64_t)operation<<40)^((uint64_t)control<<32)^sample;
    uint8_t source[16];sf_values(s.fx.xmm[dst],sf_width(format),sample,&seed);sf_values(source,sf_width(format),sample*7+1,&seed);
    if(memory){memcpy(f.data,source,16);s.registers[src]=DATA_VA;}
    else memcpy(s.fx.xmm[src],source,16);
    const uint32_t mxcsr=0x1f80u|((control&3u)<<13)|(control&4u?0x40u:0)|(control&8u?0x8000u:0)|(sample&0x3fu);
    s.fx.mxcsr=mxcsr;const SkrX64SystemState before=s;
    const SfVector expected=sf_expected(format,operation,before.fx.xmm[dst],memory?f.data:before.fx.xmm[src],mxcsr,memory);
    uint8_t code[15];size_t n=sf_encoding(code,format,operation,dst,src,memory,w);SkrX64RunResult result;
    const SkrX64RunStatus status=run(&f,&s,code,n,0,mode,&result);
    if(status!=SKR_X64_RUN_BUDGET_EXHAUSTED||memcmp(s.fx.xmm[dst],expected.bytes,16)||s.fx.mxcsr!=expected.mxcsr){
        fprintf(stderr,"SSE mismatch format=%u op=%u control=%u sample=%u dst=%u src=%u memory=%u w=%u status=%d mxcsr=%08x/%08x\n",format,operation,control,sample,dst,src,memory,w,status,s.fx.mxcsr,expected.mxcsr);abort();
    }
    assert(result.instructions==1&&s.rip==before.rip+n&&!result.mmio_accesses&&!f.mmio_calls);
    sf_unchanged(&s,&before,dst);
    for(unsigned i=0;i<sizeof f.data;++i)assert(f.data[i]==(memory&&i<16?source[i]:0xa5));
    if(memory){assert(result.memory_address==DATA_VA&&result.memory_width==(format<2?16:sf_width(format)));assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);}
    else assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
    if(hash){sf_hash_number(hash,format,4);sf_hash_number(hash,operation,4);sf_hash_number(hash,mxcsr,4);sf_hash_number(hash,sample,4);sha256_update(hash,s.fx.xmm[dst],16);sf_hash_number(hash,s.fx.mxcsr,4);}
    ++sf_calls;
}
static void sf_matrix(SkrX64RunMode mode,char digest[65]) {
    Sha256 hash;sha256_init(&hash);
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op)for(unsigned control=0;control<16;++control)for(unsigned sample=0;sample<64;++sample){
        const unsigned memory=sample&1u,dst=(sample+format*4)%16,src=memory?10:(sample*7+1)%16;
        sf_one(mode,format,op,control,sample,dst,src,memory,(sample>>1)&1u,&hash);
    }
    uint32_t words[8];sha256_finish(&hash,words);for(unsigned i=0;i<8;++i)snprintf(digest+i*8,9,"%08" PRIx32,words[i]);
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op)for(unsigned dst=0;dst<16;++dst)for(unsigned src=0;src<16;++src)for(unsigned w=0;w<2;++w)
        sf_one(mode,format,op,(dst+src)%16,32+(dst*5+src)%32,dst,src,0,w,NULL);
}
static void sf_address_forms(SkrX64RunMode mode) {
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op)for(unsigned seg=0;seg<3;++seg)for(unsigned a32=0;a32<2;++a32)for(unsigned rip=0;rip<2;++rip){
        Fixture f;init(&f);SkrX64SystemState s=initial();uint8_t code[15];size_t n=0;
        const uint64_t address=DATA_VA+0x100,base=seg?0x1000:0;
        if(a32)code[n++]=0x67;
        if(seg)code[n++]=seg==1?0x64:0x65;
        if(sf_prefix[format])code[n++]=sf_prefix[format];
        code[n++]=rip?0x4c:0x4f;code[n++]=0x0f;code[n++]=sf_opcode[op];code[n++]=rip?0x0d:0x4c;
        if(rip){uint32_t disp=(uint32_t)(address-base-WITNESS_PC-(n+4));for(unsigned i=0;i<4;++i)code[n++]=(uint8_t)(disp>>(8u*i));}
        else{code[n++]=0xa5;code[n++]=0x20;s.registers[13]=address-base-0x60+(a32?UINT64_C(0x100000000):0);s.registers[12]=16+(a32?UINT64_C(0x100000000):0);}
        s.segment_bases.fs=seg==1?base:0;s.segment_bases.gs=seg==2?base:0;
        uint64_t seed=1;sf_values(f.data+0x100,sf_width(format),4+op,&seed);s.fx.mxcsr=0x1f80;
        const SkrX64SystemState before=s;const SfVector expected=sf_expected(format,op,s.fx.xmm[9],f.data+0x100,s.fx.mxcsr,1);
        SkrX64RunResult result;assert(run(&f,&s,code,n,0,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(result.memory_address==address&&result.instructions==1);assert(!memcmp(s.fx.xmm[9],expected.bytes,16)&&s.fx.mxcsr==expected.mxcsr);sf_unchanged(&s,&before,9);++sf_calls;
    }
    /* Decoder precedence: last REX wins; any later legacy prefix cancels REX. */
    const uint8_t last_rex[]={0x4d,0x44,0x0f,0x58,0xc1};
    const uint8_t cancelled_rex[]={0x4d,0x66,0x0f,0x58,0xc1};
    const uint8_t ignored_xw[]={0x4a,0x0f,0x58,0xc1};
    SkrX64SystemInstruction d=skr_x64_decode_system(last_rex,sizeof last_rex,WITNESS_PC);assert(d.register_index==8&&(d.immediate&15)==1&&d.length==sizeof last_rex);
    d=skr_x64_decode_system(cancelled_rex,sizeof cancelled_rex,WITNESS_PC);assert(d.register_index==0&&(d.immediate&15)==1&&d.width==8);
    d=skr_x64_decode_system(ignored_xw,sizeof ignored_xw,WITNESS_PC);assert(d.register_index==0&&(d.immediate&15)==1&&d.width==4);
}
static void sf_faults(SkrX64RunMode mode) {
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op){
        /* Missing exception masks and every reserved MXCSR bit refuse before
         * touching an intentionally misaligned MMIO operand. */
        for(unsigned control=0;control<22;++control)for(unsigned memory=0;memory<2;++memory){
            Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[10]=DATA_VA+1;
            s.fx.mxcsr=control<6 ? 0x1f80u&~(1u<<(control+7)) : 0x1f80u|(1u<<(control+10));
            pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_U|PTE_NX);
            const SkrX64SystemState before=s;uint8_t code[15];size_t n=sf_encoding(code,format,op,0,memory?10:1,memory,1);SkrX64RunResult result;
            assert(run(&f,&s,code,n,0,mode,&result)==SKR_X64_RUN_UNSUPPORTED_GUEST&&result.instructions==0&&s.rip==before.rip);unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));assert(!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++sf_calls;
        }
        for(unsigned controls=1;controls<8;++controls){
            Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[10]=DATA_VA+1;
            if(controls&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
            if(controls&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
            if(controls&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
            pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_U|PTE_NX);const SkrX64SystemState before=s;
            uint8_t code[15];size_t n=sf_encoding(code,format,op,0,10,1,0);SkrX64RunResult result;
            assert(run(&f,&s,code,n,1,mode,&result)==SKR_X64_RUN_HALTED);assert(result.exception_entries==1&&result.interrupt_vector==((controls&5)?6u:7u));assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));assert(!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++sf_calls;
        }
        {
            Fixture f;init(&f);install_fault_gates(&f);f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;SkrX64SystemState s=initial();s.registers[10]=DATA_VA;const SkrX64SystemState before=s;
            uint8_t code[15]={0xf0};size_t n=1+sf_encoding(code+1,format,op,0,10,1,0);SkrX64RunResult result;
            assert(run(&f,&s,code,n,1,mode,&result)==SKR_X64_RUN_HALTED&&result.interrupt_vector==6&&result.exception_entries==1);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++sf_calls;
        }
        for(unsigned failure=0;failure<4;++failure){
            Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[10]=DATA_VA+PAGE;
            if(failure==0)pte(&f,DATA_VA+PAGE,0);
            if(failure==1)pte(&f,DATA_VA+PAGE,(DATA_PA+PAGE)|PTE_P|PTE_NX);
            if(failure==2)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_U|PTE_NX);
            if(failure==3)s.registers[10]=UINT64_C(0x0000800000000000);
            const SkrX64SystemState before=s;uint8_t code[15];size_t n=sf_encoding(code,format,op,0,10,1,0);SkrX64RunResult result;
            assert(run(&f,&s,code,n,0,mode,&result)!=SKR_X64_RUN_BUDGET_EXHAUSTED);assert(!result.instructions&&s.rip==before.rip);unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));assert(!f.mmio_calls&&!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));if(failure<2)assert(result.interrupt_vector==14&&s.cr2==DATA_VA+PAGE);++sf_calls;
        }
        for(unsigned offset=1;offset<(format<2?16:sf_width(format));++offset)for(unsigned absent=0;absent<2;++absent){
            Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[10]=DATA_VA+PAGE-offset;if(absent)pte(&f,DATA_VA+PAGE,0);
            const SkrX64SystemState before=s;uint8_t code[15];size_t n=sf_encoding(code,format,op,0,10,1,0);SkrX64RunResult result;
            const SkrX64RunStatus status=run(&f,&s,code,n,format<2,mode,&result);
            if(format<2){assert(status==SKR_X64_RUN_HALTED&&result.interrupt_vector==13&&result.exception_entries==1);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));}
            else if(absent){assert(status!=SKR_X64_RUN_BUDGET_EXHAUSTED&&!result.instructions&&s.cr2==DATA_VA+PAGE);unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));}
            else{assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&result.instructions==1);const SfVector expected=sf_expected(format,op,before.fx.xmm[0],f.data+PAGE-offset,before.fx.mxcsr,1);assert(!memcmp(s.fx.xmm[0],expected.bytes,16)&&s.fx.mxcsr==expected.mxcsr);}
            if(format<2||absent)assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
            ++sf_calls;
        }
        /* The exact end of a read operand never fetches the next page. */
        Fixture f;init(&f);SkrX64SystemState s=initial();unsigned bytes=format<2?16:sf_width(format);s.registers[10]=DATA_VA+PAGE-bytes;pte(&f,DATA_VA+PAGE,0);SkrX64RunResult result;uint8_t code[15];size_t n=sf_encoding(code,format,op,0,10,1,0);assert(run(&f,&s,code,n,0,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED&&result.instructions==1);++sf_calls;
    }
}
static void sf_stream_and_alias(SkrX64RunMode mode) {
    Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+0x100;s.registers[10]=DATA_VA;
    sf_put(f.data+0x100,0x1f80,4);sf_put(s.fx.xmm[0],0x3f800000,4);sf_put(f.data,0x33800000,4);
    uint8_t code[]={0x0f,0xae,0x11,0xf3,0x41,0x0f,0x58,0x02,0x0f,0xae,0x19};
    memcpy(f.code+WITNESS_PC-CODE_VA,code,sizeof code);SkrX64SystemConfig c=config(&f,0);SkrX64RunResult result;
    assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,3,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(result.instructions==3&&s.fx.mxcsr==0x1fa0&&sf_word(f.data+0x100,4)==0x1fa0&&sf_word(s.fx.xmm[0],4)==0x3f800000);++sf_calls;
    /* Load the leaf PTE through a guest alias: its staged A bit is an operand. */
    init(&f);s=initial();pte(&f,DATA_VA,(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U);const size_t index=table_offset(3,DATA_VA)-3*PAGE;s.registers[10]=DATA_VA+index;s.fx.mxcsr=0x1f80;
    uint8_t right[16]={0};sf_put(right,leaf(&f,DATA_VA)|PTE_A,8);const SfVector expected=sf_expected(3,0,s.fx.xmm[0],right,s.fx.mxcsr,1);
    uint8_t alias_code[15];size_t n=sf_encoding(alias_code,3,0,0,10,1,0);assert(run(&f,&s,alias_code,n,0,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);assert(!memcmp(s.fx.xmm[0],expected.bytes,16)&&s.fx.mxcsr==expected.mxcsr&&(leaf(&f,DATA_VA)&PTE_A));++sf_calls;
}
static void sf_boundaries(SkrX64RunMode mode) {
    const uint8_t full[]={0x67,0x64,0xf2,0x4f,0x0f,0x5e,0x8c,0xa5,0,0,0,0};
    for(size_t n=1;n<sizeof full;++n){Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-n;const SkrX64SystemState before=s;pte(&f,CODE_VA+PAGE,0);SkrX64RunResult result;assert(run(&f,&s,full,n,0,mode,&result)==SKR_X64_RUN_INTERRUPT_FAULT&&!result.instructions&&s.rip==before.rip);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));++sf_calls;}
    const uint8_t refused[][6]={{0x66,0xf3,0x0f,0x58,0xc1},{0xf3,0xf2,0x0f,0x58,0xc1},{0xc5,0xf8,0x58,0xc1},{0x62,0xf1,0x7c,0x08,0x58,0xc1}};
    const unsigned sizes[]={5,5,4,6};for(unsigned i=0;i<4;++i)assert(skr_x64_decode_system(refused[i],sizes[i],WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    uint8_t length15[16];memset(length15,0x67,13);length15[12]=0x0f;length15[13]=0x58;length15[14]=0xc1;
    SkrX64SystemInstruction d=skr_x64_decode_system(length15,15,WITNESS_PC);assert(d.opcode==SKR_X64_SYSTEM_SSE_FLOAT_REGISTER&&d.length==15);memmove(length15+1,length15,15);length15[0]=0x67;assert(skr_x64_decode_system(length15,16,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    Fixture f;init(&f);assert(!(skr_x64_cpuid(&f.paging,1,0).edx&((1u<<25)|(1u<<26))));
}
#if defined(__x86_64__)
static sigjmp_buf sf_jump;
static volatile sig_atomic_t sf_trap;
static void sf_signal(int signal,siginfo_t *info,void *context){(void)signal;(void)info;sf_trap=(sig_atomic_t)((ucontext_t*)context)->uc_mcontext.gregs[REG_TRAPNO];siglongjmp(sf_jump,1);}
static void sf_native_faults(void){
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);uint8_t *data=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(data!=MAP_FAILED);memset(data,0,2*page);assert(!mprotect(data+page,page,PROT_NONE));
    struct sigaction action={0},old;action.sa_sigaction=sf_signal;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);assert(!sigaction(SIGSEGV,&action,&old));
    uint32_t mxcsr;__asm__ volatile("stmxcsr %0":"=m"(mxcsr));uint8_t left[16]={0};
    for(volatile unsigned format=0;format<4;++format)for(volatile unsigned op=0;op<5;++op){
        sf_trap=0;if(!sigsetjmp(sf_jump,1)){SfVector value=sf_hardware(format,op,left,data+page-1,0x1f80,1);(void)value;assert(!"expected native memory fault");}
        __asm__ volatile("ldmxcsr %0"::"m"(mxcsr));assert(sf_trap==(format<2?13:14));
        SfVector value=sf_hardware(format,op,left,data+page-(format<2?16:sf_width(format)),0x1f80,1);(void)value;
    }
    assert(!sigaction(SIGSEGV,&old,NULL));assert(!munmap(data,2*page));puts("Native AMD64 operand boundary: 20 #GP/#PF and 20 exact-end reads PASS");
}
#endif
static void sf_all(SkrX64RunMode mode,const char *expected){
    uint32_t empty[8];sha256((const uint8_t*)"",0,empty);assert(empty[0]==0xe3b0c442&&empty[7]==0x7852b855);
    char digest[65];const uint64_t before=sf_calls;sf_matrix(mode,digest);sf_address_forms(mode);sf_faults(mode);sf_stream_and_alias(mode);sf_boundaries(mode);
    if(expected&&strcmp(digest,expected)){fprintf(stderr,"Guest corpus mismatch: expected %s got %s\n",expected,digest);exit(1);}
    printf("{\"mode\":\"%s\",\"matrix_cases\":20480,\"total_cases\":%" PRIu64 ",\"corpus_sha256\":\"%s\",\"status\":\"PASS\"}\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",sf_calls-before,digest);
}
#endif
int main(int argc,char **argv){
#ifdef SKR_DIAGNOSTIC_SSE_SOFTFLOAT
    const char *expected=NULL;
    if(argc==2&&strlen(argv[1])==64)expected=argv[1];
#if defined(__x86_64__)
    else if(argc==2&&!strcmp(argv[1],"--record-native"))expected=NULL;
#endif
    else{fputs("Supply the native-qualified 64-character corpus digest\n",stderr);return 2;}
#if defined(__x86_64__)
    sf_native_capability();sf_native_faults();uint32_t original,after;__asm__ volatile("stmxcsr %0":"=m"(original));
#endif
    sf_all(SKR_X64_RUN_REFERENCE,expected);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)sf_all(SKR_X64_RUN_NATIVE,expected);
#if defined(__x86_64__)
    __asm__ volatile("stmxcsr %0":"=m"(after));assert(after==original);
#endif
#else
    (void)argc;(void)argv;
    for(unsigned format=0;format<4;++format)for(unsigned op=0;op<5;++op)for(unsigned memory=0;memory<2;++memory){uint8_t code[15];size_t n=sf_encoding(code,format,op,0,memory?10:1,memory,1);assert(skr_x64_decode_system(code,n,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);}
    puts("Default/previous diagnostic profile: all 40 SoftFloat forms remain unavailable PASS");
#endif
    return 0;
}
