/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Opt-in translator profiler: -DSKR_X64_PROFILE. Counts what the dispatcher
 * does and where its ticks go (CNTVCT on AArch64, TSC on x86), and prints a
 * summary at process exit. Without the macro every hook is empty. Counters are
 * process-global and unsynchronised: use with a single guest CPU only. */
#ifndef SKR_X64_PROFILE_H
#define SKR_X64_PROFILE_H
#ifdef SKR_X64_PROFILE
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

enum { SKR_PROF_FETCH, SKR_PROF_LIFT, SKR_PROF_EMIT, SKR_PROF_EXEC, SKR_PROF_INTERP,
       SKR_PROF_DATA, SKR_PROF_RUN, SKR_PROF_PHASES };
static struct {
    uint64_t ticks[SKR_PROF_PHASES], calls[SKR_PROF_PHASES];
    uint64_t end_kind[16], end_instructions[16]; /* executed translated blocks */
    uint64_t system_opcode[512];                 /* interpreted steps */
    uint64_t code_bytes[17], code_total, emitted;/* log2 histogram at emission */
    uint64_t tlb_hit, tlb_miss, promotions;
    /* [form][log2 width][FS/GS][RSP/RBP base]; forms are named in the report. */
    uint64_t mem_form[7][4][2][2], mem_cross;
} skr_prof;

static inline uint64_t skr_prof_now(void) {
#if defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#elif defined(__x86_64__)
    return __builtin_ia32_rdtsc();
#else
    return 0;
#endif
}
static inline void skr_prof_add(int phase, uint64_t since) {
    skr_prof.ticks[phase] += skr_prof_now() - since;
    ++skr_prof.calls[phase];
}
static inline void skr_prof_emitted(size_t bytes) {
    unsigned log = 0;
    while (((size_t)1 << log) < bytes && log < 16) ++log;
    ++skr_prof.code_bytes[log];
    skr_prof.code_total += bytes;
    ++skr_prof.emitted;
}
__attribute__((destructor)) static void skr_prof_report(void) {
    static const char *const phase[] = {"fetch-lookup", "lift", "emit", "exec", "interpret",
                                        "data-stage", "run-total"};
    if (!skr_prof.calls[SKR_PROF_RUN]) return;
    for (int i = 0; i < SKR_PROF_PHASES; ++i)
        fprintf(stderr, "profile phase %-12s ticks=%" PRIu64 " calls=%" PRIu64 " share=%.1f%%\n",
                phase[i], skr_prof.ticks[i], skr_prof.calls[i],
                100.0 * (double)skr_prof.ticks[i] / (double)skr_prof.ticks[SKR_PROF_RUN]);
    for (int i = 0; i < 16; ++i)
        if (skr_prof.end_kind[i])
            fprintf(stderr, "profile block-end %d executions=%" PRIu64 " instructions=%" PRIu64 "\n",
                    i, skr_prof.end_kind[i], skr_prof.end_instructions[i]);
    for (int i = 0; i < 512; ++i)
        if (skr_prof.system_opcode[i])
            fprintf(stderr, "profile interpreted opcode=%d steps=%" PRIu64 "\n", i,
                    skr_prof.system_opcode[i]);
    fprintf(stderr, "profile emitted=%" PRIu64 " code-bytes=%" PRIu64 "\n", skr_prof.emitted,
            skr_prof.code_total);
    for (int i = 0; i < 17; ++i)
        if (skr_prof.code_bytes[i])
            fprintf(stderr, "profile code-size <=%u count=%" PRIu64 "\n", 1u << i,
                    skr_prof.code_bytes[i]);
    static const char *const form[] = {"load", "load-extend", "store-reg", "store-imm",
                                       "rmw", "read-alu", "bit-string"};
    for (int f = 0; f < 7; ++f)
        for (int w = 0; w < 4; ++w)
            for (int g = 0; g < 2; ++g)
                for (int k = 0; k < 2; ++k)
                    if (skr_prof.mem_form[f][w][g][k])
                        fprintf(stderr, "profile mem form=%s width=%d fsgs=%d stack=%d count=%" PRIu64 "\n",
                                form[f], 1 << w, g, k, skr_prof.mem_form[f][w][g][k]);
    fprintf(stderr, "profile mem page-crossing=%" PRIu64 "\n", skr_prof.mem_cross);
    fprintf(stderr, "profile tlb hit=%" PRIu64 " miss=%" PRIu64 " promotions=%" PRIu64 "\n",
            skr_prof.tlb_hit, skr_prof.tlb_miss, skr_prof.promotions);
}
#define SKR_PROF_START(name) const uint64_t name = skr_prof_now()
#define SKR_PROF_STOP(phase, name) skr_prof_add(phase, name)
#define SKR_PROF(statement) do { statement; } while (0)
#else
#define SKR_PROF_START(name) ((void)0)
#define SKR_PROF_STOP(phase, name) ((void)0)
#define SKR_PROF(statement) ((void)0)
#endif
#endif
