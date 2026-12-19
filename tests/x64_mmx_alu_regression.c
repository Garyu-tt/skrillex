/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main related_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include "../source/x64_mmx_alu.h"

static const uint8_t operations[]={0xfc,0xfd,0xfe,0xf8,0xf9,0xfa,
    0xec,0xed,0xe8,0xe9,0xdc,0xdd,0xd8,0xd9,0xdb,0xdf,0xeb,0xef};

#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#include "../source/linux_direct_sha256.h"
static unsigned long cases, native_cases, guest_cases;
static uint64_t expected(unsigned op,uint64_t left,uint64_t right) {
    if(op==0xdb)return left&right;
    if(op==0xdf)return ~left&right;
    if(op==0xeb)return left|right;
    if(op==0xef)return left^right;
    unsigned bytes=(op==0xfd||op==0xf9||op==0xed||op==0xe9||op==0xdd||op==0xd9)?2:
                   (op==0xfe||op==0xfa)?4:1;
    uint64_t out=0,mask=bytes==4?UINT32_MAX:bytes==2?UINT16_MAX:UINT8_MAX;
    int sub=op==0xf8||op==0xf9||op==0xfa||op==0xe8||op==0xe9||op==0xd8||op==0xd9;
    for(unsigned i=0;i<8;i+=bytes) {
        int64_t a=(int64_t)((left>>(8*i))&mask),b=(int64_t)((right>>(8*i))&mask);
        int signed_sat=op==0xec||op==0xed||op==0xe8||op==0xe9;
        int unsigned_sat=op==0xdc||op==0xdd||op==0xd8||op==0xd9;
        if(signed_sat) {if(a>(int64_t)(mask/2))a-=(int64_t)mask+1;if(b>(int64_t)(mask/2))b-=(int64_t)mask+1;}
        int64_t v=sub?a-b:a+b;
        if(signed_sat){if(v<-(int64_t)(mask/2)-1)v=-(int64_t)(mask/2)-1;if(v>(int64_t)(mask/2))v=(int64_t)(mask/2);}
        if(unsigned_sat){if(v<0)v=0;if(v>(int64_t)mask)v=(int64_t)mask;}
        out|=((uint64_t)v&mask)<<(8*i);
    }
    return out;
}
#if defined(__x86_64__)
#define HW(OP,INSN) case OP: __asm__ volatile( \
    "pushfq; popq %[before]; fxsave64 %[saved]; movq %[left],%%mm0; movq %[right],%%mm1; " \
    INSN " %%mm1,%%mm0; movq %%mm0,%[out]; fxsave64 %[image]; fxrstor64 %[saved]; pushfq; popq %[after]" \
    : [before]"=&r"(before),[after]"=r"(after),[saved]"=m"(saved),[image]"=m"(image),[out]"=m"(out) \
    : [left]"m"(left),[right]"m"(right) : "mm0","mm1","memory"); break
static uint64_t hardware(unsigned op,uint64_t left,uint64_t right) {
    _Alignas(16) uint8_t saved[512],image[512];uint64_t out=0,before,after;
    switch(op) {
    HW(0xfc,"paddb");HW(0xfd,"paddw");HW(0xfe,"paddd");
    HW(0xf8,"psubb");HW(0xf9,"psubw");HW(0xfa,"psubd");
    HW(0xec,"paddsb");HW(0xed,"paddsw");HW(0xe8,"psubsb");HW(0xe9,"psubsw");
    HW(0xdc,"paddusb");HW(0xdd,"paddusw");HW(0xd8,"psubusb");HW(0xd9,"psubusw");
    HW(0xdb,"pand");HW(0xdf,"pandn");HW(0xeb,"por");HW(0xef,"pxor");
    default:assert(0);return 0;
    }
    assert(before==after && image[4]==0xff && !(image[3]&0x38));
    assert(image[40]==0xff && image[41]==0xff);
    ++native_cases;return out;
}
#undef HW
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
    const uint8_t byte_ops[]={0xfc,0xf8,0xec,0xe8,0xdc,0xd8,0xdb,0xdf,0xeb,0xef};
    for(unsigned o=0;o<sizeof byte_ops;++o)for(unsigned a=0;a<256;++a)for(unsigned b=0;b<256;b+=8) {
        uint64_t left=0,right=0;for(unsigned i=0;i<8;++i){left|=(uint64_t)a<<(8*i);right|=(uint64_t)(b+i)<<(8*i);}
        check_value(&hash,byte_ops[o],left,right);
    }
    const uint64_t edges[]={0,1,UINT64_MAX,0x7f7f7f7f7f7f7f7f,0x8080808080808080,
        0x7fff7fff7fff7fff,0x8000800080008000,0x0001ffff0000ffff,0xffff0000ffff0000,
        0x7fffffff7fffffff,0x8000000080000000,0x0000000100000001};
    uint64_t seed=UINT64_C(0xb5e497f026aa38d1);
    for(unsigned o=0;o<sizeof operations;++o) {
        for(unsigned a=0;a<sizeof edges/sizeof edges[0];++a)for(unsigned b=0;b<sizeof edges/sizeof edges[0];++b)
            check_value(&hash,operations[o],edges[a],edges[b]);
        for(unsigned i=0;i<256;++i){seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;uint64_t a=seed;
            seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;check_value(&hash,operations[o],a,seed);}
    }
    uint32_t digest[8];sha256_finish(&hash,digest);
    const uint32_t native_digest[8]={0x6a4c7496,0xa5e4a285,0x3d36ec25,0xa6197101,
                                    0x39e3ad4c,0xc2068c4f,0xdc1042dd,0x0c4bc524};
    assert(!memcmp(digest,native_digest,sizeof digest));
    printf("MMX ALU arithmetic corpus cases=%lu native=%lu sha256=",cases,native_cases);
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
        Fixture f;init(&f);SkrX64SystemState s=alu_initial(6);s.registers[2]=DATA_VA+PAGE-4;
        if(fault==0)pte(&f,DATA_VA+PAGE,0);
        if(fault==1)pte(&f,DATA_VA+PAGE,leaf(&f,DATA_VA+PAGE)&~PTE_U);
        if(fault==2)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==3)pte(&f,DATA_VA+PAGE,UINT64_C(0x660000000)|PTE_P|PTE_W|PTE_U|PTE_NX);
        if(fault==4)s.registers[2]=UINT64_C(0x800000000000);
        const SkrX64SystemState before=s;uint8_t old[sizeof f.data];memcpy(old,f.data,sizeof old);
        uint8_t code[]={0x0f,operations[o],0x02};SkrX64RunResult r;
        /* Noncanonical MMX addresses now report architectural #GP, even when
         * no handler is installed. Backing/MMIO refusals remain memory faults. */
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
static void guest_matrix(SkrX64RunMode mode){unsigned long start=guest_cases;register_forms(mode);memory_forms(mode);fault_forms(mode);boundaries(mode);
    printf("MMX ALU guest %s PASS cases=%lu; CPUID unchanged\n",mode==SKR_X64_RUN_NATIVE?"native":"reference",guest_cases-start);}
int main(void){arithmetic_corpus();guest_matrix(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)guest_matrix(SKR_X64_RUN_NATIVE);
    return 0;}
#else
int main(void){for(unsigned i=0;i<sizeof operations;++i){uint8_t code[]={0x0f,operations[i],0xc1};assert(skr_x64_decode_system(code,3,0).opcode==SKR_X64_SYSTEM_NONE);}
    SkrX64MmuConfig p={.physical_address_bits=48};assert(!(skr_x64_cpuid(&p,1,0).edx&(1u<<23)));puts("MMX ALU diagnostic default-disabled PASS");return 0;}
#endif
