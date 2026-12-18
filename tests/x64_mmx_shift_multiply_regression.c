/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "../source/x64_mmx_alu.h"

static const uint8_t operations[]={0xd1,0xd2,0xd3,0xe1,0xe2,0xf1,0xf2,0xf3,0xd5,0xe5,0xf5};
static const uint8_t shifts[]={0xd1,0xd2,0xd3,0xe1,0xe2,0xf1,0xf2,0xf3};
static unsigned immediate_opcode(unsigned op) { return 0x70u+(op&3u); }
static unsigned immediate_group(unsigned op) { return op<0xe0?2:op<0xf0?4:6; }
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "../source/linux_direct_sha256.h"
static unsigned long cases,native_cases,native_immediate_cases,guest_cases;
static unsigned memory_bytes(unsigned op) { (void)op; return 8; }
static int multiply_op(unsigned op) { return (op&15u)==5u; }
static uint64_t expected(unsigned op,uint64_t left,uint64_t right) {
    uint64_t out=0;
    if(multiply_op(op)) {
        int64_t products[4];
        for(unsigned i=0;i<4;++i) {
            int64_t a=(left>>(i*16))&65535u,b=(right>>(i*16))&65535u;
            if(a>32767)a-=65536;
            if(b>32767)b-=65536;
            products[i]=a*b;
        }
        if(op==0xf5) {
            out=(uint32_t)(products[0]+products[1]);
            out|=(uint64_t)(uint32_t)(products[2]+products[3])<<32;
        } else for(unsigned i=0;i<4;++i) {
            const uint32_t bits=(uint32_t)products[i];
            out|=(uint64_t)((op==0xd5?bits:bits>>16)&65535u)<<(16*i);
        }
        return out;
    }
    const unsigned width=(op&3u)==1?16:(op&3u)==2?32:64;
    const unsigned count=right>=width?width:(unsigned)right;
    /* Independent bit routing: no signed C shifts and no lane-mask formula
     * shared with the production helper. */
    for(unsigned bit=0;bit<64;++bit) {
        unsigned source=64;
        if(op>=0xf1) { if(bit%width>=count)source=bit-count; }
        else if(bit%width+count<width)source=bit+count;
        else if(op==0xe1||op==0xe2)source=(bit/width+1)*width-1;
        if(source<64 && ((left>>source)&1u))out|=UINT64_C(1)<<bit;
    }
    return out;
}
#if defined(__x86_64__)
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ucontext.h>
#define HW_SETUP "pushfq; popq %[before]; fxsave64 %[saved]; movq %[left],%%mm0; "
#define HW_FINISH "movq %%mm0,%[out]; fxsave64 %[image]; fxrstor64 %[saved]; pushfq; popq %[after]"
#define HW_OUTPUT [before]"=&r"(before),[after]"=r"(after),[saved]"=&m"(saved),[image]"=m"(image),[out]"=m"(out)
#define HW(OP,INSN) case OP: __asm__ volatile(HW_SETUP "movq %[right],%%mm1; " INSN " %%mm1,%%mm0; " HW_FINISH \
    : HW_OUTPUT :[left]"m"(left),[right]"m"(right):"mm0","mm1","memory"); break
static uint64_t hardware(unsigned op,uint64_t left,uint64_t right) {
    _Alignas(16) uint8_t saved[512],image[512];uint64_t out=0,before,after;
    switch(op) {
    HW(0xd1,"psrlw");HW(0xd2,"psrld");HW(0xd3,"psrlq");HW(0xe1,"psraw");HW(0xe2,"psrad");
    HW(0xf1,"psllw");HW(0xf2,"pslld");HW(0xf3,"psllq");
    HW(0xd5,"pmullw");HW(0xe5,"pmulhw");HW(0xf5,"pmaddwd");
    default:assert(0);return 0;
    }
    assert(before==after && image[4]==0xff && !(image[3]&0x38));
    assert(image[40]==0xff && image[41]==0xff);
    ++native_cases;return out;
}
#undef HW
#define HW_IMM(N,INSN) case N: __asm__ volatile(HW_SETUP INSN " $" #N ",%%mm0; " HW_FINISH \
    : HW_OUTPUT :[left]"m"(left):"mm0","memory");break
static uint64_t hardware_immediate(unsigned op,uint64_t left,unsigned count) {
    _Alignas(16) uint8_t saved[512],image[512];uint64_t out=0,before=0,after=0;
    assert(count<256);
    switch(op) {
    case 0xd1: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psrlw");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xd2: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psrld");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xd3: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psrlq");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xe1: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psraw");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xe2: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psrad");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xf1: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psllw");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xf2: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"pslld");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    case 0xf3: switch(count) {
#define MMX_IMMEDIATE(N) HW_IMM(N,"psllq");
#include "fixtures/mmx_imm8_cases.h"
#undef MMX_IMMEDIATE
    } break;
    default:assert(0);return 0;
    }
    assert(before==after && image[4]==0xff && !(image[3]&0x38));
    assert(image[40]==0xff && image[41]==0xff);
    ++native_cases;++native_immediate_cases;return out;
}
#define HW_REX(R,INSN) case R: __asm__ volatile(HW_SETUP ".byte " #R "; " INSN " $1,%%mm0; " HW_FINISH \
    : HW_OUTPUT :[left]"m"(left):"mm0","memory");break
static void native_immediate_rex(void) {
    unsigned probes=0;
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned rex=0x40;rex<=0x4f;++rex) {
        _Alignas(16) uint8_t saved[512],image[512];uint64_t out=0,before=0,after=0;
        const uint64_t left=UINT64_C(0x8001ffff7fff1234);
        switch(shifts[o]) {
        case 0xd1: switch(rex) {
        HW_REX(0x40,"psrlw");HW_REX(0x41,"psrlw");HW_REX(0x42,"psrlw");HW_REX(0x43,"psrlw");
        HW_REX(0x44,"psrlw");HW_REX(0x45,"psrlw");HW_REX(0x46,"psrlw");HW_REX(0x47,"psrlw");
        HW_REX(0x48,"psrlw");HW_REX(0x49,"psrlw");HW_REX(0x4a,"psrlw");HW_REX(0x4b,"psrlw");
        HW_REX(0x4c,"psrlw");HW_REX(0x4d,"psrlw");HW_REX(0x4e,"psrlw");HW_REX(0x4f,"psrlw");
        } break;
        case 0xd2: switch(rex) {
        HW_REX(0x40,"psrld");HW_REX(0x41,"psrld");HW_REX(0x42,"psrld");HW_REX(0x43,"psrld");
        HW_REX(0x44,"psrld");HW_REX(0x45,"psrld");HW_REX(0x46,"psrld");HW_REX(0x47,"psrld");
        HW_REX(0x48,"psrld");HW_REX(0x49,"psrld");HW_REX(0x4a,"psrld");HW_REX(0x4b,"psrld");
        HW_REX(0x4c,"psrld");HW_REX(0x4d,"psrld");HW_REX(0x4e,"psrld");HW_REX(0x4f,"psrld");
        } break;
        case 0xd3: switch(rex) {
        HW_REX(0x40,"psrlq");HW_REX(0x41,"psrlq");HW_REX(0x42,"psrlq");HW_REX(0x43,"psrlq");
        HW_REX(0x44,"psrlq");HW_REX(0x45,"psrlq");HW_REX(0x46,"psrlq");HW_REX(0x47,"psrlq");
        HW_REX(0x48,"psrlq");HW_REX(0x49,"psrlq");HW_REX(0x4a,"psrlq");HW_REX(0x4b,"psrlq");
        HW_REX(0x4c,"psrlq");HW_REX(0x4d,"psrlq");HW_REX(0x4e,"psrlq");HW_REX(0x4f,"psrlq");
        } break;
        case 0xe1: switch(rex) {
        HW_REX(0x40,"psraw");HW_REX(0x41,"psraw");HW_REX(0x42,"psraw");HW_REX(0x43,"psraw");
        HW_REX(0x44,"psraw");HW_REX(0x45,"psraw");HW_REX(0x46,"psraw");HW_REX(0x47,"psraw");
        HW_REX(0x48,"psraw");HW_REX(0x49,"psraw");HW_REX(0x4a,"psraw");HW_REX(0x4b,"psraw");
        HW_REX(0x4c,"psraw");HW_REX(0x4d,"psraw");HW_REX(0x4e,"psraw");HW_REX(0x4f,"psraw");
        } break;
        case 0xe2: switch(rex) {
        HW_REX(0x40,"psrad");HW_REX(0x41,"psrad");HW_REX(0x42,"psrad");HW_REX(0x43,"psrad");
        HW_REX(0x44,"psrad");HW_REX(0x45,"psrad");HW_REX(0x46,"psrad");HW_REX(0x47,"psrad");
        HW_REX(0x48,"psrad");HW_REX(0x49,"psrad");HW_REX(0x4a,"psrad");HW_REX(0x4b,"psrad");
        HW_REX(0x4c,"psrad");HW_REX(0x4d,"psrad");HW_REX(0x4e,"psrad");HW_REX(0x4f,"psrad");
        } break;
        case 0xf1: switch(rex) {
        HW_REX(0x40,"psllw");HW_REX(0x41,"psllw");HW_REX(0x42,"psllw");HW_REX(0x43,"psllw");
        HW_REX(0x44,"psllw");HW_REX(0x45,"psllw");HW_REX(0x46,"psllw");HW_REX(0x47,"psllw");
        HW_REX(0x48,"psllw");HW_REX(0x49,"psllw");HW_REX(0x4a,"psllw");HW_REX(0x4b,"psllw");
        HW_REX(0x4c,"psllw");HW_REX(0x4d,"psllw");HW_REX(0x4e,"psllw");HW_REX(0x4f,"psllw");
        } break;
        case 0xf2: switch(rex) {
        HW_REX(0x40,"pslld");HW_REX(0x41,"pslld");HW_REX(0x42,"pslld");HW_REX(0x43,"pslld");
        HW_REX(0x44,"pslld");HW_REX(0x45,"pslld");HW_REX(0x46,"pslld");HW_REX(0x47,"pslld");
        HW_REX(0x48,"pslld");HW_REX(0x49,"pslld");HW_REX(0x4a,"pslld");HW_REX(0x4b,"pslld");
        HW_REX(0x4c,"pslld");HW_REX(0x4d,"pslld");HW_REX(0x4e,"pslld");HW_REX(0x4f,"pslld");
        } break;
        case 0xf3: switch(rex) {
        HW_REX(0x40,"psllq");HW_REX(0x41,"psllq");HW_REX(0x42,"psllq");HW_REX(0x43,"psllq");
        HW_REX(0x44,"psllq");HW_REX(0x45,"psllq");HW_REX(0x46,"psllq");HW_REX(0x47,"psllq");
        HW_REX(0x48,"psllq");HW_REX(0x49,"psllq");HW_REX(0x4a,"psllq");HW_REX(0x4b,"psllq");
        HW_REX(0x4c,"psllq");HW_REX(0x4d,"psllq");HW_REX(0x4e,"psllq");HW_REX(0x4f,"psllq");
        } break;
        default:assert(0);break;
        }
        assert(out==expected(shifts[o],left,1));
        assert(before==after && image[4]==0xff && !(image[3]&0x38));
        assert(image[40]==0xff && image[41]==0xff);++probes;
    }
    assert(probes==128);puts("MMX native immediate REX PASS: 128 probes");
}
#undef HW_REX
#undef HW_IMM
#undef HW_SETUP
#undef HW_FINISH
#undef HW_OUTPUT
#define MEM_HW(OP,INSN) case OP: __asm__ volatile("movq %[left],%%mm0; " INSN " (%[right]),%%mm0; movq %%mm0,%[out]" \
    :[out]"=m"(out):[left]"m"(left),[right]"r"(right):"mm0","memory"); break
static uint64_t hardware_memory(unsigned op,const uint8_t *right) {
    const uint64_t left=UINT64_C(0x8877665544332211);uint64_t out;
    switch(op) {
    MEM_HW(0xd1,"psrlw");MEM_HW(0xd2,"psrld");MEM_HW(0xd3,"psrlq");MEM_HW(0xe1,"psraw");MEM_HW(0xe2,"psrad");
    MEM_HW(0xf1,"psllw");MEM_HW(0xf2,"pslld");MEM_HW(0xf3,"psllq");
    MEM_HW(0xd5,"pmullw");MEM_HW(0xe5,"pmulhw");MEM_HW(0xf5,"pmaddwd");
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
    for(volatile unsigned pattern=0;pattern<3;++pattern) {
        memset(p,pattern==0?0:pattern==1?0x55:0xff,page);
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
                            pattern==0?0:pattern==1?UINT64_C(0x5555555555555555):UINT64_MAX));
        }
    }
    }
    assert(!mprotect(p,page,PROT_NONE));assert(!mprotect(p+page,page,PROT_READ|PROT_WRITE));
    memset(p+page,0,page);
    for(volatile unsigned i=0;i<sizeof operations;++i) {
        native_trap=0;
        if(!sigsetjmp(native_jump,1))(void)hardware_memory(operations[i],p+page-4);
        __asm__ volatile("fxrstor64 %0"::"m"(saved):"memory",
            "xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","xmm6","xmm7",
            "xmm8","xmm9","xmm10","xmm11","xmm12","xmm13","xmm14","xmm15");
        assert(native_trap==14);
    }
    assert(!sigaction(SIGSEGV,&old,NULL));assert(!munmap(p,2*page));
    puts("MMX native memory footprint PASS: 308 probes (297 tail, 11 head); full m64 including zero count");
}

#endif
static void check_value(Sha256 *hash,unsigned op,uint64_t left,uint64_t right,unsigned immediate) {
    uint64_t got=0,wanted=expected(op,left,right);assert(skr_x64_mmx_alu(op,left,right,&got));
    if(got!=wanted){fprintf(stderr,"MMX shift/multiply mismatch op=%02x imm=%u left=%016"PRIx64" right=%016"PRIx64" got=%016"PRIx64" want=%016"PRIx64"\n",op,immediate,left,right,got,wanted);assert(0);}
#if defined(__x86_64__)
    assert((immediate?hardware_immediate(op,left,(unsigned)right):hardware(op,left,right))==wanted);
#endif
    uint8_t record[26];record[0]=(uint8_t)op;record[1]=(uint8_t)immediate;
    put64(record+2,left);put64(record+10,right);put64(record+18,got);sha256_update(hash,record,sizeof record);++cases;
}
static void arithmetic_corpus(void) {
    uint32_t empty[8];sha256(NULL,0,empty);
    assert(empty[0]==0xe3b0c442 && empty[7]==0x7852b855);
    Sha256 hash;sha256_init(&hash);
    const uint64_t edges[]={0,1,UINT64_MAX,0x7fff7fff7fff7fff,0x8000800080008000,
        0x7fffffff7fffffff,0x8000000080000000,0x7fffffffffffffff,0x8000000000000000,
        0xffff0000ffff0000,0x0001ffff0000ffff,0x0000000100000001,
        0x00007fff00008000,0xffff8000ffff7fff,0xaaaaaaaaaaaaaaaa,0x5555555555555555};
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned count=0;count<256;++count) {
        for(unsigned bit=0;bit<64;++bit)for(unsigned immediate=0;immediate<2;++immediate)
            check_value(&hash,shifts[o],UINT64_C(1)<<bit,count,immediate);
        for(unsigned i=0;i<sizeof edges/sizeof edges[0];++i)for(unsigned immediate=0;immediate<2;++immediate)
            check_value(&hash,shifts[o],edges[i],count,immediate);
    }
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned bit=0;bit<64;++bit)
    for(unsigned i=0;i<sizeof edges/sizeof edges[0];++i)
        check_value(&hash,shifts[o],edges[i],UINT64_C(1)<<bit,0);
    const uint8_t words[]={0xd1,0xe1,0xf1};
    const uint64_t counts[]={0,1,7,8,15,16,17,255,UINT64_C(1)<<16,UINT64_C(1)<<32,UINT64_C(1)<<63,UINT64_MAX};
    for(unsigned o=0;o<sizeof words;++o)for(unsigned base=0;base<65536;base+=4) {
        uint64_t value=0;for(unsigned i=0;i<4;++i)value|=(uint64_t)(base+i)<<(i*16);
        for(unsigned c=0;c<sizeof counts/sizeof counts[0];++c) {
            check_value(&hash,words[o],value,counts[c],0);
            if(counts[c]<256)check_value(&hash,words[o],value,counts[c],1);
        }
    }
    const uint16_t partners[]={0,1,2,0x7f,0x80,0x7ffe,0x7fff,0x8000,0x8001,0xfffe,0xffff,0x5555};
    const uint8_t multiply[]={0xd5,0xe5,0xf5};
    for(unsigned o=0;o<sizeof multiply;++o)for(unsigned base=0;base<65536;base+=4)
    for(unsigned b=0;b<sizeof partners/sizeof partners[0];++b) {
        uint64_t left=0,right=0;for(unsigned i=0;i<4;++i) {
            left|=(uint64_t)(base+i)<<(i*16);
            right|=(uint64_t)partners[(b+i)%(sizeof partners/sizeof partners[0])]<<(i*16);
        }
        check_value(&hash,multiply[o],left,right,0);
    }
    for(unsigned o=0;o<sizeof multiply;++o)for(unsigned a=0;a<sizeof edges/sizeof edges[0];++a)
    for(unsigned b=0;b<sizeof edges/sizeof edges[0];++b)check_value(&hash,multiply[o],edges[a],edges[b],0);
    uint64_t seed=UINT64_C(0xb5e497f026aa38d1);
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned i=0;i<256;++i) {
        seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;const uint64_t left=seed;
        seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;
        check_value(&hash,operations[o],left,multiply_op(operations[o])||i%4==0?seed:seed&127u,0);
    }
    assert(expected(0xf5,UINT64_C(0x8000800080008000),UINT64_C(0x8000800080008000))==UINT64_C(0x8000000080000000));
    uint32_t digest[8];sha256_finish(&hash,digest);
    const uint32_t pinned[8]={0xe87570f9,0xa20413dc,0x83383692,0xd58e9d04,
                              0xbcef1dc9,0xf3ec8e71,0xbe2a1b49,0xf6d60b11};
    assert(!memcmp(digest,pinned,sizeof digest));
    printf("MMX shift/multiply arithmetic corpus cases=%lu native=%lu immediate-native=%lu sha256=",cases,native_cases,native_immediate_cases);
    for(unsigned i=0;i<8;++i)printf("%08"PRIx32,digest[i]);
    puts("");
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
        const uint64_t counts[]={0,1,7,15,16,17,31,32,33,63,64,65,255,UINT64_C(1)<<16,UINT64_C(1)<<32,UINT64_C(1)<<63,UINT64_MAX};
        if(!multiply_op(operations[o]) && src!=dst)put64(s.x87.physical_registers[src],counts[p]);
        uint8_t code[4];size_t n=0;if(prefixes[p])code[n++]=(uint8_t)prefixes[p];
        code[n++]=0x0f;code[n++]=operations[o];code[n++]=(uint8_t)(0xc0|(dst<<3)|src);
        success(&f,&s,code,n,operations[o],dst,get64(s.x87.physical_registers[src]),mode);
    }
}
static void memory_forms(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof operations;++o)for(unsigned form=0;form<5;++form) {
        Fixture f;init(&f);SkrX64SystemState s=alu_initial(form);uint8_t code[10];size_t n=0;
        const uint64_t counts[]={0,1,15,32,UINT64_C(1)<<32};
        if(!multiply_op(operations[o]))put64(f.data+PAGE-3,counts[form]);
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
            assert(run(&f,&s,code,4,0,mode,&r)==(prefixes[p]==0xf0?
                   SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_UNSUPPORTED_GUEST));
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
static void immediate_forms(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned dst=0;dst<8;++dst)
    for(unsigned count=0;count<256;++count) {
        Fixture f;init(&f);f.paging.cr4&=~SKR_X64_CR4_OSFXSR;SkrX64SystemState s=alu_initial((count+dst)&7u);
        const uint8_t code[]={0x0f,(uint8_t)immediate_opcode(shifts[o]),
            (uint8_t)(0xc0u|immediate_group(shifts[o])*8u|dst),(uint8_t)count};
        const SkrX64SystemInstruction decoded=skr_x64_decode_system(code,sizeof code,s.rip);
        assert(decoded.opcode==SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE && decoded.register_index==dst && decoded.length==4);
        success(&f,&s,code,sizeof code,shifts[o],dst,count,mode);
    }
    const unsigned counts[]={0,1,15,16,31,32,63,64,65,127,128,255};
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned dst=0;dst<8;++dst)
    for(unsigned rex=0x40;rex<=0x4f;++rex)for(unsigned c=0;c<sizeof counts/sizeof counts[0];++c) {
        Fixture f;init(&f);f.paging.cr4&=~SKR_X64_CR4_OSFXSR;SkrX64SystemState s=alu_initial((c+dst+rex)&7u);
        const uint8_t code[]={(uint8_t)rex,0x0f,(uint8_t)immediate_opcode(shifts[o]),
            (uint8_t)(0xc0u|immediate_group(shifts[o])*8u|dst),(uint8_t)counts[c]};
        success(&f,&s,code,sizeof code,shifts[o],dst,counts[c],mode);
    }
}
static void count_forms(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned c=0;c<320;++c)for(unsigned form=0;form<3;++form) {
        const uint64_t count=c<256?c:UINT64_C(1)<<(c-256);
        Fixture f;init(&f);SkrX64SystemState s=alu_initial(c&7u);
        const uint8_t code[]={0x0f,shifts[o],form==2?0x02:form==1?0xc0:0xc1};
        if(form==0)put64(s.x87.physical_registers[1],count);
        else if(form==1)put64(s.x87.physical_registers[0],count);
        else {s.registers[2]=DATA_VA+3;put64(f.data+3,count);}
        success(&f,&s,code,sizeof code,shifts[o],0,count,mode);
    }
}
static void immediate_boundaries(SkrX64RunMode mode) {
    for(unsigned opcode=0x71;opcode<=0x73;++opcode)for(unsigned modrm=0;modrm<256;++modrm) {
        const unsigned group=(modrm>>3)&7u;
        const int valid=(modrm>>6)==3 && (group==2 || group==6 || (group==4&&opcode!=0x73));
        const uint8_t code[]={0x0f,(uint8_t)opcode,(uint8_t)modrm,0xff};
        const SkrX64SystemInstruction d=skr_x64_decode_system(code,sizeof code,WITNESS_PC);
        assert(d.opcode==(valid?SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE:SKR_X64_SYSTEM_NONE));
    }
    for(unsigned o=0;o<sizeof shifts;++o) {
        const uint8_t code[]={0x4f,0x0f,(uint8_t)immediate_opcode(shifts[o]),
            (uint8_t)(0xc0u|immediate_group(shifts[o])*8u),0xff};
        for(size_t n=1;n<sizeof code;++n)assert(skr_x64_decode_system(code,n,WITNESS_PC).incomplete);
        const uint8_t prefixes[]={0xf0,0x67,0xf2,0xf3,0x64,0x65};
        for(unsigned p=0;p<sizeof prefixes;++p) {
            Fixture f;init(&f);SkrX64SystemState s=alu_initial(2),before=s;SkrX64RunResult r;
            const uint8_t invalid[]={prefixes[p],code[1],code[2],code[3],code[4]};
            assert(run(&f,&s,invalid,sizeof invalid,0,mode,&r)==(prefixes[p]==0xf0?
                   SKR_X64_RUN_INTERRUPT_FAULT:SKR_X64_RUN_UNSUPPORTED_GUEST));
            if(prefixes[p]==0xf0)assert(r.interrupt_vector==6);
            assert(!r.instructions&&s.rip==before.rip);state_unchanged(&s,&before);
            assert(!r.memory_width&&!r.mmio_accesses&&!f.mmio_calls);++guest_cases;
        }
        const uint8_t xmm[]={0x66,code[1],code[2],code[3],code[4]};
        assert(skr_x64_decode_system(xmm,sizeof xmm,WITNESS_PC).opcode!=SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE);
        for(unsigned count=0;count<2;++count) {
            const uint8_t exact[]={code[1],code[2],code[3],(uint8_t)(count?255:0)};
            Fixture f;init(&f);SkrX64SystemState s=alu_initial(4);s.rip=CODE_VA+PAGE-4;
            pte(&f,CODE_VA+PAGE,0);success(&f,&s,exact,sizeof exact,shifts[o],0,exact[3],mode);
        }
        for(unsigned nx=0;nx<2;++nx)for(unsigned controls=0;controls<8;++controls) {
            Fixture f;init(&f);SkrX64SystemState s=alu_initial(2);s.rip=CODE_VA+PAGE-3;
            if(controls&1u)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
            if(controls&2u)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
            if(controls&4u)s.x87.status|=0x81;
            pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);
            const SkrX64SystemState before=s;SkrX64RunResult r;
            assert(run(&f,&s,code+1,4,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);
            assert(!r.instructions&&s.rip==before.rip);state_unchanged(&s,&before);
            assert(s.cr2==CODE_VA+PAGE && r.mmu.page_fault_error==
                   (SKR_X64_MMU_PF_USER|SKR_X64_MMU_PF_INSTRUCTION|(nx?SKR_X64_MMU_PF_PRESENT:0)));
            ++guest_cases;
        }
    }
}
static void immediate_control_faults(SkrX64RunMode mode) {
    for(unsigned o=0;o<sizeof shifts;++o)for(unsigned controls=1;controls<8;++controls)
    for(unsigned count=0;count<2;++count) {
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=alu_initial(7);
        if(controls&1u)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(controls&2u)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(controls&4u)s.x87.status|=0x81;
        const unsigned vector=controls&1u?6:controls&2u?7:16;
        const uint64_t handler=CODE_VA+HANDLER_OFFSET;const unsigned off=0x500;
        put64(f.meta+off+vector*16,(handler&0xffff)|((uint64_t)KERNEL_CS<<16)|(UINT64_C(0x8e)<<40)|((handler&UINT64_C(0xffff0000))<<32));
        put64(f.meta+off+vector*16+8,handler>>32);
        const uint8_t code[]={0x0f,(uint8_t)immediate_opcode(shifts[o]),
            (uint8_t)(0xc0u|immediate_group(shifts[o])*8u),(uint8_t)(count?255:0)};
        memcpy(f.code+(s.rip-CODE_VA),code,sizeof code);const SkrX64SystemState before=s;
        SkrX64SystemConfig c=config(&f,1);c.idt.idtr_base=META_VA+off;c.idt.limit=17*16-1;SkrX64RunResult r;
        assert(skr_x64_run_system(&f.machine,&f.paging,&c,CODE_VA,sizeof f.code,&s,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.exception_entries==1&&r.instructions==1&&r.interrupt_vector==vector);
        assert(!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        assert(!r.memory_width&&!r.mmio_accesses&&!f.mmio_calls);++guest_cases;
    }
}
static void guest_matrix(SkrX64RunMode mode){unsigned long start=guest_cases;register_forms(mode);memory_forms(mode);fault_forms(mode);operand_spans(mode);boundaries(mode);
    immediate_forms(mode);count_forms(mode);immediate_boundaries(mode);immediate_control_faults(mode);
    printf("MMX shift/multiply guest %s PASS cases=%lu; CPUID unchanged\n",mode==SKR_X64_RUN_NATIVE?"native":"reference",guest_cases-start);}
int main(void){
#if defined(__x86_64__)
    native_boundaries();native_immediate_rex();
#endif
    arithmetic_corpus();guest_matrix(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)guest_matrix(SKR_X64_RUN_NATIVE);
    return 0;}
#else
int main(void){for(unsigned i=0;i<sizeof operations;++i)for(unsigned memory=0;memory<2;++memory){uint8_t code[]={0x0f,operations[i],memory?0x02:0xc1};assert(skr_x64_decode_system(code,3,0).opcode==SKR_X64_SYSTEM_NONE);}
    for(unsigned i=0;i<sizeof shifts;++i){const uint8_t code[]={0x0f,(uint8_t)immediate_opcode(shifts[i]),(uint8_t)(0xc0u|immediate_group(shifts[i])*8u),0xff};assert(skr_x64_decode_system(code,4,0).opcode==SKR_X64_SYSTEM_NONE);}
    SkrX64MmuConfig p={.physical_address_bits=48};assert(!(skr_x64_cpuid(&p,1,0).edx&(1u<<23)));puts("MMX shift/multiply diagnostic default-disabled PASS");return 0;}
#endif
