/* SPDX-License-Identifier: GPL-3.0-or-later */
#define SSE_INTEGER_MAIN related_integer_main
#include "x64_sse_integer_regression.c"

static const uint8_t bits_ops[]={0x54,0x55,0x56,0x57,0x14,0x15,0x50};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static size_t bits_encoding(uint8_t *code,unsigned op,unsigned pd,unsigned dest,unsigned src,unsigned memory,unsigned wide) {
    size_t n=0;if(pd)code[n++]=0x66;
    code[n++]=(uint8_t)(0x40u|(wide?8u:0u)|((dest>>3)<<2)|(memory?0u:src>>3));
    code[n++]=0x0f;code[n++]=(uint8_t)op;code[n++]=(uint8_t)(((dest&7u)<<3)|(memory?1u:0xc0u|(src&7u)));return n;
}
static void bits_reference(unsigned op,unsigned pd,const uint8_t *a,const uint8_t *b,uint8_t out[16]) {
    if(op>=0x54&&op<=0x57) {
        for(unsigned i=0;i<16;++i)out[i]=op==0x54?(a[i]&b[i]):op==0x55?((uint8_t)~a[i]&b[i]):op==0x56?(a[i]|b[i]):(a[i]^b[i]);
    } else {
        const unsigned width=pd?8u:4u,half=op==0x15?8u:0u;
        for(unsigned at=0;at<8;at+=width) {
            memcpy(out+2*at,a+half+at,width);memcpy(out+2*at+width,b+half+at,width);
        }
    }
}
static uint64_t bits_mask(unsigned pd,const uint8_t *source) {
    const unsigned width=pd?8u:4u;uint64_t mask=0;
    for(unsigned i=0;i<16/width;++i)mask|=(uint64_t)(source[(i+1)*width-1]>>7)<<i;
    return mask;
}
#if defined(__x86_64__) && !defined(_WIN32)
static void mask_native(unsigned pd,unsigned dest,unsigned src,unsigned wide,const uint8_t *value,uint64_t expected) {
    _Alignas(16) uint8_t input[512],output[512],saved[512];
    __asm__ volatile("fxsave64 %0":"=m"(input)::"memory");
    for(unsigned i=0;i<256;++i)input[160+i]=(uint8_t)(i*13+3);
    memcpy(input+160+16*src,value,16);write_lane(input+24,4,0x3f);
    assert(!mprotect(native_code,native_page,PROT_READ|PROT_WRITE));
    /* Save R15 and RSP before testing an arbitrary result, including RSP itself.
     * The selected result registers 0/4/8/15 cannot clobber argument pointers. */
    const uint8_t prologue[]={0x41,0x57,0x49,0x89,0xe3,0x48,0x0f,0xae,0x02,0x48,0x0f,0xae,0x0f};
    memcpy(native_code,prologue,sizeof prologue);size_t n=sizeof prologue;
    native_code[n++]=(uint8_t)(0x48u|(dest>>3));native_code[n++]=(uint8_t)(0xb8u|(dest&7u));
    write_lane(native_code+n,8,UINT64_C(0x8877665544332211));n+=8;
    n+=bits_encoding(native_code+n,0x50,pd,dest,src,0,wide);
    native_code[n++]=(uint8_t)(0x48u|((dest>>3)<<2));native_code[n++]=0x89;native_code[n++]=(uint8_t)(0xc0u|((dest&7u)<<3));
    const uint8_t epilogue[]={0x4c,0x89,0xdc,0x48,0x0f,0xae,0x06,0x48,0x0f,0xae,0x0a,0x41,0x5f,0xc3};
    memcpy(native_code+n,epilogue,sizeof epilogue);
    assert(!mprotect(native_code,native_page,PROT_READ|PROT_EXEC));
    uint64_t (*fn)(void*,void*,void*);_Static_assert(sizeof fn==sizeof native_code,"function pointer width");memcpy(&fn,&native_code,sizeof fn);
    assert(fn(input,output,saved)==expected&&!memcmp(input+160,output+160,256)&&read_lane(output+24,4)==0x3f);++native_cases;
}
#endif
static void bits_values(SkrX64RunMode mode) {
    const unsigned placement[][2]={{0,1},{8,15},{15,8},{9,9}};
    for(unsigned op=0;op<6;++op)for(unsigned pd=0;pd<2;++pd)for(unsigned sample=0;sample<8;++sample)
    for(unsigned regs=0;regs<4;++regs)for(unsigned memory=0;memory<2;++memory) {
        const unsigned dest=placement[regs][0],src=placement[regs][1];uint8_t a[16],b[16],expected[16],code[15];
        integer_operands(sample,a,b);if(dest==src&&!memory)memcpy(b,a,16);bits_reference(bits_ops[op],pd,a,b,expected);
        const size_t n=bits_encoding(code,bits_ops[op],pd,dest,src,memory,sample&1u);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)integer_native_code(code,n,dest,src,memory,a,b,expected);
#endif
        hash_bytes(expected,16);Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.status=0x8081;
        s.registers[1]=DATA_VA+PAGE-16;memcpy(f.data+PAGE-16,b,16);pte(&f,DATA_VA+PAGE,0);
        memcpy(s.fx.xmm[dest],a,16);if(!memory)memcpy(s.fx.xmm[src],b,16);
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        assert(!memcmp(s.fx.xmm[dest],expected,16));unchanged(&s,&before);
        for(unsigned reg=0;reg<16;++reg)if(reg!=dest)assert(!memcmp(s.fx.xmm[reg],before.fx.xmm[reg],16));
        assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0)&&!leaf(&f,DATA_VA+PAGE));
        if(memory)assert(r.memory_address==DATA_VA+PAGE-16&&r.memory_width==16);
        ++cases;
    }
    const unsigned registers[]={0,4,8,15};
    for(unsigned pd=0;pd<2;++pd)for(unsigned sample=0;sample<16;++sample)for(unsigned d=0;d<4;++d)for(unsigned source=0;source<4;++source) {
        uint8_t value[16],code[15];for(unsigned i=0;i<16;++i)value[i]=(uint8_t)(i*13+sample);
        for(unsigned i=0;i<4;++i)value[i*4+3]=(uint8_t)((value[i*4+3]&0x7fu)|((sample>>i&1u)<<7));
        const unsigned dst=registers[d],src=registers[source];const uint64_t mask=bits_mask(pd,value);
        const size_t n=bits_encoding(code,0x50,pd,dst,src,0,sample&1u);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)mask_native(pd,dst,src,sample&1u,value,mask);
#endif
        uint8_t hashed[8];write_lane(hashed,8,mask);hash_bytes(hashed,8);
        Fixture f;init(&f);SkrX64SystemState s=initial();s.fx.mxcsr=0x3f;s.x87.status=0x8081;memcpy(s.fx.xmm[src],value,16);
        SkrX64SystemState expected=s;expected.registers[dst]=mask;SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==expected.rip+n);
        unchanged(&s,&expected);assert(!memcmp(&s.fx,&expected.fx,sizeof s.fx)&&!f.mmio_calls);++cases;
    }
}
static void bits_addresses(SkrX64RunMode mode) {
    for(unsigned op=0;op<6;++op)for(unsigned pd=0;pd<2;++pd)for(unsigned form=0;form<6;++form) {
        Fixture f;init(&f);SkrX64SystemState s=initial();uint8_t code[15],a[16],b[16],expected[16];size_t n=0;
        integer_operands(3,a,b);memcpy(s.fx.xmm[9],a,16);memcpy(f.data+16,b,16);bits_reference(bits_ops[op],pd,a,b,expected);
        if(pd)code[n++]=0x66;
        if(form==1||form==4)code[n++]=0x67;
        if(form==2||form==4){code[n++]=form==2?0x64:0x65;if(form==2)s.segment_bases.fs=0x1000;else s.segment_bases.gs=0x1000;}
        code[n++]=form==5?0x4f:0x4c;code[n++]=0x0f;code[n++]=bits_ops[op];
        if(form==3){code[n++]=0x0d;write_lane(code+n,4,DATA_VA+16-(s.rip+n+4));n+=4;}
        else if(form==5){code[n++]=0x4c;code[n++]=0x8c;code[n++]=0x10;s.registers[12]=DATA_VA-32;s.registers[9]=8;}
        else{code[n++]=0x09;s.registers[1]=DATA_VA+16-((form==2||form==4)?0x1000:0);if(form==1||form==4)s.registers[1]|=UINT64_C(0x9810000000000000);}
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.memory_address==DATA_VA+16&&r.memory_width==16);
        assert(!memcmp(s.fx.xmm[9],expected,16));unchanged(&s,&before);++cases;
    }
    /* Observe page-table A bits if the source itself aliases its page table. */
    Fixture f;init(&f);SkrX64SystemState s=initial();const uint64_t map=(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U;pte(&f,DATA_VA,map);
    s.registers[1]=DATA_VA+table_offset(3,DATA_VA)-3*PAGE;memset(s.fx.xmm[0],0,16);
    const uint8_t code[]={0x0f,0x56,0x01};SkrX64RunResult r;
    assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&read_lane(s.fx.xmm[0],8)==(map|PTE_A));++cases;
}
static void bits_faults(SkrX64RunMode mode) {
    for(unsigned op=0;op<7;++op)for(unsigned pd=0;pd<2;++pd)for(unsigned control=0;control<8;++control)for(unsigned locked=0;locked<2;++locked) {
        if(op==6&&!control&&!locked)continue;
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+1;
        if(control&1u)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(control&2u)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(control&4u)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        const SkrX64SystemState before=s;uint8_t code[16];code[0]=0xf0;const size_t n=bits_encoding(code+1,bits_ops[op],pd,0,1,op!=6,1);SkrX64RunResult r;
        assert(run(&f,&s,code+!locked,n+locked,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.interrupt_vector==(locked||(control&5u)?6u:control&2u?7u:13u));
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!(leaf(&f,DATA_VA)&PTE_A));++cases;
    }
    for(unsigned op=0;op<6;++op)for(unsigned pd=0;pd<2;++pd)for(unsigned fault=0;fault<5;++fault) {
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA;
        if(fault==0)pte(&f,DATA_VA,0);
        if(fault==1)pte(&f,DATA_VA,leaf(&f,DATA_VA)&~PTE_U);
        if(fault==2)pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_U|PTE_W);
        if(fault>=3)s.registers[1]=UINT64_C(0x800000000000)+(fault==4);
        const SkrX64SystemState before=s;uint8_t code[15];const size_t n=bits_encoding(code,bits_ops[op],pd,0,1,1,1);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==(fault==2?SKR_X64_RUN_MEMORY_FAULT:SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!r.instructions&&!memcmp(&s.fx,&before.fx,sizeof s.fx));unchanged(&s,&before);assert(!f.mmio_calls&&!(leaf(&f,DATA_VA)&PTE_A));
        if(fault>=3)assert(r.interrupt_vector==13);
        ++cases;
    }
    /* Noncanonical implicit SS selects #SS before the alignment check. */
    Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[4]=UINT64_C(0x800000000001);SkrX64RunResult r;
    const uint8_t ss[]={0x66,0x0f,0x55,0x04,0x24};
    assert(run(&f,&s,ss,sizeof ss,0,mode,&r)==SKR_X64_RUN_INTERRUPT_FAULT&&r.interrupt_vector==12&&!r.instructions);++cases;
}
static void bits_decode(void) {
    for(unsigned op=0;op<7;++op) {
        const uint8_t short_form[]={0x0f,bits_ops[op]};assert(skr_x64_decode_system(short_form,sizeof short_form,WITNESS_PC).incomplete);
        uint8_t code[16];memset(code,0x66,13);code[12]=0x0f;code[13]=bits_ops[op];code[14]=0xc1;
        SkrX64SystemInstruction decoded=skr_x64_decode_system(code,15,WITNESS_PC);assert(decoded.opcode!=SKR_X64_SYSTEM_NONE&&decoded.length==15);
        memmove(code+1,code,15);code[0]=0x66;decoded=skr_x64_decode_system(code,16,WITNESS_PC);assert(decoded.opcode==SKR_X64_SYSTEM_NONE&&!decoded.incomplete);
        const uint8_t rex_before_66[]={0x4d,0x66,0x0f,bits_ops[op],0xc1};decoded=skr_x64_decode_system(rex_before_66,sizeof rex_before_66,WITNESS_PC);
        assert(decoded.register_index==0&&(decoded.immediate&15u)==1&&decoded.length==5);
    }
    const uint8_t invalid[][5]={{0xf2,0x0f,0x54,0xc1,0},{0xf3,0x0f,0x55,0xc1,0},{0x0f,0x50,0x00,0,0},{0x66,0x0f,0x50,0x00,0},{0xc5,0xf8,0x54,0xc1,0}};
    for(unsigned i=0;i<5;++i)assert(skr_x64_decode_system(invalid[i],5,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
}
static void bits_all(SkrX64RunMode mode) {
    cases=0;oracle_hash=UINT64_C(14695981039346656037);bits_values(mode);bits_addresses(mode);bits_faults(mode);bits_decode();
    assert(oracle_hash==UINT64_C(0xb63a7dc22b841f75));
    printf("SSE logical/unpack/movemask %s PASS cases=%u corpus=%016"PRIx64"\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases,oracle_hash);
}
#endif
int main(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__) && !defined(_WIN32)
    native_init();
#endif
    bits_all(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)bits_all(SKR_X64_RUN_NATIVE);
#if defined(__x86_64__) && !defined(_WIN32)
    assert(!munmap(native_code,native_page));printf("SSE bits native AMD64 PASS cases=%u\n",native_cases);
#endif
#else
    for(unsigned op=0;op<7;++op)for(unsigned pd=0;pd<2;++pd){const uint8_t code[]={0x66,0x0f,bits_ops[op],0xc1};assert(skr_x64_decode_system(code+!pd,sizeof code-!pd,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);}
    puts("SSE bits ordinary profile refusal PASS");
#endif
    return 0;
}
