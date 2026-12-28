/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Inline software-TLB hit path for translated blocks (docs/perf/MEMORY-IN-BLOCKS.md).
 * Not wired into the run loop yet.
 *
 * The table is 256 entries of { tag, addend }. tag is the guest page address with
 * bit 0 set and bit 1 set for CPL 3, the same tag x64_run.c builds; host address
 * is guest linear address plus addend. A miss, a tag mismatch or an access that
 * leaves its 4 KiB page branches to miss_word, where the caller leaves the block
 * before the instruction so the existing path executes it. Nothing is written to
 * guest state here. Clobbers NZCV, out, tmp1 and tmp2. */
#ifndef SKR_AARCH64_TLB_PROBE_H
#define SKR_AARCH64_TLB_PROBE_H
#include <stddef.h>
#include <stdint.h>

#define SKR_AARCH64_TLB_PROBE_ENTRIES 256u
#define SKR_AARCH64_TLB_PROBE_MAX_WORDS 9u
/* SKR_DIRECT_MEMORY, for a host that keeps the guest's page rights on its own
 * mapping of the guest (the process runtime): "table" holds the host address of
 * guest address 0, inside a reservation covering 4 GiB and a guard behind it.
 * An address above 4 GiB takes the miss branch. One the guest may not access
 * faults in the host, whose handler finds the "tst; b.ne" pair before the
 * faulting instruction and continues at the branch target. An access running
 * into a forbidden page may have done its first part when it faults. */
#define SKR_AARCH64_DIRECT_TEST UINT32_C(0xf2607c1f) /* tst xN,#0xffffffff00000000 */
#ifdef SKR_DIRECT_MEMORY
#define SKR_AARCH64_TLB_PROBE_WORDS(bytes) 3u
#else
#define SKR_AARCH64_TLB_PROBE_WORDS(bytes) ((bytes) > 1 ? 9u : 8u)
#endif

static inline uint32_t skr_tlb_probe_branch(uint32_t condition, size_t from, size_t to) {
    const int64_t distance = (int64_t)to - (int64_t)from;
    return UINT32_C(0x54000000) | ((uint32_t)distance & 0x7ffffu) << 5 | condition;
}

/* Emits at code[at..], returns the next free word index. bytes is 1, 2, 4 or 8;
 * registers are X register numbers and must all differ. */
static inline size_t skr_aarch64_emit_tlb_probe(uint32_t *code, size_t at, unsigned address,
                                                unsigned table, unsigned out, unsigned tmp1,
                                                unsigned tmp2, unsigned bytes, unsigned cpl3,
                                                size_t miss_word) {
#ifdef SKR_DIRECT_MEMORY
    (void)tmp1; (void)tmp2; (void)bytes; (void)cpl3;
    code[at++] = SKR_AARCH64_DIRECT_TEST | address << 5;
    code[at] = skr_tlb_probe_branch(1u /* ne */, at, miss_word);
    ++at;
    code[at++] = UINT32_C(0x8b000000) | address << 16 | table << 5 | out; /* add out,table,addr */
    return at;
#endif
    code[at++] = UINT32_C(0xd34c4c00) | address << 5 | tmp1;              /* ubfx tmp1,addr,#12,#8 */
    code[at++] = UINT32_C(0x8b001000) | tmp1 << 16 | table << 5 | tmp1;   /* add tmp1,table,tmp1,lsl#4 */
    code[at++] = UINT32_C(0xa9400000) | out << 10 | tmp1 << 5 | tmp2;     /* ldp tmp2,out,[tmp1] */
    /* The page of the last byte is compared with the entry chosen by the first:
     * the two differ for an access that leaves its page, so it cannot match. */
    unsigned last = address;
    if (bytes > 1) {
        code[at++] = UINT32_C(0x91000000) | (bytes - 1u) << 10 | address << 5 | tmp1; /* add */
        last = tmp1;
    }
    code[at++] = UINT32_C(0x9274cc00) | last << 5 | tmp1;                 /* and tmp1,last,#~0xfff */
    code[at++] = (cpl3 ? UINT32_C(0xb2400400) : UINT32_C(0xb2400000)) | tmp1 << 5 | tmp1; /* orr */
    code[at++] = UINT32_C(0xeb00001f) | tmp2 << 16 | tmp1 << 5;           /* cmp tmp1,tmp2 */
    code[at] = skr_tlb_probe_branch(1u /* ne */, at, miss_word);
    ++at;
    code[at++] = UINT32_C(0x8b000000) | address << 16 | out << 5 | out;   /* add out,out,addr */
    return at;
}
#endif
