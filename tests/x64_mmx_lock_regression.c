/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main

/* A high byte encodes the ModRM group for an immediate shift. */
static const uint16_t lock_operations[]={
    0x6e,0x7e,0x6f,0x7f,0x77,
    0xfc,0xfd,0xfe,0xf8,0xf9,0xfa,0xec,0xed,0xe8,0xe9,
    0xdc,0xdd,0xd8,0xd9,0xdb,0xdf,0xeb,0xef,
    0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x6b,0x74,0x75,0x76,
    0xd1,0xd2,0xd3,0xe1,0xe2,0xf1,0xf2,0xf3,0xd5,0xe5,0xf5,
    0x271,0x471,0x671,0x272,0x472,0x672,0x273,0x673};
enum {LOCK_OPERATIONS=sizeof lock_operations/sizeof lock_operations[0]};

static size_t lock_encoding(uint8_t *code,unsigned op,unsigned memory,unsigned rex,unsigned segment) {
    size_t n=0;code[n++]=0xf0;
    if(segment)code[n++]=(uint8_t)segment;
    if(rex)code[n++]=(uint8_t)rex;
    code[n++]=0x0f;code[n++]=(uint8_t)op;
    if(op>=0x100){assert(!memory);code[n++]=(uint8_t)(0xc1|((op>>8)<<3));code[n++]=0x55;}
    else if(op!=0x77)code[n++]=memory?0x07:0xc1;
    return n;
}
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static unsigned long lock_guest_cases;
static unsigned lock_memory_forms(unsigned op){return op==0x77||op>=0x100?1u:2u;}
static const uint8_t lock_boundary_forms[][10]={
    {0xf0,0x4f,0x0f,0x6f,0x84,0x24,0x12,0x34,0x56,0x78},
    {0xf0,0x4f,0x0f,0x71,0xf1,0x55}};
static const size_t lock_boundary_sizes[]={10,6};
static uint64_t lock_word(const uint8_t *p) {
    uint64_t x=0;for(unsigned i=0;i<8;++i)x|=(uint64_t)p[i]<<(8*i);return x;
}
static void lock_guest_one(SkrX64RunMode mode,unsigned op,unsigned memory,unsigned rex,
                           unsigned segment,unsigned controls,unsigned pending,unsigned operand,unsigned kernel) {
    Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();
    if(kernel){s.cs=KERNEL_CS;s.ss=KERNEL_SS;s.registers[4]=STACK_VA+PAGE-16;}
    if(controls&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
    if(controls&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
    if(controls&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
    s.x87.control=pending?0x037e:0x037f;s.x87.status=pending?0x8081:0x2800;
    s.x87.tag=0x5a5a;s.x87.initialized=1;
    for(unsigned i=0;i<sizeof s.x87.physical_registers;++i)
        ((uint8_t *)s.x87.physical_registers)[i]=(uint8_t)(i*13+1);
    s.registers[7]=s.registers[15]=operand==3?UINT64_C(0x0000800000000000):DATA_VA+16;
    if(operand==1)pte(&f,DATA_VA,0);
    if(operand==2)pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
    const SkrX64SystemState before=s;uint8_t data_before[sizeof f.data];memcpy(data_before,f.data,sizeof f.data);
    uint8_t code[15];size_t n=lock_encoding(code,op,memory,rex,segment);
    const SkrX64SystemInstruction decoded=skr_x64_decode_system(code,n,s.rip);
    assert(decoded.invalid_mmx_lock&&decoded.length==n&&!decoded.incomplete);
    SkrX64RunResult r;assert(run(&f,&s,code,n,1,mode,&r)==SKR_X64_RUN_HALTED);
    assert(r.exception_entries==1&&r.interrupt_vector==6&&r.instructions==1);
    assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
    for(unsigned i=0;i<16;++i)if(i!=4)assert(s.registers[i]==before.registers[i]);
    assert(s.cr2==before.cr2&&!f.mmio_calls&&!r.mmio_accesses);
    assert(!memcmp(f.data,data_before,sizeof f.data)&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));
    assert(s.registers[4]>=STACK_VA&&s.registers[4]+40<=STACK_VA+PAGE);
    assert(lock_word(f.stack+(size_t)(s.registers[4]-STACK_VA))==before.rip);
    ++lock_guest_cases;
}
static void lock_guest_matrix(SkrX64RunMode mode) {
    lock_guest_cases=0;
    for(unsigned i=0;i<LOCK_OPERATIONS;++i) {
        unsigned op=lock_operations[i];
        for(unsigned memory=0;memory<lock_memory_forms(op);++memory) {
            for(unsigned controls=0;controls<8;++controls)
            for(unsigned pending=0;pending<2;++pending)
            for(unsigned operand=0;operand<(memory?4u:1u);++operand)
                lock_guest_one(mode,op,memory,0,0,controls,pending,operand,0);
            for(unsigned rex=0x40;rex<=0x4f;++rex)
                lock_guest_one(mode,op,memory,rex,0,7,1,memory?2u:0u,0);
            if(memory)for(unsigned segment=0x64;segment<=0x65;++segment)
                lock_guest_one(mode,op,1,0x49,segment,7,1,2,0);
            lock_guest_one(mode,op,memory,0,0,7,1,memory?2u:0u,1);
        }
    }
    /* Qualified SSE2/scalar moves now decode illegal LOCK into their own #UD
     * path. They must not acquire MMX tag or pending-#MF side effects. */
    const struct { uint8_t code[5]; SkrX64SystemOpcode opcode; } simd[]={
        {{0xf0,0x66,0x0f,0xef,0xc0},SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD},
        {{0xf0,0x66,0x0f,0xef,0x00},SKR_X64_SYSTEM_SSE_INTEGER_LOCK_UD},
        {{0xf0,0xf3,0x0f,0x10,0xc0},SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD},
        {{0xf0,0xf2,0x0f,0x11,0x00},SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD},
        {{0xf0,0x66,0x0f,0x10,0x00},SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD},
        {{0xf0,0xf3,0x0f,0x6f,0x00},SKR_X64_SYSTEM_SSE_MOVE_LOCK_UD}};
    for(unsigned form=0;form<sizeof simd/sizeof simd[0];++form)
    for(unsigned controls=0;controls<8;++controls){
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();
        s.registers[0]=DATA_VA;s.x87.control=0x37e;s.x87.status=0x8081;pte(&f,DATA_VA,0);
        if(controls&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(controls&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(controls&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        const SkrX64SystemState before=s;
        const SkrX64SystemInstruction decoded=skr_x64_decode_system(simd[form].code,5,s.rip);
        assert(decoded.opcode==simd[form].opcode&&decoded.length==5&&!decoded.incomplete&&!decoded.invalid_mmx_lock);
        SkrX64RunResult r;assert(run(&f,&s,simd[form].code,5,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1&&r.interrupt_vector==6&&r.instructions==1);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        for(unsigned reg=0;reg<16;++reg)if(reg!=4)assert(s.registers[reg]==before.registers[reg]);
        assert(s.cr2==before.cr2&&!f.mmio_calls&&!r.mmio_accesses&&!leaf(&f,DATA_VA));
        assert(lock_word(f.stack+(size_t)(s.registers[4]-STACK_VA))==before.rip);++lock_guest_cases;
    }
    /* The remaining unqualified MMX prefix forms stay refused. */
    const uint8_t other[][6]={{0xf0,0x67,0x0f,0x6f,0xc7},
        {0xf0,0xf0,0x0f,0x77},{0xf0,0x0f,0x0b}};
    const size_t lengths[]={5,4,3};
    for(unsigned i=0;i<sizeof lengths/sizeof lengths[0];++i)
        assert(skr_x64_decode_system(other[i],lengths[i],CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    for(unsigned form=0;form<2;++form){
    const uint8_t *complete=lock_boundary_forms[form];const size_t length=lock_boundary_sizes[form];
    for(size_t n=1;n<length;++n)assert(skr_x64_decode_system(complete,n,CODE_VA).incomplete);
    assert(skr_x64_decode_system(complete,length,CODE_VA).length==length);
    /* A missing instruction byte faults before an illegal prefix can retire.
     * Exercise both absent and execute-disabled tails, with pending #MF. */
    for(size_t n=1;n<length;++n)for(unsigned nx=0;nx<2;++nx)
    for(unsigned pending=0;pending<2;++pending){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-n;
        s.x87.control=pending?0x037e:0x037f;s.x87.status=pending?0x8081:0x2800;
        pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,complete,length,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
        assert(!r.instructions&&s.rip==before.rip);unchanged(&s,&before);
        assert(s.cr2==CODE_VA+PAGE&&r.mmu.page_fault_error==
               (SKR_X64_MMU_PF_USER|SKR_X64_MMU_PF_INSTRUCTION|(nx?SKR_X64_MMU_PF_PRESENT:0)));
        assert(!f.mmio_calls&&!r.mmio_accesses);++lock_guest_cases;
    }
    }
    Fixture f;init(&f);assert(!(skr_x64_cpuid(&f.paging,1,0).edx&(1u<<23)));
    printf("MMX LOCK guest %s PASS cases=%lu; #UD priority/state/operand controls; CPUID unchanged\n",
           mode==SKR_X64_RUN_NATIVE?"native":"reference",lock_guest_cases);
}

#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>
#include <cpuid.h>
static sigjmp_buf lock_jump;
static volatile sig_atomic_t lock_trap;
static volatile sig_atomic_t lock_error;
static volatile uintptr_t lock_fault_rip;
static volatile uintptr_t lock_fault_address;
static _Alignas(16) uint8_t lock_saved[512],lock_wanted[512],lock_before[512];
static volatile uint8_t lock_fault_fx[512];
static void lock_signal(int signal,siginfo_t *info,void *context) {
    (void)signal;ucontext_t *u=context;
    lock_trap=(sig_atomic_t)u->uc_mcontext.gregs[REG_TRAPNO];
    lock_error=(sig_atomic_t)u->uc_mcontext.gregs[REG_ERR];
    lock_fault_rip=(uintptr_t)u->uc_mcontext.gregs[REG_RIP];
    lock_fault_address=(uintptr_t)info->si_addr;
    const uint8_t *fp=(const uint8_t *)u->uc_mcontext.fpregs;
    for(unsigned i=0;i<512;++i)lock_fault_fx[i]=fp[i];
    siglongjmp(lock_jump,1);
}
#define LOCK_XMM_CLOBBERS "xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","xmm6","xmm7", \
    "xmm8","xmm9","xmm10","xmm11","xmm12","xmm13","xmm14","xmm15"
static void lock_native_matrix(void) {
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *code=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    uint8_t *data=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(code!=MAP_FAILED&&data!=MAP_FAILED);memset(data,0x55,page);
    assert(!mprotect(code+page,page,PROT_NONE));
    assert(!mprotect(data+page,page,PROT_NONE));
    struct sigaction action={0},old_ill,old_segv,old_fpe;
    action.sa_sigaction=lock_signal;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);
    assert(!sigaction(SIGILL,&action,&old_ill)&&!sigaction(SIGSEGV,&action,&old_segv)&&!sigaction(SIGFPE,&action,&old_fpe));
    __asm__ volatile("fxsave64 %0":"=m"(lock_saved)::"memory");
    volatile unsigned long cases=0;
    for(volatile unsigned i=0;i<LOCK_OPERATIONS;++i)
    for(volatile unsigned memory=0;memory<lock_memory_forms(lock_operations[i]);++memory)
    for(volatile unsigned rex=0;rex<2;++rex)
    for(volatile unsigned pending=0;pending<2;++pending)
    for(volatile unsigned operand=0;operand<(memory?3u:1u);++operand) {
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        /* Preserve the ABI on unexpected success; both RDI and R15 address
         * the fixture, so REX.B cannot accidentally probe another pointer. */
        const uint8_t prologue[]={0x41,0x57,0x49,0x89,0xff};memcpy(code,prologue,sizeof prologue);
        size_t n=sizeof prologue+lock_encoding(code+sizeof prologue,lock_operations[i],memory,rex?0x4f:0,0);
        code[n++]=0x41;code[n++]=0x5f;code[n++]=0xc3;assert(!mprotect(code,page,PROT_READ|PROT_EXEC));
        memcpy(lock_wanted,lock_saved,sizeof lock_wanted);
        lock_wanted[0]=pending?0x7e:0x7f;lock_wanted[1]=3;
        lock_wanted[2]=pending?0x81:0;lock_wanted[3]=pending?0x80:0;
        lock_trap=0;lock_fault_rip=0;
        if(!sigsetjmp(lock_jump,1)) {
            __asm__ volatile("fxrstor64 %[wanted]; fxsave64 %[before]"
                :[before]"=&m"(lock_before):[wanted]"m"(lock_wanted):"memory",LOCK_XMM_CLOBBERS);
            void (*execute)(const void *);memcpy(&execute,&code,sizeof execute);
            execute(operand==2?(const void *)(uintptr_t)UINT64_C(0x0000800000000000):data+(operand==1?page-1:16));
        }
        __asm__ volatile("fxrstor64 %0"::"m"(lock_saved):"memory",LOCK_XMM_CLOBBERS);
        assert(lock_trap==6&&lock_fault_rip==(uintptr_t)(code+sizeof prologue));
        for(unsigned j=0;j<5;++j)assert(lock_fault_fx[j]==lock_before[j]);
        for(unsigned j=24;j<28;++j)assert(lock_fault_fx[j]==lock_before[j]);
        /* FXSAVE slots reserve six bytes per ext80 register; those bytes are
         * not architectural state and need not match a signal frame. */
        for(unsigned reg=0;reg<8;++reg)for(unsigned j=0;j<10;++j)
            assert(lock_fault_fx[32+reg*16+j]==lock_before[32+reg*16+j]);
        for(unsigned j=0;j<page;++j)assert(data[j]==0x55);
        ++cases;
    }
    for(volatile unsigned form=0;form<2;++form)
    for(volatile unsigned n=1;n<=lock_boundary_sizes[form];++n)for(volatile unsigned pending=0;pending<2;++pending){
        assert(!mprotect(code,page,PROT_READ|PROT_WRITE));
        memcpy(code+page-n,lock_boundary_forms[form],n);assert(!mprotect(code,page,PROT_READ|PROT_EXEC));
        memcpy(lock_wanted,lock_saved,sizeof lock_wanted);
        lock_wanted[0]=pending?0x7e:0x7f;lock_wanted[1]=3;
        lock_wanted[2]=pending?0x81:0;lock_wanted[3]=pending?0x80:0;
        lock_trap=0;lock_error=0;lock_fault_address=0;lock_fault_rip=0;
        if(!sigsetjmp(lock_jump,1)){
            __asm__ volatile("fxrstor64 %[wanted]"::[wanted]"m"(lock_wanted):"memory",LOCK_XMM_CLOBBERS);
            uint8_t *entry=code+page-n;void (*execute)(void);memcpy(&execute,&entry,sizeof execute);execute();
        }
        __asm__ volatile("fxrstor64 %0"::"m"(lock_saved):"memory",LOCK_XMM_CLOBBERS);
        assert(lock_fault_rip==(uintptr_t)(code+page-n));
        if(n<lock_boundary_sizes[form])assert(lock_trap==14&&(lock_error&16)&&lock_fault_address==(uintptr_t)(code+page));
        else assert(lock_trap==6);
        ++cases;
    }
    assert(!sigaction(SIGILL,&old_ill,NULL)&&!sigaction(SIGSEGV,&old_segv,NULL)&&!sigaction(SIGFPE,&old_fpe,NULL));
    assert(!munmap(code,2*page)&&!munmap(data,2*page));
    unsigned eax,ebx,ecx,edx;char vendor[13]={0};
    assert(__get_cpuid(0,&eax,&ebx,&ecx,&edx));
    memcpy(vendor,&ebx,4);memcpy(vendor+4,&edx,4);memcpy(vendor+8,&ecx,4);
    assert(__get_cpuid(1,&eax,&ebx,&ecx,&edx));
    printf("MMX LOCK oracle host vendor=%s signature=%08x\n",vendor,eax);
    printf("MMX LOCK native AMD64 PASS cases=%lu; #UD before pending #MF and operand faults\n",cases);
}
#endif
int main(void) {
#if defined(__x86_64__)
    lock_native_matrix();
#endif
    lock_guest_matrix(SKR_X64_RUN_REFERENCE);
#if defined(__aarch64__)
    lock_guest_matrix(SKR_X64_RUN_NATIVE);
#endif
    return 0;
}
#else
int main(void) {
    for(unsigned i=0;i<LOCK_OPERATIONS;++i) {
        uint8_t code[15];size_t n=lock_encoding(code,lock_operations[i],0,0,0);
        assert(skr_x64_decode_system(code,n,CODE_VA).opcode==SKR_X64_SYSTEM_NONE);
    }
    puts("MMX LOCK diagnostic default-disabled PASS");return 0;
}
#endif
