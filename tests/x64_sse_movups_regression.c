/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

static const uint8_t g06_store[] = {0x64,0x0f,0x11,0x00};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static unsigned long count;

/* G06 libEGL_mesa.so.0.0.0 +0x1e024, with synthetic negative TLS offset.
 * Exercise all three stores with nonzero input to detect short transfers. */
static void stores(SkrX64RunMode mode) {
    for (unsigned i=0; i<3; ++i) {
        Fixture f; init(&f);
        SkrX64SystemState s=initial();
        uint8_t next[]={0x64,0x0f,0x11,0x40,(uint8_t)(16*i)};
        const size_t n=i ? sizeof next : sizeof g06_store;
        const unsigned at=PAGE-7+16*i;
        s.segment_bases.fs=DATA_VA+PAGE+0x100;
        s.registers[0]=0-UINT64_C(0x107);
        const SkrX64SystemState before=s;
        uint8_t expected[sizeof f.data];
        memset(f.data,0xbd,sizeof f.data);
        memcpy(expected,f.data,sizeof expected);
        memcpy(expected+at,s.fx.xmm[0],16);
        SkrX64RunResult r;
        assert(run(&f,&s,i ? next : g06_store,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && s.rip==before.rip+n && r.memory_width==16);
        assert(r.memory_address==DATA_VA+at && !memcmp(f.data,expected,sizeof expected));
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));
        unchanged(&s,&before);
        ++count;
    }
}

static size_t encode(uint8_t *code, SkrX64SystemState *s, unsigned form, unsigned reg,
                     unsigned wide, unsigned store, uint64_t address) {
    size_t n=0;
    if (form==1 || form==3) {
        code[n++]=0x64;
        s->segment_bases.fs=DATA_VA+PAGE+0x100;
        address-=s->segment_bases.fs;
    }
    if (form==2) {
        code[n++]=0x65;
        code[n++]=0x67;
        s->segment_bases.gs=DATA_VA;
        address-=DATA_VA;
    }
    code[n++]=(uint8_t)(0x40 | (wide<<3) | ((reg>>3)<<2) | (form==4 ? 3 : 0));
    code[n++]=0x0f;
    code[n++]=store ? 0x11 : 0x10;
    unsigned r=(reg&7)<<3;
    if (form==3) {
        code[n++]=(uint8_t)(r|5);
        const uint64_t disp=address-(s->rip+n+4);
        for (unsigned i=0; i<4; ++i) code[n++]=(uint8_t)(disp>>(8*i));
    } else if (form==4) {
        code[n++]=(uint8_t)(r|0x44);
        code[n++]=0x8c;
        code[n++]=4;
        s->registers[12]=address-36;
        s->registers[9]=8;
    } else {
        code[n++]=(uint8_t)(r|0x40);
        code[n++]=32;
        s->registers[0]=address-32+(form==2 ? UINT64_C(0x1234000000000000) : 0);
    }
    return n;
}

static void memory(SkrX64RunMode mode) {
    for (unsigned form=0; form<5; ++form) for (unsigned reg=0; reg<16; ++reg)
    for (unsigned wide=0; wide<2; ++wide) for (unsigned store=0; store<2; ++store)
    for (unsigned shift=0; shift<16; ++shift) {
        Fixture f; init(&f);
        SkrX64SystemState s=initial();
        const unsigned at=PAGE-16+shift;
        uint8_t code[15], expected[sizeof f.data];
        const size_t n=encode(code,&s,form,reg,wide,store,DATA_VA+at);
        const SkrX64SystemState before=s;
        SkrX64SystemState after=s;
        for (unsigned i=0; i<16; ++i) f.data[at+i]=(uint8_t)(0xff-7*i);
        memcpy(expected,f.data,sizeof expected);
        if (store) memcpy(expected+at,s.fx.xmm[reg],16);
        else memcpy(after.fx.xmm[reg],f.data+at,16);
        SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && s.rip==before.rip+n && r.memory_width==16);
        assert(r.memory_address==DATA_VA+at && !r.mmio_accesses && !f.mmio_calls);
        assert(!memcmp(f.data,expected,sizeof expected) && !memcmp(&s.fx,&after.fx,sizeof s.fx));
        unchanged(&s,&before);
        const unsigned bits=PTE_A | (store ? PTE_D : 0);
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==bits);
        assert((leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D))==(shift ? bits : 0));
        ++count;
    }
}

static void registers(SkrX64RunMode mode) {
    for (unsigned op=0; op<2; ++op) for (unsigned reg=0; reg<16; ++reg)
    for (unsigned rm=0; rm<16; ++rm) {
        Fixture f; init(&f);
        SkrX64SystemState s=initial(), before=s, after=s;
        s.segment_bases.fs=UINT64_C(0x7fffffffffff);
        uint8_t code[]={0x64,(uint8_t)(0x48|((reg>>3)<<2)|(rm>>3)),0x0f,
                        (uint8_t)(0x10+op),(uint8_t)(0xc0|((reg&7)<<3)|(rm&7))};
        memcpy(after.fx.xmm[op ? rm : reg],before.fx.xmm[op ? reg : rm],16);
        SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1 && s.rip==before.rip+sizeof code);
        assert(!memcmp(&s.fx,&after.fx,sizeof s.fx) && !f.mmio_calls);
        unchanged(&s,&before);
        ++count;
    }
}

static void faults(SkrX64RunMode mode) {
    for (unsigned store=0; store<2; ++store) for (unsigned fail=0; fail<5; ++fail) {
        if (fail==2 && !store) continue;
        Fixture f; init(&f);
        SkrX64SystemState s=initial();
        const uint64_t page=DATA_VA+PAGE;
        if (fail==0) pte(&f,page,0);
        if (fail==1) pte(&f,page,leaf(&f,page)&~PTE_U);
        if (fail==2) pte(&f,page,leaf(&f,page)&~PTE_W);
        if (fail==3) pte(&f,page,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if (fail==4) pte(&f,page,UINT64_C(0x670000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        uint8_t code[]={0x64,0x0f,store ? 0x11 : 0x10,0x00}, data[sizeof f.data];
        s.segment_bases.fs=page;
        s.registers[0]=0-UINT64_C(3);
        const SkrX64SystemState before=s;
        memcpy(data,f.data,sizeof data);
        SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==
               (fail<3 ? SKR_X64_RUN_INTERRUPT_FAULT : SKR_X64_RUN_MEMORY_FAULT));
        assert(!r.instructions && s.rip==before.rip && !memcmp(data,f.data,sizeof data));
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !(leaf(&f,page)&(PTE_A|PTE_D)));
        assert(!f.mmio_calls && !memcmp(&s.fx,&before.fx,sizeof s.fx));
        if (fail<3) assert(s.cr2==page && r.mmu.page_fault_error==
            (SKR_X64_MMU_PF_USER | (store ? SKR_X64_MMU_PF_WRITE : 0) |
             (fail ? SKR_X64_MMU_PF_PRESENT : 0)));
        unchanged(&s,&before);
        ++count;
    }
    for (unsigned op=0; op<2; ++op) for (unsigned lock=0; lock<2; ++lock)
    for (unsigned controls=0; controls<8; ++controls) {
        Fixture f; init(&f); install_fault_gates(&f);
        SkrX64SystemState s=initial();
        s.segment_bases.fs=UINT64_C(0x7fffffffffff);
        s.registers[0]=1;
        if (controls&1) f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if (controls&2) f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if (controls&4) f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        uint8_t code[]={0xf0,0x64,0x0f,(uint8_t)(0x10+op),0};
        const unsigned vector=lock || (controls&5) ? 6 : (controls&2) ? 7 : 13;
        const SkrX64SystemState before=s;
        SkrX64RunResult r;
        assert(run(&f,&s,code+1-lock,4+lock,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.interrupt_vector==vector && r.exception_entries==1 && !f.mmio_calls);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx) && !memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(s.cr2==before.cr2 && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        ++count;
    }
}

static void decoding(void) {
    for (unsigned op=0; op<2; ++op) {
        const uint8_t byte=(uint8_t)(0x10+op);
        const uint8_t forms[][5]={{0x0f,byte,0xc0},{0x48,0x0f,byte,0},{0x67,0x0f,byte,0},
            {0x64,0x0f,byte,0},{0x65,0x0f,byte,0},{0xf0,0x0f,byte,0},
            {0x40,0x40,0x0f,byte,0},{0x44,0x64,0x0f,byte,0}};
        for (size_t j=0; j<sizeof forms/sizeof forms[0]; ++j) {
            const size_t n=j==0 ? 3 : j<6 ? 4 : 5;
            const SkrX64SystemInstruction d=skr_x64_decode_system(forms[j],n,CODE_VA);
            assert(d.length==n && d.width==16 && !d.alignment && !d.register_index);
            assert(d.opcode==(j==0 ? SKR_X64_SYSTEM_SSE_MOVE_REGISTER :
                              j==5 ? SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD :
                              op ? SKR_X64_SYSTEM_SSE_MOVE_STORE : SKR_X64_SYSTEM_SSE_MOVE_LOAD));
            if (j==2) assert(d.address.address32);
            if (j==3 || j==7) assert(d.source_segment==SKR_X64_ADDRESS_FS);
            if (j==4) assert(d.source_segment==SKR_X64_ADDRESS_GS);
        }
        uint8_t pad[16]; memset(pad,0x64,sizeof pad);
        pad[13]=0x0f; pad[14]=byte; pad[15]=0;
        assert(skr_x64_decode_system(pad+1,15,CODE_VA).length==15);
        assert(skr_x64_decode_system(pad,16,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
        const uint8_t disp[]={0x64,0x0f,byte,0x84,0x93,0,0,0,0};
        for (size_t n=3; n<sizeof disp; ++n) {
            const SkrX64SystemInstruction d=skr_x64_decode_system(disp,n,CODE_VA);
            assert(d.opcode==SKR_X64_SYSTEM_NONE && d.incomplete);
        }
    }
}

static void test_movups(SkrX64RunMode mode) {
    count=0;
    stores(mode);
    memory(mode);
    registers(mode);
    faults(mode);
    assert(count==5676);
    printf("Legacy MOVUPS %s PASS cases=%lu\n",
           mode==SKR_X64_RUN_NATIVE ? "AArch64" : "USIR",count);
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    decoding();
    test_movups(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        test_movups(SKR_X64_RUN_NATIVE);
#else
    assert(skr_x64_decode_system(g06_store,sizeof g06_store,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    puts("Legacy MOVUPS default profile unchanged");
#endif
    return 0;
}
