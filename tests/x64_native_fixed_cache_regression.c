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
/* Exercise actual publication, eviction and refill against a tiny independent
 * two-way model. A failed publication must not displace the other way. */
static void verify_metadata_replacement_trace(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS] = {0};
    unsigned resident[SKR_X64_FIXED_CACHE_SETS][2] = {{0}};
    unsigned recent[SKR_X64_FIXED_CACHE_SETS] = {0};
    uint64_t pcs[SKR_X64_FIXED_CACHE_SETS] = {0};
    const SkrX64LiftResult lift = {.end=SKR_X64_LIFT_INSTRUCTION_LIMIT,.instruction_count=1};
    uint32_t seed = UINT32_C(0x8934b7e1);
    for (uint64_t pc=0x100000; pc<0x102000; pc+=2) {
        size_t set=skr_x64_fixed_cache_index(pc)%SKR_X64_FIXED_CACHE_SETS;
        if (!pcs[set]) pcs[set]=pc;
    }
    for (unsigned i=0;i<4096;++i) {
        seed=seed*UINT32_C(1664525)+UINT32_C(1013904223);
        size_t set=(seed>>16)%SKR_X64_FIXED_CACHE_SETS;
        unsigned key=1+((seed>>24)%5);
        const uint8_t bytes[]={(uint8_t)key,0xc3};
        int hit=-1;
        assert(pcs[set]);
        int expected_hit=resident[set][0]==key || resident[set][1]==key;
        unsigned way=resident[set][0]==key?0:resident[set][1]==key?1:
            !resident[set][0]?0:!resident[set][1]?1:(recent[set]^1u);
        SkrX64FixedCacheEntry *entry=skr_x64_fixed_cache_select(slots,victim,
            pcs[set],bytes,sizeof bytes,1,0,&hit);
        assert(hit==expected_hit && entry==slots+2*set+way);
        if (!hit) {
            int success=(seed&7u)!=0;
            skr_x64_fixed_cache_publish(entry,pcs[set],bytes,sizeof bytes,1,0,&lift,success?4:0);
            resident[set][way]=success?key:0;
        }
        if (resident[set][way]) {
            skr_x64_fixed_cache_touch(slots,victim,entry);
            recent[set]=way;
        }
        for(size_t s=0;s<SKR_X64_FIXED_CACHE_SETS;++s)
            for(unsigned w=0;w<2;++w) {
                const SkrX64FixedCacheEntry *actual=slots+2*s+w;
                assert(!!actual->code_size==!!resident[s][w]);
                if(resident[s][w]) assert(actual->pc==pcs[s] && actual->bytes[0]==resident[s][w]);
            }
    }
    puts("two-way metadata replacement trace PASS");
}
static void verify_metadata_byte_identity(void) {
    SkrX64FixedCacheEntry entry = {0};
    uint8_t source[SKR_X64_FIXED_CACHE_WINDOW], fresh[SKR_X64_FIXED_CACHE_WINDOW];
    const uint64_t pc = UINT64_C(0x100000000);
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_RETURN, .instruction_count = 1};
    for (size_t i = 0; i < sizeof source; ++i) source[i] = (uint8_t)(i * 37u + 11u);
    memcpy(fresh, source, sizeof fresh);
    for (int system = 0; system <= 1; ++system) {
        skr_x64_fixed_cache_publish(&entry,pc,source,sizeof source,2,system,&lift,4);
        assert(skr_x64_fixed_cache_match(&entry,pc,fresh,sizeof fresh,2,system));
        assert(!skr_x64_fixed_cache_match(&entry,pc,fresh,sizeof fresh,2,!system));
        for (size_t i = 0; i < sizeof source; ++i) {
            source[i] ^= 0x80u;
            assert(!skr_x64_fixed_cache_match(&entry,pc,source,sizeof source,2,system));
            assert(skr_x64_fixed_cache_match(&entry,pc,fresh,sizeof fresh,2,system));
            source[i] ^= 0x80u;
        }
        /* Replacing a long view with a short view must not consult its stale tail. */
        skr_x64_fixed_cache_publish(&entry,pc,source,1,2,system,&lift,4);
        fresh[1] ^= 0x80u;
        assert(skr_x64_fixed_cache_match(&entry,pc,fresh,1,2,system));
        assert(!skr_x64_fixed_cache_match(&entry,pc,fresh,sizeof fresh,2,system));
        fresh[1] ^= 0x80u;
    }
    puts("fixed metadata full-byte identity and snapshot PASS");
}
/* Same PC and byte view can coexist in two decode modes with different
 * budget reuse rules. A miss must not accidentally select the other mode. */
static void verify_metadata_mode_budget(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS] = {0};
    uint64_t pcs[SKR_X64_FIXED_CACHE_SETS] = {0};
    const uint8_t bytes[] = {0x90, 0x90, 0xc3};
    const SkrX64LiftResult early = {.end = SKR_X64_LIFT_RETURN, .instruction_count = 2};
    const SkrX64LiftResult limited = {.end = SKR_X64_LIFT_INSTRUCTION_LIMIT, .instruction_count = 3};
    for (uint64_t pc = UINT64_C(0x100000000); pc < UINT64_C(0x100002000); pc += 2) {
        size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
        if (!pcs[set]) pcs[set] = pc;
    }
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        SkrX64FixedCacheEntry *pair = slots + 2 * set;
        const uint64_t pc = pcs[set];
        int hit = -1;
        assert(pc);
        skr_x64_fixed_cache_publish(pair,pc,bytes,sizeof bytes,4,0,&early,4);
        assert(skr_x64_fixed_cache_select(slots,victim,pc,bytes,sizeof bytes,3,1,&hit)==pair+1 && !hit);
        skr_x64_fixed_cache_publish(pair+1,pc,bytes,sizeof bytes,3,1,&limited,4);
        for (unsigned hot = 0; hot < 2; ++hot) {
            skr_x64_fixed_cache_touch(slots,victim,pair+hot);
            for (int mode = 0; mode < 2; ++mode) {
                for (size_t budget = 1; budget <= 6; ++budget) {
                    int expected_hit = mode ? budget == 3 : budget >= 3;
                    SkrX64FixedCacheEntry *expected = pair + (expected_hit ? (unsigned)mode : (hot ^ 1u));
                    assert(skr_x64_fixed_cache_select(slots,victim,pc,bytes,sizeof bytes,budget,mode,&hit)==expected);
                    assert(hit==expected_hit && victim[set]==(hot ^ 1u));
                }
            }
        }
        assert(pair[0].code_size==4 && pair[1].code_size==4);
    }
    puts("two-way decode mode and budget reuse PASS");
}
/* High PC bits are identity even when the cache index and bytes coincide. */
static void verify_metadata_high_pc(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS] = {0};
    uint64_t pcs[SKR_X64_FIXED_CACHE_SETS] = {0};
    const uint8_t bytes[] = {0x90, 0xc3};
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_INSTRUCTION_LIMIT, .instruction_count = 1};
    for (uint64_t pc = 0x100000; pc < 0x102000; pc += 2) {
        size_t set = skr_x64_fixed_cache_index(pc) % SKR_X64_FIXED_CACHE_SETS;
        if (!pcs[set]) pcs[set] = pc;
    }
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        SkrX64FixedCacheEntry *pair = slots + 2 * set;
        const uint64_t low = pcs[set], high = low | (UINT64_C(1) << 32), top = low | (UINT64_C(1) << 63);
        int hit = -1;
        assert(low && skr_x64_fixed_cache_index(low) == skr_x64_fixed_cache_index(high));
        assert(skr_x64_fixed_cache_index(low) == skr_x64_fixed_cache_index(top));
        assert(skr_x64_fixed_cache_select(slots,victim,low,bytes,sizeof bytes,1,0,&hit)==pair && !hit);
        skr_x64_fixed_cache_publish(pair,low,bytes,sizeof bytes,1,0,&lift,4);
        skr_x64_fixed_cache_touch(slots,victim,pair);
        assert(skr_x64_fixed_cache_select(slots,victim,high,bytes,sizeof bytes,1,0,&hit)==pair+1 && !hit);
        skr_x64_fixed_cache_publish(pair+1,high,bytes,sizeof bytes,1,0,&lift,4);
        skr_x64_fixed_cache_touch(slots,victim,pair+1);
        assert(skr_x64_fixed_cache_select(slots,victim,low,bytes,sizeof bytes,1,0,&hit)==pair && hit);
        assert(skr_x64_fixed_cache_select(slots,victim,high,bytes,sizeof bytes,1,0,&hit)==pair+1 && hit);
        skr_x64_fixed_cache_touch(slots,victim,pair);
        assert(skr_x64_fixed_cache_select(slots,victim,top,bytes,sizeof bytes,1,0,&hit)==pair+1 && !hit);
        skr_x64_fixed_cache_publish(pair+1,top,bytes,sizeof bytes,1,0,&lift,4);
        skr_x64_fixed_cache_touch(slots,victim,pair+1);
        assert(skr_x64_fixed_cache_select(slots,victim,high,bytes,sizeof bytes,1,0,&hit)==pair && !hit);
        assert(skr_x64_fixed_cache_select(slots,victim,low,bytes,sizeof bytes,1,0,&hit)==pair && hit);
        assert(skr_x64_fixed_cache_select(slots,victim,top,bytes,sizeof bytes,1,0,&hit)==pair+1 && hit);
    }
    puts("two-way high PC identity PASS");
}
#endif

int main(void) {
#ifdef SKR_X64_FIXED_CACHE_2WAY
    verify_metadata_identity();
    verify_set_isolation();
    verify_metadata_boundaries();
    verify_metadata_replacement_trace();
    verify_metadata_byte_identity();
    verify_metadata_mode_budget();
    verify_metadata_high_pc();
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
