/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv=PTHREAD_COND_INITIALIZER;
static unsigned entered, released;
static const uint8_t nested[]={0xb8,42,0,0,0,0xc3};
static int read_device(void *ctx,uint64_t off,uint8_t *bytes,size_t n){
    (void)ctx;
    assert(off==0 && n==4);
    assert(pthread_mutex_lock(&lock)==0);
    ++entered;
    assert(pthread_cond_broadcast(&cv)==0);
    while(released<entered) assert(pthread_cond_wait(&cv,&lock)==0);
    assert(pthread_mutex_unlock(&lock)==0);
    for(size_t i=0;i<n;++i)bytes[i]=0;
    return 1;
}
static void *worker(void *unused){
    (void)unused;
    uint8_t code[]={0xb9,32,0,0,0,0x31,0xc0,0x83,0xc0,1,0x8b,0x13,0xff,0xc9,0x75,0xf7,0xc3};
    SkrMachine m={0}; SkrX64RunResult r;
    uint64_t regs[16]={[3]=0x300000};
    assert(skr_machine_map_ram(&m,0x100000,code,sizeof code,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE)==SKR_MACHINE_OK);
    assert(skr_machine_map_mmio(&m,0x300000,4,SKR_MACHINE_READ,NULL,read_device,NULL)==SKR_MACHINE_OK);
    assert(skr_x64_run_machine_io(&m,0x100000,sizeof code,0x100000,regs,256,SKR_X64_RUN_NATIVE,&r)==SKR_X64_RUN_OK);
    assert(r.machine.registers[0]==32 && r.mmio_accesses==32);
    printf("outer result=32 mmio=32 hits=%zu\n",r.cache_hits);
    return NULL;
}
int main(void){
    pthread_t t; SkrX64RunResult r;
    assert(pthread_create(&t,NULL,worker,NULL)==0);
    for(unsigned i=1;i<=32;++i){
        assert(pthread_mutex_lock(&lock)==0);
        while(entered<i)assert(pthread_cond_wait(&cv,&lock)==0);
        assert(pthread_mutex_unlock(&lock)==0);
        for(unsigned j=0;j<8;++j){
            assert(skr_x64_run_code(nested,sizeof nested,0x200000,0x200000,8,SKR_X64_RUN_NATIVE,&r)==SKR_X64_RUN_EXECUTION_FAILED);
            assert(r.native_status==SKR_NATIVE_CODE_PROTECTION_FAILED && r.instructions==0);
            assert(skr_x64_run_code(nested,sizeof nested,0x200000,0x200000,8,SKR_X64_RUN_REFERENCE,&r)==SKR_X64_RUN_OK);
            assert(r.machine.registers[0]==42);
        }
        assert(pthread_mutex_lock(&lock)==0);
        released=i;
        assert(pthread_cond_broadcast(&cv)==0);
        assert(pthread_mutex_unlock(&lock)==0);
    }
    assert(pthread_join(t,NULL)==0);
    assert(skr_x64_run_code(nested,sizeof nested,0x200000,0x200000,8,SKR_X64_RUN_NATIVE,&r)==SKR_X64_RUN_OK);
    assert(r.machine.registers[0]==42);
    puts("256 concurrent Native refusals + 256 Reference runs + lease reacquire PASS");
    return 0;
}
