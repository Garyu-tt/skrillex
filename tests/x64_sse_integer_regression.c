/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main existing_sse_fixture_main
#include "x64_system_sse_move_regression.c"
#undef main
#include <stdlib.h>
#ifndef SSE_INTEGER_MAIN
#define SSE_INTEGER_MAIN main
#endif

static const uint8_t integer_ops[]={0xfc,0xfd,0xfe,0xd4,0xf8,0xf9,0xfa,0xfb,
    0xec,0xed,0xe8,0xe9,0xdc,0xdd,0xd8,0xd9,0x64,0x65,0x66,0x74,0x75,0x76,
    0xdb,0xdf,0xeb,0xef};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static unsigned cases;
static uint64_t oracle_hash=UINT64_C(14695981039346656037);
static void hash_bytes(const uint8_t *p,size_t n){while(n--){oracle_hash^=*p++;oracle_hash*=UINT64_C(1099511628211);}}
static uint64_t read_lane(const uint8_t *p,unsigned n){uint64_t x=0;for(unsigned i=0;i<n;++i)x|=(uint64_t)p[i]<<(8*i);return x;}
static void write_lane(uint8_t *p,unsigned n,uint64_t x){for(unsigned i=0;i<n;++i)p[i]=(uint8_t)(x>>(8*i));}
static void integer_reference(unsigned op,const uint8_t *a,const uint8_t *b,uint8_t *out) {
    if(op==0xdb||op==0xdf||op==0xeb||op==0xef){
        for(unsigned i=0;i<16;++i)out[i]=op==0xdb?(a[i]&b[i]):op==0xdf?((uint8_t)~a[i]&b[i]):op==0xeb?(a[i]|b[i]):(a[i]^b[i]);
        return;
    }
    const unsigned bits=op==0xd4||op==0xfb?64:8u<<(op&3u),n=bits/8;
    const uint64_t mask=bits==64?UINT64_MAX:(UINT64_C(1)<<bits)-1,sign=UINT64_C(1)<<(bits-1);
    for(unsigned at=0;at<16;at+=n){
        const uint64_t x=read_lane(a+at,n),y=read_lane(b+at,n);uint64_t value;
        if(op>=0x64&&op<=0x76)value=(op&0x10u?x==y:(x^sign)>(y^sign))?mask:0;
        else if((op&0xf0u)==0xe0){
            const int64_t sx=(int64_t)x-(x&sign?(int64_t)(sign*2):0),sy=(int64_t)y-(y&sign?(int64_t)(sign*2):0);
            int64_t v=op&4u?sx+sy:sx-sy;
            if(v<-(int64_t)sign)v=-(int64_t)sign;
            if(v>(int64_t)sign-1)v=(int64_t)sign-1;
            value=(uint64_t)v;
        }else if((op&0xf0u)==0xd0&&op!=0xd4){
            value=op&4u?x+y:x<y?0:x-y;
            if(value>mask)value=mask;
        }else value=op==0xd4||(op>=0xfc)?x+y:x-y;
        write_lane(out+at,n,value&mask);
    }
}
static void integer_operands(unsigned sample,uint8_t *a,uint8_t *b) {
    static const uint64_t patterns[]={0,UINT64_MAX,UINT64_C(0x7f807f0180ff017f),UINT64_C(0x7fff80007ffe8001),
        UINT64_C(0x7fffffff80000000),UINT64_C(0x123456789abcdef0),UINT64_C(0x8000000000000000),UINT64_C(0x0001000100010001)};
    write_lane(a,8,patterns[sample]);write_lane(a+8,8,patterns[(sample+3)%8]);
    write_lane(b,8,patterns[(sample+5)%8]);write_lane(b+8,8,patterns[(sample+1)%8]);
}
static size_t integer_encoding(uint8_t *code,unsigned op,unsigned dest,unsigned src,unsigned memory,unsigned wide){
    code[0]=0x66;code[1]=(uint8_t)(0x40|(wide?8u:0)|((dest>>3)<<2)|(memory?0:src>>3));
    code[2]=0x0f;code[3]=(uint8_t)op;code[4]=(uint8_t)(((dest&7)<<3)|(memory?1:0xc0|(src&7)));return 5;
}
#if defined(__x86_64__) && !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
static uint8_t *native_code;
static size_t native_page;
static unsigned native_cases;
static void native_init(void){native_page=(size_t)sysconf(_SC_PAGESIZE);native_code=mmap(NULL,native_page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(native_code!=MAP_FAILED);}
static void integer_native_code(const uint8_t *instruction,size_t length,unsigned dest,unsigned src,unsigned memory,
    const uint8_t *a,const uint8_t *b,const uint8_t *expected) {
    _Alignas(16) uint8_t input[512],output[512],saved[512],operand[16];
    __asm__ volatile("fxsave64 %0":"=m"(input)::"memory");
    for(unsigned i=0;i<256;++i)input[160+i]=(uint8_t)(i*13+3);
    memcpy(input+160+16*dest,a,16);
    if(!memory)memcpy(input+160+16*src,b,16);
    memcpy(operand,b,16);
    write_lane(input+24,4,0x3f);
    assert(!mprotect(native_code,native_page,PROT_READ|PROT_WRITE));
    const uint8_t prologue[]={0x48,0x0f,0xae,0x02,0x48,0x0f,0xae,0x0f};
    const uint8_t epilogue[]={0x48,0x0f,0xae,0x06,0x48,0x0f,0xae,0x0a,0xc3};
    memcpy(native_code,prologue,sizeof prologue);size_t n=sizeof prologue;
    memcpy(native_code+n,instruction,length);n+=length;memcpy(native_code+n,epilogue,sizeof epilogue);
    assert(!mprotect(native_code,native_page,PROT_READ|PROT_EXEC));
    void (*fn)(void*,void*,void*,void*);_Static_assert(sizeof fn==sizeof native_code,"function pointer width");memcpy(&fn,&native_code,sizeof fn);fn(input,output,saved,operand);
    if(memcmp(output+160+16*dest,expected,16)){fprintf(stderr,"native integer mismatch bytes=%02x %02x %02x %02x d=%u s=%u m=%u\n",instruction[0],instruction[1],instruction[2],instruction[3],dest,src,memory);abort();}
    for(unsigned r=0;r<16;++r)if(r!=dest)assert(!memcmp(output+160+16*r,input+160+16*r,16));
    assert(read_lane(output+24,4)==0x3f);++native_cases;
}
static void integer_native(unsigned op,unsigned dest,unsigned src,unsigned memory,unsigned wide,
    const uint8_t *a,const uint8_t *b,const uint8_t *expected) {
    uint8_t instruction[15];const size_t n=integer_encoding(instruction,op,dest,src,memory,wide);
    integer_native_code(instruction,n,dest,src,memory,a,b,expected);
}
#endif
static void arithmetic(SkrX64RunMode mode) {
    const unsigned placement[][2]={{0,1},{8,15},{15,8},{9,9}};
    for(unsigned op=0;op<sizeof integer_ops;++op)for(unsigned sample=0;sample<8;++sample)
    for(unsigned registers=0;registers<4;++registers)for(unsigned memory=0;memory<2;++memory){
        const unsigned dest=placement[registers][0],src=placement[registers][1],wide=sample&1u;
        _Alignas(16) uint8_t a[16],b[16],expected[16];integer_operands(sample,a,b);
        if(dest==src&&!memory)memcpy(b,a,16);
        integer_reference(integer_ops[op],a,b,expected);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)integer_native(integer_ops[op],dest,src,memory,wide,a,b,expected);
#endif
        hash_bytes(expected,16);
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+16;s.fx.mxcsr=0x3f;s.x87.status=0x8081;
        memcpy(s.fx.xmm[dest],a,16);
        if(!memory)memcpy(s.fx.xmm[src],b,16);
        memcpy(f.data+16,b,16);
        const SkrX64SystemState before=s;uint8_t code[15];const size_t n=integer_encoding(code,integer_ops[op],dest,src,memory,wide);SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.instructions==1&&s.rip==before.rip+n);
        assert(!memcmp(s.fx.xmm[dest],expected,16));unchanged(&s,&before);
        for(unsigned reg=0;reg<16;++reg)if(reg!=dest)assert(!memcmp(s.fx.xmm[reg],before.fx.xmm[reg],16));
        assert(!f.mmio_calls&&(leaf(&f,DATA_VA)&(PTE_A|PTE_D))==(memory?PTE_A:0));++cases;
    }
}
static void addressing(SkrX64RunMode mode) {
    for(unsigned form=0;form<5;++form){
        Fixture f;init(&f);SkrX64SystemState s=initial();uint8_t code[15],a[16],b[16],expected[16];size_t n=0;
        integer_operands(3,a,b);memcpy(s.fx.xmm[9],a,16);memcpy(f.data+16,b,16);integer_reference(0xed,a,b,expected);
        code[n++]=0x66;
        if(form==1||form==4)code[n++]=0x67;
        if(form==2||form==4){code[n++]=form==2?0x64:0x65;
        if(form==2)s.segment_bases.fs=0x1000;else s.segment_bases.gs=0x1000;}
        code[n++]=0x4c;code[n++]=0x0f;code[n++]=0xed;
        if(form==3){code[n++]=0x0d;write_lane(code+n,4,DATA_VA+16-(s.rip+n+4));n+=4;}
        else{code[n++]=0x09;s.registers[1]=DATA_VA+16-((form==2||form==4)?0x1000:0);
        if(form==1||form==4)s.registers[1]|=UINT64_C(0x9810000000000000);}
        const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,n,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&r.memory_address==DATA_VA+16&&r.memory_width==16);
        assert(!memcmp(s.fx.xmm[9],expected,16));unchanged(&s,&before);++cases;
    }
    Fixture f;init(&f);SkrX64SystemState s=initial();
    const uint64_t map=(TABLE_PA+3*PAGE)|PTE_P|PTE_W|PTE_U;pte(&f,DATA_VA,map);
    s.registers[1]=DATA_VA+table_offset(3,DATA_VA)-3*PAGE;assert(!(s.registers[1]&15u));memset(s.fx.xmm[0],0,16);
    const uint8_t code[]={0x66,0x0f,0xfc,0x01};SkrX64RunResult r;
    assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&read_lane(s.fx.xmm[0],8)==(map|PTE_A));++cases;
}
static void faults(SkrX64RunMode mode) {
    for(unsigned control=0;control<8;++control)for(unsigned locked=0;locked<2;++locked){
        Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+1;
        if(control&1)f.paging.cr0_extra_flags|=SKR_X64_CR0_EM;
        if(control&2)f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
        if(control&4)f.paging.cr4&=~SKR_X64_CR4_OSFXSR;
        const SkrX64SystemState before=s;uint8_t code[]={0xf0,0x66,0x0f,0xfc,0x01};SkrX64RunResult r;
        assert(run(&f,&s,code+!locked,sizeof code-!locked,1,mode,&r)==SKR_X64_RUN_HALTED);
        assert(r.interrupt_vector==(locked||(control&5)?6u:control&2?7u:13u));
        assert(!memcmp(&s.fx,&before.fx,sizeof s.fx)&&!memcmp(&s.x87,&before.x87,sizeof s.x87)&&!(leaf(&f,DATA_VA)&PTE_A));++cases;
    }
    for(unsigned fault=0;fault<4;++fault){
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA;
        if(fault==0)pte(&f,DATA_VA,0);
        if(fault==1)pte(&f,DATA_VA,leaf(&f,DATA_VA)&~PTE_U);
        if(fault==2)pte(&f,DATA_VA,MMIO_PA|PTE_P|PTE_U|PTE_W);
        if(fault==3)s.registers[1]=UINT64_C(0x800000000000);
        const SkrX64SystemState before=s;const uint8_t code[]={0x66,0x0f,0xfc,0x01};SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==(fault==2?SKR_X64_RUN_MEMORY_FAULT:SKR_X64_RUN_INTERRUPT_FAULT));
        assert(!r.instructions&&!memcmp(&s.fx,&before.fx,sizeof s.fx));unchanged(&s,&before);assert(!f.mmio_calls&&!(leaf(&f,DATA_VA)&PTE_A));++cases;
    }
    const uint8_t short_form[]={0x66,0x0f,0xfc};assert(skr_x64_decode_system(short_form,sizeof short_form,WITNESS_PC).incomplete);
    const uint8_t reserved[][5]={{0xf2,0x66,0x0f,0xfc,0xc1},{0xf3,0x66,0x0f,0xfc,0xc1},{0xc5,0xf9,0xfc,0xc1,0}};
    for(unsigned i=0;i<3;++i)assert(skr_x64_decode_system(reserved[i],5,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
}
static void integer_all(SkrX64RunMode mode){cases=0;oracle_hash=UINT64_C(14695981039346656037);arithmetic(mode);addressing(mode);faults(mode);assert(oracle_hash==UINT64_C(0x541f752ecdf2e3d6));printf("SSE2 integer %s PASS cases=%u corpus=%016"PRIx64"\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases,oracle_hash);}
#endif
int SSE_INTEGER_MAIN(void) {
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__) && !defined(_WIN32)
    native_init();
#endif
    integer_all(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)integer_all(SKR_X64_RUN_NATIVE);
#if defined(__x86_64__) && !defined(_WIN32)
    assert(!munmap(native_code,native_page));printf("SSE2 integer native AMD64 PASS cases=%u\n",native_cases);
#endif
#else
    for(unsigned i=0;i<sizeof integer_ops;++i){const uint8_t code[]={0x66,0x0f,integer_ops[i],0xc1};assert(skr_x64_decode_system(code,sizeof code,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);}
    puts("SSE2 integer ordinary profile refusal PASS");
#endif
    return 0;
}
