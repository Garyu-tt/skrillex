/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

static const uint8_t g04_store[] = {0x0f,0x13,0x83,0x3c,0x02,0,0};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static unsigned long count;

static void putdisp(uint8_t *code, size_t *n, uint64_t address) {
    for (unsigned i=0; i<4; ++i) code[(*n)++]=(uint8_t)(address>>(i*8));
}

static size_t encode_store(uint8_t *code, SkrX64SystemState *s, unsigned pd, unsigned hi,
                           unsigned reg, unsigned wide, unsigned form, uint64_t address) {
    size_t n=0;
    if (pd) code[n++]=0x66;
    if (form==2 || form==4) code[n++]=0x67;
    if (form==3 || form==4) {
        code[n++]=form==3 ? 0x64 : 0x65;
        if (form==3) s->segment_bases.fs=0x1000;
        else s->segment_bases.gs=0x1000;
        address-=0x1000;
    }
    code[n++]=(uint8_t)(0x40 | (wide<<3) | ((reg>>3)<<2) | (form==5 ? 3 : 0));
    code[n++]=0x0f;
    code[n++]=hi ? 0x17 : 0x13;
    const unsigned r=(reg&7)<<3;
    if (form==1) {
        code[n++]=(uint8_t)(r|5);
        putdisp(code,&n,address-(s->rip+n+4));
    } else if (form==5) {
        code[n++]=(uint8_t)(0x44|r);
        code[n++]=0x8c;
        code[n++]=4;
        s->registers[12]=address-36;
        s->registers[9]=8;
    } else {
        code[n++]=(uint8_t)(r|2);
        s->registers[2]=address;
        if (form==2 || form==4) s->registers[2]|=UINT64_C(0x9265000000000000);
    }
    return n;
}

static void check_store(Fixture *f, SkrX64SystemState *s, SkrX64RunMode mode,
                        const uint8_t *code, size_t n, unsigned at, unsigned src, unsigned hi) {
    const SkrX64SystemInstruction d=skr_x64_decode_system(code,n,s->rip);
    assert(d.opcode==SKR_X64_SYSTEM_SSE_MOVE_STORE && d.length==n);
    assert(d.register_index==src && d.width==8 && !d.alignment && d.immediate==8*hi);
    const SkrX64SystemState before=*s;
    uint8_t expected[sizeof f->data];
    memcpy(expected,f->data,sizeof expected);
    memcpy(expected+at,s->fx.xmm[src]+8*hi,8);
    SkrX64RunResult r;
    assert(run(f,s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && s->rip==before.rip+n && r.memory_width==8);
    assert(r.memory_address==DATA_VA+at && !r.mmio_accesses && !f->mmio_calls);
    assert(!memcmp(expected,f->data,sizeof expected));
    assert(!memcmp(&s->fx,&before.fx,sizeof s->fx));
    unchanged(s,&before);
    const unsigned bits=PTE_A|PTE_D;
    assert((leaf(f,DATA_VA)&bits)==bits);
    assert((leaf(f,DATA_VA+PAGE)&bits)==(at+8>PAGE ? bits : 0));
    ++count;
}

static void values(SkrX64RunMode mode) {
    /* Actual first and second stores in the original G04 libgallium.
     * Synthetic RBX and data. */
    for (unsigned i=0; i<2; ++i) {
        Fixture f; init(&f);
        SkrX64SystemState s=initial();
        s.registers[3]=DATA_VA+3;
        uint8_t code[sizeof g04_store];
        memcpy(code,g04_store,sizeof code);
        if (i) code[3]=0x50;
        check_store(&f,&s,mode,code,sizeof code,i ? 0x253 : 0x23f,0,0);
    }
    const unsigned offsets[]={0,1,15,PAGE-8,PAGE-7,PAGE-1};
    for (unsigned pd=0; pd<2; ++pd) for (unsigned hi=0; hi<2; ++hi)
    for (unsigned reg=0; reg<16; ++reg) for (unsigned wide=0; wide<2; ++wide)
    for (unsigned form=0; form<6; ++form) for (unsigned j=0; j<6; ++j) {
        Fixture f; init(&f);
        SkrX64SystemState s=initial();
        s.fx.mxcsr=0x3f;
        s.x87.status=0x8081;
        s.x87.control=0x37e;
        uint8_t code[15];
        const size_t n=encode_store(code,&s,pd,hi,reg,wide,form,DATA_VA+offsets[j]);
        check_store(&f,&s,mode,code,n,offsets[j],reg,hi);
    }
}

static void half_faults(SkrX64RunMode mode) {
    for (unsigned pd=0; pd<2; ++pd) for (unsigned hi=0; hi<2; ++hi)
    for (unsigned fail=0; fail<5; ++fail) {
        Fixture f; init(&f);
        SkrX64SystemState s=initial();
        const uint64_t page=DATA_VA+PAGE;
        if (fail==0) pte(&f,page,0);
        if (fail==1) pte(&f,page,leaf(&f,page)&~PTE_U);
        if (fail==2) pte(&f,page,leaf(&f,page)&~PTE_W);
        if (fail==3) pte(&f,page,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if (fail==4) pte(&f,page,UINT64_C(0x670000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        uint8_t code[15], data[sizeof f.data];
        const size_t n=encode_store(code,&s,pd,hi,15,1,0,page-3);
        const SkrX64SystemState before=s;
        memcpy(data,f.data,sizeof data);
        SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==
               (fail<3 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
        assert(!r.instructions && s.rip==before.rip && !memcmp(data,f.data,sizeof data));
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !(leaf(&f,page)&(PTE_A|PTE_D)));
        assert(!f.mmio_calls && !memcmp(&s.fx,&before.fx,sizeof s.fx));
        unchanged(&s,&before);
        ++count;
    }
    for (unsigned pd=0; pd<2; ++pd) for (unsigned hi=0; hi<2; ++hi)
    for (unsigned controls=0; controls<8; ++controls) for (unsigned kind=0; kind<3; ++kind) {
        Fixture f; init(&f); install_fault_gates(&f);
        SkrX64SystemState s=initial();
        s.registers[2]=UINT64_C(0x800000000000);
        if (controls&1) f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if (controls&2) f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if (controls&4) f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        uint8_t code[6]; size_t n=0;
        if (pd) code[n++]=0x66;
        if (kind==1) code[n++]=0xf0;
        code[n++]=0x0f;
        code[n++]=hi ? 0x17 : 0x13;
        code[n++]=kind==2 ? 0xc2 : 0x02;
        const unsigned vector=kind || (controls&5) ? 6 : (controls&2) ? 7 : 13;
        const SkrX64SystemState before=s;
        SkrX64RunResult r;
        assert(run(&f,&s,code,n,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.interrupt_vector==vector && r.exception_entries==1 && !f.mmio_calls);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx) && !memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(s.cr2==before.cr2 && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        ++count;
    }
}

static void decoding(void) {
    for (size_t n=2; n<sizeof g04_store; ++n) {
        SkrX64SystemInstruction d=skr_x64_decode_system(g04_store,n,CODE_VA);
        assert(d.opcode==SKR_X64_SYSTEM_NONE && d.incomplete);
    }
    for (unsigned hi=0; hi<2; ++hi) {
        const uint8_t op=hi ? 0x17 : 0x13;
        const uint8_t simple[]={0x66,0x0f,op,0x00};
        for (size_t skip=0; skip<2; ++skip) {
            const SkrX64SystemInstruction a=skr_x64_decode_system(simple+skip,4-skip,CODE_VA);
            assert(a.opcode==SKR_X64_SYSTEM_SSE_MOVE_STORE && a.length==4-skip &&
                   a.register_index==0 && a.width==8 && !a.alignment && a.immediate==hi*8);
        }
        const uint8_t bad[][5]={{0xf2,0x0f,op,0x02,0},{0xf3,0x0f,op,0x02,0},
                                {0xf3,0x66,0x0f,op,0x02},{0x66,0xf2,0x0f,op,0x02}};
        for (size_t j=0; j<sizeof bad/sizeof bad[0]; ++j)
            assert(skr_x64_decode_system(bad[j],5,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
        uint8_t pad[16]; memset(pad,0x66,sizeof pad);
        pad[13]=0x0f; pad[14]=op; pad[15]=0x02;
        assert(skr_x64_decode_system(pad+1,15,CODE_VA).length==15);
        assert(skr_x64_decode_system(pad,16,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
        const uint8_t rex[]={0x44,0x66,0x0f,op,0x02};
        const SkrX64SystemInstruction d=skr_x64_decode_system(rex,sizeof rex,CODE_VA);
        assert(d.opcode==SKR_X64_SYSTEM_SSE_MOVE_STORE && d.register_index==0);
    }
}

static void test_half(SkrX64RunMode mode) {
    count=0;
    values(mode);
    half_faults(mode);
    assert(count==4726);
    printf("Legacy XMM half stores %s PASS cases=%lu\n",
           mode==SKR_X64_RUN_NATIVE ? "AArch64" : "USIR",count);
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    decoding();
    test_half(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        test_half(SKR_X64_RUN_NATIVE);
#else
    assert(skr_x64_decode_system(g04_store,sizeof g04_store,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    for (unsigned hi=0; hi<2; ++hi) {
        const uint8_t code[]={0x66,0x0f,hi ? 0x17 : 0x13,0x00};
        for (size_t skip=0; skip<2; ++skip)
            assert(skr_x64_decode_system(code+skip,4-skip,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    }
    puts("Legacy XMM half stores default profile unchanged");
#endif
    return 0;
}
