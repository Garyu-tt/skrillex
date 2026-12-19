/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main existing_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

enum { MOVE_KINDS = 6, NON_TEMPORAL_KIND = 5 };
static const uint8_t mandatory[]={0xf3,0xf2,0x66,0xf3,0x66,0x66};
static const uint8_t opcodes[][2]={{0x10,0x11},{0x10,0x11},{0x10,0x11},{0x6f,0x7f},{0x28,0x29},{0xe7,0xe7}};
static const unsigned widths[]={4,8,16,16,16,16},alignments[]={0,0,0,0,16,16};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static unsigned long cases;
static size_t move_register(uint8_t *code,unsigned kind,unsigned direction,unsigned dest,unsigned src,unsigned wide) {
    const unsigned reg=direction?src:dest,rm=direction?dest:src;
    code[0]=mandatory[kind];code[1]=(uint8_t)(0x40|(wide?8u:0u)|((reg>>3)<<2)|(rm>>3));
    code[2]=0x0f;code[3]=opcodes[kind][direction];code[4]=(uint8_t)(0xc0|((reg&7)<<3)|(rm&7));return 5;
}
static void check_unrelated(const SkrX64SystemState *s,const SkrX64SystemState *before,unsigned dest,unsigned store) {
    assert(!memcmp(&s->x87,&before->x87,sizeof s->x87));
    assert(s->fx.mxcsr==before->fx.mxcsr&&s->fx.ip_high==before->fx.ip_high&&s->fx.operand_high==before->fx.operand_high);
    assert(s->rflags==before->rflags&&!memcmp(s->registers,before->registers,sizeof s->registers));
    for(unsigned r=0;r<16;++r)if(store||r!=dest)assert(!memcmp(s->fx.xmm[r],before->fx.xmm[r],16));
}
static void registers(SkrX64RunMode mode) {
    for(unsigned kind=0;kind<MOVE_KINDS;++kind)for(unsigned direction=0;direction<2;++direction)
    for(unsigned dest=0;dest<16;++dest)for(unsigned src=0;src<16;++src)for(unsigned wide=0;wide<2;++wide){
        if(kind==NON_TEMPORAL_KIND)continue;
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.control=0x37e;s.x87.status=0x8081;
        const SkrX64SystemState before=s;uint8_t code[15],expected[16];
        const size_t n=move_register(code,kind,direction,dest,src,wide);
        memcpy(expected,before.fx.xmm[dest],16);memcpy(expected,before.fx.xmm[src],widths[kind]);
        SkrX64RunResult r;assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1&&s.rip==before.rip+n&&!memcmp(s.fx.xmm[dest],expected,16));
        check_unrelated(&s,&before,dest,0);assert(!r.memory_width&&!r.mmio_accesses);++cases;
    }
}
static void displacement(uint8_t *code,size_t *n,uint64_t d) {
    for(unsigned i=0;i<4;++i)code[(*n)++]=(uint8_t)(d>>(8*i));
}
static size_t memory_code(uint8_t *code,SkrX64SystemState *s,unsigned kind,unsigned store,unsigned reg,unsigned form,unsigned wide,uint64_t address) {
    size_t n=0;code[n++]=mandatory[kind];
    if(form==2||form==4)code[n++]=0x67;
    if(form==3||form==4){code[n++]=form==3?0x64:0x65;
        if(form==3)s->segment_bases.fs=0x1000;else s->segment_bases.gs=0x1000;
        address-=0x1000;}
    code[n++]=(uint8_t)(0x40|(wide?8u:0u)|((reg>>3)<<2)|(form==5?3u:0u));
    code[n++]=0x0f;code[n++]=opcodes[kind][store];
    if(form==1){code[n++]=(uint8_t)(((reg&7)<<3)|5);displacement(code,&n,address-(s->rip+n+4));}
    else if(form==5){code[n++]=(uint8_t)(0x44|((reg&7)<<3));code[n++]=0x8c;code[n++]=4;s->registers[12]=address-36;s->registers[9]=8;}
    else {code[n++]=(uint8_t)(((reg&7)<<3)|2);s->registers[2]=address;
        if(form==2||form==4)s->registers[2]|=UINT64_C(0x9265000000000000);}
    return n;
}
static void memory_values(SkrX64RunMode mode) {
    const unsigned offsets[]={1,15,PAGE-16};
    for(unsigned kind=0;kind<MOVE_KINDS;++kind)for(unsigned store=0;store<2;++store)
    for(unsigned reg=0;reg<16;++reg)for(unsigned form=0;form<6;++form)for(unsigned wide=0;wide<2;++wide){
        if(kind==NON_TEMPORAL_KIND&&!store)continue;
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.status=0x8081;
        const unsigned at=alignments[kind]?16u*((reg+form)%3):offsets[(reg+form)%3];uint8_t code[15],expected[16]={0},data[sizeof f.data];
        const size_t n=memory_code(code,&s,kind,store,reg,form,wide,DATA_VA+at);
        const SkrX64SystemState before=s;memcpy(data,f.data,sizeof data);
        if(store)memcpy(data+at,s.fx.xmm[reg],widths[kind]);else memcpy(expected,data+at,widths[kind]);
        SkrX64RunResult r;assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1&&s.rip==before.rip+n&&r.memory_address==DATA_VA+at&&r.memory_width==widths[kind]);
        if(!store)assert(!memcmp(s.fx.xmm[reg],expected,16));
        assert(!memcmp(data,f.data,sizeof data));check_unrelated(&s,&before,reg,store);++cases;
    }
    for(unsigned kind=0;kind<MOVE_KINDS;++kind){
        if(kind==NON_TEMPORAL_KIND)continue;
        Fixture f;init(&f);SkrX64SystemState s=initial();
        const uint64_t mapping=(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U;
        pte(&f,DATA_VA,mapping);s.registers[2]=DATA_VA+table_offset(3,DATA_VA)-3*PAGE;
        const uint8_t code[]={mandatory[kind],0x0f,opcodes[kind][0],0x02};SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        const uint64_t value=get64(s.fx.xmm[0]);
        assert(value==(widths[kind]==4?(uint32_t)(mapping|PTE_A):(mapping|PTE_A)));++cases;
    }
}
static void faults(SkrX64RunMode mode) {
    for(unsigned kind=0;kind<MOVE_KINDS;++kind)for(unsigned store=0;store<2;++store)
    for(unsigned fault=0;fault<4;++fault){
        if(kind==NON_TEMPORAL_KIND&&!store)continue;
        Fixture f;init(&f);SkrX64SystemState s=initial();uint8_t code[15];
        const size_t n=memory_code(code,&s,kind,store,8,4,1,DATA_VA+PAGE-(alignments[kind]?16:2));
        const uint64_t bad_page=DATA_VA+(alignments[kind]?0:PAGE);
        if(fault==0)pte(&f,bad_page,0);
        if(fault==1)pte(&f,bad_page,leaf(&f,bad_page)&~PTE_U);
        if(fault==2)pte(&f,bad_page,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==3)pte(&f,bad_page,UINT64_C(0x670000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        const SkrX64SystemState before=s;uint8_t data[sizeof f.data];memcpy(data,f.data,sizeof data);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==(fault<2?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_MEMORY_FAULT));
        unchanged(&s,&before);assert(!memcmp(data,f.data,sizeof data)&&!r.instructions);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D))&&!f.mmio_calls);++cases;
    }
    for(unsigned kind=0;kind<MOVE_KINDS;++kind)for(unsigned store=0;store<2;++store)
    for(unsigned control=0;control<8;++control)for(unsigned locked=0;locked<2;++locked){
        if(kind==NON_TEMPORAL_KIND&&!store)continue;
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();
        s.registers[2]=UINT64_C(0x800000000000);s.x87.status=0x8081;s.fx.mxcsr=0x3f;
        if(control&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(control&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(control&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        uint8_t code[6]={mandatory[kind],0xf0,0x0f,opcodes[kind][store],0x02};
        const uint8_t *p=code;size_t n=5;if(!locked){code[1]=0x0f;code[2]=opcodes[kind][store];code[3]=0x02;n=4;}
        const SkrX64SystemState before=s;SkrX64RunResult r;
        const unsigned vector=locked||(control&5)?6:(control&2)?7:13;
        const SkrX64RunStatus status=run(&f,&s,p,n,1,mode,&r);
        if(status!=SKR_X64_RUN_HALTED||r.interrupt_vector!=vector||r.exception_entries!=1)
            fprintf(stderr,"move fault kind=%u store=%u control=%u lock=%u status=%u vector=%u entries=%llu\n",
                kind,store,control,locked,(unsigned)status,r.interrupt_vector,(unsigned long long)r.exception_entries);
        assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==vector&&r.exception_entries==1);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!f.mmio_calls&&s.cr2==before.cr2&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++cases;
    }
    /* Aligned moves fault before translation, even for an absent page. */
    for(unsigned kind=4;kind<MOVE_KINDS;++kind)for(unsigned store=0;store<2;++store)for(unsigned offset=1;offset<16;++offset)
    for(unsigned absent=0;absent<2;++absent){
        if(kind==NON_TEMPORAL_KIND&&!store)continue;
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();uint8_t code[15];
        const size_t n=memory_code(code,&s,kind,store,15,0,1,DATA_VA+offset);
        if(absent)pte(&f,DATA_VA,0);
        const SkrX64SystemState before=s;uint8_t data[sizeof f.data];memcpy(data,f.data,sizeof data);SkrX64RunResult r;
        assert(run(&f,&s,code,n,1,mode,&r)==SKR_X64_RUN_HALTED&&r.interrupt_vector==13&&r.exception_entries==1);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(s.cr2==before.cr2&&!memcmp(data,f.data,sizeof data)&&!f.mmio_calls);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++cases;
    }
    /* An RBP-based noncanonical operand is #SS; FS changes that to #GP. */
    for(unsigned kind=3;kind<MOVE_KINDS;++kind)for(unsigned store=0;store<2;++store)
    for(unsigned fs=0;fs<2;++fs){
        if(kind==NON_TEMPORAL_KIND&&!store)continue;
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[5]=UINT64_C(0x800000000000);
        const SkrX64SystemState before=s;uint8_t code[7];size_t n=0;if(fs)code[n++]=0x64;
        code[n++]=mandatory[kind];code[n++]=0x0f;code[n++]=opcodes[kind][store];code[n++]=0x45;code[n++]=0;
        SkrX64RunResult r;assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(r.interrupt_vector==(fs?13u:12u)&&!r.exception_entries&&!r.instructions&&s.cr2==before.cr2);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!f.mmio_calls);++cases;
    }
    /* Reserved MOVNTDQ register encoding is #UD even with FP state disabled. */
    for(unsigned wide=0;wide<2;++wide)for(unsigned control=0;control<8;++control){
        Fixture f;init(&f);SkrX64SystemState s=initial();
        if(control&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(control&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(control&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        const uint8_t code[]={0x66,(uint8_t)(wide?0x48:0x40),0x0f,0xe7,0xc1};
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT&&r.interrupt_vector==6&&!r.instructions);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&s.cr2==before.cr2&&!f.mmio_calls);++cases;
    }
    const uint8_t complete[]={0xf3,0x67,0x64,0x4f,0x0f,0x10,0x84,0x8c,0x12,0x34,0x56,0x78};
    for(size_t n=1;n<sizeof complete;++n)for(unsigned nx=0;nx<2;++nx){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-n;
        assert(skr_x64_decode_system(complete,n,s.rip).incomplete);
        pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,complete,sizeof complete,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        unchanged(&s,&before);assert(!r.instructions&&s.cr2==CODE_VA+PAGE);++cases;
    }
}

#if defined(__x86_64__) && !defined(_WIN32)
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
static uintptr_t move_fault_pc,move_resume_pc;
static volatile sig_atomic_t move_fault_vector,move_fault_count;
static void move_native_trap(int signal,siginfo_t *info,void *context) {
    (void)info;ucontext_t *u=context;
    if((signal!=SIGSEGV&&signal!=SIGILL)||(uintptr_t)u->uc_mcontext.gregs[REG_RIP]!=move_fault_pc||move_fault_count)_Exit(3);
    move_fault_vector=(sig_atomic_t)u->uc_mcontext.gregs[REG_TRAPNO];move_fault_count=1;
    /* Continue at the state capture/host restore epilogue, without retry. */
    u->uc_mcontext.gregs[REG_RIP]=(greg_t)move_resume_pc;
}
static void native_oracle(void) {
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *code=mmap(NULL,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    uint8_t *data=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(code!=MAP_FAILED&&data!=MAP_FAILED&&!mprotect(data+page,page,PROT_NONE));
    _Alignas(16) uint8_t input[512],output[512],saved[512];
    __asm__ volatile("fxsave64 %0":"=m"(input)::"memory");
    for(unsigned i=0;i<256;++i)input[160+i]=(uint8_t)(i*13+3);
    const unsigned registers[]={0,8,15};unsigned count=0;
    for(unsigned kind=0;kind<MOVE_KINDS;++kind)for(unsigned direction=0;direction<2;++direction)
    for(unsigned dest=0;dest<3;++dest)for(unsigned src=0;src<3;++src)
    for(unsigned wide=0;wide<2;++wide)for(unsigned memory=0;memory<2;++memory){
        if(kind==NON_TEMPORAL_KIND&&(!memory||!direction))continue;
        /* Disjoint saved/input/output objects; only RCX names the data page.
         * Saved host XMM/x87/MXCSR is restored before returning to C. */
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        const uint8_t prologue[]={0x48,0x0f,0xae,0x02,0x48,0x0f,0xae,0x0f};
        memcpy(code,prologue,sizeof prologue);size_t n=sizeof prologue;
        if(memory){code[n++]=mandatory[kind];code[n++]=(uint8_t)(0x40|(wide?8u:0u)|((registers[dest]>>3)<<2));
            code[n++]=0x0f;code[n++]=opcodes[kind][direction];code[n++]=(uint8_t)(((registers[dest]&7)<<3)|1);}
        else n+=move_register(code+n,kind,direction,registers[dest],registers[src],wide);
        if(kind==NON_TEMPORAL_KIND){code[n++]=0x0f;code[n++]=0xae;code[n++]=0xf8;} /* Complete native streaming stores before inspection. */
        const uint8_t epilogue[]={0x48,0x0f,0xae,0x06,0x48,0x0f,0xae,0x0a,0xc3};memcpy(code+n,epilogue,sizeof epilogue);
        assert(!mprotect(code,page,PROT_READ|PROT_EXEC));
        uint8_t *operand=data+(src==2?page-widths[kind]:alignments[kind]?16u*src:src==0?1:15);memset(data,0xa5,page);
        uint8_t expected[256],expected_data[16];memcpy(expected,input+160,256);memcpy(expected_data,operand,widths[kind]);
        if(memory&&direction)memcpy(expected_data,input+160+16*registers[dest],widths[kind]);
        else if(memory){memset(expected+16*registers[dest],0,16);memcpy(expected+16*registers[dest],operand,widths[kind]);}
        else memcpy(expected+16*registers[dest],input+160+16*registers[src],widths[kind]);
        /* Unmasked sticky SIMD flags must remain inert for bit moves. */
        input[24]=0x3f;input[25]=0;input[26]=input[27]=0;
        void (*fn)(void*,void*,void*,void*);_Static_assert(sizeof fn==sizeof code,"function pointer width");memcpy(&fn,&code,sizeof fn);
        fn(input,output,saved,operand);
        assert(!memcmp(output+160,expected,256)&&!memcmp(operand,expected_data,widths[kind]));
        assert(output[24]==0x3f&&!output[25]&&!output[26]&&!output[27]);++count;
    }
    printf("Legacy scalar/packed moves native AMD64 PASS cases=%u; merge/zero/width/direction/REX/MXCSR\n",count);
    /* Independently compare the newly admitted 66 0F 7E memory forms with
     * the real AMD64 CPU, preserving complete XMM/MXCSR state and sentinels. */
    unsigned extract_count=0;
    for(unsigned wide=0;wide<2;++wide)for(unsigned reg=0;reg<16;++reg)
    for(unsigned at_case=0;at_case<3;++at_case){
        const unsigned width=wide?8:4;
        uint8_t *operand=data+(at_case==0?1:at_case==1?15:page-width);
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        const uint8_t prologue[]={0x48,0x0f,0xae,0x02,0x48,0x0f,0xae,0x0f};
        const uint8_t epilogue[]={0x48,0x0f,0xae,0x06,0x48,0x0f,0xae,0x0a,0xc3};
        memcpy(code,prologue,sizeof prologue);size_t n=sizeof prologue;
        code[n++]=0x66;code[n++]=(uint8_t)(0x40|(wide?8u:0u)|((reg>>3)<<2));
        code[n++]=0x0f;code[n++]=0x7e;code[n++]=(uint8_t)(((reg&7)<<3)|1);
        memcpy(code+n,epilogue,sizeof epilogue);assert(!mprotect(code,page,PROT_READ|PROT_EXEC));
        memset(data,0xa5,page);
        void (*fn)(void*,void*,void*,void*);memcpy(&fn,&code,sizeof fn);fn(input,output,saved,operand);
        for(size_t i=0;i<page;++i){
            const size_t off=(size_t)(operand-data);
            const uint8_t expected=i>=off&&i-off<width?input[160+16*reg+i-off]:0xa5;
            assert(data[i]==expected);
        }
        assert(!memcmp(input+160,output+160,256)&&!memcmp(input+24,output+24,4));++extract_count;
    }
    printf("G02 MOVD/MOVQ stores native AMD64 PASS cases=%u\n",extract_count);
    struct sigaction action={.sa_sigaction=move_native_trap,.sa_flags=SA_SIGINFO},previous,previous_ill;
    sigemptyset(&action.sa_mask);assert(!sigaction(SIGSEGV,&action,&previous)&&!sigaction(SIGILL,&action,&previous_ill));
    unsigned faults=0;
    const unsigned fault_cases[][2]={{4,0},{4,1},{4,2},{3,3},{5,0},{5,1},{5,2},{5,4}};
    for(unsigned store=0;store<2;++store)for(unsigned which=0;which<8;++which){
        const unsigned kind=fault_cases[which][0],fault=fault_cases[which][1],expected_vector=fault==4?6:fault<2?13:14;
        if(kind==NON_TEMPORAL_KIND&&!store)continue;
        uint8_t *operand=data+(fault==0?1:fault==1?page+1:fault==2?page:page-8);
        uint8_t *inspect=fault?data+page-32:data;uint8_t prior[32];memset(data,0xa5,page);memcpy(prior,inspect,32);
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        const uint8_t prologue[]={0x48,0x0f,0xae,0x02,0x48,0x0f,0xae,0x0f};
        const uint8_t epilogue[]={0x48,0x0f,0xae,0x06,0x48,0x0f,0xae,0x0a,0xc3};
        memcpy(code,prologue,sizeof prologue);size_t n=sizeof prologue;move_fault_pc=(uintptr_t)(code+n);
        code[n++]=mandatory[kind];code[n++]=0x44;code[n++]=0x0f;code[n++]=opcodes[kind][store];code[n++]=fault==4?0xff:0x39;
        move_resume_pc=(uintptr_t)(code+n);
        if(kind==NON_TEMPORAL_KIND){code[n++]=0x0f;code[n++]=0xae;code[n++]=0xf8;}
        memcpy(code+n,epilogue,sizeof epilogue);
        assert(!mprotect(code,page,PROT_READ|PROT_EXEC));move_fault_count=move_fault_vector=0;
        void (*fn)(void*,void*,void*,void*);memcpy(&fn,&code,sizeof fn);fn(input,output,saved,operand);
        assert(move_fault_count==1&&(unsigned)move_fault_vector==expected_vector);
        assert(!memcmp(input+160,output+160,256)&&!memcmp(prior,inspect,32));
        assert(output[24]==0x3f&&!output[25]&&!output[26]&&!output[27]);++faults;
    }
    assert(!sigaction(SIGSEGV,&previous,NULL)&&!sigaction(SIGILL,&previous_ill,NULL));
    printf("Packed moves native faults PASS cases=%u; alignment #GP before #PF, invalid #UD, cross-page store suppression\n",faults);
    assert(!munmap(code,page)&&!munmap(data,2*page));
}
#endif
static void movd_store_values(SkrX64RunMode mode) {
    /* G02: original musl at file offset 0x1daa0. */
    {
        Fixture f;init(&f);SkrX64SystemState s=initial(),before=s;
        const uint8_t code[]={0x66,0x0f,0x7e,0x44,0x24,0x10};
        const size_t at=(size_t)(s.registers[4]+0x10-DATA_VA);
        uint8_t expected[sizeof f.data];memcpy(expected,f.data,sizeof expected);
        memcpy(expected+at,s.fx.xmm[0],4);
        SkrX64RunResult r;SkrX64RunStatus status=run(&f,&s,code,sizeof code,0,mode,&r);
        if(status!=SKR_X64_RUN_BUDGET_EXHAUSTED)fprintf(stderr,"G02 MOVD store status=%u retired=%zu\n",(unsigned)status,r.instructions);
        assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1&&s.rip==before.rip+sizeof code&&r.memory_address==DATA_VA+at&&r.memory_width==4);
        assert(!memcmp(expected,f.data,sizeof expected)&&!r.mmio_accesses);
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(PTE_A|PTE_D));
        check_unrelated(&s,&before,0,1);++cases;
    }
    const unsigned offsets[]={1,15,PAGE-2,PAGE-1,PAGE-8};
    for(unsigned wide=0;wide<2;++wide)for(unsigned reg=0;reg<16;++reg)
    for(unsigned form=0;form<6;++form)for(unsigned i=0;i<sizeof offsets/sizeof offsets[0];++i){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.status=0x8081;
        const unsigned width=wide?8:4,at=offsets[i];uint8_t code[15],expected[sizeof f.data];
        const size_t n=memory_code(code,&s,0,1,reg,form,wide,DATA_VA+at);code[0]=0x66;
        size_t op=1;while(op+1<n&&code[op]!=0x0f)++op;
        assert(op+1<n&&code[op+1]==0x11);code[op+1]=0x7e;
        const SkrX64SystemState before=s;memcpy(expected,f.data,sizeof expected);
        memcpy(expected+at,s.fx.xmm[reg],width);
        const SkrX64SystemInstruction d=skr_x64_decode_system(code,n,s.rip);
        assert(d.opcode==SKR_X64_SYSTEM_SSE_MOVE_STORE&&d.width==width&&!d.alignment&&d.length==n);
        SkrX64RunResult r;assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        assert(r.instructions==1&&s.rip==before.rip+n&&r.memory_address==DATA_VA+at&&r.memory_width==width);
        assert(!memcmp(expected,f.data,sizeof expected)&&!r.mmio_accesses);
        check_unrelated(&s,&before,reg,1);++cases;
    }
}
static void movd_store_faults(SkrX64RunMode mode) {
    for(unsigned wide=0;wide<2;++wide)for(unsigned fault=0;fault<5;++fault){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[2]=DATA_VA+PAGE-2;
        const uint8_t code[]={0x66,(uint8_t)(wide?0x4c:0x44),0x0f,0x7e,0x02};
        const uint64_t page=DATA_VA+PAGE;
        if(fault==0)pte(&f,page,0);
        if(fault==1)pte(&f,page,leaf(&f,page)&~PTE_U);
        if(fault==2)pte(&f,page,leaf(&f,page)&~PTE_W);
        if(fault==3)pte(&f,page,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==4)pte(&f,page,UINT64_C(0x670000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        const SkrX64SystemState before=s;uint8_t prior[sizeof f.data];memcpy(prior,f.data,sizeof prior);
        SkrX64RunResult r;assert(run(&f,&s,code,sizeof code,0,mode,&r)==(fault<3?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_MEMORY_FAULT));
        assert(!r.instructions&&!memcmp(prior,f.data,sizeof prior)&&!f.mmio_calls);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!(leaf(&f,page)&(PTE_A|PTE_D)));
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx));unchanged(&s,&before);++cases;
    }
    for(unsigned wide=0;wide<2;++wide)for(unsigned controls=0;controls<8;++controls)
    for(unsigned locked=0;locked<2;++locked){
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();
        s.registers[2]=UINT64_C(0x800000000000);s.x87.status=0x8081;s.fx.mxcsr=0x3f;
        if(controls&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(controls&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(controls&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        uint8_t code[6];size_t n=0;code[n++]=0x66;if(locked)code[n++]=0xf0;
        code[n++]=(uint8_t)(wide?0x48:0x40);code[n++]=0x0f;code[n++]=0x7e;code[n++]=0x02;
        const unsigned vector=locked||(controls&5)?6:(controls&2)?7:13;
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,1,mode,&r)==SKR_X64_RUN_HALTED&&r.interrupt_vector==vector&&r.exception_entries==1);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87));
        assert(s.cr2==before.cr2&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++cases;
    }
}

static void all_cases(SkrX64RunMode mode){cases=0;movd_store_values(mode);movd_store_faults(mode);registers(mode);memory_values(mode);faults(mode);}
#endif
int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__) && !defined(_WIN32)
    native_oracle();
#endif
    all_cases(SKR_X64_RUN_REFERENCE);printf("Legacy scalar/packed moves USIR PASS cases=%lu\n",cases);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE){
        all_cases(SKR_X64_RUN_NATIVE);printf("Legacy scalar/packed moves AArch64 PASS cases=%lu\n",cases);}
#else
    for(unsigned k=0;k<MOVE_KINDS;++k)for(unsigned d=0;d<2;++d){
        const uint8_t code[]={mandatory[k],0x0f,opcodes[k][d],0xc1};
        assert(skr_x64_decode_system(code,sizeof code,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);assert(widths[k]<=16&&alignments[k]<=16);}
    const uint8_t streaming[]={0x66,0x0f,0xe7,0x01};assert(skr_x64_decode_system(streaming,sizeof streaming,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    const uint8_t g02[]={0x66,0x0f,0x7e,0x44,0x24,0x10};
    const uint8_t g02q[]={0x66,0x48,0x0f,0x7e,0x02};
    assert(skr_x64_decode_system(g02,sizeof g02,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    assert(skr_x64_decode_system(g02q,sizeof g02q,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    puts("Legacy scalar/packed moves default profile unchanged");
#endif
    return 0;
}
