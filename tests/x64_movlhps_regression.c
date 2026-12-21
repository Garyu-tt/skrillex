/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main original_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

/* G07 libgallium-25.2.8 +0x3dfbb1. */
static const uint8_t g07[] = {0x0f,0x16,0xc2};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static void transfer(const uint8_t *code, size_t n, unsigned dst, unsigned src,
                     unsigned low_to_high, SkrX64RunMode mode) {
    Fixture f; init(&f);
    SkrX64SystemState s=initial();
    s.segment_bases.fs=UINT64_C(0x00007fffffffffff);
    s.segment_bases.gs=UINT64_C(0xffff800000001000);
    /* Include infinities, a signalling NaN and a denormal. Neither lane
     * is a floating point input and no MXCSR exception may be raised. */
    put64(s.fx.xmm[src],UINT64_C(0x7f80000180000001)+src);
    put64(s.fx.xmm[src]+8,UINT64_C(0xff8000007f800000)+dst);
    s.fx.mxcsr=0x1f81;
    const SkrX64SystemState old=s;
    SkrX64SystemState expected=old;
    memcpy(expected.fx.xmm[dst]+(low_to_high ? 8 : 0),
           old.fx.xmm[src]+(low_to_high ? 0 : 8),8);
    const SkrX64SystemInstruction d=skr_x64_decode_system(code,n,s.rip);
    assert(d.opcode==(low_to_high ? SKR_X64_SYSTEM_MOVLHPS_REGISTER :
                                    SKR_X64_SYSTEM_MOVHLPS_REGISTER));
    assert(!d.incomplete && d.length==n && d.register_index==dst && d.immediate==src);
    SkrX64RunResult r;
    assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && s.rip==old.rip+n);
    assert(!r.memory_width && !r.mmio_accesses && !f.mmio_calls);
    assert(!memcmp(&s.fx,&expected.fx,sizeof s.fx));
    assert(s.cr2==old.cr2 && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
    unchanged(&s,&old);
}

static void controls(SkrX64RunMode mode) {
    for (unsigned op=0; op<2; ++op)
    for (unsigned lock=0; lock<2; ++lock)
    for (unsigned ct=0; ct<8; ++ct) {
        if (!ct && !lock) continue;
        Fixture f; init(&f); install_fault_gates(&f);
        SkrX64SystemState s=initial(), before=s;
        if (ct&1) f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if (ct&2) f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if (ct&4) f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        uint8_t code[]={0xf0,0x65,0x4d,0x0f,op ? 0x16 : 0x12,0xc2};
        SkrX64RunResult r;
        assert(run(&f,&s,code+1-lock,5+lock,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1 && r.interrupt_vector==(lock || (ct&5) ? 6 : 7));
        assert(!f.mmio_calls && s.cr2==before.cr2);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx) && !memcmp(&s.x87,&before.x87,sizeof s.x87));
    }
}

static void edges(SkrX64RunMode mode) {
    for (unsigned lh=0; lh<2; ++lh) {
        uint8_t op=lh ? 0x16 : 0x12;
        uint8_t reset[]={0x45,0x64,0x0f,op,0xc2};
        uint8_t last[]={0x45,0x40,0x0f,op,0xc2};
        transfer(reset,sizeof reset,0,2,lh,mode);
        transfer(last,sizeof last,0,2,lh,mode);
        uint8_t long_code[16];
        memset(long_code,0x67,13);
        long_code[13]=0x0f; long_code[14]=op; long_code[15]=0xc2;
        transfer(long_code+1,15,0,2,lh,mode);
        const SkrX64SystemInstruction too_long=skr_x64_decode_system(long_code,16,CODE_VA);
        assert(too_long.opcode==SKR_X64_SYSTEM_NONE && !too_long.incomplete);
        const SkrX64SystemInstruction truncated=skr_x64_decode_system(long_code+1,14,CODE_VA);
        assert(truncated.opcode==SKR_X64_SYSTEM_NONE && truncated.incomplete);
        const uint8_t prefixes[]={0x66,0xf2,0xf3};
        for (size_t i=0; i<sizeof prefixes; ++i) {
            uint8_t code[]={prefixes[i],0x0f,op,0xc2};
            const SkrX64SystemInstruction d=skr_x64_decode_system(code,sizeof code,CODE_VA);
            assert(d.opcode!=SKR_X64_SYSTEM_MOVLHPS_REGISTER && d.opcode!=SKR_X64_SYSTEM_MOVHLPS_REGISTER);
        }
        const uint8_t mem[]={0x0f,op,0x02};
        const SkrX64SystemInstruction d=skr_x64_decode_system(mem,sizeof mem,CODE_VA);
        assert(d.opcode==(lh ? SKR_X64_SYSTEM_MOVHPS_XMM_MEMORY : SKR_X64_SYSTEM_MOVLPS_XMM_MEMORY));
    }
}

static void suite(SkrX64RunMode mode) {
    transfer(g07,sizeof g07,0,2,1,mode);
    unsigned count=1;
    const uint8_t prefix[]={0,0x64,0x65,0x67};
    for (unsigned dst=0; dst<16; ++dst) for (unsigned src=0; src<16; ++src)
    for (unsigned lh=0; lh<2; ++lh) for (unsigned wx=0; wx<4; ++wx)
    for (unsigned form=0; form<4; ++form) {
        const uint8_t rex=(uint8_t)(0x40 | (dst>=8 ? 4 : 0) | (src>=8 ? 1 : 0) |
                                    (wx&1 ? 2 : 0) | (wx&2 ? 8 : 0));
        uint8_t code[]={prefix[form],rex,0x0f,lh ? 0x16 : 0x12,
                        (uint8_t)(0xc0 | (dst&7u)<<3 | (src&7u))};
        transfer(code+!form,sizeof code-!form,dst,src,lh,mode);
        ++count;
    }
    assert(count==8193);
    edges(mode);
    controls(mode);
    printf("Legacy MOVLHPS %s PASS cases=%u\n",mode==SKR_X64_RUN_NATIVE ? "AArch64" : "USIR",count);
}
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
    suite(SKR_X64_RUN_REFERENCE);
    if (skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)
        suite(SKR_X64_RUN_NATIVE);
#else
    assert(skr_x64_decode_system(g07,sizeof g07,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    puts("Legacy MOVLHPS default profile unchanged");
#endif
    return 0;
}
