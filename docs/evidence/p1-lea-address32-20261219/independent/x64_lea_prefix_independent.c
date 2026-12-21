/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent native AMD64 oracle for LEA prefix order and address forms. */
#define _GNU_SOURCE
#include "../source/x64_lift_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

typedef struct Bytes { const char *name; uint8_t b[16]; size_t n; } Bytes;
static const Bytes prefixes[] = {
    {"plain", {0}, 0}, {"word", {0x66}, 1}, {"addr32", {0x67}, 1},
    {"word-addr32", {0x66,0x67}, 2}, {"addr32-word", {0x67,0x66}, 2},
    {"addr32-rexw", {0x67,0x48}, 2}, {"addr32-rexwr", {0x67,0x4c}, 2},
    {"word-rexw", {0x66,0x48}, 2}, {"rexw-word", {0x48,0x66}, 2},
    {"rexwr-addr32", {0x4c,0x67}, 2},
    {"last-rex-clears", {0x67,0x4c,0x40}, 3},
    {"last-rex-sets", {0x67,0x40,0x4c}, 3},
    {"fs-addr32", {0x64,0x67,0x4c}, 3},
    {"addr32-gs", {0x67,0x65,0x4c}, 3},
    {"gs-cancels-rex", {0x4c,0x65,0x67}, 3},
    {"rep", {0xf3,0x67,0x48}, 3},
    {"repne-cancels-rex", {0x48,0xf2,0x67}, 3},
    {"repne-word-high", {0xf2,0x67,0x66,0x44}, 4},
    {"rexw-overrides-word", {0x67,0x66,0x4c}, 3},
    {"repeated-word", {0x66,0x67,0x66,0x44}, 4},
    {"rexwb", {0x67,0x49}, 2}, {"rexwx", {0x67,0x4a}, 2},
    {"rexwxb", {0x67,0x4b}, 2}, {"rexwrxb", {0x67,0x4f}, 2},
    {"segments", {0x2e,0x36,0x3e,0x26,0x64,0x65,0x67,0x48}, 8}
};
static const Bytes addresses[] = {
    {"actual-s34", {0x8d,0x51,0xff}, 3},
    {"rax-base", {0x8d,0x00}, 2},
    {"signed-disp8", {0x8d,0x44,0xd0,0x80}, 4},
    {"rsp-sib", {0x8d,0x44,0x84,0x7f}, 4},
    {"relative-negative", {0x8d,0x05,0xff,0xff,0xff,0xff}, 6},
    {"relative-large", {0x8d,0x05,0xff,0xff,0xff,0x7f}, 6},
    {"sib-absolute", {0x8d,0x04,0x25,0xff,0xff,0xff,0xff}, 7},
    {"sib-index-no-base", {0x8d,0x04,0xa5,0xff,0xff,0xff,0xff}, 7},
    {"rbp-r13", {0x8d,0x45,0x00}, 3},
    {"sib-disp32", {0x8d,0x84,0xac,0x78,0x56,0x34,0x92}, 7},
    {"base-index-alias", {0x8d,0x04,0xc0}, 3},
    {"rdx-target-alias", {0x8d,0x54,0xd2,0xff}, 4}
};

static uint8_t *cursor;
static void byte(unsigned v) { *cursor++=(uint8_t)v; }
static void bytes(const uint8_t *p,size_t n) { memcpy(cursor,p,n);cursor+=n; }
static void move_r11_memory(unsigned opcode,unsigned reg,unsigned offset) {
    byte(0x49u | (reg>=8 ? 4u : 0u)); byte(opcode);
    byte((offset<=127 ? 0x40u : 0x80u) | ((reg&7u)<<3) | 3u);
    byte(offset);
    if(offset>127) { byte(offset>>8);byte(offset>>16);byte(offset>>24); }
}
static size_t generate(uint8_t *buffer,const uint8_t *lea,size_t length) {
    cursor=buffer;
    const uint8_t save[]={0x55,0x53,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x56,0x49,0x89,0xfb};
    bytes(save,sizeof save); /* Preserve ABI and output pointer, R11 = input. */
    move_r11_memory(0x89,4,4*8); /* Record the real protected stack pointer. */
    byte(0x9c);byte(0x58);move_r11_memory(0x89,0,16*8);
    for(unsigned reg=0;reg<16;reg++)if(reg!=4 && reg!=11)move_r11_memory(0x8b,reg,reg*8);
    move_r11_memory(0x8b,11,11*8);
    const size_t pc=(size_t)(cursor-buffer);bytes(lea,length);
    const uint8_t outptr[]={0x41,0x53,0x4c,0x8b,0x5c,0x24,0x08};
    bytes(outptr,sizeof outptr); /* Save result R11, recover output pointer. */
    for(unsigned reg=0;reg<16;reg++)if(reg!=4 && reg!=11)move_r11_memory(0x89,reg,reg*8);
    const uint8_t original_sp[]={0x48,0x8d,0x44,0x24,0x08};
    bytes(original_sp,sizeof original_sp);move_r11_memory(0x89,0,4*8);
    byte(0x58);move_r11_memory(0x89,0,11*8);
    byte(0x9c);byte(0x58);move_r11_memory(0x89,0,16*8);
    const uint8_t restore[]={0x58,0x41,0x5f,0x41,0x5e,0x41,0x5d,0x41,0x5c,0x5b,0x5d,0xc3};
    bytes(restore,sizeof restore);
    assert((size_t)(cursor-buffer)<4096);
    return pc;
}

static size_t compared,truncated;
static void check(const uint8_t *code,size_t length,const char *prefix,const char *address) {
    uint8_t *memory=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(memory!=MAP_FAILED);
    const size_t offset=generate(memory,code,length);
    assert(mprotect(memory,4096,PROT_READ|PROT_EXEC)==0);
    void (*native)(uint64_t *,uint64_t *);
    _Static_assert(sizeof native==sizeof memory,"AMD64 code pointer");memcpy(&native,&memory,sizeof native);
    const uint64_t pc=(uintptr_t)(memory+offset);
    UsirProgram program;usir_program_init(&program);SkrX64LiftResult result;
    for(size_t n=1;n<length;n++) {
        const UsirStatus status=skr_x64_lift_system_block(code,n,pc,1,&program,&result);
        if(status!=USIR_STATUS_UNSUPPORTED || !result.needs_more || result.bytes_consumed || result.instruction_count) {
            fprintf(stderr,"truncation %s/%s n=%zu status=%u more=%u bytes=%zu count=%zu\n",prefix,address,n,status,result.needs_more,result.bytes_consumed,result.instruction_count);assert(0);
        }
        truncated++;
    }
    const UsirStatus status=skr_x64_lift_system_block(code,length,pc,1,&program,&result);
    if(status!=USIR_STATUS_OK) {fprintf(stderr,"decode %s/%s status=%u\n",prefix,address,status);assert(0);}
    assert(result.instruction_count==1 && result.bytes_consumed==length && !result.memory_access.width);
    for(size_t i=0;i<program.instruction_count;i++)assert(program.instructions[i].opcode!=USIR_OP_LOAD && program.instructions[i].opcode!=USIR_OP_STORE && program.instructions[i].opcode!=USIR_OP_ATOMIC_RMW);
    for(unsigned seed=0;seed<4;seed++) {
        uint64_t input[17],output[17]={0};
        for(unsigned r=0;r<17;r++)input[r]=seed==0?UINT64_MAX-r:seed==1?UINT64_C(0xface0123fffffff0)+r:seed==2?UINT64_C(0xffff800080000000)+r*UINT64_C(0x1234567):UINT64_C(0x1234ffff00000000)+r*UINT64_C(0x100010001);
        native(input,output);
        assert(input[16]==output[16]);
        UsirMachine machine={.flags=UINT64_C(0x55aa),.defined_flags=UINT64_C(0x1234)};
        memcpy(machine.registers,input,16*sizeof(uint64_t));
        uint64_t ret=0;assert(usir_execute(&program,&machine,&ret)==USIR_STATUS_OK);
        for(unsigned r=0;r<16;r++)if(machine.registers[r]!=output[r]) {
            fprintf(stderr,"mismatch %s/%s seed=%u reg=%u actual=%016llx expected=%016llx pc=%016llx\n",prefix,address,seed,r,(unsigned long long)machine.registers[r],(unsigned long long)output[r],(unsigned long long)pc);assert(0);
        }
        assert(machine.flags==UINT64_C(0x55aa) && machine.defined_flags==UINT64_C(0x1234));
        assert(machine.next_pc==pc+length && !machine.exception);
        compared++;
    }
    usir_program_free(&program);assert(munmap(memory,4096)==0);
}

int main(void) {
    struct rlimit core={0,0};assert(setrlimit(RLIMIT_CORE,&core)==0);
    for(size_t p=0;p<sizeof prefixes/sizeof prefixes[0];p++)for(size_t a=0;a<sizeof addresses/sizeof addresses[0];a++) {
        uint8_t code[16];const size_t n=prefixes[p].n+addresses[a].n;assert(n<=15);
        memcpy(code,prefixes[p].b,prefixes[p].n);memcpy(code+prefixes[p].n,addresses[a].b,addresses[a].n);
        check(code,n,prefixes[p].name,addresses[a].name);
    }
    uint8_t maximum[16];memset(maximum,0x67,14);maximum[13]=0x8d;maximum[14]=0;
    check(maximum,15,"13-address-prefixes","legal-15-bytes");
    static const Bytes refused[]={
        {"lock",{0xf0,0x67,0x8d,0x00},4}, {"register",{0x67,0x8d,0xc0},3},
        {"lock-rex",{0x48,0xf0,0x67,0x8d,0x00},5}
    };
    UsirProgram p;usir_program_init(&p);SkrX64LiftResult r;
    for(size_t i=0;i<sizeof refused/sizeof refused[0];i++)assert(skr_x64_lift_system_block(refused[i].b,refused[i].n,0x1000,1,&p,&r)==USIR_STATUS_UNSUPPORTED && !r.instruction_count && !r.bytes_consumed && !r.needs_more);
    memset(maximum,0x67,14);maximum[14]=0x8d;maximum[15]=0;
    assert(skr_x64_lift_system_block(maximum,16,0x1000,1,&p,&r)==USIR_STATUS_UNSUPPORTED && !r.needs_more && !r.instruction_count);
    const uint8_t scoped[]={0x67,0x8d,0x51,0xff};
    assert(skr_x64_lift_block_limit(scoped,sizeof scoped,0x1000,1,&p,&r)==USIR_STATUS_UNSUPPORTED && !r.bytes_consumed);
    usir_program_free(&p);
    printf("{\"native_amd64_comparisons\":%zu,\"truncated_encodings\":%zu,\"invalid_forms\":4,\"application_scope\":\"preserved\",\"memory_operations\":0,\"flags\":\"preserved\"}\n",compared,truncated);
    return 0;
}
