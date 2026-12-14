/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
#include "native_code_fixed_internal.h"
#include <string.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/mman.h>
static uint8_t *base;
static unsigned sync_count;
uint8_t *skr_x64_native_borrowed_test_arena(void){return base;}
void skr_x64_native_borrowed_test_sync(const uint8_t *code,size_t n){
    assert((uintptr_t)code >= (uintptr_t)base && n &&
           (uintptr_t)code-(uintptr_t)base <= SKR_NATIVE_CODE_BARE_METAL_BYTES-n);
    ++sync_count;
    __builtin___clear_cache((char *)(uintptr_t)code,(char *)(uintptr_t)(code+n));
}
static void rejected(void){
    const uint8_t code[]={0xb8,42,0,0,0,0xc3};SkrX64RunResult r;
    assert(skr_x64_run_code(code,sizeof code,0x100000,0x100000,8,SKR_X64_RUN_NATIVE,&r)==SKR_X64_RUN_EXECUTION_FAILED);
    assert(r.native_status==SKR_NATIVE_CODE_PROTECTION_FAILED && !r.instructions && !sync_count);
}
int main(void){
    base=NULL;rejected();
    base=(uint8_t *)(uintptr_t)1;rejected();
    base=(uint8_t *)(UINTPTR_MAX & ~(uintptr_t)4095);rejected();
    base=(uint8_t *)((UINTPTR_MAX-0x100000) & ~(uintptr_t)4095);rejected();
    puts("null, misaligned and 2 overflowing arena bases rejected before code execution");
    base=mmap(NULL,SKR_NATIVE_CODE_BARE_METAL_BYTES,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(base!=MAP_FAILED);
    const uint8_t code[]={0xb8,42,0,0,0,0xc3};SkrX64RunResult r;
    assert(skr_x64_run_code(code,sizeof code,0x100000,0x100000,8,SKR_X64_RUN_NATIVE,&r)==SKR_X64_RUN_OK);
    assert(r.machine.registers[0]==42 && sync_count==1);
    puts("valid run after all rejections PASS");
    /* Trusted AArch64 fixture: mov w0,#0; ret. This slot is published
     * by the ordinary full-sync path before testing a cache hit. */
    const uint8_t fixture[]={0x00,0x00,0x80,0x52,0xc0,0x03,0x5f,0xd6};
    memcpy(base,fixture,sizeof fixture);
    UsirMachine machine={0};
    SkrNativeCodeResult exec;
    assert(skr_native_code_execute_machine(base,sizeof fixture,&machine,&exec)==SKR_NATIVE_CODE_OK);
    assert(exec.executed && sync_count==2);
#ifdef SKR_X64_NATIVE_PROFILE
    assert(exec.full_syncs==1 && exec.short_syncs==0);
#endif
    for(unsigned i=0;i<32;++i){
        assert(skr_native_code_execute_fixed_hit(base,sizeof fixture,0,&machine,&exec)==SKR_NATIVE_CODE_OK);
        assert(exec.executed && sync_count==2);
#ifdef SKR_X64_NATIVE_PROFILE
        assert(exec.full_syncs==0 && exec.short_syncs==1);
#endif
    }
    assert(skr_native_code_execute_fixed_hit(base,sizeof fixture,1,&machine,&exec)==SKR_NATIVE_CODE_OK);
    assert(exec.executed && sync_count==3);
#ifdef SKR_X64_NATIVE_PROFILE
    assert(exec.full_syncs==1 && exec.short_syncs==0);
#endif
    assert(skr_native_code_execute_fixed_hit(base+1,8,0,&machine,&exec)==SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(!exec.executed && sync_count==3);
#ifdef SKR_X64_NATIVE_PROFILE
    assert(!exec.full_syncs && !exec.short_syncs);
#endif
    assert(skr_native_code_execute_fixed_hit(base+SKR_NATIVE_CODE_BARE_METAL_BYTES-4,8,0,&machine,&exec)==SKR_NATIVE_CODE_PROTECTION_FAILED);
    assert(!exec.executed && sync_count==3);
#ifdef SKR_X64_NATIVE_PROFILE
    assert(!exec.full_syncs && !exec.short_syncs);
#endif
    assert(skr_native_code_execute_fixed_hit(base,3,0,&machine,&exec)==SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(!exec.executed && sync_count==3);
#ifdef SKR_X64_NATIVE_PROFILE
    assert(!exec.full_syncs && !exec.short_syncs);
#endif
    assert(skr_native_code_execute_fixed_hit(base,8,0,NULL,&exec)==SKR_NATIVE_CODE_INVALID_ARGUMENT);
    assert(!exec.executed && sync_count==3);
#ifdef SKR_X64_NATIVE_PROFILE
    assert(!exec.full_syncs && !exec.short_syncs);
#endif
    puts("32 cached hits without sync, simulated PE mismatch forces sync, 4 invalid hit requests refused");
    assert(munmap(base,SKR_NATIVE_CODE_BARE_METAL_BYTES)==0);
}
