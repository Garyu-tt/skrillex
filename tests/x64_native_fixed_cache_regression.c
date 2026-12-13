/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_run.h"
#ifdef SKR_X64_FIXED_CACHE_2WAY
#include "x64_native_fixed_cache.h"
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifdef SKR_X64_FIXED_CACHE_2WAY
/* Two ways may contain the same PC with different decode evidence. The
 * second way must be searched before selecting a replacement. */
static void verify_metadata_identity(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS] = {0};
    const uint64_t pc = 0x100000;
    const size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
    SkrX64FixedCacheEntry *first = slots + 2 * set, *second = first + 1;
    const uint8_t a[] = {0x90, 0xc3}, b[] = {0x91, 0xc3};
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_INSTRUCTION_LIMIT, .instruction_count = 1};
    int hit = -1;
    assert(skr_x64_fixed_cache_select(slots,victim,pc,a,sizeof a,1,0,&hit)==first && !hit);
    skr_x64_fixed_cache_publish(first,pc,a,sizeof a,1,0,&lift,4);
    skr_x64_fixed_cache_touch(slots,victim,first);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,b,sizeof b,1,0,&hit)==second && !hit);
    skr_x64_fixed_cache_publish(second,pc,b,sizeof b,1,0,&lift,4);
    skr_x64_fixed_cache_touch(slots,victim,second);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,a,sizeof a,1,0,&hit)==first && hit);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,b,sizeof b,1,0,&hit)==second && hit);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,a,1,1,0,&hit)==first && !hit);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,a,sizeof a,2,0,&hit)==first && !hit);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,a,sizeof a,1,1,&hit)==first && !hit);
    assert(victim[set]==0);
    /* An unsuccessful publication invalidates only the chosen way. */
    skr_x64_fixed_cache_publish(first,pc,a,sizeof a,1,0,&lift,0);
    assert(!first->code_size && second->code_size==4 && victim[set]==0);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,b,sizeof b,1,0,&hit)==second && hit);
    assert(skr_x64_fixed_cache_select(slots,victim,pc,a,sizeof a,1,0,&hit)==first && !hit);
    puts("two-way metadata identity and failed publication PASS");
}

static void verify_metadata_boundaries(void) {
    SkrX64FixedCacheEntry entry = {0};
    uint8_t bytes[SKR_X64_FIXED_CACHE_WINDOW + 1] = {0};
    const uint64_t pc = UINT64_C(0x100000000);
    const size_t window = SKR_X64_FIXED_CACHE_WINDOW;
    for (int end = SKR_X64_LIFT_INPUT_END; end <= SKR_X64_LIFT_MEMORY_INSTRUCTION; ++end) {
        const SkrX64LiftResult lift = {.end = (SkrX64LiftEnd)end, .instruction_count = 2};
        for (size_t stored = 2; stored <= 4; ++stored) {
            skr_x64_fixed_cache_publish(&entry,pc,bytes,window,stored,0,&lift,4);
            for (size_t requested = 1; requested <= 5; ++requested) {
                const int expected = requested == stored ||
                    (end != SKR_X64_LIFT_INSTRUCTION_LIMIT && stored > 2 && requested > 2);
                assert(!!skr_x64_fixed_cache_match(&entry,pc,bytes,window,requested,0)==expected);
            }
        }
    }
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_RETURN, .instruction_count = 2};
    skr_x64_fixed_cache_publish(&entry,pc,bytes,window,3,0,&lift,4);
    assert(skr_x64_fixed_cache_match(&entry,pc,bytes,window,3,0));
    assert(!skr_x64_fixed_cache_match(&entry,0,bytes,window,3,0));
    bytes[window-1] = 1;
    assert(!skr_x64_fixed_cache_match(&entry,pc,bytes,window,3,0));
    bytes[window-1] = 0;
    assert(!skr_x64_fixed_cache_match(&entry,pc,bytes,window+1,3,0));
    skr_x64_fixed_cache_publish(&entry,pc,bytes,window+1,3,0,&lift,4);
    assert(!entry.code_size && !skr_x64_fixed_cache_match(&entry,pc,bytes,window,3,0));
    skr_x64_fixed_cache_publish(&entry,pc,bytes,window,3,0,&lift,4);
    skr_x64_fixed_cache_publish(&entry,pc,bytes,0,3,0,&lift,4);
    assert(!entry.code_size && !skr_x64_fixed_cache_match(&entry,pc,bytes,window,3,0));
    puts("fixed metadata limit/window boundaries PASS");
}
#endif

int main(void) {
#ifdef SKR_X64_FIXED_CACHE_2WAY
    verify_metadata_identity();
    verify_metadata_boundaries();
#endif
    static const uint8_t loop[] = {0xb9,10,0,0,0,0x31,0xc0,
        0x83,0xc0,1,0xff,0xc9,0x75,0xf9,0xc3};
    SkrX64RunResult native, ref;
    assert(skr_x64_run_code(loop,sizeof loop,0x100000,0x100000,100,SKR_X64_RUN_REFERENCE,&ref)==SKR_X64_RUN_OK);
    assert(skr_x64_run_code(loop,sizeof loop,0x100000,0x100000,100,SKR_X64_RUN_NATIVE,&native)==SKR_X64_RUN_OK);
    assert(native.machine.registers[0]==10 && ref.machine.registers[0]==10);
    assert(native.instructions==ref.instructions && native.cache_hits>0);
    printf("loop PASS hits=%zu\n",native.cache_hits);
    static const uint8_t smc[]={0x31,0xc0,0xb9,4,0,0,0,0xbb,1,0,0,0,
        0x83,0xc0,1,0xff,0xc3,0x88,0x1d,0xf7,0xff,0xff,0xff,
        0xff,0xc9,0x75,0xf1,0xc3};
    uint8_t a[sizeof smc],b[sizeof smc];
    memcpy(a,smc,sizeof a);memcpy(b,smc,sizeof b);
    SkrMachine ma={0},mb={0};
    unsigned permissions=SKR_MACHINE_READ|SKR_MACHINE_WRITE|SKR_MACHINE_EXECUTE;
    assert(skr_machine_map_ram(&ma,0x100000,a,sizeof a,permissions)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&mb,0x100000,b,sizeof b,permissions)==SKR_MACHINE_OK);
    SkrX64RunStatus rs=skr_x64_run_machine(&ma,0x100000,sizeof a,0x100000,NULL,100,SKR_X64_RUN_REFERENCE,&ref);
    SkrX64RunStatus ns=skr_x64_run_machine(&mb,0x100000,sizeof b,0x100000,NULL,100,SKR_X64_RUN_NATIVE,&native);
    printf("SMC ref=%d native=%d rax=%llu/%llu hits=%zu\n",rs,ns,(unsigned long long)ref.machine.registers[0],(unsigned long long)native.machine.registers[0],native.cache_hits);
    assert(rs==SKR_X64_RUN_OK && ns==SKR_X64_RUN_OK);
    assert(native.machine.registers[0]==10 && ref.machine.registers[0]==10);
    assert(native.instructions==ref.instructions && !memcmp(a,b,sizeof a) && a[14]==5);
    puts("self-modifying immediate PASS");
}
