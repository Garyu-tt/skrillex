/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the paged System fixture without running the older SSE suite. */
#ifdef NDEBUG
#error This test requires assertions
#endif
#define main existing_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "skrillex/x87_fx64_image.h"
#if defined(__x86_64__) && defined(__linux__)
#include <sys/mman.h>
#endif
static unsigned checks, hardware_checks;
static SkrX64SystemState mmx_initial(unsigned top) {
    SkrX64SystemState s=initial();
    s.x87.status=(uint16_t)(0x4100u | (top<<11));
    s.x87.tag=0xaaaa; /* MMX ignores old x87 tag classifications. */
    s.fx.ip_high=s.fx.operand_high=0; s.fx.mxcsr=0x1f80;
    for(unsigned i=0;i<8;++i) {
        put64(s.x87.physical_registers[i],UINT64_C(0x8123456789abcdef)+i);
        s.x87.physical_registers[i][8]=(uint8_t)(0xffu+i);
        s.x87.physical_registers[i][9]=0x3f;
    }
    return s;
}
static void protocol(SkrX64SystemState *s,int empty) {
    s->x87.tag=empty?0xffff:0; s->x87.status &= (uint16_t)~0x3800u;
}
static void write_mmx(SkrX64SystemState *s,unsigned index,uint64_t value) {
    put64(s->x87.physical_registers[index],value);
    s->x87.physical_registers[index][8]=s->x87.physical_registers[index][9]=0xff;
}
static void state_equal(const SkrX64SystemState *s,const SkrX64SystemState *expected) {
    for(unsigned i=0;i<16;++i)if(s->registers[i]!=expected->registers[i])
        fprintf(stderr,"MMX control=%u GPR%u actual=%016" PRIx64 " expected=%016" PRIx64 "\n",
                checks,i,s->registers[i],expected->registers[i]);
    assert(!memcmp(s->registers,expected->registers,sizeof s->registers));
    assert(s->rflags==expected->rflags && s->defined_flags==expected->defined_flags);
    assert(!memcmp(&s->x87,&expected->x87,sizeof s->x87));
    assert(!memcmp(&s->fx,&expected->fx,sizeof s->fx));
}
static void execute(Fixture *f,SkrX64SystemState *s,const uint8_t *code,size_t n,
                    SkrX64RunMode mode) {
    SkrX64RunResult r={0}; const uint64_t pc=s->rip;
    SkrX64RunStatus status=run(f,s,code,n,0,mode,&r);
    if(status!=SKR_X64_RUN_BUDGET_EXHAUSTED)
        fprintf(stderr,"MMX transfer status=%s retired=%zu\n",skr_x64_run_status_name(status),r.instructions);
    assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && s->rip==pc+n && !r.mmio_accesses); ++checks;
}
#if defined(__x86_64__) && defined(__linux__)
static void encode_fx(uint8_t image[512],const SkrX64SystemState *s) {
    SkrX87Fx64Image f={.control=s->x87.control,.status=s->x87.status,
        .tag=s->x87.tag,.mxcsr=s->fx.mxcsr};
    memcpy(f.st,s->x87.physical_registers,sizeof f.st);
    memcpy(f.xmm,s->fx.xmm,sizeof f.xmm);
    memset(image,0,512); skr_fx64_encode(image,&f,0xffff);
}
/* Exact synthetic opcode bytes execute on the host. Candidate code only
 * touches MMX, RAX and [RDX]. Host FX state and flags are restored before
 * returning to C. No original host register payload is printed or retained. */
static void hardware(const uint8_t *code,size_t n,const SkrX64SystemState *before,
                     const SkrX64SystemState *after,uint8_t *memory) {
    uint8_t *entry=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(entry!=MAP_FAILED && n<32);
    const uint8_t endbr[]={0xf3,0x0f,0x1e,0xfa};
    memcpy(entry,endbr,sizeof endbr); memcpy(entry+4,code,n); entry[4+n]=0xc3;
    assert(mprotect(entry,4096,PROT_READ|PROT_EXEC)==0);
    _Alignas(16) uint8_t saved[512],input[512],output[512],expected[512];
    encode_fx(input,before); encode_fx(expected,after); memset(output,0,sizeof output);
    uint64_t value=before->registers[0], old_flags, actual_flags;
    const uint64_t wanted=(before->rflags & 0xcd5u)|0x202u;
    __asm__ volatile("pushfq; popq %[old_flags]; fxsave64 %[saved]; fxrstor64 %[input]; "
                     "pushq %[wanted]; popfq; call *%[entry]; pushfq; popq %[actual_flags]; "
                     "pushq %[old_flags]; popfq; fxsave64 %[output]; fxrstor64 %[saved]"
        : [old_flags] "=&r"(old_flags), [actual_flags] "=&r"(actual_flags), "+&a"(value),
          [saved] "=m"(saved), [output] "=m"(output)
        : [input] "m"(input), [wanted] "r"(wanted), [entry] "r"(entry), "d"(memory)
        : "cc","memory");
    assert(value==after->registers[0]);
    assert((actual_flags&0xcd5u)==(before->rflags&0xcd5u));
    assert(!memcmp(output,expected,5));
    assert(!memcmp(output+6,expected+6,22));
    for(unsigned i=0;i<8;++i) assert(!memcmp(output+32+16*i,expected+32+16*i,10));
    assert(!memcmp(output+160,expected+160,256));
    assert(munmap(entry,4096)==0); ++hardware_checks;
}
#endif
static void register_matrix(SkrX64RunMode mode) {
    for(unsigned mm=0;mm<8;++mm) for(unsigned gp=0;gp<16;++gp)
    for(unsigned width=4;width<=8;width+=4) for(unsigned store=0;store<2;++store) {
        Fixture f;init(&f); f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
        SkrX64SystemState s=mmx_initial((mm+gp)&7),before=s,expected=s;
        uint8_t code[]={ (uint8_t)(0x42u|(width==8?8u:0)|(gp>>3)|(mm&1u?4u:0)),
                         0x0f,(uint8_t)(store?0x7e:0x6e),(uint8_t)(0xc0u|(mm<<3)|(gp&7u)) };
        if(store) {
            uint64_t v=get64(before.x87.physical_registers[mm]);
            expected.registers[gp]=width==4?(uint32_t)v:v;
        } else {
            uint64_t v=before.registers[gp]; write_mmx(&expected,mm,width==4?(uint32_t)v:v);
        }
        protocol(&expected,0);execute(&f,&s,code,sizeof code,mode);state_equal(&s,&expected);
#if defined(__x86_64__) && defined(__linux__)
        if(gp==0) { uint8_t memory[16]={0};hardware(code,sizeof code,&before,&s,memory); }
#endif
    }
    const unsigned prefixes[]={0,0x40,0x48,0x4f};
    for(unsigned dst=0;dst<8;++dst) for(unsigned src=0;src<8;++src)
    for(unsigned reverse=0;reverse<2;++reverse) for(unsigned p=0;p<4;++p) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_initial((dst+src)&7),before=s,expected=s;
        uint8_t code[4];size_t n=0;if(prefixes[p])code[n++]=(uint8_t)prefixes[p];
        code[n++]=0x0f;code[n++]=(uint8_t)(reverse?0x7f:0x6f);
        code[n++]=(uint8_t)(0xc0u|((reverse?src:dst)<<3)|(reverse?dst:src));
        write_mmx(&expected,dst,get64(before.x87.physical_registers[src]));protocol(&expected,0);
        execute(&f,&s,code,n,mode);state_equal(&s,&expected);
#if defined(__x86_64__) && defined(__linux__)
        if(p==3) {uint8_t memory[16]={0};hardware(code,n,&before,&s,memory);}
#endif
    }
    for(unsigned top=0;top<8;++top) for(unsigned rex=0;rex<2;++rex) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_initial(top),before=s,expected=s;
        const uint8_t code[]={0x4f,0x0f,0x77};const size_t n=rex?3:2;
        protocol(&expected,1);execute(&f,&s,code+(rex?0:1),n,mode);state_equal(&s,&expected);
#if defined(__x86_64__) && defined(__linux__)
        uint8_t memory[16]={0};hardware(code+(rex?0:1),n,&before,&s,memory);
#else
        (void)before;
#endif
    }
}
static size_t memory_code(uint8_t code[16],SkrX64SystemState *s,uint64_t address,
                          unsigned mm,unsigned width,unsigned store,unsigned form) {
    size_t n=0;unsigned rex=0x44u|(width==8?8u:0);
    if(form==3||form==4) {
        code[n++]=(uint8_t)(form==3?0x64:0x65);
        if(form==3)s->segment_bases.fs=0x1000;else s->segment_bases.gs=0x2000;
        address-=form==3?0x1000:0x2000;
    }
    if(form==1)rex|=1;
    code[n++]=(uint8_t)rex;code[n++]=0x0f;code[n++]=(uint8_t)(store?0x7e:0x6e);
    if(form==1) {
        s->registers[13]=address-19;s->registers[3]=3;
        code[n++]=(uint8_t)(0x44u|(mm<<3));code[n++]=0x9d;code[n++]=7;
    } else if(form==2) {
        code[n++]=(uint8_t)(5u|(mm<<3));
        uint32_t displacement=(uint32_t)(address-(s->rip+n+4));
        for(unsigned b=0;b<4;++b)code[n++]=(uint8_t)(displacement>>(8*b));
    } else {s->registers[2]=address;code[n++]=(uint8_t)(2u|(mm<<3));}
    return n;
}
static void memory_matrix(SkrX64RunMode mode) {
    for(unsigned width=4;width<=8;width+=4) for(unsigned store=0;store<2;++store)
    for(unsigned form=0;form<5;++form) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_initial(5);
        const uint64_t address=DATA_VA+PAGE-width/2;const size_t at=(size_t)(address-DATA_VA);
        uint8_t code[16];size_t n=memory_code(code,&s,address,form,width,store,form);
        const SkrX64SystemState before=s;SkrX64SystemState expected=s;
        uint8_t data[sizeof f.data];memcpy(data,f.data,sizeof data);
        if(store)memcpy(data+at,s.x87.physical_registers[form],width);
        else write_mmx(&expected,form,width==4?(uint32_t)get64(f.data+at):get64(f.data+at));
        protocol(&expected,0);execute(&f,&s,code,n,mode);state_equal(&s,&expected);
        assert(!memcmp(data,f.data,sizeof data));
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(PTE_A|(store?PTE_D:0)));
        assert((leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D))==(PTE_A|(store?PTE_D:0)));
#if defined(__x86_64__) && defined(__linux__)
        if(form==0) {
            uint8_t memory[16];memset(memory,0xa5,sizeof memory);
            hardware(code,n,&before,&s,memory);assert(!memcmp(memory,f.data+at,width));
        }
#else
        (void)before;
#endif
    }
    for(unsigned store=0;store<2;++store) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_initial(3),expected;
        s.registers[2]=DATA_VA+0x101;expected=s;
        const uint8_t code[]={0x0f,(uint8_t)(store?0x7f:0x6f),0x3a};
        if(!store)write_mmx(&expected,7,get64(f.data+0x101));
        protocol(&expected,0);execute(&f,&s,code,sizeof code,mode);state_equal(&s,&expected);
        if(store)assert(!memcmp(f.data+0x101,expected.x87.physical_registers[7],8));
    }
}
static void memory_faults(SkrX64RunMode mode) {
    for(unsigned store=0;store<2;++store) for(unsigned fault=1;fault<=5;++fault) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_initial(6);
        s.registers[2]=DATA_VA+PAGE-4;SkrX64SystemState before=s;
        const uint8_t code[]={0x0f,(uint8_t)(store?0x7f:0x6f),0x02};
        if(fault==1)pte(&f,DATA_VA+PAGE,0);
        if(fault==2)pte(&f,DATA_VA+PAGE,leaf(&f,DATA_VA+PAGE)&~PTE_W);
        if(fault==3)pte(&f,DATA_VA+PAGE,leaf(&f,DATA_VA+PAGE)&~PTE_U);
        if(fault==4)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==5)pte(&f,DATA_VA+PAGE,UINT64_C(0x670000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        uint8_t data[sizeof f.data];memcpy(data,f.data,sizeof data);
        SkrX64RunResult r={0};SkrX64RunStatus status=run(&f,&s,code,sizeof code,0,mode,&r);
        if(fault==2&&!store)assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1);
        else {
            assert(status==(fault<=3?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_MEMORY_FAULT));
            assert(!r.instructions&&s.rip==before.rip);state_equal(&s,&before);
            assert(!memcmp(data,f.data,sizeof data));
            assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
            assert(!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
            if(fault<=3)assert(r.mmu.page_fault_error==
                (SKR_X64_MMU_PF_USER|(store?SKR_X64_MMU_PF_WRITE:0)|(fault==1?0:SKR_X64_MMU_PF_PRESENT)));
        }
        assert(!r.mmio_accesses&&!f.mmio_calls);++checks;
    }
    Fixture f;init(&f);SkrX64SystemState s=mmx_initial(7),expected;
    const uint64_t mapping=(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U;
    pte(&f,DATA_VA,mapping);s.registers[2]=DATA_VA+table_offset(3,DATA_VA)-3*PAGE;expected=s;
    const uint8_t code[]={0x0f,0x6f,0x02};write_mmx(&expected,0,mapping|PTE_A);protocol(&expected,0);
    execute(&f,&s,code,sizeof code,mode);state_equal(&s,&expected);
}
static void control_faults(SkrX64RunMode mode) {
    const uint8_t forms[][4]={{0x0f,0x77},{0x0f,0x6e,0xc0},{0x0f,0x7e,0xc0},
                              {0x0f,0x6f,0x02},{0x0f,0x7f,0x02}};
    for(unsigned form=0;form<5;++form)for(unsigned bits=1;bits<8;++bits) {
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=mmx_initial(4);
        s.registers[2]=DATA_VA;s.x87.status|=bits&4?0x81u:0;
        f.paging.cr0_extra_flags=(bits&1?SKR_X64_CR0_EM:0)|(bits&2?SKR_X64_CR0_TS:0);
        f.paging.cr4 &= ~SKR_X64_CR4_OSFXSR;
        pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        const SkrX64SystemState before=s;const unsigned vector=bits&1?6:bits&2?7:16;
        const uint64_t handler=CODE_VA+HANDLER_OFFSET;const unsigned offset=0x500;
        put64(f.meta+offset+vector*16,(handler&0xffff)|((uint64_t)KERNEL_CS<<16)|
              (UINT64_C(0x8e)<<40)|((handler&UINT64_C(0xffff0000))<<32));
        put64(f.meta+offset+vector*16+8,handler>>32);
        memcpy(f.code+(s.rip-CODE_VA),forms[form],form?3:2);
        SkrX64SystemConfig c=config(&f,1);c.idt.idtr_base=META_VA+offset;c.idt.limit=17*16-1;
        SkrX64RunResult r={0};
        assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1&&r.interrupt_vector==vector&&r.instructions==1);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!r.memory_width&&!r.mmio_accesses&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        const size_t frame=PAGE-16-5*8;
        assert(get64(f.stack+frame)==before.rip&&get64(f.stack+frame+8)==USER_CS);
        assert(get64(f.stack+frame+16)==(before.rflags|SKR_X64_INTERRUPT_RFLAGS_RF));
        assert(get64(f.stack+frame+24)==before.registers[4]&&get64(f.stack+frame+32)==USER_SS);++checks;
    }
}
static void context_and_boundaries(SkrX64RunMode mode) {
    Fixture f;init(&f);SkrX64SystemState s=mmx_initial(5);
    s.registers[0]=UINT64_C(0xfedcba9876543210);s.registers[2]=DATA_VA+0x200;
    const uint8_t load[]={0x48,0x0f,0x6e,0xf8}, save[]={0x48,0x0f,0xae,0x02};
    const uint8_t emms[]={0x0f,0x77}, restore[]={0x48,0x0f,0xae,0x0a};
    const uint8_t extract[]={0x48,0x0f,0x7e,0xf8}, fld1[]={0xd9,0xe8};
    execute(&f,&s,load,sizeof load,mode);const SkrX64X87Environment saved=s.x87;
    execute(&f,&s,save,sizeof save,mode);execute(&f,&s,emms,sizeof emms,mode);
    s.registers[0]=1;execute(&f,&s,load,sizeof load,mode);execute(&f,&s,restore,sizeof restore,mode);
    assert(!memcmp(s.x87.physical_registers,saved.physical_registers,sizeof saved.physical_registers));
    assert(s.x87.control==saved.control&&s.x87.status==saved.status);
    execute(&f,&s,extract,sizeof extract,mode);assert(s.registers[0]==UINT64_C(0xfedcba9876543210));
    execute(&f,&s,emms,sizeof emms,mode);execute(&f,&s,fld1,sizeof fld1,mode);
    assert(((s.x87.status>>11)&7u)==7&&((s.x87.tag>>14)&3u)==0);
    assert(get64(s.x87.physical_registers[7])==UINT64_C(0x8000000000000000));
    /* FNSAVE reconstructs full tags: a written MMX exponent is special,
     * while empty slots stay empty. FRSTOR must retain the shared payloads. */
    init(&f);s=mmx_initial(6);s.registers[0]=0x1234;s.registers[2]=DATA_VA+0x200;
    const SkrX64SystemState legacy_before=s;
    const uint8_t mm0_load[]={0x48,0x0f,0x6e,0xc0}, fnsave[]={0xdd,0x32}, frstor[]={0xdd,0x22};
    execute(&f,&s,mm0_load,sizeof mm0_load,mode);
    const SkrX64X87Environment legacy_saved=s.x87;
    execute(&f,&s,fnsave,sizeof fnsave,mode);
    assert(s.x87.tag==0xffff&&s.x87.status==0&&s.x87.control==0x37f);
    assert(skr_x87_legacy_read_le(f.data+0x208,2)==2);
#if defined(__x86_64__) && defined(__linux__)
    const uint8_t native_save[]={0x48,0x0f,0x6e,0xc0,0xdd,0x32};
    uint8_t saved_image[108];memset(saved_image,0xa5,sizeof saved_image);
    hardware(native_save,sizeof native_save,&legacy_before,&s,saved_image);
    assert(!memcmp(saved_image,f.data+0x200,sizeof saved_image));
#else
    (void)legacy_before;
#endif
    execute(&f,&s,frstor,sizeof frstor,mode);
    assert(s.x87.tag==2&&s.x87.status==legacy_saved.status);
    assert(!memcmp(s.x87.physical_registers,legacy_saved.physical_registers,sizeof s.x87.physical_registers));
    const uint8_t mm0_extract[]={0x48,0x0f,0x7e,0xc0};
    execute(&f,&s,mm0_extract,sizeof mm0_extract,mode);assert(s.registers[0]==0x1234);
    const uint8_t refused[][5]={{0xf0,0x0f,0x77},{0x67,0x0f,0x6f,0xc2},
        {0xf2,0x0f,0x6e,0xc0},{0x66,0x0f,0x77}};
    const size_t sizes[]={3,4,4,3};
    for(unsigned i=0;i<4;++i) {
        init(&f);s=mmx_initial(2);SkrX64SystemState before=s;SkrX64RunResult r={0};
        assert(run(&f,&s,refused[i],sizes[i],0,mode,&r)==(i==0?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_UNSUPPORTED_GUEST));
        if(i==0)assert(r.interrupt_vector==6); /* Illegal LOCK now delivers #UD. */
        assert(!r.instructions&&s.rip==before.rip);state_equal(&s,&before);++checks;
    }
    init(&f);s=mmx_initial(2);s.rflags|=UINT64_C(1)<<18;
    SkrX64SystemState before=s;SkrX64RunResult r={0};
    assert(run(&f,&s,emms,sizeof emms,0,mode,&r)==SKR_X64_RUN_INVALID_ARGUMENT);
    assert(!memcmp(&s,&before,sizeof s));++checks;
    const SkrX64CpuidResult cpuid=skr_x64_cpuid(&f.paging,1,0);
    assert(!(cpuid.edx&(1u<<23))); /* A transfer subset is not the MMX ISA. */
    const uint8_t truncated[]={0x48,0x0f,0x6f,0x84,0x24,0,0,0,0};
    for(size_t n=1;n<sizeof truncated;++n)assert(skr_x64_decode_system(truncated,n,0).incomplete);
    /* A real split instruction must be fetched completely before MMX state
     * changes. Missing/NX continuation pages fault without retirement. */
    for(unsigned denied=0;denied<2;++denied) {
        init(&f);s=mmx_initial(3);s.rip=CODE_VA+PAGE-1;before=s;
        pte(&f,CODE_VA+PAGE,denied?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);
        assert(run(&f,&s,emms,sizeof emms,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!r.instructions&&s.rip==before.rip);state_equal(&s,&before);
        assert(r.mmu.page_fault_error==(SKR_X64_MMU_PF_USER|SKR_X64_MMU_PF_INSTRUCTION|
                                       (denied?SKR_X64_MMU_PF_PRESENT:0)));++checks;
    }
    const uint64_t bad_addresses[]={UINT64_C(0x800000000000),UINT64_MAX-3};
    for(unsigned i=0;i<2;++i) {
        init(&f);s=mmx_initial(1);s.registers[2]=bad_addresses[i];before=s;
        const uint8_t memory[]={0x0f,0x6f,0x02};
        assert(run(&f,&s,memory,sizeof memory,0,mode,&r)==
               (i==0?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_MEMORY_FAULT));
        if(i==0)assert(r.interrupt_vector==13); /* Noncanonical address now raises #GP. */
        assert(!r.instructions&&s.rip==before.rip);state_equal(&s,&before);++checks;
    }
}
static void matrix(SkrX64RunMode mode) {
    unsigned before=checks;
    register_matrix(mode);memory_matrix(mode);memory_faults(mode);control_faults(mode);context_and_boundaries(mode);
    printf("MMX transfer/state %s PASS (%u controls; CPUID unchanged)\n",
           mode==SKR_X64_RUN_NATIVE?"native":"reference",checks-before);
}
int main(void) {
    matrix(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)matrix(SKR_X64_RUN_NATIVE);
    printf("MMX real AMD64 oracle controls=%u\n",hardware_checks);return 0;
}
#else
int main(void) {
    const uint8_t forms[][4]={{0x0f,0x77},{0x0f,0x6e,0xc0},{0x0f,0x7e,0xc0},
                              {0x0f,0x6f,0x02},{0x0f,0x7f,0x02}};
    for(unsigned i=0;i<5;++i)assert(skr_x64_decode_system(forms[i],i?3:2,0).opcode==SKR_X64_SYSTEM_NONE);
    SkrX64MmuConfig p={.physical_address_bits=48};
    assert(!(skr_x64_cpuid(&p,1,0).edx&(1u<<23)));
    puts("MMX diagnostic transfers default-disabled: PASS");return 0;
}
#endif
