/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Differential test of the emitted TLB probe against a C model. Runs the emitted
 * code, so it is meaningful on AArch64 only. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef __aarch64__
#include <sys/mman.h>
#include "skrillex/usir.h"
#include "../source/aarch64_tlb_probe.h"

struct entry { uint64_t tag, addend; };
static struct entry table[SKR_AARCH64_TLB_PROBE_ENTRIES];

static uint64_t next(uint64_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

/* Written against the page numbers, not against the tag's encoding. */
static uint64_t page_of[SKR_AARCH64_TLB_PROBE_ENTRIES];
static int mapped[SKR_AARCH64_TLB_PROBE_ENTRIES];

static uint64_t model(uint64_t address, unsigned bytes) {
    if ((address & 0xfffu) + bytes > 0x1000u) return 0;
    const size_t slot = (address >> 12) & (SKR_AARCH64_TLB_PROBE_ENTRIES - 1u);
    if (!mapped[slot] || page_of[slot] != address >> 12) return 0;
    return address + table[slot].addend;
}

int main(void) {
    uint32_t *code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) { perror("mmap"); return 1; }
    uint64_t state = UINT64_C(0x9e3779b97f4a7c15), hits = 0, checks = 0;
    for (unsigned bytes = 1; bytes <= 16; bytes *= 2) {
        /* x0 table, x1 address; hit returns host address, miss returns 0. */
        const size_t miss = SKR_AARCH64_TLB_PROBE_MAX_WORDS + 2u;
        for (size_t i = 0; i < 32; ++i) code[i] = UINT32_C(0xd4200000); /* brk */
        size_t at = skr_aarch64_emit_tlb_probe(code, 0, 1, 0, 2, 3, 4, bytes, miss);
        if (at != skr_aarch64_tlb_probe_words(bytes) || at + 2 > miss) { fprintf(stderr, "probe length: %zu\n", at); return 1; }
        code[at++] = UINT32_C(0xaa0203e0); /* mov x0,x2 */
        code[at++] = UINT32_C(0xd65f03c0); /* ret */
        code[miss] = UINT32_C(0xd2800000); /* mov x0,#0 */
        code[miss + 1] = UINT32_C(0xd65f03c0);
        __builtin___clear_cache((char *)code, (char *)(code + 32));
        uint64_t (*probe)(const struct entry *, uint64_t) =
            (uint64_t (*)(const struct entry *, uint64_t))(uintptr_t)code;
        /* Every address around the ends of the canonical halves and of the
         * whole space, against an empty table and a full one. */
        static const uint64_t edges[] = {0, 0x1000, 0xff000, 0x100000,
            UINT64_C(0x00007ffffffff000), UINT64_C(0x0000800000000000),
            UINT64_C(0xffff800000000000), UINT64_C(0x4000000000000000),
            UINT64_C(0xfffffffffff00000), UINT64_C(0xfffffffffffff000)};
        for (size_t e = 0; e < sizeof edges / sizeof *edges; ++e)
            for (unsigned fill = 0; fill < 2; ++fill)
                for (int delta = -40; delta < 40; ++delta) {
                    const uint64_t address = edges[e] + (uint64_t)(int64_t)delta;
                    for (size_t slot = 0; slot < SKR_AARCH64_TLB_PROBE_ENTRIES; ++slot) {
                        /* Full: every slot holds its page next to the edge. */
                        uint64_t page = ((edges[e] >> 12) & ~UINT64_C(255)) + slot;
                        mapped[slot] = fill != 0;
                        page_of[slot] = page;
                        table[slot].tag = fill ? USIR_TLB_TAG(page << 12) : 0;
                        table[slot].addend = 0x5000000;
                    }
                    const uint64_t expected = model(address, bytes), actual = probe(table, address);
                    ++checks;
                    if (expected) ++hits;
                    if (expected != actual) {
                        fprintf(stderr, "edge bytes=%u fill=%u address=%016" PRIx64 " expected=%016"
                                PRIx64 " actual=%016" PRIx64 "\n", bytes, fill, address, expected, actual);
                        return 1;
                    }
                }
        memset(table, 0, sizeof table);
        memset(mapped, 0, sizeof mapped);
        for (unsigned i = 0; i < 400000; ++i) {
            uint64_t address = next(&state);
            if (i & 1) address |= UINT64_C(0xffff800000000000);
            else if (i & 2) address &= UINT64_C(0x00007fffffffffff);
            if ((i % 3) == 0) address = (address | 0xfffu) - (next(&state) % 20u);
            const size_t slot = (address >> 12) & (SKR_AARCH64_TLB_PROBE_ENTRIES - 1u);
            struct entry *e = &table[slot];
            const unsigned kind = (unsigned)(next(&state) % 4u);
            page_of[slot] = address >> 12;
            if (kind == 2) page_of[slot] ^= UINT64_C(1) << (8 + i % 44); /* other page, same slot */
            mapped[slot] = kind != 3;
            e->tag = mapped[slot] ? USIR_TLB_TAG(page_of[slot] << 12) : 0;
            e->addend = next(&state);
            const uint64_t expected = model(address, bytes), actual = probe(table, address);
            ++checks;
            if (expected) ++hits;
            if (expected != actual) {
                fprintf(stderr, "bytes=%u address=%016" PRIx64 " expected=%016" PRIx64
                                " actual=%016" PRIx64 "\n", bytes, address, expected, actual);
                return 1;
            }
        }
    }
    if (!hits || hits == checks) { fprintf(stderr, "test did not exercise both paths\n"); return 1; }
    printf("tlb-probe ok checks=%" PRIu64 " hits=%" PRIu64 "\n", checks, hits);
    return 0;
}
#else
int main(void) {
    puts("tlb-probe skipped: needs AArch64");
    return 0;
}
#endif
