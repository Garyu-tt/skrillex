/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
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
    assert(munmap(base,SKR_NATIVE_CODE_BARE_METAL_BYTES)==0);
}
