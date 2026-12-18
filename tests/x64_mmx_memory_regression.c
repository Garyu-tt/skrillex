/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

static const uint8_t memory_ops[]={0x6e,0x7e,0x6f,0x7f,
    0xfc,0xfd,0xfe,0xf8,0xf9,0xfa,0xec,0xed,0xe8,0xe9,
    0xdc,0xdd,0xd8,0xd9,0xdb,0xdf,0xeb,0xef,
    0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x6b,0x74,0x75,0x76,
    0xd1,0xd2,0xd3,0xe1,0xe2,0xf1,0xf2,0xf3,0xd5,0xe5,0xf5};
static const uint8_t segments[]={0,0x26,0x2e,0x36,0x3e,0x64,0x65};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static unsigned long cases;
static SkrX64SystemState mmx_state(void) {
    SkrX64SystemState s=initial();
    for(unsigned i=0;i<80;++i)((uint8_t *)s.x87.physical_registers)[i]=(uint8_t)(i*11+3);
    s.x87.tag=0x5a5a;return s;
}
static void map_data_alias(Fixture *f,uint64_t address) {
    for(unsigned l=0;l<3;++l)
        put64(f->tables+table_offset(l,address),(TABLE_PA+(l+1)*PAGE)|PTE_P|PTE_W|PTE_U);
    pte(f,address,DATA_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
}
static size_t prefix(uint8_t *code,unsigned a32,unsigned segment,unsigned order,unsigned lock) {
    size_t n=0;
    if(lock==1)code[n++]=0xf0;
    if(order&&segment)code[n++]=(uint8_t)segment;
    if(a32)code[n++]=0x67;
    if(lock==2)code[n++]=0xf0;
    if(!order&&segment)code[n++]=(uint8_t)segment;
    if(lock==3)code[n++]=0xf0;
    return n;
}
static void disp32(uint8_t *code,size_t *n,uint64_t value) {
    for(unsigned i=0;i<4;++i)code[(*n)++]=(uint8_t)(value>>(8*i));
}
/* Independent addressing equations, including EIP-relative and a 32-bit
 * SIB sum overflowing 2^32. High GPR bits must disappear only with 67. */
static size_t address_code(uint8_t *code,SkrX64SystemState *s,unsigned op,
                           unsigned form,unsigned a32,unsigned segment,unsigned order,
                           unsigned lock,uint64_t linear,unsigned wide) {
    size_t n=prefix(code,a32,segment,order,lock);
    const uint64_t base=segment==0x64?s->segment_bases.fs:segment==0x65?s->segment_bases.gs:0;
    const uint64_t ea=linear-base,high=a32?UINT64_C(0x9265000000000000):0;
    const unsigned rex=(form==3?0x47:0x40)|(wide?8u:0u);
    code[n++]=(uint8_t)rex;code[n++]=0x0f;code[n++]=(uint8_t)op;
    switch(form) {
    case 0: code[n++]=0x07;s->registers[7]=ea|high;break;
    case 1: code[n++]=0x43;code[n++]=0x20;s->registers[3]=(ea-0x20)|high;break;
    case 2: code[n++]=0x85;disp32(code,&n,UINT32_C(0xfffffff0));s->registers[5]=(ea+16)|high;break;
    case 3: code[n++]=0x44;code[n++]=0xcc;code[n++]=4;
        s->registers[12]=(ea-68)|high;s->registers[9]=(a32?UINT64_C(0x20000008):8)|high;break;
    case 4: code[n++]=0x05;disp32(code,&n,ea-(s->rip+n+4));break;
    case 5: code[n++]=0x04;code[n++]=0x25;disp32(code,&n,ea);break;
    case 6: code[n++]=0x44;code[n++]=0x24;code[n++]=0x20;s->registers[4]=(ea-0x20)|high;break;
    default:assert(0);
    }
    return n;
}
static void equivalent_addresses(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof memory_ops;++o)
    for(unsigned a32=0;a32<2;++a32)
    for(unsigned seg=0;seg<sizeof segments;++seg)
    for(unsigned form=0;form<7;++form)
    for(unsigned order=0;order<2;++order) {
        Fixture f,b;init(&f);init(&b);SkrX64SystemState s=mmx_state(),expected=s;
        const unsigned segment=segments[seg],wide=(o+form)&1u;
        uint64_t linear=DATA_VA+16;
        /* High GS proves segment addition is after 32-bit wrapping. */
        if(segment==0x65){s.segment_bases.gs=UINT64_C(0xffff800000000000);linear+=s.segment_bases.gs;map_data_alias(&f,linear);map_data_alias(&b,linear);}
        if(segment==0x64)s.segment_bases.fs=0x1000;
        expected.registers[7]=linear;
        uint8_t code[15],baseline[]={wide?0x48:0x40,0x0f,memory_ops[o],0x07};
        const size_t n=address_code(code,&s,memory_ops[o],form,a32,segment,order,0,linear,wide);
        SkrX64RunResult r,br;
        assert(run(&b,&expected,baseline,sizeof baseline,0,mode,&br)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        const SkrX64SystemState before=s;
        const SkrX64RunStatus status=run(&f,&s,code,n,0,mode,&r);
        if(status!=SKR_X64_RUN_BUDGET_EXHAUSTED)fprintf(stderr,"address op=%02x form=%u a32=%u seg=%02x status=%d\n",memory_ops[o],form,a32,segment,status);
        assert(status==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        assert(r.memory_address==linear&&r.memory_width==br.memory_width);
        assert(!memcmp(&s.x87,&expected.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!memcmp(f.data,b.data,sizeof f.data)&&s.rflags==before.rflags);
        assert(!memcmp(s.registers,before.registers,sizeof s.registers));
        assert(!f.mmio_calls&&!r.mmio_accesses);++cases;
    }
}
static SkrX64RunStatus fault_run(Fixture *f,SkrX64SystemState *s,const uint8_t *code,
                                 size_t n,SkrX64RunMode mode,SkrX64RunResult *r) {
    install_fault_gates(f);
    memcpy(f->meta+IDT_OFFSET+12*16,f->meta+IDT_OFFSET+13*16,16);
    memcpy(f->meta+IDT_OFFSET+16*16,f->meta+IDT_OFFSET+13*16,16);
    memcpy(f->code+(size_t)(s->rip-CODE_VA),code,n);
    SkrX64SystemConfig c=config(f,1);c.idt.limit=17*16-1;
    return skr_x64_run_system(&f->machine,&f->paging,&c,CODE_VA,sizeof f->code,s,1,mode,r);
}
static void faults(SkrX64RunMode mode) {
    const unsigned ops[]={0x6e,0x7e,0x6f,0x7f,0x60,0xfc,0xd1};
    const unsigned regs[]={7,5,12,13,4};
    const uint64_t bad[]={UINT64_C(0x800000000000),UINT64_C(0x7ffffffffffe)};
    for(unsigned o=0;o<sizeof ops/sizeof ops[0];++o)
    for(unsigned base=0;base<sizeof regs/sizeof regs[0];++base)
    for(unsigned seg=0;seg<sizeof segments;++seg)
    for(unsigned addr=0;addr<sizeof bad/sizeof bad[0];++addr) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_state();
        uint8_t code[15];size_t n=prefix(code,0,segments[seg],0,0);
        if(regs[base]>=8)code[n++]=0x41;
        code[n++]=0x0f;code[n++]=(uint8_t)ops[o];
        if(regs[base]==7)code[n++]=7;
        else if(regs[base]==12||regs[base]==4){code[n++]=4;code[n++]=0x24;}
        else {code[n++]=0x45;code[n++]=0;}
        s.registers[regs[base]]=bad[addr];
        const SkrX64SystemState before=s;SkrX64RunResult r;
        const unsigned vector=(regs[base]==4||regs[base]==5)&&segments[seg]!=0x64&&segments[seg]!=0x65?12:13;
        const SkrX64RunStatus status=fault_run(&f,&s,code,n,mode,&r);
        if(status!=SKR_X64_RUN_HALTED||r.interrupt_vector!=vector)fprintf(stderr,"fault op=%02x base=%u seg=%02x addr=%u status=%d vector=%u wanted=%u\n",ops[o],regs[base],segments[seg],addr,status,r.interrupt_vector,vector);
        assert(status==SKR_X64_RUN_HALTED&&r.interrupt_vector==vector&&r.exception_entries==1);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(s.cr2==before.cr2&&!f.mmio_calls&&!r.mmio_accesses);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
        assert(get64(f.stack+s.registers[4]-STACK_VA)==0);
        assert(get64(f.stack+s.registers[4]-STACK_VA+8)==before.rip);++cases;
    }
    /* Newly admitted prefix orders must still fault before operand access. */
    for(unsigned o=0;o<sizeof ops/sizeof ops[0];++o)
    for(unsigned lock=0;lock<=3;++lock)
    for(unsigned controls=0;controls<8;++controls)
    for(unsigned order=0;order<2;++order) {
        Fixture f;init(&f);SkrX64SystemState s=mmx_state();
        if(controls&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(controls&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(controls&4){s.x87.control=0x37e;s.x87.status=0x8081;}
        s.segment_bases.fs=UINT64_C(0x7ffffffff000);
        uint8_t code[15];const size_t n=address_code(code,&s,ops[o],3,1,0x64,order,lock,
            UINT64_C(0x800000000010),0);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        const unsigned vector=lock||(controls&1)?6:(controls&2)?7:(controls&4)?16:13;
        assert(fault_run(&f,&s,code,n,mode,&r)==SKR_X64_RUN_HALTED&&r.interrupt_vector==vector);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(s.cr2==before.cr2&&!f.mmio_calls&&!r.mmio_accesses);++cases;
    }
}
static void fetch_boundaries(SkrX64RunMode mode) {
    const uint8_t eip[]={0x67,0x0f,0x6f,0x05,0x20,0,0,0};
    const SkrX64SystemInstruction eip_decoded=skr_x64_decode_system(eip,sizeof eip,UINT64_C(0xfffffffc));
    UsirMachine address_machine={0};
    assert(eip_decoded.length==8&&eip_decoded.address.address32);
    assert(skr_x64_memory_address(&eip_decoded.address,&address_machine)==0x24);
    /* A 64-bit wrap is an explicit prepared-memory refusal, not #GP. Native
     * hardware's inaccessible high page produces #PF (tested separately). */
    Fixture wrap;init(&wrap);SkrX64SystemState ws=mmx_state();ws.registers[7]=UINT64_MAX-1;
    const SkrX64SystemState wb=ws;const uint8_t wrapping[]={0x0f,0x6f,0x07};SkrX64RunResult wr;
    assert(run(&wrap,&ws,wrapping,sizeof wrapping,0,mode,&wr)==SKR_X64_RUN_MEMORY_FAULT);
    unchanged(&ws,&wb);assert(!wr.instructions&&ws.cr2==wb.cr2&&wr.memory_status==SKR_MACHINE_RANGE);
    uint8_t code[]={0xf0,0x67,0x64,0x4f,0x0f,0x6f,0x84,0x8c,0x10,0x20,0x30,0x40};
    for(size_t n=1;n<sizeof code;++n) {
        assert(skr_x64_decode_system(code,n,CODE_VA).incomplete);
        for(unsigned nx=0;nx<2;++nx) {
            Fixture f;init(&f);SkrX64SystemState s=mmx_state();s.rip=CODE_VA+PAGE-n;
            pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);
            const SkrX64SystemState before=s;SkrX64RunResult r;
            assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!r.instructions&&s.rip==before.rip);unchanged(&s,&before);
            assert(s.cr2==CODE_VA+PAGE&&!f.mmio_calls);++cases;
        }
    }
    const uint8_t reserved[][6]={{0x67,0x0f,0x6f,0xc0},{0x2e,0x0f,0x77},
        {0x67,0x67,0x0f,0x6f,0x00},{0x64,0x65,0x0f,0x6f,0x00},
        {0xf0,0xf0,0x0f,0x6f,0x00},{0x67,0xf2,0x0f,0x6f,0x00}};
    const size_t lengths[]={4,3,5,5,5,5};
    for(unsigned i=0;i<sizeof lengths/sizeof lengths[0];++i)
        assert(skr_x64_decode_system(reserved[i],lengths[i],CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    Fixture f;init(&f);assert(!(skr_x64_cpuid(&f.paging,1,0).edx&(1u<<23)));
}
static void operand_boundaries(SkrX64RunMode mode) {
    /* 67 wraps address formation, never the bytes following the first byte.
     * An m64 beginning at 0xfffffffe continues above the 4-GiB boundary. */
    Fixture f;init(&f);SkrX64SystemState s=mmx_state();
    const uint64_t first=UINT64_C(0xfffff000),second=UINT64_C(0x100000000);
    map_data_alias(&f,first);map_data_alias(&f,second);
    pte(&f,second,(DATA_PA+PAGE)|PTE_P|PTE_W|PTE_U|PTE_NX);
    for(unsigned i=0;i<8;++i)f.data[PAGE-2+i]=(uint8_t)(0x21+7*i);
    s.registers[7]=UINT64_C(0x92650000fffffffe);
    const uint8_t crossing[]={0x67,0x0f,0x6f,0x07};SkrX64RunResult r;
    assert(run(&f,&s,crossing,sizeof crossing,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.memory_address==UINT64_C(0xfffffffe)&&!memcmp(s.x87.physical_registers[0],f.data+PAGE-2,8));++cases;
    const uint8_t ops[]={0x6e,0x7e,0x6f,0x7f,0x60,0xfc,0xd1};
    for(unsigned op=0;op<sizeof ops;++op)for(unsigned mmio=0;mmio<2;++mmio){
        init(&f);s=mmx_state();s.segment_bases.fs=0x1000;
        uint8_t code[15];const size_t n=address_code(code,&s,ops[op],3,1,0x64,op&1u,0,DATA_VA+PAGE-2,0);
        pte(&f,DATA_VA+PAGE,mmio?MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX:0);
        const SkrX64SystemState before=s;uint8_t bytes[sizeof f.data];memcpy(bytes,f.data,sizeof bytes);
        const SkrX64RunStatus status=run(&f,&s,code,n,0,mode,&r);
        assert(status==(mmio?SKR_X64_RUN_MEMORY_FAULT:SKR_X64_RUN_INTERRUPT_FAULT));
        unchanged(&s,&before);assert(!r.instructions&&s.rip==before.rip);
        assert(!f.mmio_calls&&!r.mmio_accesses&&!memcmp(bytes,f.data,sizeof bytes));
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
        if(!mmio)assert(s.cr2==DATA_VA+PAGE);
        ++cases;
    }
}

#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>
#include <sys/syscall.h>
#include <asm/prctl.h>
static sigjmp_buf fault_jump;
static volatile sig_atomic_t observed_trap,observed_error;
static _Alignas(16) uint8_t saved_fx[512];
static void observe_fault(int signal,siginfo_t *info,void *context) {
    (void)signal;(void)info;ucontext_t *u=context;
    observed_trap=(sig_atomic_t)u->uc_mcontext.gregs[REG_TRAPNO];
    observed_error=(sig_atomic_t)u->uc_mcontext.gregs[REG_ERR];
    siglongjmp(fault_jump,1);
}
static void native_faults(void) {
    const uint8_t ops[]={0x6e,0x7e,0x6f,0x7f,0x60,0xfc,0xd1};
    const uint64_t bad[]={UINT64_C(0x800000000000),UINT64_C(0x7ffffffffffe),UINT64_MAX-1};
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *code=mmap(NULL,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(code!=MAP_FAILED);
    struct sigaction action={0},old_segv,old_bus,old_ill;
    action.sa_sigaction=observe_fault;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGSEGV,&action,&old_segv)&&!sigaction(SIGBUS,&action,&old_bus)&&!sigaction(SIGILL,&action,&old_ill));
    __asm__ volatile("fxsave64 %0":"=m"(saved_fx)::"memory");
    volatile unsigned count=0;
    for(volatile unsigned base=0;base<4;++base)
    for(volatile unsigned seg=0;seg<5;++seg)
    for(volatile unsigned lock=0;lock<2;++lock)
    for(volatile unsigned op=0;op<sizeof ops;++op)
    for(volatile unsigned addr=0;addr<sizeof bad/sizeof bad[0];++addr) {
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        const uint8_t entry[]={0x55,0x41,0x54,0x41,0x55,0x48,0x89,0xfd,0x49,0x89,0xfc,0x49,0x89,0xfd};
        memcpy(code,entry,sizeof entry);size_t n=sizeof entry;
        if(segments[seg])code[n++]=segments[seg];
        if(lock)code[n++]=0xf0;
        if(base>=2)code[n++]=0x41;
        code[n++]=0x0f;code[n++]=ops[op];
        if(base==0)code[n++]=7;
        else if(base==2){code[n++]=4;code[n++]=0x24;}
        else {code[n++]=0x45;code[n++]=0;}
        const uint8_t end[]={0x41,0x5d,0x41,0x5c,0x5d,0xc3};memcpy(code+n,end,sizeof end);
        assert(!mprotect(code,page,PROT_READ|PROT_EXEC));
        void (*fn)(uint64_t);_Static_assert(sizeof fn==sizeof code,"function pointer width");memcpy(&fn,&code,sizeof fn);
        observed_trap=0;observed_error=-1;
        if(!sigsetjmp(fault_jump,1)){__asm__ volatile("fninit":::"memory");fn(bad[addr]);}
        __asm__ volatile("fxrstor64 %0"::"m"(saved_fx):"memory");
        const unsigned expected=lock?6:addr==2?14:base==1?12:13;
        if(observed_trap!=(sig_atomic_t)expected)fprintf(stderr,"native op=%02x addr=%u base=%u segment=%02x lock=%u trap=%d expected=%u\n",ops[op],addr,base,segments[seg],lock,observed_trap,expected);
        assert(observed_trap==(sig_atomic_t)expected);
        if(expected!=14)assert(observed_error==0);
        ++count;
    }
    assert(!sigaction(SIGSEGV,&old_segv,NULL)&&!sigaction(SIGBUS,&old_bus,NULL)&&!sigaction(SIGILL,&old_ill,NULL));
    assert(!munmap(code,page));printf("MMX native segment/LOCK/noncanonical faults PASS cases=%u\n",count);
}
static void native_address32(void) {
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *code=mmap(NULL,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    uint8_t *low=mmap(NULL,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT,-1,0);
    uint8_t *high=mmap(NULL,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(code!=MAP_FAILED&&low!=MAP_FAILED&&high!=MAP_FAILED&&(uintptr_t)low<UINT32_MAX);
    const uint64_t value=UINT64_C(0xb24e917ef5ab3621);memcpy(low+16,&value,8);memcpy(high+16,&value,8);
    unsigned long saved_gs;assert(!syscall(SYS_arch_prctl,ARCH_GET_GS,&saved_gs));
    assert(!syscall(SYS_arch_prctl,ARCH_SET_GS,(unsigned long)high));
    __asm__ volatile("fxsave64 %0":"=m"(saved_fx)::"memory");
    unsigned count=0;
    for(unsigned seg=0;seg<6;++seg)for(unsigned order=0;order<2;++order)
    for(unsigned wide=0;wide<2;++wide)for(unsigned sib=0;sib<2;++sib) {
        /* GS selects an owned high mapping, avoiding any change to TLS/FS. */
        const unsigned segment=seg==5?0x65:segments[seg];
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        size_t n=0;if(sib){code[n++]=0xb8;disp32(code,&n,UINT32_C(0x20000008));}
        n+=prefix(code+n,1,segment,order,0);code[n++]=wide?0x48:0x40;
        code[n++]=0x0f;code[n++]=0x6e;
        if(sib){code[n++]=0x44;code[n++]=0xc7;code[n++]=4;}else code[n++]=7;
        const uint8_t end[]={0x48,0x0f,0x7e,0xc0,0x0f,0x77,0xc3};memcpy(code+n,end,sizeof end);
        assert(!mprotect(code,page,PROT_READ|PROT_EXEC));
        uint64_t (*fn)(uint64_t);_Static_assert(sizeof fn==sizeof code,"function pointer width");memcpy(&fn,&code,sizeof fn);
        uint64_t ea=seg==5?16:(uintptr_t)(low+16);if(sib)ea-=68;
        const uint64_t input=(uint32_t)ea|UINT64_C(0x9265000000000000);
        const uint64_t got=fn(input);
        __asm__ volatile("fxrstor64 %0"::"m"(saved_fx):"memory");
        assert(got==(wide?value:(uint32_t)value));++count;
    }
    assert(!syscall(SYS_arch_prctl,ARCH_SET_GS,saved_gs));
    assert(!munmap(code,page)&&!munmap(low,page)&&!munmap(high,page));
    printf("MMX native address32/legacy-segment/GS/SIB-wrap PASS cases=%u\n",count);
}
#endif
#endif

int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__)
    native_faults();
    native_address32();
#endif
    cases=0;equivalent_addresses(SKR_X64_RUN_REFERENCE);faults(SKR_X64_RUN_REFERENCE);fetch_boundaries(SKR_X64_RUN_REFERENCE);operand_boundaries(SKR_X64_RUN_REFERENCE);
    printf("MMX memory reference PASS cases=%lu; address32/segments/canonical/LOCK/fetch; CPUID unchanged\n",cases);
#if defined(__aarch64__)
    cases=0;equivalent_addresses(SKR_X64_RUN_NATIVE);faults(SKR_X64_RUN_NATIVE);fetch_boundaries(SKR_X64_RUN_NATIVE);operand_boundaries(SKR_X64_RUN_NATIVE);
    printf("MMX memory native PASS cases=%lu\n",cases);
#endif
#else
    for(unsigned o=0;o<sizeof memory_ops;++o)for(unsigned seg=0;seg<sizeof segments;++seg){
        const uint8_t code[]={0x67,segments[seg]?segments[seg]:0x3e,0x0f,memory_ops[o],0x07};
        assert(skr_x64_decode_system(code,sizeof code,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    }
    puts("MMX memory default profile remains refused");
#endif
    return 0;
}
