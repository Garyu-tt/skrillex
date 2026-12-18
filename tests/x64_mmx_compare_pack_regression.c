/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "../source/x64_mmx_alu.h"

static const uint8_t operations[]={0x60,0x61,0x62,0x63,0x64,0x65,0x66,
    0x67,0x68,0x69,0x6a,0x6b,0x74,0x75,0x76};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "../source/linux_direct_sha256.h"
static unsigned long cases, native_cases, guest_cases;
static unsigned memory_bytes(unsigned op) { return op >= 0x60 && op <= 0x62 ? 4 : 8; }
static int64_t signed_lane(uint64_t value,unsigned bits) {
    const uint64_t modulus=UINT64_C(1)<<bits;
    return value < modulus/2 ? (int64_t)value : (int64_t)value-(int64_t)modulus;
}
static uint64_t expected(unsigned op,uint64_t left,uint64_t right) {
    uint64_t out=0;
    if(op==0x63||op==0x67||op==0x6b) {
        const unsigned width=op==0x6b?4:2, small=width/2;
        for(unsigned lane=0;lane<8/width;++lane)for(unsigned source=0;source<2;++source) {
            uint64_t raw=((source?right:left)>>(lane*width*8))&((UINT64_C(1)<<(width*8))-1);
            int64_t v=signed_lane(raw,width*8),lo=op==0x67?0:-(INT64_C(1)<<(small*8-1));
            int64_t hi=op==0x67?255:(INT64_C(1)<<(small*8-1))-1;
            if(v<lo)v=lo;
            if(v>hi)v=hi;
            out|=((uint64_t)v&((UINT64_C(1)<<(small*8))-1))<<((source*4+lane*small)*8);
        }
        return out;
    }
    const unsigned bits=op==0x61||op==0x65||op==0x69||op==0x75?16:
                        op==0x62||op==0x66||op==0x6a||op==0x76?32:8;
    const uint64_t mask=(UINT64_C(1)<<bits)-1;
    if(op==0x64||op==0x65||op==0x66||op==0x74||op==0x75||op==0x76) {
        for(unsigned i=0;i<64/bits;++i) {
            uint64_t a=(left>>(i*bits))&mask,b=(right>>(i*bits))&mask;
            if(op>=0x74 ? a==b : signed_lane(a,bits)>signed_lane(b,bits))out|=mask<<(i*bits);
        }
    } else {
        const unsigned start=op>=0x68?32/bits:0;
        for(unsigned i=0;i<32/bits;++i) {
            out|=((left>>((start+i)*bits))&mask)<<(i*bits*2);
            out|=((right>>((start+i)*bits))&mask)<<((i*2+1)*bits);
        }
    }
    return out;
}
#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>
#define HW(OP,INSN) case OP: __asm__ volatile( \
    "pushfq; popq %[before]; fxsave64 %[saved]; movq %[left],%%mm0; movq %[right],%%mm1; " \
    INSN " %%mm1,%%mm0; movq %%mm0,%[out]; fxsave64 %[image]; fxrstor64 %[saved]; pushfq; popq %[after]" \
    : [before]"=&r"(before),[after]"=r"(after),[saved]"=m"(saved),[image]"=m"(image),[out]"=m"(out) \
    : [left]"m"(left),[right]"m"(right) : "mm0","mm1","memory"); break
static uint64_t hardware(unsigned op,uint64_t left,uint64_t right) {
    _Alignas(16) uint8_t saved[512],image[512];uint64_t out=0,before,after;
    switch(op) {
    HW(0x60,"punpcklbw");HW(0x61,"punpcklwd");HW(0x62,"punpckldq");
    HW(0x63,"packsswb");HW(0x64,"pcmpgtb");HW(0x65,"pcmpgtw");HW(0x66,"pcmpgtd");
    HW(0x67,"packuswb");HW(0x68,"punpckhbw");HW(0x69,"punpckhwd");HW(0x6a,"punpckhdq");
    HW(0x6b,"packssdw");HW(0x74,"pcmpeqb");HW(0x75,"pcmpeqw");HW(0x76,"pcmpeqd");
    default:assert(0);return 0;
    }
    assert(before==after && image[4]==0xff && !(image[3]&0x38));
    assert(image[40]==0xff && image[41]==0xff);
    ++native_cases;return out;
}
#undef HW
#define MEM_HW(OP,INSN) case OP: __asm__ volatile("movq %[left],%%mm0; " INSN " (%[right]),%%mm0; movq %%mm0,%[out]" \
    :[out]"=m"(out):[left]"m"(left),[right]"r"(right):"mm0","memory"); break
static uint64_t hardware_memory(unsigned op,const uint8_t *right) {
    const uint64_t left=UINT64_C(0x8877665544332211);uint64_t out;
    switch(op) {
    MEM_HW(0x60,"punpcklbw");MEM_HW(0x61,"punpcklwd");MEM_HW(0x62,"punpckldq");
    MEM_HW(0x63,"packsswb");MEM_HW(0x64,"pcmpgtb");MEM_HW(0x65,"pcmpgtw");MEM_HW(0x66,"pcmpgtd");
    MEM_HW(0x67,"packuswb");MEM_HW(0x68,"punpckhbw");MEM_HW(0x69,"punpckhwd");MEM_HW(0x6a,"punpckhdq");
    MEM_HW(0x6b,"packssdw");MEM_HW(0x74,"pcmpeqb");MEM_HW(0x75,"pcmpeqw");MEM_HW(0x76,"pcmpeqd");
    default:assert(0);return 0;
    }
    return out;
}
#undef MEM_HW
static sigjmp_buf native_jump;
static volatile sig_atomic_t native_trap;
static void native_fault(int signal,siginfo_t *info,void *context) {
    (void)signal;(void)info;
    native_trap=(sig_atomic_t)((ucontext_t *)context)->uc_mcontext.gregs[REG_TRAPNO];
    siglongjmp(native_jump,1);
}
static void native_boundaries(void) {
    const size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uint8_t *p=mmap(NULL,2*page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(p!=MAP_FAILED);memset(p,0x55,page);assert(!mprotect(p+page,page,PROT_NONE));
    struct sigaction action={0},old;action.sa_sigaction=native_fault;action.sa_flags=SA_SIGINFO;
    sigemptyset(&action.sa_mask);assert(!sigaction(SIGSEGV,&action,&old));
    _Alignas(16) uint8_t saved[512];__asm__ volatile("fxsave64 %0":"=m"(saved));
    for(volatile unsigned i=0;i<sizeof operations;++i) {
        const unsigned op=operations[i];
        for(volatile unsigned available=0;available<=8;++available) {
            native_trap=0;volatile uint64_t out=0;
            if(!sigsetjmp(native_jump,1))out=hardware_memory(op,p+page-available);
            __asm__ volatile("fxrstor64 %0"::"m"(saved):"memory",
                "xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","xmm6","xmm7",
                "xmm8","xmm9","xmm10","xmm11","xmm12","xmm13","xmm14","xmm15");
            assert(native_trap==(available<memory_bytes(op)?14:0));
            if(!native_trap)assert(out==expected(op,UINT64_C(0x8877665544332211),
                            memory_bytes(op)==4?UINT64_C(0x55555555):UINT64_C(0x5555555555555555)));
        }
    }
    assert(!sigaction(SIGSEGV,&old,NULL));assert(!munmap(p,2*page));
    puts("MMX native memory footprint PASS: 135 probes; low unpack m32, other forms m64");
}

#endif
static void check_value(Sha256 *hash,unsigned op,uint64_t a,uint64_t b) {
    uint64_t got=0;assert(skr_x64_mmx_alu(op,a,b,&got));
    assert(got==expected(op,a,b));
#if defined(__x86_64__)
    assert(got==hardware(op,a,b));
#endif
    uint8_t raw[25];raw[0]=(uint8_t)op;
    for(unsigned i=0;i<8;++i){raw[1+i]=(uint8_t)(a>>(8*i));raw[9+i]=(uint8_t)(b>>(8*i));raw[17+i]=(uint8_t)(got>>(8*i));}
    sha256_update(hash,raw,sizeof raw);++cases;
}
static void arithmetic_corpus(void) {
    uint32_t empty[8];sha256((const uint8_t *)"",0,empty);
    assert(empty[0]==0xe3b0c442 && empty[7]==0x7852b855);
    Sha256 hash;sha256_init(&hash);
    const uint8_t byte_ops[]={0x64,0x74};
    for(unsigned o=0;o<sizeof byte_ops;++o)for(unsigned a=0;a<256;++a)for(unsigned b=0;b<256;b+=8) {
        uint64_t left=0,right=0;for(unsigned i=0;i<8;++i){left|=(uint64_t)a<<(8*i);right|=(uint64_t)(b+i)<<(8*i);}
        check_value(&hash,byte_ops[o],left,right);
    }
    const uint16_t word_edges[]={0,1,0x7f,0x80,0xff,0x100,0x7fff,0x8000,0x8001,0xff00,0xfffe,0xffff};
    for(unsigned op=0;op<2;++op)for(unsigned base=0;base<65536;base+=4)
    for(unsigned e=0;e<sizeof word_edges/sizeof word_edges[0];++e) {
        uint64_t a=0,b=0;for(unsigned i=0;i<4;++i){a|=(uint64_t)(base+i)<<(16*i);b|=(uint64_t)word_edges[e]<<(16*i);}
        check_value(&hash,op?0x75:0x65,a,b);
    }
    for(unsigned op=0;op<2;++op)for(unsigned base=0;base<65536;base+=4) {
        uint64_t a=0,b=0;for(unsigned i=0;i<4;++i){a|=(uint64_t)(base+i)<<(16*i);b|=(uint64_t)(65535-base-i)<<(16*i);}
        check_value(&hash,op?0x67:0x63,a,b);
    }
    const uint8_t unpack[]={0x60,0x61,0x62,0x68,0x69,0x6a};
    for(unsigned op=0;op<sizeof unpack;++op)for(unsigned bit=0;bit<64;++bit) {
        check_value(&hash,unpack[op],UINT64_C(1)<<bit,0);
        check_value(&hash,unpack[op],0,UINT64_C(1)<<bit);
    }
    const uint64_t edges[]={0,1,UINT64_MAX,0x7f7f7f7f7f7f7f7f,0x8080808080808080,
        0x007fff800080ff7f,0x7fff80007ffe8001,0x0001ffff0000ffff,0xffff0000ffff0000,
        0x7fffffff7fffffff,0x8000000080000000,0x0000000100000001,
        0x00007fff00008000,0xffff8000ffff7fff,0x0000ffff00010000,0xffff0000fffeffff};
    uint64_t seed=UINT64_C(0xb5e497f026aa38d1);
    for(unsigned o=0;o<sizeof operations;++o) {
        for(unsigned a=0;a<sizeof edges/sizeof edges[0];++a)for(unsigned b=0;b<sizeof edges/sizeof edges[0];++b)
            check_value(&hash,operations[o],edges[a],edges[b]);
        for(unsigned i=0;i<256;++i){seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;uint64_t a=seed;
            seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;check_value(&hash,operations[o],a,seed);}
    }
    uint32_t digest[8];sha256_finish(&hash,digest);
    const uint32_t native_digest[8]={0xbe25426e,0x712b62b3,0xbe177d37,0x236d9007,
                                    0xd065ddd3,0x7670be85,0xd8a4373c,0x363b9604};
    assert(!memcmp(digest,native_digest,sizeof digest));
    printf("MMX compare/pack/unpack arithmetic corpus cases=%lu native=%lu sha256=",cases,native_cases);
    for(unsigned i=0;i<8;++i)printf("%08"PRIx32,digest[i]);
    puts("");
    uint64_t guard=UINT64_C(0xfacec0ffee123456);assert(!skr_x64_mmx_alu(0,0,0,&guard));
    assert(guard==UINT64_C(0xfacec0ffee123456));
}
static SkrX64SystemState alu_initial(unsigned top) {
    SkrX64SystemState s=initial();s.x87.status=(uint16_t)(0x4100u|(top<<11));s.x87.tag=0xaaaa;
    for(unsigned i=0;i<8;++i){put64(s.x87.physical_registers[i],UINT64_C(0x7f80fffe01008000)+(UINT64_C(0x1123456789abcdef)*i));s.x87.physical_registers[i][8]=0xff;s.x87.physical_registers[i][9]=0x3f;}
    return s;
}
static void state_unchanged(const SkrX64SystemState *s,const SkrX64SystemState *before) {
    assert(!memcmp(s->registers,before->registers,sizeof s->registers));
    assert(s->rflags==before->rflags && s->defined_flags==before->defined_flags);
    assert(!memcmp(&s->x87,&before->x87,sizeof s->x87));assert(!memcmp(&s->fx,&before->fx,sizeof s->fx));
}
static void success(Fixture *f,SkrX64SystemState *s,const uint8_t *code,size_t length,
                    unsigned op,unsigned dst,uint64_t source,SkrX64RunMode mode) {
    SkrX64SystemState before=*s,wanted=*s;uint8_t old[sizeof f->data];memcpy(old,f->data,sizeof old);
    put64(wanted.x87.physical_registers[dst],expected(op,get64(before.x87.physical_registers[dst]),source));
    wanted.x87.physical_registers[dst][8]=wanted.x87.physical_registers[dst][9]=0xff;
    wanted.x87.tag=0;wanted.x87.status&=(uint16_t)~0x3800u;
    SkrX64RunResult r;assert(run(f,s,code,length,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
    assert(r.instructions==1 && s->rip==before.rip+length);state_unchanged(s,&wanted);
    const SkrX64SystemInstruction decoded=skr_x64_decode_system(code,length,before.rip);
    assert(r.memory_width==(decoded.opcode==SKR_X64_SYSTEM_MMX_ALU_MEMORY?memory_bytes(op):0));
    assert(!memcmp(old,f->data,sizeof old) && !r.mmio_accesses && !f->mmio_calls);++guest_cases;
}
static void register_forms(SkrX64RunMode mode) {
    const unsigned prefixes[]={0,0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47,
                                0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f};
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned dst=0;dst<8;++dst)
    for(unsigned src=0;src<8;++src)for(unsigned p=0;p<sizeof prefixes/sizeof prefixes[0];++p) {
        Fixture f;init(&f);f.paging.cr4&=~SKR_X64_CR4_OSFXSR;SkrX64SystemState s=alu_initial((dst+src+p)&7u);
        uint8_t code[4];size_t n=0;if(prefixes[p])code[n++]=(uint8_t)prefixes[p];
        code[n++]=0x0f;code[n++]=operations[o];code[n++]=(uint8_t)(0xc0|(dst<<3)|src);
        success(&f,&s,code,n,operations[o],dst,get64(s.x87.physical_registers[src]),mode);
    }
}
static void memory_forms(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned form=0;form<5;++form) {
        Fixture f;init(&f);SkrX64SystemState s=alu_initial(form);uint8_t code[10];size_t n=0;
        uint64_t address=DATA_VA+PAGE-3,offset=address;
        if(form==3||form==4){code[n++]=(uint8_t)(form==3?0x64:0x65);if(form==3)s.segment_bases.fs=0x1000;else s.segment_bases.gs=0x1000;offset-=0x1000;}
        code[n++]=(uint8_t)(form==1?0x4f:0x4c);code[n++]=0x0f;code[n++]=operations[o];
        if(form==1){s.registers[13]=offset-0x60;s.registers[12]=16;code[n++]=0x5c;code[n++]=0xa5;code[n++]=0x20;}
        else if(form==2){code[n++]=0x1d;uint32_t d=(uint32_t)(offset-(s.rip+n+4));for(unsigned i=0;i<4;++i)code[n++]=(uint8_t)(d>>(8*i));}
        else{s.registers[2]=offset;code[n++]=0x1a;}
        success(&f,&s,code,n,operations[o],3,get64(f.data+PAGE-3),mode);
        assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A && (leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D))==PTE_A);
    }
    /* A read through a page-table alias sees the staged A-bit overlay. */
    for(unsigned o=0;o<sizeof operations;++o){Fixture f;init(&f);SkrX64SystemState s=alu_initial(5);
        uint64_t p=(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U;pte(&f,DATA_VA,p);s.registers[2]=DATA_VA+table_offset(3,DATA_VA)-3*PAGE;
        uint8_t code[]={0x0f,operations[o],0x02};success(&f,&s,code,3,operations[o],0,p|PTE_A,mode);}
}
static void fault_forms(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned fault=0;fault<5;++fault){
        Fixture f;init(&f);SkrX64SystemState s=alu_initial(6);s.registers[2]=DATA_VA+PAGE-memory_bytes(operations[o])/2;
        if(fault==0)pte(&f,DATA_VA+PAGE,0);
        if(fault==1)pte(&f,DATA_VA+PAGE,leaf(&f,DATA_VA+PAGE)&~PTE_U);
        if(fault==2)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==3)pte(&f,DATA_VA+PAGE,UINT64_C(0x660000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==4)s.registers[2]=UINT64_C(0x800000000000);
        const SkrX64SystemState before=s;uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);
        uint8_t code[]={0x0f,operations[o],0x02};SkrX64RunResult r;
        /* Noncanonical operands are architectural #GP; backing/MMIO refusals remain memory faults. */
        const SkrX64RunStatus expected=fault<2||fault==4?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_MEMORY_FAULT;
        assert(run(&f,&s,code,3,0,mode,&r)==expected);
        assert(!r.instructions&&s.rip==before.rip);state_unchanged(&s,&before);
        if(fault<2)assert(r.mmu.page_fault_error==(SKR_X64_MMU_PF_USER|
                                            (fault?SKR_X64_MMU_PF_PRESENT:0)));
        if(fault==4)assert(r.interrupt_vector==13&&!r.exception_entries&&s.cr2==before.cr2);
        assert(!memcmp(old,f.data,sizeof old)&&!f.mmio_calls&&!r.mmio_accesses);
        assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)) && !(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));++guest_cases;
    }
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned bit=0;bit<3;++bit){
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=alu_initial(7);s.registers[2]=DATA_VA;
        if(bit==0)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(bit==1)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(bit==2)s.x87.status|=0x81;
        const unsigned vector=bit==0?6:bit==1?7:16;const uint64_t handler=CODE_VA+HANDLER_OFFSET;unsigned off=0x500;
        put64(f.meta+off+vector*16,(handler&0xffff)|((uint64_t)KERNEL_CS<<16)|(UINT64_C(0x8e)<<40)|((handler&UINT64_C(0xffff0000))<<32));
        put64(f.meta+off+vector*16+8,handler>>32);pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        uint8_t code[]={0x0f,operations[o],0x02};memcpy(f.code+(s.rip-CODE_VA),code,3);
        const SkrX64SystemState before=s;SkrX64SystemConfig c=config(&f,1);c.idt.idtr_base=META_VA+off;c.idt.limit=17*16-1;SkrX64RunResult r;
        assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1&&r.instructions==1&&r.interrupt_vector==vector);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!r.memory_width&&!r.mmio_accesses&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++guest_cases;
    }
}
static void operand_spans(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned available=0;available<=8;++available)
    for(unsigned mmio=0;mmio<2;++mmio) {
        Fixture f;init(&f);SkrX64SystemState s=alu_initial(3);s.registers[2]=DATA_VA+PAGE-available;
        pte(&f,DATA_VA+PAGE,mmio?MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX:0);
        const uint8_t code[]={0x0f,operations[o],0x02};
        if(available>=memory_bytes(operations[o])) {
            success(&f,&s,code,3,operations[o],0,get64(f.data+PAGE-available),mode);
            assert((leaf(&f,DATA_VA)&(PTE_A|PTE_D))==PTE_A);
        } else {
            const SkrX64SystemState before=s;SkrX64RunResult result;
            assert(run(&f,&s,code,3,0,mode,&result)==
                   (mmio?SKR_X64_RUN_MEMORY_FAULT:SKR_X64_RUN_INTERRUPT_FAULT));
            assert(!result.instructions&&s.rip==before.rip);state_unchanged(&s,&before);
            if(!mmio)assert(result.mmu.page_fault_error==SKR_X64_MMU_PF_USER&&s.cr2==DATA_VA+PAGE);
            assert(!(leaf(&f,DATA_VA)&(PTE_A|PTE_D))&&!f.mmio_calls&&!result.mmio_accesses);
            ++guest_cases;
        }
        assert(!(leaf(&f,DATA_VA+PAGE)&(PTE_A|PTE_D)));
    }
}
static void boundaries(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof operations;++o){
        const uint8_t prefixes[]={0xf0,0x67,0xf2,0xf3};
        for(unsigned p=0;p<sizeof prefixes;++p){Fixture f;init(&f);SkrX64SystemState s=alu_initial(2),before=s;
            uint8_t code[]={prefixes[p],0x0f,operations[o],prefixes[p]==0x67?0xc2:0x02};SkrX64RunResult r;
            assert(run(&f,&s,code,4,0,mode,&r)==(prefixes[p]==0xf0?SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_UNSUPPORTED_GUEST));
            if(prefixes[p]==0xf0)assert(r.interrupt_vector==6);
            assert(!r.instructions&&s.rip==before.rip);state_unchanged(&s,&before);
            assert(!r.mmio_accesses&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++guest_cases;}
        const uint8_t xmm[]={0x66,0x0f,operations[o],0xc1};
        SkrX64SystemOpcode xo=skr_x64_decode_system(xmm,sizeof xmm,WITNESS_PC).opcode;
        assert(xo!=SKR_X64_SYSTEM_MMX_ALU_REGISTER && xo!=SKR_X64_SYSTEM_MMX_ALU_MEMORY);
        const uint8_t longcode[]={0x4f,0x0f,operations[o],0x84,0xa5,0,0,0,0};
        for(size_t n=1;n<sizeof longcode;++n)assert(skr_x64_decode_system(longcode,n,WITNESS_PC).incomplete);
        for(unsigned nx=0;nx<2;++nx){Fixture f;init(&f);SkrX64SystemState s=alu_initial(2);s.rip=CODE_VA+PAGE-2;
            pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);const SkrX64SystemState before=s;SkrX64RunResult r;
            uint8_t code[]={0x0f,operations[o],0xc1};assert(run(&f,&s,code,3,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!r.instructions&&s.rip==before.rip);state_unchanged(&s,&before);++guest_cases;}
    }
    Fixture f;init(&f);assert(!(skr_x64_cpuid(&f.paging,1,0).edx&(1u<<23)));
}
static void guest_matrix(SkrX64RunMode mode){unsigned long start=guest_cases;register_forms(mode);memory_forms(mode);fault_forms(mode);operand_spans(mode);boundaries(mode);
    printf("MMX compare/pack/unpack guest %s PASS cases=%lu; CPUID unchanged\n",mode==SKR_X64_RUN_NATIVE?"native":"reference",guest_cases-start);}
int main(void){
#if defined(__x86_64__)
    native_boundaries();
#endif
    arithmetic_corpus();guest_matrix(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)guest_matrix(SKR_X64_RUN_NATIVE);
    return 0;}
#else
int main(void){for(unsigned i=0;i<sizeof operations;++i)for(unsigned memory=0;memory<2;++memory){uint8_t code[]={0x0f,operations[i],memory?0x02:0xc1};assert(skr_x64_decode_system(code,3,0).opcode==SKR_X64_SYSTEM_NONE);}
    SkrX64MmuConfig p={.physical_address_bits=48};assert(!(skr_x64_cpuid(&p,1,0).edx&(1u<<23)));puts("MMX compare/pack/unpack diagnostic default-disabled PASS");return 0;}
#endif
