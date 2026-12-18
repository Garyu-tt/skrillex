/* SPDX-License-Identifier: GPL-3.0-or-later */
#define SSE_INTEGER_MAIN related_integer_main
#include "x64_sse_integer_regression.c"
static const uint8_t lane_ops[]={0x60,0x61,0x62,0x68,0x69,0x6a,0x6c,0x6d,0x63,0x67,0x6b,
    0xd1,0xd2,0xd3,0xe1,0xe2,0xf1,0xf2,0xf3,0xd5,0xe5,0xf5,0xe4,0xf4,0xe0,0xe3,0xda,0xde,0xea,0xee,0xf6};
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
static int variable_shift(unsigned op){return (op>=0xd1&&op<=0xd3)||op==0xe1||op==0xe2||(op>=0xf1&&op<=0xf3);}
static int64_t signed_lane(uint64_t x,unsigned bits){return (int64_t)x-(x&(UINT64_C(1)<<(bits-1))?(int64_t)(UINT64_C(1)<<bits):0);}
static void lane_reference(unsigned op,const uint8_t *a,const uint8_t *b,uint8_t *out) {
    memset(out,0,16);
    if(op>=0x100){const uint64_t count=read_lane(b,8);if(count<16)memcpy(out+(op==0x101?count:0),a+(op==0x101?0:count),16-count);return;}
    if((op>=0x60&&op<=0x62)||(op>=0x68&&op<=0x6a)||op==0x6c||op==0x6d){
        const unsigned n=op>=0x6c?8:1u<<(op&3u),start=op==0x6d||((op&8u)&&op!=0x6c)?8:0;
        for(unsigned i=0;i<8;i+=n){memcpy(out+2*i,a+start+i,n);memcpy(out+2*i+n,b+start+i,n);}return;
    }
    if(op==0x63||op==0x67||op==0x6b){
        const unsigned bits=op==0x6b?32:16,n=bits/8,small=n/2;
        const int64_t min=op==0x67?0:-(INT64_C(1)<<(bits/2-1)),max=op==0x67?255:(INT64_C(1)<<(bits/2-1))-1;
        for(unsigned operand=0;operand<2;++operand)for(unsigned at=0;at<16;at+=n){int64_t v=signed_lane(read_lane((operand?b:a)+at,n),bits);if(v<min)v=min;if(v>max)v=max;write_lane(out+operand*8+at/2,small,(uint64_t)v);}
        return;
    }
    if(variable_shift(op)){
        const unsigned bits=8u<<(op&3u),n=bits/8;const uint64_t count=read_lane(b,8),mask=bits==64?UINT64_MAX:(UINT64_C(1)<<bits)-1;
        for(unsigned at=0;at<16;at+=n){const uint64_t v=read_lane(a+at,n);uint64_t r=0;const int negative=(op==0xe1||op==0xe2)&&(v&(UINT64_C(1)<<(bits-1)));
            if(count>=bits)r=negative?mask:0;else if(op>=0xf1)r=(v<<count)&mask;else{r=v>>count;if(negative)r|=mask^(mask>>count);}write_lane(out+at,n,r);}return;
    }
    if(op==0xf4){for(unsigned at=0;at<16;at+=8)write_lane(out+at,8,read_lane(a+at,4)*read_lane(b+at,4));return;}
    if(op==0xf5){for(unsigned at=0;at<16;at+=4){const int64_t v=signed_lane(read_lane(a+at,2),16)*signed_lane(read_lane(b+at,2),16)+signed_lane(read_lane(a+at+2,2),16)*signed_lane(read_lane(b+at+2,2),16);write_lane(out+at,4,(uint64_t)v);}return;}
    if(op==0xd5||op==0xe5||op==0xe4){for(unsigned at=0;at<16;at+=2){const uint64_t x=read_lane(a+at,2),y=read_lane(b+at,2);const uint64_t product=op==0xe4?x*y:(uint64_t)(signed_lane(x,16)*signed_lane(y,16));write_lane(out+at,2,product>>(op==0xd5?0:16));}return;}
    if(op==0xf6){for(unsigned half=0;half<2;++half){unsigned sum=0;for(unsigned i=half*8;i<half*8+8;++i)sum+=a[i]>b[i]?a[i]-b[i]:b[i]-a[i];write_lane(out+half*8,8,sum);}return;}
    const unsigned n=op==0xe3||op==0xea||op==0xee?2:1;
    for(unsigned at=0;at<16;at+=n){const uint64_t x=read_lane(a+at,n),y=read_lane(b+at,n);uint64_t v;
        if(op==0xe0||op==0xe3)v=(x+y+1)/2;
        else{const int64_t sx=n==2?signed_lane(x,16):(int64_t)x,sy=n==2?signed_lane(y,16):(int64_t)y;v=(op==0xde||op==0xee?sx>sy:sx<sy)?x:y;}write_lane(out+at,n,v);}
}
static const uint64_t shift_counts[]={0,1,7,15,16,31,32,63,64,255,UINT64_C(0x100000000),UINT64_C(0x8000000000000000)};
static void lane_arithmetic(SkrX64RunMode mode) {
    const unsigned placement[][2]={{0,1},{8,15},{15,8},{9,9}};
    for(unsigned i=0;i<sizeof lane_ops;++i)for(unsigned sample=0;sample<(variable_shift(lane_ops[i])?12u:8u);++sample)
    for(unsigned registers=0;registers<4;++registers)for(unsigned memory=0;memory<2;++memory){
        const unsigned op=lane_ops[i],dest=placement[registers][0],src=placement[registers][1];uint8_t a[16],b[16],expected[16];integer_operands(sample%8,a,b);
        if(variable_shift(op)){write_lane(b,8,shift_counts[sample]);write_lane(b+8,8,UINT64_MAX);}
        if(dest==src&&!memory)memcpy(b,a,16);
        lane_reference(op,a,b,expected);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)integer_native(op,dest,src,memory,sample&1u,a,b,expected);
#endif
        hash_bytes(expected,16);
        Fixture f;init(&f);SkrX64SystemState s=initial();s.registers[1]=DATA_VA+16;s.fx.mxcsr=0x3f;s.x87.status=0x8081;
        memcpy(s.fx.xmm[dest],a,16);if(!memory)memcpy(s.fx.xmm[src],b,16);memcpy(f.data+16,b,16);
        const SkrX64SystemState before=s;uint8_t code[15];const size_t n=integer_encoding(code,op,dest,src,memory,sample&1u);SkrX64RunResult r;
        const SkrX64RunStatus status=run(&f,&s,code,n,0,mode,&r);
        if(status!=SKR_X64_RUN_BUDGET_EXHAUSTED||memcmp(s.fx.xmm[dest],expected,16)){fprintf(stderr,"guest lane mismatch op=%02x sample=%u d=%u s=%u m=%u status=%d\n",op,sample,dest,src,memory,status);abort();}
        assert(r.instructions==1&&s.rip==before.rip+n);unchanged(&s,&before);
        for(unsigned reg=0;reg<16;++reg)if(reg!=dest)assert(!memcmp(s.fx.xmm[reg],before.fx.xmm[reg],16));
        ++cases;
    }
}
static void immediate_shifts(SkrX64RunMode mode){
    const unsigned operations[]={0xd1,0xd2,0xd3,0xe1,0xe2,0xf1,0xf2,0xf3,0x100,0x101};
    const unsigned counts[]={0,1,7,8,15,16,31,32,63,64,127,255},registers[]={0,9,15};
    for(unsigned i=0;i<10;++i)for(unsigned c=0;c<12;++c)for(unsigned reg=0;reg<3;++reg){
        const unsigned op=operations[i],dest=registers[reg],group=op==0x100?3:op==0x101?7:op<0xe0?2:op<0xf0?4:6;
        const uint8_t code[]={0x66,(uint8_t)(0x40|(reg==1?12:0)|(reg==2?10:0)|(dest>>3)),0x0f,(uint8_t)(op>=0x100?0x73:0x70|(op&3)),(uint8_t)(0xc0|(group<<3)|(dest&7)),(uint8_t)counts[c]};
        uint8_t a[16],b[16]={0},expected[16];integer_operands(c%8,a,expected);write_lane(b,8,counts[c]);lane_reference(op,a,b,expected);
#if defined(__x86_64__) && !defined(_WIN32)
        if(mode==SKR_X64_RUN_REFERENCE)integer_native_code(code,sizeof code,dest,dest,0,a,a,expected);
#endif
        hash_bytes(expected,16);Fixture f;init(&f);SkrX64SystemState s=initial();memcpy(s.fx.xmm[dest],a,16);const SkrX64SystemState before=s;SkrX64RunResult r;
        assert(run(&f,&s,code,sizeof code,0,mode,&r)==SKR_X64_RUN_BUDGET_EXHAUSTED&&!memcmp(s.fx.xmm[dest],expected,16));unchanged(&s,&before);++cases;
    }
    const uint8_t memory[]={0x66,0x0f,0x71,0x10,0x03},reserved[]={0x66,0x0f,0x73,0xe0,0x03},short_code[]={0x66,0x0f,0x71,0xd0};
    assert(skr_x64_decode_system(memory,sizeof memory,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    assert(skr_x64_decode_system(reserved,sizeof reserved,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);
    assert(skr_x64_decode_system(short_code,sizeof short_code,WITNESS_PC).incomplete);
    Fixture f;init(&f);install_fault_gates(&f);SkrX64SystemState s=initial();f.paging.cr0_extra_flags|=SKR_X64_CR0_TS;
    const uint8_t locked[]={0x66,0xf0,0x0f,0x71,0xd0,3};const SkrX64SystemState before=s;SkrX64RunResult r;
    assert(run(&f,&s,locked,sizeof locked,1,mode,&r)==SKR_X64_RUN_HALTED&&r.interrupt_vector==6&&!memcmp(&s.fx,&before.fx,sizeof s.fx));++cases;
}
static void lane_all(SkrX64RunMode mode){cases=0;oracle_hash=UINT64_C(14695981039346656037);lane_arithmetic(mode);immediate_shifts(mode);assert(oracle_hash==UINT64_C(0x29eae45664158d55));printf("SSE2 lane %s PASS cases=%u corpus=%016"PRIx64"\n",mode==SKR_X64_RUN_REFERENCE?"reference":"native",cases,oracle_hash);}
#endif
int main(void){
#ifdef SKR_DIAGNOSTIC_TRACK_OS_XMM
#if defined(__x86_64__) && !defined(_WIN32)
    native_init();
#endif
    lane_all(SKR_X64_RUN_REFERENCE);
    if(skr_native_code_capability()!=SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE)lane_all(SKR_X64_RUN_NATIVE);
#if defined(__x86_64__) && !defined(_WIN32)
    assert(!munmap(native_code,native_page));printf("SSE2 lane native AMD64 PASS cases=%u\n",native_cases);
#endif
#else
    for(unsigned i=0;i<sizeof lane_ops;++i){const uint8_t code[]={0x66,0x0f,lane_ops[i],0xc1};assert(skr_x64_decode_system(code,sizeof code,WITNESS_PC).opcode==SKR_X64_SYSTEM_NONE);}
    puts("SSE2 lane ordinary profile refusal PASS");
#endif
    return 0;
}
