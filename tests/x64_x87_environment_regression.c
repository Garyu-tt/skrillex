/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main existing_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "skrillex/x87_legacy_state.h"

static const uint8_t env_store[] = {0xd9,0x32};
static const uint8_t env_load[] = {0xd9,0x22};
static const uint8_t state_store[] = {0xdd,0x32};
static const uint8_t state_load[] = {0xdd,0x22};
static const uint8_t control_load[] = {0xd9,0x2a};
static const uint8_t wait_code[] = {0x9b};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static SkrX64RunStatus execute_env(Fixture *f, SkrX64SystemState *s,
        const uint8_t *code, size_t n, SkrX64RunMode mode, SkrX64RunResult *r) {
    install_fault_gates(f);
    const uint64_t handler=CODE_VA+HANDLER_OFFSET;
    const unsigned vectors[]={7,12,13,14,16};
    for (unsigned i=0;i<sizeof vectors/sizeof vectors[0];++i) {
        const unsigned v=vectors[i];
        put64(f->meta+0x500+v*16,(handler&0xffff)|((uint64_t)KERNEL_CS<<16)|
            (UINT64_C(0x8e)<<40)|((handler&UINT64_C(0xffff0000))<<32));
        put64(f->meta+0x500+v*16+8,handler>>32);
    }
    SkrX64SystemConfig c=config(f,1);c.idt.idtr_base=META_VA+0x500;c.idt.limit=17*16-1;
    memcpy(f->code+s->rip-CODE_VA,code,n);
    return skr_x64_run_system(&f->machine,&f->paging,&c,CODE_VA,sizeof f->code,s,1,mode,r);
}
static uint16_t get16(const uint8_t *p) {return (uint16_t)skr_x87_legacy_read_le(p,2);}
static void verify_restores(SkrX64RunMode mode) {
    const uint16_t controls[]={0x037f,0x037e,0x0b7f,0xffff,0x0040};
    const uint16_t statuses[]={0,0x8080,0x2801,0x8081,0xffff,0x0020};
    for (unsigned family=0;family<2;++family)
    for (unsigned ci=0;ci<sizeof controls/sizeof controls[0];++ci)
    for (unsigned si=0;si<sizeof statuses/sizeof statuses[0];++si) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+0x100;
        SkrX87LegacyState in={.control=controls[ci],.status=statuses[si],.tag=0xffff,
            .ip_offset=0x11223344,.ip_selector_opcode=0x0345001b,
            .operand_offset=0x55667788,.operand_selector=0x23};
        for(unsigned r=0;r<8;++r)for(unsigned b=0;b<10;++b)in.physical_registers[r][b]=(uint8_t)(r*11+b);
        assert(skr_x87_legacy_encode(f.data+0x100,108,&in));
        const SkrX64SystemState before=s;SkrX64RunResult result;
        const uint8_t *code=family?state_load:env_load;
        assert(execute_env(&f,&s,code,2,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        const uint16_t cw=(uint16_t)((in.control&0x1f3f)|0x40);
        uint16_t sw=(uint16_t)(in.status&~0x8080u);if(sw&~cw&0x3f)sw|=0x8080;
        assert(result.instructions==1 && !result.exception_entries && s.x87.control==cw && s.x87.status==sw);
        assert(s.x87.tag==in.tag && s.x87.ip_offset==in.ip_offset && s.x87.operand_offset==in.operand_offset);
        assert(s.x87.ip_selector_opcode==in.ip_selector_opcode && s.x87.operand_selector==in.operand_selector);
        assert(!s.fx.ip_high && !s.fx.operand_high && s.fx.mxcsr==before.fx.mxcsr);
        assert(!memcmp(s.fx.xmm,before.fx.xmm,sizeof s.fx.xmm));
        if(family) assert(!memcmp(s.x87.physical_registers,in.physical_registers,sizeof s.x87.physical_registers));
        else assert(!memcmp(s.x87.physical_registers,before.x87.physical_registers,sizeof s.x87.physical_registers));
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A && !f.mmio_calls);
        if(sw&0x80) {
            const uint64_t wait_rip=s.rip;
            assert(execute_env(&f,&s,wait_code,1,mode,&result)==SKR_X64_RUN_HALTED);
            assert(result.interrupt_vector==16 && result.exception_entries==1 && result.instructions==1);
            assert(get64(f.stack+PAGE-16-5*8)==wait_rip);
        }
    }
}
static void verify_stores(SkrX64RunMode mode) {
    for(unsigned family=0;family<2;++family)for(unsigned pending=0;pending<2;++pending) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+PAGE-28;
        s.x87.control=0x037e;s.x87.status=pending?0xa881:0x2800;
        s.x87.ip_offset=0x12345678;s.x87.ip_selector_opcode=0x0123001b;
        s.x87.operand_offset=0x87654321;s.x87.operand_selector=0x23;
        const SkrX64SystemState before=s;SkrX64RunResult result;
        const uint8_t *code=family?state_store:env_store;
        assert(execute_env(&f,&s,code,2,mode,&result)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        const uint8_t *out=f.data+PAGE-28;
        assert(get16(out)==before.x87.control && get16(out+4)==before.x87.status && get16(out+8)==0xffff);
        assert(skr_x87_legacy_read_le(out+12,4)==before.x87.ip_offset);
        assert(skr_x87_legacy_read_le(out+20,4)==before.x87.operand_offset);
        assert(s.x87.control==0x37f && s.x87.status==(family?0:(uint16_t)(before.x87.status&~0x8080u)));
        assert(!memcmp(s.x87.physical_registers,before.x87.physical_registers,sizeof s.x87.physical_registers));
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(PTE_A|PTE_D));
        assert((leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D))==(family?(PTE_A|PTE_D):0));
        assert(!f.mmio_calls && result.memory_width==(family?108:28));
    }
}
static void verify_faults(SkrX64RunMode mode) {
    const uint8_t *forms[]={env_load,state_load,control_load};
    for(unsigned form=0;form<3;++form)for(unsigned task=0;task<3;++task) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA;
        s.x87.control=0x37e;s.x87.status=0x8081;
        if(task)f.paging.cr0_extra_flags|=task==1?SKR_X64_CR0_EM:SKR_X64_CR0_TS;
        pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(execute_env(&f,&s,forms[form],2,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.interrupt_vector==(task?7:16) && r.instructions==1 && r.exception_entries==1);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87) && !memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!f.mmio_calls && !(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        assert(get64(f.stack+PAGE-16-5*8)==before.rip);
    }
    for(unsigned family=0;family<2;++family) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+PAGE-16;
        pte(&f,DATA_VA+PAGE,0);const SkrX64SystemState before=s;
        uint8_t bytes[sizeof f.data];memcpy(bytes,f.data,sizeof bytes);SkrX64RunResult r;
        assert(execute_env(&f,&s,family?env_store:env_load,2,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.interrupt_vector==14 && r.exception_entries==1 && r.instructions==1);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87) && !memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!memcmp(bytes,f.data,sizeof bytes) && s.cr2==DATA_VA+PAGE);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
    }
}
static void verify_env_addresses(SkrX64RunMode mode) {
    const uint8_t code[]={0x64,0x67,0xd9,0x32};
    Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=UINT64_C(0xff00000000000100);
    s.segment_bases.fs=DATA_VA;SkrX64RunResult r;
    assert(execute_env(&f,&s,code,sizeof code,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.memory_address==DATA_VA+0x100 && r.memory_width==28 && r.instructions==1);
    assert(get16(f.data+0x100)==0x37f);
    /* A 64-bit wrapping span is still outside the prepared-memory contract.
     * Do not turn that refusal into an architecturally incorrect #GP. */
    const uint8_t *forms[]={env_store,env_load,state_store,state_load};
    for(unsigned i=0;i<4;++i) {
        init(&f);s=initial();s.registers[2]=UINT64_MAX-1;
        const SkrX64SystemState before=s;
        assert(execute_env(&f,&s,forms[i],2,mode,&r)==SKR_X64_RUN_MEMORY_FAULT);
        assert(!r.instructions && !r.exception_entries && s.rip==before.rip);
        unchanged(&s,&before);
    }
}
#if defined(__x86_64__) && !defined(_WIN32)
static void verify_hardware(void) {
    const uint16_t controls[]={0x37f,0x37e,0x40,0xffff};
    const uint16_t statuses[]={0,0x8080,0x2801,0x8081,0xffff,0x0020};
    for(unsigned ci=0;ci<4;++ci)for(unsigned si=0;si<6;++si) {
        struct Image {uint8_t bytes[108];} input,output;
        _Alignas(16) struct {uint8_t bytes[512];} saved={0};
        SkrX87LegacyState in={.control=controls[ci],.status=statuses[si],.tag=0xffff};
        assert(skr_x87_legacy_encode(input.bytes,108,&in));
        uint16_t cw=0,sw=0;
        __asm__ volatile("fxsave64 %[saved]; fninit; frstor %[input]; fnstenv %[output]; fnstcw %[cw]; fnstsw %[sw]; fnclex; fxrstor64 %[saved]"
            :[saved] "+m"(saved),[output] "=m"(output),[cw] "=m"(cw),[sw] "=m"(sw)
            :[input] "m"(input):"memory");
        const uint16_t expected_cw=(uint16_t)((in.control&0x1f3f)|0x40);
        uint16_t expected_sw=(uint16_t)(in.status&~0x8080u);if(expected_sw&~expected_cw&0x3f)expected_sw|=0x8080;
        assert(get16(output.bytes)==expected_cw && get16(output.bytes+4)==expected_sw);
        assert(cw==(expected_cw|0x3f) && sw==(uint16_t)(expected_sw&~0x8080u));
    }
    puts("x87 environments: 24 native FRSTOR/FNSTENV CW/SW controls PASS");
}
#endif
static void verify_environment_all(SkrX64RunMode mode) {
    verify_restores(mode);verify_stores(mode);verify_faults(mode);verify_env_addresses(mode);
}
#endif
int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__) && !defined(_WIN32)
    verify_hardware();
#endif
    verify_environment_all(SKR_X64_RUN_REFERENCE);
    puts("x87 environments: restore/save, pending #MF/#NM, transaction spans and FS/67 PASS (USIR)");
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_environment_all(SKR_X64_RUN_NATIVE);
        puts("x87 environments: guest state and fault controls PASS (native AArch64)");
    }
#else
    const uint8_t *forms[]={env_store,env_load,state_store,state_load,control_load,wait_code};
    for(unsigned i=0;i<sizeof forms/sizeof forms[0];++i)
        assert(skr_x64_decode_system(forms[i],i==5?1:2,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    puts("x87 environments: ordinary profile unchanged PASS");
#endif
    return 0;
}
