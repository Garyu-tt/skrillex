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
/* Each byte in the published executable view participates in identity.
 * A caller-owned buffer can change after publication without changing the snapshot. */
static void verify_metadata_byte_snapshot(void) {
    SkrX64FixedCacheEntry entry = {0};
    uint8_t bytes[SKR_X64_FIXED_CACHE_WINDOW], original[sizeof bytes];
    const uint64_t pc = UINT64_C(0x100000000);
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_RETURN, .instruction_count = 1};
    for (size_t i = 0; i < sizeof bytes; ++i) bytes[i] = (uint8_t)(i * 37u + 11u);
    memcpy(original, bytes, sizeof bytes);
    for (int system = 0; system <= 1; ++system) {
        skr_x64_fixed_cache_publish(&entry,pc,bytes,sizeof bytes,2,system,&lift,4);
        assert(skr_x64_fixed_cache_match(&entry,pc,original,sizeof original,2,system));
        assert(!skr_x64_fixed_cache_match(&entry,pc,original,sizeof original,2,system ^ 1));
        for (size_t i = 0; i < sizeof bytes; ++i) {
            bytes[i] ^= 0x80u;
            assert(!skr_x64_fixed_cache_match(&entry,pc,bytes,sizeof bytes,2,system));
            assert(skr_x64_fixed_cache_match(&entry,pc,original,sizeof original,2,system));
            bytes[i] ^= 0x80u;
        }
        assert(skr_x64_fixed_cache_match(&entry,pc,bytes,sizeof bytes,2,system));
    }
    puts("fixed metadata full byte snapshot PASS");
}
/* The same low 32-bit PC and byte view may belong to unrelated guest code.
 * Exercise both ways of every set, including eviction and a high-half PC. */
static void verify_full_width_pc_identity(void) {
    static SkrX64FixedCacheEntry slots[SKR_X64_FIXED_CACHE_SLOTS];
    uint8_t victim[SKR_X64_FIXED_CACHE_SETS] = {0};
    const uint8_t bytes[] = {0x90, 0xc3};
    const SkrX64LiftResult lift = {.end = SKR_X64_LIFT_INSTRUCTION_LIMIT, .instruction_count = 1};
    for (size_t set = 0; set < SKR_X64_FIXED_CACHE_SETS; ++set) {
        const uint64_t low = UINT64_C(0x100000) + 2 * set;
        const uint64_t pcs[] = {low, low + UINT64_C(0x100000000), low | UINT64_C(0xffff800000000000)};
        SkrX64FixedCacheEntry *pair = slots + 2 * set;
        int hit = -1;
        for (unsigned i = 0; i < 3; ++i)
            assert(skr_x64_fixed_cache_index(pcs[i]) % SKR_X64_FIXED_CACHE_SETS == set);
        for (unsigned way = 0; way < 2; ++way) {
            SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(slots,victim,pcs[way],bytes,sizeof bytes,1,0,&hit);
            assert(entry == pair + way && !hit);
            skr_x64_fixed_cache_publish(entry,pcs[way],bytes,sizeof bytes,1,0,&lift,4);
            skr_x64_fixed_cache_touch(slots,victim,entry);
        }
        const unsigned keep = (unsigned)(set & 1u);
        for (unsigned way = 0; way < 2; ++way)
            assert(skr_x64_fixed_cache_select(slots,victim,pcs[way],bytes,sizeof bytes,1,0,&hit) == pair + way && hit);
        skr_x64_fixed_cache_touch(slots,victim,pair + keep);
        SkrX64FixedCacheEntry *entry = skr_x64_fixed_cache_select(slots,victim,pcs[2],bytes,sizeof bytes,1,0,&hit);
        assert(entry == pair + (keep ^ 1u) && !hit);
        skr_x64_fixed_cache_publish(entry,pcs[2],bytes,sizeof bytes,1,0,&lift,4);
        assert(skr_x64_fixed_cache_select(slots,victim,pcs[2],bytes,sizeof bytes,1,0,&hit) == entry && hit);
        assert(skr_x64_fixed_cache_select(slots,victim,pcs[keep],bytes,sizeof bytes,1,0,&hit) == pair + keep && hit);
        (void)skr_x64_fixed_cache_select(slots,victim,pcs[keep ^ 1u],bytes,sizeof bytes,1,0,&hit);
        assert(!hit);
    }
    puts("full-width PC identity across all sets PASS");
}
#endif

int main(void) {
#ifdef SKR_X64_FIXED_CACHE_2WAY
    verify_metadata_identity();
    verify_set_isolation();
    verify_metadata_boundaries();
    verify_metadata_byte_snapshot();
    verify_full_width_pc_identity();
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
