/* SPDX-License-Identifier: GPL-3.0-or-later */
#define SSE_INTEGER_MAIN related_integer_main
#include "x64_sse_integer_regression.c"
static const uint8_t permute_prefix[]={0x66,0xf2,0xf3,0x66,0x66,0};
static const uint8_t permute_opcode[]={0x70,0x70,0x70,0xc4,0xc5,0xc6};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static size_t permute_encoding(uint8_t *code,unsigned op,unsigned dest,unsigned src,unsigned memory,unsigned wide,unsigned immediate){
    size_t n=0;if(permute_prefix[op])code[n++]=permute_prefix[op];
    code[n++]=(uint8_t)(0x40|(wide?8u:0)|((dest>>3)<<2)|(memory?0:src>>3));
    code[n++]=0x0f;code[n++]=permute_opcode[op];code[n++]=(uint8_t)(((dest&7)<<3)|(memory?1:0xc0|(src&7)));code[n++]=(uint8_t)immediate;return n;
}
static uint64_t permute_reference(unsigned op,unsigned imm,const uint8_t *a,const uint8_t *b,uint8_t *out){
    if(op==5){for(unsigned lane=0;lane<4;++lane)memcpy(out+4*lane,(lane<2?a:b)+4*((imm>>(2*lane))&3u),4);return 0;}
    if(op==4)return read_lane(b+2*(imm&7u),2);
    if(op==3){memcpy(out,a,16);memcpy(out+2*(imm&7u),b,2);return 0;}
    const unsigned bytes=op?2:4,start=op==2?8:0;memcpy(out,b,16);
    for(unsigned i=0;i<4;++i)memcpy(out+start+bytes*i,b+start+bytes*((imm>>(2*i))&3u),bytes);
    return 0;
}
#if defined(__x86_64__) && !defined(_WIN32)
static uint8_t *native_operand;
static void permute_native(unsigned op,unsigned imm,unsigned dest,unsigned src,unsigned memory,unsigned wide,
    const uint8_t *a,const uint8_t *b,const uint8_t *expected,uint64_t scalar){
    _Alignas(16) uint8_t input[512],output[512],saved[512];uint64_t extracted=UINT64_MAX;
    __asm__ volatile("fxsave64 %0":"=m"(input)::"memory");
    for(unsigned i=0;i<256;++i)input[160+i]=(uint8_t)(i*13+3);
    memcpy(input+160+16*dest,a,16);
    if(!memory&&op!=3)memcpy(input+160+16*src,b,16);
    write_lane(input+24,4,0x3f);
    const unsigned width=op==3?2:16;uint8_t *operand=native_operand+native_page-width;memcpy(operand,b,width);
    assert(!mprotect(native_code,native_page,PROT_READ|PROT_WRITE));
    const uint8_t prologue[]={0x41,0x57,0x48,0x0f,0xae,0x02,0x48,0x0f,0xae,0x0f};
    const uint8_t epilogue[]={0x48,0x0f,0xae,0x06,0x48,0x0f,0xae,0x0a,0x41,0x5f,0xc3};
    memcpy(native_code,prologue,sizeof prologue);size_t n=sizeof prologue;
    if(op==3&&!memory){native_code[n++]=(uint8_t)(0x48|(src>>3));native_code[n++]=(uint8_t)(0xb8|(src&7));write_lane(native_code+n,8,read_lane(b,8));n+=8;}
    n+=permute_encoding(native_code+n,op,dest,src,memory,wide,imm);
    if(op==4){native_code[n++]=(uint8_t)(0x49|((dest>>3)<<2));native_code[n++]=0x89;native_code[n++]=(uint8_t)((dest&7)<<3);}
    memcpy(native_code+n,epilogue,sizeof epilogue);assert(!mprotect(native_code,native_page,PROT_READ|PROT_EXEC));
    void (*fn)(void*,void*,void*,void*,void*);_Static_assert(sizeof fn==sizeof native_code,"function pointer width");memcpy(&fn,&native_code,sizeof fn);fn(input,output,saved,operand,&extracted);
    if(op==4){assert(extracted==scalar&&!memcmp(input+160,output+160,256));}
    else{
        if(memcmp(output+160+16*dest,expected,16)){fprintf(stderr,"permute native mismatch op=%u imm=%02x d=%u s=%u m=%u w=%u\n",op,imm,dest,src,memory,wide);abort();}
        for(unsigned r=0;r<16;++r)if(r!=dest)assert(!memcmp(output+160+16*r,input+160+16*r,16));
    }
    assert(read_lane(output+24,4)==0x3f);++native_cases;
}
#endif
static void permute_matrix(SkrX64RunMode mode){
    const unsigned placements[][2]={{0,15},{9,0},{15,9},{9,9}},shuffle_imm[]={0,0x1b,0x4e,0xe4,0xff,0x93,0x55,0xaa};
    for(unsigned op=0;op<5;++op)for(unsigned i=0;i<(op<3?8u:16u);++i)
    for(unsigned placement=0;placement<4;++placement)for(unsigned memory=0;memory<(op==4?1u:2u);++memory)for(unsigned wide=0;wide<2;++wide){
        const unsigned dest=placements[placement][0],src=placements[placement][1],imm=op<3?shuffle_imm[i]:(i&7u)|(i&8u?0xf8u:0);
        uint8_t a[16],b[16],expected[16]={0};integer_operands(i%8,a,b);
        if(op<3&&dest==src&&!memory)memcpy(b,a,16);
        const uint64_t scalar=permute_reference(op,imm,a,b,expected);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)permute_native(op,imm,dest,src,memory,wide,a,b,expected,scalar);
#endif
        if(op==4){uint8_t bytes[8];write_lane(bytes,8,scalar);hash_bytes(bytes,8);}else hash_bytes(expected,16);
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.status=0x8081;s.registers[1]=DATA_VA+PAGE-(op==3?2:16);
        memcpy(s.fx.xmm[dest],a,16);memcpy(f.data+PAGE-(op==3?2:16),b,op==3?2:16);
        if(!memory){if(op==3)s.registers[src]=read_lane(b,8);else memcpy(s.fx.xmm[src],b,16);}
        const SkrX64SystemState before=s;SkrX64SystemState unchanged_state=s;
        uint8_t code[15];const size_t n=permute_encoding(code,op,dest,src,memory,wide,imm);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        if(op==4){assert(s.registers[dest]==scalar&&!memcmp(&s.fx,&before.fx,sizeof s.fx));unchanged_state.registers[dest]=scalar;}
        else{
            assert(!memcmp(s.fx.xmm[dest],expected,16));
            for(unsigned reg=0;reg<16;++reg)if(reg!=dest)assert(!memcmp(s.fx.xmm[reg],before.fx.xmm[reg],16));
        }
        unchanged(&s,&unchanged_state);assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0));++cases;
    }
}
static void permute_addressing(SkrX64RunMode mode){
    for(unsigned op=0;op<6;++op)for(unsigned form=0;form<3;++form){
        if(op==4)continue;
        Fixture f;init(&f);SkrX64SystemState s=initial();uint8_t a[16],b[16],expected[16];integer_operands(3,a,b);memcpy(s.fx.xmm[9],a,16);memcpy(f.data+16,b,16);
        permute_reference(op,0x1b,a,b,expected);uint8_t code[15];size_t n=0;if(permute_prefix[op])code[n++]=permute_prefix[op];
        if(form==1)code[n++]=0x67;
        if(form==2){code[n++]=0x65;s.segment_bases.gs=UINT64_C(0xfffffffffffff000);}
        code[n++]=0x4c;code[n++]=0x0f;code[n++]=permute_opcode[op];
        if(!form){code[n++]=0x0d;write_lane(code+n,4,DATA_VA+16-(s.rip+n+5));n+=4;}
        else{code[n++]=0x09;s.registers[1]=DATA_VA+16-(form==2?s.segment_bases.gs:0);if(form==1)s.registers[1]|=UINT64_C(0x9211000000000000);}
        code[n++]=0x1b;const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.memory_address==DATA_VA+16&&r.memory_width==(op==3?2:16));
        assert(!memcmp(s.fx.xmm[9],expected,16));unchanged(&s,&before);++cases;
    }
    for(unsigned extract=0;extract<2;++extract){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[4]=UINT64_C(0xfedcba9876543210);const SkrX64SystemState before=s;
        uint8_t code[15];const size_t n=permute_encoding(code,extract?4:3,extract?4:9,extract?9:4,0,1,7);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED);
        if(extract)assert(s.registers[4]==read_lane(before.fx.xmm[9]+14,2)&&!memcmp(&s.fx,&before.fx,sizeof s.fx));
        else{assert(s.registers[4]==before.registers[4]&&!memcmp(s.fx.xmm[9],before.fx.xmm[9],14));assert(read_lane(s.fx.xmm[9]+14,2)==0x3210);}
        ++cases;
    }
    Fixture f;init(&f);SkrX64SystemState s=initial();const uint64_t map=(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U;pte(&f,DATA_VA,map);
    s.registers[1]=DATA_VA+table_offset(3,DATA_VA)-3*PAGE;const uint8_t code[]={0x66,0x0f,0xc4,0x01,7};SkrX64RunResult r;
    assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&read_lane(s.fx.xmm[0]+14,2)==(uint16_t)(map|PTE_A));++cases;
}
static void permute_faults(SkrX64RunMode mode){
    for(unsigned op=0;op<6;++op)for(unsigned control=0;control<8;++control){
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+1;s.x87.status=0x8081;pte(&f,DATA_VA,0);
        if(control&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(control&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(control&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        uint8_t code[15]={0xf0};const size_t n=1+permute_encoding(code+1,op,9,0,op!=4,1,0xff);const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,1,mode,&r)==SKR_X64_RUN_HALTED&&r.interrupt_vector==6&&r.exception_entries==1);
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!f.mmio_calls&&!leaf(&f,DATA_VA));++cases;
    }
    for(unsigned problem=0;problem<5;++problem){
        Fixture f;init(&f);SkrX64SystemState s=initial();const unsigned op=problem==0?0:3;s.registers[1]=DATA_VA+(problem==0?1:PAGE-1);
        if(problem==1)pte(&f,DATA_VA+PAGE,0);
        if(problem==2)pte(&f,DATA_VA+PAGE,leaf(&f,DATA_VA+PAGE)&~PTE_U);
        if(problem==3)pte(&f,DATA_VA+PAGE,MMIO_PA|PTE_P|PTE_W|PTE_U);
        if(problem==4)s.registers[1]=UINT64_C(0x800000000000);
        const SkrX64SystemState before=s;uint8_t code[15];const size_t n=permute_encoding(code,op,9,0,1,1,0x1b);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==(problem==3?SKR_X64_RUN_MEMORY_FAULT:SKR_X64_RUN_INTERRUPT_FAULT));
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!r.instructions&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&PTE_A));++cases;
    }
    const uint8_t locked[]={0xf0,0x66,0x0f,0xc4,0xc1,7};
    for(unsigned nx=0;nx<2;++nx){Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-sizeof locked+1;
        pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,locked,sizeof locked,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT);unchanged(&s,&before);assert(!r.instructions&&s.cr2==CODE_VA+PAGE);++cases;}
    const uint8_t unsupported[][6]={{0x66,0x0f,0xc5,0x00,0,0},{0xf3,0x0f,0xc4,0xc0,0,0},{0x66,0xf3,0x0f,0x70,0xc0,0},{0xc5,0xf9,0x70,0xc0,0,0}};
    for(unsigned i=0;i<4;++i)assert(skr_x64_decode_system(unsupported[i],6,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
}
static void shufps_all(SkrX64RunMode mode){
    const unsigned placements[][2]={{0,15},{9,0},{15,9},{9,9}};unsigned count=0;
    for(unsigned imm=0;imm<256;++imm)for(unsigned placement=0;placement<4;++placement)
    for(unsigned memory=0;memory<2;++memory)for(unsigned wide=0;wide<2;++wide){
        const unsigned dest=placements[placement][0],src=placements[placement][1];uint8_t a[16],b[16],expected[16];
        for(unsigned lane=0;lane<4;++lane){write_lane(a+4*lane,4,UINT32_C(0x7f800001)^((imm+1)*0x100+lane));write_lane(b+4*lane,4,UINT32_C(0xff800111)^((imm+1)*0x1000+lane));}
        if(!memory&&dest==src)memcpy(b,a,16);
        permute_reference(5,imm,a,b,expected);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)permute_native(5,imm,dest,src,memory,wide,a,b,expected,0);
#endif
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.status=0x8081;s.registers[1]=DATA_VA+PAGE-16;
        memcpy(s.fx.xmm[dest],a,16);if(!memory)memcpy(s.fx.xmm[src],b,16);memcpy(f.data+PAGE-16,b,16);pte(&f,DATA_VA+PAGE,0);
        const SkrX64SystemState before=s;uint8_t code[15];const size_t n=permute_encoding(code,5,dest,src,memory,wide,imm);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        assert(!memcmp(s.fx.xmm[dest],expected,16));for(unsigned reg=0;reg<16;++reg)if(reg!=dest)assert(!memcmp(s.fx.xmm[reg],before.fx.xmm[reg],16));
        unchanged(&s,&before);assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0));++count;
    }
    /* Aligned reads never cross a 4-KiB page; alignment precedes translation. */
    for(unsigned problem=0;problem<9;++problem){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+(problem<2?1:0);
        if(problem==1||problem==2)pte(&f,DATA_VA,0);
        if(problem==3)pte(&f,DATA_VA,leaf(&f,DATA_VA)&~PTE_U);
        if(problem==4)pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_W|PTE_U);
        if(problem==5)pte(&f,DATA_VA,UINT64_C(0x670000000)|PTE_P|PTE_W|PTE_U);
        uint8_t code[15];size_t n=0;
        if(problem==8){code[n++]=0x65;s.segment_bases.gs=UINT64_C(0x800000000000)-DATA_VA;}
        n+=permute_encoding(code+n,5,9,0,1,1,0x1b);
        if(problem==6)s.registers[1]=UINT64_C(0x800000000000);
        if(problem==7){s.registers[5]=UINT64_C(0x800000000000);code[n-2]=0x4d;code[n-1]=0;code[n++]=0x1b;}
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==(problem==4||problem==5?SKR_X64_RUN_MEMORY_FAULT:SKR_X64_RUN_INTERRUPT_FAULT));
        if(problem<2||problem>=6)assert(r.interrupt_vector==(problem==7?12u:13u)&&s.cr2==before.cr2);
        if(problem==2||problem==3)assert(s.cr2==DATA_VA&&r.mmu.page_fault_error==(SKR_X64_MMU_PF_USER|(problem==3?SKR_X64_MMU_PF_PRESENT:0)));
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!r.instructions&&s.rip==before.rip&&!f.mmio_calls&&!(leaf(&f,DATA_VA)&(PTE_A|PTE_D)));++count;
    }
    for(unsigned control=0;control<8;++control){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+1;pte(&f,DATA_VA,0);
        if(control&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(control&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(control&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        const unsigned vector=control&5?6:control&2?7:13;const SkrX64SystemState before=s;
        uint8_t code[15];const size_t n=permute_encoding(code,5,9,0,1,1,0);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT&&r.interrupt_vector==vector&&!r.instructions);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&s.cr2==before.cr2&&!f.mmio_calls&&!leaf(&f,DATA_VA));++count;
    }
    const uint8_t complete[]={0x0f,0xc6,0x8c,0x8a,0x10,0,0,0,0x1b};
    assert(skr_x64_decode_system(complete,sizeof complete-1,WITNESS_PC).incomplete);
    for(unsigned nx=0;nx<2;++nx){Fixture f;init(&f);SkrX64SystemState s=initial();s.rip=CODE_VA+PAGE-sizeof complete+1;
        pte(&f,CODE_VA+PAGE,nx?leaf(&f,CODE_VA+PAGE)|PTE_NX:0);const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,complete,sizeof complete,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT&&s.cr2==CODE_VA+PAGE);
        unchanged(&s,&before);assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!r.instructions);++count;}
    uint8_t longest[16];memset(longest,0x2e,sizeof longest);memcpy(longest+11,complete,3);longest[13]=0x01;longest[14]=0x1b;
    assert(skr_x64_decode_system(longest,15,WITNESS_PC).length==15);
    memmove(longest+12,longest+11,4);longest[11]=0x2e;assert(skr_x64_decode_system(longest,16,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    printf("SHUFPS %s PASS cases=%u; all 256 selectors, two sources, aliases and address/fault controls\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",count);
}
static void permute_all(SkrX64RunMode mode){cases=0;oracle_hash=UINT64_C(14695981039346656037);permute_matrix(mode);permute_addressing(mode);permute_faults(mode);assert(oracle_hash==UINT64_C(0xb34ccd78bf6540b5));printf("SSE2 permute %s PASS cases=%u corpus=%016"PRIx64"\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases,oracle_hash);}
#endif
int main(void){
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__) && !defined(_WIN32)
    native_init();native_operand=mmap(NULL,2*native_page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(native_operand!=MAP_FAILED&&!mprotect(native_operand+native_page,native_page,PROT_NONE));
#endif
    permute_all(SKR_X64_RUN_REFERENCE);shufps_all(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE){permute_all(SKR_X64_RUN_NATIVE);shufps_all(SKR_X64_RUN_NATIVE);}
#if defined(__x86_64__) && !defined(_WIN32)
    assert(!munmap(native_code,native_page)&&!munmap(native_operand,2*native_page));printf("SSE2 permute native AMD64 PASS cases=%u\n",native_cases);
#endif
#else
    for(unsigned i=0;i<5;++i){const uint8_t code[]={permute_prefix[i],0x0f,permute_opcode[i],0xc1,0x1b};assert(skr_x64_decode_system(code,sizeof code,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);}
    const uint8_t shufps[]={0x0f,0xc6,0x01,0x1b};assert(skr_x64_decode_system(shufps,sizeof shufps,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    puts("SSE2 permute ordinary profile refusal PASS");
#endif
    return 0;
}
