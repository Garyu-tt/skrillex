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
/* Fill every set and ensure that touching a way cannot alter another set.
 * After a session metadata reset, stale replacement bits must be irrelevant. */
static void verify_set_isolation(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS], expected[SKR_X64_FIXED_CACHE_SETS];
    uint64_t pcs[SKR_X64_FIXED_CACHE_SETS][3] = {{0}};
    unsigned counts[SKR_X64_FIXED_CACHE_SETS] = {0};
    const uint8_t bytes[] = {0x90, 0xc3};
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_INSTRUCTION_LIMIT, .instruction_count = 1};
    int hit;
    for (uint64_t pc = 0x100000; pc < 0x102000; pc += 2) {
        size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
        if (counts[set] < 3) pcs[set][counts[set]++] = pc;
    }
    memset(victim, 1, sizeof victim);
    memset(expected, 1, sizeof expected);
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        assert(counts[set] == 3);
        for (unsigned way = 0; way < 2; ++way) {
            SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(slots, victim,
                pcs[set][way], bytes, sizeof bytes, 1, 0, &hit);
            assert(!hit && entry == slots + 2 * set + way);
            skr_x64_fixed_cache_publish(entry, pcs[set][way], bytes, sizeof bytes, 1, 0, &lift, 4);
            skr_x64_fixed_cache_touch(slots, victim, entry);
            expected[set] = (uint8_t)(way ^ 1u);
            assert(!memcmp(victim, expected, sizeof victim));
        }
    }
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        unsigned hot = (unsigned)(set & 1u);
        SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(slots, victim,
            pcs[set][hot], bytes, sizeof bytes, 1, 0, &hit);
        assert(hit && entry == slots + 2 * set + hot);
        skr_x64_fixed_cache_touch(slots, victim, entry);
        expected[set] = (uint8_t)(hot ^ 1u);
        assert(!memcmp(victim, expected, sizeof victim));
    }
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(slots, victim,
            pcs[set][2], bytes, sizeof bytes, 1, 0, &hit);
        assert(!hit && entry == slots + 2 * set + expected[set]);
        assert(!memcmp(victim, expected, sizeof victim));
    }
    memset(slots, 0, sizeof slots);
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(slots, victim,
            pcs[set][2], bytes, sizeof bytes, 1, 0, &hit);
        assert(!hit && entry == slots + 2 * set);
        assert(!memcmp(victim, expected, sizeof victim));
    }
    puts("two-way set isolation and stale replacement reset PASS");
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
/* Publication must retain its own lift metadata even when the caller reuses
 * the result object for another translation in the same cache set. */
static void verify_lift_snapshot(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS] = {0};
    const uint64_t pc = UINT64_C(0x100000000);
    const uint8_t mem[] = {0x48, 0x89, 0x08}, reg[] = {0x90, 0x90};
    const size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
    SkrX64FixedCacheEntry *first = slots + 2 * set, *second = first + 1;
    for (int system = 0; system <= 1; ++system) {
        memset(slots, 0, sizeof slots);
        SkrX64LiftResult lift = {.status = USIR_STATUS_OK,
            .end = SKR_X64_LIFT_MEMORY_INSTRUCTION, .bytes_consumed = 3,
            .instruction_count = 1, .stop_offset = 0, .stop_opcode = 0x48,
            .fallthrough_pc = pc + 3, .branch_pc = pc + 3,
            .memory_access = {.base_register = 0, .index_register = SKR_X64_NO_ADDRESS_REGISTER,
                .width = 8, .is_store = 1, .data_register = 1}};
        skr_x64_fixed_cache_publish(first,pc,mem,sizeof mem,4,system,&lift,8);
        lift = (SkrX64LiftResult){.status = USIR_STATUS_OK,
            .end = SKR_X64_LIFT_INSTRUCTION_LIMIT, .bytes_consumed = 2,
            .instruction_count = 2, .stop_offset = 2,
            .fallthrough_pc = pc + 2, .branch_pc = pc + 2};
        skr_x64_fixed_cache_publish(second,pc,reg,sizeof reg,2,system,&lift,12);
        memset(&lift, 0, sizeof lift);
        int hit = -1;
        assert(skr_x64_fixed_cache_select(slots,victim,pc,mem,sizeof mem,2,system,&hit)==first && hit);
        assert(first->lift.status==USIR_STATUS_OK && first->lift.end==SKR_X64_LIFT_MEMORY_INSTRUCTION);
        assert(first->lift.bytes_consumed==3 && first->lift.instruction_count==1 && first->lift.stop_opcode==0x48);
        assert(first->lift.fallthrough_pc==pc+3 && first->lift.branch_pc==pc+3);
        assert(first->lift.memory_access.width==8 && first->lift.memory_access.is_store==1);
        assert(first->lift.memory_access.base_register==0 && first->lift.memory_access.index_register==SKR_X64_NO_ADDRESS_REGISTER && first->lift.memory_access.data_register==1);
        assert(skr_x64_fixed_cache_select(slots,victim,pc,reg,sizeof reg,2,system,&hit)==second && hit);
        assert(second->lift.end==SKR_X64_LIFT_INSTRUCTION_LIMIT && second->lift.instruction_count==2);
        assert(second->lift.bytes_consumed==2 && second->lift.stop_offset==2 && second->lift.memory_access.width==0);
        assert(!skr_x64_fixed_cache_match(second,pc,reg,sizeof reg,3,system));
    }
    puts("two-way independent lift metadata snapshot PASS");
}
#endif

int main(void) {
#ifdef SKR_X64_FIXED_CACHE_2WAY
    verify_metadata_identity();
    verify_set_isolation();
    verify_metadata_boundaries();
    verify_lift_snapshot();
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
