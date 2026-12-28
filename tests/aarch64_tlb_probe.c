/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Differential test of the emitted TLB probe against a C model. Runs the emitted
 * code, so it is meaningful on AArch64 only. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef __aarch64__
#include <sys/mman.h>
#include "../source/aarch64_tlb_probe.h"

struct entry { uint64_t tag, addend; };
static struct entry table[SKR_AARCH64_TLB_PROBE_ENTRIES];

static uint64_t next(uint64_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

static uint64_t model(uint64_t address, unsigned bytes, unsigned cpl3) {
    if ((address & 0xfffu) + bytes > 0x1000u) return 0;
    const struct entry *e = &table[(address >> 12) & (SKR_AARCH64_TLB_PROBE_ENTRIES - 1u)];
    if (e->tag != ((address & ~UINT64_C(0xfff)) | (cpl3 ? 2u : 0u) | 1u)) return 0;
    return address + e->addend;
}

int main(void) {
    uint32_t *code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) { perror("mmap"); return 1; }
    uint64_t state = UINT64_C(0x9e3779b97f4a7c15), hits = 0, checks = 0;
    for (unsigned bytes = 1; bytes <= 16; bytes *= 2)
        for (unsigned cpl3 = 0; cpl3 < 2; ++cpl3) {
            /* x0 table, x1 address; hit returns host address, miss returns 0. */
            const size_t miss = SKR_AARCH64_TLB_PROBE_MAX_WORDS + 2u;
            for (size_t i = 0; i < 32; ++i) code[i] = UINT32_C(0xd4200000); /* brk */
            size_t at = skr_aarch64_emit_tlb_probe(code, 0, 1, 0, 2, 3, 4, bytes, cpl3, miss);
            if (at + 2 > miss) { fprintf(stderr, "probe too long: %zu\n", at); return 1; }
            code[at++] = UINT32_C(0xaa0203e0); /* mov x0,x2 */
            code[at++] = UINT32_C(0xd65f03c0); /* ret */
            code[miss] = UINT32_C(0xd2800000); /* mov x0,#0 */
            code[miss + 1] = UINT32_C(0xd65f03c0);
            __builtin___clear_cache((char *)code, (char *)(code + 32));
            uint64_t (*probe)(const struct entry *, uint64_t) =
                (uint64_t (*)(const struct entry *, uint64_t))(uintptr_t)code;
            for (unsigned i = 0; i < 200000; ++i) {
                uint64_t address = next(&state);
                if (i & 1) address |= UINT64_C(0xffff800000000000);
                else address &= UINT64_C(0x00007fffffffffff);
                if ((i % 3) == 0) address = (address | 0xfffu) - (next(&state) % 10u);
                struct entry *e = &table[(address >> 12) & (SKR_AARCH64_TLB_PROBE_ENTRIES - 1u)];
                const unsigned kind = (unsigned)(next(&state) % 5u);
                e->tag = (address & ~UINT64_C(0xfff)) | (cpl3 ? 2u : 0u) | 1u;
                if (kind == 1) e->tag ^= 2u;                        /* other privilege */
                if (kind == 2) e->tag ^= UINT64_C(1) << (20 + i % 40); /* other page, same slot */
                if (kind == 3) e->tag = 0;                          /* empty */
                e->addend = next(&state);
                const uint64_t expected = model(address, bytes, cpl3), actual = probe(table, address);
                ++checks;
                if (expected) ++hits;
                if (expected != actual) {
                    fprintf(stderr, "bytes=%u cpl3=%u address=%016" PRIx64 " expected=%016" PRIx64
                                    " actual=%016" PRIx64 "\n", bytes, cpl3, address, expected, actual);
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
